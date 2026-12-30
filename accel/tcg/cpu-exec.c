/*
 *  emulator main execution loop
 *
 *  Copyright (c) 2003-2005 Fabrice Bellard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "qemu/qemu-print.h"
#include "qapi/error.h"
#include "qapi/type-helpers.h"
#include "hw/core/cpu.h"
#include "accel/tcg/cpu-ops.h"
#include "accel/tcg/helper-retaddr.h"
#include "trace.h"
#include "disas/disas.h"
#include "exec/cpu-common.h"
#include "exec/cpu-interrupt.h"
#include "exec/page-protection.h"
#include "exec/mmap-lock.h"
#include "exec/translation-block.h"
#include "tcg/tcg.h"
#include "qemu/atomic.h"
#include "qemu/error-report.h"
#include "qemu/host-utils.h"
#include "qemu/rcu.h"
#include "exec/log.h"
#include "qemu/main-loop.h"
#include "exec/icount.h"
#include "exec/replay-core.h"
#include "system/tcg.h"
#include "exec/helper-proto-common.h"
#include "tcg-accel-ops.h"
#include "tb-jmp-cache.h"
#include "tb-hash.h"
#include "tb-code-hash.h"
#include "tb-context.h"
#include "tb-internal.h"
#include "internal-common.h"
#if defined(CONFIG_DARWIN) && !defined(CONFIG_USER_ONLY)
#include <sys/event.h>
#endif

/* -icount align implementation. */

typedef struct SyncClocks {
    int64_t diff_clk;
    int64_t last_cpu_icount;
    int64_t realtime_clock;
} SyncClocks;

#if !defined(CONFIG_USER_ONLY)
/* Allow the guest to have a max 3ms advance.
 * The difference between the 2 clocks could therefore
 * oscillate around 0.
 */
#define VM_CLOCK_ADVANCE 3000000
#define THRESHOLD_REDUCE 1.5
#define MAX_DELAY_PRINT_RATE 2000000000LL
#define MAX_NB_PRINTS 100

int64_t max_delay;
int64_t max_advance;

static void align_clocks(SyncClocks *sc, CPUState *cpu)
{
    int64_t cpu_icount;

    if (!icount_align_option) {
        return;
    }

    cpu_icount = cpu->icount_extra + cpu->neg.icount_decr.u16.low;
    sc->diff_clk += icount_to_ns(sc->last_cpu_icount - cpu_icount);
    sc->last_cpu_icount = cpu_icount;

    if (sc->diff_clk > VM_CLOCK_ADVANCE) {
#ifndef _WIN32
        struct timespec sleep_delay, rem_delay;
        sleep_delay.tv_sec = sc->diff_clk / 1000000000LL;
        sleep_delay.tv_nsec = sc->diff_clk % 1000000000LL;
        if (nanosleep(&sleep_delay, &rem_delay) < 0) {
            sc->diff_clk = rem_delay.tv_sec * 1000000000LL + rem_delay.tv_nsec;
        } else {
            sc->diff_clk = 0;
        }
#else
        Sleep(sc->diff_clk / SCALE_MS);
        sc->diff_clk = 0;
#endif
    }
}

static void print_delay(const SyncClocks *sc)
{
    static float threshold_delay;
    static int64_t last_realtime_clock;
    static int nb_prints;

    if (icount_align_option &&
        sc->realtime_clock - last_realtime_clock >= MAX_DELAY_PRINT_RATE &&
        nb_prints < MAX_NB_PRINTS) {
        if ((-sc->diff_clk / (float)1000000000LL > threshold_delay) ||
            (-sc->diff_clk / (float)1000000000LL <
             (threshold_delay - THRESHOLD_REDUCE))) {
            threshold_delay = (-sc->diff_clk / 1000000000LL) + 1;
            qemu_printf("Warning: The guest is now late by %.1f to %.1f seconds\n",
                        threshold_delay - 1,
                        threshold_delay);
            nb_prints++;
            last_realtime_clock = sc->realtime_clock;
        }
    }
}

static void init_delay_params(SyncClocks *sc, CPUState *cpu)
{
    if (!icount_align_option) {
        return;
    }
    sc->realtime_clock = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL_RT);
    sc->diff_clk = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - sc->realtime_clock;
    sc->last_cpu_icount
        = cpu->icount_extra + cpu->neg.icount_decr.u16.low;
    if (sc->diff_clk < max_delay) {
        max_delay = sc->diff_clk;
    }
    if (sc->diff_clk > max_advance) {
        max_advance = sc->diff_clk;
    }

    /* Print every 2s max if the guest is late. We limit the number
       of printed messages to NB_PRINT_MAX(currently 100) */
    print_delay(sc);
}
#else
static void align_clocks(SyncClocks *sc, const CPUState *cpu)
{
}

static void init_delay_params(SyncClocks *sc, const CPUState *cpu)
{
}
#endif /* CONFIG USER ONLY */

struct tb_desc {
    TCGTBCPUState s;
    CPUArchState *env;
    tb_page_addr_t page_addr0;
};

static bool tb_lookup_cmp(const void *p, const void *d)
{
    const TranslationBlock *tb = p;
    const struct tb_desc *desc = d;

    if ((tb_cflags(tb) & CF_PCREL || tb->pc == desc->s.pc) &&
        tb_page_addr0(tb) == desc->page_addr0 &&
        tb->cs_base == desc->s.cs_base &&
        tb->flags == desc->s.flags &&
        (tb_cflags(tb) & ~CF_INVALID) == desc->s.cflags) {
        /* check next page if needed */
        tb_page_addr_t tb_phys_page1 = tb_page_addr1(tb);
        if (tb_phys_page1 == -1) {
            return true;
        } else {
            tb_page_addr_t phys_page1;
            vaddr virt_page1;

            /*
             * We know that the first page matched, and an otherwise valid TB
             * encountered an incomplete instruction at the end of that page,
             * therefore we know that generating a new TB from the current PC
             * must also require reading from the next page -- even if the
             * second pages do not match, and therefore the resulting insn
             * is different for the new TB.  Therefore any exception raised
             * here by the faulting lookup is not premature.
             */
            virt_page1 = TARGET_PAGE_ALIGN(desc->s.pc);
            phys_page1 = get_page_addr_code(desc->env, virt_page1);
            if (tb_phys_page1 == phys_page1) {
                return true;
            }
        }
    }
    return false;
}

static TranslationBlock *
tb_htable_lookup_common(CPUState *cpu, TCGTBCPUState s, const struct qht *ht,
                        qht_lookup_func_t func)
{
    tb_page_addr_t phys_pc;
    struct tb_desc desc;
    uint32_t h;

    desc.s = s;
    desc.env = cpu_env(cpu);
    phys_pc = get_page_addr_code(desc.env, s.pc);
    if (phys_pc == -1) {
        return NULL;
    }
    desc.page_addr0 = phys_pc;
    h = tb_hash_func(phys_pc, (s.cflags & CF_PCREL ? 0 : s.pc),
                     s.flags, s.cs_base, s.cflags);
    return qht_lookup_custom(ht, &desc, h, func);
}

static TranslationBlock *tb_htable_lookup(CPUState *cpu, TCGTBCPUState s)
{
    return tb_htable_lookup_common(cpu, s, &tb_ctx.htable, tb_lookup_cmp);
}

static bool inv_tb_lookup_cmp(const void *p, const void *d)
{
    const TranslationBlock *tb = p;
    const struct tb_desc *desc = d;

    return tb_lookup_cmp(p, d) &&
           tb->ihash == tb_code_hash_func(desc->env, desc->s.pc, tb->size);
}

TranslationBlock *inv_tb_htable_lookup(CPUState *cpu, TCGTBCPUState s)
{
    return tb_htable_lookup_common(cpu, s, &tb_ctx.inv_htable, inv_tb_lookup_cmp);
}

/**
 * tb_lookup:
 * @cpu: CPU that will execute the returned translation block
 * @pc: guest PC
 * @cs_base: arch-specific value associated with translation block
 * @flags: arch-specific translation block flags
 * @cflags: CF_* flags
 *
 * Look up a translation block inside the QHT using @pc, @cs_base, @flags and
 * @cflags. Uses @cpu's tb_jmp_cache. Might cause an exception, so have a
 * longjmp destination ready.
 *
 * Returns: an existing translation block or NULL.
 */
static inline TranslationBlock *tb_lookup(CPUState *cpu, TCGTBCPUState s)
{
    TranslationBlock *tb;
    CPUJumpCache *jc;
    uint32_t hash;

    /* we should never be trying to look up an INVALID tb */
    tcg_debug_assert(!(s.cflags & CF_INVALID));

    hash = tb_jmp_cache_hash_func(s.pc);
    jc = cpu->tb_jmp_cache;

    tb = qatomic_read(&jc->array[hash].tb);
    if (likely(tb &&
               jc->array[hash].pc == s.pc &&
               tb->cs_base == s.cs_base &&
               tb->flags == s.flags &&
               tb_cflags(tb) == s.cflags)) {
        goto hit;
    }

    tb = tb_htable_lookup(cpu, s);
    if (tb == NULL) {
        return NULL;
    }

    jc->array[hash].pc = s.pc;
    qatomic_set(&jc->array[hash].tb, tb);

hit:
    /*
     * As long as tb is not NULL, the contents are consistent.  Therefore,
     * the virtual PC has to match for non-CF_PCREL translations.
     */
    assert((tb_cflags(tb) & CF_PCREL) || tb->pc == s.pc);
    return tb;
}

static void log_cpu_exec(vaddr pc, CPUState *cpu,
                         const TranslationBlock *tb)
{
    if (qemu_log_in_addr_range(pc)) {
        qemu_log_mask(CPU_LOG_EXEC,
                      "Trace %d: %p [%08" PRIx64
                      "/%016" VADDR_PRIx "/%08x/%08x] %s\n",
                      cpu->cpu_index, tb->tc.ptr, tb->cs_base, pc,
                      tb->flags, tb->cflags, lookup_symbol(pc));

        if (qemu_loglevel_mask(CPU_LOG_TB_CPU)) {
            FILE *logfile = qemu_log_trylock();
            if (logfile) {
                int flags = CPU_DUMP_CCOP;

                if (qemu_loglevel_mask(CPU_LOG_TB_FPU)) {
                    flags |= CPU_DUMP_FPU;
                }
                if (qemu_loglevel_mask(CPU_LOG_TB_VPU)) {
                    flags |= CPU_DUMP_VPU;
                }
                cpu_dump_state(cpu, logfile, flags);
                qemu_log_unlock(logfile);
            }
        }
    }
}

static bool check_for_breakpoints_slow(CPUState *cpu, vaddr pc,
                                       uint32_t *cflags)
{
    CPUBreakpoint *bp;
    bool match_page = false;

    /*
     * Singlestep overrides breakpoints.
     * This requirement is visible in the record-replay tests, where
     * we would fail to make forward progress in reverse-continue.
     *
     * TODO: gdb singlestep should only override gdb breakpoints,
     * so that one could (gdb) singlestep into the guest kernel's
     * architectural breakpoint handler.
     */
    if (cpu->singlestep_enabled) {
        return false;
    }

    QTAILQ_FOREACH(bp, &cpu->breakpoints, entry) {
        /*
         * If we have an exact pc match, trigger the breakpoint.
         * Otherwise, note matches within the page.
         */
        if (pc == bp->pc) {
            bool match_bp = false;

            if (bp->flags & BP_GDB) {
                match_bp = true;
            } else if (bp->flags & BP_CPU) {
#ifdef CONFIG_USER_ONLY
                g_assert_not_reached();
#else
                const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;
                assert(tcg_ops->debug_check_breakpoint);
                match_bp = tcg_ops->debug_check_breakpoint(cpu);
#endif
            }

            if (match_bp) {
                cpu->exception_index = EXCP_DEBUG;
                return true;
            }
        } else if (((pc ^ bp->pc) & TARGET_PAGE_MASK) == 0) {
            match_page = true;
        }
    }

    /*
     * Within the same page as a breakpoint, single-step,
     * returning to helper_lookup_tb_ptr after each insn looking
     * for the actual breakpoint.
     *
     * TODO: Perhaps better to record all of the TBs associated
     * with a given virtual page that contains a breakpoint, and
     * then invalidate them when a new overlapping breakpoint is
     * set on the page.  Non-overlapping TBs would not be
     * invalidated, nor would any TB need to be invalidated as
     * breakpoints are removed.
     */
    if (match_page) {
        *cflags = (*cflags & ~CF_COUNT_MASK) | CF_NO_GOTO_TB | CF_BP_PAGE | 1;
    }
    return false;
}

static inline bool check_for_breakpoints(CPUState *cpu, vaddr pc,
                                         uint32_t *cflags)
{
    return unlikely(!QTAILQ_EMPTY(&cpu->breakpoints)) &&
        check_for_breakpoints_slow(cpu, pc, cflags);
}

/**
 * helper_lookup_tb_ptr: quick check for next tb
 * @env: current cpu state
 *
 * Look for an existing TB matching the current cpu state.
 * If found, return the code pointer.  If not found, return
 * the tcg epilogue so that we return into cpu_tb_exec.
 */
const void *HELPER(lookup_tb_ptr)(CPUArchState *env)
{
    CPUState *cpu = env_cpu(env);
    TranslationBlock *tb;

    /*
     * By definition we've just finished a TB, so I/O is OK.
     * Avoid the possibility of calling cpu_io_recompile() if
     * a page table walk triggered by tb_lookup() calling
     * probe_access_internal() happens to touch an MMIO device.
     * The next TB, if we chain to it, will clear the flag again.
     */
    cpu->neg.can_do_io = true;

    TCGTBCPUState s = cpu->cc->tcg_ops->get_tb_cpu_state(cpu);
    s.cflags = curr_cflags(cpu);

    if (check_for_breakpoints(cpu, s.pc, &s.cflags)) {
        cpu_loop_exit(cpu);
    }

    tb = tb_lookup(cpu, s);
    if (tb == NULL) {
        return tcg_code_gen_epilogue;
    }

    if (qemu_loglevel_mask(CPU_LOG_TB_CPU | CPU_LOG_EXEC)) {
        log_cpu_exec(s.pc, cpu, tb);
    }

    return tb->tc.ptr;
}

/* Return the current PC from CPU, which may be cached in TB. */
static vaddr log_pc(CPUState *cpu, const TranslationBlock *tb)
{
    if (tb_cflags(tb) & CF_PCREL) {
        return cpu->cc->get_pc(cpu);
    } else {
        return tb->pc;
    }
}

/* Execute a TB, and fix up the CPU state afterwards if necessary */
/*
 * Disable CFI checks.
 * TCG creates binary blobs at runtime, with the transformed code.
 * A TB is a blob of binary code, created at runtime and called with an
 * indirect function call. Since such function did not exist at compile time,
 * the CFI runtime has no way to verify its signature and would fail.
 * TCG is not considered a security-sensitive part of QEMU so this does not
 * affect the impact of CFI in environment with high security requirements
 */
static inline TranslationBlock * QEMU_DISABLE_CFI
cpu_tb_exec(CPUState *cpu, TranslationBlock *itb, int *tb_exit)
{
    uintptr_t ret;
    TranslationBlock *last_tb;
    const void *tb_ptr = itb->tc.ptr;

    if (qemu_loglevel_mask(CPU_LOG_TB_CPU | CPU_LOG_EXEC)) {
        log_cpu_exec(log_pc(cpu, itb), cpu, itb);
    }

    qemu_thread_jit_execute();
    ret = tcg_qemu_tb_exec(cpu_env(cpu), tb_ptr);
    cpu->neg.can_do_io = true;
    qemu_plugin_disable_mem_helpers(cpu);
    /*
     * TODO: Delay swapping back to the read-write region of the TB
     * until we actually need to modify the TB.  The read-only copy,
     * coming from the rx region, shares the same host TLB entry as
     * the code that executed the exit_tb opcode that arrived here.
     * If we insist on touching both the RX and the RW pages, we
     * double the host TLB pressure.
     */
    last_tb = tcg_splitwx_to_rw((void *)(ret & ~TB_EXIT_MASK));
    *tb_exit = ret & TB_EXIT_MASK;

    trace_exec_tb_exit(last_tb, *tb_exit);

    if (*tb_exit > TB_EXIT_IDX1) {
        /* We didn't start executing this TB (eg because the instruction
         * counter hit zero); we must restore the guest PC to the address
         * of the start of the TB.
         */
        CPUClass *cc = cpu->cc;
        const TCGCPUOps *tcg_ops = cc->tcg_ops;

        if (tcg_ops->synchronize_from_tb) {
            tcg_ops->synchronize_from_tb(cpu, last_tb);
        } else {
            tcg_debug_assert(!(tb_cflags(last_tb) & CF_PCREL));
            assert(cc->set_pc);
            cc->set_pc(cpu, last_tb->pc);
        }
        if (qemu_loglevel_mask(CPU_LOG_EXEC)) {
            vaddr pc = log_pc(cpu, last_tb);
            if (qemu_log_in_addr_range(pc)) {
                qemu_log("Stopped execution of TB chain before %p [%016"
                         VADDR_PRIx "] %s\n",
                         last_tb->tc.ptr, pc, lookup_symbol(pc));
            }
        }
    }

    /*
     * If gdb single-step, and we haven't raised another exception,
     * raise a debug exception.  Single-step with another exception
     * is handled in cpu_handle_exception.
     */
    if (unlikely(cpu->singlestep_enabled) && cpu->exception_index == -1) {
        cpu->exception_index = EXCP_DEBUG;
        cpu_loop_exit(cpu);
    }

    return last_tb;
}


static void cpu_exec_enter(CPUState *cpu)
{
    const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;

    if (tcg_ops->cpu_exec_enter) {
        tcg_ops->cpu_exec_enter(cpu);
    }
}

static void cpu_exec_exit(CPUState *cpu)
{
    const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;

    if (tcg_ops->cpu_exec_exit) {
        tcg_ops->cpu_exec_exit(cpu);
    }
}

static void cpu_exec_longjmp_cleanup(CPUState *cpu)
{
    /* Non-buggy compilers preserve this; assert the correct value. */
    g_assert(cpu == current_cpu);

#ifdef CONFIG_USER_ONLY
    clear_helper_retaddr();
    if (have_mmap_lock()) {
        mmap_unlock();
    }
#else
    /*
     * For softmmu, a tlb_fill fault during translation will land here,
     * and we need to release any page locks held.  In system mode we
     * have one tcg_ctx per thread, so we know it was this cpu doing
     * the translation.
     *
     * Alternative 1: Install a cleanup to be called via an exception
     * handling safe longjmp.  It seems plausible that all our hosts
     * support such a thing.  We'd have to properly register unwind info
     * for the JIT for EH, rather that just for GDB.
     *
     * Alternative 2: Set and restore cpu->jmp_env in tb_gen_code to
     * capture the cpu_loop_exit longjmp, perform the cleanup, and
     * jump again to arrive here.
     */
    if (tcg_ctx->gen_tb) {
        tb_unlock_pages(tcg_ctx->gen_tb);
        tcg_ctx->gen_tb = NULL;
    }
#endif
    if (bql_locked()) {
        bql_unlock();
    }
    assert_no_pages_locked();
}

void cpu_exec_step_atomic(CPUState *cpu)
{
    TranslationBlock *tb;
    int tb_exit;

    if (sigsetjmp(cpu->jmp_env, 0) == 0) {
        start_exclusive();
        g_assert(cpu == current_cpu);
        g_assert(!cpu->running);
        cpu->running = true;

        TCGTBCPUState s = cpu->cc->tcg_ops->get_tb_cpu_state(cpu);
        s.cflags = curr_cflags(cpu);

        /* Execute in a serial context. */
        s.cflags &= ~CF_PARALLEL;
        /* After 1 insn, return and release the exclusive lock. */
        s.cflags |= CF_NO_GOTO_TB | CF_NO_GOTO_PTR | 1;
        /*
         * No need to check_for_breakpoints here.
         * We only arrive in cpu_exec_step_atomic after beginning execution
         * of an insn that includes an atomic operation we can't handle.
         * Any breakpoint for this insn will have been recognized earlier.
         */

        tb = tb_lookup(cpu, s);
        if (tb == NULL) {
            mmap_lock();
            tb = tb_gen_code(cpu, s);
            mmap_unlock();
        }

        cpu_exec_enter(cpu);
        /* execute the generated code */
        trace_exec_tb(tb, s.pc);
        cpu_tb_exec(cpu, tb, &tb_exit);
        cpu_exec_exit(cpu);
    } else {
        cpu_exec_longjmp_cleanup(cpu);
    }

    /*
     * As we start the exclusive region before codegen we must still
     * be in the region if we longjump out of either the codegen or
     * the execution.
     */
    g_assert(cpu_in_exclusive_context(cpu));
    cpu->running = false;
    end_exclusive();
}

void tb_set_jmp_target(TranslationBlock *tb, int n, uintptr_t addr)
{
    /*
     * Get the rx view of the structure, from which we find the
     * executable code address, and tb_target_set_jmp_target can
     * produce a pc-relative displacement to jmp_target_addr[n].
     */
    const TranslationBlock *c_tb = tcg_splitwx_to_rx(tb);
    uintptr_t offset = tb->jmp_insn_offset[n];
    uintptr_t jmp_rx = (uintptr_t)tb->tc.ptr + offset;
    uintptr_t jmp_rw = jmp_rx - tcg_splitwx_diff;

    tb->jmp_target_addr[n] = addr;
    tb_target_set_jmp_target(c_tb, n, jmp_rx, jmp_rw);
}

static inline void tb_add_jump(TranslationBlock *tb, int n,
                               TranslationBlock *tb_next)
{
    uintptr_t old;

    qemu_thread_jit_write();
    assert(n < ARRAY_SIZE(tb->jmp_list_next));
    qemu_spin_lock(&tb_next->jmp_lock);

    /* make sure the destination TB is valid */
    if (tb_next->cflags & CF_INVALID) {
        goto out_unlock_next;
    }
    /* Atomically claim the jump destination slot only if it was NULL */
    old = qatomic_cmpxchg(&tb->jmp_dest[n], (uintptr_t)NULL,
                          (uintptr_t)tb_next);
    if (old) {
        goto out_unlock_next;
    }

    /* patch the native jump address */
    tb_set_jmp_target(tb, n, (uintptr_t)tb_next->tc.ptr);

    /* add in TB jmp list */
    tb->jmp_list_next[n] = tb_next->jmp_list_head;
    tb_next->jmp_list_head = (uintptr_t)tb | n;

    qemu_spin_unlock(&tb_next->jmp_lock);

    qemu_log_mask(CPU_LOG_EXEC, "Linking TBs %p index %d -> %p\n",
                  tb->tc.ptr, n, tb_next->tc.ptr);
    return;

 out_unlock_next:
    qemu_spin_unlock(&tb_next->jmp_lock);
}

static inline bool cpu_handle_halt(CPUState *cpu)
{
#ifndef CONFIG_USER_ONLY
    if (cpu->halted) {
        const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;
        bool leave_halt = tcg_ops->cpu_exec_halt(cpu);

        if (!leave_halt) {
            return true;
        }

        cpu->halted = 0;
    }
#endif /* !CONFIG_USER_ONLY */

    return false;
}

static inline void cpu_handle_debug_exception(CPUState *cpu)
{
    const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;
    CPUWatchpoint *wp;

    if (!cpu->watchpoint_hit) {
        QTAILQ_FOREACH(wp, &cpu->watchpoints, entry) {
            wp->flags &= ~BP_WATCHPOINT_HIT;
        }
    }

    if (tcg_ops->debug_excp_handler) {
        tcg_ops->debug_excp_handler(cpu);
    }
}

static inline bool cpu_handle_exception(CPUState *cpu, int *ret)
{
    if (cpu->exception_index < 0) {
#ifndef CONFIG_USER_ONLY
        if (replay_has_exception()
            && cpu->neg.icount_decr.u16.low + cpu->icount_extra == 0) {
            /* Execute just one insn to trigger exception pending in the log */
            cpu->cflags_next_tb = (curr_cflags(cpu) & ~CF_USE_ICOUNT)
                | CF_NOIRQ | 1;
        }
#endif
        return false;
    }

    if (cpu->exception_index >= EXCP_INTERRUPT) {
        /* exit request from the cpu execution loop */
        *ret = cpu->exception_index;
        if (*ret == EXCP_DEBUG) {
            cpu_handle_debug_exception(cpu);
        }
        cpu->exception_index = -1;
        return true;
    }

#if defined(CONFIG_USER_ONLY)
    /*
     * If user mode only, we simulate a fake exception which will be
     * handled outside the cpu execution loop.
     */
    const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;
    if (tcg_ops->fake_user_interrupt) {
        tcg_ops->fake_user_interrupt(cpu);
    }
    *ret = cpu->exception_index;
    cpu->exception_index = -1;
    return true;
#else
    if (replay_exception()) {
        const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;

        bql_lock();
        tcg_ops->do_interrupt(cpu);
        bql_unlock();
        cpu->exception_index = -1;

        if (unlikely(cpu->singlestep_enabled)) {
            /*
             * After processing the exception, ensure an EXCP_DEBUG is
             * raised when single-stepping so that GDB doesn't miss the
             * next instruction.
             */
            *ret = EXCP_DEBUG;
            cpu_handle_debug_exception(cpu);
            return true;
        }
    } else if (!replay_has_interrupt()) {
        /* give a chance to iothread in replay mode */
        *ret = EXCP_INTERRUPT;
        return true;
    }
#endif

    return false;
}

#ifndef CONFIG_USER_ONLY
/*
 * Busy-wait detection
 *
 * A guest that waits by spinning instead of halting keeps the vCPU thread
 * at 100% of a host core. While the wait lasts, the vCPU repeats the same
 * computation: it comes back to the same PC with the same CPU state and
 * has changed nothing else. Left alone it would do so forever; only an
 * interrupt, or another thread changing memory the loop reads, can end the
 * wait. Sleeping until one of those happens is then equivalent to letting
 * the loop run, as seen by the guest.
 *
 * Detection has two stages:
 *
 * 1. Every time the vCPU is asked to leave the execution loop (which every
 *    interrupt does), the start of its CPU state is compared with what it
 *    was the last few times. A vCPU doing work is almost never caught twice
 *    at the same PC with the same registers; a spinning one always is.
 *    An interrupt that arrives at a PC where stage 2 found a wait before
 *    also counts as a match.
 *
 * 2. A match arms a probe: the next blocks run unchained and are translated
 *    with CF_SPIN_PROBE, which sets cpu->neg.spin_dirty when a block stores
 *    a value to guest memory that differs from what is already there, calls
 *    a helper that can have side effects, or accesses a device. The probe
 *    snapshots the CPU state; if execution returns to the snapshot's PC
 *    with an identical state, without spin_dirty, an interrupt, an exception
 *    or a change in the pending interrupt requests in between, the vCPU is
 *    in a fixed point and cpu_spin_wait() is called.
 *
 * A wait ends on a kick (interrupt, pause, queued work), when something
 * other than the vCPU changed guest memory, or after SPIN_WAIT_MS. The loop
 * then runs one more iteration under the probe before it may wait again, so
 * its exit condition is evaluated after every wake-up.
 *
 * Changes to guest memory are reported in two ways. A write made through
 * the memory API calls cpu_spin_notify_later(), which keeps a vCPU that has
 * not slept yet from sleeping on what it read before; the thread that runs
 * the main loop then wakes a sleeping vCPU once per iteration with
 * cpu_spin_notify_flush(). Many writes cost one wake-up that way, and
 * devices need no code of their own. A device thread that writes guest
 * memory through a host pointer, or that cannot wait for the main loop,
 * calls cpu_spin_notify(), which wakes at once. A change nobody reports is
 * seen when the wait times out.
 *
 * Nothing is added to the guest-visible or migrated state.
 *
 * Two properties of the accelerator exist for testing:
 *
 * x-spin-notify=off drops the reports of changed memory, so that every wait
 * which is not ended by a kick ends on its timeout. With it, a guest test
 * shows what a missing report costs, and that nothing but time is lost.
 *
 * x-spin-check=on finds waits but does not sleep through them: the loop
 * keeps running, and when it is left, the vCPU checks that something
 * happened which would have ended the sleep (a kick, an interrupt, a
 * report). If nothing did, either a device changed memory without a
 * report or the loop was not a wait at all, and with the sleep it would
 * have gone on only at the timeout. Such waits are reported with
 * warn_report().
 */
#define SPIN_HISTORY    4       /* Exit states remembered by stage 1 */
#define SPIN_KNOWN      16      /* PCs of detected waits remembered */
#define SPIN_PREFIX     64      /* Bytes of CPUArchState stage 1 compares */
#define SPIN_BUDGET     1024    /* Blocks a probe may run before giving up */
#define SPIN_MAX_PERIOD 64      /* Longest loop, in blocks, a probe finds */
#define SPIN_COOLDOWN   16      /* Stage 1 matches ignored after a failure */
#define SPIN_COOLDOWN_MAX 256   /* The same, after many failures in a row */
#define SPIN_WAIT_MS    1       /* Longest single wait */
#define SPIN_CHECK_GRACE_NS 50000  /* For x-spin-check, see below */

typedef struct CPUSpinState {
    uint8_t history[SPIN_HISTORY][SPIN_PREFIX];
    unsigned history_next;
    vaddr known[SPIN_KNOWN];
    unsigned known_count;
    unsigned known_next;
    unsigned cooldown;
    unsigned backoff;
    bool have_snapshot;
    bool confirmed;
    unsigned steps;
    vaddr pc;
    uint32_t interrupt_request;
    unsigned notify_seq;
    uint8_t *snapshot;
    /*
     * For x-spin-check: kicks and interrupts counted, the iterations of the
     * current wait, and the two counters as they were at the snapshot or
     * match before the last one [0] and at the last one [1].
     */
    unsigned events;
    unsigned check_iterations;
    unsigned check_events[2];
    unsigned check_seq[2];
} CPUSpinState;

/* Set from the accelerator's properties before CPUs exist. */
bool tcg_spin_detect;
bool tcg_spin_check;
bool tcg_spin_notify = true;

static QemuMutex spin_lock;
static QemuCond spin_cond;
static int spin_waiters;
static unsigned spin_notify_seq;
static bool spin_wake_pending;
#ifdef CONFIG_DARWIN
/*
 * macOS coalesces the timeout of a wait on a condition variable, as it
 * does for its other sleeps: a wait of 1 ms lasts 1.5 ms. A kqueue timer
 * marked critical is exempt, so the vCPU waits on a kqueue there, and a
 * user event ends the wait early. A user event stays triggered until a
 * wait returns it, so a wake-up cannot be lost; one that comes too late
 * for its wait ends the next one at once, which costs one iteration of
 * the guest's loop. It is returned to one waiter only: with more than one
 * vCPU waiting, the others would sleep on until their timers expire.
 */
static int spin_kq = -1;

static bool cpu_spin_init_kq(Error **errp)
{
    struct kevent ev;

    EV_SET(&ev, 0, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, NULL);
    spin_kq = kqueue();
    if (spin_kq < 0 || kevent(spin_kq, &ev, 1, NULL, 0, NULL) < 0) {
        error_setg_errno(errp, errno, "kqueue for busy-wait detection");
        return false;
    }
    qemu_set_cloexec(spin_kq);
    return true;
}
#endif

static void cpu_spin_wake(void)
{
    /* Pairs with the barrier in cpu_spin_wait(). */
    smp_mb();
    if (qatomic_read(&spin_waiters)) {
#ifdef CONFIG_DARWIN
        struct kevent ev;

        EV_SET(&ev, 0, EVFILT_USER, 0, NOTE_TRIGGER, 0, NULL);
        kevent(spin_kq, &ev, 1, NULL, 0, NULL);
#else
        qemu_mutex_lock(&spin_lock);
        qemu_cond_broadcast(&spin_cond);
        qemu_mutex_unlock(&spin_lock);
#endif
    }
}

/*
 * To be called by a thread other than the vCPU's after it changed state
 * that a guest may be polling (guest memory, in particular) without
 * raising an interrupt. The rule for device code is with the declaration,
 * in include/hw/core/cpu.h. Without the call the change is seen when the
 * wait times out, at most SPIN_WAIT_MS later.
 */
void cpu_spin_notify(void)
{
    if (unlikely(!tcg_spin_notify)) {
        return;
    }
    qatomic_inc(&spin_notify_seq);
    cpu_spin_wake();
}

/*
 * As cpu_spin_notify(), but a vCPU that is asleep already is woken by the
 * next cpu_spin_notify_flush() instead of now. The sequence number is
 * advanced before the flag is set, so whoever finds the flag set wakes a
 * vCPU that can no longer miss the change.
 */
void cpu_spin_notify_later(void)
{
    if (unlikely(!tcg_spin_notify)) {
        return;
    }
    qatomic_inc(&spin_notify_seq);
    if (!qatomic_read(&spin_wake_pending)) {
        qatomic_set(&spin_wake_pending, true);
    }
}

void cpu_spin_notify_flush(void)
{
    if (qatomic_read(&spin_wake_pending) &&
        qatomic_xchg(&spin_wake_pending, false)) {
        cpu_spin_wake();
    }
}

/*
 * The sequence number to compare with before sleeping: any change to guest
 * memory that the guest code run after this call does not see has a number
 * after it. The barrier is what makes that true. The guest's loads follow
 * this one closely, and without it a host that may reorder loads (Arm) can
 * satisfy a guest load first, let a write and its notification pass, and
 * only then read the number: the vCPU would hold the old data and the new
 * number, and sleep until its timeout.
 */
static unsigned cpu_spin_sample_seq(void)
{
    unsigned seq = qatomic_read(&spin_notify_seq);

    /* Complete the load above before any load of the guest's. */
    smp_rmb();
    return seq;
}

static void cpu_spin_wait(CPUState *cpu)
{
    CPUSpinState *sp = cpu->spin;

    qemu_mutex_lock(&spin_lock);
    qatomic_set(&spin_waiters, spin_waiters + 1);
    /* Pairs with the barrier in cpu_spin_wake(). */
    smp_mb();
    if (!cpu_loop_exit_requested(cpu) &&
        qatomic_read(&spin_notify_seq) == sp->notify_seq) {
#ifdef CONFIG_DARWIN
        struct kevent ev[2];

        EV_SET(&ev[0], cpu->cpu_index, EVFILT_TIMER, EV_ADD | EV_ONESHOT,
               NOTE_NSECONDS | NOTE_CRITICAL, SPIN_WAIT_MS * SCALE_MS, NULL);
        qemu_mutex_unlock(&spin_lock);
        kevent(spin_kq, ev, 1, ev, 2, NULL);
        qemu_mutex_lock(&spin_lock);
#else
        qemu_cond_timedwait(&spin_cond, &spin_lock, SPIN_WAIT_MS);
#endif
    }
    qatomic_set(&spin_waiters, spin_waiters - 1);
    qemu_mutex_unlock(&spin_lock);
    sp->notify_seq = cpu_spin_sample_seq();
}

static void cpu_spin_arm(CPUState *cpu)
{
    CPUSpinState *sp = cpu->spin;

    if (sp->cooldown) {
        sp->cooldown--;
    } else if (!icount_enabled() && !cpu->singlestep_enabled &&
               replay_mode == REPLAY_MODE_NONE) {
        sp->have_snapshot = false;
        sp->confirmed = false;
        sp->check_iterations = 0;
        cpu->spin_budget = SPIN_BUDGET;
    }
}

/* Stage 1: called with the CPU state as it is on leaving cpu_exec(). */
static void cpu_spin_note_exit(CPUState *cpu)
{
    CPUSpinState *sp = cpu->spin;
    const void *env = cpu_env(cpu);

    if (!sp) {
        return;
    }
    sp->events++;
    if (cpu->spin_budget) {
        return;
    }
    for (int i = 0; i < SPIN_HISTORY; i++) {
        if (!memcmp(sp->history[i], env, SPIN_PREFIX)) {
            cpu_spin_arm(cpu);
            return;
        }
    }
    memcpy(sp->history[sp->history_next], env, SPIN_PREFIX);
    sp->history_next = (sp->history_next + 1) % SPIN_HISTORY;
}

/*
 * Stage 1: called before an interrupt is delivered, if it is. A request
 * that the guest keeps masked brings us here before every block.
 */
static void cpu_spin_note_interrupt(CPUState *cpu)
{
    CPUSpinState *sp = cpu->spin;
    vaddr pc;

    if (!sp || cpu->spin_budget) {
        return;
    }
    pc = cpu->cc->get_pc(cpu);
    for (int i = 0; i < sp->known_count; i++) {
        if (sp->known[i] == pc) {
            cpu_spin_arm(cpu);
            return;
        }
    }
}

/* An interrupt was delivered: the guest is not where the probe left it. */
static void cpu_spin_note_delivery(CPUState *cpu)
{
    cpu->neg.spin_dirty = true;
    if (cpu->spin) {
        cpu->spin->events++;
    }
}

/*
 * x-spin-check: the loop of a wait that was not slept through has been
 * left. What it read differently was written after the match before the
 * last one, when check_events[0] and check_seq[0] were taken. If neither
 * counter has moved since, nothing would have ended the sleep.
 *
 * A device writes first and reports after, and a vCPU that is running,
 * unlike one that would have to be woken, can get here in between. So a
 * report that comes within SPIN_CHECK_GRACE_NS counts.
 */
static void cpu_spin_check_end(CPUState *cpu)
{
    CPUSpinState *sp = cpu->spin;
    static unsigned count;
    unsigned seq;

    /* The guest's loads come before this one; see cpu_spin_sample_seq(). */
    smp_rmb();
    seq = qatomic_read(&spin_notify_seq);
    if (sp->check_events[0] == sp->events && sp->check_seq[0] == seq) {
        int64_t deadline = get_clock() + SPIN_CHECK_GRACE_NS;

        while (qatomic_read(&spin_notify_seq) == seq) {
            if (get_clock() >= deadline) {
                if (is_power_of_2(++count)) {
                    warn_report("spin-check: wait at pc 0x%" VADDR_PRIx
                                " ended with no wake-up after %u iterations"
                                " (%u such waits so far)",
                                sp->pc, sp->check_iterations, count);
                }
                break;
            }
        }
    }
    sp->check_iterations = 0;
}

/*
 * Stage 2: called before each block while cpu->spin_budget is not zero.
 * Returns the cflags to add for the block about to run.
 */
static uint32_t cpu_spin_probe(CPUState *cpu, vaddr pc)
{
    CPUSpinState *sp = cpu->spin;
    size_t size = cpu->cc->tcg_ops->spin_state_size;
    void *env = cpu_env(cpu);
    uint32_t irq = qatomic_read(&cpu->interrupt_request);
    bool match;

    if (irq != sp->interrupt_request) {
        sp->events++;
    }
    if (cpu->neg.spin_dirty || irq != sp->interrupt_request) {
        cpu->neg.spin_dirty = false;
        sp->have_snapshot = false;
    }
    match = sp->have_snapshot && pc == sp->pc &&
            !memcmp(env, sp->snapshot, size);

    if (unlikely(sp->check_iterations) && !match &&
        (!sp->have_snapshot || pc == sp->pc ||
         sp->steps >= SPIN_MAX_PERIOD)) {
        cpu_spin_check_end(cpu);
    }

    if (match) {
        if (!sp->confirmed) {
            int i;

            for (i = 0; i < sp->known_count; i++) {
                if (sp->known[i] == pc) {
                    break;
                }
            }
            if (i == sp->known_count) {
                sp->known[sp->known_next] = pc;
                sp->known_next = (sp->known_next + 1) % SPIN_KNOWN;
                sp->known_count = MIN(sp->known_count + 1, SPIN_KNOWN);
            }
        }
        if (unlikely(tcg_spin_check)) {
            sp->check_iterations++;
            sp->check_events[0] = sp->check_events[1];
            sp->check_events[1] = sp->events;
            sp->check_seq[0] = sp->check_seq[1];
            sp->check_seq[1] = cpu_spin_sample_seq();
        } else {
            cpu_spin_wait(cpu);
        }
        cpu->spin_budget = SPIN_BUDGET;
        sp->confirmed = true;
        sp->backoff = SPIN_COOLDOWN;
        sp->steps = 0;
    } else if (!sp->have_snapshot || sp->steps >= SPIN_MAX_PERIOD) {
        memcpy(sp->snapshot, env, size);
        sp->pc = pc;
        sp->interrupt_request = irq;
        sp->notify_seq = cpu_spin_sample_seq();
        sp->check_events[1] = sp->events;
        sp->check_seq[1] = sp->notify_seq;
        sp->steps = 0;
        sp->have_snapshot = true;
    }
    sp->steps++;

    if (--cpu->spin_budget == 0) {
        if (!sp->confirmed) {
            /*
             * A probe slows down the blocks it watches. Where stage 1 keeps
             * matching and no wait is found (a guest that is busy, or that
             * waits in a way a probe cannot confirm), try less and less
             * often.
             */
            sp->cooldown = sp->backoff;
            sp->backoff = MIN(sp->backoff * 2, SPIN_COOLDOWN_MAX);
        }
        return 0;
    }
    return CF_SPIN_PROBE | CF_NO_GOTO_TB | CF_NO_GOTO_PTR;
}
#endif /* !CONFIG_USER_ONLY */

void tcg_kick_vcpu_thread(CPUState *cpu)
{
#ifndef CONFIG_USER_ONLY
    /*
     * Ensure cpu_exec will see the reason why the exit request was set.
     * FIXME: this is not always needed.  Other accelerators instead
     * read interrupt_request and set exit_request on demand from the
     * CPU thread; see kvm_arch_pre_run() for example.
     */
    qatomic_store_release(&cpu->exit_request, true);
#endif

    /* Ensure cpu_exec will see the exit request after TCG has exited.  */
    qatomic_store_release(&cpu->neg.icount_decr.u16.high, -1);
#ifndef CONFIG_USER_ONLY
    cpu_spin_wake();
#endif
}

static inline bool icount_exit_request(CPUState *cpu)
{
    if (!icount_enabled()) {
        return false;
    }
    if (cpu->cflags_next_tb != -1 && !(cpu->cflags_next_tb & CF_USE_ICOUNT)) {
        return false;
    }
    return cpu->neg.icount_decr.u16.low + cpu->icount_extra == 0;
}

static inline bool cpu_handle_interrupt(CPUState *cpu,
                                        TranslationBlock **last_tb)
{
    /*
     * If we have requested custom cflags with CF_NOIRQ we should
     * skip checking here. Any pending interrupts will get picked up
     * by the next TB we execute under normal cflags.
     */
    if (cpu->cflags_next_tb != -1 && cpu->cflags_next_tb & CF_NOIRQ) {
        return false;
    }

    /* Clear the interrupt flag now since we're processing
     * cpu->interrupt_request and cpu->exit_request.
     * Ensure zeroing happens before reading cpu->exit_request or
     * cpu->interrupt_request (see also store-release in
     * tcg_kick_vcpu_thread())
     */
    qatomic_set_mb(&cpu->neg.icount_decr.u16.high, 0);

#ifdef CONFIG_USER_ONLY
    assert(!cpu_test_interrupt(cpu, ~0));
#else
    if (unlikely(cpu_test_interrupt(cpu, ~0))) {
        bql_lock();
        if (cpu_test_interrupt(cpu, CPU_INTERRUPT_DEBUG)) {
            cpu_reset_interrupt(cpu, CPU_INTERRUPT_DEBUG);
            cpu->exception_index = EXCP_DEBUG;
            bql_unlock();
            return true;
        }
        if (replay_mode == REPLAY_MODE_PLAY && !replay_has_interrupt()) {
            /* Do nothing */
        } else if (cpu_test_interrupt(cpu, CPU_INTERRUPT_HALT)) {
            replay_interrupt();
            cpu_reset_interrupt(cpu, CPU_INTERRUPT_HALT);
            cpu->halted = 1;
            cpu->exception_index = EXCP_HLT;
            bql_unlock();
            return true;
        } else {
            const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;
            int interrupt_request = cpu->interrupt_request;

            if (cpu_test_interrupt(cpu, CPU_INTERRUPT_RESET)) {
                replay_interrupt();
                tcg_ops->cpu_exec_reset(cpu);
                bql_unlock();
                return true;
            }

            if (unlikely(cpu->singlestep_enabled & SSTEP_NOIRQ)) {
                /* Mask out external interrupts for this step. */
                interrupt_request &= ~CPU_INTERRUPT_SSTEP_MASK;
            }

            /*
             * The target hook has 3 exit conditions:
             * False when the interrupt isn't processed,
             * True when it is, and we should restart on a new TB,
             * and via longjmp via cpu_loop_exit.
             */
            cpu_spin_note_interrupt(cpu);
            if (tcg_ops->cpu_exec_interrupt(cpu, interrupt_request)) {
                cpu_spin_note_delivery(cpu);
                if (!tcg_ops->need_replay_interrupt ||
                    tcg_ops->need_replay_interrupt(interrupt_request)) {
                    replay_interrupt();
                }
                /*
                 * After processing the interrupt, ensure an EXCP_DEBUG is
                 * raised when single-stepping so that GDB doesn't miss the
                 * next instruction.
                 */
                if (unlikely(cpu->singlestep_enabled)) {
                    cpu->exception_index = EXCP_DEBUG;
                    bql_unlock();
                    return true;
                }
                cpu->exception_index = -1;
                *last_tb = NULL;
            }
        }
        if (cpu_test_interrupt(cpu, CPU_INTERRUPT_EXITTB)) {
            cpu_reset_interrupt(cpu, CPU_INTERRUPT_EXITTB);
            /* ensure that no TB jump will be modified as
               the program flow was changed */
            *last_tb = NULL;
        }

        /* If we exit via cpu_loop_exit/longjmp it is reset in cpu_exec */
        bql_unlock();
    }
#endif /* !CONFIG_USER_ONLY */

    /*
     * Finally, check if we need to exit to the main loop.
     * The corresponding store-release is in cpu_exit.
     */
    if (unlikely(qatomic_load_acquire(&cpu->exit_request)) || icount_exit_request(cpu)) {
        if (cpu->exception_index == -1) {
            cpu->exception_index = EXCP_INTERRUPT;
        }
        return true;
    }

    return false;
}

static inline void cpu_loop_exec_tb(CPUState *cpu, TranslationBlock *tb,
                                    vaddr pc, TranslationBlock **last_tb,
                                    int *tb_exit)
{
    trace_exec_tb(tb, pc);
    tb = cpu_tb_exec(cpu, tb, tb_exit);
    if (*tb_exit != TB_EXIT_REQUESTED) {
        *last_tb = tb;
        return;
    }

    *last_tb = NULL;
    /* The TB did not run: this is not an iteration of a guest loop. */
    cpu->neg.spin_dirty = true;
    if (cpu_loop_exit_requested(cpu)) {
        /* Something asked us to stop executing chained TBs; just
         * continue round the main loop. Whatever requested the exit
         * will also have set something else (eg exit_request or
         * interrupt_request) which will be handled by
         * cpu_handle_interrupt.  cpu_handle_interrupt will also
         * clear cpu->icount_decr.u16.high.
         */
        return;
    }

    /* Instruction counter expired.  */
    assert(icount_enabled());
#ifndef CONFIG_USER_ONLY
    /* Ensure global icount has gone forward */
    icount_update(cpu);
    /* Refill decrementer and continue execution.  */
    int32_t insns_left = MIN(0xffff, cpu->icount_budget);
    cpu->neg.icount_decr.u16.low = insns_left;
    cpu->icount_extra = cpu->icount_budget - insns_left;

    /*
     * If the next tb has more instructions than we have left to
     * execute we need to ensure we find/generate a TB with exactly
     * insns_left instructions in it.
     */
    if (insns_left > 0 && insns_left < tb->icount)  {
        assert(insns_left <= CF_COUNT_MASK);
        assert(cpu->icount_extra == 0);
        cpu->cflags_next_tb = (tb->cflags & ~CF_COUNT_MASK) | insns_left;
    }
#endif
}

/* main execution loop */

static int __attribute__((noinline))
cpu_exec_loop(CPUState *cpu, SyncClocks *sc)
{
    int ret;

    /* if an exception is pending, we execute it here */
    while (!cpu_handle_exception(cpu, &ret)) {
        TranslationBlock *last_tb = NULL;
        int tb_exit = 0;

        while (!cpu_handle_interrupt(cpu, &last_tb)) {
            TranslationBlock *tb;
            TCGTBCPUState s = cpu->cc->tcg_ops->get_tb_cpu_state(cpu);
            s.cflags = cpu->cflags_next_tb;

            /*
             * When requested, use an exact setting for cflags for the next
             * execution.  This is used for icount, precise smc, and stop-
             * after-access watchpoints.  Since this request should never
             * have CF_INVALID set, -1 is a convenient invalid value that
             * does not require tcg headers for cpu_common_reset.
             */
            if (s.cflags == -1) {
                s.cflags = curr_cflags(cpu);
#ifndef CONFIG_USER_ONLY
                if (unlikely(cpu->spin_budget)) {
                    s.cflags |= cpu_spin_probe(cpu, s.pc);
                    last_tb = NULL;
                }
#endif
            } else {
                cpu->cflags_next_tb = -1;
#ifndef CONFIG_USER_ONLY
                if (unlikely(cpu->spin_budget)) {
                    /*
                     * A probe is running, and this block was requested
                     * with exact cflags: an instruction that accesses a
                     * device being run again on its own, for instance.
                     * The probe does not check it, so it counts as having
                     * side effects. It must return here when it is done,
                     * or the blocks after it would run chained and the
                     * probe would not see them.
                     */
                    cpu->neg.spin_dirty = true;
                    s.cflags |= CF_NO_GOTO_TB | CF_NO_GOTO_PTR;
                }
#endif
            }

            if (check_for_breakpoints(cpu, s.pc, &s.cflags)) {
                break;
            }

            tb = tb_lookup(cpu, s);
            if (tb == NULL) {
                CPUJumpCache *jc;
                uint32_t h;

                mmap_lock();
                tb = tb_gen_code(cpu, s);
                mmap_unlock();

                /*
                 * We add the TB in the virtual pc hash table
                 * for the fast lookup
                 */
                h = tb_jmp_cache_hash_func(s.pc);
                jc = cpu->tb_jmp_cache;
                jc->array[h].pc = s.pc;
                qatomic_set(&jc->array[h].tb, tb);
            }

#ifndef CONFIG_USER_ONLY
            /*
             * We don't take care of direct jumps when address mapping
             * changes in system emulation.  So it's not safe to make a
             * direct jump to a TB spanning two pages because the mapping
             * for the second page can change.
             */
            if (tb_page_addr1(tb) != -1) {
                last_tb = NULL;
            }
#endif
            /* See if we can patch the calling TB. */
            if (last_tb) {
                tb_add_jump(last_tb, tb_exit, tb);
            }

            cpu_loop_exec_tb(cpu, tb, s.pc, &last_tb, &tb_exit);

            /* Try to align the host and virtual clocks
               if the guest is in advance */
            align_clocks(sc, cpu);
        }
    }
    return ret;
}

static int cpu_exec_setjmp(CPUState *cpu, SyncClocks *sc)
{
    /* Prepare setjmp context for exception handling. */
    if (unlikely(sigsetjmp(cpu->jmp_env, 0) != 0)) {
        cpu_exec_longjmp_cleanup(cpu);
    }
    /* Entering the loop, or re-entering it after an exception. */
    cpu->neg.spin_dirty = true;

    return cpu_exec_loop(cpu, sc);
}

int cpu_exec(CPUState *cpu)
{
    int ret;
    SyncClocks sc = { 0 };

    /* replay_interrupt may need current_cpu */
    current_cpu = cpu;

    if (cpu_handle_halt(cpu)) {
        return EXCP_HALTED;
    }

    RCU_READ_LOCK_GUARD();
    cpu_exec_enter(cpu);

    /*
     * Calculate difference between guest clock and host clock.
     * This delay includes the delay of the last cycle, so
     * what we have to do is sleep until it is 0. As for the
     * advance/delay we gain here, we try to fix it next time.
     */
    init_delay_params(&sc, cpu);

    ret = cpu_exec_setjmp(cpu, &sc);
#ifndef CONFIG_USER_ONLY
    cpu_spin_note_exit(cpu);
#endif

    cpu_exec_exit(cpu);
    return ret;
}

bool tcg_exec_realizefn(CPUState *cpu, Error **errp)
{
    static bool tcg_target_initialized;

    if (!tcg_target_initialized) {
        /* Check mandatory TCGCPUOps handlers */
        const TCGCPUOps *tcg_ops = cpu->cc->tcg_ops;
#ifndef CONFIG_USER_ONLY
        assert(tcg_ops->cpu_exec_halt);
        assert(tcg_ops->cpu_exec_interrupt);
        assert(tcg_ops->cpu_exec_reset);
        assert(tcg_ops->pointer_wrap);
#endif /* !CONFIG_USER_ONLY */
        assert(tcg_ops->translate_code);
        assert(tcg_ops->get_tb_cpu_state);
        assert(tcg_ops->mmu_index);
        tcg_ops->initialize();
        tcg_target_initialized = true;
    }

    cpu->tb_jmp_cache = g_new0(CPUJumpCache, 1);
    tlb_init(cpu);
#ifndef CONFIG_USER_ONLY
    if (!spin_cond.initialized) {
        qemu_mutex_init(&spin_lock);
        qemu_cond_init(&spin_cond);
#ifdef CONFIG_DARWIN
        if (!cpu_spin_init_kq(errp)) {
            return false;
        }
#endif
    }
    if (tcg_spin_detect &&
        cpu->cc->tcg_ops->spin_state_size >= SPIN_PREFIX) {
        cpu->spin = g_new0(CPUSpinState, 1);
        cpu->spin->backoff = SPIN_COOLDOWN;
        cpu->spin->snapshot = g_malloc(cpu->cc->tcg_ops->spin_state_size);
    }
    tcg_iommu_init_notifier_list(cpu);
#endif /* !CONFIG_USER_ONLY */
    /* qemu_plugin_vcpu_init_hook delayed until cpu_index assigned. */

    return true;
}

/* undo the initializations in reverse order */
void tcg_exec_unrealizefn(CPUState *cpu)
{
#ifndef CONFIG_USER_ONLY
    tcg_iommu_free_notifier_list(cpu);
    if (cpu->spin) {
        g_free(cpu->spin->snapshot);
        g_free(cpu->spin);
        cpu->spin = NULL;
    }
#endif /* !CONFIG_USER_ONLY */

    tlb_destroy(cpu);
    g_free_rcu(cpu->tb_jmp_cache, rcu);
}

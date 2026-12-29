/*
 * Win32 implementation for mutex/cond/thread functions
 *
 * Copyright Red Hat, Inc. 2010
 *
 * Author:
 *  Paolo Bonzini <pbonzini@redhat.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 *
 */

#include "qemu/osdep.h"
#include "qemu/thread.h"
#include "qemu/notify.h"
#include "qemu-thread-common.h"
#include "qemu/bitmap.h"
#include "qemu/host-utils.h"
#include <process.h>
#include <tlhelp32.h>

static bool name_threads;

typedef HRESULT (WINAPI *pSetThreadDescription) (HANDLE hThread,
                                                 PCWSTR lpThreadDescription);
static pSetThreadDescription SetThreadDescriptionFunc;
static HMODULE kernel32_module;

static bool load_set_thread_description(void)
{
    static gsize _init_once = 0;

    if (g_once_init_enter(&_init_once)) {
        kernel32_module = LoadLibrary("kernel32.dll");
        if (kernel32_module) {
            SetThreadDescriptionFunc =
                (pSetThreadDescription)GetProcAddress(kernel32_module,
                                                      "SetThreadDescription");
            if (!SetThreadDescriptionFunc) {
                FreeLibrary(kernel32_module);
            }
        }
        g_once_init_leave(&_init_once, 1);
    }

    return !!SetThreadDescriptionFunc;
}

void qemu_thread_naming(bool enable)
{
    name_threads = enable;

    if (enable && !load_set_thread_description()) {
        fprintf(stderr, "qemu: thread naming not supported on this host\n");
        name_threads = false;
    }
}

static void error_exit(int err, const char *msg)
{
    char *pstr;

    FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER,
                  NULL, err, 0, (LPTSTR)&pstr, 2, NULL);
    fprintf(stderr, "qemu: %s: %s\n", msg, pstr);
    LocalFree(pstr);
    abort();
}

void qemu_mutex_init(QemuMutex *mutex)
{
    InitializeSRWLock(&mutex->lock);
    qemu_mutex_post_init(mutex);
}

void qemu_mutex_destroy(QemuMutex *mutex)
{
    assert(mutex->initialized);
    mutex->initialized = false;
    InitializeSRWLock(&mutex->lock);
}

void qemu_mutex_lock_impl(QemuMutex *mutex, const char *file, const int line)
{
    assert(mutex->initialized);
    qemu_mutex_pre_lock(mutex, file, line);
    AcquireSRWLockExclusive(&mutex->lock);
    qemu_mutex_post_lock(mutex, file, line);
}

int qemu_mutex_trylock_impl(QemuMutex *mutex, const char *file, const int line)
{
    int owned;

    assert(mutex->initialized);
    owned = TryAcquireSRWLockExclusive(&mutex->lock);
    if (owned) {
        qemu_mutex_post_lock(mutex, file, line);
        return 0;
    }
    return -EBUSY;
}

void qemu_mutex_unlock_impl(QemuMutex *mutex, const char *file, const int line)
{
    assert(mutex->initialized);
    qemu_mutex_pre_unlock(mutex, file, line);
    ReleaseSRWLockExclusive(&mutex->lock);
}

void qemu_rec_mutex_init(QemuRecMutex *mutex)
{
    InitializeCriticalSection(&mutex->lock);
    mutex->initialized = true;
}

void qemu_rec_mutex_destroy(QemuRecMutex *mutex)
{
    assert(mutex->initialized);
    mutex->initialized = false;
    DeleteCriticalSection(&mutex->lock);
}

void qemu_rec_mutex_lock_impl(QemuRecMutex *mutex, const char *file, int line)
{
    assert(mutex->initialized);
    EnterCriticalSection(&mutex->lock);
}

int qemu_rec_mutex_trylock_impl(QemuRecMutex *mutex, const char *file, int line)
{
    assert(mutex->initialized);
    return !TryEnterCriticalSection(&mutex->lock);
}

void qemu_rec_mutex_unlock_impl(QemuRecMutex *mutex, const char *file, int line)
{
    assert(mutex->initialized);
    LeaveCriticalSection(&mutex->lock);
}

void qemu_cond_init(QemuCond *cond)
{
    memset(cond, 0, sizeof(*cond));
    InitializeConditionVariable(&cond->var);
    cond->initialized = true;
}

void qemu_cond_destroy(QemuCond *cond)
{
    assert(cond->initialized);
    cond->initialized = false;
    InitializeConditionVariable(&cond->var);
}

void qemu_cond_signal(QemuCond *cond)
{
    assert(cond->initialized);
    WakeConditionVariable(&cond->var);
}

void qemu_cond_broadcast(QemuCond *cond)
{
    assert(cond->initialized);
    WakeAllConditionVariable(&cond->var);
}

void qemu_cond_wait_impl(QemuCond *cond, QemuMutex *mutex, const char *file, const int line)
{
    assert(cond->initialized);
    qemu_mutex_pre_unlock(mutex, file, line);
    SleepConditionVariableSRW(&cond->var, &mutex->lock, INFINITE, 0);
    qemu_mutex_post_lock(mutex, file, line);
}

bool qemu_cond_timedwait_impl(QemuCond *cond, QemuMutex *mutex, int ms,
                              const char *file, const int line)
{
    int rc = 0;

    assert(cond->initialized);
    trace_qemu_mutex_unlock(mutex, file, line);
    if (!SleepConditionVariableSRW(&cond->var, &mutex->lock, ms, 0)) {
        rc = GetLastError();
    }
    trace_qemu_mutex_locked(mutex, file, line);
    if (rc && rc != ERROR_TIMEOUT) {
        error_exit(rc, __func__);
    }
    return rc != ERROR_TIMEOUT;
}

void qemu_sem_init(QemuSemaphore *sem, int init)
{
    /* Manual reset.  */
    sem->sema = CreateSemaphore(NULL, init, LONG_MAX, NULL);
    sem->initialized = true;
}

void qemu_sem_destroy(QemuSemaphore *sem)
{
    assert(sem->initialized);
    sem->initialized = false;
    CloseHandle(sem->sema);
}

void qemu_sem_post(QemuSemaphore *sem)
{
    assert(sem->initialized);
    ReleaseSemaphore(sem->sema, 1, NULL);
}

int qemu_sem_timedwait(QemuSemaphore *sem, int ms)
{
    int rc;

    assert(sem->initialized);
    rc = WaitForSingleObject(sem->sema, ms);
    if (rc == WAIT_OBJECT_0) {
        return 0;
    }
    if (rc != WAIT_TIMEOUT) {
        error_exit(GetLastError(), __func__);
    }
    return -1;
}

void qemu_sem_wait(QemuSemaphore *sem)
{
    assert(sem->initialized);
    if (WaitForSingleObject(sem->sema, INFINITE) != WAIT_OBJECT_0) {
        error_exit(GetLastError(), __func__);
    }
}

struct QemuThreadData {
    /* Passed to win32_start_routine.  */
    void             *(*start_routine)(void *);
    void             *arg;
    short             mode;
    NotifierList      exit;

    /* Only used for joinable threads. */
    bool              exited;
    void             *ret;
    CRITICAL_SECTION  cs;
};

static bool atexit_registered;
static NotifierList main_thread_exit;

static __thread QemuThreadData *qemu_thread_data;

static void run_main_thread_exit(void)
{
    notifier_list_notify(&main_thread_exit, NULL);
}

void qemu_thread_atexit_add(Notifier *notifier)
{
    if (!qemu_thread_data) {
        if (!atexit_registered) {
            atexit_registered = true;
            atexit(run_main_thread_exit);
        }
        notifier_list_add(&main_thread_exit, notifier);
    } else {
        notifier_list_add(&qemu_thread_data->exit, notifier);
    }
}

void qemu_thread_atexit_remove(Notifier *notifier)
{
    notifier_remove(notifier);
}

/*
 * Exclusive core, set up by qemu_exclusive_core_init(). Two mechanisms:
 *
 * CPU Sets (Windows 10 and later, preferred): the process default CPU sets
 * leave out the reserved core, so every thread of the process avoids it,
 * including threads created by drivers and other libraries. The vCPU thread
 * selects the core's own CPU set. Unlike hard affinity this is a scheduling
 * preference the system honours in normal operation rather than an absolute
 * guarantee. Define XEMU_EXCLUSIVE_CORE_HARD_AFFINITY to skip it.
 *
 * Hard affinity (fallback): Windows threads inherit the *process* affinity
 * rather than their creator's, and a thread's mask must be a subset of the
 * process mask, so the process keeps the reserved CPU. qemu_thread_create()
 * applies the "everything but the reserved core" mask before a new thread
 * first runs. Threads created elsewhere can still use the reserved CPU.
 */
static DWORD_PTR exclusive_cpu_mask;     /* lowest logical CPU of the core */
static DWORD_PTR exclusive_others_mask;  /* hard affinity mode only */
static ULONG exclusive_cpuset_id;        /* CPU Sets mode only */
static bool exclusive_use_cpusets;
static int exclusive_claimed;

typedef BOOL (WINAPI *pGetSystemCpuSetInformation)(void *Information,
                                                   ULONG BufferLength,
                                                   PULONG ReturnedLength,
                                                   HANDLE Process,
                                                   ULONG Flags);
typedef BOOL (WINAPI *pSetProcessDefaultCpuSets)(HANDLE Process,
                                                 const ULONG *CpuSetIds,
                                                 ULONG CpuSetIdCount);
typedef BOOL (WINAPI *pSetThreadSelectedCpuSets)(HANDLE Thread,
                                                 const ULONG *CpuSetIds,
                                                 ULONG CpuSetIdCount);
static pGetSystemCpuSetInformation GetSystemCpuSetInformationFunc;
static pSetProcessDefaultCpuSets SetProcessDefaultCpuSetsFunc;
static pSetThreadSelectedCpuSets SetThreadSelectedCpuSetsFunc;

/* Looked up at run time so the binary still starts on older Windows. */
G_GNUC_UNUSED static bool load_cpu_sets_api(void)
{
    static gsize _init_once = 0;

    if (g_once_init_enter(&_init_once)) {
        HMODULE k32 = GetModuleHandleA("kernel32.dll");

        if (k32) {
            GetSystemCpuSetInformationFunc = (pGetSystemCpuSetInformation)(void *)
                GetProcAddress(k32, "GetSystemCpuSetInformation");
            SetProcessDefaultCpuSetsFunc = (pSetProcessDefaultCpuSets)(void *)
                GetProcAddress(k32, "SetProcessDefaultCpuSets");
            SetThreadSelectedCpuSetsFunc = (pSetThreadSelectedCpuSets)(void *)
                GetProcAddress(k32, "SetThreadSelectedCpuSets");
        }
        g_once_init_leave(&_init_once, 1);
    }

    return GetSystemCpuSetInformationFunc && SetProcessDefaultCpuSetsFunc &&
           SetThreadSelectedCpuSetsFunc;
}

static unsigned __stdcall win32_start_routine(void *arg)
{
    QemuThreadData *data = (QemuThreadData *) arg;
    void *(*start_routine)(void *) = data->start_routine;
    void *thread_arg = data->arg;

    qemu_thread_data = data;
    qemu_thread_exit(start_routine(thread_arg));
    abort();
}

void qemu_thread_exit(void *arg)
{
    QemuThreadData *data = qemu_thread_data;

    notifier_list_notify(&data->exit, NULL);
    if (data->mode == QEMU_THREAD_JOINABLE) {
        data->ret = arg;
        EnterCriticalSection(&data->cs);
        data->exited = true;
        LeaveCriticalSection(&data->cs);
    } else {
        g_free(data);
    }
    _endthreadex(0);
}

void *qemu_thread_join(QemuThread *thread)
{
    QemuThreadData *data;
    void *ret;
    HANDLE handle;

    data = thread->data;
    if (data->mode == QEMU_THREAD_DETACHED) {
        return NULL;
    }

    /*
     * Because multiple copies of the QemuThread can exist via
     * qemu_thread_get_self, we need to store a value that cannot
     * leak there.  The simplest, non racy way is to store the TID,
     * discard the handle that _beginthreadex gives back, and
     * get another copy of the handle here.
     */
    handle = qemu_thread_get_handle(thread);
    if (handle) {
        WaitForSingleObject(handle, INFINITE);
        CloseHandle(handle);
    }
    ret = data->ret;
    DeleteCriticalSection(&data->cs);
    g_free(data);
    return ret;
}

static bool set_thread_description(HANDLE h, const char *name)
{
    HRESULT hr;
    g_autofree wchar_t *namew = NULL;

    if (!load_set_thread_description()) {
        return false;
    }

    namew = g_utf8_to_utf16(name, -1, NULL, NULL, NULL);
    if (!namew) {
        return false;
    }

    hr = SetThreadDescriptionFunc(h, namew);

    return SUCCEEDED(hr);
}

void qemu_thread_create(QemuThread *thread, const char *name,
                       void *(*start_routine)(void *),
                       void *arg, int mode)
{
    HANDLE hThread;
    struct QemuThreadData *data;

    data = g_malloc(sizeof *data);
    data->start_routine = start_routine;
    data->arg = arg;
    data->mode = mode;
    data->exited = false;
    notifier_list_init(&data->exit);

    if (data->mode != QEMU_THREAD_DETACHED) {
        InitializeCriticalSection(&data->cs);
    }

    hThread = (HANDLE) _beginthreadex(NULL, 0, win32_start_routine,
                                      data, CREATE_SUSPENDED, &thread->tid);
    if (!hThread) {
        error_exit(GetLastError(), __func__);
    }
    if (name_threads && name && !set_thread_description(hThread, name)) {
        fprintf(stderr, "qemu: failed to set thread description: %s\n", name);
    }
    if (exclusive_others_mask &&
        !SetThreadAffinityMask(hThread, exclusive_others_mask)) {
        fprintf(stderr, "qemu: failed to keep thread off the exclusive core: "
                "%s\n", name ? name : "(unnamed)");
    }
    thread->data = data;
    if (ResumeThread(hThread) == (DWORD)-1) {
        error_exit(GetLastError(), __func__);
    }
    CloseHandle(hThread);
}

/*
 * Like qemu_thread_get_handle(), but with the access rights the affinity
 * calls need. An exited thread's ID can be reused, so never open one.
 */
static HANDLE open_thread_for_affinity(QemuThread *thread, DWORD access)
{
    QemuThreadData *data = thread->data;
    HANDLE handle = NULL;

    /* data is NULL for the main thread. */
    if (!data || thread->tid == GetCurrentThreadId()) {
        return OpenThread(access, FALSE, thread->tid);
    }
    if (data->mode == QEMU_THREAD_DETACHED) {
        return NULL; /* liveness cannot be checked */
    }

    EnterCriticalSection(&data->cs);
    if (!data->exited) {
        handle = OpenThread(access, FALSE, thread->tid);
    }
    LeaveCriticalSection(&data->cs);
    return handle;
}

/*
 * Affinity helpers. Only processor group 0 (up to 64 logical CPUs) is
 * supported. Like the pthread versions, they return a positive errno.
 */
int qemu_thread_set_affinity(QemuThread *thread, unsigned long *host_cpus,
                             unsigned long nbits)
{
    KAFFINITY mask = 0;
    unsigned long bit;
    HANDLE h;
    DWORD_PTR old;

    for (bit = find_first_bit(host_cpus, nbits); bit < nbits;
         bit = find_next_bit(host_cpus, nbits, bit + 1)) {
        if (bit >= sizeof(mask) * 8) {
            return EINVAL; /* would need another processor group */
        }
        mask |= (KAFFINITY)1 << bit;
    }
    if (!mask) {
        return EINVAL;
    }

    h = open_thread_for_affinity(thread, THREAD_SET_INFORMATION |
                                         THREAD_QUERY_INFORMATION);
    if (!h) {
        return ESRCH;
    }
    old = SetThreadAffinityMask(h, mask);
    CloseHandle(h);
    return old ? 0 : EINVAL;
}

int qemu_thread_get_affinity(QemuThread *thread, unsigned long **host_cpus,
                             unsigned long *nbits)
{
    GROUP_AFFINITY ga;
    unsigned long *map;
    HANDLE h;
    BOOL ok;
    int i;

    h = open_thread_for_affinity(thread, THREAD_QUERY_INFORMATION);
    if (!h) {
        return ESRCH;
    }
    ok = GetThreadGroupAffinity(h, &ga);
    CloseHandle(h);
    if (!ok) {
        return EINVAL;
    }

    *nbits = sizeof(ga.Mask) * 8;
    map = bitmap_new(*nbits);
    for (i = 0; i < *nbits; i++) {
        if ((ga.Mask >> i) & 1) {
            set_bit(i, map);
        }
    }
    *host_cpus = map;
    return 0;
}

/*
 * Move threads that already exist, such as call_rcu, to @mask. Returns the
 * number of threads that could not be moved.
 */
static int set_all_threads_affinity(DWORD_PTR mask)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = { .dwSize = sizeof(te) };
    BOOL more;
    int failed = 0;

    if (snap == INVALID_HANDLE_VALUE) {
        return 1;
    }
    for (more = Thread32First(snap, &te); more;
         more = Thread32Next(snap, &te)) {
        HANDLE h;

        if (te.th32OwnerProcessID != GetCurrentProcessId()) {
            continue;
        }
        h = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION,
                       FALSE, te.th32ThreadID);
        if (!h) {
            continue; /* most likely it has just exited */
        }
        if (!SetThreadAffinityMask(h, mask)) {
            DWORD code;

            /* A thread that has just exited is not a failure. */
            if (!GetExitCodeThread(h, &code) || code == STILL_ACTIVE) {
                failed++;
            }
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return failed;
}

/*
 * Find the CPU Set IDs of the logical CPUs in @others (up to 64, processor
 * group 0) and of the single logical CPU @cpu. Succeeds only if every CPU
 * was found, so the process never ends up with a partial set.
 *
 * SYSTEM_CPU_SET_INFORMATION is read by byte offset, like EfficiencyClass
 * below, because not every mingw header declares it. Layout: DWORD Size at
 * 0, DWORD Type at 4 (0 is CpuSetInformation), then the CpuSet member:
 * DWORD Id at 8, WORD Group at 12, BYTE LogicalProcessorIndex at 14.
 */
G_GNUC_UNUSED static bool query_cpuset_ids(DWORD_PTR others, DWORD_PTR cpu,
                             ULONG ids[64], ULONG *n_ids, ULONG *cpu_id)
{
    ULONG len = 0;
    BYTE *buf, *p;
    bool have_cpu = false;

    *n_ids = 0;
    if (!load_cpu_sets_api()) {
        return false;
    }
    GetSystemCpuSetInformationFunc(NULL, 0, &len, GetCurrentProcess(), 0);
    if (!len) {
        return false;
    }
    buf = g_malloc(len);
    if (!GetSystemCpuSetInformationFunc(buf, len, &len, GetCurrentProcess(),
                                        0)) {
        g_free(buf);
        return false;
    }

    for (p = buf; p + 20 <= buf + len; ) {
        DWORD size, type, id;
        WORD group;
        BYTE index;

        memcpy(&size, p, sizeof(size));
        memcpy(&type, p + 4, sizeof(type));
        if (size < 20 || size > (size_t)(buf + len - p)) {
            break;
        }
        if (type == 0) {
            memcpy(&id, p + 8, sizeof(id));
            memcpy(&group, p + 12, sizeof(group));
            index = p[14];
            if (group == 0 && index < sizeof(DWORD_PTR) * 8) {
                DWORD_PTR bit = (DWORD_PTR)1 << index;

                if (bit & cpu) {
                    *cpu_id = id;
                    have_cpu = true;
                } else if ((bit & others) && *n_ids < 64) {
                    ids[(*n_ids)++] = id;
                }
            }
        }
        p += size;
    }
    g_free(buf);
    return have_cpu && *n_ids == ctpop64(others);
}

/*
 * Size in KiB of the L3 cache shared by the logical CPUs in @core, or 0 if
 * unknown. @buf is a RelationCache result of @len bytes. Parts with
 * asymmetric L3 (for example dual-CCD Ryzen X3D, where one CCD has 3D
 * V-Cache) report different sizes per CCD.
 */
static DWORD l3_kib_of_core(DWORD_PTR core, const BYTE *buf, DWORD len)
{
    const BYTE *p;

    for (p = buf; p < buf + len; ) {
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e = (void *)p;

        if (e->Relationship == RelationCache && e->Cache.Level == 3 &&
            e->Cache.GroupMask.Group == 0 &&
            (e->Cache.GroupMask.Mask & core)) {
            return e->Cache.CacheSize / 1024;
        }
        p += e->Size;
    }
    return 0;
}

int qemu_exclusive_core_init(void)
{
    DWORD len = 0;
    BYTE *buf, *p;
    DWORD_PTR proc, sys, best = 0, cpu, others;
    BYTE best_class = 0;
    BYTE *cache_buf = NULL;
    DWORD cache_len = 0, best_l3 = 0;
    const char *prefer = getenv("XEMU_EXCLUSIVE_CORE_PREFER");
    ULONG n_ids;

    if (exclusive_cpu_mask) {
        return -EALREADY;
    }
    if (GetActiveProcessorGroupCount() != 1) {
        return -ENOSYS; /* >64 logical CPUs: processor groups not handled */
    }

    GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len);
    if (!len) {
        return -ENOSYS;
    }
    buf = g_malloc(len);
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
            (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len) ||
        !GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys)) {
        g_free(buf);
        return -ENOSYS;
    }

    /*
     * Pick the best physical core fully inside our affinity: highest
     * EfficiencyClass (P-core on hybrid CPUs, all equal elsewhere), then
     * largest L3 (the 3D V-Cache CCD of a dual-CCD Ryzen X3D; everywhere else
     * the L3 is shared by all cores and this is a tie), and on ties the last
     * one, since core 0 tends to receive the interrupts. Set
     * XEMU_EXCLUSIVE_CORE_PREFER=freq to ignore the L3 size.
     */
    if (!(prefer && !strcmp(prefer, "freq"))) {
        GetLogicalProcessorInformationEx(RelationCache, NULL, &cache_len);
        if (cache_len) {
            cache_buf = g_malloc(cache_len);
            if (!GetLogicalProcessorInformationEx(RelationCache,
                    (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)cache_buf,
                    &cache_len)) {
                g_free(cache_buf);
                cache_buf = NULL;
            }
        }
    }
    for (p = buf; p < buf + len; ) {
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e = (void *)p;
        DWORD_PTR m = e->Processor.GroupMask[0].Mask;
        /* EfficiencyClass: the byte after Flags; some mingw headers lack it */
        BYTE class = ((const BYTE *)&e->Processor)[1];

        if ((m & proc) == m) {
            DWORD l3 = cache_buf ? l3_kib_of_core(m, cache_buf, cache_len) : 0;

            if (!best || class > best_class ||
                (class == best_class && l3 >= best_l3)) {
                best = m;
                best_class = class;
                best_l3 = l3;
            }
        }
        p += e->Size;
    }
    g_free(buf);
    g_free(cache_buf);
    if (!best) {
        return -ENOENT;
    }

    cpu = best & (~best + 1);   /* lowest logical CPU of the core */
    others = proc & ~best;      /* everything outside the core */
    if (ctpop64(others) < EXCLUSIVE_CORE_MIN_OTHER_CPUS) {
        return -ENOSPC;
    }

#ifndef XEMU_EXCLUSIVE_CORE_HARD_AFFINITY
    /*
     * Preferred: leave the core out of the process default CPU sets. It
     * reaches every thread, including ones this file never sees created, and
     * leaves the process affinity alone.
     */
    {
        ULONG ids[64], cpu_id;

        if (query_cpuset_ids(others, cpu, ids, &n_ids, &cpu_id) &&
            SetProcessDefaultCpuSetsFunc(GetCurrentProcess(), ids, n_ids)) {
            exclusive_cpuset_id = cpu_id;
            exclusive_use_cpusets = true;
            exclusive_cpu_mask = cpu; /* last: its being set means ready */
            fprintf(stderr, "qemu: exclusive core: CPU %d (L3 %lu KiB)\n",
                    ctz64(cpu), (unsigned long)best_l3);
            return 0;
        }
    }
#endif

    /*
     * Fallback: hard affinity. A thread's affinity must be a subset of the
     * process mask, so the process keeps 'cpu' (for the vCPU thread) but
     * drops its siblings.
     */
    if (!SetProcessAffinityMask(GetCurrentProcess(), others | cpu)) {
        return -EPERM;
    }
    if (!SetThreadAffinityMask(GetCurrentThread(), others)) {
        SetProcessAffinityMask(GetCurrentProcess(), proc); /* undo */
        return -EINVAL;
    }
    n_ids = set_all_threads_affinity(others);
    if (n_ids) {
        /*
         * An existing thread may still be eligible for the reserved CPU, so
         * the exclusion is incomplete. Undo it rather than report a
         * reservation we do not have: widen the process mask first (a
         * thread's mask must stay a subset of it), then every thread.
         */
        fprintf(stderr, "qemu: exclusive core: %lu existing thread(s) could "
                "not be moved off the reserved CPU; reservation undone\n",
                (unsigned long)n_ids);
        SetProcessAffinityMask(GetCurrentProcess(), proc);
        set_all_threads_affinity(proc);
        return -EIO;
    }
    exclusive_others_mask = others;
    exclusive_cpu_mask = cpu;
    fprintf(stderr, "qemu: exclusive core: CPU %d (L3 %lu KiB)\n",
            ctz64(cpu), (unsigned long)best_l3);
    return 0;
}

int qemu_thread_use_exclusive_core(void)
{
    BOOL ok;

    if (!exclusive_cpu_mask) {
        return -ENOENT;
    }
    if (qatomic_xchg(&exclusive_claimed, 1)) {
        return -EBUSY; /* one thread only */
    }
    if (exclusive_use_cpusets) {
        ok = SetThreadSelectedCpuSetsFunc(GetCurrentThread(),
                                          &exclusive_cpuset_id, 1);
    } else {
        ok = SetThreadAffinityMask(GetCurrentThread(),
                                   exclusive_cpu_mask) != 0;
    }
    if (!ok) {
        qatomic_set(&exclusive_claimed, 0);
        return -EINVAL;
    }
    return 0;
}

void qemu_thread_get_self(QemuThread *thread)
{
    thread->data = qemu_thread_data;
    thread->tid = GetCurrentThreadId();
}

HANDLE qemu_thread_get_handle(QemuThread *thread)
{
    QemuThreadData *data;
    HANDLE handle;

    data = thread->data;
    if (data->mode == QEMU_THREAD_DETACHED) {
        return NULL;
    }

    EnterCriticalSection(&data->cs);
    if (!data->exited) {
        handle = OpenThread(SYNCHRONIZE | THREAD_SUSPEND_RESUME |
                            THREAD_SET_CONTEXT, FALSE, thread->tid);
    } else {
        handle = NULL;
    }
    LeaveCriticalSection(&data->cs);
    return handle;
}

bool qemu_thread_is_self(QemuThread *thread)
{
    return GetCurrentThreadId() == thread->tid;
}

/*
 * Wrappers around mutex/cond/thread functions
 *
 * Copyright Red Hat, Inc. 2009
 *
 * Author:
 *  Marcelo Tosatti <mtosatti@redhat.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 *
 */
#include "qemu/osdep.h"
#include "qemu/thread.h"
#include "qemu/atomic.h"
#include "qemu/notify.h"
#include "qemu-thread-common.h"
#include "qemu/tsan.h"
#include "qemu/bitmap.h"
#include "qemu/cutils.h"

#ifdef __linux__
#include <dirent.h>
#endif

#ifdef CONFIG_PTHREAD_SET_NAME_NP
#include <pthread_np.h>
#endif

static bool name_threads;

void qemu_thread_naming(bool enable)
{
    name_threads = enable;

#if !defined CONFIG_PTHREAD_SETNAME_NP_W_TID && \
    !defined CONFIG_PTHREAD_SETNAME_NP_WO_TID && \
    !defined CONFIG_PTHREAD_SET_NAME_NP
    /* This is a debugging option, not fatal */
    if (enable) {
        fprintf(stderr, "qemu: thread naming not supported on this host\n");
    }
#endif
}

static void error_exit(int err, const char *msg)
{
    fprintf(stderr, "qemu: %s: %s\n", msg, strerror(err));
    abort();
}

static inline clockid_t qemu_timedwait_clockid(void)
{
#ifdef CONFIG_PTHREAD_CONDATTR_SETCLOCK
    return CLOCK_MONOTONIC;
#else
    return CLOCK_REALTIME;
#endif
}

static void compute_abs_deadline(struct timespec *ts, int ms)
{
    clock_gettime(qemu_timedwait_clockid(), ts);
    ts->tv_nsec += (ms % 1000) * 1000000;
    ts->tv_sec += ms / 1000;
    if (ts->tv_nsec >= 1000000000) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000;
    }
}

void qemu_mutex_init(QemuMutex *mutex)
{
    int err;

    err = pthread_mutex_init(&mutex->lock, NULL);
    if (err)
        error_exit(err, __func__);
    qemu_mutex_post_init(mutex);
}

void qemu_mutex_destroy(QemuMutex *mutex)
{
    int err;

    assert(mutex->initialized);
    mutex->initialized = false;
    err = pthread_mutex_destroy(&mutex->lock);
    if (err)
        error_exit(err, __func__);
}

void qemu_mutex_lock_impl(QemuMutex *mutex, const char *file, const int line)
{
    int err;

    assert(mutex->initialized);
    qemu_mutex_pre_lock(mutex, file, line);
    err = pthread_mutex_lock(&mutex->lock);
    if (err)
        error_exit(err, __func__);
    qemu_mutex_post_lock(mutex, file, line);
}

int qemu_mutex_trylock_impl(QemuMutex *mutex, const char *file, const int line)
{
    int err;

    assert(mutex->initialized);
    err = pthread_mutex_trylock(&mutex->lock);
    if (err == 0) {
        qemu_mutex_post_lock(mutex, file, line);
        return 0;
    }
    if (err != EBUSY) {
        error_exit(err, __func__);
    }
    return -EBUSY;
}

void qemu_mutex_unlock_impl(QemuMutex *mutex, const char *file, const int line)
{
    int err;

    assert(mutex->initialized);
    qemu_mutex_pre_unlock(mutex, file, line);
    err = pthread_mutex_unlock(&mutex->lock);
    if (err)
        error_exit(err, __func__);
}

void qemu_rec_mutex_init(QemuRecMutex *mutex)
{
    int err;
    pthread_mutexattr_t attr;

    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    err = pthread_mutex_init(&mutex->m.lock, &attr);
    pthread_mutexattr_destroy(&attr);
    if (err) {
        error_exit(err, __func__);
    }
    mutex->m.initialized = true;
}

void qemu_rec_mutex_destroy(QemuRecMutex *mutex)
{
    qemu_mutex_destroy(&mutex->m);
}

void qemu_rec_mutex_lock_impl(QemuRecMutex *mutex, const char *file, int line)
{
    qemu_mutex_lock_impl(&mutex->m, file, line);
}

int qemu_rec_mutex_trylock_impl(QemuRecMutex *mutex, const char *file, int line)
{
    return qemu_mutex_trylock_impl(&mutex->m, file, line);
}

void qemu_rec_mutex_unlock_impl(QemuRecMutex *mutex, const char *file, int line)
{
    qemu_mutex_unlock_impl(&mutex->m, file, line);
}

void qemu_cond_init(QemuCond *cond)
{
    pthread_condattr_t attr;
    int err;

    err = pthread_condattr_init(&attr);
    if (err) {
        error_exit(err, __func__);
    }
#ifdef CONFIG_PTHREAD_CONDATTR_SETCLOCK
    err = pthread_condattr_setclock(&attr, qemu_timedwait_clockid());
    if (err) {
        error_exit(err, __func__);
    }
#endif
    err = pthread_cond_init(&cond->cond, &attr);
    if (err) {
        error_exit(err, __func__);
    }
    err = pthread_condattr_destroy(&attr);
    if (err) {
        error_exit(err, __func__);
    }
    cond->initialized = true;
}

void qemu_cond_destroy(QemuCond *cond)
{
    int err;

    assert(cond->initialized);
    cond->initialized = false;
    err = pthread_cond_destroy(&cond->cond);
    if (err)
        error_exit(err, __func__);
}

void qemu_cond_signal(QemuCond *cond)
{
    int err;

    assert(cond->initialized);
    err = pthread_cond_signal(&cond->cond);
    if (err)
        error_exit(err, __func__);
}

void qemu_cond_broadcast(QemuCond *cond)
{
    int err;

    assert(cond->initialized);
    err = pthread_cond_broadcast(&cond->cond);
    if (err)
        error_exit(err, __func__);
}

void qemu_cond_wait_impl(QemuCond *cond, QemuMutex *mutex, const char *file, const int line)
{
    int err;

    assert(cond->initialized);
    qemu_mutex_pre_unlock(mutex, file, line);
    err = pthread_cond_wait(&cond->cond, &mutex->lock);
    qemu_mutex_post_lock(mutex, file, line);
    if (err)
        error_exit(err, __func__);
}

static bool TSA_NO_TSA
qemu_cond_timedwait_ts(QemuCond *cond, QemuMutex *mutex, struct timespec *ts,
                       const char *file, const int line)
{
    int err;

    assert(cond->initialized);
    trace_qemu_mutex_unlock(mutex, file, line);
    err = pthread_cond_timedwait(&cond->cond, &mutex->lock, ts);
    trace_qemu_mutex_locked(mutex, file, line);
    if (err && err != ETIMEDOUT) {
        error_exit(err, __func__);
    }
    return err != ETIMEDOUT;
}

bool qemu_cond_timedwait_impl(QemuCond *cond, QemuMutex *mutex, int ms,
                              const char *file, const int line)
{
    struct timespec ts;

    compute_abs_deadline(&ts, ms);
    return qemu_cond_timedwait_ts(cond, mutex, &ts, file, line);
}

void qemu_sem_init(QemuSemaphore *sem, int init)
{
    qemu_mutex_init(&sem->mutex);
    qemu_cond_init(&sem->cond);

    if (init < 0) {
        error_exit(EINVAL, __func__);
    }
    sem->count = init;
}

void qemu_sem_destroy(QemuSemaphore *sem)
{
    qemu_cond_destroy(&sem->cond);
    qemu_mutex_destroy(&sem->mutex);
}

void qemu_sem_post(QemuSemaphore *sem)
{
    qemu_mutex_lock(&sem->mutex);
    if (sem->count == UINT_MAX) {
        error_exit(EINVAL, __func__);
    } else {
        sem->count++;
        qemu_cond_signal(&sem->cond);
    }
    qemu_mutex_unlock(&sem->mutex);
}

int qemu_sem_timedwait(QemuSemaphore *sem, int ms)
{
    bool rc = true;
    struct timespec ts;

    compute_abs_deadline(&ts, ms);
    qemu_mutex_lock(&sem->mutex);
    while (sem->count == 0) {
        if (ms == 0) {
            rc = false;
        } else {
            rc = qemu_cond_timedwait_ts(&sem->cond, &sem->mutex, &ts,
                                        __FILE__, __LINE__);
        }
        if (!rc) { /* timeout */
            break;
        }
    }
    if (rc) {
        --sem->count;
    }
    qemu_mutex_unlock(&sem->mutex);
    return (rc ? 0 : -1);
}

void qemu_sem_wait(QemuSemaphore *sem)
{
    qemu_mutex_lock(&sem->mutex);
    while (sem->count == 0) {
        qemu_cond_wait(&sem->cond, &sem->mutex);
    }
    --sem->count;
    qemu_mutex_unlock(&sem->mutex);
}

static __thread NotifierList thread_exit;

/*
 * Note that in this implementation you can register a thread-exit
 * notifier for the main thread, but it will never be called.
 * This is OK because main thread exit can only happen when the
 * entire process is exiting, and the API allows notifiers to not
 * be called on process exit.
 */
void qemu_thread_atexit_add(Notifier *notifier)
{
    notifier_list_add(&thread_exit, notifier);
}

void qemu_thread_atexit_remove(Notifier *notifier)
{
    notifier_remove(notifier);
}

static void qemu_thread_atexit_notify(void *arg)
{
    /*
     * Called when non-main thread exits (via qemu_thread_exit()
     * or by returning from its start routine.)
     */
    notifier_list_notify(&thread_exit, NULL);
}

#if defined(CONFIG_PTHREAD_AFFINITY_NP) && defined(__linux__)

/*
 * State of the exclusive core, written once by qemu_exclusive_core_init().
 * exclusive_others is published last and is never freed, so a non-NULL
 * value means every other field is valid.
 */
static int exclusive_cpu = -1;              /* CPU claimed by the vCPU thread */
static unsigned long exclusive_nbits;
static unsigned long *exclusive_core;       /* the CPU plus its SMT siblings */
static unsigned long *exclusive_others;     /* allowed CPUs outside the core */
static int exclusive_claimed;

/* True only in the thread that claimed the core. */
static __thread bool exclusive_claimant;

static inline bool exclusive_core_is_claimant(void)
{
    return exclusive_claimant;
}

/*
 * Linux threads inherit their creator's affinity. Once the vCPU thread has
 * claimed the core, every thread it creates would be pinned to that single
 * CPU. A thread created by the claimant calls this first thing: take the
 * core out of the inherited mask.
 *
 * Only threads created by the claimant do this. A thread created by anyone
 * else inherits a mask that was already cleared at init, or one that was set
 * on purpose (for example a ThreadContext's), and that explicit placement
 * is left alone.
 */
static void exclusive_core_leave_self(void)
{
    QemuThread self;
    unsigned long *cur = NULL, nbits = 0;

    if (!qatomic_load_acquire(&exclusive_others)) {
        return;
    }
    qemu_thread_get_self(&self);
    if (qemu_thread_get_affinity(&self, &cur, &nbits)) {
        return;
    }
    if (nbits >= exclusive_nbits &&
        bitmap_intersects(cur, exclusive_core, exclusive_nbits)) {
        bitmap_andnot(cur, cur, exclusive_core, exclusive_nbits);
        if (bitmap_empty(cur, exclusive_nbits)) {
            bitmap_copy(cur, exclusive_others, exclusive_nbits);
        }
        qemu_thread_set_affinity(&self, cur, exclusive_nbits);
    }
    g_free(cur);
}

#else

static inline bool exclusive_core_is_claimant(void)
{
    return false;
}

static inline void exclusive_core_leave_self(void)
{
}

#endif

typedef struct {
    void *(*start_routine)(void *);
    void *arg;
    char *name;
    bool leave_exclusive_core; /* creator was the exclusive core's claimant */
} QemuThreadArgs;

static void *qemu_thread_start(void *args)
{
    QemuThreadArgs *qemu_thread_args = args;
    void *(*start_routine)(void *) = qemu_thread_args->start_routine;
    void *arg = qemu_thread_args->arg;
    void *r;

    if (qemu_thread_args->leave_exclusive_core) {
        exclusive_core_leave_self();
    }

    /* Attempt to set the threads name; note that this is for debug, so
     * we're not going to fail if we can't set it.
     */
    if (name_threads && qemu_thread_args->name) {
# if defined(CONFIG_PTHREAD_SETNAME_NP_W_TID)
        pthread_setname_np(pthread_self(), qemu_thread_args->name);
# elif defined(CONFIG_PTHREAD_SETNAME_NP_WO_TID)
        pthread_setname_np(qemu_thread_args->name);
# elif defined(CONFIG_PTHREAD_SET_NAME_NP)
        pthread_set_name_np(pthread_self(), qemu_thread_args->name);
# endif
    }
    QEMU_TSAN_ANNOTATE_THREAD_NAME(qemu_thread_args->name);
    g_free(qemu_thread_args->name);
    g_free(qemu_thread_args);

    /*
     * GCC 11 with glibc 2.17 on PowerPC reports
     *
     * qemu-thread-posix.c:540:5: error: ‘__sigsetjmp’ accessing 656 bytes
     *   in a region of size 528 [-Werror=stringop-overflow=]
     * 540 |     pthread_cleanup_push(qemu_thread_atexit_notify, NULL);
     *     |     ^~~~~~~~~~~~~~~~~~~~
     *
     * which is clearly nonsense.
     */
#pragma GCC diagnostic push
#ifndef __clang__
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif

    pthread_cleanup_push(qemu_thread_atexit_notify, NULL);
    r = start_routine(arg);
    pthread_cleanup_pop(1);

#pragma GCC diagnostic pop

    return r;
}

void qemu_thread_create(QemuThread *thread, const char *name,
                       void *(*start_routine)(void*),
                       void *arg, int mode)
{
    sigset_t set, oldset;
    int err;
    pthread_attr_t attr;
    QemuThreadArgs *qemu_thread_args;

    err = pthread_attr_init(&attr);
    if (err) {
        error_exit(err, __func__);
    }

    if (mode == QEMU_THREAD_DETACHED) {
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    }

    /* Leave signal handling to the iothread.  */
    sigfillset(&set);
    /* Blocking the signals can result in undefined behaviour. */
    sigdelset(&set, SIGSEGV);
    sigdelset(&set, SIGFPE);
    sigdelset(&set, SIGILL);
    /* TODO avoid SIGBUS loss on macOS */
    pthread_sigmask(SIG_SETMASK, &set, &oldset);

    qemu_thread_args = g_new0(QemuThreadArgs, 1);
    qemu_thread_args->leave_exclusive_core = exclusive_core_is_claimant();
    qemu_thread_args->name = g_strdup(name);
    qemu_thread_args->start_routine = start_routine;
    qemu_thread_args->arg = arg;

    err = pthread_create(&thread->thread, &attr,
                         qemu_thread_start, qemu_thread_args);

    if (err)
        error_exit(err, __func__);

    pthread_sigmask(SIG_SETMASK, &oldset, NULL);

    pthread_attr_destroy(&attr);
}

int qemu_thread_set_affinity(QemuThread *thread, unsigned long *host_cpus,
                             unsigned long nbits)
{
#if defined(CONFIG_PTHREAD_AFFINITY_NP)
    const size_t setsize = CPU_ALLOC_SIZE(nbits);
    unsigned long value;
    cpu_set_t *cpuset;
    int err;

    cpuset = CPU_ALLOC(nbits);
    g_assert(cpuset);

    CPU_ZERO_S(setsize, cpuset);
    value = find_first_bit(host_cpus, nbits);
    while (value < nbits) {
        CPU_SET_S(value, setsize, cpuset);
        value = find_next_bit(host_cpus, nbits, value + 1);
    }

    err = pthread_setaffinity_np(thread->thread, setsize, cpuset);
    CPU_FREE(cpuset);
    return err;
#else
    return -ENOSYS;
#endif
}

int qemu_thread_get_affinity(QemuThread *thread, unsigned long **host_cpus,
                             unsigned long *nbits)
{
#if defined(CONFIG_PTHREAD_AFFINITY_NP)
    unsigned long tmpbits;
    cpu_set_t *cpuset;
    size_t setsize;
    int i, err;

    tmpbits = CPU_SETSIZE;
    while (true) {
        setsize = CPU_ALLOC_SIZE(tmpbits);
        cpuset = CPU_ALLOC(tmpbits);
        g_assert(cpuset);

        err = pthread_getaffinity_np(thread->thread, setsize, cpuset);
        if (err) {
            CPU_FREE(cpuset);
            if (err != EINVAL) {
                return err;
            }
            tmpbits *= 2;
        } else {
            break;
        }
    }

    /* Convert the result into a proper bitmap. */
    *nbits = tmpbits;
    *host_cpus = bitmap_new(tmpbits);
    for (i = 0; i < tmpbits; i++) {
        if (CPU_ISSET_S(i, setsize, cpuset)) {
            set_bit(i, *host_cpus);
        }
    }
    CPU_FREE(cpuset);
    return 0;
#else
    return -ENOSYS;
#endif
}

#if defined(CONFIG_PTHREAD_AFFINITY_NP) && defined(__linux__)

/* Parse a sysfs cpulist such as "0-3,8" into a new bitmap, or NULL. */
static unsigned long *read_cpulist(const char *path, unsigned long nbits)
{
    char buf[1024];
    const char *s = buf;
    unsigned long *map;
    FILE *f = fopen(path, "r");

    if (!f) {
        return NULL;
    }
    if (!fgets(buf, sizeof(buf), f)) {
        fclose(f);
        return NULL;
    }
    fclose(f);

    map = bitmap_new(nbits);
    while (*s && *s != '\n') {
        unsigned a, b;
        int n;

        if (sscanf(s, "%u-%u%n", &a, &b, &n) != 2) {
            if (sscanf(s, "%u%n", &a, &n) != 1) {
                break;
            }
            b = a;
        }
        for (; a <= b && a < nbits; a++) {
            set_bit(a, map);
        }
        s += n;
        if (*s == ',') {
            s++;
        }
    }
    return map;
}

/* Read one numeric attribute of a CPU from sysfs, or 0 if unavailable. */
static unsigned long read_cpu_attr(int cpu, const char *attr)
{
    char path[128];
    unsigned long value = 0;
    FILE *f;

    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/%s", cpu, attr);
    f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%lu", &value) != 1) {
            value = 0;
        }
        fclose(f);
    }
    return value;
}

/*
 * Size in KiB of the L3 cache this CPU uses, or 0 if unknown. Parts with
 * asymmetric L3 (for example dual-CCD Ryzen X3D, where one CCD has 3D V-Cache)
 * report different sizes per CCD.
 */
static unsigned long read_cpu_l3_kib(int cpu)
{
    int idx;

    for (idx = 0; idx < 8; idx++) {
        char attr[64], path[128], unit = 'K';
        unsigned long size = 0;
        FILE *f;
        int n;

        snprintf(attr, sizeof(attr), "cache/index%d/level", idx);
        if (read_cpu_attr(cpu, attr) != 3) {
            continue;
        }
        snprintf(path, sizeof(path),
                 "/sys/devices/system/cpu/cpu%d/cache/index%d/size", cpu, idx);
        f = fopen(path, "r");
        if (!f) {
            continue;
        }
        n = fscanf(f, "%lu%c", &size, &unit);
        fclose(f);
        if (n < 1) {
            continue;
        }
        if (n == 2 && unit == 'M') {
            size *= 1024;
        } else if (n == 2 && unit == 'G') {
            size *= 1024 * 1024;
        }
        return size;
    }
    return 0;
}

/* A thread's affinity as it was before we touched it. */
typedef struct {
    int tid;
    cpu_set_t *orig;
} SavedAffinity;

/*
 * Take the CPUs in @core away from every existing thread of this process.
 * Some threads, such as call_rcu, are created before
 * qemu_exclusive_core_init() runs.
 *
 * Each thread keeps whatever narrower affinity it had; only a thread left
 * with no CPU at all is given @fallback. Threads that do not touch @core are
 * not modified. The original mask of every thread that was modified is
 * appended to @saved so the change can be undone.
 */
static int exclude_core_from_threads(const unsigned long *core,
                                     const unsigned long *fallback,
                                     unsigned long nbits, GArray *saved)
{
    const size_t setsize = CPU_ALLOC_SIZE(nbits);
    struct dirent *de;
    DIR *dir = opendir("/proc/self/task");
    int ret = 0;

    if (!dir) {
        return -errno;
    }

    while ((de = readdir(dir))) {
        SavedAffinity sa;
        cpu_set_t *next;
        unsigned long bit;
        bool touches_core = false, any_left = false;
        int err = 0;

        if (qemu_strtoi(de->d_name, NULL, 10, &sa.tid) || sa.tid <= 0) {
            continue; /* "." and ".." */
        }

        sa.orig = CPU_ALLOC(nbits);
        g_assert(sa.orig);
        CPU_ZERO_S(setsize, sa.orig);
        if (sched_getaffinity(sa.tid, setsize, sa.orig)) {
            err = errno;
            CPU_FREE(sa.orig);
            if (err == ESRCH) {
                continue; /* the thread has exited */
            }
            ret = -err;
            break;
        }

        next = CPU_ALLOC(nbits);
        g_assert(next);
        CPU_ZERO_S(setsize, next);
        for (bit = 0; bit < nbits; bit++) {
            if (!CPU_ISSET_S(bit, setsize, sa.orig)) {
                continue;
            }
            if (test_bit(bit, core)) {
                touches_core = true;
            } else {
                CPU_SET_S(bit, setsize, next);
                any_left = true;
            }
        }
        if (!touches_core) {
            CPU_FREE(next);
            CPU_FREE(sa.orig);
            continue;
        }
        if (!any_left) {
            for (bit = find_first_bit(fallback, nbits); bit < nbits;
                 bit = find_next_bit(fallback, nbits, bit + 1)) {
                CPU_SET_S(bit, setsize, next);
            }
        }

        if (sched_setaffinity(sa.tid, setsize, next)) {
            err = errno;
        }
        CPU_FREE(next);
        if (err) {
            CPU_FREE(sa.orig);
            if (err == ESRCH) {
                continue;
            }
            ret = -err;
            break;
        }
        g_array_append_val(saved, sa); /* @saved now owns sa.orig */
    }
    closedir(dir);
    return ret;
}

static void restore_threads_affinity(GArray *saved, unsigned long nbits)
{
    const size_t setsize = CPU_ALLOC_SIZE(nbits);
    guint i;

    for (i = 0; i < saved->len; i++) {
        SavedAffinity *sa = &g_array_index(saved, SavedAffinity, i);

        sched_setaffinity(sa->tid, setsize, sa->orig);
    }
}

static void free_saved_affinity(GArray *saved)
{
    guint i;

    for (i = 0; i < saved->len; i++) {
        CPU_FREE(g_array_index(saved, SavedAffinity, i).orig);
    }
    g_array_free(saved, TRUE);
}

int qemu_exclusive_core_init(void)
{
    QemuThread self;
    unsigned long best_capacity = 0, best_freq = 0, best_l3 = 0;
    const char *prefer = getenv("XEMU_EXCLUSIVE_CORE_PREFER");
    bool use_l3 = !(prefer && !strcmp(prefer, "freq"));
    int best = -1;
    unsigned long *allowed = NULL, *pcores, nbits = 0;
    int cpu, ret = -ENOENT;

    if (qatomic_load_acquire(&exclusive_others)) {
        return -EALREADY;
    }

    qemu_thread_get_self(&self);
    if (qemu_thread_get_affinity(&self, &allowed, &nbits)) {
        return -EINVAL;
    }

    /* Only present on hybrid Intel CPUs: restrict the choice to P-cores. */
    pcores = read_cpulist("/sys/devices/cpu_core/cpus", nbits);

    /*
     * Take the best allowed CPU: highest reported capacity (ARM big.LITTLE
     * and similar), then largest L3 (the 3D V-Cache CCD of a dual-CCD Ryzen
     * X3D, whose L3 is bigger than the other CCD's; everywhere else the L3 is
     * shared by all cores and this is a tie), then highest maximum frequency.
     * Search from the top and keep the first of equals, since low CPU numbers
     * tend to receive the IRQs. Set XEMU_EXCLUSIVE_CORE_PREFER=freq to ignore
     * the L3 size and pick by frequency alone.
     */
    for (cpu = nbits - 1; cpu >= 0; cpu--) {
        unsigned long capacity, freq, l3;

        if (!test_bit(cpu, allowed) || (pcores && !test_bit(cpu, pcores))) {
            continue;
        }
        capacity = read_cpu_attr(cpu, "cpu_capacity");
        l3 = use_l3 ? read_cpu_l3_kib(cpu) : 0;
        freq = read_cpu_attr(cpu, "cpufreq/cpuinfo_max_freq");
        if (best < 0 || capacity > best_capacity ||
            (capacity == best_capacity &&
             (l3 > best_l3 || (l3 == best_l3 && freq > best_freq)))) {
            best = cpu;
            best_capacity = capacity;
            best_l3 = l3;
            best_freq = freq;
        }
    }

    if (best >= 0) {
        char path[128];
        unsigned long *siblings, *others;

        snprintf(path, sizeof(path),
                 "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list",
                 best);
        siblings = read_cpulist(path, nbits);
        if (siblings) {
            /* siblings includes best itself: the whole core goes away. */
            others = bitmap_new(nbits);
            bitmap_andnot(others, allowed, siblings, nbits);
            if (bitmap_count_one(others, nbits) <
                EXCLUSIVE_CORE_MIN_OTHER_CPUS) {
                ret = -ENOSPC;
            } else {
                GArray *saved = g_array_new(FALSE, FALSE,
                                            sizeof(SavedAffinity));

                ret = exclude_core_from_threads(siblings, others, nbits,
                                                saved);
                if (ret) {
                    /* Undo a partial change. */
                    restore_threads_affinity(saved, nbits);
                }
                free_saved_affinity(saved);
                if (!ret) {
                    exclusive_cpu = best;
                    exclusive_nbits = nbits;
                    exclusive_core = siblings;
                    siblings = NULL;
                    /* Publish last: it makes everything above visible. */
                    qatomic_store_release(&exclusive_others, others);
                    others = NULL;
                    fprintf(stderr, "qemu: exclusive core: CPU %d "
                            "(L3 %lu KiB)\n", best, best_l3);
                }
            }
            g_free(others);
            g_free(siblings);
        }
    }

    g_free(pcores);
    g_free(allowed);
    return ret;
}

int qemu_thread_use_exclusive_core(void)
{
    QemuThread self;
    unsigned long *map;
    int err;

    if (!qatomic_load_acquire(&exclusive_others)) {
        return -ENOENT;
    }
    if (qatomic_xchg(&exclusive_claimed, 1)) {
        return -EBUSY; /* one thread only */
    }
    map = bitmap_new(exclusive_nbits);
    set_bit(exclusive_cpu, map);
    qemu_thread_get_self(&self);
    err = qemu_thread_set_affinity(&self, map, exclusive_nbits);
    g_free(map);
    if (err) {
        qatomic_set(&exclusive_claimed, 0);
        return -abs(err);
    }
    exclusive_claimant = true;
    return 0;
}

#else /* no pthread affinity or not Linux */

int qemu_exclusive_core_init(void)
{
    return -ENOSYS;
}

int qemu_thread_use_exclusive_core(void)
{
    return -ENOSYS;
}

#endif

void qemu_thread_get_self(QemuThread *thread)
{
    thread->thread = pthread_self();
}

bool qemu_thread_is_self(QemuThread *thread)
{
   return pthread_equal(pthread_self(), thread->thread);
}

void qemu_thread_exit(void *retval)
{
    pthread_exit(retval);
}

void *qemu_thread_join(QemuThread *thread)
{
    int err;
    void *ret;

    err = pthread_join(thread->thread, &ret);
    if (err) {
        error_exit(err, __func__);
    }
    return ret;
}

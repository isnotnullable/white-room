/* SPDX-License-Identifier: MIT */
/* A few threads that wait for work and share it with the caller. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#  define _DEFAULT_SOURCE /* signal sets */
#  define _DARWIN_C_SOURCE
#endif
#include "ie/ie_platform.h"

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
typedef SRWLOCK lock;
typedef CONDITION_VARIABLE wake;
#  define LOCK_START   SRWLOCK_INIT
#  define SIGNAL_START CONDITION_VARIABLE_INIT
static void take(lock *l) { AcquireSRWLockExclusive(l); }
static bool take_free(lock *l) { return TryAcquireSRWLockExclusive(l) != 0; }
static void drop(lock *l) { ReleaseSRWLockExclusive(l); }
static void await(wake *s, lock *l) { SleepConditionVariableSRW(s, l, INFINITE, 0); }
static void wake_all(wake *s) { WakeAllConditionVariable(s); }
static int next_of(volatile long *v) { return (int)InterlockedIncrement(v) - 1; }
static int processors(void) { return (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS); }
#else
#  include <pthread.h>
#  include <signal.h>
#  include <unistd.h>
typedef pthread_mutex_t lock;
typedef pthread_cond_t wake;
#  define signal       wake_signal
#  define LOCK_START   PTHREAD_MUTEX_INITIALIZER
#  define SIGNAL_START PTHREAD_COND_INITIALIZER
static void take(lock *l) { pthread_mutex_lock(l); }
static bool take_free(lock *l) { return pthread_mutex_trylock(l) == 0; }
static void drop(lock *l) { pthread_mutex_unlock(l); }
static void await(wake *s, lock *l) { pthread_cond_wait(s, l); }
static void wake_all(wake *s) { pthread_cond_broadcast(s); }
static int next_of(volatile long *v) { return (int)__atomic_fetch_add(v, 1, __ATOMIC_RELAXED); }
static int processors(void) { return (int)sysconf(_SC_NPROCESSORS_ONLN); }
#endif

#define MOST 15 /* helpers */

#if defined(_MSC_VER)
static __declspec(thread) bool g_alone;
#else
static _Thread_local bool g_alone;
#endif
void ie_parallel_alone(void) { g_alone = true; }

static lock g_owner = LOCK_START; /* held by the one caller that has the helpers */
static lock g_lock = LOCK_START;  /* for all below, but not `next` */
static wake g_start = SIGNAL_START, g_end = SIGNAL_START;
static ie_parallel_fn g_work; /* NULL when there is nothing to join */
static void *g_user;
static int g_count, g_inside;
static unsigned g_job;
static volatile long g_next;
static bool g_started;

static void share(ie_parallel_fn work, void *user, int count) {
    for (int i; (i = next_of(&g_next)) < count;) work(user, i);
}

static void help(void) {
    unsigned seen = 0;
    take(&g_lock);
    for (;;) {
        while (!g_work || g_job == seen) await(&g_start, &g_lock);
        seen = g_job;
        const ie_parallel_fn work = g_work;
        void *user = g_user;
        const int count = g_count;
        g_inside++;
        drop(&g_lock);
        share(work, user, count);
        take(&g_lock);
        if (--g_inside == 0) wake_all(&g_end);
    }
}

#if defined(_WIN32)
static DWORD WINAPI helper(void *user) {
    (void)user;
    help();
    return 0;
}
static void start_one(void) {
    const HANDLE h = CreateThread(NULL, 0, helper, NULL, 0, NULL);
    if (h) CloseHandle(h);
}
#else
static void *helper(void *user) {
    help();
    return user;
}
static void start_one(void) {
    pthread_t t;
    sigset_t all, was;
    sigfillset(&all); /* signals are for the program's own threads */
    pthread_sigmask(SIG_SETMASK, &all, &was);
    if (pthread_create(&t, NULL, helper, NULL) == 0) pthread_detach(t);
    pthread_sigmask(SIG_SETMASK, &was, NULL);
}
#endif

void ie_parallel(int count, ie_parallel_fn work, void *user) {
    /* Another thread has the helpers, or this is a piece of a larger job. */
    if (count < 2 || g_alone || !take_free(&g_owner)) {
        for (int i = 0; i < count; i++) work(user, i);
        return;
    }
    if (!g_started) {
        g_started = true;
        const int n = processors() - 1;
        for (int i = 0; i < n && i < MOST; i++) start_one();
    }
    take(&g_lock);
    g_work = work;
    g_user = user;
    g_count = count;
    g_next = 0;
    g_job++;
    wake_all(&g_start);
    drop(&g_lock);
    share(work, user, count);
    /* Helpers that have not woken up yet are not waited for. */
    take(&g_lock);
    g_work = NULL;
    while (g_inside) await(&g_end, &g_lock);
    drop(&g_lock);
    drop(&g_owner);
}

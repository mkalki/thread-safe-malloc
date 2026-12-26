/*
 * Lock-wait counter. BENCHMARK-ONLY BUILD (make bench-lockstat).
 * It is not part of the allocator, the tests or `make bench`, and
 * src/myalloc.c is not changed by it.
 *
 * How it hooks in: the linker flag -Wl,--wrap=pthread_mutex_lock redirects
 * every call to pthread_mutex_lock made from the objects in this one link
 * (src/myalloc.c and bench/bench.c) to __wrap_pthread_mutex_lock below.
 * __real_pthread_mutex_lock is the original function. Calls made inside
 * glibc itself are not redirected, and bench.c never locks a mutex, so the
 * only lock counted is my_malloc's heap_lock. glibc malloc is not counted.
 *
 * What it counts: each call first tries pthread_mutex_trylock. Success means
 * the lock was free (uncontended). EBUSY means another thread held it: the
 * call is counted as contended, and the time spent in the real, blocking
 * lock is measured with clock_gettime(CLOCK_MONOTONIC).
 *
 * The counters are updated only AFTER the lock is held, so heap_lock itself
 * protects them (no atomics). They are printed by a destructor at exit,
 * after all benchmark threads were joined.
 *
 * Cost of measuring: an uncontended call does one trylock instead of one
 * lock; a contended call adds two clock_gettime calls. So this build is a
 * little slower than `make bench`; its throughput is not the reported one.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>

int __real_pthread_mutex_lock(pthread_mutex_t *m);
int __wrap_pthread_mutex_lock(pthread_mutex_t *m);

static unsigned long long lock_calls;      /* every successful lock */
static unsigned long long contended_calls; /* lock was held by another thread */
static unsigned long long wait_ns;         /* time blocked in contended calls */

static unsigned long long now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000000ull + (unsigned long long)ts.tv_nsec;
}

int __wrap_pthread_mutex_lock(pthread_mutex_t *m) {
    int rc = pthread_mutex_trylock(m);
    if (rc == 0) {
        lock_calls++; /* we hold the lock, so this is safe */
        return 0;
    }
    if (rc != EBUSY) return rc;

    unsigned long long t0 = now_ns();
    rc = __real_pthread_mutex_lock(m);
    if (rc != 0) return rc;
    unsigned long long waited = now_ns() - t0;
    lock_calls++; /* we hold the lock again */
    contended_calls++;
    wait_ns += waited;
    return 0;
}

__attribute__((destructor)) static void print_lock_stats(void) {
    double pct = lock_calls ? 100.0 * (double)contended_calls / (double)lock_calls : 0.0;
    double mean = contended_calls ? (double)wait_ns / (double)contended_calls : 0.0;
    fprintf(stderr, "lockstat: lock_calls=%llu contended=%llu contended_pct=%.1f wait_s=%.3f mean_wait_ns=%.0f\n",
            lock_calls, contended_calls, pct, (double)wait_ns * 1e-9, mean);
}

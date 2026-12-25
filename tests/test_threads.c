#include "check.h"

#include <pthread.h>
#include <stdint.h>
#include <string.h>

/*
 * E1, E30-E33: thread safety.
 *   init:   8 threads make the first allocator call together; the region is
 *           mapped once (E1).
 *   stress: 8 threads, random malloc/free/realloc, a byte pattern written to
 *           every block and verified before free and after realloc (E30).
 *           Realloc runs while other threads allocate; it must not deadlock
 *           (E32). The checker is called by the threads while others run
 *           (E33) and again after the join.
 *   cross:  one thread allocates, another thread frees (E31).
 * Each scenario runs in a forked child (run_isolated) so it starts with a
 * fresh heap. The parent never creates threads, so fork is safe.
 */

#define NTHREADS 8
#define SLOTS    64    /* live blocks per thread */
#define OPS      2000  /* random operations per thread */

static pthread_barrier_t start_line;

/* Per-thread random numbers (xorshift32): no shared rand() state, no hidden lock. */
static uint32_t next_rand(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

/* Mostly small blocks, one in ten up to 4000 bytes. */
static size_t pick_size(uint32_t *rng) {
    uint32_t r = next_rand(rng);
    return (r % 10 == 0) ? 1 + (r >> 8) % 4000 : 1 + (r >> 8) % 300;
}

static int pattern_ok(const unsigned char *p, size_t n, unsigned char pat) {
    for (size_t i = 0; i < n; i++) {
        if (p[i] != pat) {
            return 0;
        }
    }
    return 1;
}

typedef struct {
    unsigned char *p; /* NULL = empty slot */
    size_t n;         /* bytes requested */
    unsigned char pat;
} slot_t;

typedef struct {
    int id;
    int rc; /* 0 = passed */
    unsigned char *first; /* init test: the first block this thread got */
} worker_t;

/* ---- stress ---- */

/* The thread's work. CHECK returns 1 from here; thread_main stores it in rc. */
static int stress_run(int id) {
    slot_t slots[SLOTS];
    memset(slots, 0, sizeof slots);
    uint32_t rng = 0x9E3779B9u * (uint32_t)(id + 1);
    unsigned serial = 0;

    pthread_barrier_wait(&start_line); /* all threads start together */
    for (int op = 0; op < OPS; op++) {
        slot_t *s = &slots[next_rand(&rng) % SLOTS];
        if (s->p == NULL) {
            s->n = pick_size(&rng);
            s->p = my_malloc(s->n);
            CHECK(s->p != NULL, "t%d: malloc(%zu) failed", id, s->n);
            s->pat = (unsigned char)(id * 31 + ++serial);
            memset(s->p, s->pat, s->n);
        } else if (next_rand(&rng) % 2 == 0) {
            CHECK(pattern_ok(s->p, s->n, s->pat), "t%d: block %p corrupted before free", id, (void *)s->p);
            my_free(s->p);
            s->p = NULL;
        } else {
            size_t new_n = pick_size(&rng);
            unsigned char *q = my_realloc(s->p, new_n);
            CHECK(q != NULL, "t%d: realloc(%zu) failed", id, new_n);
            size_t keep = s->n < new_n ? s->n : new_n;
            CHECK(pattern_ok(q, keep, s->pat), "t%d: realloc lost contents of %p", id, (void *)s->p);
            s->p = q;
            s->n = new_n;
            s->pat = (unsigned char)(id * 31 + ++serial);
            memset(s->p, s->pat, s->n); /* the whole new block now holds the new pattern */
        }
        /* R11: after every operation. my_heap_check takes the lock itself (E33). */
        CHECK(my_heap_check() == 0, "t%d: my_heap_check failed after op %d", id, op);
    }
    for (int i = 0; i < SLOTS; i++) { /* verify, then free what is left */
        if (slots[i].p != NULL) {
            CHECK(pattern_ok(slots[i].p, slots[i].n, slots[i].pat), "t%d: block corrupted at the end", id);
            my_free(slots[i].p);
            CHECK(my_heap_check() == 0, "t%d: my_heap_check failed in cleanup", id);
        }
    }
    return 0;
}

static void *stress_main(void *arg) {
    worker_t *w = arg;
    w->rc = stress_run(w->id);
    return NULL;
}

/* After everything is freed, one maximal block must fit again: proves full coalescing. */
static int whole_region_fits(void) {
    void *big = my_malloc(MYALLOC_REGION_SIZE - 32);
    CHECK(big != NULL, "the whole region must be free again");
    my_free(big);
    HEAP_OK();
    return 0;
}

/* Start NTHREADS threads on fn, join them all, return how many failed. */
static int run_threads(void *(*fn)(void *), worker_t *w) {
    pthread_t tid[NTHREADS];
    int failed = 0;
    CHECK(pthread_barrier_init(&start_line, NULL, NTHREADS) == 0, "barrier init");
    for (int i = 0; i < NTHREADS; i++) {
        w[i].id = i;
        w[i].rc = 1;
        CHECK(pthread_create(&tid[i], NULL, fn, &w[i]) == 0, "pthread_create");
    }
    for (int i = 0; i < NTHREADS; i++) {
        pthread_join(tid[i], NULL);
        failed += w[i].rc != 0;
    }
    pthread_barrier_destroy(&start_line);
    return failed;
}

static int test_stress(void) {
    worker_t w[NTHREADS];
    int failed = run_threads(stress_main, w);
    CHECK(failed == 0, "%d of %d threads failed", failed, NTHREADS);
    HEAP_OK(); /* after the join, no other thread is running */
    return whole_region_fits();
}

/* ---- E1: concurrent first call ---- */

static void *init_main(void *arg) {
    worker_t *w = arg;
    pthread_barrier_wait(&start_line); /* every thread's first allocator call happens now */
    w->first = my_malloc(16);
    w->rc = w->first == NULL;
    return NULL;
}

/*
 * 8 blocks of 16 bytes are 32-byte blocks. On a fresh heap they sit back to
 * back from the region start, whichever thread got which one, so the payload
 * addresses span exactly 7 * 32 bytes. If two threads had each mapped a
 * region, top would be reset and blocks would overlap or sit far apart.
 */
static int test_init(void) {
    worker_t w[NTHREADS];
    int failed = run_threads(init_main, w);
    CHECK(failed == 0, "%d threads got NULL", failed);
    HEAP_OK();
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (int i = 0; i < NTHREADS; i++) {
        uintptr_t a = (uintptr_t)w[i].first;
        CHECK((a & 15) == 0, "misaligned pointer %p", (void *)a);
        lo = a < lo ? a : lo;
        hi = a > hi ? a : hi;
        for (int j = 0; j < i; j++) {
            CHECK(w[j].first != w[i].first, "two threads got the same block");
        }
    }
    CHECK(hi - lo == (NTHREADS - 1) * 32, "blocks not contiguous: span %lu", (unsigned long)(hi - lo));
    for (int i = 0; i < NTHREADS; i++) {
        my_free(w[i].first);
        HEAP_OK();
    }
    return whole_region_fits();
}

/* ---- E31: allocated in thread A, freed in thread B ---- */

#define CROSS_N 200

static slot_t cross[CROSS_N];

static void *producer_main(void *arg) {
    worker_t *w = arg;
    uint32_t rng = 12345;
    w->rc = 0;
    for (int i = 0; i < CROSS_N; i++) {
        cross[i].n = pick_size(&rng);
        cross[i].p = my_malloc(cross[i].n);
        if (cross[i].p == NULL) {
            w->rc = 1;
            return NULL;
        }
        cross[i].pat = (unsigned char)(i + 1);
        memset(cross[i].p, cross[i].pat, cross[i].n);
    }
    return NULL;
}

static void *consumer_main(void *arg) {
    worker_t *w = arg;
    w->rc = 0;
    for (int i = 0; i < CROSS_N; i++) {
        if (!pattern_ok(cross[i].p, cross[i].n, cross[i].pat)) {
            w->rc = 1;
            return NULL;
        }
        my_free(cross[i].p); /* a different thread than the one that allocated it */
        if (my_heap_check() != 0) {
            w->rc = 1;
            return NULL;
        }
    }
    return NULL;
}

static int test_cross_thread_free(void) {
    worker_t a = {.id = 0, .rc = 1}, b = {.id = 1, .rc = 1};
    pthread_t ta, tb;
    CHECK(pthread_create(&ta, NULL, producer_main, &a) == 0, "pthread_create");
    pthread_join(ta, NULL); /* join: the consumer sees everything the producer wrote */
    CHECK(a.rc == 0, "producer failed");
    HEAP_OK();
    CHECK(pthread_create(&tb, NULL, consumer_main, &b) == 0, "pthread_create");
    pthread_join(tb, NULL);
    CHECK(b.rc == 0, "consumer found corruption or my_heap_check failed");
    HEAP_OK();
    return whole_region_fits();
}

int main(void) {
    int failed = 0;
    for (int round = 0; round < 20; round++) { /* many fresh heaps, many racing first calls */
        failed |= run_isolated("init", test_init);
    }
    failed |= run_isolated("stress", test_stress);
    failed |= run_isolated("cross_thread_free", test_cross_thread_free);
    if (failed) {
        return 1;
    }
    puts("threads: ok");
    return 0;
}

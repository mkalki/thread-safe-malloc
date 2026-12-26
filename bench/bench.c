/*
 * Benchmark: my_malloc/my_free against glibc malloc/free.
 *
 * Workload (identical for both allocators): every thread owns SLOTS pointers.
 * Each operation picks a random slot. If the slot is empty it allocates a
 * random-size block, otherwise it frees it. So about half the slots are live
 * at any time, and the sequence of calls is decided only by the seed.
 *
 * Rules followed (EDGE_CASES.md E36 to E39, SKILLS.md "Procedure: benchmark"):
 *  - E36: live memory is far below the 256 MiB region (printed below).
 *  - E37: one untimed warm-up run per allocator and thread count.
 *  - E38: same seed, same operations, same flags (-O2); threads <= nproc.
 *  - E39: each thread has its own xorshift generator, never rand().
 */
#define _GNU_SOURCE /* sched_getaffinity, CPU_COUNT */
#include "myalloc.h"
#include <gnu/libc-version.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <time.h>

#define SEED           12345u
#define SLOTS          1024     /* pointers per thread */
#define OPS_PER_THREAD 500000   /* malloc-or-free calls per thread per run */
#define RUNS           5
#define MAX_THREADS    8
#define MAX_REQUEST    2048     /* largest size asked for, in bytes */

struct api {
    const char *name;
    void *(*alloc)(size_t);
    void (*release)(void *);
};

static const struct api glibc_api = {"glibc", malloc, free};
static const struct api my_api = {"my_malloc", my_malloc, my_free};

struct job {
    const struct api *api;
    pthread_barrier_t *start;
    unsigned id;
    long failed_allocs; /* allocator returned NULL */
    long bad_payloads;  /* a block's tag byte was changed by someone else */
};

/* xorshift64*: 8 bytes of state per thread, no locks, no shared state. */
static uint64_t next_rand(uint64_t *s) {
    *s ^= *s >> 12;
    *s ^= *s << 25;
    *s ^= *s >> 27;
    return *s * 2685821657736338717ull;
}

/* splitmix64 step: turns (SEED + thread id) into a well-mixed non-zero state. */
static uint64_t seed_for(unsigned id) {
    uint64_t z = SEED + 0x9E3779B97F4A7C15ull * (id + 1);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return (z ^ (z >> 31)) | 1;
}

/* 70% small (16..128), 25% medium (129..512), 5% large (513..2048). */
static size_t pick_size(uint64_t r) {
    uint64_t bucket = r % 100;
    uint64_t pick = (r >> 8);
    if (bucket < 70) return 16 + pick % 113;
    if (bucket < 95) return 129 + pick % 384;
    return 513 + pick % (MAX_REQUEST - 512);
}

static void release_slot(const struct api *api, uint8_t **slot, size_t idx,
                         size_t *sizes, long *bad) {
    uint8_t tag = (uint8_t)(idx * 31 + 1);
    uint8_t *p = *slot;
    /* The first and last byte were written at allocation time; if another
     * thread or a heap bug changed them, count it. */
    if (p[0] != tag || p[sizes[idx] - 1] != tag) (*bad)++;
    api->release(p);
    *slot = NULL;
}

static void *worker(void *arg) {
    struct job *job = arg;
    uint8_t *slots[SLOTS] = {0};
    size_t sizes[SLOTS];
    uint64_t rng = seed_for(job->id);

    pthread_barrier_wait(job->start);
    for (long op = 0; op < OPS_PER_THREAD; op++) {
        size_t idx = next_rand(&rng) % SLOTS;
        uint64_t r = next_rand(&rng);
        if (slots[idx]) {
            release_slot(job->api, &slots[idx], idx, sizes, &job->bad_payloads);
            continue;
        }
        size_t size = pick_size(r);
        uint8_t *p = job->api->alloc(size);
        if (!p) {
            job->failed_allocs++;
            continue;
        }
        /* Write the first and last byte: touches the pages and gives the
         * check in release_slot something to compare. */
        uint8_t tag = (uint8_t)(idx * 31 + 1);
        p[0] = tag;
        p[size - 1] = tag;
        sizes[idx] = size;
        slots[idx] = p;
    }
    /* Free what is left, so the next run starts from an empty heap. This
     * cleanup (at most SLOTS calls) is inside the timed region. */
    for (size_t i = 0; i < SLOTS; i++)
        if (slots[i]) release_slot(job->api, &slots[i], i, sizes, &job->bad_payloads);
    return NULL;
}

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* Runs nthreads workers once. Returns wall-clock seconds from the moment all
 * threads are released by the barrier until the last one is joined. */
static double run_once(const struct api *api, int nthreads, long *failed, long *bad) {
    pthread_t tid[MAX_THREADS];
    struct job jobs[MAX_THREADS];
    pthread_barrier_t start;
    pthread_barrier_init(&start, NULL, (unsigned)nthreads + 1);
    for (int i = 0; i < nthreads; i++) {
        jobs[i] = (struct job){.api = api, .start = &start, .id = (unsigned)i};
        if (pthread_create(&tid[i], NULL, worker, &jobs[i]) != 0) {
            fprintf(stderr, "pthread_create failed\n");
            exit(1);
        }
    }
    pthread_barrier_wait(&start);
    double t0 = now_seconds();
    for (int i = 0; i < nthreads; i++) pthread_join(tid[i], NULL);
    double t1 = now_seconds();
    pthread_barrier_destroy(&start);
    for (int i = 0; i < nthreads; i++) {
        *failed += jobs[i].failed_allocs;
        *bad += jobs[i].bad_payloads;
    }
    return t1 - t0;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Sorts the RUNS samples in place; RUNS is odd, so the median is the middle one. */
static double median(double *v) {
    qsort(v, RUNS, sizeof v[0], cmp_double);
    return v[RUNS / 2];
}

static void print_machine(int ncpu) {
    char line[512];
    struct utsname u;
    FILE *f = fopen("/proc/cpuinfo", "r");
    printf("## Machine\n\n");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "model name", 10) == 0) {
                char *colon = strchr(line, ':');
                line[strcspn(line, "\n")] = 0;
                printf("- CPU: %s\n", colon ? colon + 2 : line);
                break;
            }
        }
        fclose(f);
    }
    printf("- CPUs available to this process (nproc): %d\n", ncpu);
    if (uname(&u) == 0) printf("- Kernel: %s %s %s\n", u.sysname, u.release, u.machine);
    f = fopen("/proc/version", "r");
    if (f) {
        if (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\n")] = 0;
            printf("- /proc/version: %s\n", line);
        }
        fclose(f);
    }
    printf("- Compiler: gcc/cc %s\n", __VERSION__);
    printf("- glibc: %s\n", gnu_get_libc_version());
}

/*
 * Single mode: ./bench <glibc|my_malloc> <threads>. Same warm-up and RUNS timed
 * runs as one row of the table, for one allocator and one thread count, so a
 * tool that measures the whole process (strace -c, perf stat, the lock-wait
 * build) sees only that pair. Throughput printed here is NOT used under strace,
 * which slows every system call.
 */
static int run_single(const char *which, const char *threads, int ncpu) {
    const struct api *api = strcmp(which, "glibc") == 0       ? &glibc_api
                            : strcmp(which, "my_malloc") == 0 ? &my_api
                                                              : NULL;
    int n = atoi(threads);
    if (!api || n < 1 || n > MAX_THREADS || n > ncpu) {
        fprintf(stderr, "usage: bench [glibc|my_malloc <1..%d>]\n", MAX_THREADS);
        return 2;
    }
    long failed = 0, bad = 0;
    double t[RUNS];
    /* warm-up result is not part of the median; its time is printed so a
     * whole-process measurement (which also sees the warm-up) has a denominator. */
    double warmup_s = run_once(api, n, &failed, &bad);
    double timed_total = 0.0;
    for (int r = 0; r < RUNS; r++) {
        t[r] = run_once(api, n, &failed, &bad);
        timed_total += t[r];
    }
    double ops = (double)n * OPS_PER_THREAD / 1e6;
    int heap_status = api == &my_api ? my_heap_check() : 0;
    printf("single: %s threads=%d median_mops=%.2f warmup_s=%.3f timed_s=%.3f all_s=%.3f failed=%ld bad=%ld heap_check=%d\n",
           api->name, n, ops / median(t), warmup_s, timed_total, warmup_s + timed_total, failed, bad,
           heap_status);
    return (failed || bad || heap_status) ? 1 : 0;
}

int main(int argc, char **argv) {
    cpu_set_t set;
    int ncpu = 1;
    if (sched_getaffinity(0, sizeof set, &set) == 0) ncpu = CPU_COUNT(&set);
    if (argc == 3) return run_single(argv[1], argv[2], ncpu);
    if (argc != 1) {
        fprintf(stderr, "usage: bench [glibc|my_malloc <threads>]\n");
        return 2;
    }

    printf("# Benchmark: my_malloc vs glibc malloc\n\n");
    print_machine(ncpu);
    printf("\n## Workload\n\n");
    printf("- Seed %u; thread i uses its own xorshift64* generator seeded from (seed, i).\n", SEED);
    printf("- %d operations per thread per run; each operation frees the chosen slot if it is\n"
           "  occupied, otherwise allocates. %d slots per thread.\n", OPS_PER_THREAD, SLOTS);
    printf("- Sizes: 70%% 16..128 B, 25%% 129..512 B, 5%% 513..%d B.\n", MAX_REQUEST);
    printf("- Live memory bound (E36): at most %d x %d x %d B = %.1f MiB of the %zu MiB region.\n",
           MAX_THREADS, SLOTS, MAX_REQUEST,
           (double)MAX_THREADS * SLOTS * MAX_REQUEST / (1024.0 * 1024.0),
           MYALLOC_REGION_SIZE / (1024 * 1024));
    printf("- 1 untimed warm-up run, then %d timed runs per allocator and thread count,\n"
           "  alternating glibc and my_malloc. Timer: clock_gettime(CLOCK_MONOTONIC).\n", RUNS);
    printf("- Throughput = threads x %d / seconds, in million operations per second (Mops/s).\n"
           "  The table shows the median of %d runs; the range is min to max.\n\n",
           OPS_PER_THREAD, RUNS);

    printf("## Results\n\n");
    printf("| Threads | glibc Mops/s (median) | glibc range | my_malloc Mops/s (median) | my_malloc range | my_malloc / glibc |\n");
    printf("|---|---|---|---|---|---|\n");

    long failed = 0, bad = 0;
    static const int counts[] = {1, 2, 4, 8};
    for (size_t c = 0; c < sizeof counts / sizeof counts[0]; c++) {
        int n = counts[c];
        if (n > ncpu) {
            printf("| %d | skipped: more threads than the %d available CPUs | | | | |\n", n, ncpu);
            continue;
        }
        run_once(&glibc_api, n, &failed, &bad); /* warm-up, result discarded */
        run_once(&my_api, n, &failed, &bad);

        double t_glibc[RUNS], t_my[RUNS];
        for (int r = 0; r < RUNS; r++) {
            t_glibc[r] = run_once(&glibc_api, n, &failed, &bad);
            t_my[r] = run_once(&my_api, n, &failed, &bad);
        }
        /* Sorted times: [0] is the fastest run, [RUNS-1] the slowest. */
        double ops = (double)n * OPS_PER_THREAD / 1e6;
        double g_med = ops / median(t_glibc);
        double m_med = ops / median(t_my);
        printf("| %d | %.2f | %.2f to %.2f | %.2f | %.2f to %.2f | %.2f |\n", n, g_med,
               ops / t_glibc[RUNS - 1], ops / t_glibc[0], m_med, ops / t_my[RUNS - 1],
               ops / t_my[0], m_med / g_med);
        fflush(stdout);
    }

    int heap_status = my_heap_check();
    printf("\n## Checks\n\n");
    printf("- Allocation failures (NULL returned): %ld\n", failed);
    printf("- Blocks whose tag bytes changed while live: %ld\n", bad);
    printf("- my_heap_check() after all runs (outside the timing): %d (0 = OK)\n", heap_status);
    return (failed || bad || heap_status) ? 1 : 0;
}

#include "check.h"
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

/*
 * E27-E29: my_calloc. Block size = max(32, round_up_16(n + 16)):
 *   16 -> 32, 100 -> 128, 200 -> 224.
 * Each scenario runs in a fresh heap (run_isolated).
 */

static int all_zero(const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (p[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static size_t hdr_size(const void *payload) {
    return *(const size_t *)((const unsigned char *)payload - 8) & ~(size_t)15;
}

/* Normal use: aligned, exactly nmemb * size bytes zero, usable and freeable. */
static int test_basic(void) {
    unsigned char *p = my_calloc(10, 10);
    HEAP_OK();
    CHECK(p != NULL && ((uintptr_t)p & 15) == 0, "calloc(10, 10) must return aligned memory");
    CHECK(hdr_size(p) == 128, "100 bytes need a 128 block, got %zu", hdr_size(p));
    CHECK(all_zero(p, 100), "fresh memory must be zero");
    memset(p, 0xFF, 100); /* all 100 bytes are really ours */
    my_free(p);
    HEAP_OK();
    return 0;
}

/* E27: nmemb * size overflows size_t -> NULL + ENOMEM, heap untouched. */
static int test_overflow(void) {
    unsigned char *keep = my_malloc(16);
    HEAP_OK();
    struct { size_t n, s; } cases[] = {
        {SIZE_MAX, 2},
        {2, SIZE_MAX},
        {SIZE_MAX, SIZE_MAX},
        {SIZE_MAX / 2 + 1, 2},               /* product is exactly 2^64: wraps to 0 */
        {2, SIZE_MAX / 2 + 1},
        {(size_t)1 << 32, (size_t)1 << 32},  /* 2^64 again, wraps to 0 */
        {(size_t)1 << 63, 16},
        {SIZE_MAX / 16 + 1, 16},             /* just over: wraps to 0 */
        {SIZE_MAX / 3 + 1, 3},               /* wraps to a small number (2) */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        errno = 0;
        void *p = my_calloc(cases[i].n, cases[i].s);
        HEAP_OK();
        CHECK(p == NULL, "case %zu: calloc(%zu, %zu) must return NULL", i, cases[i].n, cases[i].s);
        CHECK(errno == ENOMEM, "case %zu: errno must be ENOMEM, got %d", i, errno);
    }
    /* No overflow, too big for any mapping: mmap's ENOMEM is passed on. */
    errno = 0;
    CHECK(my_calloc(SIZE_MAX / 2, 1) == NULL && errno == ENOMEM, "SIZE_MAX / 2 must be ENOMEM");
    HEAP_OK();
    /* No overflow, bigger than the region: a mapped block (E47), and zero. */
    unsigned char *big = my_calloc(1, MYALLOC_REGION_SIZE + 1);
    HEAP_OK();
    CHECK(big != NULL, "calloc(1, REGION + 1) must succeed as a mapped block");
    CHECK(big[0] == 0 && big[MYALLOC_REGION_SIZE] == 0, "mapped calloc memory must be zero");
    my_free(big);
    HEAP_OK();
    my_free(keep);
    HEAP_OK();
    return 0;
}

/* E27 boundary: the largest product that does not overflow is not rejected by the overflow check. */
static int test_no_false_overflow(void) {
    errno = 0;
    unsigned char *p = my_calloc(1024, 1024); /* 1 MiB, far from overflow */
    HEAP_OK();
    CHECK(p != NULL, "calloc(1024, 1024) must succeed");
    CHECK(all_zero(p, 1024 * 1024), "1 MiB must be zero");
    my_free(p);
    HEAP_OK();
    return 0;
}

/* E28: zero items or zero bytes each -> NULL, like malloc(0). */
static int test_zero(void) {
    unsigned char *keep = my_malloc(16);
    HEAP_OK();
    CHECK(my_calloc(0, 10) == NULL, "calloc(0, 10) must return NULL");
    HEAP_OK();
    CHECK(my_calloc(10, 0) == NULL, "calloc(10, 0) must return NULL");
    HEAP_OK();
    CHECK(my_calloc(0, 0) == NULL, "calloc(0, 0) must return NULL");
    HEAP_OK();
    CHECK(my_calloc(0, SIZE_MAX) == NULL, "calloc(0, SIZE_MAX) must return NULL");
    HEAP_OK();
    CHECK(my_calloc(SIZE_MAX, 0) == NULL, "calloc(SIZE_MAX, 0) must return NULL");
    HEAP_OK();
    my_free(keep);
    HEAP_OK();
    return 0;
}

/* E29: a dirty freed block of the same size comes back, and is zero. */
static int test_dirty_reuse_same_size(void) {
    unsigned char *p = my_malloc(100); /* 128 */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    memset(p, 0xAA, 100);
    my_free(p);
    HEAP_OK();
    unsigned char *q = my_calloc(10, 10);
    HEAP_OK();
    CHECK(q == p, "the freed block must be reused (%p vs %p)", (void *)q, (void *)p);
    CHECK(all_zero(q, 100), "reused block must be zero (dirty 0xAA bytes leaked)");
    my_free(q);
    my_free(guard);
    HEAP_OK();
    return 0;
}

/*
 * E29: a freed block's first 16 payload bytes hold the free-list links
 * (next, prev), which are non-zero pointers. A 16-byte calloc from a
 * 32-byte free block must zero exactly those.
 */
static int test_dirty_reuse_free_links(void) {
    unsigned char *a = my_malloc(16); /* 32 */
    unsigned char *sep = my_malloc(16); /* separator: keeps a and b from merging */
    unsigned char *b = my_malloc(16);
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    my_free(a);
    my_free(b); /* b is the list head, its next link points at a */
    HEAP_OK();
    CHECK(*(void **)b != NULL, "test setup: b's first payload word must hold the next link");
    unsigned char *q = my_calloc(1, 16);
    HEAP_OK();
    CHECK(q == b, "LIFO: the last freed block must be reused");
    CHECK(all_zero(q, 16), "free-list link words must be zeroed");
    my_free(q);
    HEAP_OK();
    my_free(sep); /* merges with the free block a */
    my_free(guard);
    HEAP_OK();
    return 0;
}

/* E29: a dirty block that is split: the calloc'd front is zero, and the free remainder stays valid. */
static int test_dirty_reuse_split(void) {
    unsigned char *p = my_malloc(200); /* 224 */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    memset(p, 0x5C, 200);
    my_free(p);
    HEAP_OK();
    unsigned char *q = my_calloc(5, 20); /* 100 bytes -> 128 block, remainder 96 */
    HEAP_OK();
    CHECK(q == p, "the freed block must be reused");
    CHECK(hdr_size(q) == 128, "front must be a 128 block, got %zu", hdr_size(q));
    CHECK(all_zero(q, 100), "the 100 requested bytes must be zero");
    my_free(q);
    HEAP_OK();
    my_free(guard);
    HEAP_OK();
    return 0;
}

/* E29: a block merged from dirty neighbours (coalesced) still comes back zero. */
static int test_dirty_reuse_coalesced(void) {
    unsigned char *a = my_malloc(80); /* 96 */
    unsigned char *b = my_malloc(80); /* 96 */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    memset(a, 0x11, 80);
    memset(b, 0x22, 80);
    my_free(a);
    my_free(b); /* merged into one 192 block */
    HEAP_OK();
    unsigned char *q = my_calloc(176, 1); /* 192 block: the whole merged block */
    HEAP_OK();
    CHECK(q == a, "the merged block must be reused");
    CHECK(all_zero(q, 176), "merged block must be zero, including the old header and footer area");
    my_free(q);
    my_free(guard);
    HEAP_OK();
    return 0;
}

/* E29: memory taken from top after top moved down is dirty too. */
static int test_dirty_reuse_after_top_absorb(void) {
    unsigned char *p = my_malloc(100); /* last block, ends at top */
    HEAP_OK();
    memset(p, 0xEE, 100);
    my_free(p); /* absorbed: top moves down, bytes stay in memory */
    HEAP_OK();
    unsigned char *q = my_calloc(100, 1);
    HEAP_OK();
    CHECK(q == p, "top must hand out the same address again");
    CHECK(all_zero(q, 100), "memory from a lowered top must be zero");
    my_free(q);
    HEAP_OK();
    return 0;
}

/* Many rounds: dirty, free, calloc of varying sizes; every byte checked. */
static int test_dirty_rounds(void) {
    unsigned char *guard = my_malloc(16);
    for (size_t n = 1; n <= 600; n += 7) {
        unsigned char *p = my_malloc(n);
        CHECK(p != NULL, "malloc(%zu)", n);
        memset(p, 0xCD, n);
        my_free(p);
        HEAP_OK();
        unsigned char *q = my_calloc(n, 1);
        HEAP_OK();
        CHECK(q != NULL && all_zero(q, n), "calloc(%zu, 1) not zero", n);
        my_free(q);
        HEAP_OK();
    }
    my_free(guard);
    HEAP_OK();
    return 0;
}

/*
 * The memset runs after my_calloc drops the lock. 4 threads each dirty a
 * block, free it, calloc the same size (often getting another thread's
 * dirty block back) and check every byte is zero while the other threads
 * keep allocating. Under `make tsan` this also checks that the unlocked
 * memset never races with the allocator or the checker.
 */
#define CALLOC_THREADS 4
#define CALLOC_ROUNDS 500

static void *calloc_worker(void *arg) {
    size_t seed = (size_t)(uintptr_t)arg;
    for (size_t i = 0; i < CALLOC_ROUNDS; i++) {
        size_t n = 1 + (seed * 131 + i * 37) % 3000;
        unsigned char *p = my_malloc(n);
        if (p == NULL) return (void *)1;
        memset(p, 0xA5, n);
        my_free(p);
        unsigned char *q = my_calloc(n, 1);
        if (q == NULL || !all_zero(q, n) || my_heap_check() != 0) return (void *)1;
        memset(q, 0x5A, n); /* leave it dirty for the next thread */
        my_free(q);
        if (my_heap_check() != 0) return (void *)1;
    }
    return NULL;
}

static int test_threaded_dirty_calloc(void) {
    pthread_t t[CALLOC_THREADS];
    for (size_t i = 0; i < CALLOC_THREADS; i++) {
        CHECK(pthread_create(&t[i], NULL, calloc_worker, (void *)(uintptr_t)(i + 1)) == 0, "pthread_create");
    }
    int bad = 0;
    for (size_t i = 0; i < CALLOC_THREADS; i++) {
        void *res = NULL;
        CHECK(pthread_join(t[i], &res) == 0, "pthread_join");
        bad |= res != NULL;
    }
    CHECK(!bad, "a thread saw non-zero calloc memory or a failed heap check");
    HEAP_OK();
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("basic", test_basic);
    failed |= run_isolated("overflow", test_overflow);
    failed |= run_isolated("no_false_overflow", test_no_false_overflow);
    failed |= run_isolated("zero", test_zero);
    failed |= run_isolated("dirty_reuse_same_size", test_dirty_reuse_same_size);
    failed |= run_isolated("dirty_reuse_free_links", test_dirty_reuse_free_links);
    failed |= run_isolated("dirty_reuse_split", test_dirty_reuse_split);
    failed |= run_isolated("dirty_reuse_coalesced", test_dirty_reuse_coalesced);
    failed |= run_isolated("dirty_reuse_after_top_absorb", test_dirty_reuse_after_top_absorb);
    failed |= run_isolated("dirty_rounds", test_dirty_rounds);
    failed |= run_isolated("threaded_dirty_calloc", test_threaded_dirty_calloc);
    if (failed) {
        return 1;
    }
    puts("calloc: ok");
    return 0;
}

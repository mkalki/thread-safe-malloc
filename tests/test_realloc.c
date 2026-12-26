#include "check.h"
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * E21-E26: my_realloc. Block size = max(32, round_up_16(n + 16)):
 *   16 -> 32, 48 -> 64, 64 -> 80, 70 -> 96, 80 -> 96, 100 -> 128, 150 -> 176,
 *   200 -> 224, 300 -> 320.
 * Each scenario runs in a fresh heap (run_isolated). Guard blocks keep the
 * block under test away from top, except in E26 where it is the point.
 * Headers are read directly: header = payload - 8.
 */

static void show_heap(void) {
    my_heap_dump(stdout);
    fflush(stdout);
}

static size_t hdr_size(const void *payload) {
    return *(const size_t *)((const unsigned char *)payload - 8) & ~(size_t)15;
}

static int hdr_alloc(const void *payload) {
    return (int)(*(const size_t *)((const unsigned char *)payload - 8) & 1);
}

static void fill(unsigned char *p, size_t n, unsigned char seed) {
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)(seed + i);
    }
}

/* Returns the index of the first wrong byte, or -1 if all n bytes match. */
static long mismatch(const unsigned char *p, size_t n, unsigned char seed) {
    for (size_t i = 0; i < n; i++) {
        if (p[i] != (unsigned char)(seed + i)) {
            return (long)i;
        }
    }
    return -1;
}

/* E21 */
static int test_null_and_zero(void) {
    unsigned char *p = my_realloc(NULL, 100); /* acts as malloc */
    HEAP_OK();
    CHECK(p != NULL && ((uintptr_t)p & 15) == 0, "realloc(NULL, 100) must return aligned memory");
    CHECK(hdr_alloc(p) == 1 && hdr_size(p) == 128, "block must be allocated, 128 bytes");
    unsigned char *guard = my_malloc(16);
    HEAP_OK();

    errno = 0;
    CHECK(my_realloc(p, 0) == NULL, "realloc(p, 0) must return NULL");
    HEAP_OK();
    CHECK(hdr_alloc(p) == 0, "realloc(p, 0) must free the block");
    unsigned char *again = my_malloc(100); /* the freed block is reused */
    HEAP_OK();
    CHECK(again == p, "freed block must be reusable (%p vs %p)", (void *)again, (void *)p);

    CHECK(my_realloc(NULL, 0) == NULL, "realloc(NULL, 0) must return NULL");
    HEAP_OK();
    my_free(again);
    my_free(guard);
    HEAP_OK();
    return 0;
}

/* E22: shrink to the same size, remainder >= 32, remainder < 32. */
static int shrink_case(const char *name, size_t first, size_t second, size_t want_size,
                       int want_split, int dump) {
    unsigned char *p = my_malloc(first);
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    CHECK(p != NULL && guard != NULL, "setup");
    size_t old_size = hdr_size(p);
    size_t keep = second < first ? second : first;
    fill(p, keep, 7);
    if (dump) {
        printf("-- %s: before realloc(p, %zu), block of %zu\n", name, second, old_size);
        show_heap();
    }
    unsigned char *q = my_realloc(p, second);
    HEAP_OK();
    if (dump) {
        printf("-- %s: after realloc(p, %zu)\n", name, second);
        show_heap();
    }
    CHECK(q == p, "%s: shrink must keep the pointer", name);
    CHECK(hdr_alloc(q) == 1 && hdr_size(q) == want_size, "%s: size %zu, expected %zu", name,
          hdr_size(q), want_size);
    CHECK(mismatch(q, keep, 7) < 0, "%s: contents changed at byte %ld", name, mismatch(q, keep, 7));
    unsigned char *rest = q + want_size; /* payload of the block after q */
    if (want_split) {
        CHECK(rest != guard, "%s: expected a remainder block", name);
        CHECK(hdr_alloc(rest) == 0 && hdr_size(rest) == old_size - want_size,
              "%s: remainder must be free with size %zu", name, old_size - want_size);
        CHECK(rest + hdr_size(rest) == guard, "%s: remainder must end at the guard", name);
    } else {
        CHECK(old_size == want_size || old_size - want_size < 32, "%s: test bug", name);
        CHECK(hdr_size(q) == old_size && rest == guard, "%s: block must stay whole", name);
    }
    my_free(q);
    HEAP_OK();
    my_free(guard);
    HEAP_OK();
    return 0;
}

static int test_shrink_same(void) { return shrink_case("same size", 80, 80, 96, 0, 0); }
static int test_shrink_same_block(void) { return shrink_case("70 -> same 96 block", 80, 70, 96, 0, 0); }
static int test_shrink_split_128(void) { return shrink_case("remainder 128", 200, 80, 96, 1, 1); }
static int test_shrink_split_32(void) { return shrink_case("remainder 32", 80, 48, 64, 1, 0); }
static int test_shrink_no_split_16(void) { return shrink_case("remainder 16", 80, 64, 96, 0, 1); }

/* Shrinking next to a free block merges the cut-off tail with it (no two free neighbours). */
static int test_shrink_merges_next(void) {
    unsigned char *p = my_malloc(200); /* 224 */
    unsigned char *q = my_malloc(100); /* 128 */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    my_free(q);
    HEAP_OK();
    fill(p, 80, 3);
    printf("-- shrink next to a free block: before realloc(p, 80)\n");
    show_heap();
    CHECK(my_realloc(p, 80) == p, "shrink must keep the pointer");
    HEAP_OK(); /* fails with code 9 if the tail was not merged with q */
    printf("-- after realloc(p, 80)\n");
    show_heap();
    unsigned char *rest = p + 96;
    CHECK(hdr_alloc(rest) == 0 && hdr_size(rest) == 128 + 128, "tail 128 + q 128 must be one 256 block, got %zu",
          hdr_size(rest));
    CHECK(mismatch(p, 80, 3) < 0, "contents changed");
    my_free(p);
    my_free(guard);
    HEAP_OK();
    return 0;
}

/* E23: grow into a free next block. */
static int grow_case(const char *name, size_t second, size_t want_size, int dump) {
    unsigned char *p = my_malloc(80); /* 96 */
    unsigned char *q = my_malloc(80); /* 96 */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    fill(p, 80, 11);
    my_free(q);
    HEAP_OK();
    if (dump) {
        printf("-- %s: before realloc(p, %zu)\n", name, second);
        show_heap();
    }
    unsigned char *r = my_realloc(p, second);
    HEAP_OK();
    if (dump) {
        printf("-- %s: after realloc(p, %zu)\n", name, second);
        show_heap();
    }
    CHECK(r == p, "%s: must grow in place", name);
    CHECK(hdr_alloc(r) == 1 && hdr_size(r) == want_size, "%s: size %zu, expected %zu", name,
          hdr_size(r), want_size);
    CHECK(mismatch(r, 80, 11) < 0, "%s: contents changed at byte %ld", name, mismatch(r, 80, 11));
    if (want_size < 192) { /* something was cut off and stays free */
        unsigned char *rest = r + want_size;
        CHECK(hdr_alloc(rest) == 0 && hdr_size(rest) == 192 - want_size, "%s: bad remainder", name);
    }
    my_free(r);
    my_free(guard);
    HEAP_OK();
    return 0;
}

static int test_grow_split(void) { return grow_case("grow, remainder 64", 100, 128, 1); }
static int test_grow_whole(void) { return grow_case("grow, remainder 16", 150, 192, 0); }
static int test_grow_exact(void) { return grow_case("grow, exact fit", 176, 192, 0); }

/* E24: next block allocated -> move; old block freed; contents preserved. */
static int test_grow_moves(void) {
    unsigned char *p = my_malloc(80);
    unsigned char *q = my_malloc(80);
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    fill(p, 80, 21);
    printf("-- E24: before realloc(p, 300), next block allocated\n");
    show_heap();
    unsigned char *r = my_realloc(p, 300);
    HEAP_OK();
    printf("-- after realloc(p, 300)\n");
    show_heap();
    CHECK(r != NULL && r != p, "block must move");
    CHECK(hdr_size(r) == 320 && hdr_alloc(r) == 1, "new block must be 320 bytes");
    CHECK(mismatch(r, 80, 21) < 0, "contents lost at byte %ld", mismatch(r, 80, 21));
    CHECK(hdr_alloc(p) == 0 && hdr_size(p) == 96, "old block must be freed");
    my_free(r);
    my_free(q);
    my_free(guard);
    HEAP_OK();
    return 0;
}

/* E24: free next block exists but is too small -> move, and the free block is untouched. */
static int test_grow_small_next_moves(void) {
    unsigned char *p = my_malloc(80); /* 96 */
    unsigned char *q = my_malloc(16); /* 32 */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    fill(p, 80, 5);
    my_free(q);
    HEAP_OK();
    unsigned char *r = my_realloc(p, 200); /* needs 224, only 96 + 32 = 128 */
    HEAP_OK();
    CHECK(r != NULL && r != p, "block must move");
    CHECK(mismatch(r, 80, 5) < 0, "contents lost");
    my_free(r);
    my_free(guard);
    HEAP_OK();
    return 0;
}

/*
 * E24: a move copies min(old payload, new size) bytes. Here the old payload
 * is 48 (block 64 - 16), the new size 1000, so 48 bytes are copied; we only
 * wrote 40, and those 40 must arrive. Reading past the old payload would be
 * a bug that ASan cannot see (it is all inside the region).
 */
static int test_move_copies_old_size(void) {
    unsigned char *p = my_malloc(40); /* 64: payload 48 */
    unsigned char *q = my_malloc(16);
    HEAP_OK();
    fill(p, 40, 1);
    unsigned char *r = my_realloc(p, 1000);
    HEAP_OK();
    CHECK(r != NULL && r != p, "block must move");
    CHECK(mismatch(r, 40, 1) < 0, "first 40 bytes lost");
    my_free(r);
    my_free(q);
    HEAP_OK();
    return 0;
}

/*
 * E25: failure returns NULL, sets ENOMEM, and leaves the old block valid and unchanged.
 * SIZE_MAX and SIZE_MAX - 15 fail the overflow check before any mmap;
 * SIZE_MAX / 2 + 1 passes it and fails in mmap itself (no 8 EiB mapping).
 * Sizes just above the region (REGION, REGION + 1) are no longer failures:
 * they move to a mapping (E47, tests/test_large.c).
 */
static int test_failure_keeps_block(void) {
    unsigned char *p = my_malloc(80);
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    fill(p, 80, 33);
    size_t sizes[] = {SIZE_MAX, SIZE_MAX - 15, SIZE_MAX / 2 + 1};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        errno = 0;
        void *r = my_realloc(p, sizes[i]);
        HEAP_OK();
        CHECK(r == NULL, "realloc(p, %zu) must fail", sizes[i]);
        CHECK(errno == ENOMEM, "errno must be ENOMEM, got %d", errno);
        CHECK(hdr_alloc(p) == 1 && hdr_size(p) == 96, "old block header changed");
        CHECK(mismatch(p, 80, 33) < 0, "old contents changed at byte %ld", mismatch(p, 80, 33));
    }
    /* The old pointer still works: free it normally. */
    my_free(p);
    HEAP_OK();
    my_free(guard);
    HEAP_OK();
    return 0;
}

/* E26: the last block, next to top, grows in place by moving top up. */
static int test_last_block_grows_into_top(void) {
    unsigned char *spacer = my_malloc(16);
    unsigned char *p = my_malloc(80); /* last block: ends at top */
    HEAP_OK();
    fill(p, 80, 44);
    printf("-- E26: before realloc(p, 200), p ends at top\n");
    show_heap();
    unsigned char *r = my_realloc(p, 200);
    HEAP_OK();
    printf("-- after realloc(p, 200)\n");
    show_heap();
    CHECK(r == p, "last block must grow in place into top");
    CHECK(hdr_alloc(p) == 1 && hdr_size(p) == 224, "block must be allocated, 224 bytes");
    CHECK(mismatch(r, 80, 44) < 0, "contents lost");
    /* top moved to p's header + 224, so the next block's payload is at p + 224. */
    unsigned char *q = my_malloc(16);
    HEAP_OK();
    CHECK(q == p + 224, "top must be right after the grown block (%p vs %p)", (void *)q, (void *)(p + 224));
    my_free(q);
    my_free(r);
    my_free(spacer);
    HEAP_OK();
    return 0;
}

/*
 * E26 near the region end: the region is full except for a 512 KiB + 8 tail
 * and a 64 KiB free hole in the middle. Growing the last block (1 MiB) to
 * 1.25 MiB needs only 256 KiB more, which the tail has. Moving would need a
 * whole new 1.25 MiB block, which neither the hole nor the tail can hold.
 *   layout:  +8 filler | mid (64 KiB) | last (1 MiB) | tail | region end
 *   filler block = REGION - 64K - 1M - 512K - 16, so the tail is 512K + 8
 *   (region usable bytes are REGION - 8, which is 8 mod 16).
 */
static int test_grow_into_top_near_end(void) {
    const size_t K = 1024, M = 1024 * 1024;
    const size_t filler_block = MYALLOC_REGION_SIZE - 64 * K - M - 512 * K - 16;
    unsigned char *filler = my_malloc(filler_block - 16);
    unsigned char *mid = my_malloc(64 * K - 16);
    unsigned char *last = my_malloc(M - 16);
    HEAP_OK();
    CHECK(filler != NULL && mid != NULL && last != NULL, "setup allocations failed");
    unsigned char *region = filler - 16; /* first payload = region start + 16 */
    unsigned char *region_end = region + MYALLOC_REGION_SIZE;
    unsigned char *last_hdr = last - 8;
    CHECK(region_end - (last_hdr + M) == (ptrdiff_t)(512 * K + 8), "tail must be 512 KiB + 8");

    /* The region is full: the tail cannot hold a 512 KiB request (block 512K + 16). */
    errno = 0;
    CHECK(my_malloc(512 * K) == NULL && errno == ENOMEM, "region must be full");
    HEAP_OK();
    my_free(mid); /* a 64 KiB hole, not next to top, so it goes on the list */
    HEAP_OK();
    fill(last, M - 16, 77);
    printf("-- grow near end: before realloc(last, 1.25 MiB - 16)\n");
    show_heap();

    unsigned char *r = my_realloc(last, M + 256 * K - 16); /* block 1.25 MiB */
    HEAP_OK();
    printf("-- after realloc(last, 1.25 MiB - 16)\n");
    show_heap();
    CHECK(r == last, "must grow in place (moving needs 1.25 MiB, nobody has it)");
    CHECK(hdr_size(r) == M + 256 * K, "block must be 1.25 MiB, got %zu", hdr_size(r));
    CHECK(mismatch(r, M - 16, 77) < 0, "contents lost at %ld", mismatch(r, M - 16, 77));
    CHECK(hdr_alloc(mid) == 0 && hdr_size(mid) == 64 * K, "the hole must stay free and unchanged");

    /* Largest block that still fits: room = region_end - header, rounded down to 16. */
    size_t room = (size_t)(region_end - last_hdr); /* 1.5 MiB + 8 */
    size_t max_block = room & ~(size_t)15;
    errno = 0;
    CHECK(my_realloc(r, max_block - 16 + 1) == NULL && errno == ENOMEM, "one byte too many must fail");
    HEAP_OK();
    CHECK(hdr_alloc(r) == 1 && hdr_size(r) == M + 256 * K, "failed grow must keep the old block");
    CHECK(mismatch(r, M - 16, 77) < 0, "failed grow changed contents");
    CHECK(my_realloc(r, max_block - 16) == r, "the exact largest size must grow in place");
    HEAP_OK();
    CHECK(hdr_size(r) == max_block, "block must be %zu, got %zu", max_block, hdr_size(r));
    CHECK(mismatch(r, M - 16, 77) < 0, "contents lost after the largest grow");

    my_free(r);
    HEAP_OK();
    my_free(filler);
    HEAP_OK();
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("null_and_zero", test_null_and_zero);
    failed |= run_isolated("shrink_same", test_shrink_same);
    failed |= run_isolated("shrink_same_block", test_shrink_same_block);
    failed |= run_isolated("shrink_split_128", test_shrink_split_128);
    failed |= run_isolated("shrink_split_32", test_shrink_split_32);
    failed |= run_isolated("shrink_no_split_16", test_shrink_no_split_16);
    failed |= run_isolated("shrink_merges_next", test_shrink_merges_next);
    failed |= run_isolated("grow_split", test_grow_split);
    failed |= run_isolated("grow_whole", test_grow_whole);
    failed |= run_isolated("grow_exact", test_grow_exact);
    failed |= run_isolated("grow_moves", test_grow_moves);
    failed |= run_isolated("grow_small_next_moves", test_grow_small_next_moves);
    failed |= run_isolated("move_copies_old_size", test_move_copies_old_size);
    failed |= run_isolated("failure_keeps_block", test_failure_keeps_block);
    failed |= run_isolated("last_block_grows_into_top", test_last_block_grows_into_top);
    failed |= run_isolated("grow_into_top_near_end", test_grow_into_top_near_end);
    if (failed) {
        return 1;
    }
    puts("realloc: ok");
    return 0;
}

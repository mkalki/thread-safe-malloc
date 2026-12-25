#include "check.h"

#include <stdint.h>
#include <string.h>

/*
 * E14: remainder exactly 32 splits, remainder 16 does not, remainder 48 splits.
 * E15: two small allocations come from one freed large block.
 *
 * Every scenario frees one block of known size, requests a smaller one, and
 * reads the headers directly. Block size = max(32, round_up_16(n + 16)):
 *   malloc(48) -> 64, malloc(64) -> 80, malloc(80) -> 96, malloc(96) -> 112,
 *   malloc(16) -> 32, malloc(208) -> 224.
 * A guard block sits after the big block so it never touches top.
 * Dumps go to stdout so the before/after can be read in the test output.
 */

/* run_isolated leaves the child with _exit, which does not flush stdout. */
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

/* Free a block of 'big_request' bytes, then request 'small_request' from it. */
static int split_case(const char *name, size_t big_request, size_t small_request,
                      size_t want_size, int want_split, int dump) {
    unsigned char *big = my_malloc(big_request);
    HEAP_OK();
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    CHECK(big != NULL && guard != NULL, "setup allocation failed");
    size_t big_size = hdr_size(big);
    my_free(big);
    HEAP_OK();
    if (dump) {
        printf("-- %s: before (block of %zu is free)\n", name, big_size);
        show_heap();
    }

    unsigned char *p = my_malloc(small_request);
    HEAP_OK();
    CHECK(p == big, "%s: request must take the freed block (%p vs %p)", name, (void *)p,
          (void *)big);
    if (dump) {
        printf("-- %s: after p = my_malloc(%zu)\n", name, small_request);
        show_heap();
    }
    CHECK(hdr_alloc(p) == 1, "%s: block not marked allocated", name);
    CHECK(hdr_size(p) == want_size, "%s: block size %zu, expected %zu", name, hdr_size(p),
          want_size);

    /* The remainder, if any, is the block right after p: header = p - 8 + size. */
    size_t remainder = big_size - want_size;
    unsigned char *rest_payload = p + want_size;
    if (want_split) {
        CHECK(remainder >= 32, "%s: test bug, remainder %zu cannot be split", name, remainder);
        CHECK(hdr_alloc(rest_payload) == 0, "%s: remainder not marked free", name);
        CHECK(hdr_size(rest_payload) == remainder, "%s: remainder size %zu, expected %zu", name,
              hdr_size(rest_payload), remainder);
    } else {
        CHECK(big_size == want_size, "%s: block was cut but must not be (%zu vs %zu)", name,
              big_size, want_size);
        /* Next block is the guard, still allocated and at the old position. */
        CHECK(rest_payload == guard, "%s: guard moved", name);
    }
    /* The whole block is still tiled: p, then remainder or guard, are contiguous. */
    my_free(p);
    HEAP_OK();
    my_free(guard);
    HEAP_OK();
    return 0;
}

static int test_remainder_32(void) {
    /* 96-byte block, 64 requested: remainder 32 -> split */
    return split_case("remainder 32", 80, 48, 64, 1, 1);
}

static int test_remainder_16(void) {
    /* 96-byte block, 80 requested: remainder 16 -> no split, whole block used */
    return split_case("remainder 16", 80, 64, 96, 0, 1);
}

static int test_remainder_48(void) {
    /* 112-byte block, 64 requested: remainder 48 -> split */
    return split_case("remainder 48", 96, 48, 64, 1, 0);
}

static int test_remainder_0(void) {
    /* Exact fit: nothing to split. */
    return split_case("remainder 0", 80, 80, 96, 0, 0);
}

/* The remainder block is the one the next request takes (LIFO head). */
static int test_remainder_is_reusable(void) {
    unsigned char *big = my_malloc(80); /* 96 */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    my_free(big);
    HEAP_OK();
    unsigned char *a = my_malloc(48); /* 64 + free 32 */
    HEAP_OK();
    unsigned char *b = my_malloc(16); /* exactly the 32-byte remainder */
    HEAP_OK();
    CHECK(a == big, "first piece must start at the old block");
    CHECK(b == a + 64, "second piece must be the remainder at a + 64, got %p", (void *)b);
    CHECK(hdr_size(b) == 32, "remainder block size changed: %zu", hdr_size(b));
    my_free(a);
    HEAP_OK();
    my_free(b);
    HEAP_OK();
    my_free(guard);
    HEAP_OK();
    return 0;
}

static int test_two_from_one(void) {
    unsigned char *big = my_malloc(208); /* 224-byte block */
    unsigned char *guard = my_malloc(16);
    HEAP_OK();
    CHECK(big != NULL && guard != NULL && hdr_size(big) == 224, "setup");
    my_free(big);
    HEAP_OK();
    printf("-- E15: before (one free block of 224)\n");
    show_heap();

    unsigned char *a = my_malloc(80); /* 96, remainder 128 -> split */
    HEAP_OK();
    unsigned char *b = my_malloc(80); /* 96, remainder 32  -> split */
    HEAP_OK();
    printf("-- E15: after a = my_malloc(80); b = my_malloc(80)\n");
    show_heap();

    CHECK(a == big, "a must start at the freed block");
    CHECK(b == a + 96, "b must follow a inside the same block (a + 96), got %p", (void *)b);
    CHECK(hdr_size(a) == 96 && hdr_size(b) == 96, "piece sizes %zu, %zu", hdr_size(a), hdr_size(b));
    unsigned char *rest = b + 96;
    CHECK(hdr_alloc(rest) == 0 && hdr_size(rest) == 32, "32-byte remainder expected");
    CHECK(rest + 32 == guard, "remainder must end exactly at the guard");

    /* The pieces must not overlap: fill each fully, check each. */
    memset(a, 0xAA, 80);
    memset(b, 0xBB, 80);
    for (int i = 0; i < 80; i++) {
        CHECK(a[i] == 0xAA && b[i] == 0xBB, "payloads overlap at byte %d", i);
    }
    HEAP_OK();
    my_free(a);
    HEAP_OK();
    my_free(b);
    HEAP_OK();
    my_free(guard);
    HEAP_OK();
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("remainder_32", test_remainder_32);
    failed |= run_isolated("remainder_16", test_remainder_16);
    failed |= run_isolated("remainder_48", test_remainder_48);
    failed |= run_isolated("remainder_0", test_remainder_0);
    failed |= run_isolated("remainder_is_reusable", test_remainder_is_reusable);
    failed |= run_isolated("two_from_one", test_two_from_one);
    if (failed) {
        return 1;
    }
    puts("split: ok");
    return 0;
}

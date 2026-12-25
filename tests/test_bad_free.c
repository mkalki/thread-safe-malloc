#include "check.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * E10: a double free is ignored (normal build) and the block is on the free
 *      list only once.
 * E11: pointers outside the region, misaligned pointers and interior
 *      pointers are ignored. Interior-pointer detection is best effort: it
 *      works here because the payload is zeroed, so the word before the
 *      interior pointer is not a valid header. Payload bytes that happen to
 *      look like a header and footer would fool it.
 * The MYALLOC_DEBUG abort path is in test_debug_free.c.
 */

static int alloc_bit(const void *p) {
    return (int)(*(const size_t *)((const unsigned char *)p - 8) & 1);
}

static int test_double_free(void) {
    void *a = my_malloc(48);
    HEAP_OK();
    void *guard = my_malloc(16);
    HEAP_OK();
    my_free(a);
    HEAP_OK();
    my_free(a); /* ignored */
    HEAP_OK();

    /* If the second free had pushed a again, it would come back twice. */
    void *first = my_malloc(48);
    HEAP_OK();
    void *second = my_malloc(48);
    HEAP_OK();
    CHECK(first == a, "freed block not reused");
    CHECK(second != a, "double free put the block on the free list twice");
    my_free(first);
    HEAP_OK();
    my_free(second);
    HEAP_OK();
    my_free(guard);
    HEAP_OK();
    return 0;
}

static int test_foreign_pointers(void) {
    unsigned char *a = my_malloc(256);
    HEAP_OK();
    CHECK(a != NULL, "my_malloc(256)");
    memset(a, 0, 256);

    int on_stack = 0;
    my_free(&on_stack); /* outside the region */
    HEAP_OK();

    void *from_glibc = malloc(64);
    CHECK(from_glibc != NULL, "glibc malloc");
    my_free(from_glibc); /* outside the region */
    HEAP_OK();
    free(from_glibc);

    my_free(a + 1); /* misaligned */
    HEAP_OK();
    my_free(a + 8); /* misaligned (8 mod 16) */
    HEAP_OK();
    my_free(a + 32); /* aligned interior pointer; word before it is 0 */
    HEAP_OK();

    CHECK(alloc_bit(a) == 1, "a bad free changed the real block");
    /* Nothing went on the free list: a same-size request must not get a or a + 32. */
    void *b = my_malloc(256);
    HEAP_OK();
    CHECK(b != a && b != a + 32, "a bad free put memory on the free list");

    my_free(a);
    HEAP_OK();
    my_free(b);
    HEAP_OK();
    return 0;
}

/*
 * Pointers inside the mapping but not at a block: the region start itself
 * (aligned, before the first payload) and the unused space above top.
 * Runs in a fresh child, so a is the first block and region start = a - 16.
 */
static int test_region_edges(void) {
    unsigned char *a = my_malloc(16);
    HEAP_OK();
    CHECK(a != NULL, "my_malloc(16)");
    unsigned char *region_start = a - 16;
    my_free(region_start); /* aligned, but before the first payload */
    HEAP_OK();
    my_free(a + 4096); /* aligned, above top */
    HEAP_OK();
    CHECK(alloc_bit(a) == 1, "a bad free changed the first block");
    void *b = my_malloc(16);
    HEAP_OK();
    CHECK(b != a, "a bad free put memory on the free list");
    my_free(a);
    HEAP_OK();
    my_free(b);
    HEAP_OK();
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("region_edges", test_region_edges);
    failed |= run_isolated("double_free", test_double_free);
    failed |= run_isolated("foreign_pointers", test_foreign_pointers);
    if (failed) {
        return 1;
    }
    puts("bad_free: ok");
    return 0;
}

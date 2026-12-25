#include "check.h"

#include <stdint.h>
#include <string.h>

/*
 * E9:  my_free(NULL) is safe, before and after the region exists.
 * E12: a freed block is reused by a later same-size allocation (LIFO).
 * E13: the free list holds exactly the freed blocks: they come back one
 *      each, in LIFO order, and then allocation moves on to top.
 * Plus first-fit order and removal from the head, middle, tail and only
 * node of the list.
 *
 * Block sizes used below (max(32, round_up_16(n + 16))):
 *   my_malloc(16) -> 32,  my_malloc(48) -> 64,  my_malloc(80) -> 96.
 */

/* Allocated bit of the block that owns payload p (header = p - 8). */
static int alloc_bit(const void *p) {
    return (int)(*(const size_t *)((const unsigned char *)p - 8) & 1);
}

/*
 * Since coalescing, two neighbouring free blocks merge, and a free block
 * that ends at top is absorbed into top. The list-order tests below need
 * the freed blocks to stay separate, so an allocated 32-byte spacer sits
 * after each block under test. The spacers are never freed mid-test.
 */
static void *spacer(void) {
    return my_malloc(16);
}

static int test_free_null(void) {
    my_free(NULL); /* before the first my_malloc: region not mapped yet */
    HEAP_OK();
    void *p = my_malloc(16);
    HEAP_OK();
    CHECK(p != NULL, "my_malloc(16)");
    my_free(NULL); /* after the region exists */
    HEAP_OK();
    CHECK(alloc_bit(p) == 1, "my_free(NULL) changed another block");
    my_free(p);
    HEAP_OK();
    return 0;
}

static int test_reuse_same_size(void) {
    unsigned char *a = my_malloc(48);
    HEAP_OK();
    CHECK(a != NULL, "my_malloc(48)");
    memset(a, 0x11, 48);
    my_free(a);
    HEAP_OK();
    CHECK(alloc_bit(a) == 0, "freed block still marked allocated");
    unsigned char *b = my_malloc(48);
    HEAP_OK();
    CHECK(b == a, "same-size allocation did not reuse the freed block (%p vs %p)",
          (void *)b, (void *)a);
    CHECK(alloc_bit(b) == 1, "reused block not marked allocated");
    my_free(b);
    HEAP_OK();
    return 0;
}

static int test_lifo_and_count(void) {
    void *p[4];
    void *sp[3];
    for (int i = 0; i < 4; i++) {
        p[i] = my_malloc(80);
        HEAP_OK();
        CHECK(p[i] != NULL, "my_malloc(80) #%d", i);
        if (i < 3) {
            sp[i] = spacer(); /* keeps p[i] and p[i+1] from coalescing */
            HEAP_OK();
        }
    }
    /* A guard block after p[3]; a later allocation from top lands above it. */
    void *guard = my_malloc(16);
    HEAP_OK();

    for (int i = 0; i < 4; i++) {
        my_free(p[i]);
        HEAP_OK();
    }
    /* LIFO: the last block freed comes back first. */
    for (int i = 3; i >= 0; i--) {
        void *q = my_malloc(80);
        HEAP_OK();
        CHECK(q == p[i], "LIFO order: got %p, expected %p", q, p[i]);
    }
    /* All four were taken back; the list holds none of them now. */
    void *fresh = my_malloc(80);
    HEAP_OK();
    for (int i = 0; i < 4; i++) {
        CHECK(fresh != p[i], "a block came back twice from the free list");
    }
    CHECK((unsigned char *)fresh > (unsigned char *)guard,
          "with an empty list, allocation must come from top");

    for (int i = 0; i < 4; i++) {
        my_free(p[i]);
        HEAP_OK();
    }
    for (int i = 0; i < 3; i++) {
        my_free(sp[i]);
        HEAP_OK();
    }
    my_free(guard);
    HEAP_OK();
    my_free(fresh);
    HEAP_OK();
    return 0;
}

/*
 * First fit, not best fit: with a 96-byte block at the head and a 32-byte
 * block behind it, a 32-byte request takes the 96-byte head block.
 * The rest (96 - 32 = 64) is split off and pushed on the list head.
 */
static int test_first_fit(void) {
    void *small = my_malloc(16); /* 32-byte block */
    HEAP_OK();
    void *sp1 = spacer();
    HEAP_OK();
    void *big = my_malloc(80); /* 96-byte block */
    HEAP_OK();
    void *sp2 = spacer(); /* big must not end at top */
    HEAP_OK();
    my_free(small);
    HEAP_OK();
    my_free(big); /* list: big -> small */
    HEAP_OK();
    void *q = my_malloc(16);
    HEAP_OK();
    CHECK(q == big, "first fit must take the head block that fits");
    size_t size = *(size_t *)((unsigned char *)q - 8) & ~(size_t)15;
    /* 96 - 32 = 64 >= 32, so the block is split: q keeps 32, 64 is pushed. */
    CHECK(size == 32, "96-byte block must be split to 32, got %zu", size);

    /* A request no free block can hold skips the list and uses top. */
    void *r = my_malloc(200);
    HEAP_OK();
    CHECK(r != small && (unsigned char *)r > (unsigned char *)big, "too-big request must use top");

    /* List is now: 64-byte remainder (head) -> small. First fit takes the head. */
    void *s = my_malloc(16);
    HEAP_OK();
    CHECK((unsigned char *)s == (unsigned char *)q + 32,
          "first fit must take the 64-byte remainder at q + 32");
    void *t = my_malloc(16); /* head is now the 32-byte leftover of that split */
    HEAP_OK();
    CHECK((unsigned char *)t == (unsigned char *)s + 32, "second remainder must be reused");
    void *u = my_malloc(16);
    HEAP_OK();
    CHECK(u == small, "the original small block must be reused last");
    my_free(t);
    HEAP_OK();
    my_free(u);
    HEAP_OK();
    my_free(q);
    HEAP_OK();
    my_free(r);
    HEAP_OK();
    my_free(s);
    HEAP_OK();
    my_free(sp1);
    HEAP_OK();
    my_free(sp2);
    HEAP_OK();
    return 0;
}

/*
 * Removal from each position. Free a (32), b (96), c (32) in that order:
 * list = c -> b -> a.
 *   my_malloc(80) needs 96: skips c, takes b (middle).  list = c -> a
 *   my_malloc(16) takes c (head).                       list = a
 *   my_malloc(16) takes a (only node).                  list = empty
 * Then, for the tail: free x (96), y (32): list = y -> x.
 *   my_malloc(80) skips y, takes x (tail).              list = y
 */
static int test_remove_positions(void) {
    void *a = my_malloc(16);
    HEAP_OK();
    CHECK(spacer() != NULL, "spacer");
    HEAP_OK();
    void *b = my_malloc(80);
    HEAP_OK();
    CHECK(spacer() != NULL, "spacer");
    HEAP_OK();
    void *c = my_malloc(16);
    HEAP_OK();
    CHECK(spacer() != NULL, "spacer");
    HEAP_OK();
    my_free(a);
    HEAP_OK();
    my_free(b);
    HEAP_OK();
    my_free(c);
    HEAP_OK();

    CHECK(my_malloc(80) == b, "middle removal");
    HEAP_OK();
    CHECK(my_malloc(16) == c, "head removal");
    HEAP_OK();
    CHECK(my_malloc(16) == a, "only-node removal");
    HEAP_OK();

    void *x = my_malloc(80);
    HEAP_OK();
    CHECK(spacer() != NULL, "spacer");
    HEAP_OK();
    void *y = my_malloc(16);
    HEAP_OK();
    CHECK(spacer() != NULL, "spacer");
    HEAP_OK();
    my_free(x);
    HEAP_OK();
    my_free(y); /* list = y -> x */
    HEAP_OK();
    CHECK(my_malloc(80) == x, "tail removal");
    HEAP_OK();
    CHECK(my_malloc(16) == y, "list still intact after tail removal");
    HEAP_OK();
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("free_null", test_free_null);
    failed |= run_isolated("reuse_same_size", test_reuse_same_size);
    failed |= run_isolated("lifo_and_count", test_lifo_and_count);
    failed |= run_isolated("first_fit", test_first_fit);
    failed |= run_isolated("remove_positions", test_remove_positions);
    if (failed) {
        return 1;
    }
    puts("free: ok");
    return 0;
}

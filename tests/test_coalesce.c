#include "check.h"

#include <stdint.h>
#include <string.h>

/*
 * E16-E20: coalescing with boundary tags.
 *
 * my_malloc(48) gives a 64-byte block, so three neighbours merge into 192.
 * Fresh heap layout (run_isolated gives every scenario its own heap):
 *   block k (0-based) has header at +8 + 64*k and payload at +16 + 64*k.
 * "Guard" blocks stay allocated around the blocks under test, so a merge
 * cannot be mistaken for absorption into top or for the region start.
 */

static size_t hdr_size(const void *payload) {
    return *(const size_t *)((const unsigned char *)payload - 8) & ~(size_t)15;
}

static int hdr_alloc(const void *payload) {
    return (int)(*(const size_t *)((const unsigned char *)payload - 8) & 1);
}

/* Footer of the block whose payload is p: payload + size - 16. */
static size_t ftr_word(const void *payload) {
    return *(const size_t *)((const unsigned char *)payload + hdr_size(payload) - 16);
}

static void show_heap(void) {
    my_heap_dump(stdout);
    fflush(stdout);
}

/* Capture my_heap_dump into buf (no malloc: fmemopen on a caller buffer). */
static int dump_to(char *buf, size_t n) {
    memset(buf, 0, n);
    FILE *f = fmemopen(buf, n - 1, "w");
    if (f == NULL) {
        return -1;
    }
    my_heap_dump(f);
    fclose(f);
    return 0;
}

/* One 64-byte block: 48 + 16 bytes of header and footer. */
static unsigned char *blk(void) {
    return my_malloc(48);
}

/* Common check: the merged block is free, has the size, and header == footer. */
static int merged(const char *name, unsigned char *first, size_t want) {
    CHECK(hdr_alloc(first) == 0, "%s: merged block not free", name);
    CHECK(hdr_size(first) == want, "%s: merged size %zu, expected %zu", name, hdr_size(first),
          want);
    CHECK(ftr_word(first) == *(const size_t *)(first - 8), "%s: footer != header after merge",
          name);
    return 0;
}

/* ---- E16: four cases around block c: g1 g2 [b c d] g3 g4 ---- */

static unsigned char *g1, *b, *c, *d, *g2;

static int setup5(void) {
    g1 = blk();
    b = blk();
    c = blk();
    d = blk();
    g2 = blk();
    HEAP_OK();
    CHECK(g1 && b && c && d && g2, "setup allocations");
    CHECK(b == g1 + 64 && c == b + 64 && d == c + 64 && g2 == d + 64, "blocks not contiguous");
    return 0;
}

static int test_neither(void) {
    if (setup5()) return 1;
    my_free(c);
    HEAP_OK();
    if (merged("neither", c, 64)) return 1;
    CHECK(hdr_alloc(b) == 1 && hdr_alloc(d) == 1, "neighbours must stay allocated");
    return 0;
}

static int test_prev_only(void) {
    if (setup5()) return 1;
    my_free(b);
    HEAP_OK();
    printf("-- E16 prev only: after free(b), before free(c)\n");
    show_heap();
    my_free(c);
    HEAP_OK();
    printf("-- E16 prev only: after free(c)\n");
    show_heap();
    if (merged("prev only", b, 128)) return 1;
    CHECK(hdr_alloc(d) == 1, "d must stay allocated");
    return 0;
}

static int test_next_only(void) {
    if (setup5()) return 1;
    my_free(d);
    HEAP_OK();
    my_free(c);
    HEAP_OK();
    if (merged("next only", c, 128)) return 1;
    CHECK(hdr_alloc(b) == 1, "b must stay allocated");
    return 0;
}

static int test_both(void) {
    if (setup5()) return 1;
    my_free(b);
    HEAP_OK();
    my_free(d);
    HEAP_OK();
    printf("-- E16 both: after free(b), free(d), before free(c)\n");
    show_heap();
    my_free(c);
    HEAP_OK();
    printf("-- E16 both: after free(c)\n");
    show_heap();
    if (merged("both", b, 192)) return 1;
    CHECK(hdr_alloc(g1) == 1 && hdr_alloc(g2) == 1, "guards must stay allocated");
    return 0;
}

/* ---- E17: first block in the region has no previous neighbour ---- */

static int test_first_block(void) {
    unsigned char *a = blk();
    unsigned char *x = blk();
    unsigned char *y = blk(); /* keeps x away from top */
    HEAP_OK();
    CHECK(a && x && y, "setup");
    my_free(a); /* first block, next is allocated: must not read +0 as a footer */
    HEAP_OK();
    if (merged("first alone", a, 64)) return 1;
    my_free(x); /* next of a is free: first block merges forward */
    HEAP_OK();
    printf("-- E17: first block merged with its next neighbour\n");
    show_heap();
    if (merged("first + next", a, 128)) return 1;
    CHECK(hdr_alloc(y) == 1, "y must stay allocated");
    return 0;
}

/* ---- E18: a block ending at top is absorbed, top moves down ---- */

static int test_absorb_into_top(void) {
    char buf[2048];
    unsigned char *a = blk();
    unsigned char *x = blk(); /* last block, ends at top (+136) */
    HEAP_OK();
    CHECK(a && x, "setup");
    CHECK(dump_to(buf, sizeof buf) == 0 && strstr(buf, "top +136") != NULL, "top before: +136");
    my_free(x);
    HEAP_OK();
    printf("-- E18: after free(x), x was the last block\n");
    show_heap();
    CHECK(dump_to(buf, sizeof buf) == 0, "dump");
    CHECK(strstr(buf, "top +72") != NULL, "top must move down to x's header (+72)");
    CHECK(strstr(buf, "free list: empty") != NULL, "absorbed block must not be on the free list");
    CHECK(hdr_alloc(a) == 1, "a must stay allocated");
    /* The space is reusable: the next request is carved from top at the same place. */
    unsigned char *again = blk();
    HEAP_OK();
    CHECK(again == x, "reallocation must reuse x's address (%p vs %p)", (void *)again, (void *)x);
    return 0;
}

/* Absorbed block that also merges backwards: everything collapses into top. */
static int test_absorb_with_previous(void) {
    char buf[2048];
    unsigned char *a = blk();
    unsigned char *x = blk();
    unsigned char *y = blk();
    HEAP_OK();
    CHECK(a && x && y, "setup");
    my_free(a);
    HEAP_OK();
    my_free(x);
    HEAP_OK();
    my_free(y); /* merges with the free (a+x) block, which then ends at top */
    HEAP_OK();
    printf("-- E18: after free(a), free(x), free(y): all merged into top\n");
    show_heap();
    CHECK(dump_to(buf, sizeof buf) == 0, "dump");
    CHECK(strstr(buf, "top +8") != NULL, "top must return to the first header (+8)");
    CHECK(strstr(buf, "free list: empty") != NULL, "free list must be empty");
    return 0;
}

/* ---- E19: three neighbours, all six free orders ---- */

static int order_case(int i, int j, int k) {
    unsigned char *left = blk();
    unsigned char *p[3];
    p[0] = blk();
    p[1] = blk();
    p[2] = blk();
    unsigned char *right = blk();
    HEAP_OK();
    CHECK(left && p[0] && p[1] && p[2] && right, "setup");
    int order[3] = {i, j, k};
    for (int s = 0; s < 3; s++) {
        my_free(p[order[s]]);
        HEAP_OK();
    }
    printf("-- E19 order %d,%d,%d: after the third free\n", i, j, k);
    show_heap();
    if (merged("three neighbours", p[0], 192)) return 1;
    CHECK(hdr_alloc(left) == 1 && hdr_alloc(right) == 1, "guards must stay allocated");
    /* One block of 192 holds a 176-byte request: it must reuse the merged space. */
    unsigned char *big = my_malloc(176);
    HEAP_OK();
    CHECK(big == p[0], "large allocation must reuse the merged block (%p vs %p)", (void *)big,
          (void *)p[0]);
    CHECK(hdr_size(big) == 192, "whole merged block expected, got %zu", hdr_size(big));
    return 0;
}

static int test_order_012(void) { return order_case(0, 1, 2); }
static int test_order_021(void) { return order_case(0, 2, 1); }
static int test_order_102(void) { return order_case(1, 0, 2); }
static int test_order_120(void) { return order_case(1, 2, 0); }
static int test_order_201(void) { return order_case(2, 0, 1); }
static int test_order_210(void) { return order_case(2, 1, 0); }

/* ---- E20: random workload, checker (incl. no-adjacent-free) after every op ---- */

static int test_random(void) {
    enum { SLOTS = 48, OPS = 3000 };
    unsigned char *slot[SLOTS] = {0};
    size_t len[SLOTS] = {0};
    uint32_t state = 12345; /* tiny LCG; no rand(), so the sequence is the same everywhere */
    for (int op = 0; op < OPS; op++) {
        state = state * 1664525u + 1013904223u;
        int s = (int)((state >> 16) % SLOTS);
        if (slot[s] == NULL) {
            state = state * 1664525u + 1013904223u;
            len[s] = 1 + (state >> 16) % 300;
            slot[s] = my_malloc(len[s]);
            CHECK(slot[s] != NULL, "malloc(%zu) failed", len[s]);
            memset(slot[s], s + 1, len[s]);
        } else {
            for (size_t i = 0; i < len[s]; i++) {
                CHECK(slot[s][i] == (unsigned char)(s + 1), "slot %d corrupted at byte %zu", s, i);
            }
            my_free(slot[s]);
            slot[s] = NULL;
        }
        HEAP_OK();
    }
    for (int s = 0; s < SLOTS; s++) {
        if (slot[s] != NULL) {
            my_free(slot[s]);
            HEAP_OK();
        }
    }
    /* Everything freed and fully coalesced: only top and an empty list remain. */
    char buf[2048];
    CHECK(dump_to(buf, sizeof buf) == 0, "dump");
    CHECK(strstr(buf, "top +8") != NULL, "after freeing everything top must be +8");
    CHECK(strstr(buf, "free list: empty") != NULL, "free list must be empty");
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("neither", test_neither);
    failed |= run_isolated("prev_only", test_prev_only);
    failed |= run_isolated("next_only", test_next_only);
    failed |= run_isolated("both", test_both);
    failed |= run_isolated("first_block", test_first_block);
    failed |= run_isolated("absorb_into_top", test_absorb_into_top);
    failed |= run_isolated("absorb_with_previous", test_absorb_with_previous);
    failed |= run_isolated("order_012", test_order_012);
    failed |= run_isolated("order_021", test_order_021);
    failed |= run_isolated("order_102", test_order_102);
    failed |= run_isolated("order_120", test_order_120);
    failed |= run_isolated("order_201", test_order_201);
    failed |= run_isolated("order_210", test_order_210);
    failed |= run_isolated("random", test_random);
    if (failed) {
        return 1;
    }
    puts("coalesce: ok");
    return 0;
}

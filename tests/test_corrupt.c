#include "check.h"

#include <stdint.h>
#include <string.h>

/*
 * E35: the only test that corrupts the heap on purpose. It proves that
 * my_heap_check() catches each kind of damage and names the right
 * invariant. Each case runs in its own forked child with a fresh heap,
 * breaks one word, checks the result, restores the word, and checks that
 * the heap is consistent again. my_heap_check prints one line to stderr
 * for each detected problem; those lines are expected here.
 *
 * Layout used (fresh heap, my_malloc(48) gives a 64-byte block):
 *   a: header +8,   b: header +72,   c: header +136,   top +200
 *
 * MYALLOC_HEAP_MISALIGNED has no case: every header is at 8 mod 16 as
 * long as sizes are multiples of 16, and a size with bit 3 set is already
 * reported as BAD_FLAGS. The check stays in the code as a guard.
 */

static size_t *hdr_of(void *p) {
    return (size_t *)((unsigned char *)p - 8);       /* header = payload - 8 */
}

static size_t *ftr_of(void *p) {
    size_t size = *hdr_of(p) & ~(size_t)15;
    return (size_t *)((unsigned char *)p + size - 16); /* footer = payload + size - 16 */
}

static void **next_of(void *p) {
    return (void **)p;                               /* next link = first payload word */
}

static void **prev_of(void *p) {
    return (void **)((unsigned char *)p + 8);        /* prev link = second payload word */
}

static unsigned char *a, *b, *c;

static int setup(void) {
    a = my_malloc(48);
    HEAP_OK();
    b = my_malloc(48);
    HEAP_OK();
    c = my_malloc(48);
    HEAP_OK();
    CHECK(a && b && c, "setup allocations");
    return 0;
}

/* Overwrite *word with bad, expect `code`, restore, expect OK. */
static int expect_code(size_t *word, size_t bad, int code) {
    size_t saved = *word;
    *word = bad;
    int rc = my_heap_check();
    *word = saved;
    CHECK(rc == code, "expected heap check code %d, got %d", code, rc);
    HEAP_OK();
    return 0;
}

static int bad_flags(void) {
    if (setup()) return 1;
    return expect_code(hdr_of(b), *hdr_of(b) | 2, MYALLOC_HEAP_BAD_FLAGS);
}

static int bad_size(void) {
    if (setup()) return 1;
    return expect_code(hdr_of(b), 16 | 1, MYALLOC_HEAP_BAD_SIZE);
}

static int out_of_bounds(void) {
    if (setup()) return 1;
    return expect_code(hdr_of(c), ((size_t)1 << 20) | 1, MYALLOC_HEAP_OUT_OF_BOUNDS);
}

static int header_grows(void) {
    /* a's header claims 128 bytes: its "footer" is now inside b, so it mismatches. */
    if (setup()) return 1;
    return expect_code(hdr_of(a), 128 | 1, MYALLOC_HEAP_FOOTER);
}

static int footer_flipped(void) {
    if (setup()) return 1;
    return expect_code(ftr_of(b), *ftr_of(b) ^ 1, MYALLOC_HEAP_FOOTER);
}

static int list_node_allocated(void) {
    /* Free a; point its next link at allocated b. */
    if (setup()) return 1;
    my_free(a);
    HEAP_OK();
    return expect_code((size_t *)next_of(a), (size_t)(uintptr_t)hdr_of(b), MYALLOC_HEAP_LIST_NODE);
}

static int list_node_outside(void) {
    /* Free a; point its next link at the stack. */
    if (setup()) return 1;
    my_free(a);
    HEAP_OK();
    int on_stack = 0;
    return expect_code((size_t *)next_of(a), (size_t)(uintptr_t)&on_stack, MYALLOC_HEAP_LIST_NODE);
}

static int list_links(void) {
    /* Free a then c: list c -> a, so a.prev == c. Break a.prev.
     * A guard block after c keeps c off top; otherwise freeing c would
     * absorb it into top and it would never reach the list. */
    if (setup()) return 1;
    CHECK(my_malloc(48) != NULL, "guard allocation");
    HEAP_OK();
    my_free(a);
    HEAP_OK();
    my_free(c);
    HEAP_OK();
    return expect_code((size_t *)prev_of(a), 0, MYALLOC_HEAP_LIST_LINKS);
}

static int free_count(void) {
    /* b looks free (bit cleared in header and footer) but is not on the list. */
    if (setup()) return 1;
    size_t *h = hdr_of(b), *f = ftr_of(b);
    size_t saved = *h;
    *h &= ~(size_t)1;
    *f &= ~(size_t)1;
    int rc = my_heap_check();
    *h = saved;
    *f = saved;
    CHECK(rc == MYALLOC_HEAP_FREE_COUNT, "expected FREE_COUNT, got %d", rc);
    HEAP_OK();
    return 0;
}

static int adjacent_free(void) {
    /* Free a (first block, on the list), then mark b free by hand in header and footer.
     * a and b are now two adjacent free blocks, which coalescing must never leave behind. */
    if (setup()) return 1;
    my_free(a);
    HEAP_OK();
    size_t *h = hdr_of(b), *f = ftr_of(b);
    size_t saved = *h;
    *h &= ~(size_t)1;
    *f &= ~(size_t)1;
    int rc = my_heap_check();
    *h = saved;
    *f = saved;
    CHECK(rc == MYALLOC_HEAP_ADJACENT_FREE, "expected ADJACENT_FREE, got %d", rc);
    HEAP_OK();
    return 0;
}

static int free_at_top(void) {
    /* A free block that ends at top must have been absorbed into top (E18).
     * Build a heap where that is the ONLY broken rule: free a (a stays on
     * the list, because b keeps it off top), then mark c (the last block)
     * free by hand and link it after a, so the list a -> c holds every free
     * block, links are symmetric and no two free blocks touch. */
    if (setup()) return 1;
    my_free(a);
    HEAP_OK();
    size_t *h = hdr_of(c), *f = ftr_of(c);
    size_t saved_h = *h;
    void *saved_next_c = *next_of(c), *saved_prev_c = *prev_of(c), *saved_next_a = *next_of(a);
    *h &= ~(size_t)1;
    *f &= ~(size_t)1;
    *next_of(c) = NULL;          /* c is the tail */
    *prev_of(c) = hdr_of(a);     /* links hold headers: header = payload - 8 */
    *next_of(a) = hdr_of(c);
    int rc = my_heap_check();
    *next_of(a) = saved_next_a;
    *prev_of(c) = saved_prev_c;
    *next_of(c) = saved_next_c;
    *h = saved_h;
    *f = saved_h;
    CHECK(rc == MYALLOC_HEAP_FREE_AT_TOP, "expected FREE_AT_TOP, got %d", rc);
    HEAP_OK();
    return 0;
}

static int mapped_header(void) {
    /* A mapped block (E47) whose header loses its mapped bit, then whose
     * length stops being a whole number of pages. Restored before the free,
     * because my_free trusts the length when it calls munmap. */
    unsigned char *m = my_malloc(MYALLOC_MAX_REGION_REQUEST + 1);
    HEAP_OK();
    CHECK(m != NULL, "mapped allocation");
    size_t *h = hdr_of(m); /* header = payload - 8, also for mapped blocks */
    if (expect_code(h, *h & ~(size_t)2, MYALLOC_HEAP_MAPPED)) return 1;
    if (expect_code(h, *h + 16, MYALLOC_HEAP_MAPPED)) return 1;
    my_free(m);
    HEAP_OK();
    return 0;
}

static int list_cycle(void) {
    /* Free a then c: list c -> a. Point a.next back at c: a cycle.
     * Guard block after c: same reason as in list_links. */
    if (setup()) return 1;
    CHECK(my_malloc(48) != NULL, "guard allocation");
    HEAP_OK();
    my_free(a);
    HEAP_OK();
    my_free(c);
    HEAP_OK();
    return expect_code((size_t *)next_of(a), (size_t)(uintptr_t)hdr_of(c), MYALLOC_HEAP_LIST_LINKS);
}

/* my_heap_dump prints one line per block and the free list. */
static int dump_format(void) {
    void *x = my_malloc(40);   /* 64-byte block at +8 */
    HEAP_OK();
    void *y = my_malloc(100);  /* 128-byte block at +72 */
    HEAP_OK();
    my_free(x);
    HEAP_OK();
    char buf[1024] = {0};
    FILE *f = fmemopen(buf, sizeof buf - 1, "w");
    CHECK(f != NULL, "fmemopen");
    my_heap_dump(f);
    fclose(f);
    fputs(buf, stdout);
    CHECK(strstr(buf, "top +200") != NULL, "dump: top offset");
    CHECK(strstr(buf, "+8        size 64       free   next -  prev -") != NULL, "dump: free block line");
    CHECK(strstr(buf, "+72       size 128      alloc") != NULL, "dump: allocated block line");
    CHECK(strstr(buf, "free list: +8\n") != NULL, "dump: free list line");
    my_free(y);
    HEAP_OK();
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("bad_flags", bad_flags);
    failed |= run_isolated("bad_size", bad_size);
    failed |= run_isolated("out_of_bounds", out_of_bounds);
    failed |= run_isolated("header_grows", header_grows);
    failed |= run_isolated("footer_flipped", footer_flipped);
    failed |= run_isolated("list_node_allocated", list_node_allocated);
    failed |= run_isolated("list_node_outside", list_node_outside);
    failed |= run_isolated("list_links", list_links);
    failed |= run_isolated("list_cycle", list_cycle);
    failed |= run_isolated("free_count", free_count);
    failed |= run_isolated("adjacent_free", adjacent_free);
    failed |= run_isolated("free_at_top", free_at_top);
    failed |= run_isolated("mapped_header", mapped_header);
    failed |= run_isolated("dump_format", dump_format);
    if (failed) {
        return 1;
    }
    puts("corrupt: ok");
    return 0;
}

#include "check.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

/*
 * E3, E47: requests the region can never hold get their own mmap.
 * BIG is one byte over the largest region request, so it must be mapped.
 * Headers are read directly: header = payload - 8; a mapped block's header
 * holds (mapping length | 2 | 1): bit 1 = mapped, bit 0 = allocated.
 * Each scenario runs in a fresh process (run_isolated).
 */
#define BIG (MYALLOC_MAX_REGION_REQUEST + 1)
#define MAPPED_FLAGS ((size_t)3)

static size_t hdr_word(const void *payload) {
    return *(const size_t *)((const unsigned char *)payload - 8);
}

static int is_mapped(const void *payload) {
    return (hdr_word(payload) & 15) == MAPPED_FLAGS;
}

/* The block really holds n writable bytes: write and read back first, middle and last. */
static int writable(unsigned char *p, size_t n) {
    p[0] = 0x11;
    p[n / 2] = 0x22;
    p[n - 1] = 0x33;
    return p[0] == 0x11 && p[n / 2] == 0x22 && p[n - 1] == 0x33;
}

/* The boundary: MAX_REGION_REQUEST stays in the region, one byte more is mapped. */
static int test_boundary(void) {
    unsigned char *big = my_malloc(BIG);
    HEAP_OK();
    CHECK(big != NULL, "my_malloc(MAX_REGION_REQUEST + 1) must succeed");
    CHECK(((uintptr_t)big & 15) == 0, "mapped payload must be 16-byte aligned");
    CHECK(is_mapped(big), "header 0x%zx must have the mapped and allocated bits", hdr_word(big));
    CHECK((hdr_word(big) & ~(size_t)15) >= BIG + 16, "mapping must hold payload + 16-byte header");
    CHECK(writable(big, BIG), "all BIG bytes must be writable");

    unsigned char *fits = my_malloc(MYALLOC_MAX_REGION_REQUEST); /* the largest region block */
    HEAP_OK();
    CHECK(fits != NULL, "the largest region request must still fit in a fresh region");
    CHECK(!is_mapped(fits) && (hdr_word(fits) & 1) == 1, "the largest region request must not be mapped");

    my_free(big);
    HEAP_OK();
    my_free(fits);
    HEAP_OK();
    return 0;
}

/* Several mapped blocks mixed with region blocks, freed in an order that hits head, middle and tail of the list. */
static int test_many(void) {
    unsigned char *m[3];
    unsigned char *r = my_malloc(100);
    HEAP_OK();
    for (int i = 0; i < 3; i++) {
        m[i] = my_malloc(BIG + (size_t)i * 4096);
        HEAP_OK();
        CHECK(m[i] != NULL && is_mapped(m[i]), "mapped block %d", i);
        memset(m[i], 0x40 + i, 64);
    }
    CHECK(m[0] != m[1] && m[1] != m[2], "mapped blocks must be distinct");
    my_free(m[1]); /* middle of the list */
    HEAP_OK();
    CHECK(m[0][63] == 0x40 && m[2][63] == 0x42, "other mapped blocks must be untouched");
    my_free(m[2]); /* list head (newest) */
    HEAP_OK();
    my_free(m[0]); /* last one */
    HEAP_OK();
    my_free(r);
    HEAP_OK();
    return 0;
}

/* A mapped request does not need the region: the region stays unmapped. */
static int test_region_untouched(void) {
    unsigned char *big = my_malloc(BIG);
    HEAP_OK();
    CHECK(big != NULL, "my_malloc(BIG)");
    char buf[512] = {0};
    FILE *f = fmemopen(buf, sizeof buf - 1, "w");
    CHECK(f != NULL, "fmemopen");
    my_heap_dump(f);
    fclose(f);
    fputs(buf, stdout);
    CHECK(strstr(buf, "heap: not mapped") != NULL, "the region must not be created for a mapped request");
    CHECK(strstr(buf, "mapped:") != NULL, "the dump must list mapped blocks");
    my_free(big);
    HEAP_OK();
    return 0;
}

/* realloc: region -> mapped -> bigger mapped -> region, contents kept each time. */
static int test_realloc(void) {
    unsigned char *p = my_malloc(100);
    HEAP_OK();
    for (int i = 0; i < 100; i++) p[i] = (unsigned char)(i + 1);

    unsigned char *q = my_realloc(p, BIG); /* region block moves to a mapping */
    HEAP_OK();
    CHECK(q != NULL && is_mapped(q), "realloc to BIG must give a mapped block");
    for (int i = 0; i < 100; i++) CHECK(q[i] == (unsigned char)(i + 1), "byte %d lost moving to mmap", i);
    q[BIG - 1] = 0x77;

    unsigned char *s = my_realloc(q, BIG); /* same size: stays */
    HEAP_OK();
    CHECK(s == q, "realloc of a mapped block to a size that still fits must not move");

    unsigned char *t = my_realloc(s, BIG + 10 * 4096); /* larger than the mapping: moves */
    HEAP_OK();
    CHECK(t != NULL && is_mapped(t), "growing a mapped block must give a mapped block");
    CHECK(t[0] == 1 && t[99] == 100 && t[BIG - 1] == 0x77, "contents lost growing a mapped block");

    unsigned char *u = my_realloc(t, 50); /* small again: back into the region */
    HEAP_OK();
    CHECK(u != NULL && !is_mapped(u), "realloc to 50 bytes must come back to the region");
    for (int i = 0; i < 50; i++) CHECK(u[i] == (unsigned char)(i + 1), "byte %d lost moving back", i);
    my_free(u);
    HEAP_OK();

    unsigned char *v = my_malloc(BIG);
    HEAP_OK();
    errno = 0;
    CHECK(my_realloc(v, 0) == NULL, "realloc(mapped, 0) must free and return NULL");
    HEAP_OK();
    return 0;
}

/* realloc that cannot be satisfied keeps the mapped block valid. */
static int test_realloc_failure_keeps_mapped(void) {
    unsigned char *p = my_malloc(BIG);
    HEAP_OK();
    CHECK(p != NULL, "my_malloc(BIG)");
    p[0] = 0x5A;
    p[BIG - 1] = 0xA5;
    errno = 0;
    CHECK(my_realloc(p, SIZE_MAX) == NULL && errno == ENOMEM, "realloc(mapped, SIZE_MAX) must fail with ENOMEM");
    HEAP_OK();
    CHECK(is_mapped(p) && p[0] == 0x5A && p[BIG - 1] == 0xA5, "old mapped block must be unchanged");
    my_free(p);
    HEAP_OK();
    return 0;
}

/* calloc above the region limit: mapped, and zero (fresh anonymous pages). */
static int test_calloc(void) {
    unsigned char *p = my_calloc(1, BIG);
    HEAP_OK();
    CHECK(p != NULL && is_mapped(p), "calloc(1, BIG) must give a mapped block");
    CHECK(p[0] == 0 && p[BIG / 2] == 0 && p[BIG - 1] == 0, "mapped calloc memory must be zero");
    my_free(p);
    HEAP_OK();
    return 0;
}

/* Bad frees of mapped memory are ignored (normal build) and never unmap anything. */
static int test_bad_frees(void) {
    unsigned char *p = my_malloc(BIG);
    HEAP_OK();
    p[0] = 0x66;
    my_free(p + 16);   /* interior pointer */
    HEAP_OK();
    my_free(p + 4096); /* interior, page aligned */
    HEAP_OK();
    CHECK(p[0] == 0x66, "the block must still be mapped and unchanged");
    my_free(p);
    HEAP_OK();
    my_free(p);        /* double free: no longer on the list, ignored without touching it */
    HEAP_OK();
    return 0;
}

int main(void) {
    int failed = 0;
    failed |= run_isolated("boundary", test_boundary);
    failed |= run_isolated("many", test_many);
    failed |= run_isolated("region_untouched", test_region_untouched);
    failed |= run_isolated("realloc", test_realloc);
    failed |= run_isolated("realloc_failure_keeps_mapped", test_realloc_failure_keeps_mapped);
    failed |= run_isolated("calloc", test_calloc);
    failed |= run_isolated("bad_frees", test_bad_frees);
    if (failed) {
        return 1;
    }
    puts("large: ok");
    return 0;
}

#include "check.h"

#include <errno.h>
#include <stdint.h>

/*
 * E3 (request larger than the region) and E5 (exhaust, free, allocate again).
 *
 * On a fresh region the first header sits 8 bytes in, leaving
 * REGION - 8 bytes. The largest 16-multiple block that fits is REGION - 16,
 * whose payload (minus 8B header and 8B footer) is REGION - 32
 * (MYALLOC_MAX_REGION_REQUEST). Larger requests get their own mmap (E47),
 * so they succeed without touching the region; tests/test_large.c covers them.
 */
#define MAX_PAYLOAD MYALLOC_MAX_REGION_REQUEST

/* A request too big for the region must succeed as its own mapping and be freeable. */
static int big_request_is_mapped(size_t size) {
    unsigned char *p = my_malloc(size);
    HEAP_OK();
    CHECK(p != NULL, "my_malloc(%zu) above the region limit must succeed (direct mmap)", size);
    CHECK(((uintptr_t)p % 16) == 0, "mapped block not 16-aligned");
    size_t hdr = *(size_t *)(p - 8); /* header = payload - 8; mapped = bits 1 and 0 set */
    CHECK((hdr & 15) == 3, "my_malloc(%zu) must be a mapped block, header 0x%zx", size, hdr);
    p[0] = 1;
    p[size - 1] = 2;
    my_free(p);
    HEAP_OK();
    return 0;
}

int main(void) {
    if (big_request_is_mapped(MYALLOC_REGION_SIZE)) return 1;  /* the whole region */
    if (big_request_is_mapped(MAX_PAYLOAD + 1)) return 1;      /* one byte over the largest payload */

    void *p = my_malloc(MAX_PAYLOAD);
    HEAP_OK();
    CHECK(p != NULL, "the largest payload must fit in a fresh region");
    CHECK(((uintptr_t)p % 16) == 0, "largest block not 16-aligned");

    /* The region is now full. */
    errno = 0;
    CHECK(my_malloc(1) == NULL && errno == ENOMEM,
          "allocation after exhaustion must fail with ENOMEM");
    HEAP_OK();

    /* E5: after freeing, the same block is reused and allocation works again. */
    my_free(p);
    HEAP_OK();
    void *q = my_malloc(MAX_PAYLOAD);
    HEAP_OK();
    CHECK(q == p, "the freed block must satisfy the same request again");
    my_free(q);
    HEAP_OK();
    /* A small request takes the whole big block (no splitting yet). */
    void *r = my_malloc(1);
    HEAP_OK();
    CHECK(r == p, "after exhaustion and free, my_malloc(1) must succeed");

    puts("exhaust: ok");
    return 0;
}

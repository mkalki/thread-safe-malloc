#include "check.h"

#include <errno.h>
#include <stdint.h>

/*
 * E3 (request larger than the region) and E5 (exhaust, free, allocate again).
 *
 * On a fresh region the first header sits 8 bytes in, leaving
 * REGION - 8 bytes. The largest 16-multiple block that fits is REGION - 16,
 * whose payload (minus 8B header and 8B footer) is REGION - 32.
 */
#define MAX_PAYLOAD (MYALLOC_REGION_SIZE - 32)

int main(void) {
    errno = 0;
    CHECK(my_malloc(MYALLOC_REGION_SIZE) == NULL && errno == ENOMEM,
          "a request of the whole region must fail with ENOMEM");
    HEAP_OK();

    errno = 0;
    CHECK(my_malloc(MAX_PAYLOAD + 1) == NULL && errno == ENOMEM,
          "one byte over the largest payload must fail with ENOMEM");
    HEAP_OK();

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

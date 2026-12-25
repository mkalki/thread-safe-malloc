#include "check.h"

#include <stdint.h>
#include <string.h>

/*
 * E7: request sizes map to the expected block sizes.
 * E8: the first payload is aligned and sits 16 bytes after the region start.
 *
 * This test reads the header and footer words directly. That is white-box on
 * purpose: the block layout is part of the design (ARCHITECTURE.md).
 * It also prints each block it made, as a stand-in until my_heap_dump
 * exists (Prompt 4).
 */

struct expect {
    size_t request;
    size_t block;
};

/* Block size = max(32, round_up_16(request + 16)). */
static const struct expect cases[] = {
    {15, 32}, {16, 32}, {17, 48}, {31, 48}, {32, 48}, {33, 64},
};
#define NCASES (sizeof cases / sizeof cases[0])

int main(void) {
    unsigned char *p[NCASES];

    for (size_t i = 0; i < NCASES; i++) {
        p[i] = my_malloc(cases[i].request);
        HEAP_OK();
        CHECK(p[i] != NULL, "my_malloc(%zu) returned NULL", cases[i].request);
        memset(p[i], 0xAB, cases[i].request);
    }

    /*
     * E8. This is the first allocation in a fresh process, so its header is
     * the first header: region_start + 8. Its payload is header + 8, so
     * region_start = payload - 16. mmap returns page-aligned memory.
     */
    uintptr_t region_start = (uintptr_t)p[0] - 16;
    CHECK(region_start % 4096 == 0, "first payload %p is not region start + 16",
          (void *)p[0]);

    printf("region start %p\n", (void *)region_start);
    printf("%-8s %-14s %-8s %-6s %s\n", "request", "header @", "offset", "size", "alloc");
    for (size_t i = 0; i < NCASES; i++) {
        /* The header is the 8-byte word just before the payload: payload - 8. */
        size_t hdr = *(size_t *)(p[i] - 8);
        size_t size = hdr & ~(size_t)15;
        size_t alloc = hdr & 1;
        /* The footer is the last word of the block: header + size - 8 = payload + size - 16. */
        size_t ftr = *(size_t *)(p[i] + size - 16);

        printf("%-8zu %p %-8zu %-6zu %zu\n", cases[i].request, (void *)(p[i] - 8),
               (size_t)((uintptr_t)(p[i] - 8) - region_start), size, alloc);

        CHECK(((uintptr_t)p[i] % 16) == 0, "payload %p not 16-aligned", (void *)p[i]);
        CHECK(size == cases[i].block, "request %zu: block size %zu, expected %zu",
              cases[i].request, size, cases[i].block);
        CHECK(alloc == 1, "request %zu: allocated bit not set", cases[i].request);
        CHECK(ftr == hdr, "request %zu: footer 0x%zx != header 0x%zx",
              cases[i].request, ftr, hdr);
        /* Bump allocation: the next block starts right where this one ends. */
        if (i + 1 < NCASES) {
            CHECK(p[i + 1] == p[i] + size, "request %zu: next block not adjacent",
                  cases[i].request);
        }
        /* Writing the full request must not have touched the header or footer. */
        CHECK(p[i][cases[i].request - 1] == 0xAB, "payload end overwritten");
    }

    puts("blocks: ok");
    return 0;
}

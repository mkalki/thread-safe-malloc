#include "check.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

/* E4, E6, E3: size 0, alignment for 1..4096, SIZE_MAX and near it. */

#define MAX_SIZE 4096

static unsigned char *ptrs[MAX_SIZE + 1];

int main(void) {
    CHECK(my_malloc(0) == NULL, "my_malloc(0) must return NULL");
    HEAP_OK();

    /* Every size 1..4096 must give a 16-byte aligned, writable block. */
    for (size_t n = 1; n <= MAX_SIZE; n++) {
        ptrs[n] = my_malloc(n);
        HEAP_OK();
        CHECK(ptrs[n] != NULL, "my_malloc(%zu) returned NULL", n);
        CHECK(((uintptr_t)ptrs[n] % 16) == 0, "my_malloc(%zu) = %p not 16-aligned",
              n, (void *)ptrs[n]);
        memset(ptrs[n], (int)(n & 0xFF), n);
    }
    /* Blocks must not overlap: each still holds its own pattern. */
    for (size_t n = 1; n <= MAX_SIZE; n++) {
        for (size_t i = 0; i < n; i++) {
            CHECK(ptrs[n][i] == (unsigned char)(n & 0xFF),
                  "block of size %zu corrupted at byte %zu", n, i);
        }
    }

    /* Sizes at and near SIZE_MAX must be rejected without overflowing. */
    const size_t huge[] = {SIZE_MAX, SIZE_MAX - 1, SIZE_MAX - 15, SIZE_MAX - 16,
                           SIZE_MAX - 31, SIZE_MAX / 2 + 1};
    for (size_t i = 0; i < sizeof huge / sizeof huge[0]; i++) {
        errno = 0;
        CHECK(my_malloc(huge[i]) == NULL, "my_malloc(%zu) must return NULL", huge[i]);
        HEAP_OK();
        CHECK(errno == ENOMEM, "my_malloc(%zu) must set ENOMEM", huge[i]);
    }

    /* The allocator still works after rejecting huge requests. */
    void *p = my_malloc(17);
    HEAP_OK();
    CHECK(p != NULL && ((uintptr_t)p % 16) == 0, "my_malloc(17) after huge requests");

    puts("align: ok");
    return 0;
}

#include "myalloc.h"

#include <errno.h>

/* Stubs: the real allocator is implemented in later tasks. */

void *my_malloc(size_t size) {
    if (size != 0) {
        errno = ENOMEM;
    }
    return NULL;
}

void my_free(void *ptr) {
    (void)ptr;
}

void *my_realloc(void *ptr, size_t size) {
    (void)ptr;
    if (size != 0) {
        errno = ENOMEM;
    }
    return NULL;
}

#ifndef MYALLOC_H
#define MYALLOC_H

#include <stddef.h>

/* Thread-safe allocator. Returned pointers are 16-byte aligned. */
void *my_malloc(size_t size);
void my_free(void *ptr);
void *my_realloc(void *ptr, size_t size);

#endif /* MYALLOC_H */

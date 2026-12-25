#ifndef MYALLOC_H
#define MYALLOC_H

#include <stddef.h>
#include <stdio.h>

/* Size of the single region reserved with mmap on first use (256 MiB). */
#define MYALLOC_REGION_SIZE ((size_t)256 * 1024 * 1024)

/* Thread-safe allocator. Returned pointers are 16-byte aligned. */
void *my_malloc(size_t size);
void my_free(void *ptr);
void *my_realloc(void *ptr, size_t size);
void *my_calloc(size_t nmemb, size_t size);

/* Debug helpers. my_heap_check returns 0 when the heap is consistent. */
int my_heap_check(void);
void my_heap_dump(FILE *out);

#endif /* MYALLOC_H */

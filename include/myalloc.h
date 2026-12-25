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

/*
 * Debug helpers.
 * my_heap_check returns MYALLOC_HEAP_OK (0) when every invariant holds,
 * otherwise the number of the first broken invariant, and writes one line
 * describing it to stderr.
 */
int my_heap_check(void);
void my_heap_dump(FILE *out);

#define MYALLOC_HEAP_OK             0
#define MYALLOC_HEAP_BAD_FLAGS      1 /* header bits 1-3 not zero */
#define MYALLOC_HEAP_BAD_SIZE       2 /* block size below the 32-byte minimum */
#define MYALLOC_HEAP_OUT_OF_BOUNDS  3 /* block runs past top */
#define MYALLOC_HEAP_MISALIGNED     4 /* payload not 16-byte aligned */
#define MYALLOC_HEAP_FOOTER         5 /* footer differs from header */
#define MYALLOC_HEAP_LIST_NODE      6 /* free-list node outside the heap or not a free block */
#define MYALLOC_HEAP_LIST_LINKS     7 /* prev/next links not symmetric */
#define MYALLOC_HEAP_FREE_COUNT     8 /* free-list length != free blocks in the heap */
#define MYALLOC_HEAP_ADJACENT_FREE  9 /* two free blocks next to each other (missed coalesce) */

#endif /* MYALLOC_H */

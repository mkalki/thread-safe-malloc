#include "myalloc.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/*
 * Block layout (64-bit):
 *   allocated: [header 8B][ payload ................ ][footer 8B]
 *   free:      [header 8B][next 8B][prev 8B][ unused ][footer 8B]
 * Header and footer hold size | allocated_bit. Sizes are multiples of 16,
 * so the low 4 bits are free for flags. A free block reuses its first two
 * payload words as free-list links, which is why the minimum block is 32.
 */

_Static_assert(sizeof(size_t) == 8, "block layout assumes 64-bit size_t");

#define ALIGNMENT  ((size_t)16)
#define WSIZE      ((size_t)8)          /* one header or footer word */
#define OVERHEAD   (2 * WSIZE)          /* header + footer */
#define MIN_BLOCK  ((size_t)32)
#define ALLOC_BIT  ((size_t)1)
#define FLAG_MASK  (ALIGNMENT - 1)

static uint8_t *region_start; /* NULL if mmap failed */
static uint8_t *region_end;   /* one past the last usable byte */
static uint8_t *top;          /* where the next new block's header goes */
static size_t *free_head;     /* header of the first free block, NULL if empty */
static pthread_once_t init_once = PTHREAD_ONCE_INIT;

static size_t align_up(size_t n) {
    /* Caller guarantees n + 15 does not overflow. */
    return (n + (ALIGNMENT - 1)) & ~(ALIGNMENT - 1);
}

static size_t pack(size_t size, int allocated) {
    return size | (allocated ? ALLOC_BIT : 0);
}

static size_t block_size(const size_t *hdr) {
    return *hdr & ~FLAG_MASK;
}

static size_t *footer_of(size_t *hdr) {
    /* The footer is the last word of the block: start + size - 8. */
    return (size_t *)((uint8_t *)hdr + block_size(hdr) - WSIZE);
}

static void *payload_of(size_t *hdr) {
    /* The payload starts right after the 8-byte header. */
    return (uint8_t *)hdr + WSIZE;
}

static int is_allocated(const size_t *hdr) {
    return (*hdr & ALLOC_BIT) != 0;
}

/* Write the same size | allocated bit into the header and the footer. */
static void set_block(size_t *hdr, size_t size, int allocated) {
    *hdr = pack(size, allocated);
    *footer_of(hdr) = pack(size, allocated);
}

/* ---- Free list: doubly linked, LIFO (push at head) ---- */

static size_t **next_link(size_t *hdr) {
    /* First payload word of a free block: header + 8. */
    return (size_t **)((uint8_t *)hdr + WSIZE);
}

static size_t **prev_link(size_t *hdr) {
    /* Second payload word of a free block: header + 16. */
    return (size_t **)((uint8_t *)hdr + 2 * WSIZE);
}

static void list_push(size_t *hdr) {
    *next_link(hdr) = free_head;
    *prev_link(hdr) = NULL;
    if (free_head != NULL) {
        *prev_link(free_head) = hdr;
    }
    free_head = hdr;
}

/* Unlink hdr in O(1). Handles head, middle, tail and only node. */
static void list_remove(size_t *hdr) {
    size_t *next = *next_link(hdr);
    size_t *prev = *prev_link(hdr);
    if (prev != NULL) {
        *next_link(prev) = next;
    } else {
        free_head = next; /* hdr was the head */
    }
    if (next != NULL) {
        *prev_link(next) = prev;
    }
}

/* First fit: the first free block, from the head, that holds bsize bytes. */
static size_t *find_fit(size_t bsize) {
    for (size_t *hdr = free_head; hdr != NULL; hdr = *next_link(hdr)) {
        if (block_size(hdr) >= bsize) {
            return hdr;
        }
    }
    return NULL;
}

/* ---- Invalid-pointer handling (R7, best effort) ---- */

/* Without MYALLOC_DEBUG a bad free is ignored. With it: message, then abort. */
static void bad_free(const char *why) {
#ifdef MYALLOC_DEBUG
    /* write(2), not fprintf: stdio may call malloc. */
    const char prefix[] = "myalloc: invalid free: ";
    ssize_t r = write(STDERR_FILENO, prefix, sizeof prefix - 1);
    r = write(STDERR_FILENO, why, strlen(why));
    r = write(STDERR_FILENO, "\n", 1);
    (void)r;
    abort();
#else
    (void)why;
#endif
}

/*
 * Map a user pointer back to its block header, or return NULL if the
 * pointer cannot be one of ours. Checks, in order:
 *   - the region exists and ptr is in [first payload, top)
 *     (first payload = region_start + 16: 8 bytes pad + 8 bytes header)
 *   - ptr is 16-byte aligned (every payload is)
 *   - the word at ptr - 8 looks like a header: size >= 32, the block ends
 *     at or before top, and the footer at header + size - 8 matches it
 * An interior pointer usually fails the header check, but only by luck:
 * payload bytes can happen to look like a valid header and footer.
 */
static size_t *checked_header(void *ptr) {
    uintptr_t p = (uintptr_t)ptr;
    if (region_start == NULL ||
        p < (uintptr_t)region_start + 2 * WSIZE || p >= (uintptr_t)top) {
        bad_free("pointer outside the heap");
        return NULL;
    }
    if ((p & FLAG_MASK) != 0) {
        bad_free("pointer not 16-byte aligned");
        return NULL;
    }
    size_t *hdr = (size_t *)(p - WSIZE);
    size_t size = block_size(hdr);
    if (size < MIN_BLOCK || size > (size_t)(top - (uint8_t *)hdr) ||
        *footer_of(hdr) != *hdr) {
        bad_free("no valid block header (interior or foreign pointer)");
        return NULL;
    }
    return hdr;
}

static void region_init(void) {
    void *p = mmap(NULL, MYALLOC_REGION_SIZE, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        return; /* region_start stays NULL; my_malloc reports ENOMEM */
    }
    region_start = p;
    region_end = region_start + MYALLOC_REGION_SIZE;
    /*
     * mmap returns a page-aligned address. Placing the first header 8 bytes
     * in puts the first payload at offset 16. Every block size is a multiple
     * of 16, so every later header is also at 8 mod 16 and every payload at
     * 0 mod 16.
     */
    top = region_start + WSIZE;
}

void *my_malloc(size_t size) {
    if (size == 0) {
        return NULL;
    }
    /*
     * Anything larger than the region can never fit. Rejecting it first also
     * guarantees size + OVERHEAD + 15 below cannot overflow size_t.
     */
    if (size > MYALLOC_REGION_SIZE) {
        errno = ENOMEM;
        return NULL;
    }
    size_t bsize = align_up(size + OVERHEAD);
    if (bsize < MIN_BLOCK) {
        bsize = MIN_BLOCK;
    }

    pthread_once(&init_once, region_init);
    if (region_start == NULL) {
        errno = ENOMEM;
        return NULL;
    }

    /* Reuse a freed block first. The whole block is used (no splitting yet). */
    size_t *hdr = find_fit(bsize);
    if (hdr != NULL) {
        list_remove(hdr);
        set_block(hdr, block_size(hdr), 1);
        return payload_of(hdr);
    }

    /* Otherwise extend top. Bytes left between top and the region end: */
    if ((size_t)(region_end - top) < bsize) {
        errno = ENOMEM;
        return NULL;
    }
    hdr = (size_t *)top;
    set_block(hdr, bsize, 1);
    top += bsize;
    return payload_of(hdr);
}

void my_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    size_t *hdr = checked_header(ptr);
    if (hdr == NULL) {
        return;
    }
    if (!is_allocated(hdr)) {
        /* Caught only while the block is still free; after reuse it is not. */
        bad_free("double free");
        return;
    }
    set_block(hdr, block_size(hdr), 0);
    list_push(hdr);
}

/* Stub: realloc is not implemented yet. */
void *my_realloc(void *ptr, size_t size) {
    (void)ptr;
    if (size != 0) {
        errno = ENOMEM;
    }
    return NULL;
}

/* Stub: calloc is not implemented yet. */
void *my_calloc(size_t nmemb, size_t size) {
    (void)nmemb;
    (void)size;
    errno = ENOMEM;
    return NULL;
}

/* Stub: reports "consistent" without checking anything (heap checker not implemented yet). */
int my_heap_check(void) {
    return 0;
}

/* Stub: prints nothing (heap dump not implemented yet). */
void my_heap_dump(FILE *out) {
    (void)out;
}

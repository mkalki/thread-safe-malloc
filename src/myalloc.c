#include "myalloc.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/mman.h>

/*
 * Block layout (64-bit):
 *   allocated: [header 8B][ payload ... ][footer 8B]
 * Header and footer hold size | allocated_bit. Sizes are multiples of 16,
 * so the low 4 bits are free for flags.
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

    /* Bytes left between top and the region end. */
    if ((size_t)(region_end - top) < bsize) {
        errno = ENOMEM;
        return NULL;
    }

    size_t *hdr = (size_t *)top;
    *hdr = pack(bsize, 1);
    *footer_of(hdr) = pack(bsize, 1);
    top += bsize;
    return payload_of(hdr);
}

void my_free(void *ptr) {
    (void)ptr; /* Free list comes in a later task; memory is not reused yet. */
}

/* Stub until Prompt 7. */
void *my_realloc(void *ptr, size_t size) {
    (void)ptr;
    if (size != 0) {
        errno = ENOMEM;
    }
    return NULL;
}

/* Stub until Prompt 8. */
void *my_calloc(size_t nmemb, size_t size) {
    (void)nmemb;
    (void)size;
    errno = ENOMEM;
    return NULL;
}

/* Stub until Prompt 4: reports "consistent" without checking anything. */
int my_heap_check(void) {
    return 0;
}

/* Stub until Prompt 4: prints nothing. */
void my_heap_dump(FILE *out) {
    (void)out;
}

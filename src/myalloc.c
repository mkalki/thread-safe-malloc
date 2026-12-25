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
static int init_done;         /* region_init has run (it runs once, even if mmap failed) */
/* The one global lock. Every public function takes it exactly once. */
static pthread_mutex_t heap_lock = PTHREAD_MUTEX_INITIALIZER;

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

/*
 * Take the free block hdr off the list and mark bsize bytes of it allocated.
 * If the rest is at least MIN_BLOCK (32), it becomes a new free block.
 *   remainder = block_size(hdr) - bsize     (a multiple of 16, since both are)
 *   remainder header = hdr + bsize          (the byte right after our block)
 * A remainder of 0 or 16 cannot hold header + next + prev + footer, so the
 * whole block is handed out instead (internal fragmentation).
 * Caller guarantees block_size(hdr) >= bsize and hdr is on the free list.
 */
static void take_block(size_t *hdr, size_t bsize) {
    size_t total = block_size(hdr);
    size_t remainder = total - bsize;
    list_remove(hdr);
    if (remainder < MIN_BLOCK) {
        set_block(hdr, total, 1);
        return;
    }
    set_block(hdr, bsize, 1);
    /* The old footer (at hdr + total - 8) is now the remainder's footer. */
    size_t *rest = (size_t *)((uint8_t *)hdr + bsize);
    set_block(rest, remainder, 0);
    list_push(rest);
}

/* Header of the first block: region start + 8 (see region_init). */
static size_t *first_header(void) {
    return (size_t *)(region_start + WSIZE);
}

/*
 * Merge the free block hdr (already marked free, NOT on the free list) with
 * free neighbours and return the header of the merged block (also not on the
 * list). Neighbours that get absorbed are removed from the list first.
 *   next block header = hdr + block_size(hdr)       (the next block starts
 *       right after us; if that address is top there is no next block)
 *   previous footer   = hdr - 8                     (last word before us)
 *   previous header   = hdr - previous size         (size is in that footer)
 * The first block has no previous neighbour: hdr - 8 would be the pad word
 * at the region start, so it is skipped by comparing with first_header().
 */
static size_t *coalesce(size_t *hdr) {
    size_t size = block_size(hdr);

    size_t *next = (size_t *)((uint8_t *)hdr + size);
    if ((uint8_t *)next < top && !is_allocated(next)) {
        list_remove(next);
        size += block_size(next);
    }

    if (hdr != first_header()) {
        size_t prev_footer = *(size_t *)((uint8_t *)hdr - WSIZE);
        if ((prev_footer & ALLOC_BIT) == 0) {
            size_t prev_size = prev_footer & ~FLAG_MASK;
            size_t *prev = (size_t *)((uint8_t *)hdr - prev_size);
            list_remove(prev);
            hdr = prev;
            size += prev_size;
        }
    }

    /* Rewrite header AND footer: the footer moved to the end of the merged block. */
    set_block(hdr, size, 0);
    return hdr;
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

/*
 * Map the region the first time any thread gets here. The caller holds
 * heap_lock, so exactly one thread runs region_init. init_done is set even
 * when mmap fails: later calls then fail the same way instead of retrying.
 */
static void init_unlocked(void) {
    if (!init_done) {
        init_done = 1;
        region_init();
    }
}

/* Round a request up to a block size. Caller guarantees size <= region size. */
static size_t request_to_block(size_t size) {
    size_t bsize = align_up(size + OVERHEAD);
    return bsize < MIN_BLOCK ? MIN_BLOCK : bsize;
}

/*
 * Give back a block that is already marked free and is NOT on the list:
 * merge with free neighbours, then either lower top (block ends at top) or
 * push on the free list. Shared by free and by realloc's shrink.
 */
static void release_block(size_t *hdr) {
    hdr = coalesce(hdr);
    if ((uint8_t *)hdr + block_size(hdr) == top) {
        top = (uint8_t *)hdr; /* absorbed into top, no list entry */
        return;
    }
    list_push(hdr);
}

static void *malloc_unlocked(size_t size) {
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
    size_t bsize = request_to_block(size);

    init_unlocked();
    if (region_start == NULL) {
        errno = ENOMEM;
        return NULL;
    }

    /* Reuse a freed block first; take_block splits it if the rest is >= 32. */
    size_t *hdr = find_fit(bsize);
    if (hdr != NULL) {
        take_block(hdr, bsize);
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

void *my_malloc(size_t size) {
    pthread_mutex_lock(&heap_lock);
    void *p = malloc_unlocked(size);
    pthread_mutex_unlock(&heap_lock);
    return p;
}

static void free_unlocked(void *ptr) {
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
    release_block(hdr);
}

void my_free(void *ptr) {
    pthread_mutex_lock(&heap_lock);
    free_unlocked(ptr);
    pthread_mutex_unlock(&heap_lock);
}

/*
 * Make the allocated block hdr exactly bsize bytes if the rest is at least
 * MIN_BLOCK; otherwise keep it whole (a 0 or 16 byte tail cannot be a block).
 *   rest = hdr + bsize, remainder = total - bsize
 * The tail is released, not just pushed: the block after it may be free, and
 * two free blocks side by side are forbidden. Used by shrink and by grow.
 * Caller guarantees block_size(hdr) >= bsize and hdr is allocated.
 */
static void trim_block(size_t *hdr, size_t bsize) {
    size_t total = block_size(hdr);
    size_t remainder = total - bsize;
    if (remainder < MIN_BLOCK) {
        return;
    }
    set_block(hdr, bsize, 1);
    size_t *rest = (size_t *)((uint8_t *)hdr + bsize);
    set_block(rest, remainder, 0);
    release_block(rest);
}

/* Move path: new block, copy min(old, new) payload bytes, free the old one. */
static void *realloc_move(size_t *hdr, size_t size) {
    void *fresh = malloc_unlocked(size);
    if (fresh == NULL) {
        return NULL; /* errno set by malloc; the old block is untouched */
    }
    size_t old_payload = block_size(hdr) - OVERHEAD;
    memcpy(fresh, payload_of(hdr), old_payload < size ? old_payload : size);
    free_unlocked(payload_of(hdr));
    return fresh;
}

static void *realloc_unlocked(void *ptr, size_t size) {
    if (ptr == NULL) {
        return malloc_unlocked(size); /* also covers realloc(NULL, 0) -> NULL */
    }
    if (size == 0) {
        free_unlocked(ptr);
        return NULL;
    }
    if (size > MYALLOC_REGION_SIZE) { /* keeps the size arithmetic below safe */
        errno = ENOMEM;
        return NULL;
    }
    size_t *hdr = checked_header(ptr);
    if (hdr == NULL || !is_allocated(hdr)) {
        if (hdr != NULL) {
            bad_free("realloc of a freed block");
        }
        errno = EINVAL;
        return NULL;
    }
    size_t bsize = request_to_block(size);
    size_t total = block_size(hdr);
    if (bsize <= total) { /* shrink or same size: never moves */
        trim_block(hdr, bsize);
        return ptr;
    }
    /*
     * Grow in place: the next block starts at hdr + total. If it is below
     * top, free, and big enough together with us, take it over.
     */
    size_t *next = (size_t *)((uint8_t *)hdr + total);
    if ((uint8_t *)next < top && !is_allocated(next) &&
        total + block_size(next) >= bsize) {
        list_remove(next);
        set_block(hdr, total + block_size(next), 1); /* header and new footer */
        trim_block(hdr, bsize); /* give back what we do not need */
        return ptr;
    }
    /* Next block is allocated, too small, or is top (not implemented). */
    return realloc_move(hdr, size);
}

/* Locks once. realloc_unlocked only calls *_unlocked helpers (E32: no nested lock). */
void *my_realloc(void *ptr, size_t size) {
    pthread_mutex_lock(&heap_lock);
    void *p = realloc_unlocked(ptr, size);
    pthread_mutex_unlock(&heap_lock);
    return p;
}

/*
 * nmemb * size, zeroed. Steps:
 *   1. 0 items or 0 bytes each: NULL, same rule as malloc(0).
 *   2. Overflow: nmemb * size wraps past SIZE_MAX exactly when
 *      size > SIZE_MAX / nmemb (integer division, nmemb != 0). Checking by
 *      division never multiplies, so the check itself cannot overflow.
 *   3. malloc the product (it rejects sizes above the region with ENOMEM).
 *   4. memset exactly `total` bytes to 0, always. A block from the free list
 *      holds old user data and the free-list links. Memory taken from top
 *      may also be dirty, because top moves back down when a block is freed
 *      next to it. So "fresh from mmap" is never assumed.
 */
static void *calloc_unlocked(size_t nmemb, size_t size) {
    if (nmemb == 0 || size == 0) {
        return NULL;
    }
    if (size > SIZE_MAX / nmemb) {
        errno = ENOMEM;
        return NULL;
    }
    size_t total = nmemb * size;
    void *p = malloc_unlocked(total);
    if (p == NULL) {
        return NULL; /* errno set by malloc_unlocked */
    }
    memset(p, 0, total);
    return p;
}

void *my_calloc(size_t nmemb, size_t size) {
    pthread_mutex_lock(&heap_lock);
    void *p = calloc_unlocked(nmemb, size);
    pthread_mutex_unlock(&heap_lock);
    return p;
}

/* ---- Heap checker and dump ---- */

/* Report a broken invariant with write(2) (stdio may call malloc). */
static int heap_fail(int code, const char *what, const void *where) {
    char line[160];
    const char prefix[] = "my_heap_check: ";
    size_t n = 0;
    memcpy(line, prefix, sizeof prefix - 1);
    n = sizeof prefix - 1;
    size_t len = strlen(what);
    if (len > 100) {
        len = 100;
    }
    memcpy(line + n, what, len);
    n += len;
    /* Append " at +<offset>" so the message points at the block. */
    const char at[] = " at +";
    memcpy(line + n, at, sizeof at - 1);
    n += sizeof at - 1;
    char digits[24];
    size_t d = 0;
    uintptr_t off = (uintptr_t)where - (uintptr_t)region_start;
    do {
        digits[d++] = (char)('0' + off % 10);
        off /= 10;
    } while (off != 0 && d < sizeof digits);
    while (d > 0) {
        line[n++] = digits[--d];
    }
    line[n++] = '\n';
    ssize_t r = write(STDERR_FILENO, line, n);
    (void)r;
    return code;
}

/*
 * Check one block header without trusting it: flags, minimum size, that the
 * block ends at or before top, payload alignment, and header == footer.
 * The bounds check comes before reading the footer, so a garbage size can
 * never make us read outside the heap.
 */
static int check_block(size_t *hdr) {
    size_t word = *hdr;
    size_t size = word & ~FLAG_MASK;
    if ((word & FLAG_MASK & ~ALLOC_BIT) != 0) {
        return heap_fail(MYALLOC_HEAP_BAD_FLAGS, "header flag bits 1-3 set", hdr);
    }
    if (size < MIN_BLOCK) {
        return heap_fail(MYALLOC_HEAP_BAD_SIZE, "block smaller than 32 bytes", hdr);
    }
    if (size > (size_t)(top - (uint8_t *)hdr)) {
        return heap_fail(MYALLOC_HEAP_OUT_OF_BOUNDS, "block runs past top", hdr);
    }
    if (((uintptr_t)payload_of(hdr) & FLAG_MASK) != 0) {
        return heap_fail(MYALLOC_HEAP_MISALIGNED, "payload not 16-byte aligned", hdr);
    }
    if (*footer_of(hdr) != word) {
        return heap_fail(MYALLOC_HEAP_FOOTER, "footer differs from header", hdr);
    }
    return MYALLOC_HEAP_OK;
}

/*
 * A free-list node must be a plausible block start inside the heap:
 * in [first header, top), at 8 mod 16 (every header is: payload - 8),
 * a valid block (check_block) and marked free.
 */
static int check_list_node(size_t *hdr) {
    uintptr_t h = (uintptr_t)hdr;
    if (h < (uintptr_t)first_header() || h >= (uintptr_t)top || (h & FLAG_MASK) != WSIZE) {
        return heap_fail(MYALLOC_HEAP_LIST_NODE, "free-list node outside the heap", hdr);
    }
    int rc = check_block(hdr);
    if (rc != MYALLOC_HEAP_OK) {
        return rc;
    }
    if (is_allocated(hdr)) {
        return heap_fail(MYALLOC_HEAP_LIST_NODE, "free-list node is allocated", hdr);
    }
    return MYALLOC_HEAP_OK;
}

static int heap_check_unlocked(void) {
    if (region_start == NULL) {
        /* Nothing mapped: either no call yet, or mmap failed. */
        return free_head == NULL ? MYALLOC_HEAP_OK
                                 : heap_fail(MYALLOC_HEAP_LIST_NODE, "free list without a heap", region_start);
    }

    /* 1. Walk every block from the first header to top. */
    size_t free_blocks = 0;
    int prev_was_free = 0;
    size_t *hdr = first_header();
    while ((uint8_t *)hdr < top) {
        int rc = check_block(hdr);
        if (rc != MYALLOC_HEAP_OK) {
            return rc; /* stop: the size cannot be trusted to find the next block */
        }
        if (!is_allocated(hdr)) {
            if (prev_was_free) {
                return heap_fail(MYALLOC_HEAP_ADJACENT_FREE, "two adjacent free blocks", hdr);
            }
            free_blocks++;
        }
        prev_was_free = !is_allocated(hdr);
        /* Next header = this header + this block's size. */
        hdr = (size_t *)((uint8_t *)hdr + block_size(hdr));
    }

    /*
     * 2. Walk the free list. Stop after free_blocks + 1 nodes so a cycle
     * cannot loop forever. With prev links symmetric and head->prev NULL,
     * no node can appear twice, so length == free_blocks means the list
     * holds every free block exactly once.
     */
    size_t length = 0;
    size_t *prev = NULL;
    for (size_t *node = free_head; node != NULL; node = *next_link(node)) {
        int rc = check_list_node(node);
        if (rc != MYALLOC_HEAP_OK) {
            return rc;
        }
        if (*prev_link(node) != prev) {
            return heap_fail(MYALLOC_HEAP_LIST_LINKS, "prev link does not match", node);
        }
        if (length == free_blocks) {
            /* Safety net: the prev check above already catches cycles. */
            return heap_fail(MYALLOC_HEAP_FREE_COUNT, "free list longer than the free blocks", node);
        }
        prev = node;
        length++;
    }
    if (length != free_blocks) {
        return heap_fail(MYALLOC_HEAP_FREE_COUNT, "free block missing from the free list", region_start);
    }
    return MYALLOC_HEAP_OK;
}

/* Takes the lock, so it is safe while other threads run (E33). */
int my_heap_check(void) {
    pthread_mutex_lock(&heap_lock);
    int rc = heap_check_unlocked();
    pthread_mutex_unlock(&heap_lock);
    return rc;
}

/* Offset of a header from the region start, for readable dumps. */
static size_t offset_of(const void *p) {
    return (size_t)((uintptr_t)p - (uintptr_t)region_start);
}

static void heap_dump_unlocked(FILE *out) {
    if (region_start == NULL) {
        fprintf(out, "heap: not mapped\n");
        return;
    }
    fprintf(out, "heap: start %p  top +%zu  end +%zu\n", (void *)region_start,
            offset_of(top), offset_of(region_end));
    size_t *hdr = first_header();
    while ((uint8_t *)hdr < top) {
        size_t word = *hdr;
        size_t size = word & ~FLAG_MASK;
        fprintf(out, "  +%-8zu size %-8zu %s", offset_of(hdr), size,
                (word & ALLOC_BIT) ? "alloc" : "free ");
        if (!(word & ALLOC_BIT) && size >= MIN_BLOCK) {
            size_t *next = *next_link(hdr);
            size_t *prev = *prev_link(hdr);
            if (next != NULL) {
                fprintf(out, "  next +%zu", offset_of(next));
            } else {
                fprintf(out, "  next -");
            }
            if (prev != NULL) {
                fprintf(out, "  prev +%zu", offset_of(prev));
            } else {
                fprintf(out, "  prev -");
            }
        }
        fputc('\n', out);
        if (size < MIN_BLOCK || size > (size_t)(top - (uint8_t *)hdr)) {
            fprintf(out, "  (corrupt size, walk stopped)\n");
            break;
        }
        hdr = (size_t *)((uint8_t *)hdr + size);
    }
    fprintf(out, "free list:");
    if (free_head == NULL) {
        fprintf(out, " empty");
    }
    /* Bounded like the checker, so a cycle cannot loop forever. */
    size_t limit = (size_t)(top - region_start) / MIN_BLOCK + 1;
    for (size_t *node = free_head; node != NULL && limit > 0; node = *next_link(node), limit--) {
        fprintf(out, " +%zu", offset_of(node));
        uintptr_t h = (uintptr_t)node;
        if (h < (uintptr_t)first_header() || h >= (uintptr_t)top) {
            fprintf(out, " (outside heap, stopped)");
            break;
        }
    }
    fputc('\n', out);
}

void my_heap_dump(FILE *out) {
    pthread_mutex_lock(&heap_lock);
    heap_dump_unlocked(out);
    pthread_mutex_unlock(&heap_lock);
}

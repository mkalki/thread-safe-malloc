# PRD: Thread-Safe Memory Allocator

## Goal
A small, correct allocator in C that shows how heap memory, alignment and locking work, plus a CUDA experiment showing
how host memory type (pageable vs pinned) affects GPU transfer bandwidth.

## API
```c
void *my_malloc(size_t size);
void  my_free(void *ptr);
void *my_realloc(void *ptr, size_t size);
void *my_calloc(size_t nmemb, size_t size);
int   my_heap_check(void);
void  my_heap_dump(FILE *out);
```

## Requirements
- R1: Returned pointers are 16-byte aligned.
- R2: First fit over an explicit doubly linked free list; freed blocks are pushed at the head (LIFO).
- R3: Split a block when the remainder is at least 32 bytes.
- R4: Coalesce with both neighbours on free using boundary tags. A freed block that ends at `top` is absorbed into `top`
      (top moves down) and is not placed on the free list.
- R5: All functions are safe to call from many threads, using one global mutex. Initialization of the region happens once, under the lock.
- R6: `my_malloc(0)` returns NULL. Impossible sizes and exhaustion return NULL with `errno = ENOMEM`.
- R7: `my_free(NULL)` does nothing. A pointer outside the region, not 16-byte aligned, or whose block is already free is ignored
      (best effort); when compiled with `-DMYALLOC_DEBUG` it prints a message and calls `abort()`.
- R8: `my_realloc(NULL, n)` acts as malloc. `my_realloc(p, 0)` frees and returns NULL (our choice; do not rely on this with standard realloc).
      `my_realloc(NULL, 0)` returns NULL. On failure the old block stays valid and unchanged.
- R9: `my_calloc` checks `nmemb * size` for overflow (NULL + ENOMEM) and always returns zeroed memory, including when reusing a dirty block.
- R10: `my_heap_check()` walks the whole heap and verifies the invariants in SKILLS.md; `my_heap_dump()` prints every block.
- R11: Tests call `my_heap_check()` after every operation.
- R12: CUDA program times host-to-device and device-to-host copies from pageable (malloc), pageable (my_malloc) and pinned memory at several
      sizes, with a warm-up copy and averaging, and reports GB/s. It runs only on an NVIDIA GPU.
- R13: Benchmark compares my_malloc with glibc at 1, 2, 4 and 8 threads using the same seeded workload. Results are reported as measured.
- R14: Tests pass normally, under UBSan, and under TSan. ASan and Valgrind also run, and the docs state what they cannot see inside the region.
- R15: After every build step the agent produces the end-to-end report defined in AGENTS.md.

## Non-goals
Replacing system malloc (LD_PRELOAD), returning memory to the OS, per-thread arenas or size classes (stretch only), security hardening,
kernel module, running the HIP path on AMD hardware, async-signal safety.

## Done when
Tests pass normally and under UBSan and TSan, the heap checker passes after every operation, CI is green, the README explains design, limits and
measured results, and I can explain every function without looking at the code.
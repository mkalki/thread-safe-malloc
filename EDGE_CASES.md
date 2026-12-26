# Edge cases (handle and test the ones that apply to each feature)

## Initialization and errors
- E1: First call from several threads at once: the region is mapped exactly once.
- E2: `mmap` failure: return NULL with `errno = ENOMEM`, no crash.
- E3: Request larger than the largest region block (`MYALLOC_MAX_REGION_REQUEST` = region - 32): served by its own `mmap` (E47). `SIZE_MAX`, `SIZE_MAX - 15`, `SIZE_MAX - 16` and other sizes no mapping can hold: NULL with `ENOMEM`, no overflow in the size arithmetic. (Changed 2026-12-26: before, any request larger than the region failed with `ENOMEM`.)
- E4: `my_malloc(0)` returns NULL.
- E5: Region exhausted, then memory freed, then allocation succeeds again.

## Alignment
- E6: Every size from 1 to 4096 returns a 16-byte aligned pointer.
- E7: Sizes 15, 16, 17, 31, 32, 33 give the expected block sizes (minimum block 32).
- E8: Payload at the region start (first block) is aligned.

## Free and free list
- E9: `my_free(NULL)` is safe.
- E10: Double free is detected best effort and ignored (abort in `MYALLOC_DEBUG`); heap checker still passes.
- E11: Pointer outside the region, misaligned pointer, interior pointer: ignored best effort; document that interior pointers cannot be reliably detected.
- E12: A freed block is reused by a later same-size allocation (LIFO first fit).
- E13: Free list stays consistent (count equals free blocks found by walking the heap).

## Splitting
- E14: Remainder exactly 32: split. Remainder 16: no split. Remainder 48: split.
- E15: Two small allocations can come from one freed large block.

## Coalescing
- E16: Free with only the previous neighbour free, only the next free, both free, neither free.
- E17: First block in the region (no previous neighbour).
- E18: Last block next to `top`: absorbed into `top`, `top` moves down, block is not on the free list.
- E19: Three neighbours freed in all six orders: the result is one block, and one large allocation reuses it.
- E20: After coalescing there are never two adjacent free blocks (checked by the heap checker).

## Realloc
- E21: `my_realloc(NULL, n)` equals malloc. `my_realloc(p, 0)` frees and returns NULL. `my_realloc(NULL, 0)` returns NULL.
- E22: Shrink to the same size: same pointer. Shrink with remainder >= 32: split. Shrink with remainder < 32: no split.
- E23: Grow into a free next block: same pointer, contents preserved.
- E24: Grow when the next block is allocated: moves, contents preserved up to `min(old, new)`, old block freed.
- E25: Grow failure (too large): returns NULL, old block still valid and unchanged.
- E26: Realloc of the last block next to `top`: grows in place by moving `top` up when `region_end - header >= new block size`, so only the growth must fit; otherwise it tries to move and, if that fails, returns NULL with `ENOMEM` and keeps the old block. Tests: `last_block_grows_into_top` and `grow_into_top_near_end` (region nearly full, a free hole in the middle) in `tests/test_realloc.c`.

## Calloc
- E27: `nmemb * size` overflow: NULL with `ENOMEM`.
- E28: `my_calloc(0, n)` and `my_calloc(n, 0)`: NULL (same rule as malloc(0)).
- E29: Reusing a dirty freed block still returns zeroed memory.

## Threads
- E30: 8 threads, random malloc/free/realloc, byte patterns verified before free: no corruption.
- E31: Cross-thread free (allocated in thread A, freed in thread B) works.
- E32: `my_realloc` does not deadlock (no nested locking).
- E33: Heap checker called while other threads run must take the lock (or run only after threads join).

## Tools and sanitizers
- E34: Tests must not rely on ASan or Valgrind finding corruption inside the region; the heap checker is the check.
- E35: Tests that deliberately corrupt the heap (to prove the checker catches it) run only in a dedicated test, never in the normal suite.

## Benchmark
- E36: Live memory in the workload stays well below the 256 MiB region (otherwise it measures ENOMEM handling).
- E37: Warm-up pass touches pages before timing (first-touch page faults would penalize the first run).
- E38: Same seed, same operation sequence, same flags (`-O2`) for both allocators; thread count does not exceed available cores, and `nproc` is recorded.
- E39: Each thread uses its own random generator (a shared `rand()` would add a lock and skew results).

## CUDA
- E40: No NVIDIA GPU or `nvcc`: the program prints a clear message and exits non-zero, no crash.
- E41: First CUDA call is slow (context creation): a warm-up copy happens before timing.
- E42: Timing uses CUDA events and synchronizes before reading them; results are the median of N runs.
- E43: Buffer size larger than device memory or pinned allocation failure: report and skip that size.
- E44: All CUDA calls are error-checked through one macro.

## Process
- E45: `fork()` while another thread holds `heap_lock`: the child must not inherit a locked mutex. `pthread_atfork` handlers take the lock before fork and release it in parent and child. Test: `tests/test_fork.c` (100 forks while a worker thread allocates; each child allocates, frees and checks the heap under a 2 s `alarm`).

## Large requests
- E47: A request above `MYALLOC_MAX_REGION_REQUEST` gets its own anonymous mapping (16-byte header, payload 16-byte aligned) and `munmap` on free; it never creates or uses the region. A request that fits the region but finds it full still fails with `ENOMEM` (E5). `realloc` moves blocks between region and mapping in both directions and keeps a mapped block in place if the new size is still too big for the region and fits the mapping. `calloc` of a mapped block skips `memset` (anonymous pages are zero). Interior pointers and double frees of mapped blocks are ignored without reading the pointer: free looks it up in the list of live mappings. Checker rule 11 (`MYALLOC_HEAP_MAPPED`) checks each mapped header and the list length. Tests: `tests/test_large.c`, `mapped_header` in `tests/test_corrupt.c`, the large-request case in `tests/test_mmap_fail.c`.

## Heap checker
- E46: A free block that ends at `top` must have been absorbed into `top` (E18). `my_heap_check` returns `MYALLOC_HEAP_FREE_AT_TOP` (10) if the last block is free. Test: `free_at_top` in `tests/test_corrupt.c`, where every other invariant still holds.
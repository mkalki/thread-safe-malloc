# Architecture

## Memory source: mmap, not sbrk
One large region (256 MiB) is reserved once with `mmap(NULL, size, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0)`.
Physical pages are committed only when first touched. A `top` pointer hands out new blocks when the free list has no fit.

Why `mmap` instead of `sbrk`:
- `sbrk` moves the program break, which glibc's main heap also uses. Two allocators moving the break interleave their memory, and each
  assumes it owns contiguous growth. glibc tolerates foreign `sbrk` calls, but our layout should not depend on that.
- `mmap` gives a private region disjoint from glibc's heap, so `my_malloc` and the C library's own `malloc` can be used in the same program
  (the benchmark does exactly that).
- Trade-off: fixed size instead of a growable heap. A request the region can hold but cannot fit right now fails with `ENOMEM`.

## Large requests: their own mapping
A request above `MYALLOC_MAX_REGION_REQUEST` (region - 32, the largest payload a fresh region holds) can never come from the region, so it
gets its own anonymous mapping and `munmap` on free (E47). glibc does the same above its `M_MMAP_THRESHOLD` (128 KiB by default); here
the limit is the region size instead, so every request the region can hold still goes through the region code.
```
base (page aligned)  base + 8                   base + 16 = payload (16-byte aligned)
[ next mapped block ][ length | 2 (mapped) | 1 ][ payload ...                    ]
```
- `header = payload - 8`, the same rule as a region block; bit 1 marks a mapped block, and region blocks never set it.
- Live mapped blocks form a singly linked list (newest first) through the first word. `free` and `realloc` look a pointer outside the
  region up in this list, so they never read memory that may not be mapped. Lookup is O(number of mappings), which is small because
  each one is larger than 256 MiB.
- `realloc` moves between region and mapping in both directions, and keeps a mapped block in place if the new size is still too big for
  the region and fits the mapping. `calloc` skips `memset` for a mapped block: new anonymous pages are zero.
- Checker rule 11 checks each mapped header (flags, page-multiple length, larger than any region block) and that the list length equals
  the live count. Rule 10 checks that the last region block is not free (it would have been absorbed into `top`).

## fork
`pthread_atfork(lock, unlock, unlock)`, registered by a constructor at load: the lock is held across `fork()`, so the child never inherits
a mutex locked by a thread that does not exist there (E45).
- It does NOT help sanitizers see inside the region. They treat the region as one big valid mapping (see SKILLS.md).

## Alignment: why 16 bytes
`malloc` must return memory suitable for any fundamental type. On x86-64 `alignof(max_align_t)` is 16 (long double, SSE types), and SSE
instructions such as `movaps` fault on addresses not divisible by 16. Because every block size is a multiple of 16, the low 4 bits of the
stored size are always zero, so one of them holds the "allocated" flag.

## Block layout (64-bit)
```
allocated: [header 8B][ payload ................ ][footer 8B]
free:      [header 8B][next 8B][prev 8B][ unused ][footer 8B]
```
- Header and footer store `size | allocated_bit` (size is the whole block, multiple of 16).
- Minimum block: 32 bytes (header, next, prev, footer).
- The region base is page aligned; the first header sits 8 bytes in, so every payload (block start + 8) lands on a multiple of 16.
- Block size = `max(32, round_up_16(request + 16))`. The request-plus-overhead sum must not overflow `size_t`.
- A remainder of 16 bytes after a split is too small to be a block, so it is not split (internal fragmentation).

## Free list
Explicit, doubly linked, LIFO (push at head). Doubly linked so a block can be removed in O(1) when coalescing absorbs it.
Alternative rejected: address-ordered list (less fragmentation, O(n) insert).

## Operations
- malloc: lock, init region if needed, search free list first fit, split or extend `top`, mark allocated, unlock.
- free: lock, validate pointer (best effort), mark free, merge with next and previous if free, absorb into `top` if adjacent, otherwise push to list head, unlock.
- realloc: shrink in place (split), else absorb a free next block, else, if the block ends at `top` and `region_end - header >= new size`, move `top` up, else allocate, copy `min(old, new)` payload bytes, free the old block.
- calloc: lock, overflow check, malloc, unlock, then zero the payload outside the lock (always, even for reused blocks; skipped only for a fresh mapped block). Only the caller holds the block's address, so the memset needs no lock.

## Coalescing with boundary tags
The footer of the previous block sits directly before our header, so the previous block's size is readable without walking the list.
Special cases: the first block has no previous neighbour (check against the region start); the last block's next neighbour is `top`, not a block.

## Concurrency
One global `pthread_mutex_t`. Public functions lock once and call `*_unlocked` internal helpers, so `realloc` never locks twice
(a non-recursive mutex would deadlock). Region initialization happens inside the lock on first use.
Why a global mutex: simple and deadlock-free. Cost: threads serialize, so throughput does not scale with cores.
Real allocators avoid this with per-thread arenas (ptmalloc), thread caches (tcmalloc) or size classes (jemalloc). Mention it as the
improvement, do not build it unless everything else is finished and understood.

## Debug tools
- `my_heap_check()`: walks the heap and checks invariants. Called by tests after every operation.
- `my_heap_dump(FILE*)`: prints one line per block (address, size, allocated bit) and the free list. The agent uses real dumps in its reports.

## CUDA experiment (cuda/pinned.cu, separate Make target, never in CI)
Pageable host memory can be swapped out or moved by the OS, so the GPU's DMA engine cannot safely read it directly. The driver first copies the data
into a pinned (page-locked) staging buffer, then DMAs it to the GPU. Pinned memory is locked in physical RAM, so the DMA engine reads it
directly over PCIe, and it is required for truly asynchronous copies. Costs: slower to allocate, and over-allocating starves the OS.

The program, for sizes from 1 MiB up to 256 MiB:
1. Allocates pageable (`malloc`), pageable (`my_malloc`) and pinned (`cudaMallocHost`) host buffers and one device buffer.
2. Does one warm-up copy (first CUDA call pays one-time initialization), then N timed copies using `cudaEvent_t`, with `cudaEventSynchronize`.
3. Reports median GB/s for host-to-device and device-to-host. Prints the GPU name, driver and CUDA version.
4. Stretch: `cudaHostRegister` the whole `my_malloc` region and show the allocator's buffers reach pinned speeds.

All runtime calls go through `cuda/gpu_runtime.h`, which maps them to CUDA or HIP. The HIP path is a portability note, not a tested claim.

## Layout
```
include/myalloc.h  src/myalloc.c  tests/test_*.c  bench/bench.c  bench/results.md
cuda/pinned.cu  cuda/gpu_runtime.h  cuda/results.md  Makefile  .github/workflows/ci.yml
```
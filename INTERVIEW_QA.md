# Interview Q&A (learn the reasoning, not the wording)

## Design
**Walk me through malloc.** Lock, initialize the region once, compute the block size (request plus 16 bytes of header and footer, rounded up to 16, minimum 32), search the free list first fit, split if the remainder is at least 32, otherwise take the whole block; if nothing fits, carve a block from `top`; mark allocated; unlock; return the payload pointer.

**How does free know the block size?** The header sits 8 bytes before the payload and stores `size | allocated_bit`.

**Why a footer?** Boundary tags: the previous block's footer sits right before our header, so we find its size and status in O(1) without walking the list. That makes coalescing with the previous neighbour cheap.

**Why a doubly linked free list?** Coalescing removes a neighbour from the middle of the list, which is O(1) with prev and next pointers.

**What is fragmentation?** Internal: wasted space inside an allocated block (rounding, minimum size, a 16-byte remainder that cannot be split). External: enough free memory in total, but split into pieces too small for a request. Coalescing fights external fragmentation.

**First fit vs best fit?** First fit is fast but tends to fragment the front of the list; best fit wastes less but scans everything. We chose first fit for simplicity.

**Why LIFO free-list insertion?** O(1) and cache-friendly (recently freed blocks are reused first). Address-ordered lists fragment less but cost O(n) to insert.

**What happens when you free the block next to `top`?** It is absorbed into `top` (top moves down) instead of going on the free list.

## Alignment
**Why 16-byte alignment?** malloc must return memory suitable for any fundamental type, and on x86-64 `alignof(max_align_t)` is 16 (long double, SSE types). Instructions such as `movaps` fault on unaligned addresses. Because sizes are multiples of 16, the low 4 bits of the stored size are free for flags.

**How do you make payloads 16-byte aligned with an 8-byte header?** The region base is page aligned, the first header sits 8 bytes in, and every block size is a multiple of 16, so each payload (block start + 8) is a multiple of 16.

## Memory source
**Why `mmap` instead of `sbrk`?** `sbrk` moves the program break, which glibc's main heap also uses; two allocators moving it interleave and fight over contiguity. A private `mmap` region is disjoint from glibc's heap, so both allocators can run in one process (the benchmark relies on this). The cost is a fixed region size.

**Does `mmap` make sanitizers work with your allocator?** No. It lets two allocators coexist, but ASan and Valgrind still treat the whole region as valid memory, so they will not report bugs inside it.

**What is committed when you map 256 MiB?** Only virtual address space; physical pages appear on first touch through page faults. That is why a benchmark needs a warm-up.

## Realloc and calloc
**Why must realloc copy `min(old, new)` bytes?** Copying `new` bytes when growing reads past the old block; copying `old` bytes when shrinking writes past the new block.

**Why calloc's overflow check?** `nmemb * size` can wrap around and return a small block for a huge request, which then gets overflowed.

**Why does calloc always zero the memory?** A reused block holds old data; only fresh `mmap` pages are guaranteed zero.

## Concurrency
**What goes wrong without the lock?** Two threads can take the same free block, corrupt list pointers, or both merge with the same neighbour in coalescing, leaving overlapping or lost blocks.

**Why do public functions call `*_unlocked` helpers?** realloc needs malloc and free internally; with a non-recursive mutex, calling the locking versions would deadlock.

**Why one global mutex?** It is simple and cannot deadlock. The cost is that threads serialize, so throughput does not scale with cores.

**Mutex or spinlock?** A mutex sleeps when contended, which is right if the critical section can be long or the holder can be descheduled. A spinlock burns CPU but avoids a syscall for very short sections with few threads. For an allocator under heavy contention, spinning wastes cores.

**How do real allocators scale?** Per-thread arenas (ptmalloc), thread-local caches (tcmalloc), size classes (jemalloc): the common path touches no shared lock. The price is more memory overhead and the need to handle cross-thread frees.

**What is false sharing and where could it hit an allocator?** Two threads writing different variables on the same cache line make cores bounce the line. Headers of adjacent small blocks used by different threads can share a line.

**Explain your benchmark curve.** Describe what you measured: with one lock, throughput does not scale with threads and may drop from contention, while glibc's per-thread arenas let threads proceed in parallel. State your core count and the real numbers. Do not describe a shape you did not measure.

## Testing
**What does your heap checker verify?** Header equals footer, size multiple of 16 and at least 32, aligned payload, no adjacent free blocks, free-list count equals free blocks found by walking the heap, links symmetric, nothing free next to `top`.

**Why did you need a heap checker if you ran ASan and Valgrind?** They cannot see inside a custom region: every byte looks valid. The checker finds internal corruption; UBSan finds C-level undefined behaviour; TSan finds data races.

**What does TSan prove?** That the executed interleavings had no data race on instrumented accesses. It does not prove absence of races in unexecuted paths.

## GPU and OS
**Why is pinned memory faster for transfers?** Pageable memory can be swapped out or moved by the OS, so the GPU's DMA engine cannot read it directly. The driver first copies it into a pinned staging buffer, then DMAs to the GPU (two copies). Pinned memory is locked in physical RAM, so DMA reads it directly over PCIe.

**Downsides of pinned memory?** Slower to allocate, it reduces the memory the OS can page, and over-allocating hurts the whole system.

**What does asynchronous copy need?** Pinned host memory and streams; otherwise the copy cannot overlap with compute.

**Why a warm-up copy and averaging?** The first CUDA call pays one-time context initialization, so timing it gives a wrong number. A single run is noisy, so repeat and report the median.

**How does this map to AMD (HIP/ROCm)?** The mechanism (page-locked memory and DMA) is the same. `cudaMallocHost` becomes `hipHostMalloc`, `cudaMemcpyAsync` becomes `hipMemcpyAsync`, `cudaMalloc` becomes `hipMalloc`, and the code goes through a small header that maps the names. Be honest: say whether you ran the HIP path.

**Why is your allocator's memory slow for GPU transfers?** It is normal pageable memory. `cudaHostRegister` on the region pins it, and then buffers from your allocator reach pinned speeds.

**What is a page fault on first touch?** The kernel maps a physical page only when the process first reads or writes it, so the first pass over fresh memory is slower.

## Coalescing (answers checked against `coalesce()` and `my_free()` in src/myalloc.c)
**1. When `free(c)` finds its previous neighbour free, which word does it read, where, and how does it get the previous header?**
It reads one word: the previous block's footer, at `hdr - 8` (the last word before our header). Bit 0 of that word is the allocated bit. If it is 0, the previous block is free, and `prev_size = word & ~15`. The previous header is `hdr - prev_size`. Real example: `c`'s header is at +136. The footer at +128 holds 64 (free), so the previous header is 136 - 64 = +72. No list walk is needed, which is the point of boundary tags.

**2. Why must absorbed neighbours be unlinked, and what breaks if `list_remove(next)` is skipped?**
A neighbour is unlinked while its `next`/`prev` links (at header + 8 and + 16) still hold list data. The hard ordering rule is "unlink before `list_push` of the merged block". After a backward merge, the merged block starts at the previous block's header, so `list_push` writes new links over exactly those words. The order relative to `set_block` happens not to matter in this code, because `set_block` writes only the merged header and footer, never a neighbour's links. Doing all unlinks first is still the clear and safe order.
If `list_remove(next)` is skipped, the free list still holds N's header, which now lies inside the merged block. N's header still says 64 free, but its "footer" (N + 56) is now the merged block's footer, which says 128. `my_heap_check` reports rule 5 `FOOTER` when it checks that list node. Without the checker, a later `my_malloc(48)` can pick N from the list, so the same bytes belong to two blocks: one allocated (N) and one free (the merged block). That is silent corruption, and ASan and Valgrind cannot see it inside the region.

**3. Remove `hdr != first_header()` and free the first block. What happens?**
The word before the first header is the 8-byte pad at the region start, and `mmap` filled it with 0. Zero means "allocated bit clear, size 0", so `coalesce` thinks a free previous block exists with `prev = hdr - 0 = hdr`, the block being freed. It then calls `list_remove(hdr)` on a block that is not on the list. `list_remove` reads "links" from the user's old payload bytes:
- If those bytes are zero (fresh memory): `prev` is NULL, so `free_head = next = NULL`. The whole free list is dropped. Then `hdr` is pushed alone. Every other free block is lost (a leak inside the heap). `my_heap_check` reports rule 8 `FREE_COUNT` if any other free block existed. If none did, nothing is wrong yet, and nothing is caught.
- If those bytes hold user data: they are used as pointers, and `*next_link(prev) = next` writes to an arbitrary address. The result is a segfault or silent corruption, possibly outside the region where no checker looks.
Test coverage gap (not run): `test_first_block` frees `a` while the list is empty, so this bug would not change its result. The random test in `test_coalesce` (payloads filled with non-zero bytes) is likely to crash or fail a check, but that has not been tried. Use it as the "break it" exercise.

## Questions to answer about your own code
Explain each function line by line. Predict the heap dump after a given sequence of calls. Say what breaks if you remove a check, and write the test that proves it.
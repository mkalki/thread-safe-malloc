# Edge cases (each needs a test unless marked "document only")
## Sizes
- 0, 1, 15, 16, 17, exactly the region limit.
- SIZE_MAX and near it, in both malloc and realloc: check overflow before adding or rounding.
- Exhaustion returns NULL with ENOMEM; freeing afterwards makes allocation work again.
## Setup
- Two threads making the first call at once: initialise with pthread_once.
- mmap returns MAP_FAILED (not NULL): return NULL, set ENOMEM.
## Blocks
- Remainder of 16 bytes: do not split.
- Exact fit.
- Removing the head, middle, tail and only node of the free list.
- Coalescing the first block and the block next to top.
## Realloc
- Same size. Growing the block next to top. Failure leaves the old block unchanged.
## Threads
- Allocate in one thread, free in another.
## Misuse (document only: undefined behaviour)
- Foreign or interior pointers, use after free, double free (detection is not reliable, especially after merging or reuse).
- Calls from signal handlers, or use in a child after fork in a multithreaded process.
## CUDA
- Check every CUDA return code, including a failed pinned allocation. Free pinned memory with cudaFreeHost.

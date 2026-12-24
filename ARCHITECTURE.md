# Architecture

## Memory source
One large region (e.g. 256 MiB) reserved once with `mmap(MAP_PRIVATE | MAP_ANONYMOUS)`. A "top" pointer hands out new blocks when the free list has no fit. Physical pages are committed only when touched.

## Block layout (64-bit)
```
allocated: [header 8B][ payload ................ ][footer 8B]
free:      [header 8B][next 8B][prev 8B][ unused ][footer 8B]
```
- Header and footer store `size | allocated_bit`. Sizes are multiples of 16, so the low 4 bits are free for flags.
- Minimum block: 32 bytes.
- The first header sits 8 bytes into the region, so every payload lands on a multiple of 16.
- Block size = `max(32, round_up_16(request + 16))`.

## Operations
- malloc: lock, search free list, split or extend top, mark allocated, unlock.
- free: lock, mark free, merge with next and previous if free, push to list head, unlock.
- realloc: shrink in place (split), else absorb a free next block, else allocate, copy the old payload, free.

## Edge cases to handle
- First block has no previous neighbour; last block has no next (check region start and top).
- `size + overhead` must not overflow `size_t`.
- A second free of the same pointer can be detected only on a best-effort basis (check the allocated bit).

## Concurrency
One global `pthread_mutex_t`. Internal helpers assume the lock is already held, which avoids recursive locking inside realloc.

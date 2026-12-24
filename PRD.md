# PRD: Thread-Safe Memory Allocator

## Goal
A small, correct allocator in C that shows how heap memory, alignment and locking work, plus a CUDA comparison of host memory types.

## API
```c
void *my_malloc(size_t size);
void  my_free(void *ptr);
void *my_realloc(void *ptr, size_t size);
```

## Requirements
- R1: Returned pointers are 16-byte aligned.
- R2: First fit over an explicit free list.
- R3: Split a block when the remainder is at least 32 bytes.
- R4: Coalesce with both neighbours on free.
- R5: All three functions are safe to call from many threads.
- R6: `my_malloc(0)` returns NULL. Impossible sizes and exhaustion return NULL with `errno = ENOMEM`.
- R7: `my_free(NULL)` does nothing.
- R8: `my_realloc(NULL, n)` acts as malloc. `my_realloc(p, 0)` frees and returns NULL (our choice; do not rely on this with standard realloc). On failure the old block stays valid.
- R9: CUDA program times host-to-device copies from pageable and pinned memory at several sizes.

## Non-goals
Replacing system malloc (LD_PRELOAD), returning memory to the OS, per-thread arenas, security hardening, kernel module.

## Done when
Tests pass normally and under ASan/UBSan and TSan, CI is green, README explains the design and limits.

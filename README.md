# 🧠 Thread-Safe Memory Allocator

A small thread-safe `malloc` / `free` / `realloc` / `calloc` for Linux x86-64, written in C11, with a heap consistency checker, a glibc benchmark and a CUDA
experiment comparing pageable and pinned host memory. It exists to show how heap memory, alignment, locking and DMA transfers actually work.

**Status:** 🚧 In development. `my_malloc` (with block splitting), `my_free` (with coalescing and absorption into `top`), `my_realloc` (shrink, grow in place, or move), `my_heap_check` and `my_heap_dump` work (`make test`); `my_calloc` works (overflow check, always zeroed); every public function takes one global mutex, and an 8-thread stress test passes (`make test`, `make tsan`); all tests pass under ASan with UBSan, TSan and Valgrind, which cannot see inside the region (`make asan`, `make tsan`, `make valgrind`); a CI workflow is added but has not run yet; `make bench` compares `my_malloc` with glibc at 1, 2, 4 and 8 threads (results in `bench/results.md`); `make cuda` was run three times on Colab Tesla T4 GPUs and compares malloc, `my_malloc` and pinned copies (results in `cuda/results.md`); the HIP path is not tested.
**Legend:** ✅ done and verified · 🚧 planned · ⚠️ known limitation

## 📋 Table of Contents
- [Overview](#-overview)
- [Architecture](#️-architecture)
- [Tech Stack](#️-tech-stack)
- [Key Features](#-key-features)
- [System Design](#-system-design)
- [Getting Started](#-getting-started)
- [Usage](#-usage)
- [Testing](#-testing)
- [Benchmarks and Results](#-benchmarks-and-results)
- [CI](#-ci)
- [Project Structure](#-project-structure)
- [Interview Talking Points](#-interview-talking-points)
- [Limitations](#️-limitations)
- [Future Enhancements](#-future-enhancements)
- [Build Log](#️-build-log)

## 🎯 Overview
### Core Goals
- ✅ Return 16-byte aligned memory from a private `mmap` region (`make test`)
- ✅ Reuse memory with an explicit free list (`make test`)
- ✅ Splitting and boundary-tag coalescing (`make test`: `test_split`, `test_coalesce`)
- ✅ Check the whole heap for corruption with a heap checker (`make test`: `test_corrupt`)
- 🚧 Make every function safe to call from many threads
- 🚧 Verify with sanitizers and compare against glibc
- 🚧 Measure how pageable and pinned memory change GPU transfer speed

## 🏗️ Architecture
One region of 256 MiB is reserved with `mmap` on the first `my_malloc` call. Details in [ARCHITECTURE.md](ARCHITECTURE.md).

### Concurrency
```
thread 1 ─┐                         ┌─ malloc_unlocked ─┐
thread 2 ─┼─► my_malloc / my_free ──┤  free_unlocked    ├─► region, top, free list
thread 8 ─┘   my_realloc / ...      └─ realloc_unlocked ┘
               lock(heap_lock) once      never lock          unlock(heap_lock)
```
One global `pthread_mutex_t heap_lock` (`PTHREAD_MUTEX_INITIALIZER`) protects all allocator state. The region is mapped on the first call, inside the lock
(`init_done` flag). `my_heap_check` and `my_heap_dump` take the same lock. Threads never run allocator code at the same time.

```
┌────────────── one mmap region (256 MiB, pages committed on first touch) ─────────────┐
│ 8B pad │ block │ block │ block │ block │ ...                  top ──► unused space   │
└──────────────────────────────────────────────────────────────────────────────────────┘
        ▲ first payload = region start + 16, always a multiple of 16
```

```
allocated: [header 8B][ payload ................ ][footer 8B]
free:      [header 8B][next 8B][prev 8B][ unused ][footer 8B]
header/footer = block size | allocated bit      minimum block = 32 bytes
```

Real blocks after six `my_malloc` calls, printed by `tests/test_blocks.c` (`make test`), which reads the header words directly:
```
region start 0x79fc4ee00000
request  header @       offset   size   alloc
15       0x79fc4ee00008 8        32     1
16       0x79fc4ee00028 40       32     1
17       0x79fc4ee00048 72       48     1
31       0x79fc4ee00078 120      48     1
32       0x79fc4ee000a8 168      48     1
33       0x79fc4ee000d8 216      64     1
```

## 🛠️ Tech Stack
| **Category** | **Technology** | **Purpose** |
|---|---|---|
| Language | C11 | Allocator and tests |
| Memory source | `mmap` (anonymous, private) | One lazily committed region, separate from glibc's heap |
| Synchronization | `pthread_mutex_t` | One global lock |
| Build | GNU Make, gcc | Targets: test, asan, tsan, valgrind, bench, cuda |
| Debugging | Heap checker, heap dump, gdb | Find corruption inside the region |
| Verification | UBSan, ThreadSanitizer, ASan, Valgrind | Undefined behaviour and races (ASan and Valgrind cannot see inside the region) |
| Benchmark | `clock_gettime`, glibc as reference | Throughput at 1, 2, 4, 8 threads |
| GPU | CUDA (`nvcc`), HIP mapping header | Pageable vs pinned transfer bandwidth |
| CI | GitHub Actions | Build, test, sanitizers |

## ✨ Key Features
### 1. **Allocation**
- ✅ `my_malloc` bump-allocates from a mmap region; `my_malloc(0)` returns NULL (`make test`: `test_align`, `test_smoke`)
- ✅ 16-byte alignment for every size from 1 to 4096 (`make test`: `test_align`)
- ✅ Block size = max(32, round_up_16(request + 16)), checked for 15, 16, 17, 31, 32, 33 (`make test`: `test_blocks`)
- ✅ `SIZE_MAX`, near-`SIZE_MAX` and larger-than-region requests return NULL with `ENOMEM`, no overflow (`make test`: `test_align`, `test_exhaust`)
- ✅ Exhausting the region returns NULL with `ENOMEM` (`make test`: `test_exhaust`)
- ✅ A failed `mmap` returns NULL with `ENOMEM`, no crash (`make test`: `test_mmap_fail`)
- ✅ Exhaust the region, free, and allocation works again (`make test`: `test_exhaust`)

### 2. **Free and Free List**
- ✅ `my_free` pushes the block on a doubly linked LIFO free list (`make test`: `test_free`)
- ✅ `my_malloc` reuses the first free block that fits (first fit, not best fit) before extending `top` (`make test`: `test_free`)
- ✅ Removal from the head, middle, tail and only node of the list (`make test`: `test_free`)
- ✅ `my_free(NULL)` does nothing (`make test`: `test_free`, `test_smoke`)
- ✅ Double free, pointers outside the heap, misaligned and interior pointers are ignored (`make test`: `test_bad_free`)
- ✅ Built with `-DMYALLOC_DEBUG`, each of those prints a message and calls `abort()` (`make test`: `test_debug_free`)
- ⚠️ Detection is best effort: a double free after the block was reused, or an interior pointer whose bytes look like a valid header, is not caught

### 3. **Splitting and Coalescing**
- ✅ A reused free block is split when the remainder is at least 32 bytes; the remainder goes to the free-list head (`make test`: `test_split`)
- ✅ Remainder 32 and 48 split; remainder 16 and 0 hand out the whole block (`make test`: `test_split`)
- ✅ Two small allocations come from one freed large block, without overlapping (`make test`: `test_split`)
- ⚠️ A remainder of 16 bytes stays inside the allocated block as waste (internal fragmentation)
- ✅ `my_free` merges with a free next block (`header + size`) and a free previous block (its footer at `header - 8`) (`make test`: `test_coalesce`)
- ✅ All four neighbour cases (none, previous, next, both) and all six orders of freeing three neighbours end in one block that a large request reuses (`make test`: `test_coalesce`)
- ✅ The first block skips the previous-neighbour check, so the pad word at the region start is never read as a footer (`make test`: `test_coalesce`)
- ✅ A free block that ends at `top` is absorbed: `top` moves down to its header and it is not put on the free list (`make test`: `test_coalesce`)

### 4. **Realloc and Calloc**
- ✅ `my_realloc(NULL, n)` acts as `my_malloc`; `my_realloc(p, 0)` frees and returns NULL (our choice); `my_realloc(NULL, 0)` returns NULL (`make test`: `test_realloc`)
- ✅ Shrink keeps the pointer; the tail is split off when it is at least 32 bytes and merged with a free next block (`make test`: `test_realloc`)
- ✅ Grow into a free next block keeps the pointer and the contents; any spare tail of at least 32 bytes is split off (`make test`: `test_realloc`)
- ✅ Otherwise the block moves: new block, copy `min(old payload, new size)` bytes, free the old block (`make test`: `test_realloc`)
- ✅ A failed grow returns NULL with `ENOMEM` and leaves the old block valid and unchanged (`make test`: `test_realloc`)
- ⚠️ A block that ends at `top` always moves when it grows; growing into `top` is not implemented
- ✅ `my_calloc(n, s)` rejects `n * s` overflow (checked as `s > SIZE_MAX / n`, no multiplication) with NULL and `ENOMEM` (`make test`: `test_calloc`)
- ✅ `my_calloc(0, n)` and `my_calloc(n, 0)` return NULL, like `my_malloc(0)` (`make test`: `test_calloc`)
- ✅ The `n * s` bytes are always zeroed, also for a reused dirty block, a block holding free-list links, a split block, a coalesced block and memory below a lowered `top` (`make test`: `test_calloc`)
- ⚠️ Only `n * s` bytes are zeroed; the spare bytes of a rounded-up block are not

### 5. **Thread Safety**
- ✅ One global mutex; each public function locks once and calls one `*_unlocked` helper, and helpers never lock (`make test`, `make tsan`: `test_threads`)
- ✅ The region is mapped once, under the lock, when 8 threads make their first call together (20 rounds) (`make test`, `make tsan`: `test_threads` `init`)
- ✅ 8 threads × 2000 random malloc/free/realloc with byte patterns verified before free and after realloc, no corruption and no TSan report (`make test`, `make tsan`: `test_threads` `stress`)
- ✅ Realloc's move path calls `malloc_unlocked` and `free_unlocked`, so it never locks twice; the stress test's realloc calls finish (`make test`, `make tsan`: `test_threads` `stress`)
- ✅ A block allocated in one thread is freed in another (`make test`, `make tsan`: `test_threads` `cross_thread_free`)
- ✅ `my_heap_check` takes the lock, so the threads call it after every operation while others run, and once more after the join (`make test`, `make tsan`: `test_threads`)
- ⚠️ Threads serialize on the one lock, so throughput does not grow with cores

### 6. **Debugging Tools**
- ✅ `my_heap_check()` walks every block and the free list, returns 0 or the number of the first broken invariant, and prints one line naming it (`make test`: `test_corrupt`)
- ✅ Each invariant is proven by a deliberate corruption that the checker reports with the right code (`make test`: `test_corrupt`)
- ✅ `my_heap_dump(FILE *)` prints one line per block (offset, size, alloc/free, free-list links) and the free-list order (`make test`: `test_corrupt`, `dump_format`)
- ✅ Every test calls `my_heap_check()` after every allocator operation (`make test`)
- ✅ "No two adjacent free blocks" is checked on every heap walk (`make test`: `test_coalesce`, `test_corrupt`)
- 🚧 "No free block next to `top`" is not a checker rule yet (the allocator prevents it; the checker does not verify it)

### 7. **Verification**
- 🚧 UBSan, TSan, ASan and Valgrind in CI

### 8. **Benchmark**
- ✅ Same seeded workload on `my_malloc` and glibc at 1, 2, 4, 8 threads (`make bench`, results in `bench/results.md`)

### 9. **CUDA Experiment**
- ✅ Pageable (malloc, `my_malloc`) vs pinned host-to-device and device-to-host bandwidth, 1 to 256 MiB: `make cuda` on a Colab Tesla T4, output in `cuda/results.md` (three runs)
- ✅ All runtime calls go through `cuda/gpu_runtime.h` (CUDA by default, HIP with `-DUSE_HIP`)
- ⚠️ HIP path: not tested, never compiled or run on AMD hardware
- ✅ `cudaHostRegister` on each `my_malloc` buffer (the `my_malloc+register` row): `make cuda` on a Colab T4, 73% to 93% of pinned H2D and 73% to 95% of pinned D2H across two runs (lowest at 1 to 2 MiB, about 92% to 94% at 128 MiB), about 2.4x plain `my_malloc` at 128 MiB (`cuda/results.md`). It registers each buffer, not the whole region, and does not fully reach pinned speed

## 🔧 System Design
Flow diagrams are added as each feature is built and verified.

### malloc
```
my_malloc(size)
 ├─ size == 0 ? ───────────────────────────── yes ─► return NULL
 ├─ size > region size ? ──────────────────── yes ─► errno = ENOMEM, return NULL
 │     (checked first, so size + 16 + 15 cannot overflow)
 ├─ bsize = max(32, round_up_16(size + 16))
 ├─ (my_malloc holds heap_lock) init_done == 0 ? mmap the region, top = start + 8
 ├─ mmap failed ? ─────────────────────────── yes ─► errno = ENOMEM, return NULL
 ├─ walk free list from head: first block with size >= bsize ?
 │     yes ─► unlink it; rest = size - bsize
 │            rest >= 32 ? split: [bsize alloc][rest free, pushed on list head]
 │                         else: whole block allocated
 │            return header + 8
 ├─ bsize > end - top ? ───────────────────── yes ─► errno = ENOMEM, return NULL
 └─ header/footer = bsize | 1, top += bsize, return header + 8
```

### free
```
my_free(ptr)
 ├─ ptr == NULL ? ─────────────────────────────────────── yes ─► return
 ├─ ptr outside [region start + 16, top) ? ───────────── yes ─► ignore (abort in MYALLOC_DEBUG)
 ├─ ptr not 16-byte aligned ? ─────────────────────────── yes ─► ignore (abort in MYALLOC_DEBUG)
 ├─ header at ptr - 8 invalid (size < 32, past top, footer != header) ? ─► ignore (abort ...)
 ├─ allocated bit already clear (double free) ? ───────── yes ─► ignore (abort ...)
 ├─ header/footer = size | 0
 ├─ coalesce: next free? unlink it, grow; previous free (not first block)? unlink it, start there, grow
 ├─ merged block ends at top ? ────────────────────────── yes ─► top = header, not on the list
 └─ push on free-list head: next = old head, prev = NULL, old head.prev = block
```

Real `my_heap_dump(stdout)` output for `a = my_malloc(40); b = my_malloc(100); my_free(a); c = my_malloc(24);` (offsets from the region start; `my_heap_check()` returned 0 after each call):
```
-- after b = my_malloc(100)
heap: start 0x7b09efa00000  top +200  end +268435456
  +8        size 64       alloc
  +72       size 128      alloc
free list: empty
-- after my_free(a)
  +8        size 64       free   next -  prev -
  +72       size 128      alloc
free list: +8
-- after c = my_malloc(24)
  +8        size 64       alloc
  +72       size 128      alloc
free list: empty
```
`c` needs a 48-byte block; the 64-byte free block fits, so `c == a`. The remainder is 64 - 48 = 16, below 32, so the block is not split. `my_free(a)` merges nothing: `a` is the first block and `b` is allocated. Each call runs under `heap_lock` (see locking).

### split
Real `my_heap_dump(stdout)` output from `tests/test_split.c` (`make test`), E15 case: one free 224-byte block serves two `my_malloc(80)` calls (96-byte blocks each).
```
-- E15: before (one free block of 224)
heap: start 0x7ce999200000  top +264  end +268435456
  +8        size 224      free   next -  prev -
  +232      size 32       alloc
free list: +8
-- E15: after a = my_malloc(80); b = my_malloc(80)
heap: start 0x7ce999200000  top +264  end +268435456
  +8        size 96       alloc
  +104      size 96       alloc
  +200      size 32       free   next -  prev -
  +232      size 32       alloc
free list: +200
```
First call: 224 - 96 = 128 >= 32, split, remainder at +8 + 96 = +104. Second call: 128 - 96 = 32 >= 32, split again, remainder at +200. A 96-byte block reused by `my_malloc(64)` (80-byte block, remainder 16) is not split.

### coalesce
Four cases when block `C` is freed (`P` = previous neighbour, `N` = next neighbour):
```
neither free:  [P alloc][C][N alloc]  -> [P alloc][C free      ][N alloc]   push C
previous free: [P free ][C][N alloc]  -> [P+C free           ][N alloc]     unlink P, push P
next free:     [P alloc][C][N free ]  -> [P alloc][C+N free          ]      unlink N, push C
both free:     [P free ][C][N free ]  -> [P+C+N free                  ]     unlink P and N, push P
```
Real `my_heap_dump(stdout)` from `tests/test_coalesce.c` (`make test`), "both" case; five `my_malloc(48)` blocks of 64 bytes:
```
-- E16 both: after free(b), free(d), before free(c)
heap: start 0x73b98f800000  top +328  end +268435456
  +8        size 64       alloc
  +72       size 64       free   next -  prev +200
  +136      size 64       alloc
  +200      size 64       free   next +72  prev -
  +264      size 64       alloc
free list: +200 +72
-- E16 both: after free(c)
  +8        size 64       alloc
  +72       size 192      free   next -  prev -
  +264      size 64       alloc
free list: +72
```
Freeing `c` (+136): next is +136 + 64 = +200, free, unlink it. Previous footer at +136 - 8 = +128 says 64 free, so the previous header is +136 - 64 = +72, unlink it. One 192-byte block at +72.

Absorption into `top` (same test file): freeing the last block moves `top` down instead of listing the block.
```
-- E18: after free(a), free(x), free(y): all merged into top
heap: start 0x73b98f800000  top +8  end +268435456
free list: empty
```

### realloc
```
realloc(p, n)
├─ p == NULL            -> my_malloc(n)          (n == 0 gives NULL)
├─ n == 0               -> my_free(p), NULL
├─ n > region size      -> NULL, ENOMEM, p untouched
├─ new block <= old     -> shrink in place: split tail if >= 32, release it (merge with next)
├─ next is free, fits   -> unlink next, take it, split tail if >= 32   (same pointer)
└─ otherwise            -> my_malloc(n), copy min(old payload, n), my_free(p)
                           (malloc fails: NULL, p untouched)
```
Real `my_heap_dump(stdout)` from `tests/test_realloc.c` (`make test`), grow into a free next block with `realloc(p, 100)`:
```
-- grow, remainder 64: before realloc(p, 100)
  +8        size 96       alloc
  +104      size 96       free   next -  prev -
  +200      size 32       alloc
free list: +104
-- grow, remainder 64: after realloc(p, 100)
  +8        size 128      alloc
  +136      size 64       free   next -  prev -
  +200      size 32       alloc
free list: +136
```
The next block is at +8 + 96 = +104 and is free. Together 96 + 96 = 192 >= 128, so `p` takes it, then gives back 192 - 128 = 64 bytes at +8 + 128 = +136.

### locking
```
my_realloc(p, n)
 ├─ lock(heap_lock)                        <- the only lock in this call
 ├─ realloc_unlocked(p, n)
 │    └─ move path: malloc_unlocked(n), memcpy, free_unlocked(p)
 │         (calling my_malloc here would wait forever on heap_lock:
 │          the mutex is not recursive and this thread already holds it)
 └─ unlock(heap_lock)

malloc_unlocked: init_done == 0 ? -> init_done = 1, mmap region   (inside the lock,
                                     so exactly one thread maps it, even if 8 race)
```
| **Public function** | **Calls (all under one lock)** |
|---|---|
| `my_malloc` | `malloc_unlocked` |
| `my_free` | `free_unlocked` |
| `my_realloc` | `realloc_unlocked` → `malloc_unlocked`, `free_unlocked`, `trim_block` |
| `my_calloc` | `calloc_unlocked` → `malloc_unlocked` |
| `my_heap_check` / `my_heap_dump` | `heap_check_unlocked` / `heap_dump_unlocked` |

| Flow | Status |
|---|---|
| malloc: lock, init, first fit, split or extend `top`, mark, unlock | ✅ `make test`, `make tsan` |
| free: lock, validate, mark free, coalesce, push or absorb into `top`, unlock | ✅ `make test`, `make tsan` |
| Four coalescing cases (none, previous, next, both) | ✅ `make test`: `test_coalesce` |
| realloc: shrink, absorb next, or allocate-copy-free | ✅ `make test`: `test_realloc`; lock ✅ `make tsan`: `test_threads` |
| Locking: public function locks once, calls `*_unlocked` helpers | ✅ `make test`, `make tsan`: `test_threads` |

## 🚀 Getting Started
### Prerequisites
- gcc, make, valgrind
- `nvcc` and an NVIDIA GPU (for example Google Colab) only for the CUDA experiment

### Clone the Repository
```
git clone https://github.com/mkalki/thread-safe-malloc.git
cd thread-safe-malloc
```

### Build and Test
Tested on Ubuntu 24.04 (WSL2). On Windows, run these inside WSL.
```
make            # build the allocator object
make test       # every tests/test_*.c, built with -g -O0
make asan       # same tests with -fsanitize=address,undefined
make tsan       # same tests with -fsanitize=thread (run with ASLR off, see Makefile)
make valgrind   # same tests under Valgrind memcheck
make bench      # my_malloc vs glibc at 1, 2, 4, 8 threads, built with -O2 (takes a few minutes)
make cuda       # needs nvcc; prints "nvcc not found" and fails without it
make clean
```
- ✅ `make test` builds and passes all tests in `tests/`
- ✅ `make cuda` without `nvcc` stops with a clear message instead of a compiler error

## 📚 Usage
```c
void *my_malloc(size_t size);
void  my_free(void *ptr);
void *my_realloc(void *ptr, size_t size);
void *my_calloc(size_t nmemb, size_t size);
int   my_heap_check(void);          /* 0 = consistent */
void  my_heap_dump(FILE *out);      /* one line per block */
```
`my_heap_check()` return codes are defined in `include/myalloc.h` (`MYALLOC_HEAP_OK` is 0). In gdb: `call my_heap_dump(stderr)`.
🚧 More examples with real output are added as the functions are implemented.

## 🧪 Testing
Each `tests/test_*.c` is its own program. Every test calls `my_heap_check()` after every operation.

### Heap checker invariants
| **Code** | **Invariant** | **Proven by corrupting** |
|---|---|---|
| 1 `BAD_FLAGS` | Header bits 1 to 3 are zero (sizes are multiples of 16) | bit 1 of a header |
| 2 `BAD_SIZE` | Block size is at least 32 | a header set to size 16 |
| 3 `OUT_OF_BOUNDS` | Every block ends at or before `top`; the walk ends exactly at `top` | a header set to 1 MiB |
| 4 `MISALIGNED` | Every payload is 16-byte aligned | not reachable by a header change (a guard only) |
| 5 `FOOTER` | Footer equals header | a header grown to 128; a footer's allocated bit |
| 6 `LIST_NODE` | Every free-list node is a free block inside the heap | a `next` link pointing at an allocated block, and at the stack |
| 7 `LIST_LINKS` | `prev` and `next` links are symmetric, so the list has no repeats or cycles | a `prev` link set to NULL; a `next` link pointing back (cycle) |
| 8 `FREE_COUNT` | The list length equals the number of free blocks found by the walk | an allocated block marked free in place |
| 9 `ADJACENT_FREE` | No two free blocks sit next to each other (every free was coalesced) | the block after a free block marked free in place |

🚧 Not checked yet: no free block next to `top`.

| **Test** | **Edge cases** | **What it checks** |
|---|---|---|
| `test_smoke` | E4, E9 | The API links; `my_malloc(0)` is NULL; `my_free(NULL)` is safe |
| `test_align` | E3, E4, E6 | Sizes 1 to 4096 are 16-byte aligned and do not overlap; `SIZE_MAX`, `SIZE_MAX - 1`, `- 15`, `- 16`, `- 31`, `SIZE_MAX / 2 + 1` give NULL and `ENOMEM` |
| `test_blocks` | E7, E8 | Header and footer hold the expected block size and allocated bit; the first payload is region start + 16 |
| `test_exhaust` | E3, E5 | The whole region and one byte over the largest payload fail; the largest payload (region - 32) fits; then `my_malloc(1)` fails; after a free, both succeed again |
| `test_mmap_fail` | E2 | A child process caps its address space with `RLIMIT_AS`, so the 256 MiB `mmap` fails; two calls return NULL and `ENOMEM` |
| `test_free` | E9, E12, E13 | `my_free(NULL)` before and after setup; same-size reuse; LIFO order; each freed block comes back exactly once, then `top` is used; first fit over best fit; removal from head, middle, tail and only node |
| `test_bad_free` | E10, E11 | Double free, stack and glibc pointers, misaligned, interior, region start and above-`top` pointers are ignored and never reach the free list |
| `test_debug_free` | E10, E11 | Built with `-DMYALLOC_DEBUG`: each bad free aborts (SIGABRT); a valid free and `my_free(NULL)` do not |
| `test_split` | E14, E15 | Remainder 32 and 48 split into an allocated front and a free back of the right size; remainder 16 and 0 do not; the remainder is reused next; two 96-byte blocks from one 224-byte block do not overlap |
| `test_coalesce` | E16, E17, E18, E19, E20 | The four neighbour cases; the first block merging forward; a last block absorbed into `top` alone and after merging backwards; three neighbours freed in all six orders give one 192-byte block that `my_malloc(176)` reuses; 3000 seeded random malloc/free operations with byte patterns, ending with `top +8` and an empty list |
| `test_realloc` | E21, E22, E23, E24, E25, E26 | NULL and 0 rules; shrink to the same block, with remainder 128, 32 and 16; shrink next to a free block merges the tail; grow into a free next block with remainder 64, 16 and 0; move when the next block is allocated or too small, copying `min(old, new)` bytes; `SIZE_MAX`, `SIZE_MAX - 15`, region + 1 and region size fail with `ENOMEM` and leave the old block and bytes unchanged; the last block moves |
| `test_calloc` | E27, E28, E29 | Nine overflowing products (including ones that wrap to 0 and to 2), too-large and `SIZE_MAX / 2` requests give NULL and `ENOMEM` with the heap intact; `calloc(1024, 1024)` is not rejected; zero items or zero bytes give NULL; dirty blocks (same-size reuse, free-list links, split, coalesced, below a lowered `top`, 86 sizes in a loop) come back zero |
| `test_threads` | E1, E30, E31, E32, E33 | 8 threads racing the first call get 8 distinct, contiguous blocks (one region); 8 × 2000 random malloc/free/realloc with byte patterns and `my_heap_check()` after every operation and after the join; allocate in one thread, free in another |
| `test_corrupt` | E35, E13, E20 | The only test that corrupts the heap on purpose: 11 corruptions, each reported with the expected code, then repaired and checked clean; `my_heap_dump` output format |

`test_free`, `test_bad_free`, `test_split`, `test_coalesce`, `test_realloc`, `test_calloc` and `test_corrupt` run each scenario in a forked child, so every scenario starts with an empty heap.
`test_corrupt` prints one `my_heap_check:` line per corruption to stderr; those lines are expected.

### Thread stress test and TSan
`test_threads` runs three scenarios, each in a fresh forked child. `init` (20 rounds): 8 threads wait at a barrier, then make their first `my_malloc(16)` together; the
8 blocks must be distinct and exactly 7 × 32 bytes apart, which fails if the region were mapped twice. `stress`: 8 threads, 64 slots each, 2000 random operations each
(malloc, free or realloc, sizes 1 to 4000, a per-thread xorshift generator), a byte pattern per block checked before every free and after every realloc, and
`my_heap_check()` after every operation, then once more after the join; finally the whole region (256 MiB - 32) must fit in one block again. `cross_thread_free`:
one thread allocates 200 patterned blocks, a second thread checks and frees them.
`make tsan` builds the same tests with `-fsanitize=thread`; it reports a data race when two threads touch the same address without ordering. It checks the locking,
not the heap layout: the heap checker and the byte patterns are what check the blocks.

### What the sanitizers can and cannot see
ASan and Valgrind track the system `malloc`. This allocator hands out pieces of one `mmap` region, so they treat all 256 MiB as one valid area. They do NOT report
an overflow from one of our blocks into the next, a use-after-free of a `my_free`d block, or a read of free-list links: every such access lands on "valid" memory.
UBSan still checks our C code (misaligned access, bad shifts, signed overflow) and TSan still checks the locking. The heap checker is what checks the block layout.

| **Tool** | **Target** | **Sees inside the region?** |
|---|---|---|
| ASan + UBSan | `make asan` | ASan: no. UBSan: yes, for undefined behaviour in the C code |
| TSan | `make tsan` | Yes, for data races (it instruments every access) |
| Valgrind memcheck | `make valgrind` | No |
| `my_heap_check()` | every test | Yes: headers, footers, free list (`test_corrupt`) |

- ✅ All 14 tests pass under each tool, no reports (`make test`, `make asan`, `make tsan`, `make valgrind`, each exit 0)
- ✅ Blind spot shown once with a throwaway program, then deleted: `a = my_malloc(24); b = my_malloc(24); memset(a, 'X', 48);` overwrites `a`'s footer and `b`'s header.
  ASan printed nothing, Valgrind printed `ERROR SUMMARY: 0 errors from 0 contexts`, and `my_heap_check()` returned 5 (`footer differs from header at +8`).
  The same overflow on a glibc `malloc(24)` block: ASan reported `heap-buffer-overflow`, Valgrind reported `Invalid write of size 8`.
- ⚠️ A green `make asan` or `make valgrind` says nothing about corruption inside the region
- 🚧 ASan poisoning of free blocks (would let ASan see use-after-free inside the region)

## 📈 Benchmarks and Results
### my_malloc vs glibc (from `bench/results.md`)
- ✅ `make bench` builds it; `./build/bench` ran and exited 0. Machine: 11th Gen Intel Core i5-11300H, 8 CPUs from `nproc`, Linux 6.18.33.2-microsoft-standard-WSL2 (a virtual machine), gcc 13.3.0 `-O2`, glibc 2.39.
- Same seed and operation sequence for both allocators, 500000 operations per thread, median of 5 runs after one warm-up run. Mops/s = million malloc-or-free calls per second, all threads together.

| Threads | glibc Mops/s | my_malloc Mops/s | my_malloc / glibc |
|---|---|---|---|
| 1 | 39.19 | 27.85 | 0.71 |
| 2 | 73.66 | 13.62 | 0.18 |
| 4 | 92.63 | 9.68 | 0.10 |
| 8 | 206.93 | 4.49 | 0.02 |

- Measured: `my_malloc` throughput fell at every step from 1 to 8 threads. glibc throughput rose at every step.
- Not measured: why. The global mutex is the expected cause, but no lock-wait or `perf` counters were taken.
- glibc's run-to-run range is wide (107.75 to 299.57 Mops/s at 8 threads). One machine, one workload, one execution. Details and ranges: `bench/results.md`.

Three runs on Google Colab Tesla T4 GPUs (driver 580.82.07, CUDA 13.0, Intel Xeon 2.00GHz, `make cuda`), median of 11 timed copies after 1 warm-up. Each cell shows the lowest and highest of the three runs. Full per-run tables and machine details: `cuda/results.md`.

| Size (MiB) | Host memory | H2D GB/s (min to max) | D2H GB/s (min to max) |
|---|---|---|---|
| 1 | malloc | 3.33 to 3.66 | 2.94 to 3.34 |
| 1 | my_malloc | 3.43 to 3.69 | 2.92 to 3.23 |
| 1 | pinned | 10.59 to 10.91 | 11.30 to 11.76 |
| 64 | malloc | 4.27 to 4.72 | 4.09 to 4.39 |
| 64 | my_malloc | 4.49 to 4.75 | 4.26 to 4.37 |
| 64 | pinned | 12.18 to 12.32 | 13.10 to 13.13 |
| 256 | malloc | 4.54 to 4.71 | 4.32 to 4.39 |
| 256 | my_malloc | skipped (host allocation failed) | skipped |
| 256 | pinned | 12.33 to 12.35 | 13.14 to 13.15 |

- Measured: pinned was faster than both pageable kinds at every size in every run (at 256 MiB about 2.6x to 2.7x for H2D and 3.0x for D2H). `my_malloc` and `malloc` were in the same range, and which one was faster changed between runs.
- Not measured: why pageable is slower (the driver's staging copy is the expected cause), and whether `my_malloc` buffers can reach pinned speeds.
- Two of the three runs came from one notebook, so they are not independent. No standard deviation was computed.
- `my_malloc` at 256 MiB is skipped because the allocator region is exactly 256 MiB. The other sizes (2 to 128 MiB) are in `cuda/results.md`.

### CUDA to HIP (ROCm) equivalents
The experiment is about a hardware mechanism (DMA from page-locked memory), not a vendor API.

| CUDA | HIP (ROCm) |
|---|---|
| `cudaMalloc` | `hipMalloc` |
| `cudaMallocHost` / `cudaHostAlloc` (pinned) | `hipHostMalloc` |
| `cudaFreeHost` | `hipHostFree` |
| `cudaHostRegister` | `hipHostRegister` |
| `cudaMemcpy` / `cudaMemcpyAsync` | `hipMemcpy` / `hipMemcpyAsync` |
| `cudaEventRecord`, `cudaEventElapsedTime` | `hipEventRecord`, `hipEventElapsedTime` |
| `nvcc` | `hipcc` |

HIP path status: _not tested_.

## 🔄 CI
[`.github/workflows/ci.yml`](.github/workflows/ci.yml) runs on every push and pull request, one job on `ubuntu-24.04`:
```
checkout ─► apt-get install build-essential valgrind ─► make test ─► make asan ─► make tsan ─► make valgrind
```
The first failing step fails the job. No benchmarks and no CUDA in CI (no GPU).
- 🚧 Workflow added; the same four targets pass locally (Ubuntu 24.04, WSL2), but no GitHub Actions run has happened yet
- ⚠️ A green run does not prove the heap internals are correct: ASan and Valgrind cannot see inside the region; the heap checker in every test is the check

## 📁 Project Structure
Current layout. Files marked 🚧 do not exist yet.
```
thread-safe-malloc/
├── include/myalloc.h       all six API declarations
├── src/myalloc.c           my_malloc (with splitting), my_free (with coalescing), free list, my_realloc, my_calloc, my_heap_check, my_heap_dump
├── tests/test_smoke.c      links the API, my_malloc(0), my_free(NULL)
├── tests/test_align.c      alignment 1..4096, SIZE_MAX
├── tests/test_exhaust.c    region limit and ENOMEM
├── tests/test_blocks.c     block sizes and first-block position
├── tests/test_mmap_fail.c  mmap failure via RLIMIT_AS
├── tests/test_free.c       free list, LIFO reuse, first fit
├── tests/test_bad_free.c   double, foreign, misaligned and interior frees are ignored
├── tests/test_debug_free.c the same bad frees abort with -DMYALLOC_DEBUG
├── tests/test_split.c      split at remainder 32/48, no split at 16/0, two blocks from one
├── tests/test_coalesce.c   four merge cases, region start, absorb into top, six free orders, random run
├── tests/test_realloc.c    realloc NULL/0, shrink, grow in place, move, failure, last block
├── tests/test_calloc.c     calloc overflow, zero sizes, dirty-block reuse
├── tests/test_threads.c    8-thread init race, random stress with byte patterns, cross-thread free
├── tests/test_corrupt.c    deliberate corruption caught by my_heap_check; dump format
├── tests/check.h           CHECK, HEAP_OK and run_isolated test helpers
├── bench/bench.c           seeded multi-thread workload, my_malloc vs glibc
├── bench/results.md        measured table and curve explanation
├── cuda/pinned.cu          malloc / my_malloc / pinned copy timing (run three times on Colab T4s)
├── cuda/gpu_runtime.h      CUDA or HIP (-DUSE_HIP) mapping and the GPU_OK error macro
├── cuda/results.md         measured table from the Colab T4 run
├── Makefile                all, test, asan, tsan, valgrind, bench, cuda, clean
├── ARCHITECTURE.md  EDGE_CASES.md  DESIGN.md
└── .github/workflows/ci.yml  CI: test, asan, tsan, valgrind on ubuntu-24.04
```

## 🎯 Interview Talking Points
### 1. **Why `mmap` instead of `sbrk`?**
`sbrk` moves the program break that glibc's heap also uses, so two allocators interleave and fight over contiguity. A private `mmap` region is separate, so both allocators can
run in one process. The cost is a fixed region size. It does not make sanitizers see inside the region.

### 2. **Why 16-byte alignment?**
`malloc` must return memory suitable for any fundamental type; `alignof(max_align_t)` is 16 on x86-64, and SSE instructions such as `movaps` fault on unaligned addresses.
Block sizes are multiples of 16, so the low 4 bits of the stored size are free for flags.

### 3. **Why one global mutex?**
It is simple and cannot deadlock. The cost is that threads serialize. Real allocators use per-thread arenas, thread caches or size classes. In the benchmark, `my_malloc` throughput fell from 27.85 to 4.49 Mops/s going from 1 to 8 threads while glibc's rose (see Benchmarks and Results).

### 4. **Why write a heap checker when ASan and Valgrind exist?**
ASan and Valgrind see the whole `mmap` region as one valid allocation, so an overflow from one of our blocks into the next block's header looks like a legal write to them.
`my_heap_check()` knows the block layout: it walks every header and footer and the free list, and names the first rule that broke (`test_corrupt` proves each rule).
It never trusts a size before checking the block stays below `top`, so a corrupted header cannot make it read outside the heap or loop forever.

### 5. **How does the checker catch a cycle in the free list without extra memory?**
Every node's `prev` must equal the node visited just before it, and the head's `prev` must be NULL. If a `next` link points back to an earlier node, that node's `prev`
does not match the node we came from, so the walk stops with `LIST_LINKS`. A length limit (the number of free blocks found by the heap walk) is a second safety net.

## ⚠️ Limitations
- ⚠️ Fixed 256 MiB region; memory is never returned to the OS
- ⚠️ One global lock, so throughput does not scale with threads
- ⚠️ Not fork-safe: a `fork()` while another thread holds `heap_lock` leaves the child with a locked mutex (no `pthread_atfork` handler); the tests fork only before creating threads
- ⚠️ The stress test passing shows no failure in the interleavings that ran; it cannot prove the absence of races. TSan reports only races on paths that actually executed
- ⚠️ Not a drop-in replacement for `malloc` and not async-signal-safe
- ⚠️ Invalid-free detection is best effort
- ⚠️ A split leaves at most 16 bytes of waste inside an allocated block (remainder 16 is not split)
- ⚠️ ASan and Valgrind cannot see bugs inside the region
- ⚠️ `my_realloc` of the last block (next to `top`) always moves when it grows, even though the space after it is free
- ⚠️ `my_realloc(p, 0)` frees and returns NULL; standard `realloc` leaves this implementation-defined, so callers should not rely on it
- ⚠️ `my_realloc` on an invalid or already freed pointer returns NULL with `EINVAL` (best effort, like `my_free`)
- ⚠️ The CUDA experiment cannot test a 256 MiB `my_malloc` buffer: the region is exactly 256 MiB, so that cell is skipped
- ⚠️ CUDA results come from Colab T4 VMs only (three runs, two from one notebook); the HIP path was never run

## 🚀 Future Enhancements
| **ID** | **Scope** |
|---|---|
| S1 | ASan poisoning on free and malloc, so ASan sees use-after-free in the region |
| S2 | Per-thread arenas or size classes, benchmarked against the global-lock version |
| S3 | `cudaHostRegister` on the allocator region to reach pinned speeds |
| S4 | Run the HIP path on AMD hardware |

## 🗒️ Build Log
| **Step** | **What was added** | **Verified by** |
|---|---|---|
| 0 | Documents and plan only | n/a |
| 1 | Header with six declarations, stubs, Makefile targets, smoke test, DESIGN.md, LEARNING_LOG.md | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 2 | mmap region, alignment helpers, header/footer, bump `my_malloc`, size 0, overflow, exhaustion and mmap-failure handling | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 3 | `my_free`, doubly linked LIFO free list, first-fit reuse, best-effort invalid-free handling with `MYALLOC_DEBUG` abort | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 4 | `my_heap_check` (8 invariants, numbered codes), `my_heap_dump`, checks after every operation, dedicated corruption test | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 5 | Split a reused free block when the remainder is at least 32 bytes (`take_block`), `test_split` for E14 and E15 | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 6 | Boundary-tag coalescing (`coalesce`), absorption into `top`, region-start case, checker rule 9 `ADJACENT_FREE`, `test_coalesce` for E16 to E20 | `make test`, `make asan`, `make tsan`, `make valgrind` (all passed) |
| 7 | `my_realloc`: shrink with split, grow into a free next block, or move; failure keeps the old block; `test_realloc` for E21 to E26 | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 8 | `my_calloc`: overflow check by division, zero-size rule, always `memset`; `test_calloc` for E27 to E29 | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 9 | One global mutex, public functions lock once and call `*_unlocked` helpers, region init under the lock, locked heap checker and dump; `test_threads` for E1, E30 to E33 | `make test`, `make asan`, `make tsan`, `make valgrind` (see report) |
| 10 | Sanitizer targets confirmed passing, blind-spot section and one-off demo (E34), `.github/workflows/ci.yml` | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0); CI not run yet |
| 11 | `bench/bench.c`: same seeded workload on glibc and `my_malloc` at 1, 2, 4, 8 threads, median of 5 runs; `bench/results.md` | `make bench` builds it; `./build/bench` exit 0, output saved in `bench/results.md` |
| 12 | `cuda/pinned.cu`, `cuda/gpu_runtime.h` (CUDA, HIP not tested), `make cuda` target; no GPU run yet | syntax check with `g++ -fsyntax-only` against a fake header only; not built with `nvcc` |
| 12b | First `make cuda` run on a Colab Tesla T4; fixed `cudaMemcpyKind` compile error found by `nvcc`; `cuda/results.md` | `make cuda` on Colab built and printed the table with no error, output in `cuda/results.md` (HIP not tested) | 
| 12c | Two more `make cuda` runs on a Colab Tesla T4 with driver, `nvcc`, CPU and date recorded; `cuda/results.md` now holds three runs and the run-to-run range | `make cuda` and `./build/pinned` on Colab, output in `cuda/results.md` (HIP not tested) | 
| 12d | `my_malloc+register` row (`cudaHostRegister`) and break-it switches written; not built with `nvcc`, not run | syntax check with `g++ -fsyntax-only` against a fake header in four configurations; Colab run pending | 
| 12e | `my_malloc+register` measured on a Colab T4; break-it runs (no warm-up with 1 and with 11 copies, no `cudaEventSynchronize`) recorded in `cuda/results.md` | `make cuda` and `make cuda NVCC_EXTRA=...` on Colab, output in `cuda/results.md` (one run each; HIP not tested) |
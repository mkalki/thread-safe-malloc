# 🧠 Thread-Safe Memory Allocator

A small thread-safe `malloc` / `free` / `realloc` / `calloc` for Linux x86-64, written in C11, with a heap consistency checker, a glibc benchmark and a CUDA
experiment comparing pageable and pinned host memory. It exists to show how heap memory, alignment, locking and DMA transfers actually work.

**Status:** 🚧 Prompt 2 of 14 — `my_malloc` hands out 16-byte aligned blocks from a mmap region (`make test`); free, realloc, calloc and the heap checker are stubs, and there is no lock yet.
**Legend:** ✅ done and verified · 🚧 planned (prompt number shown) · ⚠️ known limitation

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
- 🚧 Prompt 2: return 16-byte aligned memory from a private `mmap` region
- 🚧 Prompts 3, 5, 6: reuse memory with an explicit free list, splitting and boundary-tag coalescing
- 🚧 Prompt 4: check the whole heap for corruption with a heap checker
- 🚧 Prompt 9: make every function safe to call from many threads
- 🚧 Prompts 10, 11: verify with sanitizers and compare against glibc
- 🚧 Prompt 12: measure how pageable and pinned memory change GPU transfer speed

## 🏗️ Architecture
One region of 256 MiB is reserved with `mmap` on the first `my_malloc` call. Details in [ARCHITECTURE.md](ARCHITECTURE.md).

```
┌────────────── one mmap region (256 MiB, pages committed on first touch) ─────────────┐
│ 8B pad │ block │ block │ block │ block │ ...                  top ──► unused space   │
└──────────────────────────────────────────────────────────────────────────────────────┘
        ▲ first payload = region start + 16, always a multiple of 16
```

```
allocated: [header 8B][ payload ................ ][footer 8B]
free:      [header 8B][next 8B][prev 8B][ unused ][footer 8B]   (🚧 Prompt 3)
header/footer = block size | allocated bit      minimum block = 32 bytes
```

Real blocks after six `my_malloc` calls, printed by `tests/test_blocks.c` (`make test`). It reads the header words directly, because `my_heap_dump` comes in Prompt 4.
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
- 🚧 Prompt 3: reuse after free; until then freed memory is never reused

### 2. **Free and Free List**
- 🚧 Prompt 3: `my_free` with a doubly linked LIFO free list and first-fit reuse
- 🚧 Prompt 3: best-effort detection of invalid and double frees

### 3. **Splitting and Coalescing**
- 🚧 Prompt 5: split a block when the remainder is at least 32 bytes
- 🚧 Prompt 6: merge with previous and next free blocks using boundary tags, absorb into `top`

### 4. **Realloc and Calloc**
- 🚧 Prompt 7: `my_realloc` (shrink, grow in place, or move)
- 🚧 Prompt 8: `my_calloc` with multiplication overflow check

### 5. **Thread Safety**
- 🚧 Prompt 9: one global mutex, internal `*_unlocked` helpers, thread-safe initialization

### 6. **Debugging Tools**
- 🚧 Prompt 4: `my_heap_check()` and `my_heap_dump()`

### 7. **Verification**
- 🚧 Prompt 10: UBSan, TSan, ASan and Valgrind targets, plus CI

### 8. **Benchmark**
- 🚧 Prompt 11: same seeded workload on `my_malloc` and glibc at 1, 2, 4, 8 threads

### 9. **CUDA Experiment**
- 🚧 Prompt 12: pageable vs pinned host-to-device and device-to-host bandwidth

## 🔧 System Design
Flow diagrams are added as each feature is built and verified.

### malloc (Prompt 2: bump allocation only)
```
my_malloc(size)
 ├─ size == 0 ? ───────────────────────────── yes ─► return NULL
 ├─ size > region size ? ──────────────────── yes ─► errno = ENOMEM, return NULL
 │     (checked first, so size + 16 + 15 cannot overflow)
 ├─ bsize = max(32, round_up_16(size + 16))
 ├─ pthread_once: mmap the region, top = start + 8
 ├─ mmap failed ? ─────────────────────────── yes ─► errno = ENOMEM, return NULL
 ├─ bsize > end - top ? ───────────────────── yes ─► errno = ENOMEM, return NULL
 ├─ write header and footer = bsize | 1
 ├─ top += bsize
 └─ return header + 8
```
🚧 No lock yet (Prompt 9) and no free-list search yet (Prompt 3).

| Flow | Added in |
|---|---|
| malloc: lock, init, first fit, split or extend `top`, mark, unlock | Prompt 2 (bump only, above); first fit in Prompt 3, split in Prompt 5, lock in Prompt 9 |
| free: lock, validate, mark free, coalesce, push or absorb into `top`, unlock | Prompts 3, 6 |
| Four coalescing cases (none, previous, next, both) | Prompt 6 |
| realloc: shrink, absorb next, or allocate-copy-free | Prompt 7 |
| Locking: public function locks once, calls `*_unlocked` helpers | Prompt 9 |

## 🚀 Getting Started
### Prerequisites
- gcc, make, valgrind
- `nvcc` and an NVIDIA GPU (for example Google Colab) only for the CUDA experiment

### Clone the Repository
```
git clone https://github.com/<your-username>/thread-safe-malloc.git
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
make bench      # benchmark, built with -O2 (placeholder until Prompt 11)
make cuda       # needs nvcc; prints "nvcc not found" and fails without it
make clean
```
- ✅ `make test` builds and passes the smoke test (`tests/test_smoke.c`)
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
🚧 Examples with real output are added from Prompt 2 onward.

## 🧪 Testing
Each `tests/test_*.c` is its own program. Every test calls `my_heap_check()` after every operation. ⚠️ The checker is a stub that always passes until Prompt 4.

| **Test** | **Edge cases** | **What it checks** |
|---|---|---|
| `test_smoke` | E4, E9 | The API links; `my_malloc(0)` is NULL; `my_free(NULL)` is safe |
| `test_align` | E3, E4, E6 | Sizes 1 to 4096 are 16-byte aligned and do not overlap; `SIZE_MAX`, `SIZE_MAX - 1`, `- 15`, `- 16`, `- 31`, `SIZE_MAX / 2 + 1` give NULL and `ENOMEM` |
| `test_blocks` | E7, E8 | Header and footer hold the expected block size and allocated bit; the first payload is region start + 16 |
| `test_exhaust` | E3, E5 (first half) | The whole region and one byte over the largest payload fail; the largest payload (region - 32) fits; then `my_malloc(1)` fails |
| `test_mmap_fail` | E2 | A child process caps its address space with `RLIMIT_AS`, so the 256 MiB `mmap` fails; two calls return NULL and `ENOMEM` |

🚧 Planned: a free-and-reuse test (Prompt 3), an 8-thread stress test with byte patterns (Prompt 9) and a dedicated corruption test (Prompt 4).

### What the sanitizers can and cannot see
ASan and Valgrind track the system `malloc`. This allocator hands out pieces of one `mmap` region, so they treat the whole region as valid and will NOT report
overflows or use-after-free inside it. The heap checker and ThreadSanitizer are the real correctness tools. 🚧 Demonstrated in Prompt 10.

## 📈 Benchmarks and Results
_No measurements yet._ Results appear here only from `bench/results.md` and `cuda/results.md`, with machine, tool versions and commands.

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
🚧 Prompt 10: GitHub Actions on `ubuntu-24.04` runs `make test`, `make asan`, `make tsan`, `make valgrind`. No benchmarks and no CUDA in CI.

## 📁 Project Structure
Current layout. Files marked 🚧 do not exist yet.
```
thread-safe-malloc/
├── include/myalloc.h       all six API declarations
├── src/myalloc.c           my_malloc (bump from top); the other five are stubs
├── tests/test_smoke.c      links the API, my_malloc(0), my_free(NULL)
├── tests/test_align.c      alignment 1..4096, SIZE_MAX (Prompt 2)
├── tests/test_exhaust.c    region limit and ENOMEM (Prompt 2)
├── tests/test_blocks.c     block sizes and first-block position (Prompt 2)
├── tests/test_mmap_fail.c  mmap failure via RLIMIT_AS (Prompt 2)
├── tests/check.h           CHECK and HEAP_OK test macros
├── bench/bench.c           placeholder; 🚧 results.md in Prompt 11
├── cuda/pinned.cu          placeholder; 🚧 gpu_runtime.h, results.md in Prompt 12
├── Makefile                all, test, asan, tsan, valgrind, bench, cuda, clean
├── ARCHITECTURE.md  PRD.md  EDGE_CASES.md  DESIGN.md  LEARNING_LOG.md  INTERVIEW_QA.md
└── 🚧 .github/workflows/ci.yml   Prompt 10
```

## 🎯 Interview Talking Points
### 1. **Why `mmap` instead of `sbrk`?**
`sbrk` moves the program break that glibc's heap also uses, so two allocators interleave and fight over contiguity. A private `mmap` region is separate, so both allocators can
run in one process. The cost is a fixed region size. It does not make sanitizers see inside the region.

### 2. **Why 16-byte alignment?**
`malloc` must return memory suitable for any fundamental type; `alignof(max_align_t)` is 16 on x86-64, and SSE instructions such as `movaps` fault on unaligned addresses.
Block sizes are multiples of 16, so the low 4 bits of the stored size are free for flags.

### 3. **Why one global mutex?**
It is simple and cannot deadlock. The cost is that threads serialize. Real allocators use per-thread arenas, thread caches or size classes. 🚧 Prompt 11 measures the effect.

More questions with answers: [INTERVIEW_QA.md](INTERVIEW_QA.md).

## ⚠️ Limitations
- ⚠️ Fixed 256 MiB region; memory is never returned to the OS
- ⚠️ One global lock, so throughput does not scale with threads
- ⚠️ Not a drop-in replacement for `malloc` and not async-signal-safe
- ⚠️ Invalid-free detection is best effort
- ⚠️ ASan and Valgrind cannot see bugs inside the region

## 🚀 Future Enhancements
| **ID** | **Scope** |
|---|---|
| S1 | ASan poisoning on free and malloc, so ASan sees use-after-free in the region |
| S2 | Per-thread arenas or size classes, benchmarked against the global-lock version |
| S3 | `cudaHostRegister` on the allocator region to reach pinned speeds |
| S4 | Run the HIP path on AMD hardware |

## 🗒️ Build Log
| **Prompt** | **What was added** | **Verified by** |
|---|---|---|
| 0 | Documents and plan only | n/a |
| 1 | Header with six declarations, stubs, Makefile targets, smoke test, DESIGN.md, LEARNING_LOG.md | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
| 2 | mmap region, alignment helpers, header/footer, bump `my_malloc`, size 0, overflow, exhaustion and mmap-failure handling | `make test`, `make asan`, `make tsan`, `make valgrind` (all exit 0) |
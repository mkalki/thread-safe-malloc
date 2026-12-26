# Thread-Safe Memory Allocator

> A first-fit, boundary-tag `malloc`/`free`/`realloc`/`calloc` in C11 for Linux x86-64. It serves 16-byte aligned blocks from one private `mmap` region under one global mutex, and checks the whole heap after every test operation. A CUDA experiment and an OpenCL version of it measure how pageable and pinned host memory change PCIe copy bandwidth. The main goal is correctness and explainability; speed is not a goal.

[![CI](https://github.com/mkalki/thread-safe-malloc/actions/workflows/ci.yml/badge.svg)](https://github.com/mkalki/thread-safe-malloc/actions/workflows/ci.yml)
[![Language](https://img.shields.io/badge/language-C11-blue)](https://en.cppreference.com/w/c/11)
[![Platform](https://img.shields.io/badge/platform-Linux%20x86--64-lightgrey)]()
[![License](https://img.shields.io/badge/license-MIT-green)](LICENSE)

**Headline results** (all measured; details and limits in [section 3](#3-benchmarks--profiling)):
* **One lock does not scale:** at 8 threads `my_malloc` does 4.49 million operations per second against glibc's 206.93 (0.02x). At 1 thread it is 0.71x glibc. An instruction profile puts 39.8% of `my_malloc`'s instructions in the uncontended `pthread_mutex_lock`/`unlock` pair, against 4.2% in the free-list search.
* **Threads sleep on that lock:** at 8 threads `my_malloc` made 119358 `futex` system calls against glibc's 70 (`strace -f -c`), 99.89% of its system call time.
* **Pinned host memory is about 2.6x faster than pageable:** on one Tesla T4, a 256 MiB host-to-device copy ran at 12.36 GB/s from pinned memory against 4.70 GB/s from `malloc` with CUDA, and 12.35 vs 4.74 GB/s with OpenCL (wall time).

<p>
<img src="docs/throughput.png" alt="Throughput vs threads, glibc and my_malloc" width="49%">
<img src="docs/opencl_vs_cuda.png" alt="CUDA vs OpenCL transfer bandwidth on one Tesla T4" width="49%">
</p>

---

## 1. Overview & Motivation
The project shows how a heap works inside: alignment, block headers, a free list, splitting, coalescing and locking. Every function is short enough to explain without notes.
The design is deliberately simple. It uses one region, one list and one lock, so each part can be reasoned about and tested. Speed is not the aim.

* **Target Environment:** Linux x86-64, C11, gcc 13.3.0, glibc 2.39, tested on Ubuntu 24.04 under WSL2. The CUDA experiment ran on Google Colab Tesla T4 GPUs (driver 580.82.07, CUDA 13.0). The OpenCL version ran on a Colab T4 in the same session as one CUDA run (NVIDIA OpenCL 3.0 platform, 1.2 API), and earlier on a GTX 1650 laptop under Windows.
* **Core Capabilities:**
  * 16-byte aligned allocations from one lazily committed 256 MiB `mmap` region, separate from glibc's heap.
  * Requests too big for the region (more than `MYALLOC_MAX_REGION_REQUEST`, region - 32 bytes) get their own `mmap` and are `munmap`ed on free, as glibc does for large requests.
  * An explicit, doubly linked LIFO free list with first fit. A block is split when the remainder is at least 32 bytes.
  * O(1) coalescing with both neighbours through boundary tags. A free block that ends at `top` is absorbed into `top`.
  * `my_realloc` shrinks in place, grows into a free next block or (for the last block) into unused space at `top`, or moves. `my_calloc` checks for overflow and always zeroes, after releasing the lock.
  * One global `pthread_mutex_t`. Each public function locks once and calls an `*_unlocked` helper.
  * `pthread_atfork` handlers, registered at load, so a `fork()` while another thread is inside the allocator does not leave the child with a locked mutex.
  * `my_heap_check()` checks 11 numbered invariants. `my_heap_dump()` prints every block, the free list and any mapped blocks.
  * A CUDA program compares host-to-device and device-to-host bandwidth from `malloc`, `my_malloc`, `my_malloc` + `cudaHostRegister`, and pinned memory.
  * An OpenCL 1.2 program measures the same kinds, with `CL_MEM_ALLOC_HOST_PTR` for pinned and `CL_MEM_USE_HOST_PTR` for the registered case. It was compared with the CUDA program on the same T4.

Design details: [ARCHITECTURE.md](ARCHITECTURE.md). Decisions and rejected alternatives: [DESIGN.md](DESIGN.md).

---

## 2. Architecture & Design Decisions

### System Pipeline / Control Flow
```text
+---------------------+      +------------------------------+      +----------------------+
| Public API          | ---> | *_unlocked helpers           | ---> | One mmap region      |
| my_malloc, my_free, |      | find_fit, take_block (split) |      | 256 MiB, PROT_RW,    |
| my_realloc,         |      | coalesce, list_push/remove   |      | MAP_PRIVATE|ANON,    |
| my_calloc, checker  |      | trim_block, realloc_move     |      | mapped on first call |
+---------------------+      +------------------------------+      +----------------------+
   lock(heap_lock) once          never lock                        top -> unused space
```
`my_realloc` takes the lock once and calls `malloc_unlocked` and `free_unlocked`. It never calls `my_malloc`, which would deadlock on the non-recursive mutex.

### Memory Layout / Data Structures
```text
Region (base is page aligned):
 +0     +8                                          top                 end
 +------+-------+-------+-------+-----  ...  ------+--------------------+
 | pad  | block | block | block |                  |  unused (untouched)|
 +------+-------+-------+-------+-----  ...  ------+--------------------+
        ^ first header at base + 8, so first payload = base + 16

Allocated block (64-bit):
 0          8                                     size-8      size
 +----------+--------------------------------------+-----------+
 | header   |            user payload              |  footer   |
 | size|1   |                                      |  size|1   |
 +----------+--------------------------------------+-----------+
            ^ returned pointer = header + 8 (16-byte aligned)

Free block:
 +----------+----------+----------+----- ... -----+-----------+
 | size|0   | next 8B  | prev 8B  |    unused     |  size|0   |
 +----------+----------+----------+----- ... -----+-----------+
```
* Block size = `max(32, round_up_16(request + 16))`. Sizes are multiples of 16, so bit 0 stores the allocated flag.
* Payload to header: `hdr = ptr - 8`. Next block: `hdr + size`. Previous footer: `hdr - 8`, which holds the previous block's size.

Real `my_heap_dump(stdout)` output from `tests/test_coalesce.c` (offsets from the region start). Freeing `c` at +136 merges both free neighbours:
```text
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

### Key Trade-offs
* **Concurrency vs. simplicity:** one global mutex. It cannot deadlock and is easy to verify. The cost is that threads serialize, and the benchmark shows `my_malloc` throughput falling as threads are added. Per-thread arenas (ptmalloc), thread caches (tcmalloc) and size classes (jemalloc) were rejected for now.
* **`mmap` vs. `sbrk`:** a private region does not share the program break with glibc, so both allocators run in one process (the benchmark relies on this). The cost is a fixed 256 MiB size that is never returned to the OS.
* **Large requests: own mapping only when the region can never hold them:** a request above region - 32 bytes is `mmap`ed directly. glibc uses a size threshold (128 KiB by default); this project rejected a threshold, so every request the region can hold still exercises the region code and its tests. A request that would fit but finds the region full still fails with `ENOMEM`, so behaviour does not depend on fragmentation. Free looks a pointer outside the region up in the list of live mappings (O(number of mappings)), so it never reads memory that might not be mapped.
* **LIFO vs. address-ordered free list:** a LIFO push is O(1). An address-ordered list fragments less but needs an O(n) insert.
* **Split threshold 32 bytes:** a smaller remainder cannot hold a header, two links and a footer. A remainder of 16 stays in the block as internal waste.
* **Latency:** pages are committed on first touch (one `mmap`, no further syscalls). There is no batching or prefetching.

---

## 3. Benchmarks & Profiling
Numbers are copied from [bench/results.md](bench/results.md), [cuda/results.md](cuda/results.md) and [docs/opencl_vs_cuda.md](docs/opencl_vs_cuda.md). Nothing else was measured.

### my_malloc vs glibc malloc (`make bench`)
* **Testbed:** 11th Gen Intel Core i5-11300H @ 3.10GHz, 8 CPUs from `nproc`, Linux 6.18.33.2-microsoft-standard-WSL2 (a virtual machine), gcc 13.3.0 `-O2`, glibc 2.39. Cache sizes and RAM were not recorded.
* **Tools Used:** `clock_gettime(CLOCK_MONOTONIC)` for throughput, a separate lock-wait counter build (`make bench-lockstat`) for `my_malloc`'s mutex, `strace -f -c` for system call counts (`make bench-strace`), one `perf stat` run (user-space events only, perf 6.8 binary on the 6.18 WSL2 kernel), and `valgrind --tool=callgrind` instruction counts at 1 thread (`make bench-callgrind`).
* **Workload:** seed 12345, a per-thread xorshift64* generator, 500000 malloc-or-free operations per thread, sizes 16 to 2048 B, at most 16 MiB live. One warm-up run, then the median of 5 runs. Mops/s is million calls per second over all threads.

| Workload / Benchmark | Baseline (glibc malloc, `-O2`) | This Project (my_malloc) | Delta (my_malloc / glibc) |
| :--- | :--- | :--- | :--- |
| 1 thread | 39.19 Mops/s | 27.85 Mops/s | 0.71x |
| 2 threads | 73.66 Mops/s | 13.62 Mops/s | 0.18x |
| 4 threads | 92.63 Mops/s | 9.68 Mops/s | 0.10x |
| 8 threads | 206.93 Mops/s | 4.49 Mops/s | 0.02x |

* Measured: `my_malloc` got slower each time threads were added, and glibc got faster.
* Lock-wait counter (separate instrumented build, one run): 0 contended lock calls at 1 thread. At 2, 4 and 8 threads, 15.7%, 15.7% and 20.1% of calls found the lock held, and threads spent at least 39%, 51% and 62% of their time waiting for it. Waiting explains part of the slowdown, not all of it; the rest was not measured. Details: [bench/results.md](bench/results.md).
* **Why 0.71x at 1 thread, with no contention** (callgrind, instructions, one profile per allocator): the free-list search is not the cause. The two `find_fit` loop lines ran 19.9 M instructions, 4.2% of the allocator's 467.8 M and about 13 per `my_malloc` call. The uncontended `pthread_mutex_lock` and `unlock` ran 186.2 M instructions (39.8%), 36 and 26 per call, plus 12.0 M in their call stubs. Together that is more than the whole gap to glibc (192.2 M). Without the lock, `myalloc.c` ran 269.4 M instructions, fewer than glibc's malloc code (275.4 M). Instructions are not time: the lock's atomic operation and cache misses cost cycles that callgrind does not count, and the instruction ratio (1.70) is not the time ratio (1.41). The throughput table was measured before the large-request change, which added 14 instructions to each `my_free`. Details: [bench/results.md](bench/results.md).
* strace (counts only, one run each): both allocators made 18 futex calls at 1 thread. At 2, 4 and 8 threads glibc made 28, 43 and 70, and `my_malloc` made 11161, 50969 and 119358, which is 99% or more of its system call time.
* perf stat (one run, `my_malloc` at 8 threads, no baseline): 4.8 CPUs busy on average, and 75% of CPU time (16.62 of 22.06 s) was kernel time.
* The spread between glibc runs is wide (107.75 to 299.57 Mops/s at 8 threads). These results come from one machine, one workload and one execution.

### Pageable vs pinned host memory (`make cuda`)
* **Testbed:** Google Colab Tesla T4 (15360 MiB), driver 580.82.07, CUDA runtime 13.0, `nvcc` V13.0.88, host Intel Xeon @ 2.00GHz.
* **Tools Used:** CUDA events with `cudaEventSynchronize`. Each cell is 1 warm-up copy, then the median of 11 timed copies. 1 GB = 1e9 bytes.
* Each cell is the lowest and highest value over three runs (A, B, C). Runs B and C came from one notebook, so they are not independent.

| Size | Host memory | H2D GB/s | D2H GB/s |
| :--- | :--- | :--- | :--- |
| 1 MiB | malloc | 3.33 to 3.66 | 2.94 to 3.34 |
| 1 MiB | my_malloc | 3.43 to 3.69 | 2.92 to 3.23 |
| 1 MiB | pinned (`cudaMallocHost`) | 10.59 to 10.91 | 11.30 to 11.76 |
| 64 MiB | malloc | 4.27 to 4.72 | 4.09 to 4.39 |
| 64 MiB | my_malloc | 4.49 to 4.75 | 4.26 to 4.37 |
| 64 MiB | pinned | 12.18 to 12.32 | 13.10 to 13.13 |
| 256 MiB | malloc | 4.54 to 4.71 | 4.32 to 4.39 |
| 256 MiB | my_malloc | skipped (region is exactly 256 MiB; measured before large requests got their own `mmap`) | skipped |
| 256 MiB | pinned | 12.33 to 12.35 | 13.14 to 13.15 |

* Pinned memory was faster than both pageable kinds at every size in every run. At 256 MiB it was about 2.6x to 2.7x faster for H2D and 3.0x faster for D2H. `my_malloc` and `malloc` were in the same range.
* **`cudaHostRegister` stretch (runs D and E):** each `my_malloc` buffer was registered on its own, not the whole region. Registered buffers reached 73% to 93% of pinned H2D and 73% to 95% of pinned D2H. At 128 MiB, H2D was 11.38 GB/s registered vs 4.67 GB/s plain `my_malloc` (run D). They did not fully reach pinned speed, and the reason was not measured. A later Colab session (the OpenCL comparison below, same driver and CUDA version) measured 97.2% to 101.5%. The cause of the difference between sessions is not known.
* Not measured: why pageable memory is slower. The driver's staging copy is the expected cause.

### CUDA to HIP (ROCm) mapping
Every runtime call goes through [cuda/gpu_runtime.h](cuda/gpu_runtime.h). Building with `-DUSE_HIP` selects the HIP names.

| CUDA | HIP (ROCm) |
| :--- | :--- |
| `cudaMalloc` / `cudaFree` | `hipMalloc` / `hipFree` |
| `cudaMallocHost` / `cudaFreeHost` | `hipHostMalloc(p, n, hipHostMallocDefault)` / `hipHostFree` |
| `cudaHostRegister` / `cudaHostUnregister` | `hipHostRegister(p, n, hipHostRegisterDefault)` / `hipHostUnregister` |
| `cudaMemcpy` | `hipMemcpy` |
| `cudaEventCreate`, `cudaEventRecord`, `cudaEventSynchronize`, `cudaEventElapsedTime` | `hipEventCreate`, `hipEventRecord`, `hipEventSynchronize`, `hipEventElapsedTime` |
| `cudaGetDeviceCount`, `cudaGetDeviceProperties`, `cudaMemGetInfo` | `hipGetDeviceCount`, `hipGetDeviceProperties`, `hipMemGetInfo` |
| `nvcc` | `hipcc` |

**HIP status: not tested.** The HIP path has never been compiled or run on AMD hardware.

### OpenCL vs CUDA on the same GPU (`make cuda`, then `make opencl`)
* **Testbed:** one Google Colab session, Tesla T4, driver 580.82.07, CUDA 13.0, OpenCL platform "OpenCL 3.0 CUDA 13.0.84" (the code uses the 1.2 API), commit `7fddc76`. Each program ran once.
* **Method:** the same in both programs: sizes 1 to 256 MiB, 1 warm-up copy, median of 11. OpenCL is timed two ways, with `clGetEventProfilingInfo` and with wall time around the blocking call. OpenCL pinned is `CL_MEM_ALLOC_HOST_PTR`, and the registered case is `CL_MEM_USE_HOST_PTR` on a `my_malloc` block.

| Size | Host memory | CUDA H2D | OpenCL H2D (profiling / wall) | CUDA D2H | OpenCL D2H (profiling / wall) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| 1 MiB | malloc | 3.62 | 11.79 / 3.27 | 3.45 | 13.00 / 3.27 |
| 1 MiB | pinned | 10.90 | 12.03 / 10.29 | 11.66 | 13.00 / 11.19 |
| 256 MiB | malloc | 4.70 | 4.76 / 4.74 | 4.44 | 4.46 / 4.43 |
| 256 MiB | pinned | 12.36 | 12.36 / 12.35 | 13.15 | 13.15 / 13.13 |

* Pinned memory gave the same bandwidth through both APIs at 128 and 256 MiB, within 0.03 GB/s.
* For pageable memory, OpenCL profiling time is not comparable to CUDA events. At 1 MiB it reads 11.79 GB/s while wall time reads 3.27. OpenCL wall time is within 0.43 GB/s of CUDA events for `malloc` at every size. The likely reason is that the event interval leaves out the driver's host-side staging copy; this is inferred, not measured.
* `my_malloc` + `CL_MEM_USE_HOST_PTR` reached 97.9% to 99.7% of OpenCL pinned. In the same session, `my_malloc` + `cudaHostRegister` reached 97.2% to 101.5% of CUDA pinned.
* Full table, environment, and why the APIs are not one-to-one: [docs/opencl_vs_cuda.md](docs/opencl_vs_cuda.md). An earlier OpenCL run on a GTX 1650 laptop (PCIe x4, `my_malloc` stand-in) is kept there for reference only. No HIP version was written: `hipcc` and an AMD GPU were not available.

---

## 4. Build & Prerequisites

### Dependencies
* gcc with C11 support (tested with gcc 13.3.0) and GNU Make
* glibc with pthreads (tested with 2.39)
* Valgrind for `make valgrind` and `make bench-callgrind` (tested with 3.22.0)
* CUDA toolkit (`nvcc`) and an NVIDIA GPU, only for `make cuda`
* `opencl-headers`, `ocl-icd-opencl-dev` and a vendor OpenCL runtime (NVIDIA: the driver's `libnvidia-opencl`, listed in `/etc/OpenCL/vendors/`), only for `make opencl`. `clinfo -l` should list the GPU. `make opencl-build` needs only the headers and the ICD loader.
* python3 with matplotlib, only for `make plot`

### Compilation
```bash
git clone https://github.com/mkalki/thread-safe-malloc.git
cd thread-safe-malloc
make            # builds build/myalloc.o
```
Flags: `-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread`. Tests use `-g -O0`, and the benchmark, CUDA and OpenCL builds use `-O2`. On Windows, run these commands inside WSL. `make cuda` and `make opencl` need a Linux machine with an NVIDIA GPU (the measured runs used Google Colab). NVIDIA's WSL driver ships no OpenCL runtime, so `make opencl` cannot run under WSL.

---

## 5. Usage
Link `src/myalloc.c` into your program and include `include/myalloc.h`. This is not a drop-in replacement: there is no `LD_PRELOAD` build.
```c
#include "myalloc.h"

char *a = my_malloc(40);            /* 64-byte block, 16-byte aligned */
a = my_realloc(a, 100);             /* grows in place or moves */
int *z = my_calloc(10, sizeof *z);  /* zeroed; NULL + ENOMEM on overflow */
my_free(a);
my_free(z);
if (my_heap_check() != MYALLOC_HEAP_OK)  /* 0 = consistent */
    my_heap_dump(stderr);                 /* one line per block + free list */
```
Rules: `my_malloc(0)` returns NULL. `my_realloc(p, 0)` frees and returns NULL (our choice). Invalid frees are ignored, or abort when built with `-DMYALLOC_DEBUG`. A request larger than `MYALLOC_MAX_REGION_REQUEST` (256 MiB - 32 bytes) gets its own `mmap`; one that fits the region but finds it full returns NULL with `ENOMEM`.

```bash
make bench                                  # my_malloc vs glibc at 1, 2, 4, 8 threads (takes a few minutes)
./build/bench my_malloc 8                   # one allocator, one thread count (for strace / perf)
make bench-lockstat                         # instrumented build: lock calls, contention, wait time
make bench-callgrind                        # instruction profile of each allocator at 1 thread (valgrind)
python3 bench/plot_throughput.py bench/results.md docs/throughput.png   # redraw the throughput chart
make cuda                                   # needs nvcc and an NVIDIA GPU
make cuda NVCC_EXTRA=-DBREAK_NO_WARMUP      # break-it build, prints a BROKEN BUILD banner
make opencl-build                           # OpenCL build only (what CI runs)
make opencl                                 # build and run; table on stdout, CSV in build/opencl.csv
./build/bandwidth out.csv                   # run again, CSV to another file
make plot                                   # plot the committed Colab T4 results into docs/opencl_vs_cuda.png

# Compare a new session: save the CUDA output, then plot it against the OpenCL CSV
mkdir -p build && make cuda | tee build/cuda.txt
make opencl
make plot CUDA_SRC=build/cuda.txt OPENCL_CSV=build/opencl.csv PLOT_OUT=build/plot.png
```
In gdb: `call my_heap_dump(stderr)`.

---

## 6. Testing & Verification
```bash
make test       # 16 test programs, -g -O0
make asan       # -fsanitize=address,undefined
make tsan       # -fsanitize=thread (runs with ASLR off, see Makefile)
make valgrind   # valgrind --error-exitcode=1 --leak-check=full
```
Every test calls `my_heap_check()` after every allocator operation. `test_free`, `test_bad_free`, `test_split`, `test_coalesce`, `test_realloc`, `test_calloc`, `test_large` and `test_corrupt` run each scenario in a forked child, so each scenario starts with an empty heap.

| Test | Edge cases | What it checks |
| :--- | :--- | :--- |
| `test_smoke` | E4, E9 | The API links, `my_malloc(0)` returns NULL, and `my_free(NULL)` is safe |
| `test_align` | E3, E4, E6 | Sizes 1 to 4096 are aligned, and `SIZE_MAX` and nearby sizes give NULL with `ENOMEM` |
| `test_blocks` | E7, E8 | Block sizes for 15, 16, 17, 31, 32, 33, and the first payload at region + 16 |
| `test_exhaust` | E3, E5 | Requests just above the region limit are mapped; the largest region request fits, exhaustion gives `ENOMEM`, then a free and successful allocation again |
| `test_large` | E3, E47 | The region/mmap boundary, several mapped blocks freed from the list head, middle and tail, the region left uncreated, realloc between region and mapping in both directions, calloc zero, and interior and double frees of mapped blocks |
| `test_mmap_fail` | E2, E47 | `RLIMIT_AS` makes `mmap` fail, for the region and for a large request; both return NULL with `ENOMEM` |
| `test_free` | E9, E12, E13 | LIFO reuse, first fit, and list removal at the head, middle, tail and only node |
| `test_bad_free` / `test_debug_free` | E10, E11 | Double, foreign, misaligned and interior frees are ignored (normal build) or abort (debug build) |
| `test_split` | E14, E15 | Remainders 32 and 48 split, 16 and 0 do not, and two blocks come from one |
| `test_coalesce` | E16 to E20 | Four neighbour cases, the region start, absorption into `top`, six free orders, and a random run |
| `test_realloc` | E21 to E26 | NULL/0 rules, shrink, grow in place, move, failure keeps the old block, and the last block growing into `top`, including in a nearly full region with a free hole in the middle |
| `test_calloc` | E27 to E29 | Overflow, zero sizes, zeroed reuse of dirty blocks, and 4 threads calloc-ing each other's dirty blocks |
| `test_threads` | E1, E30 to E33 | An 8-thread first-call race, an 8 x 2000 random stress run with byte patterns, and cross-thread free |
| `test_fork` | E45 | 100 forks while another thread allocates; each child allocates, frees and passes the heap check within 2 s |
| `test_corrupt` | E13, E20, E35, E46, E47 | 14 deliberate corruptions, each caught with the right code (including a free block next to `top` with every other rule intact, and two broken mapped-block headers), and the dump format |

* **Sanitizers:** all 16 tests pass under `make asan` (ASan + UBSan), `make tsan` and `make valgrind`, with exit code 0 and no reports (Valgrind: 221 `ERROR SUMMARY: 0 errors` lines, one per process including forked children; its only warnings are `set address range perms: large range` notices for the 256 MiB mappings).
* **Sanitizer blind spot:** ASan and Valgrind track the system `malloc`, so they see the whole 256 MiB region as one valid area. They do NOT report an overflow from one `my_malloc` block into the next, a use-after-free of a `my_free`d block, or corrupted free-list links. A one-off demo (`memset(a, 'X', 48)` on a 24-byte block) showed this. ASan printed nothing, Valgrind reported 0 errors, and `my_heap_check()` returned 5 (footer differs from header). UBSan still checks the C code and TSan still checks the locking. **The heap checker is what checks the heap internals.**
* **Stress / fault injection:** 8 threads with seeded random malloc/free/realloc and byte patterns checked before every free. `ENOMEM` paths are tested by exhausting the region, by sizes no mapping can hold (`SIZE_MAX` and nearby, `SIZE_MAX / 2 + 1`), and by an `RLIMIT_AS` `mmap` failure for both the region and a large request.
* **CI:** [.github/workflows/ci.yml](.github/workflows/ci.yml) runs `make test`, `make asan`, `make tsan` and `make valgrind` on `ubuntu-24.04`, without benchmarks or CUDA. A separate `opencl-build` job only compiles and links the OpenCL program (the runner has no GPU). It is marked `continue-on-error`, so it cannot fail the workflow. The badge above shows the result of the latest run.

---

## 7. Directory Structure
```text
├── include/myalloc.h       # Public API, region size, heap-check return codes
├── src/myalloc.c           # The whole allocator: region, free list, split, coalesce, large-request mmap, realloc, calloc, lock, fork handlers, checker, dump
├── tests/test_*.c          # 16 test programs (unit, edge cases, large requests, threads, fork, deliberate corruption)
├── tests/check.h           # CHECK, HEAP_OK and run_isolated (fork) helpers
├── bench/bench.c           # Seeded multi-thread workload, my_malloc vs glibc
├── bench/lockstat.c        # Benchmark-only lock-wait counter (linked with --wrap)
├── bench/results.md        # Measured benchmark output, lock-wait, strace, callgrind and perf results
├── bench/plot_throughput.py# Throughput chart (reads bench/results.md) -> docs/throughput.png
├── cuda/pinned.cu          # malloc / my_malloc / register / pinned copy timing
├── cuda/gpu_runtime.h      # CUDA or HIP (-DUSE_HIP) mapping and the GPU_OK error macro
├── cuda/results.md         # Measured CUDA runs, stretch and break-it results
├── opencl/bandwidth.c      # OpenCL 1.2 version of the transfer benchmark
├── opencl/plot.py          # CUDA vs OpenCL plot: saved pinned output (or cuda/results.md) + OpenCL CSV
├── opencl/results/         # Raw output: colab_t4_* (same-GPU run), win_gtx1650_run* (earlier laptop runs)
├── docs/opencl_vs_cuda.md  # OpenCL vs CUDA table, environment, why the APIs differ
├── docs/opencl_vs_cuda.png # Plot of the Colab T4 run; opencl_vs_cuda_gtx1650.png is the laptop run
├── docs/throughput.png     # Throughput vs threads chart shown at the top of this README
├── .github/workflows/ci.yml# CI: test, asan, tsan, valgrind; optional OpenCL build
├── ARCHITECTURE.md  EDGE_CASES.md  DESIGN.md
└── Makefile                # all, test, asan, tsan, valgrind, bench, bench-strace, bench-lockstat, bench-callgrind, cuda, opencl, opencl-build, plot, clean
```

---

## 8. Known Limitations & Future Work
Known limitations:
* The region is a fixed 256 MiB and is never returned to the OS. A request that fits the region but finds it full fails with `ENOMEM`; only requests the region can never hold go to their own `mmap`.
* Mapped blocks: each one costs at least a whole mapping and a system call, and freeing a pointer outside the region walks the list of live mappings (O(number of mappings)). Shrinking a mapped block to a size that is still too big for the region keeps the whole mapping. The checker trusts the mapped list's link words, so a corrupted link can crash it.
* One global lock, so throughput falls as threads are added (see the benchmark).
* After `fork()` in a multi-threaded program, POSIX allows the child only async-signal-safe calls until it calls `exec`, and `my_malloc` is not one (neither is glibc `malloc`). The `pthread_atfork` handlers make it work in practice, as glibc does. They are registered with a gcc/clang `constructor` attribute, which is not standard C11.
* Not a drop-in `malloc` replacement and not async-signal-safe.
* Invalid-free detection is best effort. A double free after the block was reused, or an interior pointer that looks like a valid header, is not caught.
* Splitting can leave up to 16 bytes of waste in a block. `my_calloc` zeroes only `n * s` bytes, not the rounded-up spare bytes.
* `my_realloc(p, 0)` frees and returns NULL. Standard `realloc` leaves this case implementation-defined.
* ASan and Valgrind cannot see bugs inside the region (see Testing).
* A passing stress test covers only the interleavings that ran, and TSan reports races only on paths that executed.
* Benchmark results come from one WSL2 VM and one execution. CUDA results come from Colab T4 VMs only. The HIP path is not tested.
* The same-GPU OpenCL vs CUDA comparison is one run of each program in one Colab session. OpenCL behaviour such as staging, pinning of `ALLOC_HOST_PTR` and the `USE_HOST_PTR` device copy was seen on NVIDIA's driver only.

Future work:
* [ ] ASan poisoning of free blocks, so ASan can see use-after-free inside the region
* [ ] Per-thread arenas or size classes, benchmarked against the global-lock version
* [ ] `cudaHostRegister` on the whole region instead of each buffer
* [ ] Compile and run the HIP path on AMD hardware
* [ ] Repeat the same-GPU OpenCL vs CUDA runs to get a spread, and run OpenCL on a non-NVIDIA driver

---

## 9. License

This project is licensed under the **MIT License** — see the [LICENSE](LICENSE) file for details.

---

## 10. Author

**Mohan R**
* GitHub: [@mkalki](https://github.com/mkalki)

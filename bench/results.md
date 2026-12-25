# Benchmark: my_malloc vs glibc malloc

## Machine

- CPU: 11th Gen Intel(R) Core(TM) i5-11300H @ 3.10GHz
- CPUs available to this process (nproc): 8
- Kernel: Linux 6.18.33.2-microsoft-standard-WSL2 x86_64
- /proc/version: Linux version 6.18.33.2-microsoft-standard-WSL2 (root@f1bbfb02316b) (gcc (GCC) 13.2.0, GNU ld (GNU Binutils) 2.41) #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026
- Compiler: gcc/cc 13.3.0
- glibc: 2.39

## Workload

- Seed 12345; thread i uses its own xorshift64* generator seeded from (seed, i).
- 500000 operations per thread per run; each operation frees the chosen slot if it is
  occupied, otherwise allocates. 1024 slots per thread.
- Sizes: 70% 16..128 B, 25% 129..512 B, 5% 513..2048 B.
- Live memory bound (E36): at most 8 x 1024 x 2048 B = 16.0 MiB of the 256 MiB region.
- 1 untimed warm-up run, then 5 timed runs per allocator and thread count,
  alternating glibc and my_malloc. Timer: clock_gettime(CLOCK_MONOTONIC).
- Throughput = threads x 500000 / seconds, in million operations per second (Mops/s).
  The table shows the median of 5 runs; the range is min to max.

## Results

| Threads | glibc Mops/s (median) | glibc range | my_malloc Mops/s (median) | my_malloc range | my_malloc / glibc |
|---|---|---|---|---|---|
| 1 | 39.19 | 34.30 to 61.26 | 27.85 | 25.51 to 32.90 | 0.71 |
| 2 | 73.66 | 65.46 to 96.67 | 13.62 | 10.16 to 23.85 | 0.18 |
| 4 | 92.63 | 50.10 to 114.08 | 9.68 | 9.04 to 11.30 | 0.10 |
| 8 | 206.93 | 107.75 to 299.57 | 4.49 | 4.47 to 6.18 | 0.02 |

## Checks

- Allocation failures (NULL returned): 0
- Blocks whose tag bytes changed while live: 0
- my_heap_check() after all runs (outside the timing): 0 (0 = OK)

## Command

```
make bench      # builds with: cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread -Iinclude -O2 bench/bench.c src/myalloc.c -o build/bench && ./build/bench
```

Run inside WSL2 (Ubuntu 24.04) on Windows. This is a virtual machine, so scheduling and timing are noisier than on bare metal. The output above is
from one execution of `./build/bench` (exit code 0) and was copied unchanged.

## What the curve shows (only what was measured)

Throughput is total operations per second over all threads. Each thread does the same fixed amount of work (500000 calls), so a perfectly scaling
allocator would show Mops/s growing in step with the thread count.

- **my_malloc:** 27.85, 13.62, 9.68, 4.49 Mops/s at 1, 2, 4, 8 threads. Throughput goes down every time threads are added. At 8 threads it is
  about 16% of its 1-thread value (4.49 / 27.85). It does not scale. It gets worse.
- **glibc:** 39.19, 73.66, 92.63, 206.93 Mops/s. Throughput goes up at every step. From 1 to 8 threads it grows by a factor of about 5.3
  (206.93 / 39.19), which is below the 8x of perfect scaling.
- **Ratio my_malloc / glibc:** 0.71 at 1 thread, then 0.18, 0.10 and 0.02. With one thread my_malloc reaches about 70% of glibc. At 8 threads glibc
  is about 46 times faster (206.93 / 4.49).

Noise: the ranges are wide for glibc (for example 107.75 to 299.57 at 8 threads, and 34.30 to 61.26 at 1 thread), so its medians are less certain than
the my_malloc ones. The ranges of glibc and my_malloc do not overlap at any thread count (at 1 thread: 34.30 to 61.26 for glibc, 25.51 to 32.90 for my_malloc), so
the ordering does not depend on the noise in this run. The gap at 1 thread is small: the medians differ by a factor of 1.4.

Why it looks like this (what I expect, NOT measured here): my_malloc takes one global mutex on every call, so only one thread can be inside the
allocator at a time. Extra threads can only wait, and waiting on a contended mutex costs more than the work it protects, which would explain a decline
instead of a flat line. glibc gives threads separate arenas and per-thread caches, so threads mostly do not meet. I did not count lock waits, futex
calls or cache misses, so the benchmark shows the shape of the curve but does not prove this cause. Checking it would need `perf`, `strace -c` or a
counter around the lock.

Limits of this result: one machine (8 logical CPUs; I did not check how many are physical cores), one workload (small blocks, random frees, no
cross-thread frees), one execution of the whole benchmark, run under WSL2. The 1-thread gap (0.71) also includes the cost of my_malloc's first-fit
free-list search, which this benchmark does not separate from lock cost.

## Checks printed by the run

No allocation returned NULL, no live block had its first or last byte changed, and `my_heap_check()` returned 0 after all runs. This checks the
heap only at the end, not during the timed runs, and only my_malloc's heap.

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
instead of a flat line. glibc gives threads separate arenas and per-thread caches, so threads mostly do not meet. This run did not count lock waits, futex
calls or cache misses, so the benchmark shows the shape of the curve but does not prove this cause. (Lock waits were counted later in a
separate build; see "Lock-wait counter" below.) Checking it would need `perf`, `strace -c` or a
counter around the lock.

Limits of this result: one machine (8 logical CPUs; checked later with `lscpu`: 4 physical cores with 2 hardware threads each), one workload (small blocks, random frees, no
cross-thread frees), one execution of the whole benchmark, run under WSL2. The 1-thread gap (0.71) also includes the cost of my_malloc's first-fit
free-list search, which this benchmark does not separate from lock cost. (Separated later by instruction counts; see "Instruction
profile at 1 thread" below: the uncontended lock dominates, `find_fit` is 4.2% of allocator instructions.)

## Checks printed by the run

No allocation returned NULL, no live block had its first or last byte changed, and `my_heap_check()` returned 0 after all runs. This checks the
heap only at the end, not during the timed runs, and only my_malloc's heap.

## Lock-wait counter (benchmark-only build, `make bench-lockstat`)
**This is a separate, instrumented build. Its throughput is not the reported throughput; the table above is.** `src/myalloc.c` and
`make bench` are unchanged. `bench/lockstat.c` is linked with `-Wl,--wrap=pthread_mutex_lock`, so every `pthread_mutex_lock` call from
`src/myalloc.c` goes through a wrapper. The wrapper tries `pthread_mutex_trylock` first. `EBUSY` means another thread held `heap_lock`:
the call is counted as contended and the time spent in the real blocking lock is measured with `clock_gettime(CLOCK_MONOTONIC)`. Only
`my_malloc`'s lock is counted; glibc malloc's internal locks are not visible to this wrapper.

Machine, measured on Sat Dec 26 2026 (UTC): 11th Gen Intel Core i5-11300H @ 3.10GHz, `nproc` 8 (`lscpu`: 1 socket, 4 cores, 2 threads per core),
3.7 GiB RAM visible to the VM (`MemTotal: 3896964 kB`), Ubuntu 24.04.5 LTS under WSL2 (kernel 6.18.33.2-microsoft-standard-WSL2, hypervisor
Microsoft, full virtualization), gcc 13.3.0 `-O2`, glibc 2.39. Not bare metal.

Command: `make bench-lockstat`, which runs `./build/bench_lockstat my_malloc N` for N = 1, 2, 4, 8. Each process does the same workload as one
table row: 1 warm-up run and 5 timed runs (6 x N x 500000 operations), and the counter covers all 6 runs. One execution per thread count.

Raw output (stderr line from the counter, stdout line from the benchmark), copied unchanged:
```
lockstat: lock_calls=3003109 contended=0 contended_pct=0.0 wait_s=0.000 mean_wait_ns=0
single: my_malloc threads=1 median_mops=26.71 warmup_s=0.021 timed_s=0.093 all_s=0.114 failed=0 bad=0 heap_check=0
lockstat: lock_calls=6006241 contended=942499 contended_pct=15.7 wait_s=0.676 mean_wait_ns=718
single: my_malloc threads=2 median_mops=7.12 warmup_s=0.149 timed_s=0.714 all_s=0.863 failed=0 bad=0 heap_check=0
lockstat: lock_calls=12012349 contended=1886319 contended_pct=15.7 wait_s=4.191 mean_wait_ns=2222
single: my_malloc threads=4 median_mops=5.93 warmup_s=0.338 timed_s=1.708 all_s=2.045 failed=0 bad=0 heap_check=0
lockstat: lock_calls=24024709 contended=4839767 contended_pct=20.1 wait_s=30.938 mean_wait_ns=6392
single: my_malloc threads=8 median_mops=3.84 warmup_s=1.062 timed_s=5.213 all_s=6.275 failed=0 bad=0 heap_check=0
```

| Threads | Lock calls | Contended calls | Contended % | Total wait (s, all threads) | Mean wait per contended call | Wait share of thread time |
|---|---|---|---|---|---|---|
| 1 | 3003109 | 0 | 0.0 | 0.000 | - | 0% |
| 2 | 6006241 | 942499 | 15.7 | 0.676 | 718 ns | 39% |
| 4 | 12012349 | 1886319 | 15.7 | 4.191 | 2222 ns | 51% |
| 8 | 24024709 | 4839767 | 20.1 | 30.938 | 6392 ns | 62% |

Wait share = total wait / (threads x `all_s`), for example 30.938 / (8 x 6.275) = 0.62. `all_s` is the time from barrier release to the last
join, summed over the 6 runs. If some threads finished before the last join, the real thread time is smaller and the share is higher, so
these shares are lower bounds.

Sanity check: 1 thread made 3003109 lock calls. That is 6 runs x 500000 operations, plus the leftover frees at the end of each run (at most
1024 per run), plus 1 lock in `my_heap_check()`. With 1 thread nothing was contended, as expected.

Cost of measuring: the same single mode without the counter (`./build/bench my_malloc N`, plain `-O2` build, run right after) printed median
29.69, 7.32, 6.42 and 4.00 Mops/s for 1, 2, 4, 8 threads, against 26.71, 7.12, 5.93 and 3.84 with the counter. So the counter cost about 3%
to 10% in this run. These single-mode numbers come from separate processes and are not the table numbers.

What this shows (measured):
- Lock contention exists only with more than one thread and grows with the thread count. At 8 threads one call in five found the lock
  held, a contended call waited 6.4 us on average (9 times longer than at 2 threads), and threads spent at least 62% of their time
  blocked on `heap_lock`.
- This supports the lock-contention explanation for the falling curve.

What it does NOT show:
- Lock waits do not account for the whole slowdown. In this build the aggregate rate fell from 26.71 (1 thread) to 7.12 Mops/s (2 threads), so
  each thread ran at 3.56 Mops/s, about 7.5 times slower than alone. Waiting took 39% of thread time; in the other 61% a thread still ran
  at about 3.56 / 0.61 = 5.8 Mops/s, about 4.6 times slower than one thread alone. The cause of that remaining slowdown was not measured. Cache-line
  transfers of the lock and heap metadata between cores are a likely candidate, and checking it needs hardware counters (`perf stat`).
- The 1-thread gap to glibc (0.71 in the table) has no lock contention at all (0 contended calls), so it comes from the uncontended path
  and the first-fit search, not from waiting. (The instruction profile below splits these: the uncontended lock/unlock pair is 39.8% of
  allocator instructions, `find_fit` 4.2%.)
- `clock_gettime` measures the time until the thread holds the lock again, which includes the kernel waking it up, not only the time the
  holder kept the lock.
- One execution on one WSL2 VM.

## System call counts (`make bench-strace`)
**Counts only. strace stops the process at every system call, so throughput under strace is not used; the table at the top is the
throughput result.** Under strace, `my_malloc` at 8 threads printed a median of 7.06 Mops/s, higher than without strace, so strace also
changed how the threads interleaved.

Tools, measured on Sat Dec 26 2026 (UTC), same machine as the lock-wait counter: strace 6.8, `./build/bench` built with `-O2`.
Command: `make bench-strace`, which runs `strace -f -c -o build/strace_<alloc>_<N>.txt ./build/bench <alloc> <N>` for both allocators and
N = 1, 2, 4, 8 (one process each: 1 warm-up run and 5 timed runs). `-f` follows every thread. One execution each; the whole target took 7 s.

`futex` and `total` rows from each strace summary, copied unchanged (columns: % time, seconds, usecs/call, calls, errors, syscall):
```
glibc 1      70.09    0.003887         215        18           futex       100.00    0.005546    38      145       1 total
glibc 2      71.98    0.015876         567        28         1 futex       100.00    0.022056    89      246       2 total
glibc 4      47.15    0.013449         312        43         2 futex       100.00    0.028526    64      440       3 total
glibc 8      32.99    0.229649        3280        70         1 futex       100.00    0.696016   779      893       2 total
my_malloc 1  93.37    0.008281         460        18           futex       100.00    0.008869    83      106       1 total
my_malloc 2  99.04    0.419497          37     11161      4570 futex       100.00    0.423568    37    11299    4571 total
my_malloc 4  99.81    3.060763          60     50969     19537 futex       100.00    3.066542    59    51207   19538 total
my_malloc 8  99.89   14.343830         120    119358     46792 futex       100.00   14.360206   119   119860   46793 total
```

| Threads | glibc futex calls | glibc futex share of syscall time | my_malloc futex calls | my_malloc futex errors | my_malloc futex share of syscall time | my_malloc futex syscall time (s) |
|---|---|---|---|---|---|---|
| 1 | 18 | 70.09% | 18 | 0 | 93.37% | 0.008 |
| 2 | 28 | 71.98% | 11161 | 4570 | 99.04% | 0.419 |
| 4 | 43 | 47.15% | 50969 | 19537 | 99.81% | 3.061 |
| 8 | 70 | 32.99% | 119358 | 46792 | 99.89% | 14.344 |

What this shows (measured):
- With 1 thread both allocators made 18 futex calls. These come from thread creation, the start barrier and `pthread_join`, which the
  benchmark uses for both allocators.
- With more threads glibc stayed at 28 to 70 futex calls. `my_malloc` made 11161, 50969 and 119358, between 400 and 1700 times more than
  glibc at the same thread count. The only extra lock in the `my_malloc` runs is `heap_lock`, so these calls come from threads sleeping on
  and waking each other through `heap_lock`.
- For `my_malloc` with 2 or more threads, futex is 99% or more of all system call time; at 8 threads 14.3 s of system call time.
  For glibc at 8 threads the largest share is `mprotect` (58.64%), not futex.
- **The futex counts support the lock-contention explanation.** They grow with the thread count only for `my_malloc`.

What it does NOT show:
- The futex calls (119358 at 8 threads) are far fewer than the contended lock calls the separate counter build saw (4839767). The two
  numbers come from different processes, and strace changed the timing, so they cannot be subtracted. They suggest most contended
  acquisitions got the lock without sleeping in the kernel; this was not measured directly.
- strace `-c` does not name the error code in its `errors` column, so which error the futex calls returned was not checked.
- One execution per row, under strace's slowdown.

## Instruction profile at 1 thread (`make bench-callgrind`)
**Question:** at 1 thread `my_malloc` reaches 0.71x glibc with zero lock contention. Is the first-fit search (`find_fit`) the cause?

**Method:** `valgrind --tool=callgrind` (valgrind 3.22.0) on `./build/bench_g <alloc> 1`. That is the same `-O2` build as `make bench` plus
`-g`, so the code is optimised and inlined exactly as in the benchmark. Each process runs the normal single mode: 1 warm-up run and
5 timed runs, 6 x 500000 operations plus the final frees. Callgrind counts executed instructions (Ir). It does not measure time,
cycles or cache misses, and the throughput it prints under valgrind is meaningless. Measured Sat Dec 26 2026 on the same WSL2 machine,
on the working tree after the fork handler, checker rules 10 and 11 and direct mmap for large requests (E47) were added (based on
commit `4beb226`).

Raw output from `callgrind_annotate --threshold=100`, top entries, copied unchanged:
```
my_malloc 1 thread
644,680,319 (100.0%)  PROGRAM TOTALS
151,377,702 (23.48%)  bench/bench.c:worker [/mnt/c/thread-safe-malloc/build/bench_g]
108,112,232 (16.77%)  ./nptl/./nptl/pthread_mutex_lock.c:pthread_mutex_lock@@GLIBC_2.2.5 [/usr/lib/x86_64-linux-gnu/libc.so.6]
 92,582,451 (14.36%)  src/myalloc.c:malloc_unlocked [/mnt/c/thread-safe-malloc/build/bench_g]
 78,081,093 (12.11%)  ./nptl/./nptl/pthread_mutex_unlock.c:pthread_mutex_unlock@@GLIBC_2.2.5 [/usr/lib/x86_64-linux-gnu/libc.so.6]
 59,684,496 ( 9.26%)  src/myalloc.c:release_block [/mnt/c/thread-safe-malloc/build/bench_g]
 34,535,742 ( 5.36%)  src/myalloc.c:checked_header [/mnt/c/thread-safe-malloc/build/bench_g]
 33,034,188 ( 5.12%)  src/myalloc.c:free_unlocked [/mnt/c/thread-safe-malloc/build/bench_g]
 27,027,972 ( 4.19%)  src/myalloc.c:my_malloc [/mnt/c/thread-safe-malloc/build/bench_g]
 25,526,418 ( 3.96%)  bench/bench.c:release_slot.isra.0 [/mnt/c/thread-safe-malloc/build/bench_g]
 22,523,310 ( 3.49%)  src/myalloc.c:my_free [/mnt/c/thread-safe-malloc/build/bench_g]
  6,006,218 ( 0.93%)  ???:0x000000000010a3d0 [???]
  6,006,218 ( 0.93%)  ???:0x000000000010a490 [???]

glibc 1 thread
452,499,081 (100.0%)  PROGRAM TOTALS
151,377,702 (33.45%)  bench/bench.c:worker [/mnt/c/thread-safe-malloc/build/bench_g]
 85,846,179 (18.97%)  ./malloc/./malloc/malloc.c:_int_free [/usr/lib/x86_64-linux-gnu/libc.so.6]
 69,253,048 (15.30%)  ./malloc/./malloc/malloc.c:malloc [/usr/lib/x86_64-linux-gnu/libc.so.6]
 42,044,052 ( 9.29%)  ./malloc/./malloc/malloc.c:free [/usr/lib/x86_64-linux-gnu/libc.so.6]
 39,013,547 ( 8.62%)  ./malloc/./malloc/malloc.c:_int_malloc [/usr/lib/x86_64-linux-gnu/libc.so.6]
 25,526,418 ( 5.64%)  bench/bench.c:release_slot.isra.0 [/mnt/c/thread-safe-malloc/build/bench_g]
 16,517,160 ( 3.65%)  ./malloc/./malloc/arena.c:free
  9,850,845 ( 2.18%)  ./malloc/./malloc/malloc.c:malloc_consolidate [/usr/lib/x86_64-linux-gnu/libc.so.6]
  5,291,212 ( 1.17%)  ./malloc/./malloc/malloc.c:_int_free_merge_chunk [/usr/lib/x86_64-linux-gnu/libc.so.6]
  4,056,321 ( 0.90%)  ./malloc/./malloc/malloc.c:unlink_chunk.isra.0 [/usr/lib/x86_64-linux-gnu/libc.so.6]
  1,938,720 ( 0.43%)  ./malloc/./malloc/malloc.c:_int_free_maybe_consolidate [/usr/lib/x86_64-linux-gnu/libc.so.6]
  1,439,826 ( 0.32%)  ./malloc/./malloc/arena.c:malloc

find_fit, per source line (callgrind_annotate --auto=yes, my_malloc run)
11,932,314 ( 1.85%)      for (size_t *hdr = free_head; hdr != NULL; hdr = *next_link(hdr)) {
 7,946,472 ( 1.23%)          if (block_size(hdr) >= bsize) {
```

| | my_malloc run | glibc run |
|---|---|---|
| Whole program | 644,680,319 | 452,499,081 |
| Benchmark's own code (`worker` + `release_slot`, identical in both runs) | 176,904,120 | 176,904,120 |
| Everything else (allocator, plus about 0.1 M of program startup) | 467,776,199 | 275,594,961 |
| of which `pthread_mutex_lock` + `pthread_mutex_unlock` | 186,193,325 (39.8%) | 567 (from thread start and join) |
| of which the two `find_fit` loop lines | 19,878,786 (4.2%) | - |
| allocator code itself (`src/myalloc.c` functions, or glibc `malloc.c`/`arena.c` entries above) | 269,388,159 | 275,410,066 |

What this shows (measured, in instructions):
- **`find_fit` is not the cause.** The free-list walk is 19.9 M instructions, 3.1% of the program and 4.2% of the allocator. That is about
  13 instructions per `my_malloc` call (1,501,554 calls, counted in a separate `-fno-inline` callgrind run), so the walk is short in this
  workload: freed blocks of similar sizes are pushed at the head and found again quickly.
- **The uncontended lock is the largest single cost.** `pthread_mutex_lock` and `pthread_mutex_unlock` ran 186.2 M instructions, 36 and
  26 per call over 3,003,109 calls, plus 12.0 M in the two `???` entries, which are most likely their PLT stubs (6,006,218 = 2 x 3,003,109).
  Lock plus stubs (198.2 M) is more than the whole gap to glibc (467.8 M - 275.6 M = 192.2 M).
- **Without the lock, `myalloc.c` runs fewer instructions than glibc's malloc code**: 269.4 M vs 275.4 M.
- The glibc run spends 567 instructions in `pthread_mutex_lock`/`unlock`, all from the benchmark's thread start and join. glibc's
  allocator uses its own internal locking and a per-thread cache (tcache), which callgrind does not list as `pthread_mutex_*`.
  So this profile does not show whether glibc took a lock. It shows only that glibc's whole malloc/free path cost fewer instructions.

Cost of the large-request change (E47), measured by the same profile run before it (same day, whole program 622,155,007):
- Lock, `find_fit`, `release_block`, `my_malloc` and `my_free` counts are identical. The free path grew: before, `checked_header` was
  inlined into `free_unlocked` (46,548,174 together); now `free_unlocked` (33,034,188) first tests whether the pointer is in the region,
  then calls `checked_header` (34,535,742). That is 21,021,756 more, 14.0 per `my_free` call, for the `in_region` test and a call that
  is no longer inlined. `malloc_unlocked` grew by 1,501,554, 1 per call (91,080,897 to 92,582,451). Together: 22,523,310 more
  instructions in `myalloc.c` (246,864,849 to 269,388,159).
- Before the change the lock pair was 41.8% of the allocator's 445.3 M, and `find_fit` 4.5%.
- The throughput table at the top was measured before both changes and was not re-run.

What it does NOT show:
- **Time.** Instruction counts are not cycles. The lock's atomic compare-and-swap usually costs more cycles than an average instruction,
  and cache misses are not counted at all (no `--cache-sim`). The ratio of instructions (467.8 / 275.6 = 1.70) is not the measured time
  ratio (1 / 0.71 = 1.41, measured on the older code).
- Other workloads. With many different sizes the free list would be longer and `find_fit` would cost more.
- One profile per allocator and code version. Callgrind is deterministic for one thread: the run before the fork handler and checker
  rule 10 were added gave the same count for every allocator function (whole program 622,151,757, 3,250 fewer, all at startup).

## perf stat (one attempt)
`perf` is not built for the WSL2 kernel: the `/usr/bin/perf` wrapper printed `WARNING: perf not found for kernel 6.18.33.2-microsoft` and
exited 2. The attempt used the Ubuntu generic binary instead: `/usr/lib/linux-tools/6.8.0-163-generic/perf`, version 6.8, running on kernel
6.18 (a version mismatch). `/proc/sys/kernel/perf_event_paranoid` is 2, so only user-space events were counted (the `:u` suffix).

Command: `perf stat -e task-clock,context-switches,cpu-migrations,cycles,instructions,cache-references,cache-misses ./build/bench my_malloc 8`.
One run, `my_malloc` at 8 threads only, no glibc or 1-thread run for comparison. Output copied unchanged:
```
single: my_malloc threads=8 median_mops=5.33 warmup_s=0.738 timed_s=3.629 all_s=4.367 failed=0 bad=0 heap_check=0

 Performance counter stats for './build/bench my_malloc 8':

          21081.99 msec task-clock:u                     #    4.817 CPUs utilized
                 0      context-switches:u               #    0.000 /sec
                 0      cpu-migrations:u                 #    0.000 /sec
       15308061740      cycles:u                         #    0.726 GHz
        5242547566      instructions:u                   #    0.34  insn per cycle
         207605808      cache-references:u               #    9.848 M/sec
          12672797      cache-misses:u                   #    6.10% of all cache refs

       4.376385704 seconds time elapsed

       5.437465000 seconds user
      16.618600000 seconds sys
```

What this shows (measured):
- The process used 4.8 CPUs on average, although only one thread can hold `heap_lock` at a time.
- 16.62 s of the 22.06 s CPU time was system (kernel) time, about 75%. User time was 5.44 s.
- In user space the threads ran 0.34 instructions per cycle.

What it does NOT show:
- `context-switches` and `cpu-migrations` read 0 because only user-space events were allowed. They are not real zeros.
- Which kernel code took the 16.62 s of system time. The futex time in the strace run points there, but `perf stat` does not break system
  time down, and kernel events were not allowed.
- Whether the low IPC or the cache misses come from cache lines moving between cores. There is no 1-thread or glibc run to compare with,
  so these numbers have no baseline. The cache-line explanation from the lock-wait section is still not tested.
- One run, with a perf binary built for a different kernel version.

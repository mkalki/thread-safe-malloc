# CUDA transfer results

Real run on Google Colab. Numbers are copied exactly from the program output; nothing was edited.

## Machine and tools
| Item | Value |
|---|---|
| GPU | Tesla T4 (printed by the program) |
| CUDA driver API version | 13.0 (printed by the program) |
| CUDA runtime version | 13.0 (printed by the program) |
| Driver version number (`nvidia-smi`) | not recorded |
| `nvcc` version | not recorded |
| Host CPU | not recorded |
| Date | not recorded |
| Command | `make cuda` (gcc `-O2` for `myalloc.c`, `nvcc -O2` for `pinned.cu`), commit `ee8d1a1` |
| Method | per cell: 1 warm-up copy, then 11 timed copies with CUDA events, median; 1 GB = 1e9 bytes; one run only |

## Output
```
GPU: Tesla T4
Driver API version: 13.0, runtime version: 13.0
Timed copies per cell: 11 (median), plus 1 warm-up copy
```

| Size (MiB) | Host memory | H2D GB/s | D2H GB/s |
|---|---|---|---|
| 1 | malloc | 3.62 | 2.97 |
| 1 | my_malloc | 3.64 | 3.12 |
| 1 | pinned | 10.83 | 11.57 |
| 2 | malloc | 4.22 | 3.62 |
| 2 | my_malloc | 4.24 | 3.56 |
| 2 | pinned | 11.56 | 12.32 |
| 4 | malloc | 4.66 | 3.89 |
| 4 | my_malloc | 4.59 | 3.74 |
| 4 | pinned | 11.53 | 12.70 |
| 8 | malloc | 4.95 | 4.08 |
| 8 | my_malloc | 4.92 | 4.09 |
| 8 | pinned | 12.10 | 12.89 |
| 16 | malloc | 5.06 | 4.18 |
| 16 | my_malloc | 4.64 | 3.92 |
| 16 | pinned | 12.02 | 12.85 |
| 32 | malloc | 4.07 | 3.73 |
| 32 | my_malloc | 4.49 | 4.06 |
| 32 | pinned | 12.14 | 12.98 |
| 64 | malloc | 4.27 | 4.09 |
| 64 | my_malloc | 4.49 | 4.26 |
| 64 | pinned | 12.24 | 13.10 |
| 128 | malloc | 4.63 | 4.33 |
| 128 | my_malloc | 4.62 | 4.29 |
| 128 | pinned | 12.29 | 13.13 |
| 256 | malloc | 4.54 | 4.32 |
| 256 | my_malloc | skipped (host allocation failed) | skipped |
| 256 | pinned | 12.34 | 13.15 |

## What the numbers show
- Pinned memory was faster than both pageable kinds at every size. At 256 MiB: H2D 12.34 vs 4.54 GB/s (about 2.7x), D2H 13.15 vs 4.32 GB/s (about 3.0x). At 1 MiB: H2D 10.83 vs 3.62, D2H 11.57 vs 2.97.
- `my_malloc` and `malloc` are in the same range (for example 4.62 vs 4.63 H2D at 128 MiB). The largest gap is at 16 MiB H2D (4.64 vs 5.06). With one run and no spread recorded, these differences are not shown to be real.
  Both are pageable, and the expected cause is that the GPU driver sees them as ordinary pageable memory. This run did not test that.
- Bandwidth grows with size for every kind, fastest between 1 and 4 MiB. The cause was not measured; fixed per-copy overhead is the likely one.
- `my_malloc` at 256 MiB was skipped because the allocator region is exactly 256 MiB, so a 256 MiB request cannot fit (E43). It is not a CUDA failure.

## Limits of this result
- One run on a shared Colab VM. No repeat runs, so there is no run-to-run range.
- The `cudaHostRegister` stretch was not done, so there is no data on whether `my_malloc` buffers can reach pinned speeds.
- The reason pageable is slower (driver staging copy) is the expected mechanism and was not measured here.

## HIP path
Not tested. No run on AMD hardware has been done.

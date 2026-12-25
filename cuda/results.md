# CUDA transfer results

Three real runs on Google Colab Tesla T4 GPUs. Numbers are copied exactly from the program output; nothing was edited.

## Machine and tools
| Item | Value |
|---|---|
| GPU | Tesla T4, 15360 MiB (`nvidia-smi`) |
| Driver version | 580.82.07 (`nvidia-smi`) |
| CUDA | driver API 13.0, runtime 13.0 (printed by the program); `nvcc` release 13.0, V13.0.88, built Wed_Aug_20_01:58:59_PM_PDT_2025 |
| Host CPU | Intel(R) Xeon(R) CPU @ 2.00GHz (`lscpu`) |
| Date | Fri Dec 25 15:06:22 UTC 2026 (`date`, for runs B and C) |
| Compiler for `myalloc.c` | `cc` with `-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread -O2` |
| Command | `make cuda` (run B); `./build/pinned` again in the same notebook (run C) |
| Method | per cell: 1 warm-up copy, then 11 timed copies with CUDA events, median; 1 GB = 1e9 bytes |

Runs:
- **Run A:** first Colab session, commit `ee8d1a1`. The machine details above were not captured for it. The program printed Tesla T4 and CUDA 13.0.
- **Run B:** a new notebook, `make cuda`. The machine details above were captured in the same notebook before it ran.
- **Run C:** `./build/pinned` run a second time in that same notebook.

The GPU model and CUDA version are the same in all three runs. Whether A used the same VM as B and C is not known.

## Results (GB/s, median of 11 copies; A, B, C are the three runs)
| Size (MiB) | Host memory | H2D A | H2D B | H2D C | D2H A | D2H B | D2H C |
|---|---|---|---|---|---|---|---|
| 1 | malloc | 3.62 | 3.66 | 3.33 | 2.97 | 3.34 | 2.94 |
| 1 | my_malloc | 3.64 | 3.69 | 3.43 | 3.12 | 3.23 | 2.92 |
| 1 | pinned | 10.83 | 10.91 | 10.59 | 11.57 | 11.76 | 11.30 |
| 2 | malloc | 4.22 | 4.30 | 3.91 | 3.62 | 3.95 | 3.59 |
| 2 | my_malloc | 4.24 | 4.27 | 3.84 | 3.56 | 3.71 | 3.35 |
| 2 | pinned | 11.56 | 11.58 | 11.32 | 12.32 | 12.40 | 12.15 |
| 4 | malloc | 4.66 | 4.58 | 4.28 | 3.89 | 4.08 | 3.68 |
| 4 | my_malloc | 4.59 | 4.62 | 4.28 | 3.74 | 4.02 | 3.86 |
| 4 | pinned | 11.53 | 11.94 | 11.38 | 12.70 | 12.75 | 12.26 |
| 8 | malloc | 4.95 | 5.00 | 4.83 | 4.08 | 4.29 | 4.22 |
| 8 | my_malloc | 4.92 | 4.96 | 4.84 | 4.09 | 4.26 | 4.16 |
| 8 | pinned | 12.10 | 12.16 | 11.83 | 12.89 | 12.96 | 12.75 |
| 16 | malloc | 5.06 | 4.55 | 4.97 | 4.18 | 4.39 | 4.32 |
| 16 | my_malloc | 4.64 | 5.16 | 5.01 | 3.92 | 4.40 | 4.36 |
| 16 | pinned | 12.02 | 12.27 | 12.02 | 12.85 | 13.03 | 12.93 |
| 32 | malloc | 4.07 | 4.97 | 4.95 | 3.73 | 4.30 | 4.32 |
| 32 | my_malloc | 4.49 | 5.09 | 4.82 | 4.06 | 4.45 | 4.31 |
| 32 | pinned | 12.14 | 12.29 | 12.05 | 12.98 | 13.10 | 13.02 |
| 64 | malloc | 4.27 | 4.72 | 4.66 | 4.09 | 4.39 | 4.39 |
| 64 | my_malloc | 4.49 | 4.75 | 4.73 | 4.26 | 4.37 | 4.35 |
| 64 | pinned | 12.24 | 12.32 | 12.18 | 13.10 | 13.13 | 13.10 |
| 128 | malloc | 4.63 | 4.69 | 4.64 | 4.33 | 4.44 | 4.37 |
| 128 | my_malloc | 4.62 | 4.72 | 4.65 | 4.29 | 4.42 | 4.38 |
| 128 | pinned | 12.29 | 12.34 | 12.31 | 13.13 | 13.14 | 13.13 |
| 256 | malloc | 4.54 | 4.66 | 4.71 | 4.32 | 4.39 | 4.33 |
| 256 | my_malloc | skipped | skipped | skipped | skipped | skipped | skipped |
| 256 | pinned | 12.34 | 12.33 | 12.35 | 13.15 | 13.14 | 13.15 |

"skipped" means the program printed `skipped (host allocation failed)`.

## What the numbers show
- Pinned memory was faster than both pageable kinds at every size in every run. At 256 MiB: H2D 12.33 to 12.35 vs 4.54 to 4.71 GB/s (about 2.6x to 2.7x), D2H 13.14 to 13.15 vs 4.32 to 4.39 GB/s (about 3.0x).
- Pinned results repeat closely. At 256 MiB the three runs differ by 0.02 GB/s. At 1 MiB they differ by up to 0.32 GB/s (H2D 10.59 to 10.91).
- Pageable results vary more. At 256 MiB `malloc` H2D ranges 4.54 to 4.71. At 1 MiB it ranges 3.33 to 3.66.
- `my_malloc` and `malloc` are in the same range. The sign of their difference changes between runs. At 16 MiB H2D, `my_malloc` is lower in run A (4.64 vs 5.06) and higher in run B (5.16 vs 4.55). So the differences are noise, not a real effect. Both are pageable memory.
- Bandwidth rises with size for every kind and is mostly flat from about 8 MiB. The cause was not measured; fixed per-copy overhead is the likely one.
- Direction: pinned D2H is faster than pinned H2D, and pageable H2D is faster than pageable D2H. This repeats in every run. The cause was not investigated.
- A T4 uses PCIe 3.0 x16, which peaks near 15.75 GB/s (a spec figure, not measured here). Pinned reached 12.3 to 13.2 GB/s.
- `my_malloc` at 256 MiB is skipped because the allocator region is exactly 256 MiB, so a 256 MiB request cannot fit (E43). It is not a CUDA failure.

## Limits of this result
- Three runs on shared Colab VMs. B and C come from one notebook and are not independent. No standard deviation was computed.
- The `cudaHostRegister` stretch was not done, so there is no data on whether `my_malloc` buffers can reach pinned speeds.
- The reason pageable is slower (driver staging copy) is the expected mechanism and was not measured.
- The "break it" exercise (removing the warm-up copy and `cudaEventSynchronize`) has not been done.

## HIP path
Not tested. No run on AMD hardware has been done.

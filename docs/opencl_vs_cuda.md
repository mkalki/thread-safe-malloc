# OpenCL vs CUDA host-device transfer bandwidth

`cuda/pinned.cu` and `opencl/bandwidth.c` ran one after the other in **one Google Colab session on one Tesla T4** (2026-12-26). Each program ran once. Both use the same sizes (1 to 256 MiB), 1 warm-up copy, the median of 11 timed copies, and 1 GB = 1e9 bytes. `my_malloc` is the real allocator (`src/myalloc.c`) in both. An earlier run on a different machine (GTX 1650 laptop) is kept at the end for reference only.

Plot: [opencl_vs_cuda.png](opencl_vs_cuda.png). The top row is CUDA events vs OpenCL profiling time. The bottom row is CUDA events vs OpenCL wall time. Raw output: `opencl/results/colab_t4_*`.

## What each program times
| CUDA kind (`pinned.cu`) | OpenCL kind (`bandwidth.c`) | OpenCL calls that are timed |
|---|---|---|
| `malloc` | `malloc` | blocking `clEnqueueWriteBuffer` / `clEnqueueReadBuffer` |
| `my_malloc` | `my_malloc` | same |
| `pinned` (`cudaMallocHost`) | `pinned`: `CL_MEM_ALLOC_HOST_PTR` buffer, mapped once (untimed); the mapped pointer is the host side of Write/ReadBuffer | same |
| `my_malloc+register` (`cudaHostRegister`, per buffer) | `my_malloc+use_host_ptr`: `CL_MEM_USE_HOST_PTR` buffer around the `my_malloc` block | H2D: `clEnqueueUnmapMemObject` after a write-map. D2H: `clEnqueueMapBuffer(CL_MAP_READ)` after the device copy was overwritten |

Timers:
- **CUDA events:** `cudaEventRecord` before and after `cudaMemcpy` on the default stream.
- **OpenCL profiling:** `clGetEventProfilingInfo`, `COMMAND_END - COMMAND_START` of the copy's own event.
- **OpenCL wall:** `clock_gettime(CLOCK_MONOTONIC)` around the blocking call.

## Environment (one Colab VM for both programs)
| Item | Value |
|---|---|
| GPU | Tesla T4, 15360 MiB (`nvidia-smi`); OpenCL reports 14912 MiB global, 3728 MiB max single allocation |
| PCIe link | width x16; gen read as 1, but the GPU was idle at P8, so this is the idle power state, not the link during copies |
| Driver | 580.82.07 |
| CUDA | driver API 13.0, runtime 13.0; `nvcc` 13.0, V13.0.88 |
| OpenCL | platform "NVIDIA CUDA" (OpenCL 3.0 CUDA 13.0.84), `/usr/lib64-nvidia/libnvidia-opencl.so.580.82.07`, already registered with the ICD loader; `opencl-headers` 3.0~2023.12.14-1; code uses the 1.2 API |
| Compiler | `cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread -O2` for C, `nvcc -O2` for CUDA |
| Commit | `7fddc76` |
| Commands | `make cuda`, then `make opencl` |
| Host CPU | not captured (`lscpu` was not run in this session) |

## Results (GB/s, median of 11 copies, one run each)
The OpenCL columns are rounded from the CSV, which has 3 decimals. One cell differs by 0.01 from the program's printed table: 1 MiB pinned H2D profiling is 12.025, shown here as 12.03 and printed by the program as 12.02.

| Size (MiB) | Host memory (OpenCL / CUDA) | CUDA H2D | OpenCL H2D profiling | OpenCL H2D wall | CUDA D2H | OpenCL D2H profiling | OpenCL D2H wall |
|---|---|---|---|---|---|---|---|
| 1 | malloc | 3.62 | 11.79 | 3.27 | 3.45 | 13.00 | 3.27 |
| 1 | my_malloc | 3.54 | 11.78 | 3.54 | 3.22 | 13.00 | 3.19 |
| 1 | pinned | 10.90 | 12.03 | 10.29 | 11.66 | 13.00 | 11.19 |
| 1 | my_malloc+use_host_ptr / my_malloc+register | 10.80 | 11.87 | 10.30 | 11.60 | 12.96 | 11.20 |
| 2 | malloc | 4.28 | 7.40 | 4.18 | 3.83 | 12.88 | 3.97 |
| 2 | my_malloc | 4.25 | 7.41 | 4.23 | 3.80 | 12.88 | 3.75 |
| 2 | pinned | 11.61 | 12.21 | 11.32 | 12.37 | 13.10 | 12.09 |
| 2 | my_malloc+use_host_ptr / my_malloc+register | 11.48 | 12.04 | 11.19 | 12.34 | 13.06 | 11.85 |
| 4 | malloc | 4.60 | 5.89 | 4.51 | 4.09 | 6.61 | 4.10 |
| 4 | my_malloc | 4.33 | 5.90 | 4.50 | 3.60 | 6.56 | 4.09 |
| 4 | pinned | 11.67 | 12.30 | 11.82 | 12.71 | 13.15 | 12.58 |
| 4 | my_malloc+use_host_ptr / my_malloc+register | 11.85 | 12.05 | 11.59 | 12.72 | 13.09 | 12.47 |
| 8 | malloc | 4.89 | 5.61 | 4.90 | 4.27 | 5.35 | 4.30 |
| 8 | my_malloc | 4.91 | 5.56 | 4.85 | 4.29 | 5.37 | 4.28 |
| 8 | pinned | 11.86 | 12.34 | 12.07 | 12.91 | 13.17 | 12.86 |
| 8 | my_malloc+use_host_ptr / my_malloc+register | 11.81 | 12.09 | 11.74 | 12.75 | 13.07 | 12.65 |
| 16 | malloc | 5.03 | 5.26 | 4.91 | 4.30 | 4.88 | 4.37 |
| 16 | my_malloc | 5.06 | 5.30 | 4.97 | 4.01 | 4.88 | 4.36 |
| 16 | pinned | 12.26 | 12.36 | 12.23 | 13.03 | 13.17 | 12.99 |
| 16 | my_malloc+use_host_ptr / my_malloc+register | 11.92 | 12.16 | 12.02 | 12.82 | 13.07 | 12.89 |
| 32 | malloc | 4.96 | 5.22 | 5.05 | 4.40 | 4.67 | 4.43 |
| 32 | my_malloc | 4.12 | 5.22 | 5.04 | 3.98 | 4.68 | 4.43 |
| 32 | pinned | 12.26 | 12.37 | 12.30 | 13.04 | 13.17 | 13.08 |
| 32 | my_malloc+use_host_ptr / my_malloc+register | 12.03 | 12.20 | 12.13 | 12.91 | 13.11 | 13.02 |
| 64 | malloc | 4.68 | 4.96 | 4.88 | 4.20 | 4.59 | 4.47 |
| 64 | my_malloc | 4.64 | 4.96 | 4.88 | 4.34 | 4.59 | 4.48 |
| 64 | pinned | 12.27 | 12.35 | 12.31 | 13.12 | 13.16 | 13.10 |
| 64 | my_malloc+use_host_ptr / my_malloc+register | 12.12 | 12.22 | 12.18 | 13.03 | 13.11 | 13.06 |
| 128 | malloc | 4.60 | 4.84 | 4.80 | 4.01 | 4.50 | 4.44 |
| 128 | my_malloc | 4.17 | 4.71 | 4.67 | 4.45 | 4.50 | 4.44 |
| 128 | pinned | 12.34 | 12.37 | 12.35 | 13.14 | 13.16 | 13.13 |
| 128 | my_malloc+use_host_ptr / my_malloc+register | 12.05 | 12.23 | 12.21 | 12.97 | 13.11 | 13.09 |
| 256 | malloc | 4.70 | 4.76 | 4.74 | 4.44 | 4.46 | 4.43 |
| 256 | my_malloc | skipped | skipped | skipped | skipped | skipped | skipped |
| 256 | pinned | 12.36 | 12.36 | 12.35 | 13.15 | 13.15 | 13.13 |
| 256 | my_malloc+use_host_ptr / my_malloc+register | skipped | skipped | skipped | skipped | skipped | skipped |

`my_malloc` at 256 MiB is skipped in both programs because the allocator's region is exactly 256 MiB (E43). These runs predate the change that gives requests larger than the region their own `mmap` (E47); a new run would fill those cells.

## What the numbers show (measured)
1. **Pinned memory gives the same bandwidth through both APIs at large sizes.** At 128 and 256 MiB, CUDA events, OpenCL profiling and OpenCL wall time agree within 0.03 GB/s (256 MiB H2D: 12.36, 12.36, 12.35; D2H: 13.15, 13.15, 13.13).
2. **Pinned vs pageable is the same story in both APIs.** At 256 MiB, pinned H2D is 12.36 GB/s against 4.70 (CUDA) and 4.74 (OpenCL wall) for `malloc`, about 2.6x in both.
3. **For pageable memory, OpenCL profiling time is not comparable to CUDA events.** At 1 MiB `malloc`, OpenCL profiling says 11.79 GB/s H2D, wall time says 3.27, and CUDA events say 3.62. The profiling number falls with size (13.00 D2H at 1 MiB, 12.88 at 2 MiB, 6.61 at 4 MiB) and meets wall time at 256 MiB (4.76 vs 4.74). OpenCL **wall** time is within 0.43 GB/s of CUDA events for `malloc` at every size.
4. **At small sizes the three timers cover different spans, even for pinned memory.** At 1 MiB pinned H2D, OpenCL profiling (12.03) is above CUDA events (10.90), which is above OpenCL wall time (10.29).
5. **`USE_HOST_PTR` and `cudaHostRegister` both came close to pinned speed in this session.** With CUDA, `my_malloc+register` reached 97.2% to 101.5% of pinned over all sizes and both directions. With OpenCL profiling time, `my_malloc+use_host_ptr` reached 97.9% to 99.7% of pinned.
6. **`my_malloc` and `malloc` behave alike in OpenCL.** Their OpenCL wall times differ by at most 0.27 GB/s (1 MiB H2D, 3.54 vs 3.27).

## Why the comparison is not fully one-to-one
- **Different timers (items 3 and 4).** An OpenCL event's START is when the device begins the command. For a pageable `clEnqueueWriteBuffer`, the driver must first copy the bytes into a pinned staging buffer. The numbers suggest that at small sizes most of that host copy happens before START, so the profiling interval covers mostly the DMA. The sharp drop between 2 and 4 MiB fits a staging chunk of a few MiB, where larger copies need several chunks and the interval then includes the host-side copies between them. This is inferred from the numbers and was not measured. CUDA events are recorded on the stream around the whole `cudaMemcpy`, so they include the staging. To compare pageable copies across the APIs, use OpenCL wall time.
- **Different pinning model.** `cudaMallocHost` promises page-locked memory. OpenCL's `CL_MEM_ALLOC_HOST_PTR` only asks for host-reachable memory. On this driver it behaved like pinned memory (item 1), but OpenCL doesn't promise that, and another vendor's driver may differ.
- **Different "register" model.** `cudaHostRegister` page-locks the existing `my_malloc` pages, and `cudaMemcpy` then reads them by DMA. `CL_MEM_USE_HOST_PTR` lets the driver keep its own device copy and sync it at map/unmap. That's why OpenCL times map/unmap here. A first version timed `clEnqueueCopyBuffer` and measured 56.89 to 85.78 GB/s on the GTX 1650, which was a device-to-device copy. Whether the driver pins the `my_malloc` pages or stages them can't be seen through the API.
- **Different call per kind.** In OpenCL, the `use_host_ptr` row is timed with map/unmap while the other rows use Write/ReadBuffer. In CUDA, every row uses `cudaMemcpy`.

## Open question: the CUDA register result changed between sessions
In `cuda/results.md` (runs D and E, an earlier Colab VM, same `pinned.cu` logic), `my_malloc+register` reached only 73% to 95% of pinned. It was lowest at 1 to 2 MiB (for example 8.80 vs 10.69 GB/s H2D at 1 MiB in run D). In this session it reached 97.2% to 101.5% (1 MiB H2D: 10.80 vs 10.90). The driver (580.82.07) and CUDA version (13.0) are the same. Run D's `nvidia-smi` was not captured, so the VMs can't be compared further. The cause was not found. One session per result isn't enough to say which is typical.

## Limits
- Each program ran once in this session, so there is no spread for the T4 OpenCL numbers. The CUDA pinned and `malloc` numbers fall inside or near the run A to C ranges in `cuda/results.md`.
- `lscpu` and the PCIe gen under load were not captured.
- Only NVIDIA's OpenCL driver was used. The OpenCL behaviour described above, such as staging, `ALLOC_HOST_PTR` pinning and the `USE_HOST_PTR` device copy, is this driver's choice, not the API's.

## Earlier run on a different machine (reference only, not comparable)
OpenCL was first run on a Windows laptop: GTX 1650, driver 610.74, OpenCL 3.0 CUDA 13.3.80, Intel Core i5-11300H, MSYS2 gcc 13.2.0. That run used an `_aligned_malloc(n, 16)` stand-in for `my_malloc`, because `src/myalloc.c` needs `mmap`. `nvidia-smi` read the PCIe link as gen 3 at width **x4**, which peaks near 3.94 GB/s by spec. Across 3 runs, every OpenCL cell measured 0.88 to 3.31 GB/s (profiling time), with wide run-to-run spread (4 MiB pinned H2D: 1.23 to 3.13). Pinned D2H was above `malloc` from 8 to 128 MiB (128 MiB: 3.04 to 3.09 vs 2.08 to 2.20). The link width limited every memory kind. Raw files: `opencl/results/win_gtx1650_run*`. Plot against the stored T4 CUDA runs: [opencl_vs_cuda_gtx1650.png](opencl_vs_cuda_gtx1650.png).

## HIP
Not written. `hipcc` and an AMD GPU were not available, so a HIP file could not be compiled. The HIP mapping in `cuda/gpu_runtime.h` is still **not tested**.

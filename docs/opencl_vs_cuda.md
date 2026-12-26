# OpenCL vs CUDA host-device transfer bandwidth

**Read this first: the two columns come from different machines.** The CUDA numbers are from a Google Colab Tesla T4 (Linux, PCIe 3.0 x16 per the T4 spec). The OpenCL numbers are from a GTX 1650 laptop on Windows, whose PCIe link read gen 3 **x4** in `nvidia-smi`. The table therefore compares two machines, not two APIs. A one-to-one API comparison needs both programs run on the same GPU (see "How to make it one-to-one" below). That has not been done.

## What was measured
`opencl/bandwidth.c` mirrors `cuda/pinned.cu`. It uses the same sizes (1 to 256 MiB, powers of 2), the same 1 warm-up copy, the median of 11 timed copies, 1 GB = 1e9 bytes, and the same markdown table format. Timing uses `clGetEventProfilingInfo` (`COMMAND_END - COMMAND_START`). It also writes a wall-clock time around each blocking call into the CSV.

| CUDA kind (`pinned.cu`) | OpenCL kind (`bandwidth.c`) | OpenCL calls that are timed |
|---|---|---|
| `malloc` | `malloc` | `clEnqueueWriteBuffer` / `clEnqueueReadBuffer`, blocking |
| `my_malloc` | `my_malloc` | same |
| `pinned` (`cudaMallocHost`) | `pinned`: `CL_MEM_ALLOC_HOST_PTR` buffer, mapped once (untimed); the mapped pointer is the host side of Write/ReadBuffer | same |
| `my_malloc+register` (`cudaHostRegister`) | `my_malloc+use_host_ptr`: `CL_MEM_USE_HOST_PTR` buffer around the `my_malloc` block | H2D: `clEnqueueUnmapMemObject` after a write-map. D2H: `clEnqueueMapBuffer(CL_MAP_READ)` after the device copy was overwritten |

## Environment
| Item | CUDA (from `cuda/results.md`) | OpenCL (this run) |
|---|---|---|
| GPU | Tesla T4, 15360 MiB | NVIDIA GeForce GTX 1650 (laptop), 4096 MiB |
| PCIe link | not recorded (T4 spec: 3.0 x16) | gen 3 current / 3 max, width **x4 current** / x16 max (`nvidia-smi`, read after the runs while idle, not during them) |
| Driver | 580.82.07 | 610.74 |
| API / runtime | CUDA 13.0 | platform "NVIDIA CUDA", "OpenCL 3.0 CUDA 13.3.80"; code uses the 1.2 API (`CL_TARGET_OPENCL_VERSION 120`) |
| Host CPU | Intel Xeon @ 2.00GHz | 11th Gen Intel Core i5-11300H @ 3.10GHz, 7.8 GB RAM |
| OS | Linux (Colab VM) | Windows, `ver` = 10.0.26300.10253 |
| Compiler | nvcc V13.0.88, cc `-O2` | MSYS2 UCRT64 gcc 13.2.0, `-std=c11 -Wall -Wextra -Werror -O2`, Khronos OpenCL-Headers (git main, cloned into `build/`), linked against `C:\Windows\System32\OpenCL.dll` |
| `my_malloc` | the real allocator (`src/myalloc.c`) | **a stand-in**: `_aligned_malloc(n, 16)`, refusing >= 256 MiB. `src/myalloc.c` needs `mmap` and does not build on Windows. These rows test the OpenCL path for a 16-byte-aligned, non-page-aligned pointer, NOT our allocator |
| Runs | B (main table), D (register table) | 3 runs of `build\bandwidth_win.exe` in a row, CSVs in `opencl/results/` |

Build command (Windows):
```
gcc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude -Ibuild\ocl-headers opencl\bandwidth.c build\shim.c C:\Windows\System32\OpenCL.dll -o build\bandwidth_win.exe
```
The Linux build (`make opencl-build`) was compiled, but not linked, under WSL Ubuntu 24.04, gcc 13.3.0, with the repo's full flags (`-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread -O2`). It exited 0. WSL had no `libOpenCL.so`, and NVIDIA's WSL driver ships no OpenCL ICD, so it could not be linked or run there.

## Results (GB/s, median of 11 copies)
OpenCL cells are the lowest and highest of 3 runs. CUDA cells are run B, or run D for the register row, copied from `cuda/results.md` by `opencl/plot.py`. Plot: [opencl_vs_cuda.png](opencl_vs_cuda.png) (OpenCL run 1 only).

| Size (MiB) | Host memory (OpenCL / CUDA) | OpenCL H2D | CUDA H2D | OpenCL D2H | CUDA D2H |
|---|---|---|---|---|---|
| 1 | malloc | 2.26 to 3.12 | 3.66 | 3.17 to 3.26 | 3.34 |
| 1 | my_malloc | 2.41 to 2.80 | 3.69 | 3.06 to 3.28 | 3.23 |
| 1 | pinned | 2.44 to 3.00 | 10.91 | 3.26 to 3.31 | 11.76 |
| 1 | my_malloc+use_host_ptr / my_malloc+register | 2.54 to 2.96 | 8.80 | 3.17 to 3.29 | 9.68 |
| 2 | malloc | 1.81 to 2.92 | 4.30 | 2.93 to 2.95 | 3.95 |
| 2 | my_malloc | 1.94 to 2.88 | 4.27 | 2.77 to 3.03 | 3.71 |
| 2 | pinned | 2.20 to 3.07 | 11.58 | 3.07 to 3.20 | 12.40 |
| 2 | my_malloc+use_host_ptr / my_malloc+register | 1.89 to 3.06 | 9.25 | 3.05 to 3.29 | 10.22 |
| 4 | malloc | 1.82 to 2.12 | 4.58 | 1.98 to 2.99 | 4.08 |
| 4 | my_malloc | 1.05 to 2.43 | 4.62 | 1.46 to 2.81 | 4.02 |
| 4 | pinned | 1.23 to 3.13 | 11.94 | 1.78 to 3.10 | 12.75 |
| 4 | my_malloc+use_host_ptr / my_malloc+register | 1.17 to 2.24 | 9.33 | 2.39 to 3.23 | 10.46 |
| 8 | malloc | 0.88 to 2.15 | 5.00 | 1.46 to 2.31 | 4.29 |
| 8 | my_malloc | 1.49 to 1.99 | 4.96 | 1.76 to 2.79 | 4.26 |
| 8 | pinned | 1.70 to 2.87 | 12.16 | 2.95 to 3.21 | 12.96 |
| 8 | my_malloc+use_host_ptr / my_malloc+register | 2.02 to 2.58 | 9.61 | 3.07 to 3.17 | 10.84 |
| 16 | malloc | 1.06 to 1.99 | 4.55 | 1.61 to 2.11 | 4.39 |
| 16 | my_malloc | 1.08 to 1.97 | 5.16 | 1.38 to 2.09 | 4.40 |
| 16 | pinned | 1.60 to 2.43 | 12.27 | 2.52 to 3.13 | 13.03 |
| 16 | my_malloc+use_host_ptr / my_malloc+register | 1.66 to 2.28 | 10.66 | 2.93 to 3.15 | 11.88 |
| 32 | malloc | 1.66 to 1.88 | 4.97 | 2.14 to 2.26 | 4.30 |
| 32 | my_malloc | 1.82 to 2.04 | 5.09 | 1.95 to 2.16 | 4.45 |
| 32 | pinned | 2.28 to 2.42 | 12.29 | 3.07 to 3.09 | 13.10 |
| 32 | my_malloc+use_host_ptr / my_malloc+register | 2.31 to 2.60 | 11.40 | 3.08 to 3.10 | 12.43 |
| 64 | malloc | 1.76 to 1.95 | 4.72 | 1.98 to 2.37 | 4.39 |
| 64 | my_malloc | 1.42 to 1.80 | 4.75 | 1.81 to 2.26 | 4.37 |
| 64 | pinned | 1.54 to 2.60 | 12.32 | 2.56 to 3.10 | 13.13 |
| 64 | my_malloc+use_host_ptr / my_malloc+register | 2.07 to 2.28 | 10.61 | 2.30 to 3.05 | 11.59 |
| 128 | malloc | 1.49 to 1.84 | 4.69 | 2.08 to 2.20 | 4.44 |
| 128 | my_malloc | 1.63 to 1.91 | 4.72 | 1.76 to 1.93 | 4.42 |
| 128 | pinned | 1.66 to 2.49 | 12.34 | 3.04 to 3.09 | 13.14 |
| 128 | my_malloc+use_host_ptr / my_malloc+register | 2.04 to 2.96 | 11.38 | 2.56 to 3.20 | 12.30 |
| 256 | malloc | 1.13 to 2.51 | 4.66 | 1.42 to 2.81 | 4.39 |
| 256 | my_malloc | skipped | skipped | skipped | skipped |
| 256 | pinned | 1.44 to 2.36 | 12.33 | 2.41 to 3.02 | 13.14 |
| 256 | my_malloc+use_host_ptr / my_malloc+register | skipped | skipped | skipped | skipped |

Profiling time vs wall time, OpenCL run 1 (GB/s):

| Size (MiB) | Kind | profiling H2D | wall H2D | profiling D2H | wall D2H |
|---|---|---|---|---|---|
| 1 | malloc | 3.12 | 2.45 | 3.26 | 1.86 |
| 1 | pinned | 3.00 | 2.78 | 3.26 | 2.89 |
| 128 | malloc | 1.79 | 1.79 | 2.16 | 2.14 |
| 128 | pinned | 2.12 | 2.06 | 3.05 | 3.02 |

## Explanation of the differences
1. **The link, not the API, sets the OpenCL numbers.** PCIe 3.0 x4 peaks near 3.94 GB/s (a spec figure, not measured). The best OpenCL cells (3.0 to 3.3 GB/s D2H) are close to that, and every memory kind is squeezed under it. The T4 numbers sit under a 15.75 GB/s x16 limit. So the 4x gap between the columns says nothing about CUDA vs OpenCL. Why the laptop link was x4 was not investigated. It may be the laptop's wiring or a power state, and the reading was taken at idle.
2. **Pinned vs pageable on OpenCL.** D2H: from 8 to 128 MiB the pinned range lies fully above the `malloc` range (128 MiB: 3.04 to 3.09 vs 2.08 to 2.20). At 1 to 4 MiB and at 256 MiB the ranges overlap. H2D: the ranges overlap at every size except 32 MiB (2.28 to 2.42 vs 1.66 to 1.88), so this machine shows no clear pinned advantage for H2D. With CUDA on the T4, pinned was about 2.6x faster at every size.
3. **`CL_MEM_ALLOC_HOST_PTR` is not `cudaMallocHost`.** OpenCL never promises page-locked memory. `ALLOC_HOST_PTR` only asks for host-accessible memory. NVIDIA's OpenCL guide recommends this map-then-Write/ReadBuffer pattern to get pinned staging, but whether these pages were page-locked cannot be checked through the API and was not checked.
4. **`CL_MEM_USE_HOST_PTR` is not `cudaHostRegister`.** The spec allows the driver to keep its own device-side copy of the buffer and only sync it with the host block at map/unmap. The first version of this program timed `clEnqueueCopyBuffer` between that buffer and the device buffer. It got 56.89 to 85.78 GB/s on the GTX 1650 (one run, discarded), above any PCIe limit, so that copy ran device-to-device and never touched the host block. The final version times map/unmap, which must move the bytes. Whether the driver page-locks the `my_malloc` block or copies through a staging buffer is not visible and was not measured.
5. **Profiling vs wall time.** At 1 MiB pageable, wall time gives lower bandwidth than the profiling interval (`malloc` D2H 1.86 vs 3.26). At 128 MiB they agree within 0.06 GB/s. The difference is time outside the event interval, which is likely the host-side staging copy and call overhead. That cause is inferred, not measured. CUDA events in `pinned.cu` are recorded on the stream around `cudaMemcpy`, so they may include a different share of that work. This is another reason the columns are not one-to-one.
6. **Noise.** OpenCL H2D varied widely between runs (4 MiB pinned: 1.23 to 3.13). The laptop GPU also drives the display under Windows WDDM. Whether that causes the spread was not measured.
7. **`my_malloc` on OpenCL is a stand-in** (see Environment). No OpenCL number here involves `src/myalloc.c`.

## How to make it one-to-one (not done)
Run `make cuda` and `make opencl` in the same Linux session on one NVIDIA GPU, for example the Colab T4. Install the headers and ICD loader with `apt-get install opencl-headers ocl-icd-opencl-dev`, and check that `/etc/OpenCL/vendors/nvidia.icd` exists (it names `libnvidia-opencl.so.1`). Then run `make plot OPENCL_CSV=build/opencl.csv`.

## HIP
Not written. `hipcc` is not installed here and there is no AMD GPU, so a HIP file could not be compiled. The existing HIP mapping in `cuda/gpu_runtime.h` is still **not tested**.

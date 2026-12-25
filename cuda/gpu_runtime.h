/*
 * gpu_runtime.h: the only place that knows whether we run on CUDA or HIP.
 * pinned.cu calls gpu_* names and the GPU_OK macro, nothing else.
 *
 *   CUDA (default):  nvcc -O2 ...
 *   HIP (USE_HIP):   hipcc -DUSE_HIP ...      STATUS: NOT TESTED (no AMD hardware run yet)
 *
 * Calls whose argument lists differ between the two APIs are small inline
 * functions (gpu_MallocHost, gpu_HostRegister). The rest are plain #defines.
 */
#ifndef GPU_RUNTIME_H
#define GPU_RUNTIME_H

#include <stddef.h>
#include <stdio.h>

#ifdef USE_HIP
#include <hip/hip_runtime.h>

typedef hipError_t       gpu_Error_t;
typedef hipEvent_t       gpu_Event_t;
typedef hipDeviceProp_t  gpu_DeviceProp_t;
typedef hipMemcpyKind    gpu_MemcpyKind_t;
#define GPU_SUCCESS             hipSuccess
#define GPU_MEMCPY_H2D          hipMemcpyHostToDevice
#define GPU_MEMCPY_D2H          hipMemcpyDeviceToHost
#define gpu_GetErrorString      hipGetErrorString
#define gpu_GetDeviceCount      hipGetDeviceCount
#define gpu_GetDeviceProperties hipGetDeviceProperties
#define gpu_DriverGetVersion    hipDriverGetVersion
#define gpu_RuntimeGetVersion   hipRuntimeGetVersion
#define gpu_MemGetInfo          hipMemGetInfo
#define gpu_Malloc              hipMalloc
#define gpu_Free                hipFree
#define gpu_Memcpy              hipMemcpy
#define gpu_EventCreate         hipEventCreate
#define gpu_EventDestroy        hipEventDestroy
#define gpu_EventRecord         hipEventRecord
#define gpu_EventSynchronize    hipEventSynchronize
#define gpu_EventElapsedTime    hipEventElapsedTime
#define gpu_FreeHost            hipHostFree
#define gpu_HostUnregister      hipHostUnregister
/* Page-locks memory that was allocated by someone else (for example my_malloc). */
static inline gpu_Error_t gpu_HostRegister(void *p, size_t n) {
    return hipHostRegister(p, n, hipHostRegisterDefault);
}
/* hipHostMalloc takes a flags argument that cudaMallocHost does not have. */
static inline gpu_Error_t gpu_MallocHost(void **p, size_t n) {
    return hipHostMalloc(p, n, hipHostMallocDefault);
}
#else /* CUDA */
#include <cuda_runtime.h>

typedef cudaError_t        gpu_Error_t;
typedef cudaEvent_t        gpu_Event_t;
typedef cudaDeviceProp     gpu_DeviceProp_t;
typedef cudaMemcpyKind     gpu_MemcpyKind_t; /* an enum in C++, so it cannot be passed as int */
#define GPU_SUCCESS             cudaSuccess
#define GPU_MEMCPY_H2D          cudaMemcpyHostToDevice
#define GPU_MEMCPY_D2H          cudaMemcpyDeviceToHost
#define gpu_GetErrorString      cudaGetErrorString
#define gpu_GetDeviceCount      cudaGetDeviceCount
#define gpu_GetDeviceProperties cudaGetDeviceProperties
#define gpu_DriverGetVersion    cudaDriverGetVersion
#define gpu_RuntimeGetVersion   cudaRuntimeGetVersion
#define gpu_MemGetInfo          cudaMemGetInfo
#define gpu_Malloc              cudaMalloc
#define gpu_Free                cudaFree
#define gpu_Memcpy              cudaMemcpy
#define gpu_EventCreate         cudaEventCreate
#define gpu_EventDestroy        cudaEventDestroy
#define gpu_EventRecord         cudaEventRecord
#define gpu_EventSynchronize    cudaEventSynchronize
#define gpu_EventElapsedTime    cudaEventElapsedTime
#define gpu_FreeHost            cudaFreeHost
#define gpu_HostUnregister      cudaHostUnregister
/* Page-locks memory that was allocated by someone else (for example my_malloc). */
static inline gpu_Error_t gpu_HostRegister(void *p, size_t n) {
    return cudaHostRegister(p, n, cudaHostRegisterDefault);
}
static inline gpu_Error_t gpu_MallocHost(void **p, size_t n) {
    return cudaMallocHost(p, n);
}
#endif

/*
 * The one error-check macro (E44). Wrap EVERY runtime call in it:
 *     if (!GPU_OK(gpu_Malloc(&d, n))) { ...skip or bail out... }
 * It evaluates the call once, prints "file:line: call failed: message" on
 * error and yields 1 (success) or 0 (failure). The caller decides what a
 * failure means, so a failed allocation can skip one size (E43) while a
 * failed event call ends the program.
 */
static inline int gpu_ok_(gpu_Error_t err, const char *expr, const char *file, int line) {
    if (err == GPU_SUCCESS) return 1;
    fprintf(stderr, "%s:%d: %s failed: %s\n", file, line, expr, gpu_GetErrorString(err));
    return 0;
}
#define GPU_OK(call) gpu_ok_((call), #call, __FILE__, __LINE__)

#endif /* GPU_RUNTIME_H */

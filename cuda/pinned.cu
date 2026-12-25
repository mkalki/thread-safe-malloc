/*
 * pinned.cu: host-to-device and device-to-host copy bandwidth from three kinds
 * of host memory: malloc (pageable), my_malloc (pageable, our allocator) and
 * cudaMallocHost (pinned). Needs an NVIDIA GPU. Built only by `make cuda`.
 *
 * Method for every (size, kind, direction):
 *   1. one warm-up copy (the first CUDA copy pays one-time setup, E41)
 *   2. N_RUNS timed copies, each bracketed by two events
 *   3. cudaEventSynchronize(stop) BEFORE cudaEventElapsedTime (E42)
 *   4. median of the N_RUNS times, converted to GB/s (1 GB = 1e9 bytes)
 * Every runtime call goes through gpu_runtime.h and GPU_OK (E44).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu_runtime.h"

extern "C" {
#include "myalloc.h"
}

/* Odd, so the median is one real measurement. Override with -DN_RUNS=1 for the break-it exercise. */
#ifndef N_RUNS
#define N_RUNS 11
#endif
#define MIB ((size_t)1024 * 1024)

/*
 * KIND_MY_MALLOC_REG is the stretch: a my_malloc buffer page-locked with
 * cudaHostRegister. Registration time is NOT part of the timed copies.
 */
enum Kind { KIND_MALLOC, KIND_MY_MALLOC, KIND_PINNED, KIND_MY_MALLOC_REG, KIND_COUNT };
static const char *kind_name[KIND_COUNT] = {"malloc", "my_malloc", "pinned", "my_malloc+register"};

/* Returns NULL on failure; the caller then skips this kind for this size (E43). */
static void *alloc_host(Kind kind, size_t bytes) {
    void *p = NULL;
    switch (kind) {
    case KIND_MALLOC:    return malloc(bytes);
    case KIND_MY_MALLOC: return my_malloc(bytes); /* NULL at 256 MiB: region is exactly 256 MiB */
    case KIND_PINNED:    return GPU_OK(gpu_MallocHost(&p, bytes)) ? p : NULL;
    case KIND_MY_MALLOC_REG:
        p = my_malloc(bytes);
        if (p == NULL) return NULL;
        if (!GPU_OK(gpu_HostRegister(p, bytes))) { /* the pages stay pageable: skip this cell */
            my_free(p);
            return NULL;
        }
        return p;
    default:             return NULL;
    }
}

static void free_host(Kind kind, void *p) {
    if (kind == KIND_MALLOC) free(p);
    else if (kind == KIND_MY_MALLOC) my_free(p);
    else if (kind == KIND_MY_MALLOC_REG) { /* unlock the pages BEFORE giving the block back */
        GPU_OK(gpu_HostUnregister(p));
        my_free(p);
    } else GPU_OK(gpu_FreeHost(p));
}

/* One copy timed with events. Returns elapsed milliseconds, or -1.0 on error. */
static double timed_copy(void *dst, const void *src, size_t bytes, gpu_MemcpyKind_t dir,
                         gpu_Event_t start, gpu_Event_t stop) {
    float ms = 0.0f;
    if (!GPU_OK(gpu_EventRecord(start, 0))) return -1.0;
    if (!GPU_OK(gpu_Memcpy(dst, src, bytes, dir))) return -1.0;
    if (!GPU_OK(gpu_EventRecord(stop, 0))) return -1.0;
#ifndef BREAK_NO_SYNC /* break-it switch: leave this out and the stop event may not be done yet */
    if (!GPU_OK(gpu_EventSynchronize(stop))) return -1.0; /* wait, THEN read the time */
#endif
    if (!GPU_OK(gpu_EventElapsedTime(&ms, start, stop))) return -1.0;
    return (double)ms;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Median GB/s over N_RUNS timed copies after one warm-up copy; -1.0 on error. */
static double median_gbps(void *dst, const void *src, size_t bytes, gpu_MemcpyKind_t dir,
                          gpu_Event_t start, gpu_Event_t stop) {
    double ms[N_RUNS];
#ifndef BREAK_NO_WARMUP /* break-it switch: without it the first timed copy pays the one-time setup */
    if (timed_copy(dst, src, bytes, dir, start, stop) < 0) return -1.0; /* warm-up, discarded */
#endif
    for (int i = 0; i < N_RUNS; i++) {
        ms[i] = timed_copy(dst, src, bytes, dir, start, stop);
        if (ms[i] < 0) return -1.0;
    }
    qsort(ms, N_RUNS, sizeof ms[0], cmp_double);
    double median_ms = ms[N_RUNS / 2];
    /* GB/s = bytes / (ms / 1000 s) / 1e9 = bytes / (ms * 1e6) */
    return (double)bytes / (median_ms * 1e6);
}

static void print_cell(double v) {
    if (v < 0) printf(" error |");
    else printf(" %.2f |", v);
}

static void run_size(size_t bytes, void *dev, gpu_Event_t start, gpu_Event_t stop) {
    for (int k = 0; k < KIND_COUNT; k++) {
        void *host = alloc_host((Kind)k, bytes);
        if (host == NULL) {
            printf("| %zu | %s | skipped (host allocation failed) | skipped |\n",
                   bytes / MIB, kind_name[k]);
            continue;
        }
        /* Touch every page first so page faults are not part of the timing. */
        memset(host, 0xA5, bytes);
        double h2d = median_gbps(dev, host, bytes, GPU_MEMCPY_H2D, start, stop);
        double d2h = median_gbps(host, dev, bytes, GPU_MEMCPY_D2H, start, stop);
        printf("| %zu | %s |", bytes / MIB, kind_name[k]);
        print_cell(h2d);
        print_cell(d2h);
        printf("\n");
        fflush(stdout);
        free_host((Kind)k, host);
    }
}

/* Prints GPU name, driver and CUDA runtime version. Returns 0 on failure. */
static int print_device_info(void) {
    gpu_DeviceProp_t prop;
    int driver = 0, runtime = 0;
    if (!GPU_OK(gpu_GetDeviceProperties(&prop, 0))) return 0;
    if (!GPU_OK(gpu_DriverGetVersion(&driver))) return 0;
    if (!GPU_OK(gpu_RuntimeGetVersion(&runtime))) return 0;
    /* Versions are encoded as 1000*major + 10*minor, e.g. 12020 = 12.2. */
    printf("GPU: %s\n", prop.name);
    printf("Driver API version: %d.%d, runtime version: %d.%d\n",
           driver / 1000, (driver % 1000) / 10, runtime / 1000, (runtime % 1000) / 10);
    printf("Timed copies per cell: %d (median), plus 1 warm-up copy\n\n", N_RUNS);
    return 1;
}

int main(void) {
    int devices = 0;
    /* E40: no GPU or no driver gives a clear message and a non-zero exit. */
    if (!GPU_OK(gpu_GetDeviceCount(&devices)) || devices == 0) {
        fprintf(stderr, "pinned: no usable GPU found\n");
        return 1;
    }
    if (!print_device_info()) return 1;
#ifdef BREAK_NO_WARMUP
    printf("*** BROKEN BUILD (break-it exercise): no warm-up copy. Do not report these numbers. ***\n");
#endif
#ifdef BREAK_NO_SYNC
    printf("*** BROKEN BUILD (break-it exercise): no cudaEventSynchronize. Do not report these numbers. ***\n");
#endif

    gpu_Event_t start, stop;
    if (!GPU_OK(gpu_EventCreate(&start)) || !GPU_OK(gpu_EventCreate(&stop))) return 1;

    printf("| Size (MiB) | Host memory | H2D GB/s | D2H GB/s |\n|---|---|---|---|\n");
    for (size_t mib = 1; mib <= 256; mib *= 2) {
        size_t bytes = mib * MIB, free_dev = 0, total_dev = 0;
        if (!GPU_OK(gpu_MemGetInfo(&free_dev, &total_dev))) return 1;
        void *dev = NULL;
        if (bytes > free_dev || !GPU_OK(gpu_Malloc(&dev, bytes))) { /* E43 */
            printf("| %zu | all | skipped (device memory) | skipped |\n", mib);
            continue;
        }
        run_size(bytes, dev, start, stop);
        GPU_OK(gpu_Free(dev));
    }
    GPU_OK(gpu_EventDestroy(start));
    GPU_OK(gpu_EventDestroy(stop));
    return 0;
}

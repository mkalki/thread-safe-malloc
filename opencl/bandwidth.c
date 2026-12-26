/*
 * bandwidth.c: OpenCL 1.2 version of cuda/pinned.cu. Host-to-device and
 * device-to-host copy bandwidth from four kinds of host memory:
 *   malloc              pageable, clEnqueueWriteBuffer / ReadBuffer
 *   my_malloc           pageable (our allocator), same calls
 *   pinned              CL_MEM_ALLOC_HOST_PTR buffer, mapped once with
 *                       clEnqueueMapBuffer; the mapped pointer is the host side
 *                       of Write/ReadBuffer. Map time is NOT timed.
 *   my_malloc+use_host_ptr
 *                       my_malloc block wrapped by a CL_MEM_USE_HOST_PTR buffer;
 *                       timed via map/unmap (see uhp_transfer). The closest
 *                       OpenCL counterpart of cudaHostRegister, NOT the same thing.
 *
 * Method for every (size, kind, direction), same as pinned.cu:
 *   1. one warm-up copy, discarded
 *   2. N_RUNS timed copies, each timed with clGetEventProfilingInfo
 *      (CL_PROFILING_COMMAND_END - CL_PROFILING_COMMAND_START, nanoseconds)
 *   3. median of the N_RUNS times, GB/s with 1 GB = 1e9 bytes
 * Extra, for the comparison document: the same copy is also timed with
 * clock_gettime around the blocking call ("wall"), because the profiling
 * interval may not include the driver's host-side staging copy.
 * Every OpenCL call goes through CL_OK / CL_ERR.
 *
 * Usage: bandwidth [out.csv]     (markdown table on stdout, CSV in the file)
 */
#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "myalloc.h"

#ifndef N_RUNS
#define N_RUNS 11 /* odd, so the median is one real measurement; same as pinned.cu */
#endif
#define MIB ((size_t)1024 * 1024)

enum Kind { KIND_MALLOC, KIND_MY_MALLOC, KIND_PINNED, KIND_MY_MALLOC_UHP, KIND_COUNT };
static const char *kind_name[KIND_COUNT] = {"malloc", "my_malloc", "pinned", "my_malloc+use_host_ptr"};

static const char *cl_err_name(cl_int e) {
    switch (e) {
    case CL_SUCCESS: return "CL_SUCCESS";
    case CL_DEVICE_NOT_FOUND: return "CL_DEVICE_NOT_FOUND";
    case CL_MEM_OBJECT_ALLOCATION_FAILURE: return "CL_MEM_OBJECT_ALLOCATION_FAILURE";
    case CL_OUT_OF_RESOURCES: return "CL_OUT_OF_RESOURCES";
    case CL_OUT_OF_HOST_MEMORY: return "CL_OUT_OF_HOST_MEMORY";
    case CL_PROFILING_INFO_NOT_AVAILABLE: return "CL_PROFILING_INFO_NOT_AVAILABLE";
    case CL_INVALID_VALUE: return "CL_INVALID_VALUE";
    case CL_INVALID_BUFFER_SIZE: return "CL_INVALID_BUFFER_SIZE";
    case CL_INVALID_HOST_PTR: return "CL_INVALID_HOST_PTR";
    case CL_INVALID_MEM_OBJECT: return "CL_INVALID_MEM_OBJECT";
    case CL_INVALID_COMMAND_QUEUE: return "CL_INVALID_COMMAND_QUEUE";
    case CL_INVALID_CONTEXT: return "CL_INVALID_CONTEXT";
    case CL_INVALID_EVENT: return "CL_INVALID_EVENT";
    default: return "(see cl.h)";
    }
}
/* Yields 1 on CL_SUCCESS, else prints "file:line: what failed: NAME (code)" and yields 0. */
static int cl_ok_(cl_int err, const char *what, const char *file, int line) {
    if (err == CL_SUCCESS) return 1;
    fprintf(stderr, "%s:%d: %s failed: %s (%d)\n", file, line, what, cl_err_name(err), (int)err);
    return 0;
}
#define CL_OK(call)      cl_ok_((call), #call, __FILE__, __LINE__)
#define CL_ERR(err, what) cl_ok_((err), (what), __FILE__, __LINE__)

typedef struct {
    cl_context ctx;
    cl_command_queue q;
    cl_mem dev;           /* device buffer, `bytes` long */
} Env;

/* Host side of one cell. */
typedef struct {
    void *ptr;            /* host pointer (malloc, my_malloc or mapped pinned) */
    cl_mem hostbuf;       /* pinned: the ALLOC_HOST_PTR buffer; use_host_ptr: the wrapper */
    int use_copy_buffer;  /* 1: map/unmap of hostbuf (uhp_transfer); 0: Write/ReadBuffer(ptr) */
} Host;

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* Returns 1 and fills *h, or 0 (cell is skipped, like E43 in pinned.cu). */
static int alloc_host(Env *e, enum Kind kind, size_t bytes, Host *h) {
    cl_int err;
    memset(h, 0, sizeof *h);
    switch (kind) {
    case KIND_MALLOC:
        h->ptr = malloc(bytes);
        return h->ptr != NULL;
    case KIND_MY_MALLOC: /* NULL at 256 MiB: the region is exactly 256 MiB */
        h->ptr = my_malloc(bytes);
        return h->ptr != NULL;
    case KIND_PINNED:
        h->hostbuf = clCreateBuffer(e->ctx, CL_MEM_ALLOC_HOST_PTR | CL_MEM_READ_WRITE, bytes, NULL, &err);
        if (!CL_ERR(err, "clCreateBuffer(ALLOC_HOST_PTR)")) return 0;
        h->ptr = clEnqueueMapBuffer(e->q, h->hostbuf, CL_TRUE, CL_MAP_READ | CL_MAP_WRITE, 0, bytes,
                                    0, NULL, NULL, &err);
        if (!CL_ERR(err, "clEnqueueMapBuffer")) { clReleaseMemObject(h->hostbuf); return 0; }
        return 1;
    case KIND_MY_MALLOC_UHP:
        h->ptr = my_malloc(bytes);
        if (h->ptr == NULL) return 0;
        h->hostbuf = clCreateBuffer(e->ctx, CL_MEM_USE_HOST_PTR | CL_MEM_READ_WRITE, bytes, h->ptr, &err);
        if (!CL_ERR(err, "clCreateBuffer(USE_HOST_PTR)")) { my_free(h->ptr); return 0; }
        h->use_copy_buffer = 1;
        return 1;
    default:
        return 0;
    }
}

static void free_host(Env *e, enum Kind kind, Host *h) {
    if (kind == KIND_MALLOC) free(h->ptr);
    else if (kind == KIND_MY_MALLOC) my_free(h->ptr);
    else if (kind == KIND_PINNED) { /* unmap BEFORE releasing the buffer */
        CL_OK(clEnqueueUnmapMemObject(e->q, h->hostbuf, h->ptr, 0, NULL, NULL));
        CL_OK(clFinish(e->q));
        CL_OK(clReleaseMemObject(h->hostbuf));
    } else { /* use_host_ptr: release the wrapper BEFORE giving the block back */
        CL_OK(clReleaseMemObject(h->hostbuf));
        my_free(h->ptr);
    }
}

/*
 * USE_HOST_PTR transfer. A first version timed clEnqueueCopyBuffer(hostbuf <-> dev)
 * and got 56.89-85.78 GB/s on a GTX 1650, which is above the PCIe 3.0 x16 limit: the
 * NVIDIA driver keeps a device-side copy of a USE_HOST_PTR buffer, so that copy
 * never crossed PCIe. Here we time the step that MUST move data across:
 *   H2D: map for writing (not timed), then unmap (timed): the device must see the
 *        host bytes after the unmap.
 *   D2H: overwrite hostbuf on the device (not timed), then map for reading (timed):
 *        the host block must hold the new bytes after the map.
 * Returns the event of the timed command, or NULL on error. *wall_ms covers it.
 */
static cl_event uhp_transfer(Env *e, const Host *h, size_t bytes, int h2d, double *wall_ms) {
    cl_event ev = NULL;
    cl_int err;
    if (h2d) {
        void *p = clEnqueueMapBuffer(e->q, h->hostbuf, CL_TRUE, CL_MAP_WRITE, 0, bytes, 0, NULL, NULL, &err);
        if (!CL_ERR(err, "clEnqueueMapBuffer(WRITE)")) return NULL;
        double t0 = now_ms();
        if (!CL_OK(clEnqueueUnmapMemObject(e->q, h->hostbuf, p, 0, NULL, &ev))) return NULL;
        if (!CL_OK(clWaitForEvents(1, &ev))) { clReleaseEvent(ev); return NULL; }
        *wall_ms = now_ms() - t0;
        return ev;
    }
    if (!CL_OK(clEnqueueCopyBuffer(e->q, e->dev, h->hostbuf, 0, 0, bytes, 0, NULL, NULL))) return NULL;
    if (!CL_OK(clFinish(e->q))) return NULL;
    double t0 = now_ms();
    void *p = clEnqueueMapBuffer(e->q, h->hostbuf, CL_TRUE, CL_MAP_READ, 0, bytes, 0, NULL, &ev, &err);
    if (!CL_ERR(err, "clEnqueueMapBuffer(READ)")) return NULL;
    *wall_ms = now_ms() - t0;
    if (!CL_OK(clEnqueueUnmapMemObject(e->q, h->hostbuf, p, 0, NULL, NULL)) || !CL_OK(clFinish(e->q))) {
        clReleaseEvent(ev);
        return NULL;
    }
    return ev;
}

/* One blocking copy. Fills *prof_ms (profiling) and *wall_ms. Returns 1 on success. */
static int timed_copy(Env *e, const Host *h, size_t bytes, int h2d, double *prof_ms, double *wall_ms) {
    cl_event ev = NULL;
    cl_int err;
    double t0 = now_ms();
    if (h->use_copy_buffer) {
        ev = uhp_transfer(e, h, bytes, h2d, wall_ms);
        if (ev == NULL) return 0;
    } else if (h2d) {
        err = clEnqueueWriteBuffer(e->q, e->dev, CL_TRUE, 0, bytes, h->ptr, 0, NULL, &ev);
        if (!CL_OK(err)) return 0;
    } else {
        err = clEnqueueReadBuffer(e->q, e->dev, CL_TRUE, 0, bytes, h->ptr, 0, NULL, &ev);
        if (!CL_OK(err)) return 0;
    }
    if (!h->use_copy_buffer) *wall_ms = now_ms() - t0;
    cl_ulong t_start = 0, t_end = 0;
    int ok = CL_OK(clGetEventProfilingInfo(ev, CL_PROFILING_COMMAND_START, sizeof t_start, &t_start, NULL)) &&
             CL_OK(clGetEventProfilingInfo(ev, CL_PROFILING_COMMAND_END, sizeof t_end, &t_end, NULL));
    CL_OK(clReleaseEvent(ev));
    if (!ok) return 0;
    *prof_ms = (double)(t_end - t_start) / 1e6; /* ns -> ms */
    return 1;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Median GB/s over N_RUNS copies after one warm-up. Fills *prof_gbps and *wall_gbps; 0 on error. */
static int median_gbps(Env *e, const Host *h, size_t bytes, int h2d, double *prof_gbps, double *wall_gbps) {
    double p[N_RUNS], w[N_RUNS], pw, ww;
    if (!timed_copy(e, h, bytes, h2d, &pw, &ww)) return 0; /* warm-up, discarded */
    for (int i = 0; i < N_RUNS; i++)
        if (!timed_copy(e, h, bytes, h2d, &p[i], &w[i])) return 0;
    qsort(p, N_RUNS, sizeof p[0], cmp_double);
    qsort(w, N_RUNS, sizeof w[0], cmp_double);
    /* GB/s = bytes / (ms / 1000 s) / 1e9 = bytes / (ms * 1e6) */
    *prof_gbps = p[N_RUNS / 2] > 0 ? (double)bytes / (p[N_RUNS / 2] * 1e6) : 0;
    *wall_gbps = (double)bytes / (w[N_RUNS / 2] * 1e6);
    return 1;
}

static void print_cell(double v, int ok) {
    if (!ok) printf(" error |");
    else printf(" %.2f |", v);
}

static void run_size(Env *e, size_t bytes, FILE *csv) {
    for (int k = 0; k < KIND_COUNT; k++) {
        Host h;
        if (!alloc_host(e, (enum Kind)k, bytes, &h)) {
            printf("| %zu | %s | skipped (host allocation failed) | skipped |\n", bytes / MIB, kind_name[k]);
            if (csv) fprintf(csv, "%zu,%s,,,,\n", bytes / MIB, kind_name[k]);
            continue;
        }
        memset(h.ptr, 0xA5, bytes); /* touch every page so faults are not timed */
        double hp = 0, hw = 0, dp = 0, dw = 0;
        int ok_h = median_gbps(e, &h, bytes, 1, &hp, &hw);
        int ok_d = median_gbps(e, &h, bytes, 0, &dp, &dw);
        printf("| %zu | %s |", bytes / MIB, kind_name[k]);
        print_cell(hp, ok_h);
        print_cell(dp, ok_d);
        printf("\n");
        fflush(stdout);
        if (csv) {
            fprintf(csv, "%zu,%s,", bytes / MIB, kind_name[k]);
            if (ok_h) fprintf(csv, "%.3f,", hp); else fprintf(csv, ",");
            if (ok_d) fprintf(csv, "%.3f,", dp); else fprintf(csv, ",");
            if (ok_h) fprintf(csv, "%.3f,", hw); else fprintf(csv, ",");
            if (ok_d) fprintf(csv, "%.3f\n", dw); else fprintf(csv, "\n");
        }
        free_host(e, (enum Kind)k, &h);
    }
}

static void get_str(cl_device_id d, cl_device_info what, char *buf, size_t n) {
    if (!CL_OK(clGetDeviceInfo(d, what, n, buf, NULL))) snprintf(buf, n, "(unavailable)");
}

/* Finds the first GPU on any platform. Returns 1 and fills *dev, or 0. */
static int pick_device(cl_device_id *dev) {
    cl_uint np = 0;
    if (!CL_OK(clGetPlatformIDs(0, NULL, &np)) || np == 0) return 0;
    cl_platform_id plats[16];
    if (np > 16) np = 16;
    if (!CL_OK(clGetPlatformIDs(np, plats, NULL))) return 0;
    for (cl_uint i = 0; i < np; i++) {
        cl_int err = clGetDeviceIDs(plats[i], CL_DEVICE_TYPE_GPU, 1, dev, NULL);
        if (err == CL_SUCCESS) {
            char pn[256] = "", pv[256] = "";
            clGetPlatformInfo(plats[i], CL_PLATFORM_NAME, sizeof pn, pn, NULL);
            clGetPlatformInfo(plats[i], CL_PLATFORM_VERSION, sizeof pv, pv, NULL);
            printf("Platform: %s (%s)\n", pn, pv);
            return 1;
        }
        if (err != CL_DEVICE_NOT_FOUND) CL_OK(err);
    }
    return 0;
}

int main(int argc, char **argv) {
    cl_device_id dev;
    cl_int err;
    if (!pick_device(&dev)) { /* same role as E40 in pinned.cu */
        fprintf(stderr, "bandwidth: no usable OpenCL GPU found\n");
        return 1;
    }
    char name[256], drv[256], ver[256], vendor[256];
    cl_ulong gmem = 0, maxalloc = 0;
    cl_uint align_bits = 0;
    get_str(dev, CL_DEVICE_NAME, name, sizeof name);
    get_str(dev, CL_DEVICE_VENDOR, vendor, sizeof vendor);
    get_str(dev, CL_DRIVER_VERSION, drv, sizeof drv);
    get_str(dev, CL_DEVICE_VERSION, ver, sizeof ver);
    if (!CL_OK(clGetDeviceInfo(dev, CL_DEVICE_GLOBAL_MEM_SIZE, sizeof gmem, &gmem, NULL))) return 1;
    if (!CL_OK(clGetDeviceInfo(dev, CL_DEVICE_MAX_MEM_ALLOC_SIZE, sizeof maxalloc, &maxalloc, NULL))) return 1;
    if (!CL_OK(clGetDeviceInfo(dev, CL_DEVICE_MEM_BASE_ADDR_ALIGN, sizeof align_bits, &align_bits, NULL))) return 1;
    printf("GPU: %s (%s)\n", name, vendor);
    printf("Driver version: %s, device version: %s\n", drv, ver);
    printf("Global memory: %llu MiB, max single allocation: %llu MiB, base address alignment: %u bits\n",
           (unsigned long long)(gmem / MIB), (unsigned long long)(maxalloc / MIB), align_bits);
    printf("Timed copies per cell: %d (median), plus 1 warm-up copy\n\n", N_RUNS);

    Env e = {0};
    e.ctx = clCreateContext(NULL, 1, &dev, NULL, NULL, &err);
    if (!CL_ERR(err, "clCreateContext")) return 1;
    /* clCreateCommandQueue is the 1.2 call; CL_QUEUE_PROFILING_ENABLE turns on event timestamps. */
    e.q = clCreateCommandQueue(e.ctx, dev, CL_QUEUE_PROFILING_ENABLE, &err);
    if (!CL_ERR(err, "clCreateCommandQueue")) return 1;

    FILE *csv = NULL;
    if (argc > 1) {
        csv = fopen(argv[1], "w");
        if (csv == NULL) { perror(argv[1]); return 1; }
        fprintf(csv, "size_mib,kind,h2d_gbps,d2h_gbps,h2d_wall_gbps,d2h_wall_gbps\n");
    }
    printf("| Size (MiB) | Host memory | H2D GB/s | D2H GB/s |\n|---|---|---|---|\n");
    for (size_t mib = 1; mib <= 256; mib *= 2) {
        size_t bytes = mib * MIB;
        e.dev = NULL;
        if (bytes > maxalloc) err = CL_MEM_OBJECT_ALLOCATION_FAILURE; /* E43 */
        else {
            e.dev = clCreateBuffer(e.ctx, CL_MEM_READ_WRITE, bytes, NULL, &err);
        }
        if (err != CL_SUCCESS) {
            printf("| %zu | all | skipped (device memory) | skipped |\n", mib);
            if (bytes <= maxalloc) CL_ERR(err, "clCreateBuffer(device)");
            continue;
        }
        run_size(&e, bytes, csv);
        CL_OK(clReleaseMemObject(e.dev));
    }
    if (csv) fclose(csv);
    CL_OK(clReleaseCommandQueue(e.q));
    CL_OK(clReleaseContext(e.ctx));
    return 0;
}

"""Plot CUDA vs OpenCL host<->device bandwidth per memory kind and size.

Usage:
  python3 opencl/plot.py CUDA_SRC OPENCL_CSV OUT.png [CUDA_CSV_OUT] [--title TEXT]

CUDA_SRC is either
  - the raw output of ./build/pinned (a "| Size (MiB) | Host memory | H2D GB/s |" table), or
  - cuda/results.md (run B from the main table, run D from the cudaHostRegister table).
Numbers are parsed, never retyped. OPENCL_CSV is the file written by `bandwidth <file.csv>`.
Top row: CUDA events vs OpenCL profiling time. Bottom row: CUDA events vs OpenCL
wall time (clock_gettime around the blocking call), because the two timers do not
cover the same work for pageable memory (see docs/opencl_vs_cuda.md).
CUDA_CSV_OUT, if given, receives the parsed CUDA numbers as CSV.
"""
import argparse
import csv

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402


def num(cell):
    try:
        return float(cell)
    except ValueError:
        return None  # "skipped" or empty


def parse_cuda(path):
    """Returns ({(kind, size_mib): (h2d, d2h)}, gpu_name or None)."""
    out, gpu, table = {}, None, None
    for line in open(path, encoding="utf-8"):
        if line.startswith("GPU: "):
            gpu = line[5:].strip()
        if line.startswith("| Size (MiB) | Host memory | H2D GB/s"):
            table = "raw"  # program output: Size, kind, H2D, D2H
            continue
        if line.startswith("| Size (MiB) | Host memory | H2D A"):
            table = "main"  # results.md: Size, kind, H2D A, B, C, D2H A, B, C
            continue
        if line.startswith("| Size (MiB) | my_malloc H2D | register H2D"):
            table = "reg"  # results.md stretch table, run D
            continue
        if not line.startswith("|"):
            table = None
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if table is None or cells[0].startswith("---"):
            continue
        if cells[1] == "all":  # "| 1 | all | skipped (device memory) |"
            continue
        size = int(cells[0])
        if table == "raw":
            out[(cells[1], size)] = (num(cells[2]), num(cells[3]))
        elif table == "main":
            out[(cells[1], size)] = (num(cells[3]), num(cells[6]))
        else:
            out[("my_malloc+register", size)] = (num(cells[2]), num(cells[5]))
    return out, gpu


def parse_opencl_csv(path):
    """Returns {(kind, size_mib): (h2d, d2h, h2d_wall, d2h_wall)}."""
    out = {}
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            out[(row["kind"], int(row["size_mib"]))] = (
                num(row["h2d_gbps"]), num(row["d2h_gbps"]),
                num(row["h2d_wall_gbps"]), num(row["d2h_wall_gbps"]))
    return out


def points(data, kind, idx):
    return sorted((s, v[idx]) for (k, s), v in data.items() if k == kind and v[idx] is not None)


PAIRS = [  # (label, CUDA kind, OpenCL kind, colour)
    ("malloc", "malloc", "malloc", "tab:blue"),
    ("my_malloc", "my_malloc", "my_malloc", "tab:orange"),
    ("pinned", "pinned", "pinned", "tab:green"),
    ("my_malloc registered / USE_HOST_PTR", "my_malloc+register", "my_malloc+use_host_ptr", "tab:red"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cuda_src")
    ap.add_argument("opencl_csv")
    ap.add_argument("png")
    ap.add_argument("cuda_csv_out", nargs="?")
    ap.add_argument("--title", default=None)
    a = ap.parse_args()
    cuda, gpu = parse_cuda(a.cuda_src)
    ocl = parse_opencl_csv(a.opencl_csv)
    if a.cuda_csv_out:
        with open(a.cuda_csv_out, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["size_mib", "kind", "h2d_gbps", "d2h_gbps"])
            for (k, s), (h, d) in sorted(cuda.items(), key=lambda x: (x[0][1], x[0][0])):
                w.writerow([s, k, "" if h is None else h, "" if d is None else d])

    fig, axes = plt.subplots(2, 2, figsize=(13, 9), sharey=True, sharex=True)
    rows = ((0, "OpenCL profiling"), (2, "OpenCL wall"))
    for r, (off, ocl_label) in enumerate(rows):
        for c, title in enumerate(("Host to device", "Device to host")):
            ax = axes[r][c]
            for label, ck, ok, colour in PAIRS:
                p = points(cuda, ck, c)
                if p:
                    ax.plot(*zip(*p), "-o", color=colour, markersize=4, label=f"CUDA events, {label}")
                p = points(ocl, ok, off + c)
                if p:
                    ax.plot(*zip(*p), "--s", color=colour, markersize=4, label=f"{ocl_label}, {label}")
            ax.set_xscale("log", base=2)
            ax.set_title(f"{title}: CUDA events vs {ocl_label}")
            ax.grid(True, alpha=0.3)
            if c == 0:
                ax.set_ylabel("GB/s (median of 11, 1 GB = 1e9 B)")
            if r == 1:
                ax.set_xlabel("Copy size (MiB)")
            if c == 1:
                ax.legend(fontsize=7, loc="upper left", bbox_to_anchor=(1.02, 1))
    title = a.title or f"CUDA ({gpu or 'see source'}) vs OpenCL"
    fig.suptitle(title)
    fig.tight_layout()
    fig.savefig(a.png, dpi=120)
    print(f"wrote {a.png}")


if __name__ == "__main__":
    main()

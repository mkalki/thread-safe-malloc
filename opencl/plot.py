"""Plot CUDA vs OpenCL host<->device bandwidth per memory kind and size.

Usage: python3 opencl/plot.py cuda/results.md opencl/results_opencl.csv out.png [cuda_out.csv]

CUDA numbers are read straight from the tables in cuda/results.md, so nothing is
retyped: run B from the main table, run D from the cudaHostRegister table.
OpenCL numbers come from the CSV written by `bandwidth <file.csv>`.
Optionally writes the parsed CUDA numbers as CSV (same columns as OpenCL).
"""
import csv
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402


def num(cell):
    try:
        return float(cell)
    except ValueError:
        return None  # "skipped"


def parse_cuda_md(path):
    """Returns {(kind, size_mib): (h2d, d2h)} for run B and the register stretch (run D)."""
    out = {}
    table = None
    for line in open(path, encoding="utf-8"):
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if line.startswith("| Size (MiB) | Host memory | H2D A"):
            table = "main"
            continue
        if line.startswith("| Size (MiB) | my_malloc H2D | register H2D"):
            table = "reg"
            continue
        if not line.startswith("|"):
            table = None
            continue
        if table is None or cells[0].startswith("---"):
            continue
        size = int(cells[0])
        if table == "main":  # Size, kind, H2D A, B, C, D2H A, B, C
            out[(cells[1], size)] = (num(cells[3]), num(cells[6]))
        else:  # Size, my_malloc H2D, register H2D, pinned H2D, my_malloc D2H, register D2H, pinned D2H
            out[("my_malloc+register", size)] = (num(cells[2]), num(cells[5]))
    return out


def parse_opencl_csv(path):
    out = {}
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            out[(row["kind"], int(row["size_mib"]))] = (num(row["h2d_gbps"]), num(row["d2h_gbps"]))
    return out


def series(data, kind):
    pts = sorted((s, v) for (k, s), v in data.items() if k == kind)
    return pts


def main():
    cuda_md, ocl_csv, png = sys.argv[1], sys.argv[2], sys.argv[3]
    cuda = parse_cuda_md(cuda_md)
    ocl = parse_opencl_csv(ocl_csv)
    if len(sys.argv) > 4:
        with open(sys.argv[4], "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["size_mib", "kind", "h2d_gbps", "d2h_gbps"])
            for (k, s), (h, d) in sorted(cuda.items(), key=lambda x: (x[0][1], x[0][0])):
                w.writerow([s, k, "" if h is None else h, "" if d is None else d])
    pairs = [  # (label, CUDA kind, OpenCL kind, colour)
        ("malloc", "malloc", "malloc", "tab:blue"),
        ("my_malloc", "my_malloc", "my_malloc", "tab:orange"),
        ("pinned", "pinned", "pinned", "tab:green"),
        ("my_malloc registered / USE_HOST_PTR", "my_malloc+register", "my_malloc+use_host_ptr", "tab:red"),
    ]
    fig, axes = plt.subplots(1, 2, figsize=(12, 4.8), sharey=True)
    for ax, idx, title in ((axes[0], 0, "Host to device"), (axes[1], 1, "Device to host")):
        for label, ck, ok, colour in pairs:
            for data, kind, style, api in ((cuda, ck, "-o", "CUDA"), (ocl, ok, "--s", "OpenCL")):
                pts = [(s, v[idx]) for s, v in series(data, kind) if v[idx] is not None]
                if pts:
                    ax.plot([p[0] for p in pts], [p[1] for p in pts], style, color=colour,
                            label=f"{api} {label}", markersize=4)
        ax.set_xscale("log", base=2)
        ax.set_xlabel("Copy size (MiB)")
        ax.set_title(title)
        ax.grid(True, alpha=0.3)
    axes[0].set_ylabel("GB/s (median of 11, 1 GB = 1e9 B)")
    axes[1].legend(fontsize=7, loc="upper left", bbox_to_anchor=(1.02, 1))
    fig.suptitle("CUDA: Tesla T4 (Colab, run B / run D)   OpenCL: GTX 1650 laptop (Windows)  - different machines")
    fig.tight_layout()
    fig.savefig(png, dpi=120)
    print(f"wrote {png}")


if __name__ == "__main__":
    main()

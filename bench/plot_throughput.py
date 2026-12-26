"""Throughput vs threads for glibc and my_malloc, read from bench/results.md.

Usage: python3 bench/plot_throughput.py bench/results.md docs/throughput.png

Parses the "| Threads | glibc Mops/s (median) | glibc range | ..." table, so no
number is retyped. Bars show the median; error bars show the min to max range
of the 5 timed runs. Each pair is labelled with the my_malloc / glibc ratio.
"""
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402


def parse(path):
    rows, in_table = [], False
    for line in open(path, encoding="utf-8"):
        if line.startswith("| Threads | glibc Mops/s"):
            in_table = True
            continue
        if not in_table:
            continue
        if not line.startswith("|"):
            break
        c = [x.strip() for x in line.strip().strip("|").split("|")]
        if c[0].startswith("---"):
            continue
        g_lo, g_hi = (float(x) for x in c[2].split(" to "))
        m_lo, m_hi = (float(x) for x in c[4].split(" to "))
        rows.append((int(c[0]), float(c[1]), g_lo, g_hi, float(c[3]), m_lo, m_hi, float(c[5])))
    return rows


def main():
    rows = parse(sys.argv[1])
    threads = [r[0] for r in rows]
    x = range(len(rows))
    w = 0.38
    fig, ax = plt.subplots(figsize=(8, 4.6))
    for off, med, lo, hi, label, colour in ((-w / 2, 1, 2, 3, "glibc malloc", "tab:blue"),
                                            (w / 2, 4, 5, 6, "my_malloc", "tab:orange")):
        meds = [r[med] for r in rows]
        err = [[r[med] - r[lo] for r in rows], [r[hi] - r[med] for r in rows]]
        ax.bar([i + off for i in x], meds, w, yerr=err, capsize=3, color=colour, label=label)
    for i, r in zip(x, rows):
        ax.annotate(f"{r[4]:.2f}\n({r[7]:.2f}x)", (i + w / 2, r[6]), xytext=(0, 4),  # above the max whisker
                    textcoords="offset points", ha="center", fontsize=8)
    ax.set_xticks(list(x))
    ax.set_xticklabels([str(t) for t in threads])
    ax.set_xlabel("Threads")
    ax.set_ylabel("Million operations / s (median of 5)")
    ax.set_title("Throughput vs threads (bars: median, whiskers: min to max)\n"
                 "labels: my_malloc Mops/s (my_malloc / glibc)", fontsize=10)
    ax.legend()
    ax.grid(True, axis="y", alpha=0.3)
    fig.text(0.01, 0.01, "i5-11300H, 8 CPUs, WSL2, gcc 13.3.0 -O2, glibc 2.39, one execution of make bench",
             fontsize=7, color="0.4")
    fig.tight_layout(rect=(0, 0.03, 1, 1))
    fig.savefig(sys.argv[2], dpi=120)
    print(f"wrote {sys.argv[2]}")


if __name__ == "__main__":
    main()

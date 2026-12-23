#!/usr/bin/env python3
"""Reads the CSV written by chainbench and creates the performance graphs and tables.
   usage:  python3 tools/make_graphs.py results.csv [output-folder]
Needs matplotlib (pip install matplotlib)."""
import csv, sys, os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

src = sys.argv[1] if len(sys.argv) > 1 else "results.csv"
out = sys.argv[2] if len(sys.argv) > 2 else "."
os.makedirs(out, exist_ok=True)
data = {}
for r in csv.DictReader(open(src)):
    data.setdefault(r["kind"], {}).setdefault(int(r["size"]), {})[int(r["threads"])] = float(r["seconds"])

titles = {"mining": "Proof-of-work search", "validation": "Signature validation"}
units = {"mining": "hashes", "validation": "transactions"}
lines = []
for kind, sizes in data.items():
    fig, ax = plt.subplots(1, 3, figsize=(13, 3.8))
    for size, per in sorted(sizes.items()):
        th = sorted(per)
        t1 = per[1]
        sp = [t1 / per[t] for t in th]
        ax[0].plot(th, [per[t] for t in th], marker="o", label="%s %s" % (format(size, ","), units[kind]))
        ax[1].plot(th, sp, marker="o", label="%s" % format(size, ","))
        ax[2].plot(th, [s / t for s, t in zip(sp, th)], marker="o", label="%s" % format(size, ","))
        for t in th:
            lines.append("%s,%d,%d,%.4f,%.2f,%.2f" % (kind, size, t, per[t], t1 / per[t], t1 / per[t] / t))
    ax[1].plot(sorted(next(iter(sizes.values()))), sorted(next(iter(sizes.values()))), "k--", label="ideal")
    ax[0].set_title(titles[kind] + ": time (s)"); ax[1].set_title("Speedup T(1)/T(P)"); ax[2].set_title("Efficiency speedup/P")
    for a in ax: a.set_xlabel("threads"); a.set_xticks(sorted(next(iter(sizes.values())))); a.grid(alpha=.3)
    ax[0].legend(fontsize=8); ax[1].legend(fontsize=8)
    fig.tight_layout(); fig.savefig(os.path.join(out, "graph_%s.png" % kind), dpi=130); plt.close(fig)
open(os.path.join(out, "performance_table.csv"), "w").write("kind,size,threads,seconds,speedup,efficiency\n" + "\n".join(lines) + "\n")
print("wrote graph_mining.png, graph_validation.png and performance_table.csv to", out)

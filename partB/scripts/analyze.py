#!/usr/bin/env python3
"""Analyse Part B experiments: per-backend request distribution (B13) and the
health-probe signal, writing plots and results/summary.{json,md}.
"""
import argparse
import csv
import json
import os
import re
from collections import defaultdict

import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

ALGOS = ["least-depth", "least-inflight", "round-robin"]

# Matches the LB shutdown-summary lines (B5), e.g.:
#   backend 0 (127.0.0.1:9001) : 4289 requests (21.4225%)
LINE_RE = re.compile(
    r"backend (\d+) \(([\d.]+):(\d+)\) : (\d+) requests \(([\d.]+)%\)")


def load_distribution(logs_dir, results_dir):
    """Parse each LB log's per-backend counts; also (re)write distribution.csv."""
    dist = defaultdict(dict)
    rows_out = []
    for algo in ALGOS:
        path = os.path.join(logs_dir, f"lb_{algo}.log")
        if not os.path.exists(path):
            continue
        for line in open(path):
            m = LINE_RE.search(line)
            if not m:
                continue
            b = int(m.group(1))
            dist[algo][b] = {"port": int(m.group(3)),
                             "count": int(m.group(4)),
                             "frac": float(m.group(5))}
            rows_out.append((algo, b, m.group(3), m.group(4), m.group(5)))
    with open(os.path.join(results_dir, "distribution.csv"), "w") as f:
        w = csv.writer(f)
        w.writerow(["algo", "backend", "port", "count", "fraction_pct"])
        w.writerows(rows_out)
    return dist


def load_health(path):
    # backend -> list of (timestamp, status, rtt, depth)
    series = defaultdict(list)
    if not os.path.exists(path):
        return series
    with open(path) as f:
        for r in csv.DictReader(f):
            depth = int(r["queue_depth"]) if r["queue_depth"] != "" else None
            series[int(r["backend"])].append(
                (int(r["timestamp"]), r["status"], float(r["rtt_ms"]), depth))
    return series


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--results", default="results")
    ap.add_argument("--logs", default="logs")
    ap.add_argument("--plots", default="plots")
    args = ap.parse_args()
    os.makedirs(args.plots, exist_ok=True)

    dist = load_distribution(args.logs, args.results)
    algos = [a for a in ALGOS if a in dist]
    backends = sorted({b for a in algos for b in dist[a]})

    summary = {"distribution": {}, "health": {}}
    for a in algos:
        summary["distribution"][a] = {
            str(b): dist[a][b] for b in backends if b in dist[a]}
        fracs = [dist[a][b]["frac"] for b in backends if b in dist[a]]
        summary["distribution"][a]["spread_pp"] = round(max(fracs) - min(fracs), 2)
        summary["distribution"][a]["slow_backend_pct"] = dist[a].get(0, {}).get("frac")

    palette = ["#1b998b", "#e0607e", "#2d3047", "#ffb400"]
    x = np.arange(len(backends))
    w = 0.26
    fig, ax = plt.subplots(figsize=(6.0, 3.4))
    for i, a in enumerate(algos):
        vals = [dist[a].get(b, {}).get("frac", 0) for b in backends]
        ax.bar(x + (i - 1) * w, vals, w, label=a, color=palette[i % len(palette)])
    ax.axhline(25, ls="--", lw=1.0, color="#555", label="uniform (25%)")
    ax.set_xticks(x)
    ax.set_xticklabels([f"b{b}" + (" (slow)" if b == 0 else "") for b in backends])
    ax.set_ylabel("share of requests (%)")
    ax.set_title("Per-backend request distribution (B13)")
    ax.grid(axis="y", ls=":", lw=0.6, color="#bbbbbb", alpha=0.7); ax.set_axisbelow(True)
    ax.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(os.path.join(args.plots, "distribution.png"), dpi=96)
    plt.close(fig)

    # ---- health signal: queue depth over time, per backend, for least-depth ----
    for a in algos:
        health = load_health(os.path.join(args.logs, f"health_{a}.csv"))
        if not health:
            continue
        # average queue depth from healthy probes
        avg_depth = {}
        for b, rows in health.items():
            ds = [d for (_, s, _, d) in rows if s == "healthy" and d is not None]
            avg_depth[str(b)] = round(sum(ds) / len(ds), 2) if ds else None
        summary["health"][a] = {"avg_queue_depth": avg_depth}

        if a == "least-depth":
            palette = ["#1b998b", "#e0607e", "#2d3047", "#ffb400"]
            fig, ax = plt.subplots(figsize=(6.0, 3.4))
            for j, b in enumerate(sorted(health)):
                rows = health[b]
                t0 = rows[0][0]
                ts = [(t - t0) / 1000.0 for (t, s, _, d) in rows if d is not None]
                ds = [d for (_, s, _, d) in rows if d is not None]
                ax.step(ts, ds, where="post", marker="o", ms=3, lw=1.6,
                        color=palette[j % len(palette)],
                        label=f"b{b}" + (" (slow)" if b == 0 else ""))
            ax.set_xlabel("time (s)")
            ax.set_ylabel("HEALTH queue depth")
            ax.set_title("Probe queue depth over time (least-depth run)")
            ax.grid(ls=":", lw=0.6, color="#bbbbbb", alpha=0.7); ax.set_axisbelow(True)
            ax.legend(fontsize=8)
            fig.tight_layout()
            fig.savefig(os.path.join(args.plots, "queue_depth_least-depth.png"), dpi=96)
            plt.close(fig)

    # ---- write summaries ----
    with open(os.path.join(args.results, "summary.json"), "w") as f:
        json.dump(summary, f, indent=2)

    lines = ["# Part B experiment summary\n", "## Per-backend distribution (B13)\n",
             "| algo | b0 (slow) | b1 | b2 | b3 | spread (pp) |",
             "|---|---|---|---|---|---|"]
    for a in algos:
        cells = [f"{dist[a].get(b, {}).get('frac', 0):.1f}%" for b in backends]
        spread = summary["distribution"][a]["spread_pp"]
        lines.append(f"| {a} | " + " | ".join(cells) + f" | {spread} |")
    lines.append("\n## Average HEALTH queue depth per backend (healthy probes)\n")
    lines.append("| algo | " + " | ".join(f"b{b}" for b in backends) + " |")
    lines.append("|---|" + "---|" * len(backends))
    for a in algos:
        if a in summary["health"]:
            ad = summary["health"][a]["avg_queue_depth"]
            lines.append(f"| {a} | " + " | ".join(
                str(ad.get(str(b), "-")) for b in backends) + " |")
    with open(os.path.join(args.results, "summary.md"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"\nplots -> {args.plots}/  summary -> {args.results}/summary.json, summary.md")


if __name__ == "__main__":
    main()

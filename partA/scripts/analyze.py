#!/usr/bin/env python3
"""Analyse the metrics CSVs from run_experiments.sh (A19-A23, A28-A29).

Computes, per run: waiting p50/p99 and throughput (A19, A20, A22); at the
reference configuration the normalised-slowdown table by size class (A21); and
the RR-vs-DRR comparison (A29): forfeited_bytes per size class, A14 fire count,
and long-line slowdown. Writes plots to plots/ and machine-readable results to
results/summary.json plus a human table to results/summary.md.
"""
import argparse
import csv
import glob
import json
import math
import os
import re

import numpy as np

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

REF_POLICIES = ["fcfs", "sjf", "rr", "drr"]
ALL_RUNS = ["fcfs", "sjf", "rr", "drr", "fcfs_st1", "rr_st1", "rr_repeat", "drr_repeat"]
SIZE_CLASSES = ["small", "medium", "large"]


def size_class(fname):
    if fname.startswith("small_short"):  return "small"
    if fname.startswith("medium_short"): return "medium"
    if fname.startswith("large_short"):  return "large"
    if fname.startswith("large_long"):   return "large"
    return "other"


def is_longline(fname):
    return fname.startswith("large_long")


def nearest_rank(sorted_vals, p):
    """Nearest-rank percentile (A22): idx = ceil(p/100 * N) - 1."""
    n = len(sorted_vals)
    if n == 0:
        return float("nan")
    idx = math.ceil(p / 100.0 * n) - 1
    idx = max(0, min(n - 1, idx))
    return sorted_vals[idx]


def load_run(results_dir, label, n_seed):
    """Load a run's CSV, drop the n_seed sequential seed rows (earliest arrival)."""
    path = os.path.join(results_dir, f"metrics_{label}.csv")
    rows = []
    with open(path) as f:
        for r in csv.DictReader(f):
            rows.append({
                "op": r["op"],
                "filename": r["filename"],
                "bytes": int(r["bytes"]),
                "rounds": int(r["rounds"]),
                "forfeited": int(r["forfeited_bytes"]),
                "arrival": int(r["arrival_ns"]),
                "start": int(r["start_ns"]),
                "finish": int(r["finish_ns"]),
            })
    rows.sort(key=lambda x: x["arrival"])
    seeds, measured = rows[:n_seed], rows[n_seed:]
    if any(s["op"] != "PUT" for s in seeds):
        print(f"  warning[{label}]: some of the first {n_seed} rows are not PUT")
    for r in measured:
        r["waiting_ns"] = r["start"] - r["arrival"]
        r["response_ns"] = r["finish"] - r["arrival"]
        r["class"] = size_class(r["filename"])
        r["longline"] = is_longline(r["filename"])
    return measured


def a14_count(results_dir, label):
    log = os.path.join(results_dir, f"log_{label}.txt")
    if not os.path.exists(log):
        return None
    with open(log) as f:
        m = re.search(r"A14 fired\s*:\s*(\d+)", f.read())
    return int(m.group(1)) if m else None


def run_metrics(rows):
    waiting = sorted(r["waiting_ns"] for r in rows)
    arrivals = [r["arrival"] for r in rows]
    finishes = [r["finish"] for r in rows]
    span_ns = max(finishes) - min(arrivals)
    thr = len(rows) / (span_ns / 1e9) if span_ns > 0 else float("nan")
    return {
        "n": len(rows),
        "waiting_p50_ms": nearest_rank(waiting, 50) / 1e6,
        "waiting_p99_ms": nearest_rank(waiting, 99) / 1e6,
        "throughput_reqps": thr,
    }


def slowdown_table(rows):
    """Normalised slowdown = response_ns / bytes (ns/byte), median + p99 per class."""
    out = {}
    for cls in SIZE_CLASSES:
        vals = sorted(r["response_ns"] / r["bytes"] for r in rows
                      if r["class"] == cls and r["bytes"] > 0)
        if vals:
            out[cls] = {"n": len(vals),
                        "median": nearest_rank(vals, 50),
                        "p99": nearest_rank(vals, 99)}
    return out


def forfeited_by_class(rows):
    out = {cls: 0 for cls in SIZE_CLASSES}
    for r in rows:
        out[r["class"]] += r["forfeited"]
    return out


def longline_stats(rows):
    vals = sorted(r["response_ns"] / r["bytes"] for r in rows
                  if r["longline"] and r["bytes"] > 0)
    forf = sum(r["forfeited"] for r in rows if r["longline"])
    if not vals:
        return {"n": 0, "median": None, "p99": None, "forfeited": forf}
    return {"n": len(vals), "median": nearest_rank(vals, 50),
            "p99": nearest_rank(vals, 99), "forfeited": forf}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--results", default="results")
    ap.add_argument("--workload", default="workload")
    ap.add_argument("--q", type=int, default=8192)
    ap.add_argument("--n", type=int, default=2000)
    ap.add_argument("--plots", default="plots")
    args = ap.parse_args()

    n_seed = len([f for f in os.listdir(args.workload)
                  if os.path.isfile(os.path.join(args.workload, f))])
    os.makedirs(args.plots, exist_ok=True)

    runs = {}
    for label in ALL_RUNS:
        if not os.path.exists(os.path.join(args.results, f"metrics_{label}.csv")):
            continue
        rows = load_run(args.results, label, n_seed)
        runs[label] = {
            "rows": rows,
            "metrics": run_metrics(rows),
            "a14": a14_count(args.results, label),
        }

    summary = {"q": args.q, "n": args.n, "n_seed": n_seed, "runs": {}, "slowdown": {}}
    for label, d in runs.items():
        st = 1 if label.endswith("_st1") else 4
        summary["runs"][label] = {"server_threads": st, "a14": d["a14"], **d["metrics"]}
    for pol in REF_POLICIES:
        if pol in runs:
            summary["slowdown"][pol] = slowdown_table(runs[pol]["rows"])

    # A29: rr vs drr, with the long-line files isolated as their own subset.
    a29 = {}
    for pol in ("rr", "drr"):
        if pol in runs:
            a29[pol] = {
                "forfeited_by_class": forfeited_by_class(runs[pol]["rows"]),
                "a14": runs[pol]["a14"],
                "longline": longline_stats(runs[pol]["rows"]),
                "longline_slowdown_median": longline_stats(runs[pol]["rows"])["median"],
            }
    # A28: the reference rr/drr long-line medians are close, so a repeat pair was
    # run; report both the original and the repeat value.
    a29["repeat"] = {}
    for pol in ("rr", "drr"):
        rep = f"{pol}_repeat"
        if rep in runs:
            a29["repeat"][pol] = longline_stats(runs[rep]["rows"])["median"]
    summary["a29"] = a29

    with open(os.path.join(args.results, "summary.json"), "w") as f:
        json.dump(summary, f, indent=2)

    # ---- human-readable table ----
    lines = []
    lines.append("# Part A experiment summary\n")
    lines.append(f"Q = {args.q} bytes, N = {args.n} requests/run, "
                 f"{n_seed} seed files excluded.\n")
    lines.append("## Per-run (A28)\n")
    lines.append("| run | server_threads | waiting p50 (ms) | waiting p99 (ms) | throughput (req/s) | A14 fired |")
    lines.append("|---|---|---|---|---|---|")
    for label in ALL_RUNS:
        if label not in runs:
            continue
        m = runs[label]["metrics"]
        st = 1 if label.endswith("_st1") else 4
        a14 = runs[label]["a14"]
        lines.append(f"| {label} | {st} | {m['waiting_p50_ms']:.4f} | "
                     f"{m['waiting_p99_ms']:.4f} | {m['throughput_reqps']:.0f} | "
                     f"{a14 if a14 is not None else '-'} |")
    lines.append("\n## Normalised slowdown, median ns/byte (A21, reference config)\n")
    lines.append("| policy | small | medium | large |")
    lines.append("|---|---|---|---|")
    for pol in REF_POLICIES:
        if pol not in summary["slowdown"]:
            continue
        s = summary["slowdown"][pol]
        cells = [f"{s[cls]['median']:.2f}" if cls in s else "-" for cls in SIZE_CLASSES]
        lines.append(f"| {pol} | " + " | ".join(cells) + " |")
    lines.append("\n## Normalised slowdown, p99 ns/byte (A21, reference config)\n")
    lines.append("| policy | small | medium | large |")
    lines.append("|---|---|---|---|")
    for pol in REF_POLICIES:
        if pol not in summary["slowdown"]:
            continue
        s = summary["slowdown"][pol]
        cells = [f"{s[cls]['p99']:.2f}" if cls in s else "-" for cls in SIZE_CLASSES]
        lines.append(f"| {pol} | " + " | ".join(cells) + " |")
    lines.append("\n## RR vs DRR (A29)\n")
    lines.append("Large now includes the long-line files; the long-line subset "
                 "is reported separately below.\n")
    lines.append("| class | rr forfeited | drr forfeited |")
    lines.append("|---|---|---|")
    for cls in SIZE_CLASSES:
        rrf = a29.get("rr", {}).get("forfeited_by_class", {}).get(cls, 0)
        drf = a29.get("drr", {}).get("forfeited_by_class", {}).get(cls, 0)
        lines.append(f"| {cls} | {rrf} | {drf} |")
    rl = a29.get("rr", {}).get("longline", {})
    dl = a29.get("drr", {}).get("longline", {})
    lines.append(f"| long-line subset | {rl.get('forfeited')} | {dl.get('forfeited')} |")
    lines.append(f"\nA14 fired: rr = {a29.get('rr', {}).get('a14')}, "
                 f"drr = {a29.get('drr', {}).get('a14')}")
    lines.append("\n## Long-line slowdown, median ns/byte (A28 repeat pair)\n")
    lines.append("| policy | reference run | repeat run |")
    lines.append("|---|---|---|")
    for pol in ("rr", "drr"):
        ref = a29.get(pol, {}).get("longline_slowdown_median")
        rep = a29.get("repeat", {}).get(pol)
        rs = f"{ref:.2f}" if ref is not None else "-"
        ps = f"{rep:.2f}" if rep is not None else "-"
        lines.append(f"| {pol} | {rs} | {ps} |")
    with open(os.path.join(args.results, "summary.md"), "w") as f:
        f.write("\n".join(lines) + "\n")

    make_plots(runs, summary, a29, args.plots)
    print("\n".join(lines))
    print(f"\nplots -> {args.plots}/  summary -> {args.results}/summary.json, summary.md")


PALETTE = ["#1b998b", "#e0607e", "#2d3047", "#ffb400"]
GRID = dict(axis="x", ls=":", lw=0.6, color="#bbbbbb", alpha=0.7)


def make_plots(runs, summary, a29, plots_dir):
    pols = [p for p in REF_POLICIES if p in runs]

    p50 = [runs[p]["metrics"]["waiting_p50_ms"] for p in pols]
    p99 = [runs[p]["metrics"]["waiting_p99_ms"] for p in pols]
    y = np.arange(len(pols)); h = 0.38
    fig, ax = plt.subplots(figsize=(6.0, 3.4))
    ax.barh(y - h/2, p50, h, label="p50", color=PALETTE[0])
    ax.barh(y + h/2, p99, h, label="p99", color=PALETTE[1])
    ax.set_yticks(y); ax.set_yticklabels([p.upper() for p in pols])
    ax.invert_yaxis()
    ax.set_xlabel("waiting time (ms)")
    ax.set_title("Waiting time by policy (reference config)")
    ax.grid(**GRID); ax.set_axisbelow(True)
    ax.legend(); fig.tight_layout()
    fig.savefig(os.path.join(plots_dir, "waiting_by_policy.png"), dpi=96)
    plt.close(fig)

    labels = [l for l in ALL_RUNS if l in runs and not l.endswith("_repeat")]
    thr = [runs[l]["metrics"]["throughput_reqps"] for l in labels]
    y = np.arange(len(labels))
    fig, ax = plt.subplots(figsize=(6.0, 3.4))
    ax.barh(y, thr, color=PALETTE[2])
    ax.set_yticks(y); ax.set_yticklabels(labels)
    ax.invert_yaxis()
    ax.set_xlabel("throughput (req/s)")
    ax.set_title("Throughput per run (A20)")
    ax.grid(**GRID); ax.set_axisbelow(True)
    fig.tight_layout()
    fig.savefig(os.path.join(plots_dir, "throughput.png"), dpi=96)
    plt.close(fig)

    classes = list(SIZE_CLASSES)
    x = np.arange(len(classes)); w = 0.2
    fig, ax = plt.subplots(figsize=(6.2, 3.6))
    for i, pol in enumerate(pols):
        s = summary["slowdown"].get(pol, {})
        vals = [s[c]["median"] if c in s else 0 for c in classes]
        ax.bar(x + (i - 1.5) * w, vals, w, label=pol.upper(), color=PALETTE[i])
    ax.set_xticks(x); ax.set_xticklabels(classes)
    ax.set_ylabel("median slowdown (ns/byte)")
    ax.set_title("Normalised slowdown by size class (A21)")
    ax.grid(axis="y", ls=":", lw=0.6, color="#bbbbbb", alpha=0.7); ax.set_axisbelow(True)
    ax.legend(); fig.tight_layout()
    fig.savefig(os.path.join(plots_dir, "slowdown_by_class.png"), dpi=96)
    plt.close(fig)

    if "rr" in a29 and "drr" in a29:
        x = np.arange(len(SIZE_CLASSES)); w = 0.38
        rrf = [a29["rr"]["forfeited_by_class"].get(c, 0) for c in SIZE_CLASSES]
        drf = [a29["drr"]["forfeited_by_class"].get(c, 0) for c in SIZE_CLASSES]
        fig, ax = plt.subplots(figsize=(6.0, 3.4))
        ax.bar(x - w/2, rrf, w, label="RR", color=PALETTE[0])
        ax.bar(x + w/2, drf, w, label="DRR", color=PALETTE[3])
        ax.set_xticks(x); ax.set_xticklabels(SIZE_CLASSES)
        ax.set_ylabel("forfeited bytes (sum)")
        ax.set_title("Forfeited allowance: RR vs DRR (A29)")
        ax.grid(axis="y", ls=":", lw=0.6, color="#bbbbbb", alpha=0.7); ax.set_axisbelow(True)
        ax.legend(); fig.tight_layout()
        fig.savefig(os.path.join(plots_dir, "forfeited_rr_vs_drr.png"), dpi=96)
        plt.close(fig)


if __name__ == "__main__":
    main()

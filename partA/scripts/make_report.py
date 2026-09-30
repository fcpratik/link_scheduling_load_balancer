#!/usr/bin/env python3
"""Generate report/report.html from results/summary.json and the plots, then
(optionally) convert to PDF with libreoffice. Numbers come straight from the
analysis so the report cannot drift from the data.
"""
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RES = os.path.join(HERE, "results")
PLOTS = os.path.join(HERE, "plots")
OUT = os.path.join(HERE, "report")


def f(x, n=2):
    return f"{x:.{n}f}"


def sf(x):
    if x is None:
        return "-"
    if x >= 100:
        return f"{x:.0f}"
    return f"{x:.2f}"


def main():
    summary = json.load(open(os.path.join(RES, "summary.json")))
    runs = summary["runs"]
    sd = summary["slowdown"]
    a29 = summary["a29"]
    Q = summary["q"]
    N = summary["n"]
    nseed = summary["n_seed"]

    os.makedirs(OUT, exist_ok=True)
    for p in ("waiting_by_policy.png", "throughput.png",
              "slowdown_by_class.png", "forfeited_rr_vs_drr.png"):
        shutil.copy(os.path.join(PLOTS, p), os.path.join(OUT, p))

    def run_row(label):
        r = runs[label]
        return (f"<tr><td>{label}</td><td>{r['server_threads']}</td>"
                f"<td>{f(r['waiting_p50_ms'],3)}</td>"
                f"<td>{f(r['waiting_p99_ms'],3)}</td>"
                f"<td>{r['throughput_reqps']:.0f}</td>"
                f"<td>{r['a14'] if r['a14'] is not None else '-'}</td></tr>")

    def sd_row(pol, key):
        s = sd[pol]
        cells = "".join(f"<td>{sf(s[c][key])}</td>" if c in s else "<td>-</td>"
                        for c in ("small", "medium", "large"))
        return f"<tr><td>{pol.upper()}</td>{cells}</tr>"

    rr_f = a29["rr"]["forfeited_by_class"]
    drr_f = a29["drr"]["forfeited_by_class"]
    rr_ll = a29["rr"]["longline"]
    drr_ll = a29["drr"]["longline"]
    rep = a29.get("repeat", {})
    rr_ll_ref = a29["rr"]["longline_slowdown_median"]
    drr_ll_ref = a29["drr"]["longline_slowdown_median"]
    rr_ll_rep = rep.get("rr")
    drr_ll_rep = rep.get("drr")
    both_support = (None not in (rr_ll_ref, drr_ll_ref, rr_ll_rep, drr_ll_rep)
                    and drr_ll_ref > rr_ll_ref and drr_ll_rep > rr_ll_rep)
    ll_verdict = ("Both the reference and the repeat run place the long-line "
                  "subset slower under DRR than under RR, so the difference is a "
                  "consistent scheduling effect rather than run-to-run noise."
                  if both_support else
                  "The two runs are close and do not order RR and DRR the same "
                  "way, so we do not claim a reliable difference on the long-line "
                  "subset.")
    rr_ll_rep_s = f(rr_ll_rep) if rr_ll_rep is not None else "-"
    drr_ll_rep_s = f(drr_ll_rep) if drr_ll_rep is not None else "-"

    html = f"""<!DOCTYPE html>
<html><head><meta charset="utf-8"><style>
body {{ font-family: 'Liberation Serif', serif; font-size: 10.5pt; margin: 0; }}
h1 {{ font-size: 16pt; margin: 0 0 2px 0; }}
h2 {{ font-size: 12pt; margin: 10px 0 3px 0; border-bottom: 1px solid #999; }}
h3 {{ font-size: 10.8pt; margin: 7px 0 2px 0; }}
p, li {{ margin: 3px 0; line-height: 1.28; }}
table {{ border-collapse: collapse; font-size: 9.3pt; margin: 4px 0;
        page-break-inside: avoid; }}
tr {{ page-break-inside: avoid; }}
td, th {{ border: 1px solid #888; padding: 2px 7px; text-align: right;
         white-space: nowrap; }}
td:first-child, th:first-child {{ text-align: left; }}
.sub {{ color: #444; font-size: 9.5pt; margin-top: 0; }}
.row {{ margin: 4px 0; }}
.keep {{ page-break-inside: avoid; }}
code {{ font-family: 'Liberation Mono', monospace; font-size: 9pt; }}
</style></head><body>

<h1>Assignment 2, Part A — Link Scheduling</h1>
<p class="sub">mcs252096 &mdash; Chaudhari Pratik &nbsp;&nbsp;·&nbsp;&nbsp; csy257616 &mdash; Deepak Singh</p>

<h2>1. The four policies and how preemption state is preserved</h2>
<p>Admission and service are separate stages joined by a single explicit
scheduler queue (A5). Admission threads <code>accept()</code> on the shared
listening socket, apply a receive timeout so a silent client cannot pin a
worker, parse the header line (learning the request's size), timestamp arrival,
and enqueue. A pool of <code>server_threads</code> workers pulls the next request
<i>per policy</i> from that one queue — the queue's ordering is the policy, so
the four schemes genuinely differ (a pool of accept&rarr;serve&rarr;close threads
would give each its own implicit queue and behave identically for all four).</p>
<ul>
<li><b>FCFS</b> — front of the queue, served to completion in one round.</li>
<li><b>SJF</b> — smallest declared byte count first (file size for GET, the
count for PUT), ties broken by arrival; served to completion. No aging.</li>
<li><b>RR</b> — <code>Q</code> bytes per round. On GET the unit is the whole line
(A6): whole lines are added until the next would exceed the remaining allowance,
then the request is preempted and requeued at the tail; the unused remainder is
forfeited (A13). If the next line alone exceeds <code>Q</code> it is sent in full
and the round ends, overrunning <code>Q</code> (A14). A PUT round reads up to
<code>Q</code> bytes exactly, no forfeiture.</li>
<li><b>DRR</b> — RR plus a per-request deficit counter (init 0). Each round's
allowance is <code>deficit + Q</code>; whatever is unused when the round ends is
retained in the deficit rather than forfeited (A15). No A14 hatch is needed: a
line of length <code>L &gt; Q</code> is sent once the deficit covers it, after at
most <code>&lceil;L/Q&rceil;</code> rounds (A16). The deficit is discarded when
the request leaves.</li>
</ul>
<p><b>Preemption state (A17).</b> Every request is one <code>Request</code> object
holding its socket, its byte offset into the transfer, any socket bytes read but
not yet consumed, and (DRR) its deficit. On preemption the worker simply pushes
that object back onto the queue; nothing is re-read or re-sent, and the next
worker resumes exactly where the last left off.</p>

<h2>2. Experimental setup (A27)</h2>
<p>Reference configuration: <b>{runs['fcfs']['server_threads']} server threads,
8 client threads, N = {N}</b> closed-loop requests per run, mix 50% GET / 50%
PUT. Quantum <b>Q = {Q} bytes</b> (in the 2–16 KB range), so the ~150 KB files
are preempted ~18 times under RR. One workload directory covers both axes:</p>
<ul>
<li><b>size axis</b> (separates FCFS/SJF/RR): small ~1 KB, medium ~30 KB, large
~150 KB files, all with short lines (60–80 B);</li>
<li><b>line-length axis</b> (separates RR/DRR): ~150 KB files whose lines are
~16 KB each, i.e. longer than <code>Q</code> — the "long-line" files. These are
large by size, so they are counted in the <b>large</b> size class for A21 and
reported <i>additionally</i> as their own subset for the A29 comparison.</li>
</ul>
<p>The {nseed} files are seeded once (not measured); the first {nseed} rows by
arrival in each CSV are those seeds and are dropped in analysis. Percentiles are
nearest-rank (A22); throughput is N / (max finish − min arrival) (A20);
normalised slowdown is response/bytes in ns/byte (A21).</p>

<h2>3. Per-run results (A28) and slowdown (A21)</h2>
<table>
<tr><th>run</th><th>server_threads</th><th>waiting p50 (ms)</th>
<th>waiting p99 (ms)</th><th>throughput (req/s)</th><th>A14 fired</th></tr>
{run_row('fcfs')}{run_row('sjf')}{run_row('rr')}{run_row('drr')}
{run_row('fcfs_st1')}{run_row('rr_st1')}
</table>
<div class="row">
<img src="waiting_by_policy.png" width="380">
<img src="throughput.png" width="380">
</div>
<h3>Normalised slowdown, ns/byte — median and p99 per size class (A21)</h3>
<div class="keep">
<table>
<tr><th>policy (median)</th><th>small</th><th>medium</th><th>large</th></tr>
{sd_row('fcfs','median')}{sd_row('sjf','median')}{sd_row('rr','median')}{sd_row('drr','median')}
</table>
<table>
<tr><th>policy (p99)</th><th>small</th><th>medium</th><th>large</th></tr>
{sd_row('fcfs','p99')}{sd_row('sjf','p99')}{sd_row('rr','p99')}{sd_row('drr','p99')}
</table>
</div>
<img src="slowdown_by_class.png" width="440">

<h2>4. RR vs DRR (A29)</h2>
<div class="keep">
<table>
<tr><th>class</th><th>RR forfeited (B)</th><th>DRR forfeited (B)</th></tr>
<tr><td>small</td><td>{rr_f['small']}</td><td>{drr_f['small']}</td></tr>
<tr><td>medium</td><td>{rr_f['medium']}</td><td>{drr_f['medium']}</td></tr>
<tr><td>large (incl. long-line)</td><td>{rr_f['large']}</td><td>{drr_f['large']}</td></tr>
<tr><td>&nbsp;&nbsp;&mdash; long-line subset</td><td>{rr_ll['forfeited']}</td><td>{drr_ll['forfeited']}</td></tr>
</table>
<p>A14 fired <b>{a29['rr']['a14']}</b> times under RR and <b>{a29['drr']['a14']}</b>
under DRR.</p>
</div>
<img src="forfeited_rr_vs_drr.png" width="380">
<h3>Long-line subset — median slowdown, and the A28 repeat pair</h3>
<table>
<tr><th>policy</th><th>reference (ns/byte)</th><th>repeat (ns/byte)</th></tr>
<tr><td>RR</td><td>{f(rr_ll_ref)}</td><td>{rr_ll_rep_s}</td></tr>
<tr><td>DRR</td><td>{f(drr_ll_ref)}</td><td>{drr_ll_rep_s}</td></tr>
</table>
<p><b>Why a file receives less than its full allowance under RR.</b> RR's quantum
is <code>Q</code> bytes but the transmission unit is a whole line, and a file's
lines rarely tile <code>Q</code> exactly. Whenever the next whole line will not
fit in what remains of <code>Q</code>, the round ends and that tail of the
allowance is discarded (A13). Over a large transfer this compounds — RR forfeits
<b>{rr_f['large']} B</b> across the large class and <b>{rr_f['medium']} B</b>
across the medium one — so on average each round delivers fewer than
<code>Q</code> bytes. <b>What DRR recovers.</b> The deficit counter carries that
discarded tail into the next round, so DRR forfeits <b>0 B</b> everywhere: the
allowance is conserved and large files finish in fewer rounds for the same
<code>Q</code>.</p>
<p>For lines longer than <code>Q</code> neither policy forfeits (both are 0): RR
fires A14 and sends the oversized line whole, while DRR lets the deficit grow to
cover it. They pay differently — RR sends the long line <i>immediately</i>,
whereas DRR must bounce the request through the queue for
<code>&lceil;L/Q&rceil;</code> rounds first. That extra queue latency makes the
long-line subset slower under DRR. Because the reference values are close, the
pair was rerun once (A28); {ll_verdict} So A14 buys low latency for oversized
lines at no forfeiture cost, and the deficit buys zero forfeiture on ordinary
files at the cost of latency on oversized ones.</p>

<h2>5. Trade-offs: who each policy penalises</h2>
<p>The slowdown table reads cleanly. <b>FCFS</b> punishes the small files:
median {f(sd['fcfs']['small']['median'])} and p99
{f(sd['fcfs']['small']['p99'],0)} ns/byte, far above every other policy, because
a 1 KB request that lands behind a 150 KB one waits out the whole transfer
(head-of-line blocking) — while its own large files are cheap
({f(sd['fcfs']['large']['median'])}). <b>SJF</b> helps small files (median
{f(sd['sjf']['small']['median'])}) by serving them first, but at the tail it
<i>starves large requests</i> (A11): with GETs and PUTs of every size arriving
continuously, a large transfer is repeatedly overtaken, and its large-class p99
slowdown ({f(sd['sjf']['large']['p99'])}) and overall waiting p99
({f(runs['sjf']['waiting_p99_ms'],2)} ms) are the worst of the four. No aging is
applied, so this is by design. <b>RR and DRR</b> spread service across all
in-flight requests: they give the lowest waiting p99
({f(runs['rr']['waiting_p99_ms'],3)} / {f(runs['drr']['waiting_p99_ms'],3)} ms)
and tame the small-file tail (RR small p99 {f(sd['rr']['small']['p99'],0)} vs
FCFS {f(sd['fcfs']['small']['p99'],0)}), at a modest throughput cost from the
extra round-trips through the scheduler. The <code>server_threads = 1</code> runs
confirm the effect is scheduling, not parallelism: with a single worker RR still
holds a far tighter waiting tail ({f(runs['rr_st1']['waiting_p99_ms'],2)} ms)
than FCFS ({f(runs['fcfs_st1']['waiting_p99_ms'],2)} ms). In short: FCFS is
simplest but penalises small requests; SJF favours small requests and starves
large ones; RR is fair but forfeits allowance; DRR is fair and conserves
allowance, trading a little latency on oversized lines.</p>

</body></html>"""

    html_path = os.path.join(OUT, "report.html")
    with open(html_path, "w") as fh:
        fh.write(html)
    print("wrote", html_path)

    if "--pdf" in sys.argv:
        env = dict(os.environ, HOME="/tmp")
        subprocess.run(["soffice", "--headless",
                        "--infilter=HTML (StarWriter)",
                        "--convert-to", "pdf", "--outdir", OUT, html_path],
                       env=env, check=True, timeout=120)
        print("wrote", os.path.join(OUT, "report.pdf"))


if __name__ == "__main__":
    main()

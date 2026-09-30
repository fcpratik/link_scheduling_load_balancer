#!/usr/bin/env python3
"""Generate report/report.html (and PDF via libreoffice) for Part B from
results/summary.json, results/fault_injection.txt, and the plots.
"""
import json
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RES = os.path.join(HERE, "results")
PLOTS = os.path.join(HERE, "plots")
OUT = os.path.join(HERE, "report")


def parse_fault():
    path = os.path.join(RES, "fault_injection.txt")
    txt = open(path).read() if os.path.exists(path) else ""
    def g(pat, default="?"):
        m = re.search(pat, txt)
        return m.group(1) if m else default
    return {
        "victim": g(r"backend (\d+)\)"),
        "hint": g(r"health_interval = (\d+)"),
        "fails": g(r"failed requests[^:]*:\s*(\d+)"),
        "detect_ms": g(r"detection latency:\s*(\d+)"),
        "detect_iv": g(r"detection latency:\s*\d+ ms\s*\(([\d.]+)"),
        "recover_ms": g(r"re-enter rotation:\s*(\d+)"),
        "recover_iv": g(r"re-enter rotation:\s*\d+ ms\s*\(([\d.]+)"),
    }


def main():
    summary = json.load(open(os.path.join(RES, "summary.json")))
    dist = summary["distribution"]
    health = summary.get("health", {})
    fault = parse_fault()
    algos = [a for a in ["least-inflight", "least-depth", "round-robin"] if a in dist]
    backends = sorted(int(b) for b in dist[algos[0]] if b.isdigit())

    os.makedirs(OUT, exist_ok=True)
    for p in ("distribution.png", "queue_depth_least-depth.png"):
        src = os.path.join(PLOTS, p)
        if os.path.exists(src):
            shutil.copy(src, os.path.join(OUT, p))

    def drow(a):
        cells = "".join(f"<td>{dist[a][str(b)]['frac']:.1f}%</td>" for b in backends)
        return f"<tr><td>{a}</td>{cells}<td>{dist[a]['spread_pp']}</td></tr>"

    li = "least-inflight"
    ld = "least-depth"
    li_slow = dist[li]["slow_backend_pct"]
    ld_max = max(dist[ld][str(b)]["frac"] for b in backends)
    ld_maxb = max(backends, key=lambda b: dist[ld][str(b)]["frac"])

    html = f"""<!DOCTYPE html>
<html><head><meta charset="utf-8"><style>
body {{ font-family:'Liberation Serif',serif; font-size:10.5pt; margin:0; }}
h1 {{ font-size:16pt; margin:0 0 2px 0; }}
h2 {{ font-size:12pt; margin:9px 0 3px 0; border-bottom:1px solid #999; }}
p,li {{ margin:3px 0; line-height:1.28; }}
table {{ border-collapse:collapse; font-size:9.3pt; margin:4px 0; }}
td,th {{ border:1px solid #888; padding:2px 6px; text-align:right; }}
td:first-child, th:first-child {{ text-align:left; }}
.sub {{ color:#444; font-size:9.5pt; margin-top:0; }}
code {{ font-family:'Liberation Mono',monospace; font-size:9pt; }}
</style></head><body>

<h1>Assignment 2, Part B — Load Balancer</h1>
<p class="sub">mcs252096 &mdash; Chaudhari Pratik &nbsp;&nbsp;·&nbsp;&nbsp; csy257616 &mdash; Deepak Singh</p>

<h2>1. Design: proxy, algorithms, health checks</h2>
<p>The LB is a concurrent, transparent, one-request-per-connection proxy. A pool
of worker threads each <code>accept()</code> a client, pick a backend, open a
connection to it, and relay the two byte streams in both directions with
<code>poll()</code> until the exchange ends — so the <b>unmodified</b> Part A
client works against it with only its config changed (B2), and
<code>client_threads</code> clients run without serialising (B4). Four backends
are independent Part A servers on distinct ports, each started with its own
config; backend 0 runs <code>server_threads=1</code> (slow), the others 4 (B13),
all with the same scheduler (B8).</p>
<p><b>Two algorithms, two classes of state (B12).</b></p>
<ul>
<li><b>least-inflight — real-time state.</b> The LB keeps a per-backend counter
of requests currently in flight, bumped on every dispatch and completion, and
picks the healthy backend with the fewest. It reflects load continuously,
including between health probes.</li>
<li><b>least-depth — probe-cadence state.</b> The LB uses the scheduler queue
depth each backend reported at its last <code>HEALTH</code> probe, refreshed once
per health interval, and picks the smallest. (Probe RTT is a poor signal here:
<code>HEALTH</code> bypasses the queue and loopback RTT barely moves with load.)</li>
</ul>
<p>Round-robin is a stateless third baseline. Ties break round-robin so a burst
does not all land on one backend.</p>
<p><b>Health checks (B7–B10).</b> One thread per backend probes
<code>HEALTH\\n</code> every {fault['hint']} ms; the threads are independent so a
slow probe never delays the others. The reply carries the backend's queue depth,
which least-depth consumes. A probe fails on a connection error, a malformed
reply, or no complete reply within one interval; a failed backend is excluded
from selection and returns when it answers again. Every probe is logged as
<code>timestamp,backend,status,rtt_ms,queue_depth</code>.</p>
<p><b>Failure semantics (B6).</b> If the chosen backend dies before any response
byte is forwarded, the client gets <code>ERR &lt;reason&gt;</code>; if it dies
after, the LB closes the client connection (a short read is the signal). The
client is never left hanging.</p>

<h2>2. Per-backend distribution (B13)</h2>
<table>
<tr><th>algorithm</th>{"".join(f"<th>b{b}{' (slow)' if b==0 else ''}</th>" for b in backends)}<th>spread (pp)</th></tr>
{"".join(drow(a) for a in algos)}
</table>
<img src="distribution.png" width="470">
<p>Four identical backends would give every algorithm the same near-uniform split;
the algorithms only separate because backend 0 is slow. <b>Round-robin</b> splits
counts exactly evenly (25% each) but is blind to the difference — the slow
backend gets a full share and becomes the latency bottleneck.
<b>least-inflight</b> reads real-time load: requests sent to the slow backend
linger in flight, so its in-flight count stays high and the LB steers away — it
received only {li_slow:.1f}% while the three fast backends took ~25–27% (spread
{dist[li]['spread_pp']} pp). This is the balanced, slow-aware result.</p>
<p><b>The probe-cadence pathology.</b> <b>least-depth</b> is the most uneven
(spread {dist[ld]['spread_pp']} pp): backend {ld_maxb} absorbed
{ld_max:.1f}% of all requests. The reason is exactly what B13 asks about —
<i>behaviour between probes</i>. On loopback a backend drains its queue in
microseconds, so at the once-a-second probe instants every queue depth is
essentially zero (average reported depths were all in the 0–0.7 range). Whichever
backend happens to report the lowest depth at a probe is then chosen for
<i>every</i> request for the next whole second, with no feedback until the next
probe re-measures — so the LB latches onto one backend and floods it, then
possibly latches onto another after the next probe. The signal is both stale and,
here, nearly saturated at zero, so it controls the distribution poorly and does
not reliably spare the slow backend.</p>
<img src="queue_depth_least-depth.png" width="440">

<h2>3. Fault injection (B14)</h2>
<p>With the LB running under load (least-inflight), backend {fault['victim']} was
<code>kill -9</code>ed, then restarted a few seconds later.</p>
<ul>
<li><b>Detection:</b> {fault['detect_ms']} ms ({fault['detect_iv']} health
intervals) — the next probe after the kill failed and the backend was dropped
from rotation, as expected for a {fault['hint']} ms interval.</li>
<li><b>Failed requests:</b> {fault['fails']}. These are requests the LB dispatched
to the dead backend during the detection window: the connection was refused
before any response byte, so the client received <code>ERR</code> (B6). Once the
probe marked the backend down, no further requests were routed to it and failures
stopped.</li>
<li><b>Re-entry:</b> {fault['recover_ms']} ms ({fault['recover_iv']} health
intervals) after restart — the first successful probe returned it to service
(B10). The restarted server rebinds immediately thanks to
<code>SO_REUSEADDR</code>.</li>
</ul>
<p><b>Reaching zero failures.</b> A non-zero count is expected here. It could be
driven to zero for this failure mode by having the LB <i>retry</i> a dispatch on
another healthy backend whenever the connection fails before any response byte
has been forwarded — that is safe and invisible to the client precisely because,
in B6's first case, nothing has yet been sent back. Only a backend that dies
<i>mid-response</i> (after the first byte) would still surface as a short read,
which no LB can mask without the client re-issuing the request.</p>

<h2>4. Trade-offs</h2>
<p>The contrast is between <b>freshness of state</b> and <b>cost of obtaining
it</b>. least-inflight reads state the LB already owns, updated on every dispatch,
so it adapts instantly to a slow or newly-recovered backend and needs no probing
to balance — at the cost of the LB holding accurate per-connection lifecycle
counters. least-depth reads a richer signal (the backend's own queue depth) but
only once per interval; between probes it is blind and, as the distribution
shows, can latch onto a stale winner and badly unbalance the cluster. Its quality
is bounded by the probe rate: shortening the interval improves freshness but
raises probe overhead and still cannot react within an interval. Round-robin is
the cheapest and gives perfectly even <i>counts</i>, but even counts are the
wrong goal when backends differ in speed — it ignores the slow backend entirely.
For this workload the real-time algorithm is the clear winner: balanced,
slow-aware, and fastest to react to the fault; the probe-cadence algorithm is
useful only when real-time state is unavailable and the health interval is short
relative to how fast load shifts.</p>

</body></html>"""

    hp = os.path.join(OUT, "report.html")
    open(hp, "w").write(html)
    print("wrote", hp)
    if "--pdf" in sys.argv:
        env = dict(os.environ, HOME="/tmp")
        subprocess.run(["soffice", "--headless", "--convert-to", "pdf",
                        "--outdir", OUT, hp], env=env, check=True, timeout=120)
        print("wrote", os.path.join(OUT, "report.pdf"))


if __name__ == "__main__":
    main()

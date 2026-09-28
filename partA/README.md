# Part A — Link Scheduling

A multithreaded TCP file server in C++17 with selectable request scheduling
(`fcfs`, `sjf`, `rr`, `drr`), a matching client, and the load generator used for
the experiments.

## Build

```bash
make            # builds ./server and ./client with g++ -std=c++17 -pthread
```

No external libraries. `json.hpp` is a small self-contained JSON parser (the
assignment permits vendoring a header; this is our own instead of nlohmann).

## Run

Start a server (it reads the address from the config's `server` section):

```bash
./server --sched rr --quantum 8192 --file store
```

Transfer files with the client (address also comes from the config):

```bash
./client put path/to/notes.txt      # uploads under the base name "notes.txt"
./client get notes.txt              # downloads into the current directory
./client load ./workload --requests 2000   # closed-loop experiment driver
```

Probe the scheduler queue depth over the raw protocol:

```bash
printf 'HEALTH\n' | nc 127.0.0.1 9000
```

## Server flags (A1)

| Flag | Meaning |
|---|---|
| `--sched <policy>` | required; one of `fcfs`, `sjf`, `rr`, `drr`. |
| `--quantum <Q>`    | service quantum in **bytes**; required for `rr`/`drr`, rejected for `fcfs`/`sjf`. |
| `--file <path>`    | required; directory the server serves from and stores into. |
| `--p <N>`          | packetization: up to N whole lines per write. Default 1. |
| `--config <path>`  | config file (default `config.json`). |
| `--metrics-out <path>` | per-request CSV written on shutdown (default `metrics.csv`). |

A missing required flag, `--quantum` with `fcfs`/`sjf`, or a missing `--quantum`
with `rr`/`drr` prints a clear error and exits non-zero.

## Client operations (A2–A4)

```
./client put  <local-path>                 upload a text file
./client get  <name>                       download into the current directory
./client load <workload-dir> --requests N  seed, then N closed-loop requests
```

`load` first seeds the server by PUTting every file once (sequentially; these
are **not** part of the measured phase), then issues N requests from a shared
counter across `client_threads` threads. Each request picks a file uniformly and
GETs or PUTs it with equal probability. Generation is closed-loop: a thread
waits for its full response before issuing the next. The client reports nothing;
all metrics come from the server CSV (A23).

## Config fields

```json
{
  "server": {
    "ip": "127.0.0.1",      // address the server binds / the client dials
    "port": 9000,
    "server_threads": 4,    // serving worker count
    "client_threads": 8     // concurrent client threads used by `load`
  }
}
```

Every field is required. A missing field, a wrong type, or malformed JSON exits
non-zero with a message naming the offending field, e.g.
`error: missing required field 'server.port'`. (The `load_balancer` section is
optional for Part A and used by Part B.)

## Design choices (where the spec leaves a choice)

- **Admission vs. serving are separate stages joined by one queue (A5).**
  A pool of admission threads each `accept()` on the shared listening socket,
  apply a 5-second receive timeout so a silent client cannot pin a worker, parse
  the header (learning the request's size), timestamp arrival, and enqueue. A
  separate pool of `server_threads` workers pulls from the single scheduler
  queue. The queue's ordering *is* the policy — it is the only ordering
  authority, so all four policies genuinely differ.
- **Admission pool size** = `max(8, 2 × client_threads)`. Admission is decoupled
  from serving so that a few slow clients do not starve admission; this number
  is not otherwise significant.
- **HEALTH** is answered inside the admission stage, immediately, out of band; it
  returns the current scheduler queue depth (B8) and never enters the queue or
  the metrics CSV.
- **PUT go-ahead.** On a PUT the server parses the header, opens the destination,
  and sends the `OK 0` go-ahead at admission, so the body streams into the
  socket buffer; the scheduled rounds then read it. The final `OK 0` is sent on
  completion.
- **GET body in memory.** A GET loads the whole file (≤150 KB here) into memory
  at admission so line boundaries can be found cheaply per round.
- **`load` GET bodies are discarded** (read in full to stay closed-loop, then
  dropped) so the driver does not clobber the workload directory; single
  `./client get` still writes to disk as specified.
- **PUT is written atomically.** The body is written to a temp file
  (`.<name>.tmp.<id>`) in the `--file` directory and `rename()`d onto the final
  name only when the whole transfer completes (A9 still: written to disk). A
  concurrent GET of the same name therefore always sees either the old complete
  file or the new complete one — never a half-written or truncated file — and
  two same-name PUTs cannot interleave into one file. A failed PUT leaves no
  temp file behind.

## Scheduling semantics (A5–A17)

- **fcfs / sjf** serve a request to completion in one round (rounds = 1). sjf
  orders by the declared byte count (file size for GET, count for PUT), ties by
  arrival. No aging — large-request starvation under sjf is expected (A11).
- **rr** grants `Q` bytes per round. On GET the unit is the whole line (A6): the
  round adds whole lines until the next line would exceed the remaining
  allowance, then preempts and requeues at the tail; the unused remainder is
  forfeited (A13). **A14:** if the next line alone is longer than `Q`, it is sent
  in full and the round ends (overrunning `Q`). A PUT round reads up to `Q` bytes
  exactly, no forfeiture (A13).
- **drr** is rr with a per-request deficit counter (init 0). Each round's
  allowance is `deficit + Q`; whatever is unused when the round ends is retained
  in the deficit instead of forfeited (A15). drr needs no A14 escape hatch: a
  line longer than `Q` is sent once the deficit has grown to cover it, after at
  most `⌈L/Q⌉` rounds (A16). The deficit is discarded when the request leaves.
- **Preemption preserves state (A17):** the requeued request retains its byte
  offset into the transfer, any socket bytes read but not yet consumed, and (drr)
  its deficit. All of this lives in one `Request` object that is moved between
  the queue and a worker; nothing is re-read or re-sent.

## Instrumentation (A18–A23)

Three `CLOCK_MONOTONIC` timestamps per request — arrival (admitted to queue),
start (first pickup), finish (last byte transferred) — yield waiting =
start−arrival and response = finish−arrival. On shutdown the server writes the
per-request CSV with exactly this header:

```
request_id,op,filename,bytes,rounds,forfeited_bytes,arrival_ns,start_ns,finish_ns
```

`rounds` is 1 under fcfs/sjf and the number of quantum slices under rr/drr.
`forfeited_bytes` is the allowance discarded at preempting rounds — 0 under
fcfs, sjf, and drr, and 0 for every PUT.

## Robustness (A24–A26)

- Any request the server cannot fulfil gets `ERR <reason>` (never a silent close):
  malformed line, missing/non-numeric byte count, a name rejected by A25, or a
  GET for a missing file.
- **Filename validation (A25):** a name containing `/`, or equal to `.` or `..`,
  is rejected; transfers are confined to the `--file` directory.
- **Graceful shutdown (A26):** SIGINT/SIGTERM stops accepting, drains the admitted
  backlog, joins the workers, prints an aggregate summary, and writes the CSV.
  The listening socket sets `SO_REUSEADDR` so a restarted server rebinds
  immediately (used by Part B's recovery test).

## Reproducing the experiments (A27–A29)

```bash
bash scripts/run_experiments.sh      # builds, generates workload, runs, analyses
```

This performs the six runs of A28 — `fcfs`, `sjf`, `rr`, `drr` at the reference
config (4 server threads, 8 client threads, N=2000 requests), plus `fcfs` and
`rr` again at `server_threads = 1` — writing:

- `results/metrics_<run>.csv` — the per-request CSV for each run;
- `results/log_<run>.txt` — the server's shutdown summary (incl. A14 count);
- `results/summary.md` / `results/summary.json` — the A28/A21/A29 tables;
- `plots/*.png` — waiting, throughput, slowdown, and RR-vs-DRR forfeiture plots.

The quantum is `Q = 8192` bytes (in the 2–16 KB range), chosen so the ~150 KB
files are preempted ~18 times under rr. Override the request count with
`N=... bash scripts/run_experiments.sh`.

The workload (`scripts/gen_workload.py`, seed 1234) covers both axes in one
directory: small (~1 KB) / medium (~30 KB) / large (~150 KB) files with short
lines (60–80 B) for the size axis, plus ~150 KB files of ~16 KB lines (longer
than `Q`) for the line-length axis.

## File map

```
server.cpp   client.cpp        the two binaries' sources
json.hpp     config.hpp        JSON parser + typed, field-naming config loader
net.hpp                        socket + wire-protocol framing helpers
Makefile     config.json       build + default reference config
config_st1.json                generated: reference config with server_threads=1
scripts/gen_workload.py        workload generator (A27)
scripts/run_experiments.sh     the six-run driver (A28)
scripts/analyze.py             metrics -> tables + plots (A19-A23, A29)
workload/                      the generated test files
results/                       per-run CSVs, logs, and summary tables
plots/                         generated PNG plots
report/report.pdf              the report
```

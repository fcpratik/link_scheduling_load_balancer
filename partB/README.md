# Part B — Load Balancer

A concurrent TCP load balancer in front of four independent Part A backends. The
LB is a transparent one-request-per-connection proxy: the **unmodified** Part A
client works against it with nothing changed but the config it is given (B2).

The Part A `server` and `client` sources are copied here so Part B builds and
runs on its own.

## Build

```bash
make          # builds ./lb, and ./server + ./client (the backends and load driver)
```

## Run (manual)

```bash
# 1. start four backends (backend 0 is the deliberately slow one, 1 worker):
bash scripts/start_backends.sh rr 8192
# 2. give every backend the whole workload (a GET may land on any backend):
python3 scripts/gen_workload.py workload --seed 1234
bash scripts/seed_backends.sh
# 3. start the LB with a chosen algorithm:
./lb --algo least-inflight --config config.json --health-log health.csv
# 4. drive it with the unmodified Part A client (config points at the LB):
./client load workload --requests 20000
# 5. stop:  Ctrl-C the LB (prints per-backend counts), then:
bash scripts/stop_backends.sh
```

## LB flags

| Flag | Meaning |
|---|---|
| `--algo <name>` | required; `least-depth`, `least-inflight`, or `round-robin`. |
| `--config <path>` | config file (default `config.json`). |
| `--health-log <path>` | health-probe CSV (default `health.csv`). |

## Config

The client and the LB share one `config.json`. `server.ip`/`server.port` point
the **client** at the LB; the LB itself reads the `load_balancer` section:

```json
{
  "server":        { "ip": "127.0.0.1", "port": 8000, "server_threads": 4, "client_threads": 8 },
  "load_balancer": { "ip": "127.0.0.1", "port": 8000, "health_interval_ms": 1000,
                     "backends": [ {"ip":"127.0.0.1","port":9001}, ... (exactly 4) ] }
}
```

`server.port` equals `load_balancer.port` (both the LB): the client dials
`server.port`, the LB binds `load_balancer.port`. `client_threads` sizes the LB's
worker pool. Every field is required; a missing field, wrong type, or malformed
JSON exits non-zero naming the field, and `backends` must hold exactly four.

Each backend is a Part A server started with **its own** config file
(`config_b0.json`..`config_b3.json`, written by `start_backends.sh`), since
`config.json` holds a single `server.port`. Backend 0 gets `server_threads=1`
(slow), the others `4` (B13). All four run the same `--sched` (B8).

## Selection algorithms (B11/B12)

Two required algorithms, differing in the **kind of state** they read:

- **`least-inflight` (real-time state).** The LB keeps a per-backend counter of
  requests currently in flight, incremented on dispatch and decremented on
  completion. It sends each new request to the healthy backend with the fewest
  in flight. This state updates on *every* dispatch and completion, so it tracks
  load between health probes and naturally routes away from a slow backend
  (requests to it linger, keeping its in-flight count high).
- **`least-depth` (probe-cadence state).** The LB uses the queue depth each
  backend reported at its last HEALTH probe, refreshed once per
  `health_interval_ms`. It sends each request to the healthy backend with the
  smallest last-reported depth. This is the natural probe-cadence signal (probe
  RTT is useless on loopback — HEALTH bypasses the scheduler queue and RTT
  barely moves with load).

Ties are broken round-robin so a burst does not all pile onto one backend.
`round-robin` is included as a third, stateless baseline.

## Health checking (B7–B10)

One thread per backend probes `HEALTH\n` once per `health_interval_ms`; the
threads are independent, so one slow probe never delays the others. The reply
carries the backend's current scheduler **queue depth**, which `least-depth`
consumes (B8). A probe fails on a connection error, a malformed reply, or the
absence of a complete reply within one health interval (the probe socket's
receive timeout is the interval). A backend that fails a probe is marked
unhealthy and excluded from selection; when it answers again it returns to
service (B10). Every probe is appended to the health log:

```
timestamp,backend,status,rtt_ms,queue_depth
```

`status` is `healthy` or `down`; a failed probe is still logged, with the last
known depth left blank.

## Failure semantics (B6)

If the chosen backend fails **before** the LB has forwarded any response byte,
the client gets `ERR <reason>`. If it fails **after** the first response byte,
the LB closes the client connection — a short read is the client's failure
signal, since the response is a raw byte stream with no room for an error marker
inside it. The client never hangs on a dead exchange.

## Shutdown (B5)

SIGINT/SIGTERM: stop accepting, let in-flight exchanges finish, then print the
per-backend forwarded counts and close the health log.

## Reproduce the experiments

```bash
bash scripts/run_experiments.sh      # B13: distribution for all three algorithms
bash scripts/fault_injection.sh      # B14: kill + restart a backend under load
```

`run_experiments.sh` runs each algorithm end-to-end (start backends, seed, drive
the A27 workload through the LB, record per-backend counts) and writes
`results/distribution.csv`, `results/summary.md`, and the plots.
`fault_injection.sh` starts the LB under load, `kill -9`s a backend, restarts it,
and writes `results/fault_injection.txt` (detection latency, failed requests,
re-entry time). Health logs land in `logs/`.

## File map

```
lb.cpp                         the load balancer
server.cpp client.cpp          Part A backend + load driver (copied, unmodified)
json.hpp config.hpp net.hpp    shared helpers (copied)
Makefile config.json           build + shared client/LB config
scripts/start_backends.sh      start four backends, backend 0 slow (B13)
scripts/seed_backends.sh       put the whole workload on every backend
scripts/stop_backends.sh       graceful stop
scripts/run_experiments.sh     B13 distribution experiment
scripts/fault_injection.sh     B14 kill/restart experiment
scripts/analyze.py             distribution + health-signal tables and plots
scripts/gen_workload.py        the A27 workload generator (from Part A)
logs/  results/  plots/        health logs, summaries, and figures
report/report.pdf              the report
```

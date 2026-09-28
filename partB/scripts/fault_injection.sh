#!/usr/bin/env bash
# fault_injection.sh — B14. With the LB running and load in flight, kill one
# backend (kill -9), then later restart it. Reports detection latency, failed
# requests, and time to re-enter rotation, all against the health interval.
set -uo pipefail
cd "$(dirname "$0")/.."

ALGO=${1:-least-inflight}
N=${N:-80000}          # large enough that the load spans the kill and restart
VICTIM=2               # backend index to kill (a fast one)
PORT=9003              # its port (matches config_b2.json)

make >/dev/null
[ -d workload ] || python3 scripts/gen_workload.py workload --seed 1234 >/dev/null
mkdir -p results logs run

now_ms() { date +%s%3N; }

bash scripts/start_backends.sh rr 8192 >/dev/null
bash scripts/seed_backends.sh >/dev/null
HINT=$(python3 -c "import json;print(json.load(open('config.json'))['load_balancer']['health_interval_ms'])")

./lb --algo "$ALGO" --config config.json --health-log logs/health_fault.csv \
     >/dev/null 2>logs/lb_fault.log &
LB=$!
for _ in $(seq 1 100); do (exec 3<>/dev/tcp/127.0.0.1/8000) 2>/dev/null && { exec 3>&- 3<&-; break; }; sleep 0.05; done

# Drive load in the background; capture the client's failure count (B14/B6).
( ./client load workload --requests "$N" --config config.json >logs/fault_client.out 2>&1 ) &
LOAD=$!

sleep 3
VPID=$(sed -n "$((VICTIM+1))p" run/backends.pids)
KILL_MS=$(now_ms)
kill -9 "$VPID"
echo "[fault] killed backend $VICTIM (pid $VPID, port $PORT) at ${KILL_MS}ms"

sleep 3
RESTART_MS=$(now_ms)
rm -rf "run/store_b$VICTIM"; mkdir -p "run/store_b$VICTIM"
./server --sched rr --file "run/store_b$VICTIM" --quantum 8192 \
         --config "config_b$VICTIM.json" --metrics-out "run/metrics_b$VICTIM.csv" \
         2>"logs/backend_b$VICTIM.log" &
NEWPID=$!
echo "$NEWPID" >> run/backends.pids
# Re-seed the restarted backend so GETs routed to it still succeed.
./client load workload --requests 0 --config "config_b$VICTIM.json" >/dev/null 2>&1
echo "[fault] restarted backend $VICTIM (pid $NEWPID) at ${RESTART_MS}ms"

wait "$LOAD" 2>/dev/null
FAILS=$(grep -oE 'failures=[0-9]+' logs/fault_client.out | grep -oE '[0-9]+' | tail -1)

kill -INT "$LB"; wait "$LB" 2>/dev/null
bash scripts/stop_backends.sh >/dev/null

# Detection: first 'down' row for the victim at/after the kill.
# Recovery: first 'healthy' row for the victim at/after the restart.
python3 - "$KILL_MS" "$RESTART_MS" "$VICTIM" "$HINT" "$FAILS" <<'PY' | tee results/fault_injection.txt
import csv, sys
kill_ms, restart_ms, victim, hint, fails = (int(sys.argv[1]), int(sys.argv[2]),
    int(sys.argv[3]), int(sys.argv[4]), sys.argv[5])
rows = list(csv.DictReader(open("logs/health_fault.csv")))
def first(status, after):
    for r in rows:
        if int(r["backend"]) == victim and r["status"] == status and int(r["timestamp"]) >= after:
            return int(r["timestamp"])
    return None
down = first("down", kill_ms)
up = first("healthy", restart_ms)
print(f"Fault injection (backend {victim}), health_interval = {hint} ms")
print(f"  failed requests (client saw ERR or short read): {fails}")
if down is not None:
    d = down - kill_ms
    print(f"  detection latency: {d} ms  ({d/hint:.2f} health intervals)")
else:
    print("  detection latency: victim not observed down (load ended first?)")
if up is not None:
    r = up - restart_ms
    print(f"  time to re-enter rotation: {r} ms  ({r/hint:.2f} health intervals)")
else:
    print("  re-entry: not observed (load ended before a healthy probe)")
PY
echo "[fault] done"

#!/usr/bin/env bash
# start_backends.sh [sched] [quantum] — start four Part A backends (B3).
#
# Backend 0 is the deliberately slow one: server_threads=1, against 4 for the
# other three (B13). All four run the same scheduler (B8). Each backend gets its
# own config file (config_b0..3.json) and its own storage dir. PIDs are written
# to run/backends.pids for stop_backends.sh.
set -euo pipefail
cd "$(dirname "$0")/.."

SCHED=${1:-rr}
Q=${2:-8192}
PORTS=(9001 9002 9003 9004)

mkdir -p run logs
: > run/backends.pids

qflag=""
if [ "$SCHED" = rr ] || [ "$SCHED" = drr ]; then qflag="--quantum $Q"; fi

for k in 0 1 2 3; do
    st=4; [ "$k" = 0 ] && st=1
    port=${PORTS[$k]}
    python3 - "$k" "$port" "$st" <<'PY'
import json, sys
k, port, st = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
cfg = {"server": {"ip": "127.0.0.1", "port": port,
                  "server_threads": st, "client_threads": 8}}
json.dump(cfg, open(f"config_b{k}.json", "w"), indent=2)
PY
    rm -rf "run/store_b$k"; mkdir -p "run/store_b$k"
    # shellcheck disable=SC2086
    ./server --sched "$SCHED" --file "run/store_b$k" $qflag \
             --config "config_b$k.json" --metrics-out "run/metrics_b$k.csv" \
             2>"logs/backend_b$k.log" &
    echo $! >> run/backends.pids
    echo "started backend $k on 127.0.0.1:$port (server_threads=$st, sched=$SCHED) pid $!"
done

# Wait until all four accept connections.
for port in "${PORTS[@]}"; do
    for _ in $(seq 1 100); do
        if (exec 3<>"/dev/tcp/127.0.0.1/$port") 2>/dev/null; then exec 3>&- 3<&-; break; fi
        sleep 0.05
    done
done
echo "all backends ready"

#!/usr/bin/env bash
# run_experiments.sh — reproduce the six runs of A28.
#
#   fcfs, sjf, rr, drr  at the reference config (server_threads=4, client_threads=8)
#   fcfs, rr            once more at server_threads=1
#
# Each run seeds the server, issues N closed-loop requests, then SIGINTs the
# server so it drains and writes its per-request CSV. Outputs land in results/.
set -euo pipefail
cd "$(dirname "$0")/.."

Q=8192          # quantum in bytes, in the 2-16 KB range (A27); large files
                # (~150 KB) are preempted ~18 times under rr.
N=${N:-2000}    # requests per run (>= 1000, A28).

echo "== building =="
make >/dev/null

echo "== workload =="
if [ ! -d workload ] || [ -z "$(ls -A workload 2>/dev/null)" ]; then
    python3 scripts/gen_workload.py workload --seed 1234
else
    echo "workload/ already present, reusing"
fi

mkdir -p results

# Reference config is config.json (server_threads=4). Derive a 1-worker config.
python3 - <<'PY'
import json
c = json.load(open("config.json"))
c["server"]["server_threads"] = 1
json.dump(c, open("config_st1.json", "w"), indent=2)
print("wrote config_st1.json (server_threads=1)")
PY

wait_ready() {   # $1 = ip $2 = port
    for _ in $(seq 1 100); do
        if (exec 3<>"/dev/tcp/$1/$2") 2>/dev/null; then exec 3>&- 3<&-; return 0; fi
        sleep 0.05
    done
    echo "server did not become ready on $1:$2" >&2; return 1
}

run_one() {   # $1=label $2=policy $3=config $4="quantum flag or empty"
    local label=$1 policy=$2 cfg=$3 qflag=$4
    local ip port
    ip=$(python3 -c "import json;print(json.load(open('$cfg'))['server']['ip'])")
    port=$(python3 -c "import json;print(json.load(open('$cfg'))['server']['port'])")
    echo "== run: $label (sched=$policy config=$cfg) =="
    rm -rf "store_$label"; mkdir -p "store_$label"
    # shellcheck disable=SC2086
    ./server --sched "$policy" --file "store_$label" $qflag \
             --config "$cfg" --metrics-out "results/metrics_$label.csv" \
             2>"results/log_$label.txt" &
    local S=$!
    wait_ready "$ip" "$port"
    ./client load workload --requests "$N" --config "$cfg" >/dev/null
    kill -INT "$S"
    wait "$S" 2>/dev/null || true
    local rows
    rows=$(($(wc -l < "results/metrics_$label.csv") - 1))
    echo "   -> results/metrics_$label.csv ($rows rows)"
}

# Four policies at the reference configuration.
run_one fcfs fcfs config.json ""
run_one sjf  sjf  config.json ""
run_one rr   rr   config.json "--quantum $Q"
run_one drr  drr  config.json "--quantum $Q"

# fcfs and rr once more with a single worker (A28: separates scheduling from
# parallelism — rr still preempts with one worker).
run_one fcfs_st1 fcfs config_st1.json ""
run_one rr_st1   rr   config_st1.json "--quantum $Q"

# A28: the reference rr/drr long-line medians come out close, so run that pair
# once more and report both values (A29 conclusion).
run_one rr_repeat  rr  config.json "--quantum $Q"
run_one drr_repeat drr config.json "--quantum $Q"

echo "== all runs complete; analysing =="
python3 scripts/analyze.py --results results --workload workload --q $Q --n "$N"

echo "== building report =="
if command -v soffice >/dev/null 2>&1; then
    HOME=/tmp python3 scripts/make_report.py --pdf || python3 scripts/make_report.py
else
    python3 scripts/make_report.py
    echo "(soffice not found: wrote report/report.html only; convert to PDF manually)"
fi

# Server storage dirs are scratch, not deliverables.
rm -rf store_*
# A9.4: also place the plots in the top-level directory.
cp plots/*.png . 2>/dev/null || true
echo "== done. See plots/ (and top-level *.png), results/, report/report.pdf =="

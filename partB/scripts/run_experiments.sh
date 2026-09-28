#!/usr/bin/env bash
# run_experiments.sh — B13 distribution experiment.
#
# For each selection algorithm: start four backends (one slow), seed them all,
# start the LB, drive the A27 workload through it with the Part A load client,
# then record how many requests each backend received. All backends run the same
# scheduler (B8: rr, so HEALTH queue depth reflects preemption/requeue).
set -uo pipefail
cd "$(dirname "$0")/.."

N=${N:-20000}
SCHED=rr
Q=8192

echo "== building =="
make >/dev/null

[ -d workload ] || python3 scripts/gen_workload.py workload --seed 1234 >/dev/null
mkdir -p results logs plots run

wait_ready() {   # ip port
    for _ in $(seq 1 100); do
        if (exec 3<>"/dev/tcp/$1/$2") 2>/dev/null; then exec 3>&- 3<&-; return 0; fi
        sleep 0.05
    done
    return 1
}

for algo in least-depth least-inflight round-robin; do
    echo "== algo: $algo =="
    bash scripts/start_backends.sh "$SCHED" "$Q" >/dev/null
    bash scripts/seed_backends.sh >/dev/null

    ./lb --algo "$algo" --config config.json --health-log "logs/health_$algo.csv" \
         >/dev/null 2>"logs/lb_$algo.log" &
    LB=$!
    wait_ready 127.0.0.1 8000

    ./client load workload --requests "$N" --config config.json >/dev/null 2>&1

    kill -INT "$LB"; wait "$LB" 2>/dev/null

    echo "   distribution:"; grep "backend " "logs/lb_$algo.log"
    bash scripts/stop_backends.sh >/dev/null
    sleep 0.5
done

echo "== analysing distribution =="
python3 scripts/analyze.py --results results --logs logs --plots plots

echo "== fault injection (B14) =="
bash scripts/fault_injection.sh least-inflight

echo "== building report =="
if command -v soffice >/dev/null 2>&1; then
    HOME=/tmp python3 scripts/make_report.py --pdf || python3 scripts/make_report.py
else
    python3 scripts/make_report.py
    echo "(soffice not found: wrote report/report.html only)"
fi

rm -rf run/store_* run/metrics_*.csv
# Also place the plots in the top-level directory.
cp plots/*.png . 2>/dev/null || true
echo "== done. See results/, plots/ (and top-level *.png), logs/, report/report.pdf =="

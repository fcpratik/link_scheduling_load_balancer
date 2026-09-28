#!/usr/bin/env bash
# seed_backends.sh — put every workload file onto every backend directly (B3
# setup). Because the LB forwards each request to a single backend, a GET can
# land on any backend, so all four must hold every file. We reuse the Part A
# client's seed-only mode: `load --requests 0` PUTs each file once and stops.
set -euo pipefail
cd "$(dirname "$0")/.."

for k in 0 1 2 3; do
    ./client load workload --requests 0 --config "config_b$k.json" >/dev/null 2>&1
    echo "seeded backend $k with the full workload"
done

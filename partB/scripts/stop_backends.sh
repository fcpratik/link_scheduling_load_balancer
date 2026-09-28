#!/usr/bin/env bash
# stop_backends.sh — SIGINT the four backends (graceful drain), then force-kill
# any stragglers.
set -uo pipefail
cd "$(dirname "$0")/.."

if [ -f run/backends.pids ]; then
    while read -r p; do kill -INT "$p" 2>/dev/null || true; done < run/backends.pids
    sleep 0.6
    while read -r p; do kill -9 "$p" 2>/dev/null || true; done < run/backends.pids
    rm -f run/backends.pids
fi
echo "backends stopped"

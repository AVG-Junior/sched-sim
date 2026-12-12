#!/usr/bin/env bash
# Wall-clock performance report (non-gating). Median of N runs of the bench
# executable, written to the GitHub job summary. Placeholder until the engine
# main loop and a bench target exist.
set -euo pipefail

build="${1:?usage: perf_report.sh <build-dir>}"
bench="$build/tests/bench_engine"
summary="${GITHUB_STEP_SUMMARY:-/dev/stdout}"

if [ ! -x "$bench" ]; then
    echo "perf-report: SKIP — no bench_engine target yet" | tee -a "$summary"
    exit 0
fi

runs=5
for _ in $(seq "$runs"); do "$bench"; done | sort -n | sed -n "$(((runs + 1) / 2))p" |
    sed 's/^/median sched_time_us: /' | tee -a "$summary"

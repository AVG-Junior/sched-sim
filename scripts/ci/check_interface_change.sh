#!/usr/bin/env bash
# If include/scheduler.h is modified/deleted/renamed relative to the PR base,
# the PR must carry the `interface-change` label.
# Env: BASE_REF (e.g. main), PR_LABELS (JSON array of label names).
set -euo pipefail

: "${BASE_REF:?BASE_REF not set}"
labels="${PR_LABELS:-[]}"

changed=$(git diff --name-only --diff-filter=MDR "origin/${BASE_REF}...HEAD" -- include/scheduler.h)
if [ -z "$changed" ]; then
    echo "ok: include/scheduler.h unchanged"
    exit 0
fi

case "$labels" in
*'"interface-change"'*)
    echo "ok: include/scheduler.h changed and PR has label interface-change"
    ;;
*)
    echo "error: include/scheduler.h changed; add label 'interface-change' and get A/B/D approval" >&2
    exit 1
    ;;
esac

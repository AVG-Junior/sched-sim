#!/usr/bin/env bash
# If include/scheduler.h is modified/deleted/renamed relative to the PR base,
# the PR must carry the `interface-change` label.
# Labels are queried live (not read from the event payload), so re-running the
# job after adding the label sees it.
# Env: BASE_REF (e.g. main), PR_NUMBER, GH_REPO, GH_TOKEN (pull-requests: read).
set -euo pipefail

: "${BASE_REF:?BASE_REF not set}"

changed=$(git diff --name-only --diff-filter=MDR "origin/${BASE_REF}...HEAD" -- include/scheduler.h)
if [ -z "$changed" ]; then
    echo "ok: include/scheduler.h unchanged"
    exit 0
fi

: "${PR_NUMBER:?PR_NUMBER not set}"
labels=$(gh pr view "$PR_NUMBER" --json labels --jq '.labels[].name')

if printf '%s\n' "$labels" | grep -Fxq 'interface-change'; then
    echo "ok: include/scheduler.h changed and PR has label interface-change"
else
    echo "error: include/scheduler.h changed; add label 'interface-change' and get A/B/D approval" >&2
    exit 1
fi

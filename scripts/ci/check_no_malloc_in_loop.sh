#!/usr/bin/env bash
# Fail if malloc/calloc/realloc/free appears inside the engine main loop
# (between SCHED_MAIN_LOOP_BEGIN and SCHED_MAIN_LOOP_END in src/engine.c).
# Also fails if the markers are missing, so the check cannot be bypassed by
# deleting them.
set -euo pipefail

file="${1:-src/engine.c}"

begin=$(grep -c 'SCHED_MAIN_LOOP_BEGIN' "$file" || true)
end=$(grep -c 'SCHED_MAIN_LOOP_END' "$file" || true)
if [ "$begin" -ne 1 ] || [ "$end" -ne 1 ]; then
    echo "error: $file must contain exactly one SCHED_MAIN_LOOP_BEGIN and one SCHED_MAIN_LOOP_END marker" >&2
    exit 1
fi

region=$(sed -n '/SCHED_MAIN_LOOP_BEGIN/,/SCHED_MAIN_LOOP_END/p' "$file")
# Skip the marker lines themselves (their comment text mentions malloc/free).
hits=$(printf '%s\n' "$region" | grep -v 'SCHED_MAIN_LOOP_' | grep -nE '\b(malloc|calloc|realloc|free|strdup)\s*\(' || true)
if [ -n "$hits" ]; then
    echo "error: dynamic allocation inside engine main loop:" >&2
    echo "$hits" >&2
    exit 1
fi
echo "ok: no dynamic allocation in main loop"

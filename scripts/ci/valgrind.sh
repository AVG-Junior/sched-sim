#!/usr/bin/env bash
# Run every test executable under valgrind; any error or leak fails.
# Usage: valgrind.sh <build-dir>
set -euo pipefail

build="${1:?usage: valgrind.sh <build-dir>}"
status=0
count=0
for exe in "$build"/tests/test_*; do
    if [ ! -f "$exe" ] || [ ! -x "$exe" ]; then
        continue
    fi
    count=$((count + 1))
    echo "== valgrind: $exe"
    valgrind --leak-check=full --track-origins=yes --show-leak-kinds=all --errors-for-leak-kinds=all \
        --error-exitcode=99 --quiet "$exe" || status=1
done
if [ "$count" -eq 0 ]; then
    echo "error: no test executables found under $build/tests" >&2
    exit 1
fi
exit "$status"

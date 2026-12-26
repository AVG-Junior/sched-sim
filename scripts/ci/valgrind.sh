#!/usr/bin/env bash
# Run every test executable, and the property tests on small and on large random
# graphs, under valgrind; any error or leak fails. One process per CPU.
# Usage: valgrind.sh <build-dir>
set -euo pipefail

build="${1:?usage: valgrind.sh <build-dir>}"
runs=()
for exe in "$build"/tests/test_*; do
    if [ -f "$exe" ] && [ -x "$exe" ]; then
        runs+=("$exe")
    fi
done
if [ "${#runs[@]}" -eq 0 ]; then
    echo "error: no test executables found under $build/tests" >&2
    exit 1
fi
# Under valgrind the large graphs have 2000 tasks; ctest and ASan use 10000.
runs+=("$build/tests/prop_sched" "$build/tests/prop_sched large 2000")

check() {
    local args out status=0
    read -ra args <<<"$1"
    out=$(valgrind --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all \
        --track-origins=yes --error-exitcode=99 --quiet "${args[@]}" 2>&1) || status=$?
    printf '== valgrind: %s (exit %s)\n%s\n' "$1" "$status" "$out"
    [ "$status" -eq 0 ]
}
export -f check
# shellcheck disable=SC2016 # the inner bash expands $1
printf '%s\0' "${runs[@]}" | xargs -0 -n 1 -P "$(nproc)" bash -c 'check "$1"' _

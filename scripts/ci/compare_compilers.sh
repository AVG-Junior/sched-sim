#!/usr/bin/env bash
# gcc and clang builds of the engine must give bit-identical schedules (%a output).
# -mfma lets the compilers use fused multiply-add; without -ffp-contract=off clang
# would, gcc (-std=c11) would not, and the results would differ.
# Usage: compare_compilers.sh <empty-dir>
set -euo pipefail

dir="${1:?usage: compare_compilers.sh <empty-dir>}"
if ! grep -qw fma /proc/cpuinfo; then
    echo "error: this CPU has no FMA, so the comparison would prove nothing" >&2
    exit 1
fi
for cc in gcc clang; do
    cmake -B "$dir/$cc" -DCMAKE_C_COMPILER="$cc" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS=-mfma
    cmake --build "$dir/$cc" -j --target det_dump_O2 prop_sched
    "$dir/$cc/tests/det_dump_O2" >"$dir/$cc.det"
    "$dir/$cc/tests/prop_sched" dump >"$dir/$cc.prop"
done
for what in det prop; do
    if ! diff "$dir/gcc.$what" "$dir/clang.$what" >"$dir/$what.diff"; then
        echo "error: gcc (<) and clang (>) differ in $what; first lines:" >&2
        head -n 6 "$dir/$what.diff" | cut -c 1-300 >&2
        exit 1
    fi
    echo "ok: $what: $(wc -l <"$dir/gcc.$what") lines identical"
done

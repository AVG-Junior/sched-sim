#!/usr/bin/env bash
# Expected values come only from the scripts in tests/expected: run every
# gen_*.py into an empty directory and require exactly the checked-in files.
# Fails on a hand edit, a stale script, and a file no script writes.
# Each script takes the output directory as its only argument.
set -euo pipefail

dir=tests/expected
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT

count=0
for gen in "$dir"/gen_*.py; do
    python3 -B "$gen" "$out"
    count=$((count + 1))
done

if ! diff -r --exclude='gen_*.py' "$out" "$dir"; then
    echo "error: $dir differs from what its scripts write; rerun the script, do not edit by hand" >&2
    exit 1
fi
echo "ok: $dir matches the output of $count script(s)"

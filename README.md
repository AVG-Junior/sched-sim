# sched-sim

Discrete-event scheduling simulator. Module C: event engine + pluggable policies
(`include/scheduler.h`, `src/`).

## Local build and test

```bash
cmake -B build -DSCHED_CHECKS=ON && cmake --build build -j && ctest --test-dir build --output-on-failure
```

Options: `SCHED_SANITIZE=ON` (ASan+UBSan), `SCHED_CHECKS=ON` (invariant asserts),
`SCHED_STATS=ON` (deterministic op counters), `SCHED_WERROR=OFF`.

## CI (`.github/workflows/ci.yml`)

Required status check: **`ci-gate`**, which aggregates `format-lint`, `script-lint`
(shellcheck + actionlint), `build-test` (gcc/clang; Debug with checks, Release
without), `sanitizers`, `valgrind`, `interface-guard`.
No wall-clock threshold gates a PR; `perf-report` runs on `main` only and is
informational.

## Pending gates

Tests that report "Skipped" in ctest are placeholders waiting on a dependency.
Replace each when it lands and add the matching CI job:

| Test | Waiting on |
| --- | --- |
| `regression_heft80` | A's HEFT DAG file, D's HEFT schedule table |
| `determinism` | same seed bit-identical across -O0/-O2 (needs `eps` noise table from B/D4; basic repeat-run check already in `engine_rr`) |
| `bounds_check` | random-DAG batch over all policies (needs D3 policies) |
| op-count gate (`tests/expected/perf_counts.txt`) | engine + `SCHED_STATS` counters |

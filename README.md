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

## HEFT regression (`regression_heft80`)

Runs on a fixture inside `tests/test_heft_example.c` (DAG, costs, rank_u written
out by hand) until A's reader and D's schedule table land; then only the input
source changes. Table mode: HEFT schedule at sigma = 0 must give makespan 80 and
the per-task start/finish in `tests/expected/heft_example.txt`. Dynamic EFT must
match `tests/expected/eft_example.log` (makespan 76). Both references come from
`tests/expected/gen_heft_examples.py`, which shares no code with the engine.

## Pending gates

Tests that report "Skipped" in ctest are placeholders waiting on a dependency.
Replace each when it lands and add the matching CI job:

| Test | Waiting on |
| --- | --- |
| `determinism` | same seed bit-identical across -O0/-O2 with sigma > 0 (needs `eps` noise table from B/D4; repeat-run checks already in `engine_rr` and `regression_heft80`) |
| `bounds_check` | random-DAG batch over all policies (needs a random-DAG generator from A) |
| op-count gate (`tests/expected/perf_counts.txt`) | engine + `SCHED_STATS` counters |

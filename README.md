# sched-sim

Discrete-event scheduling simulator. Module C: event engine + pluggable policies
(`include/scheduler.h`, `src/`).

## Local build and test

```bash
cmake -B build -DSCHED_CHECKS=ON && cmake --build build -j && ctest --test-dir build --output-on-failure
```

Options: `SCHED_SANITIZE=ON` (ASan+UBSan), `SCHED_CHECKS=ON` (invariant asserts),
`SCHED_WERROR=OFF`.

## CI (`.github/workflows/ci.yml`)

Required status check: **`ci-gate`**, which aggregates `format-lint`, `script-lint`
(shellcheck, actionlint, expected files against their scripts), `build-test` (gcc/clang; Debug with checks, Release
without), `sanitizers`, `valgrind`, `interface-guard`.
No wall-clock threshold gates a PR; `perf-report` runs on `main` only and is
informational.

## HEFT regression (`regression_heft80`)

Runs on the fixture in `tests/heft_fixture.c` (DAG, costs, rank_u written out by
hand) until A's reader and D's schedule table land. Table mode: HEFT schedule at sigma = 0 must give makespan 80 and
the per-task start/finish in `tests/expected/heft_example.txt`. Dynamic EFT must
match `tests/expected/eft_example.log` (makespan 76), and the variant that may
wait for a faster busy core must match `tests/expected/eft_wait_example.log`
(82). Those files are written by `tests/expected/gen_heft_examples.py`, which
shares no code with the engine; rerun it instead of editing them
(`scripts/ci/check_expected.sh` fails on any difference).

With sigma > 0, `sim_core_free_at` / `sim_eft` report a busy core's *estimated*
finish; policies never see the true, noisy one.

## CSV output (`trace`, `regression_csv`)

`run_traced()` (`include/sched_trace.h`) is `run()` plus a full record of the run;
`csv_write_run()` (`include/sched_csv.h`) appends it to `runs.csv`, `tasks.csv`,
`cores.csv` and `transfers.csv`. Columns and units: `docs/csv_format.md`. Sample
files for the analysis scripts and the GUI: `tests/expected/csv/`, written by
`gen_heft_examples.py` as well and compared byte for byte.

## Weighted cost and EMA (`weighted`, `regression_heft80`)

`sched_policy_weighted()` (`include/sched_cost.h`) picks the core with the smallest
weighted cost; the formula is in `src/cost.c`, which module B owns. `run_with()`
(`include/sched_options.h`) adds a bias of the estimates and the EMA correction,
for any policy. Formula, comparison rules and open questions: `docs/cost_model.md`.

## Determinism (`determinism`)

`tests/det_dump.c` runs the HEFT example for every policy, two seeds and three
sigmas, printing times in `%a`. The engine is built twice from the same sources
(-O0 and -O2); `tests/det_compare.cmake` requires byte-identical output. Noise
comes from one Z table per seed (`src/noise.c`), shared by all policies and
sigmas; `noise` unit tests check the PRNG against independent reference values.

With sigma > 0, results are bit-identical only for the same libm on a CPU with the
same features: glibc picks its `exp`/`log` code by CPU, and the last bit can differ.
Run one experiment on one machine.

## Pending gates

Tests that report "Skipped" in ctest are placeholders waiting on a dependency.
Replace each when it lands and add the matching CI job:

| Test | Waiting on |
| --- | --- |
| `bounds_check` | random-DAG batch over all policies (needs a random-DAG generator from A) |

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

`ci-gate` is the only required status check; it needs every job below. PRs with a
base other than `main` run the same jobs, but nothing requires them there.

| Job | Checks |
| --- | --- |
| `format-lint` | clang-format, clang-tidy |
| `script-lint` | shellcheck, actionlint, `tests/expected/` against its scripts |
| `build-test` | gcc/clang; Debug with invariants, Release without; every test file and required test registered, none skippable |
| `compiler-parity` | gcc and clang builds give bit-identical schedules |
| `sanitizers` | all tests with ASan, UBSan and float checks, 10000-task graphs included |
| `valgrind` | all test programs, leaks and uninitialised reads, 2000-task graphs |
| `interface-guard` | no malloc in the main loop, label for `scheduler.h` changes |

No wall-clock threshold gates a PR; `perf-report` runs on `main` only and is
informational.

## Simulation properties (`properties`, `properties_large`, `properties_tolerance`)

`tests/prop_sched.c` runs every policy on 200 random graphs with fixed seeds, with
and without noise, bias and EMA. `tests/validate.c` checks each schedule against the
definitions, without engine code except the noise table: precedence and data arrival,
no overlap on a core, durations, energy, EMA estimates, and makespan at least the
critical path and the total work per core. Further properties (replay, no foresight,
redundant edges, renumbering) are listed at the top of `prop_sched.c`. Two of the
policies are deliberately bad ones: one names busy cores, one never names a core.
`properties_tolerance` is a run of 100000 tasks for the engine's rounding tolerance.

"More cores or shorter tasks never make it slower" is NOT among them: list scheduling
does not have that property.

## Memory (`alloc`)

`tests/test_alloc.c` counts the library's own allocations: none after the simulation
has started, and each one failing in turn must give `SCHED_ERR_NOMEM` without a leak.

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
(-O0 and -O2); `tests/det_compare.cmake` requires byte-identical output, and
`scripts/ci/compare_compilers.sh` does the same for gcc against clang. Noise
comes from one Z table per seed (`src/noise.c`), shared by all policies and
sigmas; `noise` unit tests check the PRNG against independent reference values.

With sigma > 0, results are bit-identical only for the same libm on a CPU with the
same features: glibc picks its `exp`/`log` code by CPU, and the last bit can differ.
Run one experiment on one machine.

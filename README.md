# sched-sim

Discrete-event scheduling simulator. Module C: event engine + pluggable policies
(`include/scheduler.h`, `src/`).

Module D provides offline HEFT, PEFT and CPOP, paired batch experiments, and an
offline CSV and Gantt viewer. Build with CMake, then run
`python3 experiments/batch.py --build build --out build/report` and open
`build/report/viewer.html`. [Batch commands, timing definitions and GUI guide](docs/experiments.md)
The [formal sweep and plotting guide](docs/formal_experiments.md) describes the
separate study batches and reproducible figures.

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

## Static HEFT, PEFT and CPOP (`regression_heft80`)

Module D's `sched_heft_build()` (`include/sched_heft.h`) builds an insertion-based
HEFT schedule from `Dag.rank_u` and B's execution and communication estimates.
`sched_peft_build()` (`include/sched_static.h`) computes the Optimistic Cost
Table (OCT) as in [Arabnejad and Barbosa (2014)](https://doi.org/10.1109/TPDS.2013.57).
It prioritizes ready tasks by mean OCT and selects the core minimizing earliest
finish plus OCT. It uses the mean communication delay across distinct core
pairs for the OCT and the selected core pair's delay for the actual placement.

Call `sched_peft_oct_build()` (`include/sched_peft.h`) once after configuring
the workload cost model and before a PEFT run. Static PEFT uses this same
builder. The caller can pass the resulting `PeftOct` through `Policy.ctx` in
a dynamic policy and read its task-major cost matrix and cached row means.
Call `sched_peft_oct_free()` after the run and any other use of the table.

The three algorithms use insertion into idle slots and return a `StaticPlan`.
`sched_cpop_build()` computes upward and downward ranks, maps one critical path
to the core with the lowest cumulative computation cost, and places other
tasks by earliest finish. Its paper example must reproduce makespan 86 and
place n1, n2, n9 and n10 on P2.
Pass `&plan.table` as `Config.table` with `Config.policy = NULL`. The plan's
per-task times can also be passed as `CsvRunInfo.planned_start` and
`planned_finish`. Release it with `sched_static_free()` after the run and any CSV
output.

[D1 handoff for C](docs/experiments.md#d1-靜態排程交接) documents the shared
task-ID indexing, time units and ownership for all three planners.

The regression builds and executes both plans on the fixture in
`tests/heft_fixture.c`. At sigma = 0, the expected makespans on that DAG are 80
for HEFT and 85 for PEFT. Every core and pair of times is checked against
`tests/expected/heft_example.txt` and `tests/expected/peft_example.txt`. Dynamic EFT must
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
files for the analysis scripts and the GUI: `tests/expected/csv/`, including the
HEFT and PEFT plans. `energy_idle` is empty unless `RunOptions.idle_power` is given
(`runs.csv` and `cores.csv` of such runs: `tests/expected/csv_idle_energy/`). The generator writes the references and the regression
compares the actual export byte for byte.

## Weighted cost and EMA (`weighted`, `regression_heft80`)

`sched_policy_weighted()` (`include/sched_cost.h`) picks the core with the smallest
weighted cost; the formula is in `src/cost.c`, which module B owns. `run_with()`
(`include/sched_options.h`) adds a bias of the estimates and the EMA correction,
for any policy. Formula, comparison rules and proposed parameters: `docs/cost_model.md`.

## Dynamic PEFT and planned starts (`regression_heft80`, `properties`)

`sched_policy_peft()` (`include/sched_policies.h`) schedules online with module D's
OCT: idle cores only (makespan 95 on the example), or waiting for a strictly better
busy core (85). `RunOptions.not_before` keeps a table run from starting a task before
a given time, e.g. `StaticPlan.planned_start`, without reserving the core. References:
`peft_dynamic_example.log`, `peft_dynamic_wait_example.log`, `not_before_example.txt`.
Details: `docs/cost_model.md`.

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

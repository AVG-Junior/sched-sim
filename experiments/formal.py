"""Generate paired DAGs and execute separate scheduling experiment sweeps."""

import argparse
import csv
import hashlib
import json
import math
import subprocess
import sys
from pathlib import Path

from juno_r0 import compare


ROOT = Path(__file__).resolve().parents[1]


def file_hash(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--graphs", type=int, required=True, help="number of graphs per CCR")
    parser.add_argument("--start-seed", type=int, default=1)
    parser.add_argument("--ccrs", type=float, nargs="+", default=[0.1, 1, 2, 5, 10])
    parser.add_argument("--tasks", type=int, default=100)
    parser.add_argument("--ratio", type=float, default=2)
    parser.add_argument("--sigmas", type=float, nargs="+", default=[0.3])
    parser.add_argument("--include-r0", action="store_true", help="add Juno r0 weighted sensitivity")
    args = parser.parse_args()
    if args.graphs < 1 or args.tasks < 1 or args.start_seed < 0 or args.start_seed + args.graphs > 2**64:
        parser.error("graphs and tasks must be positive, seeds must fit uint64")
    if any(not math.isfinite(value) or value < 0 for value in args.ccrs) or len(set(args.ccrs)) != len(args.ccrs):
        parser.error("CCR values must be unique, finite and nonnegative")
    if not math.isfinite(args.ratio) or args.ratio < 1:
        parser.error("the E/P ratio must be at least one")
    if args.include_r0 and args.ratio != 2:
        parser.error("Juno energy sensitivity is only defined for the main E/P ratio of 2")
    if any(not math.isfinite(value) or value < 0 for value in args.sigmas) or len(set(args.sigmas)) != len(args.sigmas):
        parser.error("sigma values must be unique, finite and nonnegative")
    build = args.build.resolve()
    generator = build / "dag_cli"
    worker = build / "experiments" / "sched_file_worker"
    if not generator.is_file() or not worker.is_file():
        parser.error("build dag_cli and sched_file_worker first")
    out = args.out.resolve()
    if out.exists():
        parser.error(f"output already exists: {out}")
    out.mkdir(parents=True)
    revision = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, check=True,
                              capture_output=True, text=True).stdout.strip()
    dirty = bool(subprocess.run(["git", "status", "--porcelain"], cwd=ROOT, check=True,
                                capture_output=True, text=True).stdout.strip())
    # Each batch executes all 18 strategies for each condition and graph.
    ccr_one_settings = 9 + (6 if args.ratio == 2 else 0)
    settings_per_sigma = 12 * len(args.ccrs) + (ccr_one_settings if 1 in args.ccrs else 0)
    expected_runs = settings_per_sigma * len(args.sigmas) * args.graphs * 18
    if args.include_r0:
        expected_runs += (len(args.ccrs) + (5 if 1 in args.ccrs else 0)) * len(args.sigmas) * args.graphs
    manifest = {
        "revision": revision, "dirty": dirty, "graphs_per_ccr": args.graphs,
        "start_seed": args.start_seed, "ccrs": args.ccrs, "tasks": args.tasks, "e_p_ratio": args.ratio,
        "generator_sha256": file_hash(generator), "worker_sha256": file_hash(worker),
        "source_sha256": {name: file_hash(ROOT / "experiments" / name)
                          for name in ("formal.py", "plot_formal.py", "batch.py", "analyze.py", "juno_r0.py")},
        "expected_runs": expected_runs,
        "status": "running",
        "power": [526, 48, 117, 33], "p_cores": 2, "e_cores": 4,
        "include_r0": args.include_r0, "r0_power": [616, 15, 93, 6],
        "sigmas": args.sigmas, "latency": 0, "bandwidth": 1,
    }
    manifest_path = out / "study.json"

    def save_manifest():
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    def run(command):
        values = [str(item) for item in command]
        with (out / "commands.jsonl").open("a", encoding="utf-8") as log:
            log.write(json.dumps(values) + "\n")
        print("Running:", Path(values[1]).name if len(values) > 1 and values[1].endswith(".py")
              else Path(values[0]).name, flush=True)
        subprocess.run(values, check=True)

    save_manifest()
    print(f"Planned runs: {expected_runs}", flush=True)
    for ccr in args.ccrs:
        label = str(float(ccr)).replace(".", "p")
        graph_dir = out / "graphs" / f"ccr-{label}"
        graph_dir.mkdir(parents=True)
        seed_map = graph_dir / "seeds.csv"
        graphs = []
        seeds = range(args.start_seed, args.start_seed + args.graphs)
        with seed_map.open("w", encoding="utf-8", newline="") as file:
            writer = csv.writer(file)
            writer.writerow(("dag_id", "seed"))
            for seed in seeds:
                graph = graph_dir / f"ccr-{label}-seed-{seed}.dag"
                run([generator, "main", "-v", args.tasks, "-ccr", ccr, "-ratio", args.ratio,
                     "-s", seed, "-o", graph])
                writer.writerow((graph.stem, seed))
                graphs.append(graph)

        common = [sys.executable, "-B", ROOT / "experiments" / "batch.py",
                  "--build", build, "--dag", *graphs, "--seed-map", seed_map, "--ccr", ccr,
                  "--p-cores", 2, "--e-cores", 4, "--sigmas", *args.sigmas,
                  "--comm-latency", 0, "--comm-bandwidth", 1,
                  "--no-viewer"]

        def batch(name, extra, power=(526, 48, 117, 33), weighted_only=False):
            batch_dir = out / "batches" / f"ccr-{label}-{name}"
            run([*common, "--out", batch_dir, "--power", *power,
                 *(["--weighted-wait-only"] if weighted_only else []), *extra])
            with (batch_dir / "runs.csv").open(encoding="utf-8", newline="") as file:
                rows = list(csv.DictReader(file))
            failures = sum(row["rc"] != "0" for row in rows)
            if failures:
                raise RuntimeError(f"{batch_dir}: {failures} failed runs; raw results are preserved")
            required = ("makespan", "energy_dynamic", "energy_idle", "task_deadline_miss",
                        "dag_deadline_miss", "sched_time_us")
            if any(any(not row[field] for field in required) for row in rows):
                raise RuntimeError(f"{batch_dir}: required metrics are missing; raw results are preserved")
            with (batch_dir / "settings.csv").open(encoding="utf-8", newline="") as file:
                settings = {row["run_id"]: row for row in csv.DictReader(file)}
            if any(row["policy"].startswith(("static-", "dynamic-peft")) and
                   not settings[row["run_id"]]["offline_plan_us"] for row in rows):
                raise RuntimeError(f"{batch_dir}: offline planning time is missing; raw results are preserved")

        batch("main", ["--deadline-k", 1.2, "--weights", 1, 0, 0,
                       "--bias-amplitudes", 0, 0.2, 0.4, "--ema-lambdas", 0, 0.2])
        for k in (1.1, 1.5):
            batch(f"deadline-{k}", ["--deadline-k", k, "--weights", 1, 0, 0,
                                     "--bias-amplitudes", 0, 0.2, 0.4, "--ema-lambdas", 0])
        if ccr == 1:
            batch("ema-sensitivity", ["--deadline-k", 1.2, "--weights", 1, 0, 0,
                                      "--bias-amplitudes", 0, 0.2, 0.4,
                                      "--ema-lambdas", 0, 0.1, 0.3])
            if args.ratio == 2:
                beta = []
                for value in (0, 0.25, 0.5, 1, 1.5, 2):
                    beta.extend(("--weights", value, 0, 0))
                batch("beta", ["--deadline-k", 1.2, *beta, "--bias-amplitudes", 0.2,
                               "--ema-lambdas", 0])
        if args.include_r0:
            r0_beta = (0, 0.25, 0.5, 1, 1.5, 2) if ccr == 1 else (1,)
            weights = [item for value in r0_beta for item in ("--weights", value, 0, 0)]
            batch("r0-weighted", ["--deadline-k", 1.2, *weights,
                                  "--bias-amplitudes", 0.2, "--ema-lambdas", 0],
                  power=(616, 15, 93, 6), weighted_only=True)
    if args.include_r0:
        compare(out)
    manifest["status"] = "complete"
    save_manifest()
    print("Completed:", out)


if __name__ == "__main__":
    main()

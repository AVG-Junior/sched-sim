"""Run paired scheduling experiments sequentially with a fresh planner for each trial."""
import argparse
import csv
import hashlib
import itertools
import json
import math
import re
import subprocess
import sys
import uuid
from pathlib import Path

from analyze import report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--out", type=Path, required=True, help="new directory for this batch")
    parser.add_argument("--dag", type=Path, nargs="+", help="module A .dag files (default: paper fixture)")
    parser.add_argument("--seeds", type=int, nargs="+", default=[1, 2, 3, 4, 5])
    parser.add_argument("--seed-map", type=Path, help="CSV with dag_id,seed rows; one seed per DAG")
    parser.add_argument("--no-viewer", action="store_true", help="skip the embedded viewer")
    parser.add_argument("--weighted-wait-only", action="store_true", help="run only weighted wait")
    parser.add_argument("--sigmas", type=float, nargs="+", default=[0.0, 0.3, 0.8])
    parser.add_argument("--p-cores", type=int, nargs="+", default=[1], help="leading P columns; remaining columns are E")
    parser.add_argument("--e-cores", type=int, help="explicit E-core count for .dag inputs")
    parser.add_argument("--comm-latency", type=float, help="cross-core message latency in us (default: 0)")
    parser.add_argument("--comm-bandwidth", type=float, help="cross-core bandwidth in bytes/us (default: 1)")
    parser.add_argument("--ccr", type=float, help="CCR label shared by all DAGs in this batch")
    parser.add_argument("--graph-deadline", type=float, help="assign task deadlines from this graph deadline in us")
    parser.add_argument("--deadline-k", type=float, help="graph deadline = k times the static HEFT makespan")
    parser.add_argument("--power", type=float, nargs=4, metavar=("P_ACTIVE", "P_IDLE", "E_ACTIVE", "E_IDLE"))
    parser.add_argument("--weights", action="append", nargs=3, type=float, metavar=("BETA", "GAMMA", "DELTA"))
    parser.add_argument("--ema-lambdas", type=float, nargs="+", default=[0.0],
                        help="EMA smoothing factors; the sweep always includes zero")
    parser.add_argument("--bias-amplitudes", type=float, nargs="+", default=[0.0],
                        help="bias factors are sampled uniformly from 1 ± amplitude")
    args = parser.parse_args()
    if args.ccr is not None and (not math.isfinite(args.ccr) or args.ccr < 0):
        parser.error("--ccr must be finite and nonnegative")
    if args.ccr is not None and not args.dag:
        parser.error("--ccr requires --dag")
    if args.dag and args.ccr is None:
        print("warning: CCR is unspecified; set --ccr for CCR-based comparisons", file=sys.stderr)
    if args.seed_map and not args.dag:
        parser.error("--seed-map requires --dag")
    if args.e_cores is not None and (not args.dag or args.e_cores < 0):
        parser.error("--e-cores requires --dag and a nonnegative count")
    if (args.deadline_k is not None or args.power is not None) and not args.dag:
        parser.error("--deadline-k and --power require --dag")
    if args.deadline_k is not None and (not math.isfinite(args.deadline_k) or args.deadline_k <= 0
                                        or args.graph_deadline is not None):
        parser.error("--deadline-k must be positive and cannot be combined with --graph-deadline")
    if args.power and any(not math.isfinite(value) or value < 0 for value in args.power):
        parser.error("power values must be finite and nonnegative")
    network = (args.comm_latency, args.comm_bandwidth, args.graph_deadline)
    if any(value is not None for value in network) and not args.dag:
        parser.error("communication settings and graph deadline require --dag")
    latency, bandwidth, graph_deadline = (
        value if value is not None else default for value, default in zip(network, (0.0, 1.0, 0.0))
    )
    if not all(math.isfinite(value) and value >= 0 for value in (latency, bandwidth, graph_deadline)) or bandwidth == 0:
        parser.error("latency and graph deadline must be nonnegative; bandwidth must be positive")
    weights = [tuple(w) for w in args.weights] if args.weights else [(1.0, 1.0, 1.0)]
    if any(s < 0 or s >= 2**64 for s in args.seeds) or any(n < 0 for n in args.p_cores):
        parser.error("seeds must be uint64 and core counts must be nonnegative")
    if any(not math.isfinite(x) or x < 0 for x in [*args.sigmas, *itertools.chain.from_iterable(weights)]):
        parser.error("sigma and weights must be finite and nonnegative")
    if any(not 0 <= x <= 1 for x in args.ema_lambdas) or any(not 0 <= x < 1 for x in args.bias_amplitudes):
        parser.error("EMA lambda must be in [0,1] and bias amplitude must be in [0,1)")
    for values in (args.seeds, args.sigmas, args.p_cores, weights, args.ema_lambdas, args.bias_amplitudes):
        if len(set(values)) != len(values):
            parser.error("duplicate values on a sweep axis")
    name = "sched_file_worker" if args.dag else "sched_paper_worker"
    worker = (args.build / "experiments" / name).resolve()
    if not worker.is_file():
        parser.error(f"build {name} first (expected {worker})")
    graphs = {}
    inputs = {}
    for file in args.dag or [None]:
        if file is None:
            graphs["heft10"] = None
            inputs["heft10"] = {"source": "paper fixture"}
        else:
            file = file.resolve()
            if not file.is_file():
                parser.error(f"missing DAG: {file}")
            label = re.sub(r"[^A-Za-z0-9_.-]", "_", file.stem)
            if label in graphs:
                parser.error(f"duplicate DAG label: {label}")
            graphs[label] = file
            inputs[label] = {"source": str(file), "sha256": hashlib.sha256(file.read_bytes()).hexdigest()}
    batch_id = uuid.uuid4().hex
    seed_map = {}
    if args.seed_map:
        try:
            with args.seed_map.open(encoding="utf-8-sig", newline="") as file:
                reader = csv.DictReader(file)
                if reader.fieldnames is None or not {"dag_id", "seed"} <= set(reader.fieldnames):
                    raise ValueError("seed-map requires dag_id and seed columns")
                for row in reader:
                    label, seed = row["dag_id"], int(row["seed"])
                    if not label or label in seed_map or seed < 0 or seed >= 2**64:
                        raise ValueError("seed-map contains duplicate DAGs or invalid seeds")
                    seed_map[label] = seed
        except (OSError, ValueError, TypeError, csv.Error) as exc:
            parser.error(str(exc))
        if set(seed_map) != set(graphs):
            parser.error("seed-map must contain exactly one entry for every DAG")
        if len(set(seed_map.values())) != len(seed_map):
            parser.error("seed-map assigns the same seed to multiple DAGs in this CCR batch")
    ema_lambdas = args.ema_lambdas if 0 in args.ema_lambdas else [0.0, *args.ema_lambdas]
    manifest = {"batch_id": batch_id, "inputs": inputs, "worker": name, "seeds": args.seeds, "sigmas": args.sigmas,
                "p_cores": args.p_cores, "e_cores": args.e_cores, "weights": weights,
                "comm_latency": latency, "comm_bandwidth": bandwidth, "graph_deadline": graph_deadline,
                "deadline_k": args.deadline_k, "power": args.power,
                "seed_map": seed_map, "ccr": args.ccr, "weighted_wait_only": args.weighted_wait_only,
                "ema_lambdas": ema_lambdas, "bias_amplitudes": args.bias_amplitudes,
                "bias_model": "uniform by task type and P/E core type, seeded independently of noise"}
    try:
        output = args.out.resolve()
        if output.exists():
            raise ValueError(f"output already exists: {output}")
        for path in graphs.values():
            if path is not None:
                for n_p in args.p_cores:
                    subprocess.run([str(worker), "--check-dag", str(path), str(n_p),
                                    str(args.e_cores if args.e_cores is not None else -1)], check=True)
        output.mkdir(parents=True)
        (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        combinations = itertools.product(graphs, args.seeds, args.sigmas, args.p_cores, weights,
                                         ema_lambdas, args.bias_amplitudes)
        for i, (label, seed, sigma, n_p, weight, ema_lambda, bias) in enumerate(combinations, 1):
            if seed_map and seed != args.seeds[0]:
                continue
            if seed_map:
                seed = seed_map[label]
            command = [str(worker), label, f"{batch_id}-case{i:06d}", str(seed), str(sigma), str(n_p),
                       *map(str, weight), "--adaptation", str(ema_lambda), str(bias)]
            if graphs[label]:
                command.extend(("--network", str(latency), str(bandwidth), str(graph_deadline)))
                if args.ccr is not None:
                    command.extend(("--ccr", str(args.ccr)))
                if args.deadline_k is not None:
                    command.extend(("--deadline-k", str(args.deadline_k)))
                if args.power is not None:
                    command.extend(("--power", *map(str, args.power)))
                if args.weighted_wait_only:
                    command.append("--weighted-wait-only")
                command.append(str(graphs[label]))
                if args.e_cores is not None:
                    command.append(str(args.e_cores))
            elif args.weighted_wait_only:
                command.append("--weighted-wait-only")
            subprocess.run(command, cwd=output, check=True)
        counts = report(output, output, viewer=not args.no_viewer)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"batch failed: {exc}\n")
    print(f"{counts[0]} runs, {counts[1]} failed. Results: {args.out.resolve()}")


if __name__ == "__main__":
    main()

"""Run paired scheduling experiments sequentially with a fresh planner for each trial."""
import argparse
import hashlib
import itertools
import json
import math
import re
import subprocess
import uuid
from pathlib import Path

from analyze import new_output, report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--out", type=Path, required=True, help="new directory for this batch")
    parser.add_argument("--dag", type=Path, nargs="+", help="module A .dag files (default: paper fixture)")
    parser.add_argument("--seeds", type=int, nargs="+", default=[1, 2, 3, 4, 5])
    parser.add_argument("--sigmas", type=float, nargs="+", default=[0.0, 0.3, 0.8])
    parser.add_argument("--p-cores", type=int, nargs="+", default=[1], help="leading P columns; remaining columns are E")
    parser.add_argument("--e-cores", type=int, help="explicit E-core count for .dag inputs")
    parser.add_argument("--comm-latency", type=float, help="cross-core message latency in us (default: 0)")
    parser.add_argument("--comm-bandwidth", type=float, help="cross-core bandwidth in bytes/us (default: 1)")
    parser.add_argument("--graph-deadline", type=float, help="assign task deadlines from this graph deadline in us")
    parser.add_argument("--weights", action="append", nargs=3, type=float, metavar=("BETA", "GAMMA", "DELTA"))
    parser.add_argument("--ema-lambdas", type=float, nargs="+", default=[0.0],
                        help="EMA smoothing factors; the sweep always includes zero")
    parser.add_argument("--bias-amplitudes", type=float, nargs="+", default=[0.0],
                        help="bias factors are sampled uniformly from 1 ± amplitude")
    args = parser.parse_args()
    if args.e_cores is not None and (not args.dag or args.e_cores < 0):
        parser.error("--e-cores requires --dag and a nonnegative count")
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
    ema_lambdas = args.ema_lambdas if 0 in args.ema_lambdas else [0.0, *args.ema_lambdas]
    manifest = {"batch_id": batch_id, "inputs": inputs, "worker": name, "seeds": args.seeds, "sigmas": args.sigmas,
                "p_cores": args.p_cores, "e_cores": args.e_cores, "weights": weights,
                "comm_latency": latency, "comm_bandwidth": bandwidth, "graph_deadline": graph_deadline,
                "ema_lambdas": ema_lambdas, "bias_amplitudes": args.bias_amplitudes,
                "bias_model": "uniform by task type and P/E core type, seeded independently of noise"}
    try:
        with new_output(args.out) as output:
            combinations = itertools.product(graphs, args.seeds, args.sigmas, args.p_cores, weights,
                                             ema_lambdas, args.bias_amplitudes)
            for i, (label, seed, sigma, n_p, weight, ema_lambda, bias) in enumerate(combinations, 1):
                command = [str(worker), label, f"{batch_id}-case{i:06d}", str(seed), str(sigma), str(n_p),
                           *map(str, weight), "--adaptation", str(ema_lambda), str(bias)]
                if graphs[label]:
                    command.extend(("--network", str(latency), str(bandwidth), str(graph_deadline)))
                    command.append(str(graphs[label]))
                    if args.e_cores is not None:
                        command.append(str(args.e_cores))
                subprocess.run(command, cwd=output, check=True)
            (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
            counts = report(output, output)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"batch failed: {exc}\n")
    print(f"{counts[0]} runs, {counts[1]} failed. Results: {args.out.resolve()}")


if __name__ == "__main__":
    main()

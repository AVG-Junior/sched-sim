"""Compare Juno r0 against paired r2 runs, retaining the source of each result."""

import csv
import json
import math
import statistics
from collections import defaultdict
from pathlib import Path


R2 = (526.0, 48.0, 117.0, 33.0)
R0 = (616.0, 15.0, 93.0, 6.0)
POWER = ("p_active", "p_idle", "e_active", "e_idle")
CONDITIONS = ("ccr", "comm_latency", "comm_bandwidth", "deadline_k", "graph_deadline",
              "beta", "gamma", "delta", "ema_lambda", "bias_amplitude")
PAIR_COLUMNS = ("ccr", "dag_id", "seed", "sigma", "policy", "variant", "beta", "gamma",
                "delta", "ema_lambda", "bias_amplitude", "deadline_k", "graph_deadline",
                "comm_latency", "comm_bandwidth", "r0_source", "r2_run_id", "r0_run_id",
                "r2_makespan", "r0_makespan", "r2_dynamic", "r2_idle", "r2_total",
                "r0_dynamic", "r0_idle", "r0_total", "makespan_ratio", "energy_ratio")
GROUP_COLUMNS = ("ccr", "sigma", "policy", "variant", "beta", "gamma", "delta",
                 "ema_lambda", "bias_amplitude", "deadline_k", "graph_deadline",
                 "comm_latency", "comm_bandwidth", "r0_source")


def rows(path):
    with path.open(encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def load(path, power):
    settings = {row["run_id"]: row for row in rows(path / "settings.csv")}
    runs = rows(path / "runs.csv")
    if len(settings) != len(runs):
        raise ValueError(f"{path}: inconsistent run settings")
    for run in runs:
        setting = settings[run["run_id"]]
        if (run["rc"] != "0" or (run["n_p"], run["n_e"]) != ("2", "4") or
                setting["model"] != "module-b" or
                tuple(float(setting[key]) for key in POWER) != power):
            raise ValueError(f"{path}: failed run or unexpected power model/core configuration")
        run.update({key: setting[key] for key in CONDITIONS})
    return runs


def key(run):
    return (run["dag_id"], int(run["seed"]), float(run["sigma"]), run["policy"], run["variant"],
            *(float(run[name]) for name in CONDITIONS))


def save(path, columns, data):
    with path.open("w", encoding="utf-8", newline="") as file:
        writer = csv.DictWriter(file, fieldnames=columns)
        writer.writeheader()
        writer.writerows(data)


def compare(study):
    study = Path(study)
    manifest = json.loads((study / "study.json").read_text(encoding="utf-8"))
    pairs = []
    for ccr in manifest["ccrs"]:
        label = str(float(ccr)).replace(".", "p")
        root = study / "batches"
        main = root / f"ccr-{label}-main"
        weighted_r2 = root / f"ccr-{label}-beta" if ccr == 1 else main
        weighted_r0 = root / f"ccr-{label}-r0-weighted"
        paths = (main, weighted_r2, weighted_r0)
        inputs = [json.loads((path / "manifest.json").read_text(encoding="utf-8"))["inputs"]
                  for path in paths]
        if inputs[0] != inputs[1] or inputs[0] != inputs[2]:
            raise ValueError(f"CCR {ccr}: graph paths or hashes differ between batches")
        baseline = [r for r in load(main, R2) if r["policy"] != "weighted" and
                    float(r["ema_lambda"]) == 0 and float(r["bias_amplitude"]) == 0.2]
        cores = defaultdict(list)
        for row in rows(main / "cores.csv"):
            cores[row["run_id"]].append(row)
        for run in baseline:
            core_rows = cores[run["run_id"]]
            if (len(core_rows) != 6 or {int(row["core"]) for row in core_rows} != set(range(6)) or
                    any(row["kind"] != ("P" if int(row["core"]) < 2 else "E") for row in core_rows)):
                raise ValueError(f"{run['run_id']}: invalid core rows")
            dynamic = sum(float(row["energy_dynamic"]) * (R0[0] / R2[0] if row["kind"] == "P"
                                                               else R0[2] / R2[2]) for row in core_rows)
            idle = sum(float(row["energy_idle"]) * (R0[1] / R2[1] if row["kind"] == "P"
                                                         else R0[3] / R2[3]) for row in core_rows)
            pairs.append(pair(run, None, dynamic, idle))
        r2 = {}
        for run in load(weighted_r2, R2):
            if (run["policy"], run["variant"]) == ("weighted", "wait") and (
                    float(run["ema_lambda"]) == 0 and float(run["bias_amplitude"]) == 0.2):
                k = key(run)
                if k in r2:
                    raise ValueError(f"duplicate r2 weighted condition: {k}")
                r2[k] = run
        r0_runs = load(weighted_r0, R0)
        seen = set()
        for run in r0_runs:
            k = key(run)
            if (run["policy"], run["variant"]) != ("weighted", "wait") or k in seen or k not in r2:
                raise ValueError(f"unmatched or duplicate r0 weighted condition: {k}")
            seen.add(k)
            pairs.append(pair(r2[k], run, float(run["energy_dynamic"]), float(run["energy_idle"])))
        expected = manifest["graphs_per_ccr"] * len(manifest["sigmas"]) * (6 if ccr == 1 else 1)
        if len(seen) != expected or (ccr == 1 and len(r2) != expected):
            raise ValueError(f"CCR {ccr}: incomplete weighted sensitivity")
        if len(baseline) != manifest["graphs_per_ccr"] * len(manifest["sigmas"]) * 16:
            raise ValueError(f"CCR {ccr}: incomplete non-weighted baseline")

    grouped = defaultdict(list)
    for row in pairs:
        grouped[tuple(row[column] for column in GROUP_COLUMNS)].append(row)
    summary = []
    for group, data in sorted(grouped.items()):
        result = dict(zip(GROUP_COLUMNS, group))
        result["graphs"] = len(data)
        for metric in ("energy_ratio", "makespan_ratio"):
            values = [row[metric] for row in data]
            result[f"mean_{metric}"] = statistics.mean(values)
            result[f"sd_{metric}"] = statistics.stdev(values) if len(values) > 1 else ""
            result[f"se_{metric}"] = statistics.stdev(values) / math.sqrt(len(values)) if len(values) > 1 else ""
        summary.append(result)
    output = study / "analysis"
    output.mkdir(exist_ok=False)
    save(output / "juno_r0_pairs.csv", PAIR_COLUMNS, pairs)
    save(output / "juno_r0_summary.csv", (*GROUP_COLUMNS, "graphs", "mean_energy_ratio",
         "sd_energy_ratio", "se_energy_ratio", "mean_makespan_ratio", "sd_makespan_ratio",
         "se_makespan_ratio"), summary)


def pair(r2, r0, dynamic, idle):
    result = {key: r2[key] for key in PAIR_COLUMNS if key in r2}
    result.update(r0_source="rerun" if r0 else "recomputed", r2_run_id=r2["run_id"],
                  r0_run_id=r0["run_id"] if r0 else "", r2_makespan=float(r2["makespan"]),
                  r0_makespan=float(r0["makespan"] if r0 else r2["makespan"]),
                  r2_dynamic=float(r2["energy_dynamic"]), r2_idle=float(r2["energy_idle"]),
                  r0_dynamic=dynamic, r0_idle=idle)
    result["r2_total"] = result["r2_dynamic"] + result["r2_idle"]
    result["r0_total"] = dynamic + idle
    if result["r2_total"] <= 0 or result["r2_makespan"] <= 0:
        raise ValueError("cannot calculate ratio with a zero r2 energy or makespan")
    result["energy_ratio"] = result["r0_total"] / result["r2_total"]
    result["makespan_ratio"] = result["r0_makespan"] / result["r2_makespan"]
    return result

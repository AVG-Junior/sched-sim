"""Analyze engine CSVs and export an offline, interactive Gantt viewer."""
import argparse
import csv
import json
import math
import statistics
import sys
import tempfile
from collections import Counter, defaultdict
from contextlib import contextmanager
from pathlib import Path


GUI = Path(__file__).resolve().parents[1] / "gui"
VIEWER_MAX_BYTES = 32 * 1024 * 1024
TABLES = ("runs", "tasks", "cores", "transfers")
CONDITIONS = ("dag_id", "sigma", "n_p", "n_e", "beta", "gamma", "delta", "bias_amplitude",
              "model", "p_active", "p_idle", "e_active", "e_idle", "deadline_k", "graph_deadline",
              "ccr", "comm_latency", "comm_bandwidth", "ema_lambda")
GROUP = (*CONDITIONS, "policy", "variant")
NUMERIC_CONDITIONS = set(CONDITIONS) - {"dag_id", "model"}


@contextmanager
def new_output(destination):
    """Publish all files together, and preserve any previous batch."""
    destination = destination.resolve()
    if destination.exists():
        raise ValueError(f"output already exists: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".sched-", dir=destination.parent) as tmp:
        stage = Path(tmp) / "output"
        stage.mkdir()
        yield stage
        stage.rename(destination)


def rows(directory, name, required):
    with (directory / (name + ".csv")).open(encoding="utf-8-sig", newline="") as file:
        reader = csv.DictReader(file)
        header = reader.fieldnames or []
        if len(header) != len(set(header)) or not set(required) <= set(header):
            raise ValueError(f"{name}.csv: invalid header; required {', '.join(required)}")
        for row in reader:
            if None in row or None in row.values() or not row["run_id"]:
                raise ValueError(f"{name}.csv:{reader.line_num}: malformed row")
            yield row


def number(row, field):
    value = row.get(field, "")
    if value == "":
        return None
    x = float(value)
    if not math.isfinite(x) or x < 0:
        raise ValueError(f"{row['run_id']}: invalid {field}")
    return x


def avg(items):
    present = [x for x in items if x is not None]
    return statistics.fmean(present) if present else None


def baseline_for(run):
    if run["policy"].startswith("static-") and run["variant"] == "not-before":
        return run["policy"], ""
    if run["policy"] in ("dynamic-eft-wait", "dynamic-peft-wait") or (
            run["policy"] == "weighted" and run["variant"].startswith("wait")):
        return "dynamic-eft-wait", ""
    return "dynamic-eft", ""


def write_csv(path, data, fields):
    with path.open("w", encoding="utf-8", newline="") as file:
        writer = csv.DictWriter(file, fields)
        writer.writeheader()
        writer.writerows(data)


def export_viewer(source, target):
    template = (GUI / "index.html").read_text(encoding="utf-8")
    names = [*TABLES, "settings"] if (source / "settings.csv").is_file() else TABLES
    csv_text = {n: (source / (n + ".csv")).read_text(encoding="utf-8-sig") for n in names}
    payload = json.dumps(csv_text, ensure_ascii=True).replace("<", "\\u003c")
    css = (GUI / "viewer.css").read_text(encoding="utf-8")
    js = (GUI / "viewer.js").read_text(encoding="utf-8")
    template = template.replace('<link rel="stylesheet" href="viewer.css">', f"<style>{css}</style>")
    template = template.replace('<script src="viewer.js"></script>',
                                f'<script id="dataset" type="application/json">{payload}</script>\n<script>{js}</script>')
    target.write_text(template, encoding="utf-8")


def report(source, output, viewer=True):
    required = ("run_id", "dag_id", "policy", "variant", "seed", "sigma", "n_p", "n_e", "rc",
                "v", "e", "makespan", "energy_dynamic", "cross_core_edges", "transfer_volume",
                "task_deadline_miss", "sched_time_us")
    runs = {}
    for row in rows(source, "runs", required):
        rid = row["run_id"]
        if rid in runs:
            raise ValueError(f"duplicate run_id: {rid}")
        runs[rid] = row
    if not runs:
        raise ValueError("runs.csv is empty")
    settings = {}
    if (source / "settings.csv").is_file():
        for meta in rows(source, "settings", ("run_id",)):
            rid = meta["run_id"]
            if rid in settings or rid not in runs:
                raise ValueError(f"settings.csv: duplicate or unknown {rid}")
            settings[rid] = meta
        if set(settings) != set(runs):
            raise ValueError("settings.csv is missing run IDs")
    deadlines = Counter()
    non_compute = defaultdict(list)
    planned_runs = set()
    for name, columns, size_key in (("tasks", ("task", "lft", "planned_start"), "v"), ("cores", ("core",), None),
                                    ("transfers", ("src", "dst"), "e")):
        count = Counter()
        for detail in rows(source, name, ("run_id", *columns)):
            rid = detail["run_id"]
            if rid not in runs or runs[rid]["rc"] != "0":
                raise ValueError(f"{name}.csv: unexpected run_id {rid}")
            count[rid] += 1
            if name == "tasks" and detail["lft"] != "":
                deadlines[rid] += 1
            if name == "tasks" and detail["planned_start"] != "":
                planned_runs.add(rid)
            if name == "cores":
                wait, idle = number(detail, "wait"), number(detail, "idle")
                non_compute[rid].append(None if wait is None or idle is None else wait + idle)
        for rid, run in runs.items():
            if run["rc"] != "0":
                continue
            expected = int(run[size_key]) if size_key else int(run["n_p"]) + int(run["n_e"])
            if count[rid] != expected:
                raise ValueError(f"{rid}: expected {expected} {name}, got {count[rid]}")

    groups = defaultdict(list)
    references = defaultdict(list)
    ema_controls = defaultdict(list)
    seen_trials = {}
    for rid, run in runs.items():
        meta = settings.get(rid, {})
        fields = ("beta", "gamma", "delta", "bias_amplitude", "model", "p_active", "p_idle",
                  "e_active", "e_idle", "deadline_k", "graph_deadline", "ccr",
                  "comm_latency", "comm_bandwidth", "ema_lambda", "case_id")
        run.update({k: meta.get(k, "") for k in fields})
        group = tuple(run[k] for k in GROUP)
        trial = tuple(float(run[k]) if k in NUMERIC_CONDITIONS and run[k] else run[k] for k in GROUP)
        trial += (int(run["seed"]),)
        if trial in seen_trials:
            raise ValueError(f"duplicate trial: {seen_trials[trial]} and {rid}")
        seen_trials[trial] = rid
        # Older four-file datasets lack case_id. Only use an unambiguous baseline.
        run["pair_key"] = (*group[:len(CONDITIONS)], run["seed"], run["case_id"])
        groups[group].append(run)
        references[run["pair_key"], run["policy"], run["variant"]].append(run)
        run["ema_key"] = (*group[:len(CONDITIONS) - 1], run["seed"], run["policy"], run["variant"])
        if run["ema_lambda"] and float(run["ema_lambda"]) == 0:
            ema_controls[run["ema_key"]].append(run)
    missing_conditions = [field for field in ("ccr", "comm_latency", "comm_bandwidth")
                          if any(not run[field] for run in runs.values())]
    if missing_conditions:
        print("warning: unknown " + ", ".join(missing_conditions) +
              "; keep data with unknown conditions separate from other experiments", file=sys.stderr)

    def non_compute_total(rid):
        times = non_compute[rid]
        return None if not times or None in times else math.fsum(times)

    paired = []
    summary = []
    for group, members in sorted(groups.items()):
        ok = [r for r in members if r["rc"] == "0"]
        metrics = defaultdict(list)
        wins = ties = losses = miss = eligible = dag_miss = dag_eligible = 0
        for run in ok:
            rid = run["run_id"]
            meta = settings.get(rid, {})
            span = number(run, "makespan")
            if span is None:
                raise ValueError(f"{rid}: missing makespan")
            online = number(run, "sched_time_us")
            needs_plan = (run["policy"].startswith(("static-", "dynamic-peft")) or rid in planned_runs
                          or bool(meta.get("offline_plan_us")))
            offline = number(meta, "offline_plan_us") if needs_plan else None
            total = None if online is None or (needs_plan and offline is None) else online + (offline or 0)
            non_compute_us = non_compute_total(rid)
            for name, value in (("makespan", span), ("offline_plan_us", offline),
                                ("online_sched_us", online), ("total_sched_us", total),
                                ("non_compute_us", non_compute_us)):
                metrics[name].append(value)
            for field in ("energy_dynamic", "energy_idle", "cross_core_edges", "transfer_volume"):
                metrics[field].append(number(run, field))
            dynamic, idle = number(run, "energy_dynamic"), number(run, "energy_idle")
            metrics["energy_total"].append(dynamic + idle if dynamic is not None and idle is not None else None)
            task_eligible = deadlines[rid]
            task_miss = int(run["task_deadline_miss"]) if task_eligible else 0
            miss += task_miss
            eligible += task_eligible
            dag_missed = number(run, "dag_deadline_miss")
            if dag_missed is not None:
                dag_miss += int(dag_missed)
                dag_eligible += 1
            baseline, baseline_variant = baseline_for(run)
            matches = references[run["pair_key"], baseline, baseline_variant]
            reference = matches[0] if len(matches) == 1 and matches[0]["rc"] == "0" else None
            delta = speedup = delta_non_compute = None
            if reference:
                base = number(reference, "makespan")
                delta = span - base
                speedup = base / span if span else None
                wins += delta < 0
                ties += delta == 0
                losses += delta > 0
                metrics["speedup"].append(speedup)
                reference_non_compute = non_compute_total(reference["run_id"])
                if non_compute_us is not None and reference_non_compute is not None:
                    delta_non_compute = non_compute_us - reference_non_compute
            controls = ema_controls[run["ema_key"]]
            ema_control = (controls[0] if run["ema_lambda"] and float(run["ema_lambda"]) > 0
                           and len(controls) == 1 and controls[0]["rc"] == "0" else None)
            ema_delta = span - number(ema_control, "makespan") if ema_control else None
            control_span = number(ema_control, "makespan") if ema_control else None
            ema_ratio = span / control_span if control_span else None
            metrics["ema_delta_makespan_us"].append(ema_delta)
            metrics["ema_ratio"].append(ema_ratio)
            paired.append(dict(run_id=rid, baseline=baseline, baseline_variant=baseline_variant,
                               baseline_run_id=reference["run_id"] if reference else "",
                               delta_makespan_us=delta, speedup=speedup, offline_plan_us=offline,
                               online_sched_us=online, total_sched_us=total, non_compute_us=non_compute_us,
                               delta_non_compute_us=delta_non_compute,
                               task_deadlines=task_eligible,
                               task_deadline_miss=task_miss if task_eligible else None,
                               task_miss_rate=task_miss / task_eligible if task_eligible else None,
                               dag_deadline_miss=dag_missed,
                               ema_control_run_id=ema_control["run_id"] if ema_control else "",
                               ema_delta_makespan_us=ema_delta, ema_ratio=ema_ratio))
        result = dict(zip(GROUP, group))
        result.update(attempts=len(members), successes=len(ok), failures=len(members)-len(ok),
                      pairs=wins+ties+losses, wins=wins, ties=ties, losses=losses)
        for field in ("makespan", "speedup", "energy_dynamic", "energy_idle", "energy_total", "cross_core_edges", "transfer_volume",
                      "offline_plan_us", "online_sched_us", "total_sched_us", "non_compute_us",
                      "ema_delta_makespan_us", "ema_ratio"):
            result["mean_" + field] = avg(metrics[field])
        result["total_sched_samples"] = sum(value is not None for value in metrics["total_sched_us"])
        result["sd_makespan"] = statistics.stdev(metrics["makespan"]) if len(ok) > 1 else None
        result["task_miss_rate"] = miss / eligible if eligible else None
        result["task_deadlines"] = eligible
        result["task_deadline_misses"] = miss
        result["dag_miss_rate"] = dag_miss / dag_eligible if dag_eligible else None
        result["dags_with_deadline"] = dag_eligible
        summary.append(result)
    write_csv(output / "summary.csv", summary, summary[0].keys())
    across = defaultdict(list)
    for entry in summary:
        key = tuple(entry[field] for field in GROUP if field != "dag_id")
        across[key].append(entry)
    graph_summary = []
    for key, entries in sorted(across.items()):
        result = dict(zip((field for field in GROUP if field != "dag_id"), key))
        result["graphs"] = len(entries)
        for field in ("makespan", "speedup", "energy_dynamic", "energy_idle", "energy_total", "offline_plan_us",
                      "online_sched_us", "total_sched_us", "non_compute_us",
                      "ema_delta_makespan_us", "ema_ratio"):
            values = [row["mean_" + field] for row in entries if row["mean_" + field] is not None]
            result["mean_" + field] = avg(values)
            result["sd_" + field] = statistics.stdev(values) if len(values) > 1 else None
            if field == "ema_ratio":
                result["se_ema_ratio"] = statistics.stdev(values) / math.sqrt(len(values)) if len(values) > 1 else None
        for field in ("task_miss_rate", "dag_miss_rate"):
            values = [row[field] for row in entries if row[field] is not None]
            result["mean_" + field] = avg(values)
            result["sd_" + field] = statistics.stdev(values) if len(values) > 1 else None
        graph_summary.append(result)
    write_csv(output / "summary_across_dags.csv", graph_summary, graph_summary[0].keys())
    write_csv(output / "paired.csv", paired, ("run_id", "baseline", "baseline_variant", "baseline_run_id",
              "delta_makespan_us", "speedup", "offline_plan_us", "online_sched_us", "total_sched_us",
              "non_compute_us", "delta_non_compute_us", "task_deadlines", "task_deadline_miss",
              "task_miss_rate", "dag_deadline_miss", "ema_control_run_id", "ema_delta_makespan_us", "ema_ratio"))
    if viewer:
        if sum((source / (name + ".csv")).stat().st_size for name in TABLES) <= VIEWER_MAX_BYTES:
            export_viewer(source, output / "viewer.html")
        else:
            print("Viewer skipped because the input CSV files exceed 32 MiB.", file=sys.stderr)
    return len(runs), sum(row["rc"] != "0" for row in runs.values())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    try:
        with new_output(args.out) as output:
            report(args.source, output)
    except (OSError, ValueError, csv.Error) as exc:
        parser.exit(1, f"analysis failed: {exc}\n")

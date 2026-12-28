"""End-to-end checks for native plan timing, paired trials and legacy CSV reports."""
import csv
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(sys.argv[1]).resolve()


def read(path):
    with path.open(encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def run(script, *args, success=True):
    result = subprocess.run([sys.executable, "-B", str(ROOT / "experiments" / script), *map(str, args)],
                            capture_output=True, text=True, check=False)
    if (result.returncode == 0) != success:
        raise AssertionError(result.stdout + result.stderr)
    return result


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    data = root / "batch"
    run("batch.py", "--build", BUILD, "--out", data, "--seeds", 3, 4, "--sigmas", 0, 0.3)
    runs = {r["run_id"]: r for r in read(data / "runs.csv")}
    settings = {r["run_id"]: r for r in read(data / "settings.csv")}
    pairs = read(data / "paired.csv")
    tasks = read(data / "tasks.csv")
    assert len(runs) == len(pairs) == 72 and runs.keys() == settings.keys()
    assert {"fifo-eft", "edf-eft", "static-pets", "dynamic-peft-rank-only",
            "dynamic-peft-core-only"} <= {r["policy"] for r in runs.values()}
    for pair in pairs:
        r = runs[pair["run_id"]]
        m = settings[r["run_id"]]
        ref = runs[pair["baseline_run_id"]]
        assert r["seed"] == ref["seed"] and r["sigma"] == ref["sigma"]
        assert m["case_id"] == settings[ref["run_id"]]["case_id"]
        assert float(pair["delta_makespan_us"]) == float(r["makespan"]) - float(ref["makespan"])
        assert math.isfinite(float(pair["non_compute_us"]))
        offline = 0
        if r["policy"].startswith(("static-", "dynamic-peft")):
            offline = float(m["offline_plan_us"])
            assert math.isfinite(offline) and offline >= 0
        else:
            assert m["offline_plan_us"] == ""
        if r["policy"].startswith("dynamic-peft"):
            wait = r["policy"] == "dynamic-peft-wait"
            assert ref["policy"] == ("dynamic-eft-wait" if wait else "dynamic-eft")
            if float(r["sigma"]) == 0:
                assert float(r["makespan"]) == {"dynamic-peft": 95, "dynamic-peft-wait": 85,
                                               "dynamic-peft-rank-only": 87,
                                               "dynamic-peft-core-only": 101}[r["policy"]]
        if r["variant"] == "not-before":
            assert ref["policy"] == r["policy"] and ref["variant"] == ""
            assert pair["delta_non_compute_us"]
        if r["policy"].startswith("static-"):
            if float(r["sigma"]) == 0:
                assert float(r["makespan"]) == {"static-heft": 80, "static-peft": 85,
                                               "static-cpop": 86, "static-pets": 76}[r["policy"]]
            planned = [t for t in tasks if t["run_id"] == r["run_id"]]
            assert sorted(int(t["task"]) for t in planned) == list(range(int(r["v"])))
            for task in planned:
                start, finish = float(task["planned_start"]), float(task["planned_finish"])
                assert 0 <= start <= finish < math.inf
                if float(r["sigma"]) == 0:
                    assert start == float(task["start"])
                    assert finish == float(task["finish"])
        assert math.isclose(float(pair["total_sched_us"]), offline + float(r["sched_time_us"]))
        assert int(pair["task_deadline_miss"]) == int(r["task_deadline_miss"])
        assert float(pair["task_miss_rate"]) == int(r["task_deadline_miss"]) / 9
    assert all(r["successes"] == r["pairs"] == "2" for r in read(data / "summary.csv"))
    assert 'id="dataset"' in (data / "viewer.html").read_text(encoding="utf-8")
    sys.path.insert(0, str(ROOT / "experiments"))
    import analyze
    analyze.VIEWER_MAX_BYTES = 0
    oversized = root / "oversized"
    oversized.mkdir()
    analyze.report(data, oversized)
    assert (oversized / "summary.csv").is_file() and not (oversized / "viewer.html").exists()
    run("batch.py", "--build", BUILD, "--out", data, success=False)

    adaptive = root / "adaptation"
    run("batch.py", "--build", BUILD, "--out", adaptive, "--seeds", 1, "--sigmas", 0,
        "--ema-lambdas", 0.2, "--bias-amplitudes", 0, 0.4)
    adaptive_runs = {r["run_id"]: r for r in read(adaptive / "runs.csv")}
    adaptive_meta = {m["run_id"]: m for m in read(adaptive / "settings.csv")}
    adaptive_pairs = {p["run_id"]: p for p in read(adaptive / "paired.csv")}
    assert len(adaptive_runs) == len(adaptive_pairs) == 72
    for rid, trial in adaptive_runs.items():
        meta = adaptive_meta[rid]
        assert trial["rc"] == "0"
        if float(meta["ema_lambda"]) > 0:
            control = adaptive_pairs[rid]["ema_control_run_id"]
            assert float(adaptive_meta[control]["ema_lambda"]) == 0
            assert adaptive_meta[control]["bias_amplitude"] == meta["bias_amplitude"]
            assert (adaptive_runs[control]["policy"], adaptive_runs[control]["variant"]) == (
                trial["policy"], trial["variant"])
            expected = float(trial["makespan"]) / float(adaptive_runs[control]["makespan"])
            assert math.isclose(float(adaptive_pairs[rid]["ema_ratio"]), expected)
    biases = {}
    ema_changed = False
    for task in read(adaptive / "tasks.csv"):
        rid = task["run_id"]
        meta = adaptive_meta[rid]
        if adaptive_runs[rid]["variant"] == "not-before":
            assert float(task["start"]) >= float(task["planned_start"])
            assert float(task["dispatch"]) >= float(task["planned_start"])
        bias = float(task["bias"])
        amp = float(meta["bias_amplitude"])
        kind = int(task["core"]) < int(adaptive_runs[rid]["n_p"])
        key = (amp, task["type"], kind)
        assert 1 - amp <= bias <= 1 + amp
        assert bias == biases.setdefault(key, bias)
        if float(meta["ema_lambda"]) > 0 and amp > 0 and task["est_ema"] != task["est"]:
            ema_changed = True
    assert ema_changed

    if (BUILD / "experiments/sched_file_worker").is_file():
        graph = root / "two-types.dag"
        graph.write_text("DAG_FORMAT 1.0\nTASKS 6\nCORES 2\nSEED 0\nDESC two_types\n" +
                         "".join(f"T {task} 0 1 {2 if task == 5 else 30} 2 6\n"
                                 for task in range(6)), encoding="ascii")
        six = root / "six-cores"
        run("batch.py", "--build", BUILD, "--dag", graph, "--out", six,
            "--p-cores", 2, "--e-cores", 4, "--seeds", 1, "--sigmas", 0)
        file_runs = read(six / "runs.csv")
        assert len(file_runs) == 18
        assert all((r["n_p"], r["n_e"], r["rc"]) == ("2", "4", "0") for r in file_runs)
        rr = next(r for r in file_runs if r["policy"] == "round-robin")
        six_tasks = read(six / "tasks.csv")
        six_settings = {r["run_id"]: r for r in read(six / "settings.csv")}
        durations = {int(t["core"]): float(t["finish"]) - float(t["start"])
                     for t in six_tasks if t["run_id"] == rr["run_id"]}
        assert durations == {0: 2, 1: 2, 2: 6, 3: 6, 4: 6, 5: 6}
        model = six_settings[rr["run_id"]]["model"]
        assert model in ("module-b", "reference")
        if "--expect-idle-power" in sys.argv:
            assert model == "module-b"
            assert all(r["energy_idle"] != "" for r in file_runs if r["rc"] == "0")
        for task in (t for t in six_tasks if t["run_id"] == rr["run_id"]):
            meta = six_settings[rr["run_id"]]
            power = float(meta["p_active"] if int(task["core"]) < 2 else meta["e_active"])
            assert float(task["energy"]) == power * (float(task["finish"]) - float(task["start"]))
        if rr["energy_idle"]:
            idle = float(rr["energy_idle"])
            summary_row = next(r for r in read(six / "summary.csv") if r["policy"] == "round-robin")
            assert math.isclose(float(summary_row["mean_energy_idle"]), idle)
            assert math.isclose(float(summary_row["mean_energy_total"]),
                                idle + float(rr["energy_dynamic"]))
            for core in (c for c in read(six / "cores.csv") if c["run_id"] == rr["run_id"]):
                idle_power = float(meta["p_idle"] if int(core["core"]) < 2 else meta["e_idle"])
                assert abs(float(core["energy_idle"]) -
                           idle_power * (float(rr["makespan"]) - float(core["busy"]))) < 0.002
        for policy, finish, miss in (("fifo-eft", 6, 1), ("edf-eft", 2, 0)):
            trial = next(r for r in file_runs if r["policy"] == policy)
            task = next(t for t in six_tasks if t["run_id"] == trial["run_id"] and t["task"] == "5")
            assert float(task["finish"]) == finish and int(task["miss"]) == miss

        sweep = root / "core-sweep"
        run("batch.py", "--build", BUILD, "--dag", graph, "--out", sweep, "--p-cores", 2, 4,
            "--e-cores", 4, "--comm-latency", 3, "--comm-bandwidth", 2, "--graph-deadline", 30,
            "--seeds", 1, "--sigmas", 0)
        sweep_runs = {r["run_id"]: r for r in read(sweep / "runs.csv")}
        assert len(sweep_runs) == 36
        assert {(r["n_p"], r["n_e"], r["rc"]) for r in sweep_runs.values()} == {
            ("2", "4", "0"), ("4", "4", "0")}
        rr_tasks = [t for t in read(sweep / "tasks.csv")
                    if sweep_runs[t["run_id"]]["policy"] == "round-robin"]
        assert all(float(t["lft"]) == 30 and int(t["miss"]) == 0 for t in rr_tasks)
        assert sum(float(t["finish"]) - float(t["start"]) == 2 for t in rr_tasks
                   if sweep_runs[t["run_id"]]["n_p"] == "4") == 4

        second = root / "other.dag"
        second.write_text(graph.read_text(encoding="ascii").replace(" 2 6\n", " 4 12\n"),
                          encoding="ascii")
        seeds = root / "seeds.csv"
        seeds.write_text("dag_id,seed\ntwo-types,11\nother,12\n", encoding="ascii")
        trial_dir = root / "per-graph"
        args = ["batch.py", "--build", BUILD, "--dag", graph, second, "--out", trial_dir,
                "--p-cores", 2, "--e-cores", 4, "--seed-map", seeds,
                "--deadline-k", 2, "--ccr", 1, "--comm-latency", 3, "--comm-bandwidth", 2,
                "--sigmas", 0, "--no-viewer"]
        if model == "module-b":
            args.extend(["--power", 10, 2, 7, 3])
        run(*args)
        trials = {r["run_id"]: r for r in read(trial_dir / "runs.csv")}
        meta = {r["run_id"]: r for r in read(trial_dir / "settings.csv")}
        assert len(trials) == 36 and not (trial_dir / "viewer.html").exists()
        assert {(r["dag_id"], r["seed"]) for r in trials.values()} == {
            ("two-types", "11"), ("other", "12")}
        if model == "module-b":
            assert all(tuple(float(m[k]) for k in ("p_active", "p_idle", "e_active", "e_idle"))
                       == (10, 2, 7, 3) for m in meta.values())
            for task in read(trial_dir / "tasks.csv"):
                power = 10 if int(task["core"]) < 2 else 7
                assert math.isclose(float(task["energy"]),
                                    power * (float(task["finish"]) - float(task["start"])),
                                    abs_tol=0.01)
            if "--expect-idle-power" in sys.argv:
                for core in read(trial_dir / "cores.csv"):
                    trial = trials[core["run_id"]]
                    power = 2 if int(core["core"]) < 2 else 3
                    assert abs(float(core["energy_idle"]) -
                               power * (float(trial["makespan"]) - float(core["busy"]))) < 0.01
        assert all(float(m["deadline_k"]) == 2 for m in meta.values())
        assert all((float(m["ccr"]), float(m["comm_latency"]), float(m["comm_bandwidth"]))
                   == (1, 3, 2) for m in meta.values())
        deadlines = {}
        for task in read(trial_dir / "tasks.csv"):
            trial = trials[task["run_id"]]
            if trial["policy"] == "static-heft":
                deadlines.setdefault(trial["dag_id"], set()).add(float(task["lft"]))
        for trial in trials.values():
            if trial["policy"] == "static-heft":
                assert deadlines[trial["dag_id"]] == {2 * float(trial["makespan"])}
        assert len({next(iter(values)) for values in deadlines.values()}) == 2
        aggregate = read(trial_dir / "summary_across_dags.csv")
        assert aggregate and all(row["graphs"] == "2" for row in aggregate)
        assert all(float(row["deadline_k"]) == 2 for row in aggregate)

        other_trial = root / "other-settings"
        other_args = ["batch.py", "--build", BUILD, "--dag", graph, second, "--out", other_trial,
                      "--p-cores", 2, "--e-cores", 4, "--seed-map", seeds,
                      "--deadline-k", 3, "--ccr", 1, "--comm-latency", 3, "--comm-bandwidth", 2,
                      "--sigmas", 0, "--no-viewer"]
        if model == "module-b":
            other_args.extend(["--power", 11, 4, 8, 5])
        run(*other_args)
        inputs = [trial_dir, other_trial]
        if model == "module-b":
            power_trial = root / "other-power"
            run("batch.py", "--build", BUILD, "--dag", graph, second, "--out", power_trial,
                "--p-cores", 2, "--e-cores", 4, "--seed-map", seeds, "--deadline-k", 2,
                "--ccr", 1, "--comm-latency", 3, "--comm-bandwidth", 2,
                "--sigmas", 0, "--no-viewer", "--power", 11, 4, 8, 5)
            inputs.append(power_trial)
        combined = root / "combined"
        combined.mkdir()
        for filename in ("runs.csv", "tasks.csv", "cores.csv", "transfers.csv", "settings.csv"):
            rows = [row for source in inputs for row in read(source / filename)]
            with (trial_dir / filename).open(encoding="utf-8", newline="") as file:
                fields = csv.DictReader(file).fieldnames
            with (combined / filename).open("w", newline="", encoding="utf-8") as file:
                writer = csv.DictWriter(file, fieldnames=fields)
                writer.writeheader()
                writer.writerows(rows)
        combined_report = root / "combined-report"
        run("analyze.py", combined, "--out", combined_report)
        results = [r for r in read(combined_report / "summary_across_dags.csv")
                   if r["policy"] == "dynamic-eft"]
        assert len(results) == (3 if model == "module-b" else 2)
        assert {float(r["deadline_k"]) for r in results} == {2, 3}
        if model == "module-b":
            assert {(float(r["deadline_k"]), float(r["p_active"]), float(r["e_active"]))
                    for r in results} == {(2, 10, 7), (2, 11, 8), (3, 11, 8)}

        duplicate_seeds = root / "duplicate-seeds.csv"
        duplicate_seeds.write_text("dag_id,seed\ntwo-types,11\nother,11\n", encoding="ascii")
        duplicate_out = root / "duplicate-seed-output"
        failure = run("batch.py", "--build", BUILD, "--dag", graph, second, "--out", duplicate_out,
                      "--p-cores", 2, "--e-cores", 4, "--ccr", 1, "--seed-map", duplicate_seeds,
                      "--sigmas", 0, success=False)
        assert "same seed" in failure.stderr
        assert not duplicate_out.exists()

        condition_inputs = []
        # Each pair differs in one condition while using the same graphs and seeds.
        for index, (ccr, latency, bandwidth, deadline) in enumerate(
                ((1, 3, 2, 20), (10, 3, 2, 20), (1, 4, 2, 20),
                 (1, 3, 3, 20), (1, 3, 2, 30))):
            destination = root / f"condition-{index}"
            run("batch.py", "--build", BUILD, "--dag", graph, second, "--out", destination,
                "--p-cores", 2, "--e-cores", 4, "--seed-map", seeds, "--ccr", ccr,
                "--comm-latency", latency, "--comm-bandwidth", bandwidth,
                "--graph-deadline", deadline, "--sigmas", 0, "--no-viewer")
            condition_inputs.append(destination)
        condition_data = root / "condition-data"
        condition_data.mkdir()
        for filename in ("runs.csv", "tasks.csv", "cores.csv", "transfers.csv", "settings.csv"):
            rows = [row for source in condition_inputs for row in read(source / filename)]
            with (condition_inputs[0] / filename).open(encoding="utf-8", newline="") as file:
                fields = csv.DictReader(file).fieldnames
            with (condition_data / filename).open("w", encoding="utf-8", newline="") as file:
                writer = csv.DictWriter(file, fieldnames=fields)
                writer.writeheader()
                writer.writerows(rows)
        condition_report = root / "condition-report"
        run("analyze.py", condition_data, "--out", condition_report)
        condition_rows = [r for r in read(condition_report / "summary_across_dags.csv")
                          if r["policy"] == "dynamic-eft"]
        assert {(float(r["ccr"]), float(r["comm_latency"]), float(r["comm_bandwidth"]),
                 float(r["graph_deadline"])) for r in condition_rows} == {
                     (1, 3, 2, 20), (10, 3, 2, 20), (1, 4, 2, 20),
                     (1, 3, 3, 20), (1, 3, 2, 30)}
        assert all(r["graphs"] == "2" for r in condition_rows)
        assert all(r["baseline_run_id"] for r in read(condition_report / "paired.csv"))
        indexed = {(r["ccr"], r["comm_latency"], r["comm_bandwidth"], r["graph_deadline"]): r
                   for r in condition_rows}
        for source in condition_inputs:
            separate = next(r for r in read(source / "summary_across_dags.csv")
                            if r["policy"] == "dynamic-eft")
            key = tuple(separate[field] for field in
                        ("ccr", "comm_latency", "comm_bandwidth", "graph_deadline"))
            for field in ("mean_makespan", "sd_makespan", "mean_speedup", "mean_energy_total"):
                assert indexed[key][field] == separate[field]

        # A second batch with the same lambda=0 trials must fail analysis even
        # though it has distinct run_id and case_id values.
        repeated = root / "repeated"
        run("batch.py", "--build", BUILD, "--dag", graph, second, "--out", repeated,
            "--p-cores", 2, "--e-cores", 4, "--seed-map", seeds, "--ccr", 1,
            "--comm-latency", 3, "--comm-bandwidth", 2,
            "--graph-deadline", 20, "--sigmas", 0, "--ema-lambdas", 0.2, "--no-viewer")
        duplicate_data = root / "duplicate-trials"
        duplicate_data.mkdir()
        for filename in ("runs.csv", "tasks.csv", "cores.csv", "transfers.csv", "settings.csv"):
            rows = read(condition_inputs[0] / filename) + read(repeated / filename)
            with (condition_inputs[0] / filename).open(encoding="utf-8", newline="") as file:
                fields = csv.DictReader(file).fieldnames
            with (duplicate_data / filename).open("w", encoding="utf-8", newline="") as file:
                writer = csv.DictWriter(file, fieldnames=fields)
                writer.writeheader()
                writer.writerows(rows)
        failure = run("analyze.py", duplicate_data, "--out", root / "duplicate-report", success=False)
        assert "duplicate trial" in failure.stderr

        if (BUILD / "dag_cli").is_file() and model == "module-b":
            study = root / "formal-smoke"
            run("formal.py", "--build", BUILD, "--out", study, "--graphs", 2,
                "--tasks", 6, "--ccrs", 1, "--include-r0")
            assert len(read(study / "graphs" / "ccr-1p0" / "seeds.csv")) == 2
            for name in ("main", "deadline-1.1", "deadline-1.5", "ema-sensitivity", "beta"):
                directory = study / "batches" / f"ccr-1p0-{name}"
                trials = read(directory / "runs.csv")
                assert trials and all(row["rc"] == "0" and row["v"] == "6" for row in trials)
                assert all(row["ccr"] == "1" and row["model"] == "module-b"
                           for row in read(directory / "settings.csv"))
                assert not (directory / "viewer.html").exists()
            assert (study / "study.json").is_file() and (study / "commands.jsonl").is_file()
            manifest = json.loads((study / "study.json").read_text(encoding="utf-8"))
            assert manifest["expected_runs"] == 984 and manifest["status"] == "complete"
            assert len((study / "commands.jsonl").read_text(encoding="utf-8").splitlines()) == 8
            r0_dir = study / "batches" / "ccr-1p0-r0-weighted"
            r0_runs = read(r0_dir / "runs.csv")
            assert len(r0_runs) == 12 and all((r["policy"], r["variant"]) == ("weighted", "wait")
                                               for r in r0_runs)
            pairs = read(study / "analysis" / "juno_r0_pairs.csv")
            assert len(pairs) == 44 and sum(r["r0_source"] == "rerun" for r in pairs) == 12
            summary = read(study / "analysis" / "juno_r0_summary.csv")
            assert all(r["graphs"] == "2" and r["se_energy_ratio"] for r in summary)
            # Independently rerun every policy under r0 and check that conversion matches.
            graph_dir = study / "graphs" / "ccr-1p0"
            direct = root / "r0-direct"
            run("batch.py", "--build", BUILD, "--out", direct, "--dag",
                *sorted(graph_dir.glob("*.dag")), "--seed-map", graph_dir / "seeds.csv",
                "--ccr", 1, "--p-cores", 2, "--e-cores", 4, "--sigmas", 0.3,
                "--power", 616, 15, 93, 6, "--deadline-k", 1.2, "--weights", 1, 0, 0,
                "--bias-amplitudes", 0.2, "--ema-lambdas", 0, "--no-viewer")
            direct_runs = {(r["dag_id"], r["policy"], r["variant"]): r for r in read(direct / "runs.csv")}
            for pair in pairs:
                if pair["r0_source"] != "recomputed":
                    continue
                actual = direct_runs[(pair["dag_id"], pair["policy"], pair["variant"])]
                assert float(pair["r0_makespan"]) == float(actual["makespan"])
                assert math.isclose(float(pair["r0_dynamic"]), float(actual["energy_dynamic"]), rel_tol=1e-7)
                assert math.isclose(float(pair["r0_idle"]), float(actual["energy_idle"]), rel_tol=1e-7)
            speed_study = root / "speed-smoke"
            run("formal.py", "--build", BUILD, "--out", speed_study, "--graphs", 1,
                "--tasks", 4, "--ccrs", 1, "--ratio", 1.2)
            assert not (speed_study / "batches" / "ccr-1p0-beta").exists()
            speed_manifest = json.loads((speed_study / "study.json").read_text(encoding="utf-8"))
            assert speed_manifest["expected_runs"] == 378 and speed_manifest["status"] == "complete"
            run("formal.py", "--build", BUILD, "--out", study, "--graphs", 2,
                "--tasks", 6, "--ccrs", 1, success=False)

        no_e = root / "missing-e"
        run("batch.py", "--build", BUILD, "--dag", graph, "--out", no_e,
            "--p-cores", 2, "--seeds", 1, "--sigmas", 0, success=False)
        assert not no_e.exists()

        broken = root / "broken.dag"
        broken.write_text("not a DAG\n", encoding="ascii")
        invalid_batch = root / "invalid-dag"
        run("batch.py", "--build", BUILD, "--dag", graph, broken, "--out", invalid_batch,
            "--p-cores", 2, "--e-cores", 4, "--seeds", 1, "--sigmas", 0, success=False)
        assert not invalid_batch.exists()

        tied = root / "tied.dag"
        tied.write_text("DAG_FORMAT 1.0\nTASKS 2\nCORES 3\nSEED 0\nDESC tied\n"
                        "T 0 0 1 -1 9 5 4\nT 1 0 1 -1 9 7 2\n", encoding="ascii")
        tied_out = root / "tied-output"
        run("batch.py", "--build", BUILD, "--dag", tied, "--out", tied_out,
            "--p-cores", 3, "--seeds", 1, "--sigmas", 0)
        pets = next(r for r in read(tied_out / "runs.csv") if r["policy"] == "static-pets")
        assert float(pets["makespan"]) == 6

        edge = root / "edge.dag"
        edge.write_text("DAG_FORMAT 1.0\nTASKS 3\nCORES 2\nSEED 0\nDESC edge\n"
                        "T 0 0 1 -1 2 2\nT 1 0 1 -1 2 2\nT 2 0 1 -1 2 2\n"
                        "E 0 2 8\nE 1 2 8\n", encoding="ascii")
        edge_out = root / "edge-output"
        run("batch.py", "--build", BUILD, "--dag", edge, "--out", edge_out,
            "--p-cores", 1, "--e-cores", 1, "--comm-latency", 3,
            "--comm-bandwidth", 2, "--seeds", 1, "--sigmas", 0)
        transfers = [t for t in read(edge_out / "transfers.csv")
                     if t["src_core"] != t["dst_core"] and float(t["bytes"]) > 0]
        assert transfers
        assert all(abs(float(t["arrive"]) - float(t["start"]) -
                       (3 + float(t["bytes"]) / 2)) < 0.002 for t in transfers)

        edf_graph = root / "edf-tie.dag"
        edf_graph.write_text("DAG_FORMAT 1.0\nTASKS 2\nCORES 2\nSEED 0\nDESC edf_tie\n"
                             "T 0 0 1 10.000000000001 2 2\n"
                             "T 1 0 1 10.000000000000 2 2\n", encoding="ascii")
        edf_out = root / "edf-output"
        run("batch.py", "--build", BUILD, "--dag", edf_graph, "--out", edf_out,
            "--p-cores", 1, "--e-cores", 1, "--seeds", 1, "--sigmas", 0)
        edf = next(r for r in read(edf_out / "runs.csv") if r["policy"] == "edf-eft")
        assert {t["task"]: t["core"] for t in read(edf_out / "tasks.csv")
                if t["run_id"] == edf["run_id"]} == {"0": "0", "1": "1"}

        preserved = root / "report-failure"
        inject = ("import sys; sys.path.insert(0, sys.argv[1]); import batch; "
                  "batch.report=lambda *a, **k: (_ for _ in ()).throw(ValueError('test failure')); "
                  "sys.argv=['batch.py', *sys.argv[2:]]; batch.main()")
        result = subprocess.run([sys.executable, "-B", "-c", inject, str(ROOT / "experiments"),
                                 "--build", str(BUILD), "--dag", str(graph), "--out", str(preserved),
                                 "--p-cores", "2", "--e-cores", "4", "--seeds", "1", "--sigmas", "0"],
                                capture_output=True, text=True, check=False)
        assert result.returncode != 0
        assert (preserved / "manifest.json").is_file() and len(read(preserved / "runs.csv")) == 18

    legacy = root / "legacy"
    legacy_result = run("analyze.py", ROOT / "tests/expected/csv", "--out", legacy)
    assert "warning: unknown ccr, comm_latency, comm_bandwidth" in legacy_result.stderr
    old = read(legacy / "summary.csv")
    assert sum(int(r["failures"]) for r in old) == 1
    assert all(r["mean_offline_plan_us"] == r["mean_total_sched_us"] == "" for r in old)
    with (data / "runs.csv").open("a", newline="", encoding="utf-8") as file:
        csv.DictWriter(file, fieldnames=next(iter(runs.values())).keys()).writerow(next(iter(runs.values())))
    run("analyze.py", data, "--out", root / "invalid", success=False)
    assert not (root / "invalid").exists()

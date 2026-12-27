"""End-to-end checks for native plan timing, paired trials and legacy CSV reports."""
import csv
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


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    data = root / "batch"
    run("batch.py", "--build", BUILD, "--out", data, "--seeds", 3, 4, "--sigmas", 0, 0.3)
    runs = {r["run_id"]: r for r in read(data / "runs.csv")}
    settings = {r["run_id"]: r for r in read(data / "settings.csv")}
    pairs = read(data / "paired.csv")
    tasks = read(data / "tasks.csv")
    assert len(runs) == len(pairs) == 32 and runs.keys() == settings.keys()
    for pair in pairs:
        r = runs[pair["run_id"]]
        m = settings[r["run_id"]]
        ref = runs[pair["baseline_run_id"]]
        assert r["seed"] == ref["seed"] and r["sigma"] == ref["sigma"]
        assert m["case_id"] == settings[ref["run_id"]]["case_id"]
        assert float(pair["delta_makespan_us"]) == float(r["makespan"]) - float(ref["makespan"])
        offline = 0
        if r["policy"].startswith("static-"):
            offline = float(m["offline_plan_us"])
            assert math.isfinite(offline) and offline >= 0
            if float(r["sigma"]) == 0:
                assert float(r["makespan"]) == {"static-heft": 80, "static-peft": 85,
                                               "static-cpop": 86}[r["policy"]]
            planned = [t for t in tasks if t["run_id"] == r["run_id"]]
            assert sorted(int(t["task"]) for t in planned) == list(range(int(r["v"])))
            for task in planned:
                start, finish = float(task["planned_start"]), float(task["planned_finish"])
                assert 0 <= start <= finish < math.inf
                if float(r["sigma"]) == 0:
                    assert start == float(task["start"])
                    assert finish == float(task["finish"])
        else:
            assert m["offline_plan_us"] == ""
        assert math.isclose(float(pair["total_sched_us"]), offline + float(r["sched_time_us"]))
    assert all(r["successes"] == r["pairs"] == "2" for r in read(data / "summary.csv"))
    assert 'id="dataset"' in (data / "viewer.html").read_text(encoding="utf-8")
    run("batch.py", "--build", BUILD, "--out", data, success=False)

    if (BUILD / "experiments/sched_file_worker").is_file():
        graph = root / "two-types.dag"
        graph.write_text("DAG_FORMAT 1.0\nTASKS 6\nCORES 2\nSEED 0\nDESC two_types\n" +
                         "".join(f"T {task} 0 1 -1 2 6\n" for task in range(6)), encoding="ascii")
        six = root / "six-cores"
        run("batch.py", "--build", BUILD, "--dag", graph, "--out", six,
            "--p-cores", 2, "--e-cores", 4, "--seeds", 1, "--sigmas", 0)
        file_runs = read(six / "runs.csv")
        assert len(file_runs) == 8
        assert all((r["n_p"], r["n_e"], r["rc"]) == ("2", "4", "0") for r in file_runs)
        rr = next(r for r in file_runs if r["policy"] == "round-robin")
        durations = {int(t["core"]): float(t["finish"]) - float(t["start"])
                     for t in read(six / "tasks.csv") if t["run_id"] == rr["run_id"]}
        assert durations == {0: 2, 1: 2, 2: 6, 3: 6, 4: 6, 5: 6}

    legacy = root / "legacy"
    run("analyze.py", ROOT / "tests/expected/csv", "--out", legacy)
    old = read(legacy / "summary.csv")
    assert sum(int(r["failures"]) for r in old) == 1
    assert all(r["mean_offline_plan_us"] == r["mean_total_sched_us"] == "" for r in old)
    with (data / "runs.csv").open("a", newline="", encoding="utf-8") as file:
        csv.DictWriter(file, fieldnames=next(iter(runs.values())).keys()).writerow(next(iter(runs.values())))
    run("analyze.py", data, "--out", root / "invalid", success=False)
    assert not (root / "invalid").exists()

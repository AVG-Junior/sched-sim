#!/usr/bin/env python3
"""Independent reference for the HEFT paper example (shares no code with the engine).

Usage: gen_heft_examples.py [outdir]
  - recomputes the HEFT table (insertion-based), checks makespan == 80 and writes
    it to heft_example.txt (1-based ids, as in the paper)
  - simulates dynamic EFT (rank_u priority, ties -> smaller id) and writes, in
    the engine's event-log format (0-based ids):
      eft_example.log       idle cores only
      eft_wait_example.log  may wait for a busy core whose EFT is strictly smaller (G6)
  - writes csv/{runs,tasks,cores,transfers}.csv for those two runs, the HEFT table
    executed eagerly, and one failing run (docs/csv_format.md); also the sample
    data for the GUI and the analysis scripts
  Semantics match the engine: all events at one timestamp are handled before
  the single decision that follows (G4); deferred tasks go back afterwards.
"""
import heapq
import os
import sys

W = [[14, 16, 9], [13, 19, 18], [11, 13, 19], [13, 8, 17], [12, 13, 10],
     [13, 16, 9], [7, 15, 11], [5, 11, 14], [18, 12, 20], [21, 7, 16]]
E = {(0, 1): 18, (0, 2): 12, (0, 3): 9, (0, 4): 11, (0, 5): 14, (1, 7): 19,
     (1, 8): 16, (2, 6): 23, (3, 7): 27, (3, 8): 23, (4, 8): 13, (5, 7): 15,
     (6, 9): 17, (7, 9): 11, (8, 9): 13}
V, P = 10, 3
succ = {i: sorted(j for (a, j) in E if a == i) for i in range(V)}
pred = {i: sorted(a for (a, j) in E if j == i) for i in range(V)}

rank = {}
def rank_u(i):
    if i not in rank:
        rank[i] = sum(W[i]) / P + max([E[(i, j)] + rank_u(j) for j in succ[i]], default=0)
    return rank[i]
for i in range(V):
    rank_u(i)
# Round to kill float noise so n3/n4 (both exactly 80) tie as in the paper.
prio = {i: round(rank[i], 9) for i in range(V)}


def heft():
    order = sorted(range(V), key=lambda i: (-prio[i], i))
    slots = [[] for _ in range(P)]
    aft, ast, core = {}, {}, {}
    for i in order:
        best = None
        for p in range(P):
            dat = max([aft[q] + (E[(q, i)] if core[q] != p else 0) for q in pred[i]], default=0)
            t = dat
            for (s, f) in sorted(slots[p]):
                if t + W[i][p] <= s:
                    break
                t = max(t, f)
            if best is None or t + W[i][p] < best[0]:
                best = (t + W[i][p], t, p)
        eft, t, p = best
        slots[p].append((t, eft)); ast[i], aft[i], core[i] = t, eft, p
    return ast, aft, core


def dynamic_eft(wait=False):
    """Event-driven; one decision after all events of a timestamp (G4).
    Returns (log, makespan, rec) with rec[i] = task i's columns for tasks.csv."""
    now, free_at = 0.0, [0.0] * P
    busy = [False] * P
    remaining = {i: len(pred[i]) for i in range(V)}
    aft, core = {}, {}
    rec, t_ready = {}, {i: 0.0 for i in range(V)}
    ready, events, log = [], [], []
    for i in range(V):
        if remaining[i] == 0:
            heapq.heappush(ready, (-prio[i], i))

    def decide():
        deferred = []
        while ready and not all(busy):
            item = heapq.heappop(ready)
            i = item[1]
            best, best_busy = None, None
            for p in range(P):
                dat = max([aft[q] + (E[(q, i)] if core[q] != p else 0) for q in pred[i]], default=0)
                eft = max(now, free_at[p], dat) + W[i][p]
                if busy[p]:
                    if best_busy is None or eft < best_busy:
                        best_busy = eft
                elif best is None or eft < best[0]:
                    best = (eft, p, dat)
            if wait and best_busy is not None and best_busy < best[0]:
                deferred.append(item)
                continue
            _, p, dat = best
            start = max(now, dat)
            fin = start + W[i][p]
            busy[p] = True; core[i] = p; free_at[p] = fin; aft[i] = fin
            heapq.heappush(events, (fin, i))
            rec[i] = dict(core=p, ready=t_ready[i], dispatch=now, data_ready=dat, start=start, finish=fin)
            log.append(f"t={now:.3f} DISPATCH task={i} core={p} start={start:.3f} finish={fin:.3f}")
        for item in deferred:
            heapq.heappush(ready, item)

    decide()
    while events:
        now = events[0][0]
        while events and events[0][0] == now:
            _, i = heapq.heappop(events)
            busy[core[i]] = False
            log.append(f"t={now:.3f} FINISH task={i} core={core[i]}")
            for j in succ[i]:
                remaining[j] -= 1
                if remaining[j] == 0:
                    t_ready[j] = now
                    heapq.heappush(ready, (-prio[j], j))
        decide()
    return log, max(aft.values()), rec


def run_table(order):
    """Runs per-core task lists as early as possible: a task is dispatched once it
    is ready, its core is free and it is next on that core. None = deadlock."""
    rec, pos, free = {}, [0] * P, [0] * P
    while len(rec) < V:
        progress = False
        for p in range(P):
            if pos[p] == len(order[p]):
                continue
            i = order[p][pos[p]]
            if any(q not in rec for q in pred[i]):
                continue
            ready = max([rec[q]["finish"] for q in pred[i]], default=0)
            dat = max([rec[q]["finish"] + (E[(q, i)] if rec[q]["core"] != p else 0) for q in pred[i]], default=0)
            disp = max(ready, free[p])
            start = max(disp, dat)
            rec[i] = dict(core=p, ready=ready, dispatch=disp, data_ready=dat, start=start, finish=start + W[i][p])
            free[p] = rec[i]["finish"]
            pos[p] += 1
            progress = True
        if not progress:
            return None
    return rec


# Extra inputs of the CSV sample (tests/test_csv.c uses the same ones): 1 P-core and
# 2 E-cores, made-up task types, and deadlines that are met, met exactly, missed or absent.
N_PERF = 1
TYPE = [i % 3 for i in range(V)]
LFT = [10, 40, 30, 26, 40, 40, None, 60, 68, 80]
HEADERS = {
    "runs": "run_id,dag_id,policy,variant,seed,sigma,n_p,n_e,v,e,rc,makespan,energy_dynamic,energy_idle,"
            "cross_core_edges,transfer_volume,task_deadline_miss,dag_deadline_miss,sched_time_us",
    "tasks": "run_id,task,type,core,ready,dispatch,data_ready,start,finish,planned_start,planned_finish,"
             "lft,miss,est,energy",
    "cores": "run_id,core,kind,n_tasks,busy,wait,idle,energy_dynamic,energy_idle",
    "transfers": "run_id,src,dst,src_core,dst_core,bytes,start,arrive",
}


def csv_rows(run_id, policy, variant, rec, plan=None):
    """Rows of one run; rec None = failed run (deadlock, rc -3), runs row only.
    Test-double energy = computing time. sched_time_us is wall clock: left empty."""
    t = lambda x: "" if x is None else f"{x:.3f}"
    head = [run_id, "heft10", policy, variant, 1, 0, N_PERF, P - N_PERF, V, len(E)]
    if rec is None:
        return {"runs": [head + [-3] + [""] * 8], "tasks": [], "cores": [], "transfers": []}
    ms = max(r["finish"] for r in rec.values())
    miss = [None if LFT[i] is None else int(rec[i]["finish"] > LFT[i]) for i in range(V)]
    out = {"tasks": [], "cores": [], "transfers": []}
    for i in range(V):
        r = rec[i]
        ps, pf = plan[i] if plan else (None, None)
        out["tasks"].append([run_id, i, TYPE[i], r["core"]]
                            + [t(r[k]) for k in ("ready", "dispatch", "data_ready", "start", "finish")]
                            + [t(ps), t(pf), t(LFT[i]), "" if miss[i] is None else miss[i],
                               t(W[i][r["core"]]), f"{r['finish'] - r['start']:.9g}"])
    for p in range(P):
        mine = sorted((r for r in rec.values() if r["core"] == p), key=lambda r: r["dispatch"])
        busy = sum(r["finish"] - r["start"] for r in mine)
        wait = sum(r["start"] - r["dispatch"] for r in mine)
        idle, last = 0, 0
        for r in mine:
            idle += r["dispatch"] - last
            last = r["finish"]
        idle += ms - last
        out["cores"].append([run_id, p, "P" if p < N_PERF else "E", len(mine), t(busy), t(wait), t(idle),
                             f"{busy:.9g}", ""])
    cross = [(i, j) for (i, j) in E if rec[i]["core"] != rec[j]["core"]]
    for (i, j), c in sorted(E.items()):
        f = rec[i]["finish"]
        out["transfers"].append([run_id, i, j, rec[i]["core"], rec[j]["core"], c, t(f),
                                 t(f + c if (i, j) in cross else f)])
    out["runs"] = [head + [0, t(ms), f"{sum(r['finish'] - r['start'] for r in rec.values()):.9g}", "",
                           len(cross), sum(E[x] for x in cross), sum(m or 0 for m in miss),
                           int(any(miss[i] for i in range(V) if not succ[i])), ""]]
    return out


def write_csv(out, runs):
    os.makedirs(os.path.join(out, "csv"), exist_ok=True)
    for name, header in HEADERS.items():
        with open(os.path.join(out, "csv", name + ".csv"), "w", newline="") as f:
            f.write(header + "\n")
            for rows in runs:
                f.writelines(",".join(map(str, row)) + "\n" for row in rows[name])


def heft_table(ast, aft, core):
    """Text of heft_example.txt; the test reads only the n<i> rows."""
    num = lambda x: f"{x:.3f}".rstrip("0").rstrip(".")
    row = lambda i: " ".join(f"{w:2d}" for w in W[i])
    order = sorted(range(V), key=lambda i: (-prio[i], i))
    edges = [f"{i+1}>{j+1}:{c}" for (i, j), c in sorted(E.items())]
    lines = ["# HEFT paper example (Topcuoglu 2002): 10 tasks, 3 processors, sigma = 0.",
             "# Generated by gen_heft_examples.py; do not edit by hand (makespan must be 80).",
             "# Columns: task(1-based)  processor(1-based)  AST  AFT   (HEFT, insertion-based)",
             "# Priority order by rank_u (ties -> smaller id): " + " ".join(f"n{i+1}" for i in order),
             "# rank_u: " + " ".join(num(prio[i]) for i in range(V)),
             "#", "# w(task,proc) rows n1..n10:"]
    lines += ["#  " + " | ".join(row(i) for i in range(a, a + 5)) for a in (0, 5)]
    lines += ["# c(i->j): " + " ".join(edges[:8]), "#          " + " ".join(edges[8:])]
    lines += [f"{f'n{i+1}':<3} P{core[i]+1}  {ast[i]:>2}  {aft[i]:>2}" for i in range(V)]
    return "\n".join(lines + [f"makespan {max(aft.values())}"]) + "\n"


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    ast, aft, core = heft()
    assert max(aft.values()) == 80, "HEFT makespan must be 80"
    with open(os.path.join(out, "heft_example.txt"), "w") as f:
        f.write(heft_table(ast, aft, core))
    print("HEFT table:", ", ".join(f"n{i+1}:P{core[i]+1}[{ast[i]},{aft[i]}]" for i in range(V)))
    recs = {}
    for name, wait in (("eft_example.log", False), ("eft_wait_example.log", True)):
        log, ms, recs[wait] = dynamic_eft(wait)
        with open(os.path.join(out, name), "w") as f:
            f.write("\n".join(log) + "\n")
        print(f"{name}: makespan {ms}")
    order = [sorted((i for i in range(V) if core[i] == p), key=lambda i: ast[i]) for p in range(P)]
    table = run_table(order)
    assert all((table[i]["start"], table[i]["finish"]) == (ast[i], aft[i]) for i in range(V))
    bad = run_table(order[:2] + [[2, 0, 4, 6]])  # n3 listed before its predecessor n1
    assert bad is None
    plan = [(ast[i], aft[i]) for i in range(V)]
    write_csv(out, [csv_rows("heft-eft", "dynamic-eft", "", recs[False]),
                    csv_rows("heft-eft-wait", "dynamic-eft-wait", "", recs[True]),
                    csv_rows("heft-static", "static-heft", "", table, plan),
                    csv_rows("heft-bad-order", "static-heft", "bad-order", bad)])

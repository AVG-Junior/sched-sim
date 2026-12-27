#!/usr/bin/env python3
"""Independent reference for the HEFT paper example (shares no code with the engine).

Usage: gen_heft_examples.py [outdir]
  - recomputes the HEFT table (insertion-based), checks makespan == 80 and writes
    it to heft_example.txt (1-based ids, as in the paper)
  - computes PEFT on the same DAG and writes peft_example.txt
  - simulates dynamic EFT (rank_u priority, ties -> smaller id) and writes, in
    the engine's event-log format (0-based ids):
      eft_example.log       idle cores only
      eft_wait_example.log  may wait for a busy core whose EFT is strictly smaller (G6)
  - the same two for dynamic PEFT (rank_oct priority, smallest EFT + OCT):
      peft_dynamic_example.log, peft_dynamic_wait_example.log
  - runs the HEFT table with biased times, where no task may start before its
    planned start, and writes not_before_example.txt
  - simulates the weighted-cost policy (docs/cost_model.md), waiting allowed:
      weighted_example.log      beta, gamma, delta > 0
      weighted_ema_example.log  the same kind of run with bias and EMA
  - writes csv/{runs,tasks,cores,transfers}.csv for the two EFT runs, the HEFT and
    PEFT tables executed eagerly, one failing run and the weighted EMA run (docs/csv_format.md);
    also the sample data for the GUI and the analysis scripts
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


def insertion_plan(priority, oct_cost=None):
    slots = [[] for _ in range(P)]
    aft, ast, core = {}, {}, {}
    while len(aft) < V:
        i = min((i for i in range(V) if i not in aft and all(j in aft for j in pred[i])),
                key=lambda i: (-priority[i], i))
        best = None
        for p in range(P):
            dat = max([aft[q] + (E[(q, i)] if core[q] != p else 0) for q in pred[i]], default=0)
            t = dat
            for (s, f) in sorted(slots[p]):
                if t + W[i][p] <= s:
                    break
                t = max(t, f)
            finish = t + W[i][p]
            score = finish + (oct_cost[i][p] if oct_cost is not None else 0)
            if best is None or score < best[0]:
                best = (score, finish, t, p)
        _, eft, t, p = best
        slots[p].append((t, eft)); ast[i], aft[i], core[i] = t, eft, p
    return ast, aft, core


def oct_table():
    # The fixture's task ids are topological, and all cross-core links cost E[i, j].
    oct_cost = [[0] * P for _ in range(V)]
    for i in reversed(range(V)):
        for p in range(P):
            oct_cost[i][p] = max((min(oct_cost[j][q] + W[j][q] + (E[i, j] if q != p else 0)
                                      for q in range(P)) for j in succ[i]), default=0)
    return oct_cost


def peft():
    oct_cost = oct_table()
    return insertion_plan([sum(row) for row in oct_cost], oct_cost)


def dynamic_eft(wait=False, prio=prio, extra=None):
    """Event-driven; one decision after all events of a timestamp (G4). The core with
    the smallest EFT, plus extra[task][core] if given (dynamic PEFT: the OCT).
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
                eft = max(now, free_at[p], dat) + W[i][p] + (extra[i][p] if extra else 0)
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


def run_table(order, bias=None, not_before=None):
    """Runs per-core task lists as early as possible: a task is dispatched once it
    is ready, its core is free and it is next on that core, and not before
    not_before[task]. None = deadlock."""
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
            disp = max(ready, free[p], not_before[i] if not_before else 0)
            start = max(disp, dat)
            rec[i] = dict(core=p, ready=ready, dispatch=disp, data_ready=dat, start=start,
                          finish=start + W[i][p] * (bias[TYPE[i]][p] if bias else 1))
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
# Weighted runs only: energy = POWER[core] * duration (heft_power in tests/heft_fixture.c).
POWER = [3, 1, 1]
# Binary fractions, so every time is exact. BIAS[type][core].
BIAS = [[1, 1.25, 1.25], [1.25, 1.25, 2], [2, 1, 0.5]]
# Runs in csv_idle_energy/ only: power of each core while it is not computing.
IDLE_POWER = [0.5, 0.25, 0.125]


def weighted(beta, gamma, delta, lam=0.0, bias=None):
    """Weighted cost, may wait for a busy core. Same event semantics as dynamic_eft.
    Asserts that no decision is a near tie, so rounding cannot change the result."""
    w_mean = sum(map(sum, W)) / (V * P)
    e_mean = sum(POWER[p] * W[i][p] for i in range(V) for p in range(P)) / (V * P)
    d_mean = sum(E.values()) / V
    kind = lambda p: p >= N_PERF     # EMA: all P-cores share a ratio, and all E-cores
    ratio = {(k, e): 1.0 for k in set(TYPE) for e in (False, True)}
    rec, running, log = {}, {}, []   # running: core -> (task, estimated finish)
    t_ready = {i: 0.0 for i in range(V) if not pred[i]}
    now = 0.0

    def option(i, p):
        dat = max([rec[q]["finish"] + (E[(q, i)] if rec[q]["core"] != p else 0) for q in pred[i]], default=0)
        est = W[i][p] * ratio[TYPE[i], kind(p)]
        eft = max(now, dat, running[p][1] if p in running else 0) + est
        moved = sum(E[(q, i)] for q in pred[i] if rec[q]["core"] != p)
        late = 0 if LFT[i] is None else max(0, eft - LFT[i])
        cost = ((eft - now) / w_mean + beta * POWER[p] * est / e_mean + gamma * moved / d_mean
                + delta * late / w_mean)
        return cost, p, dat, est

    while True:
        for i in sorted((i for i in t_ready if i not in rec), key=lambda i: (-prio[i], i)):
            if len(running) == P:
                break
            opts = sorted(option(i, p) for p in range(P))
            assert opts[1][0] - opts[0][0] > 1e-6, "near tie: choose other parameters"
            _, p, dat, est = opts[0]
            if p in running:
                continue
            b = bias[TYPE[i]][p] if bias else 1
            start = max(now, dat)
            dur = W[i][p] * b
            rec[i] = dict(core=p, ready=t_ready[i], dispatch=now, data_ready=dat, start=start,
                          finish=start + dur, est_ema=est, bias=b, energy=POWER[p] * dur)
            running[p] = (i, start + est)
            log.append(f"t={now:.3f} DISPATCH task={i} core={p} start={start:.3f} finish={start + dur:.3f}")
        if not running:
            break
        now = min(rec[i]["finish"] for i, _ in running.values())
        for i, p in sorted((i, p) for p, (i, _) in running.items() if rec[i]["finish"] == now):
            del running[p]
            log.append(f"t={now:.3f} FINISH task={i} core={p}")
            observed = (rec[i]["finish"] - rec[i]["start"]) / W[i][p]
            ratio[TYPE[i], kind(p)] = (1 - lam) * ratio[TYPE[i], kind(p)] + lam * observed
            for j in succ[i]:
                if all(q in rec and rec[q]["finish"] <= now for q in pred[j]):
                    t_ready.setdefault(j, now)
    assert len(rec) == V
    return log, max(r["finish"] for r in rec.values()), rec


HEADERS = {
    "runs": "run_id,dag_id,policy,variant,seed,sigma,n_p,n_e,v,e,rc,makespan,energy_dynamic,energy_idle,"
            "cross_core_edges,transfer_volume,task_deadline_miss,dag_deadline_miss,sched_time_us",
    "tasks": "run_id,task,type,core,ready,dispatch,data_ready,start,finish,planned_start,planned_finish,"
             "lft,miss,est,energy,est_ema,bias",
    "cores": "run_id,core,kind,n_tasks,busy,wait,idle,energy_dynamic,energy_idle",
    "transfers": "run_id,src,dst,src_core,dst_core,bytes,start,arrive",
}


def csv_rows(run_id, policy, variant, rec, plan=None, idle_power=None):
    """Rows of one run; rec None = failed run (deadlock, rc -3), runs row only.
    Test-double energy = computing time unless rec says otherwise. sched_time_us is wall clock: left empty.
    energy_idle is empty without idle_power."""
    t = lambda x: "" if x is None else f"{x:.3f}"
    head = [run_id, "heft10", policy, variant, 1, 0, N_PERF, P - N_PERF, V, len(E)]
    if rec is None:
        return {"runs": [head + [-3] + [""] * 8], "tasks": [], "cores": [], "transfers": []}
    ms = max(r["finish"] for r in rec.values())
    joule = lambda r: r.get("energy", r["finish"] - r["start"])
    miss = [None if LFT[i] is None else int(rec[i]["finish"] > LFT[i] + 1e-9 * ms) for i in range(V)]
    out = {"tasks": [], "cores": [], "transfers": []}
    idle_joule = []
    for i in range(V):
        r = rec[i]
        ps, pf = plan[i] if plan else (None, None)
        out["tasks"].append([run_id, i, TYPE[i], r["core"]]
                            + [t(r[k]) for k in ("ready", "dispatch", "data_ready", "start", "finish")]
                            + [t(ps), t(pf), t(LFT[i]), "" if miss[i] is None else miss[i],
                               t(W[i][r["core"]]), f"{joule(r):.9g}",
                               t(r.get("est_ema", W[i][r["core"]])), f"{r.get('bias', 1):.9g}"])
    for p in range(P):
        mine = sorted((r for r in rec.values() if r["core"] == p), key=lambda r: r["dispatch"])
        busy = sum(r["finish"] - r["start"] for r in mine)
        wait = sum(r["start"] - r["dispatch"] for r in mine)
        idle, last = 0, 0
        for r in mine:
            idle += r["dispatch"] - last
            last = r["finish"]
        idle += ms - last
        if idle_power:
            idle_joule.append(idle_power[p] * (wait + idle))
        out["cores"].append([run_id, p, "P" if p < N_PERF else "E", len(mine), t(busy), t(wait), t(idle),
                             f"{sum(map(joule, mine)):.9g}", f"{idle_joule[p]:.9g}" if idle_power else ""])
    cross = [(i, j) for (i, j) in E if rec[i]["core"] != rec[j]["core"]]
    for (i, j), c in sorted(E.items()):
        f = rec[i]["finish"]
        out["transfers"].append([run_id, i, j, rec[i]["core"], rec[j]["core"], c, t(f),
                                 t(f + c if (i, j) in cross else f)])
    out["runs"] = [head + [0, t(ms), f"{sum(map(joule, rec.values())):.9g}",
                           f"{sum(idle_joule):.9g}" if idle_power else "",
                           len(cross), sum(E[x] for x in cross), sum(m or 0 for m in miss),
                           int(any(miss[i] for i in range(V) if not succ[i])), ""]]
    return out


def write_csv(out, runs, folder="csv", names=tuple(HEADERS)):
    os.makedirs(os.path.join(out, folder), exist_ok=True)
    for name in names:
        with open(os.path.join(out, folder, name + ".csv"), "w", newline="") as f:
            f.write(HEADERS[name] + "\n")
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
    ast, aft, core = insertion_plan(prio)
    assert max(aft.values()) == 80, "HEFT makespan must be 80"
    with open(os.path.join(out, "heft_example.txt"), "w") as f:
        f.write(heft_table(ast, aft, core))
    print("HEFT table:", ", ".join(f"n{i+1}:P{core[i]+1}[{ast[i]},{aft[i]}]" for i in range(V)))
    ps, pf, pc = peft()
    assert max(pf.values()) == 85, "PEFT makespan must be 85 on this DAG"
    with open(os.path.join(out, "peft_example.txt"), "w", newline="") as f:
        f.write("# Insertion-based PEFT on the HEFT paper DAG, sigma = 0.\n")
        f.write("# Columns: task(1-based)  processor(1-based)  AST  AFT\n")
        for i in range(V):
            f.write(f"n{i+1}  P{pc[i]+1}  {ps[i]}  {pf[i]}\n")
        f.write(f"makespan {max(pf.values())}\n")
    print("PEFT table:", ", ".join(f"n{i+1}:P{pc[i]+1}[{ps[i]},{pf[i]}]" for i in range(V)))
    recs = {}
    for name, wait in (("eft_example.log", False), ("eft_wait_example.log", True)):
        log, ms, recs[wait] = dynamic_eft(wait)
        with open(os.path.join(out, name), "w") as f:
            f.write("\n".join(log) + "\n")
        print(f"{name}: makespan {ms}")
    oct_cost = oct_table()
    for name, wait in (("peft_dynamic_example.log", False), ("peft_dynamic_wait_example.log", True)):
        log, ms, _ = dynamic_eft(wait, {i: sum(oct_cost[i]) for i in range(V)}, oct_cost)
        with open(os.path.join(out, name), "w") as f:
            f.write("\n".join(log) + "\n")
        print(f"{name}: makespan {ms}")
    wlog, wms, _ = weighted(0.5, 2, 1)
    elog, ems, erec = weighted(1.5, 1.5, 2, 0.25, BIAS)
    assert elog != weighted(1.5, 1.5, 2, 0.0, BIAS)[0], "the example must depend on EMA"
    for name, log, ms in (("weighted_example.log", wlog, wms), ("weighted_ema_example.log", elog, ems)):
        with open(os.path.join(out, name), "w") as f:
            f.write("\n".join(log) + "\n")
        print(f"{name}: makespan {ms}")
    order = [sorted((i for i in range(V) if core[i] == p), key=lambda i: ast[i]) for p in range(P)]
    table = run_table(order)
    assert all((table[i]["start"], table[i]["finish"]) == (ast[i], aft[i]) for i in range(V))
    # Real times differ from the plan: some tasks are held until their planned start,
    # others are late anyway. Without the limit the result must be another one.
    held = run_table(order, BIAS, ast)
    eager = run_table(order, BIAS)
    assert all(held[i]["start"] >= ast[i] for i in range(V))
    assert any(held[i]["start"] == ast[i] > eager[i]["start"] for i in range(V))
    assert any(held[i]["start"] > held[i]["dispatch"] for i in range(V))
    with open(os.path.join(out, "not_before_example.txt"), "w") as f:
        f.write("# HEFT table with BIAS, no start before the planned start (AST in heft_example.txt).\n"
                "# Columns: task(0-based)  core  dispatch  start  finish\n")
        for i in range(V):
            r = held[i]
            f.write(f"{i} {r['core']} {r['dispatch']:.3f} {r['start']:.3f} {r['finish']:.3f}\n")
    print(f"not_before_example.txt: makespan {max(r['finish'] for r in held.values())}"
          f" (eager {max(r['finish'] for r in eager.values())})")
    bad = run_table(order[:2] + [[2, 0, 4, 6]])  # n3 listed before its predecessor n1
    assert bad is None
    plan = [(ast[i], aft[i]) for i in range(V)]
    peft_order = [sorted((i for i in range(V) if pc[i] == p), key=lambda i: ps[i]) for p in range(P)]
    peft_table = run_table(peft_order)
    assert all((peft_table[i]["start"], peft_table[i]["finish"]) == (ps[i], pf[i]) for i in range(V))
    write_csv(out, [csv_rows("heft-eft", "dynamic-eft", "", recs[False]),
                    csv_rows("heft-eft-wait", "dynamic-eft-wait", "", recs[True]),
                    csv_rows("heft-static", "static-heft", "", table, plan),
                    csv_rows("peft-static", "static-peft", "", peft_table, [(ps[i], pf[i]) for i in range(V)]),
                    csv_rows("heft-bad-order", "static-heft", "bad-order", bad),
                    csv_rows("heft-weighted-ema", "weighted", "wait-ema", erec)])
    # The same schedules as above; an idle power fills energy_idle and changes nothing else.
    write_csv(out, [csv_rows("heft-eft", "dynamic-eft", "", recs[False], idle_power=IDLE_POWER),
                    csv_rows("heft-static", "static-heft", "", table, plan, IDLE_POWER),
                    csv_rows("heft-bad-order", "static-heft", "bad-order", bad),
                    csv_rows("heft-weighted-ema", "weighted", "wait-ema", erec, idle_power=IDLE_POWER)],
              "csv_idle_energy", ("runs", "cores"))

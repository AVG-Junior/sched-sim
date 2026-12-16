#!/usr/bin/env python3
"""Independent reference for the HEFT paper example (shares no code with the engine).

Usage: gen_heft_examples.py [outdir]
  - recomputes the HEFT table (insertion-based) and checks makespan == 80
  - simulates dynamic EFT (rank_u priority, ties -> smaller id) and writes, in
    the engine's event-log format (0-based ids):
      eft_example.log       idle cores only
      eft_wait_example.log  may wait for a busy core whose EFT is strictly smaller (G6)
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
    """Event-driven; one decision after all events of a timestamp (G4)."""
    now, free_at = 0.0, [0.0] * P
    busy = [False] * P
    remaining = {i: len(pred[i]) for i in range(V)}
    aft, core = {}, {}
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
                    heapq.heappush(ready, (-prio[j], j))
        decide()
    return log, max(aft.values())


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    ast, aft, core = heft()
    assert max(aft.values()) == 80, "HEFT makespan must be 80"
    print("HEFT table:", ", ".join(f"n{i+1}:P{core[i]+1}[{ast[i]},{aft[i]}]" for i in range(V)))
    for name, wait in (("eft_example.log", False), ("eft_wait_example.log", True)):
        log, ms = dynamic_eft(wait)
        with open(os.path.join(out, name), "w") as f:
            f.write("\n".join(log) + "\n")
        print(f"{name}: makespan {ms}")

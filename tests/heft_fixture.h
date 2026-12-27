/*
 * heft_fixture.h — HEFT paper example (Topcuoglu 2002: 10 tasks, 3 processors)
 * shared by test_heft_example and det_dump. Written out by hand until A's
 * reader lands; the .c file also defines B's functions as test doubles:
 * time = w[task][core], communication = edge bytes between different cores.
 */
#ifndef SCHED_HEFT_FIXTURE_H
#define SCHED_HEFT_FIXTURE_H

#include "scheduler.h"

enum { HEFT_NT = 10, HEFT_NC = 3 };

extern const double heft_w[HEFT_NT][HEFT_NC];

/* energy() = heft_power[core] * duration; all 1 unless a test changes it. */
extern double heft_power[HEFT_NC];

/* Made-up task types (i % 3) and deadlines, as TYPE and LFT in gen_heft_examples.py;
 * heft_make_dag() leaves both out. */
extern int heft_type[HEFT_NT];
extern double heft_lft[HEFT_NT];

/* BIAS there: [type * HEFT_NC + core]. */
enum { HEFT_NTYPES = 3 };
extern const double heft_bias[HEFT_NTYPES * HEFT_NC];

/* The example DAG (0-based: n1 = 0 ... n10 = 9); rank_u is NULL unless with_rank. */
Dag heft_make_dag(int with_rank);

/* HEFT's schedule as per-core sequences (P1: n2,n8  P2: n4,n6,n9,n10  P3: n1,n3,n5,n7). */
StaticSchedule heft_make_table(void);

#endif /* SCHED_HEFT_FIXTURE_H */

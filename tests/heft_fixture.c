/* heft_fixture.c — see heft_fixture.h. */
#include "heft_fixture.h"

#include <math.h>

/* ---- B test doubles ---- */
const double heft_w[HEFT_NT][HEFT_NC] = {{14, 16, 9},  {13, 19, 18}, {11, 13, 19}, {13, 8, 17},
                                         {12, 13, 10}, {13, 16, 9},  {7, 15, 11},  {5, 11, 14},
                                         {18, 12, 20}, {21, 7, 16}};

double heft_power[HEFT_NC] = {1, 1, 1};
int heft_type[HEFT_NT] = {0, 1, 2, 0, 1, 2, 0, 1, 2, 0};
double heft_lft[HEFT_NT] = {10, 40, 30, 26, 40, 40, (double)INFINITY, 60, 68, 80};
const double heft_bias[HEFT_NTYPES * HEFT_NC] = {1, 1.25, 1.25, 1.25, 1.25, 2, 2, 1, 0.5};

double est_time(int task, int core)
{
    return heft_w[task][core];
}
double actual_time(int task, int core)
{
    return heft_w[task][core];
}
double energy(int task, int core, double dur)
{
    (void)task;
    return heft_power[core] * dur;
}
double comm_time(int src_core, int dst_core, double bytes)
{
    return src_core == dst_core ? 0.0 : bytes;
}
double cost(const SimState *s, int task, int core)
{
    return sim_eft(s, task, core);
}
void ema_update(int task, int core, double actual)
{
    (void)task;
    (void)core;
    (void)actual;
}

/* ---- DAG (0-based task ids: n1 = 0 ... n10 = 9) ---- */
static int succ_off[HEFT_NT + 1] = {0, 5, 7, 8, 10, 11, 12, 13, 14, 15, 15};
static int succ[15] = {1, 2, 3, 4, 5, 7, 8, 6, 7, 8, 8, 7, 9, 9, 9};
static int pred_off[HEFT_NT + 1] = {0, 0, 1, 2, 3, 4, 5, 6, 9, 12, 15};
static int pred[15] = {0, 0, 0, 0, 0, 2, 1, 3, 5, 1, 3, 4, 6, 7, 8};
static double edge_data[15] = {18, 12, 9, 11, 14, 19, 16, 23, 27, 23, 13, 15, 17, 11, 13};
static double rank_u[HEFT_NT] = {108.0,
                                 77.0,
                                 80.0,
                                 80.0,
                                 69.0,
                                 63.333333333333336,
                                 42.666666666666664,
                                 35.666666666666664,
                                 44.333333333333336,
                                 14.666666666666666};

Dag heft_make_dag(int with_rank)
{
    Dag d = {HEFT_NT, 15,        succ_off, succ, pred_off,
             pred,    edge_data, NULL,     NULL, with_rank ? rank_u : NULL};
    return d;
}

/* HEFT schedule as per-core sequences (P1: n2,n8  P2: n4,n6,n9,n10  P3: n1,n3,n5,n7). */
static int tbl_off[HEFT_NC + 1] = {0, 2, 6, 10};
static int tbl_seq[HEFT_NT] = {1, 7, 3, 5, 8, 9, 0, 2, 4, 6};

StaticSchedule heft_make_table(void)
{
    StaticSchedule t = {HEFT_NT, HEFT_NC, tbl_off, tbl_seq};
    return t;
}

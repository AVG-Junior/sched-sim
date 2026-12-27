/*
 * det_dump.c — prints event logs, results and traces of the HEFT example for every
 * policy, several seeds and sigmas, with exact (hex) floating-point output.
 * Built twice (-O0 and -O2) by tests/CMakeLists.txt; det_compare.cmake
 * requires the two outputs to be byte-identical. sched_time_us is wall-clock
 * and is not printed.
 */
#include "heft_fixture.h"
#include "sched_cost.h"
#include "sched_heft.h"
#include "sched_options.h"
#include "sched_policies.h"
#include "sched_trace.h"
#include "scheduler.h"

#include <stdint.h>
#include <stdio.h>

static int dump_trace(const RunTrace *tr)
{
    int bad = printf("volume=%a\n", tr->transfer_volume) < 0;
    for (int i = 0; i < tr->v; i++) {
        const TaskTrace *t = &tr->tasks[i];
        bad |= printf("task %d %d %a %a %a %a %a %a %a %a\n", i, t->core, t->ready, t->dispatch,
                      t->data_ready, t->start, t->finish, t->est, t->energy, t->est_ema) < 0;
    }
    for (int j = 0; j < tr->n_cores; j++) {
        const CoreTrace *c = &tr->cores[j];
        bad |= printf("core %d %d %a %a %a %a\n", j, c->n_tasks, c->busy, c->wait, c->idle,
                      c->energy) < 0;
    }
    for (int k = 0; k < tr->e; k++) {
        const TransferTrace *x = &tr->transfers[k];
        bad |= printf("edge %d %d %a %a\n", x->src, x->dst, x->start, x->arrive) < 0;
    }
    return bad;
}

static int dump(const char *name, const Config *cfg, const RunOptions *opts)
{
    Result r = {0, 0, 0, 0, 0};
    if (printf("== %s seed=%llu sigma=%a\n", name, (unsigned long long)cfg->seed, cfg->sigma) < 0) {
        return 1;
    }
    if (fflush(stdout) != 0) {
        return 1;
    }
    RunTrace tr;
    int rc = run_with(cfg, opts, &r, stdout, &tr);
    int bad = dump_trace(&tr);
    run_trace_free(&tr);
    if (printf("rc=%d makespan=%a energy=%a migrations=%d deadline_miss=%d\n", rc, r.makespan,
               r.energy, r.migrations, r.deadline_miss) < 0) {
        return 1;
    }
    return rc == SCHED_OK ? bad : 1;
}

int main(void)
{
    Dag d = heft_make_dag(1);
    StaticSchedule t = heft_make_table();
    Dag typed = d;
    typed.task_type = heft_type;
    typed.deadline = heft_lft;
    const CostParams cp = {1.5, 1.5, 2, 1, NULL};
    const Policy weighted = sched_policy_weighted(&cp);
    const RunOptions ema = {0.3, heft_bias, HEFT_NTYPES, NULL, NULL};
    PeftOct oct;
    StaticPlan plan;
    if (sched_peft_oct_build(&d, HEFT_NC, &oct) != SCHED_OK) {
        return 1;
    }
    if (sched_heft_build(&d, HEFT_NC, &plan) != SCHED_OK) {
        sched_peft_oct_free(&oct);
        return 1;
    }
    const Policy peft = sched_policy_peft(&oct, 0);
    const Policy peft_wait = sched_policy_peft(&oct, 1);
    RunOptions held = ema;
    held.not_before = plan.planned_start;
    enum { N_POLS = 5 };
    const Policy *pols[N_POLS] = {&sched_policy_rr, &sched_policy_eft, &sched_policy_eft_wait,
                                  &peft, &peft_wait};
    const uint64_t seeds[2] = {1, 7};
    const double sigmas[3] = {0.0, 0.3, 0.8};
    int bad = 0;
    for (int si = 0; si < 2; si++) {
        for (int gi = 0; gi < 3; gi++) {
            for (int k = 0; k < N_POLS; k++) {
                Config cfg = {&d, HEFT_NC, 0, seeds[si], sigmas[gi], pols[k], NULL};
                bad |= dump(pols[k]->name, &cfg, NULL);
            }
            Config tc = {&d, HEFT_NC, 0, seeds[si], sigmas[gi], NULL, &t};
            bad |= dump("static-table", &tc, NULL);
            tc.dag = &typed;
            bad |= dump("static-table-bias", &tc, &ema);
            bad |= dump("static-table-held", &tc, &held);
            Config wc = {&typed, HEFT_NC, 0, seeds[si], sigmas[gi], &weighted, NULL};
            bad |= dump("weighted", &wc, NULL);
            bad |= dump("weighted-ema", &wc, &ema);
        }
    }
    sched_static_free(&plan);
    sched_peft_oct_free(&oct);
    return bad;
}

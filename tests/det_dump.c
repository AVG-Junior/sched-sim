/*
 * det_dump.c — prints event logs and results of the HEFT example for every
 * policy, several seeds and sigmas, with exact (hex) floating-point output.
 * Built twice (-O0 and -O2) by tests/CMakeLists.txt; det_compare.cmake
 * requires the two outputs to be byte-identical. sched_time_us is wall-clock
 * and is not printed.
 */
#include "heft_fixture.h"
#include "sched_policies.h"
#include "scheduler.h"

#include <stdint.h>
#include <stdio.h>

static int dump(const char *name, const Config *cfg)
{
    Result r = {0, 0, 0, 0, 0};
    if (printf("== %s seed=%llu sigma=%a\n", name, (unsigned long long)cfg->seed, cfg->sigma) < 0) {
        return 1;
    }
    if (fflush(stdout) != 0) {
        return 1;
    }
    int rc = run(cfg, &r, stdout);
    if (printf("rc=%d makespan=%a energy=%a migrations=%d deadline_miss=%d\n", rc, r.makespan,
               r.energy, r.migrations, r.deadline_miss) < 0) {
        return 1;
    }
    return rc == SCHED_OK ? 0 : 1;
}

int main(void)
{
    Dag d = heft_make_dag(1);
    StaticSchedule t = heft_make_table();
    const Policy *pols[3] = {&sched_policy_rr, &sched_policy_eft, &sched_policy_eft_wait};
    const uint64_t seeds[2] = {1, 7};
    const double sigmas[3] = {0.0, 0.3, 0.8};
    int bad = 0;
    for (int si = 0; si < 2; si++) {
        for (int gi = 0; gi < 3; gi++) {
            for (int k = 0; k < 3; k++) {
                Config cfg = {&d, HEFT_NC, 0, seeds[si], sigmas[gi], pols[k], NULL};
                bad |= dump(pols[k]->name, &cfg);
            }
            Config tc = {&d, HEFT_NC, 0, seeds[si], sigmas[gi], NULL, &t};
            bad |= dump("static-table", &tc);
        }
    }
    return bad;
}

/* engine.c — event engine (module C). Skeleton: main loop not implemented yet. */
#include "scheduler.h"

int run(const Config *cfg, Result *out, FILE *event_log)
{
    (void)event_log;
    if (cfg == NULL || out == NULL || cfg->dag == NULL || cfg->policy == NULL) {
        return SCHED_ERR_ARG;
    }

    /* SCHED_MAIN_LOOP_BEGIN — no malloc/free allowed between these markers
     * (enforced by scripts/ci/check_no_malloc_in_loop.sh). */
    /* SCHED_MAIN_LOOP_END */

    return SCHED_ERR_UNIMPL;
}

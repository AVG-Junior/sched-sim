/* Smoke test: library links and run() rejects invalid arguments.
 * Deliberately avoids assert() so Release (NDEBUG) builds still check. */
#include "scheduler.h"

#include <stdio.h>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

int main(void)
{
    Result out;
    Config cfg = {0};

    CHECK(run(NULL, &out, NULL) == SCHED_ERR_ARG);
    CHECK(run(&cfg, NULL, NULL) == SCHED_ERR_ARG);
    CHECK(run(&cfg, &out, NULL) == SCHED_ERR_ARG); /* dag/policy NULL */
    return 0;
}

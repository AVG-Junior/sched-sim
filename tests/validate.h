/*
 * validate.h — independent check of one finished run. It reads only the inputs, the
 * RunTrace and the Result, and derives everything again from the definitions in
 * scheduler.h, sched_trace.h and docs/cost_model.md.
 */
#ifndef VALIDATE_H
#define VALIDATE_H

#include "sched_options.h"
#include "sched_trace.h"
#include "scheduler.h"

/* Flags. NO_WAIT: the policy never leaves a core idle while a task is ready
 * (round-robin, EFT, weighted with wait = 0); quadratic in the task count. */
enum { VALIDATE_NO_WAIT = 1 };

/* Returns the number of violated rules and prints the first few to stderr.
 * Uses est_time(), comm_time() and energy() of the test and the engine's noise
 * table (checked on its own in test_noise.c). */
int validate_run(const Config *cfg, const RunOptions *opts, const Result *r, const RunTrace *tr,
                 int flags);

#endif /* VALIDATE_H */

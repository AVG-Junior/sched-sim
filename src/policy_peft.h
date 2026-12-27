/* policy_peft.h — recognition and check of the dynamic PEFT policies (internal to C). */
#ifndef SCHED_POLICY_PEFT_H
#define SCHED_POLICY_PEFT_H

#include "scheduler.h"

/* 1 if `p` still uses a callback of sched_policy_peft(); its ctx is then the PeftOct. */
int sched_is_peft(const Policy *p);

/* SCHED_OK, or SCHED_ERR_ARG if the PeftOct `ctx` is NULL, has another size than
 * v tasks and n_cores cores, or holds a value that is negative or not finite. */
int sched_peft_check(const void *ctx, int v, int n_cores);

#endif /* SCHED_POLICY_PEFT_H */

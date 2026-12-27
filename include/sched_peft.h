/* sched_peft.h — PEFT's shared Optimistic Cost Table (module D). */
#ifndef SCHED_PEFT_H
#define SCHED_PEFT_H

#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int v, n_cores;
    const double *cost; /* [v * n_cores], cost[(size_t)task * n_cores + core], microseconds */
    const double *rank; /* [v], row means (rank_oct), rounded to 42 significant binary bits */
} PeftOct;

/* After configuring the workload's est_time()/comm_time(), build once before
 * run() and keep the table alive while policy callbacks use it. Use physical
 * core ids (P then E) and n_cores = n_p + n_e. Reads the DAG's successor CSR;
 * rank_u is optional. Costs use base estimates and the mean distinct-core
 * communication cost. Exit rows are zero.
 *
 * Pass a fresh or freed output. Returns SCHED_OK or SCHED_ERR_* and leaves
 * *out empty on failure. The result owns its arrays independently of the DAG. */
int sched_peft_oct_build(const Dag *dag, int n_cores, PeftOct *out);

/* Release the arrays and zero the table. NULL and empty tables are safe. */
void sched_peft_oct_free(PeftOct *oct);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_PEFT_H */

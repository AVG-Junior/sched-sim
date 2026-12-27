#include "heft_fixture.h"
#include "workload.h"

int workload_load(const char *path, int n_p, int n_e, WorkloadParams params, Dag *dag, int *cores)
{
    (void)params;
    if (path != NULL || n_p > HEFT_NC || n_e >= 0) {
        (void)fprintf(stderr, "The paper workload uses three physical core columns\n");
        return -1;
    }
    *dag = heft_make_dag(1);
    dag->task_type = heft_type;
    dag->deadline = heft_lft;
    *cores = HEFT_NC;
    return 0;
}

void workload_free(void)
{
}

#include "heft_fixture.h"
#include "workload.h"

int workload_load(const char *path, Dag *dag, int *cores)
{
    if (path != NULL) {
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

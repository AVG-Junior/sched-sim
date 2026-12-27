#ifndef DAG_IO_H
#define DAG_IO_H

#include "dag.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Load a DAG from a .dag text file.
 * Validates header fields, task definitions, edge bounds, no self-loops/duplicates,
 * and runs Kahn's topological sort to reject cyclic graphs.
 * Returns NULL on failure and stores the error code in out_status (if non-NULL).
 */
DAG *dag_load_file(const char *path, DAGStatus *out_status);

/**
 * Save a DAG to a .dag text file in deterministic format (version 1.0).
 */
DAGStatus dag_save_file(const DAG *dag, const char *path);

#ifdef __cplusplus
}
#endif

#endif /* DAG_IO_H */

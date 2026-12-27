/*
 * sched_csv.h — writes runs into four CSV files (module C) for D's analysis and
 * the GUI. Columns, units and conventions: docs/csv_format.md.
 *
 * The caller opens and closes the files, writes the headers once, then appends
 * any number of runs; rows are joined by run_id. An empty field means "no
 * data". Numbers use the C locale's decimal point, so do not call setlocale()
 * with a locale that prints a comma.
 */
#ifndef SCHED_CSV_H
#define SCHED_CSV_H

#include "sched_trace.h"
#include "scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Open for writing or appending. A NULL member skips that file. */
typedef struct {
    FILE *runs, *tasks, *cores, *transfers;
} CsvFiles;

/* Labels. Allowed characters: A-Z a-z 0-9 _ . - (so no quoting is needed). */
typedef struct {
    const char *run_id; /* required, unique per run */
    const char *dag_id; /* required */
    /* NULL = the policy's own name. Name static tables here ("static-heft",
     * "static-peft"), otherwise all of them appear as "static-table". */
    const char *policy;
    const char *variant; /* optional: tells parameter settings apart */
    /* Optional planned times of a static schedule, [v] by task id. */
    const double *planned_start, *planned_finish;
} CsvRunInfo;

/* Both return SCHED_OK, SCHED_ERR_ARG or SCHED_ERR_IO. Files are flushed, so a
 * full disk is reported by the call that hit it. */
int csv_write_headers(const CsvFiles *files);

/* `rc` is what run_traced() returned for `cfg`. If it is not SCHED_OK, only a
 * runs row with empty metrics is written and res/trace may be NULL. Arguments
 * are checked before anything is written: SCHED_ERR_ARG leaves no partial rows. */
int csv_write_run(const CsvFiles *files, const CsvRunInfo *info, const Config *cfg, int rc,
                  const Result *res, const RunTrace *trace);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_CSV_H */

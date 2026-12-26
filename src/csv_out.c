/* csv_out.c — see sched_csv.h and docs/csv_format.md. */
#include "sched_csv.h"
#include "sched_policies.h"

#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

/* ---------- cells: the first failure sticks in Row.ok ---------- */

typedef struct {
    FILE *f;
    int first, ok;
} Row;

static void put(Row *r, int printed)
{
    if (printed < 0) {
        r->ok = 0;
    }
}

static void sep(Row *r)
{
    if (!r->first) {
        put(r, fputs(",", r->f));
    }
    r->first = 0;
}

static void cell_text(Row *r, const char *s) /* NULL = empty */
{
    sep(r);
    if (s != NULL) {
        put(r, fputs(s, r->f));
    }
}

static void cell_int(Row *r, int x)
{
    sep(r);
    put(r, fprintf(r->f, "%d", x));
}

static void cell_int_if(Row *r, int have, int x)
{
    if (have) {
        cell_int(r, x);
    } else {
        cell_text(r, NULL);
    }
}

static void cell_time(Row *r, double x) /* not finite = empty */
{
    sep(r);
    if (isfinite(x)) {
        put(r, fprintf(r->f, "%.3f", x));
    }
}

static void cell_num(Row *r, double x) /* not finite = empty */
{
    sep(r);
    if (isfinite(x)) {
        put(r, fprintf(r->f, "%.9g", x));
    }
}

static void end_row(Row *r)
{
    put(r, fputs("\n", r->f));
    r->first = 1;
}

/* ---------- rows ---------- */

static const char *policy_name(const CsvRunInfo *info, const Config *cfg)
{
    if (info->policy != NULL) {
        return info->policy;
    }
    if (cfg->table != NULL) {
        return sched_policy_table.name;
    }
    return cfg->policy != NULL ? cfg->policy->name : NULL;
}

static void write_run_row(Row *r, const CsvRunInfo *info, const Config *cfg, int rc,
                          const Result *res, const RunTrace *tr)
{
    const int ok = rc == SCHED_OK;
    const double none = (double)NAN;
    cell_text(r, info->run_id);
    cell_text(r, info->dag_id);
    cell_text(r, policy_name(info, cfg));
    cell_text(r, info->variant);
    sep(r);
    put(r, fprintf(r->f, "%" PRIu64, cfg->seed));
    cell_num(r, cfg->sigma);
    cell_int(r, cfg->n_p);
    cell_int(r, cfg->n_e);
    cell_int_if(r, cfg->dag != NULL, cfg->dag != NULL ? cfg->dag->v : 0);
    cell_int_if(r, cfg->dag != NULL, cfg->dag != NULL ? cfg->dag->e : 0);
    cell_int(r, rc);
    cell_time(r, ok ? res->makespan : none);
    cell_num(r, ok ? res->energy : none);
    cell_num(r, none); /* energy_idle: waits for B's idle power (B5) */
    cell_int_if(r, ok, ok ? res->migrations : 0);
    cell_num(r, ok ? tr->transfer_volume : none);
    cell_int_if(r, ok && tr->task_miss >= 0, ok ? tr->task_miss : 0);
    cell_int_if(r, ok && tr->dag_miss >= 0, ok ? tr->dag_miss : 0);
    cell_time(r, ok ? res->sched_time_us : none);
    end_row(r);
}

static void write_task_rows(Row *r, const CsvRunInfo *info, const Config *cfg, const RunTrace *tr)
{
    const int *type = cfg->dag->task_type;
    for (int i = 0; i < tr->v; i++) {
        const TaskTrace *t = &tr->tasks[i];
        cell_text(r, info->run_id);
        cell_int(r, i);
        cell_int_if(r, type != NULL, type != NULL ? type[i] : 0);
        cell_int(r, t->core);
        cell_time(r, t->ready);
        cell_time(r, t->dispatch);
        cell_time(r, t->data_ready);
        cell_time(r, t->start);
        cell_time(r, t->finish);
        cell_time(r, info->planned_start != NULL ? info->planned_start[i] : (double)NAN);
        cell_time(r, info->planned_finish != NULL ? info->planned_finish[i] : (double)NAN);
        cell_time(r, t->lft);
        cell_int_if(r, t->miss >= 0, t->miss);
        cell_time(r, t->est);
        cell_num(r, t->energy);
        cell_time(r, t->est_ema);
        cell_num(r, t->bias);
        end_row(r);
    }
}

static void write_core_rows(Row *r, const CsvRunInfo *info, const RunTrace *tr)
{
    for (int j = 0; j < tr->n_cores; j++) {
        const CoreTrace *c = &tr->cores[j];
        cell_text(r, info->run_id);
        cell_int(r, j);
        cell_text(r, c->is_perf ? "P" : "E");
        cell_int(r, c->n_tasks);
        cell_time(r, c->busy);
        cell_time(r, c->wait);
        cell_time(r, c->idle);
        cell_num(r, c->energy);
        cell_num(r, (double)NAN); /* energy_idle: B5 */
        end_row(r);
    }
}

static void write_transfer_rows(Row *r, const CsvRunInfo *info, const RunTrace *tr)
{
    for (int k = 0; k < tr->e; k++) {
        const TransferTrace *x = &tr->transfers[k];
        cell_text(r, info->run_id);
        cell_int(r, x->src);
        cell_int(r, x->dst);
        cell_int(r, x->src_core);
        cell_int(r, x->dst_core);
        cell_num(r, x->bytes);
        cell_time(r, x->start);
        cell_time(r, x->arrive);
        end_row(r);
    }
}

/* ---------- public API ---------- */

static int name_ok(const char *s)
{
    static const char allowed[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-";
    return s[0] != '\0' && s[strspn(s, allowed)] == '\0';
}

static int optional_name_ok(const char *s)
{
    return s == NULL || name_ok(s);
}

static int flush_ok(FILE *f)
{
    return f == NULL || (fflush(f) == 0 && ferror(f) == 0);
}

static int finish(const CsvFiles *files, int ok)
{
    ok = flush_ok(files->runs) && ok;
    ok = flush_ok(files->tasks) && ok;
    ok = flush_ok(files->cores) && ok;
    ok = flush_ok(files->transfers) && ok;
    return ok ? SCHED_OK : SCHED_ERR_IO;
}

int csv_write_headers(const CsvFiles *files)
{
    if (files == NULL) {
        return SCHED_ERR_ARG;
    }
    FILE *f[4] = {files->runs, files->tasks, files->cores, files->transfers};
    static const char *const header[4] = {
        ("run_id,dag_id,policy,variant,seed,sigma,n_p,n_e,v,e,rc,makespan,energy_dynamic,"
         "energy_idle,cross_core_edges,transfer_volume,task_deadline_miss,dag_deadline_miss,"
         "sched_time_us\n"),
        ("run_id,task,type,core,ready,dispatch,data_ready,start,finish,planned_start,"
         "planned_finish,lft,miss,est,energy,est_ema,bias\n"),
        "run_id,core,kind,n_tasks,busy,wait,idle,energy_dynamic,energy_idle\n",
        "run_id,src,dst,src_core,dst_core,bytes,start,arrive\n",
    };
    int ok = 1;
    for (int i = 0; i < 4; i++) {
        if (f[i] != NULL && fputs(header[i], f[i]) < 0) {
            ok = 0;
        }
    }
    return finish(files, ok);
}

int csv_write_run(const CsvFiles *files, const CsvRunInfo *info, const Config *cfg, int rc,
                  const Result *res, const RunTrace *trace)
{
    if (files == NULL || info == NULL || cfg == NULL || info->run_id == NULL ||
        info->dag_id == NULL || !name_ok(info->run_id) || !name_ok(info->dag_id) ||
        !optional_name_ok(policy_name(info, cfg)) || !optional_name_ok(info->variant)) {
        return SCHED_ERR_ARG;
    }
    if (rc == SCHED_OK &&
        (cfg->dag == NULL || res == NULL || trace == NULL || trace->tasks == NULL ||
         trace->v != cfg->dag->v || trace->e != cfg->dag->e)) {
        return SCHED_ERR_ARG;
    }
    int ok = 1;
    if (files->runs != NULL) {
        Row r = {files->runs, 1, 1};
        write_run_row(&r, info, cfg, rc, res, trace);
        ok = ok && r.ok;
    }
    if (rc == SCHED_OK && files->tasks != NULL) {
        Row r = {files->tasks, 1, 1};
        write_task_rows(&r, info, cfg, trace);
        ok = ok && r.ok;
    }
    if (rc == SCHED_OK && files->cores != NULL) {
        Row r = {files->cores, 1, 1};
        write_core_rows(&r, info, trace);
        ok = ok && r.ok;
    }
    if (rc == SCHED_OK && files->transfers != NULL) {
        Row r = {files->transfers, 1, 1};
        write_transfer_rows(&r, info, trace);
        ok = ok && r.ok;
    }
    return finish(files, ok);
}

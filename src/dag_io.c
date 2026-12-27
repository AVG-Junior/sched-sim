#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "dag_io.h"

#include "dag_algo.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Read one line of any length. Returns 1 for a line, 0 at end of file, -1 on a read or
 * allocation error, -2 if the line holds a NUL byte. NUL must be rejected: string
 * functions stop there, so the rest of the line, or the next one, would be lost silently.
 */
static int read_line_dyn(FILE *fp, char **buf, size_t *cap)
{
    size_t len = 0;
    bool has_nul = false;
    for (;;) {
        if (len + 1 >= *cap) {
            if (*cap > (SIZE_MAX / 2)) {
                return -1;
            }
            size_t new_cap = (*cap == 0) ? 256 : (*cap) * 2;
            char *grown = (char *)realloc(*buf, new_cap);
            if (grown == NULL) {
                return -1;
            }
            memset(grown + *cap, 0, new_cap - *cap); /* no uninitialized tail */
            *buf = grown;
            *cap = new_cap;
        }
        int ch = getc(fp);
        if (ch == EOF) {
            if (ferror(fp)) {
                return -1;
            }
            break;
        }
        (*buf)[len++] = (char)ch;
        if (ch == '\0') {
            has_nul = true;
        }
        if (ch == '\n') {
            break;
        }
    }
    (*buf)[len] = '\0';
    if (has_nul) {
        return -2;
    }
    return (len > 0) ? 1 : 0;
}

static char *trim_whitespace(char *s)
{
    while (*s != '\0' && isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static char *next_token(char **cursor)
{
    char *p = *cursor;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '\0') {
        *cursor = p;
        return NULL;
    }
    char *start = p;
    while (*p != '\0' && !isspace((unsigned char)*p)) {
        p++;
    }
    if (*p != '\0') {
        *p = '\0';
        p++;
    }
    *cursor = p;
    return start;
}

static bool parse_int_token(const char *tok, int *out)
{
    if (tok == NULL || *tok == '\0') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    long val = strtol(tok, &end, 10);
    if (errno != 0 || end == tok || *end != '\0') {
        return false;
    }
    if (val < INT_MIN || val > INT_MAX) {
        return false;
    }
    *out = (int)val;
    return true;
}

static bool parse_u64_token(const char *tok, uint64_t *out)
{
    if (tok == NULL || *tok == '\0' || *tok == '-') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long val = strtoull(tok, &end, 10);
    if (errno != 0 || end == tok || *end != '\0') {
        return false;
    }
    *out = (uint64_t)val;
    return true;
}

static bool parse_double_token(const char *tok, double *out)
{
    if (tok == NULL || *tok == '\0') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    double val = strtod(tok, &end);
    if (errno != 0 || end == tok || *end != '\0' || !isfinite(val)) {
        return false;
    }
    *out = val;
    return true;
}

static DAGStatus set_status(DAGStatus *out, DAGStatus st)
{
    if (out != NULL) {
        *out = st;
    }
    return st;
}

DAG *dag_load_file(const char *path, DAGStatus *out_status)
{
    if (path == NULL || *path == '\0') {
        (void)set_status(out_status, DAG_ERR_INVALID_ARG);
        return NULL;
    }

    FILE *fp = fopen(path, "r");
    if (fp == NULL) {
        (void)set_status(out_status, DAG_ERR_IO);
        return NULL;
    }

    bool has_format = false;
    int num_tasks = -1;
    int num_cores = -1;
    uint64_t seed = 0;
    char desc[DAG_DESC_MAX_LEN];
    desc[0] = '\0';

    DAG *dag = NULL;
    bool *seen_tasks = NULL;
    double *cost_buf = NULL;
    int seen_count = 0;

    char *line_buf = NULL;
    size_t line_cap = 0;
    DAGStatus status = DAG_OK;

    int rc;
    while ((rc = read_line_dyn(fp, &line_buf, &line_cap)) > 0) {
        char *line = trim_whitespace(line_buf);
        if (*line == '\0' || *line == '#') {
            continue;
        }

        /* Handle DESC before tokenizing so spaces inside description are preserved. */
        if (strncmp(line, "DESC", 4) == 0 && (line[4] == '\0' || isspace((unsigned char)line[4]))) {
            if (dag != NULL) {
                status = DAG_ERR_FORMAT;
                break;
            }
            char *val = line + 4;
            while (*val != '\0' && isspace((unsigned char)*val)) {
                val++;
            }
            (void)snprintf(desc, sizeof(desc), "%s", val);
            continue;
        }

        char *cursor = line;
        char *kw = next_token(&cursor);
        if (kw == NULL) {
            continue;
        }

        if (strcmp(kw, "DAG_FORMAT") == 0) {
            char *ver = next_token(&cursor);
            if (ver == NULL || strcmp(ver, "1.0") != 0 || next_token(&cursor) != NULL) {
                status = DAG_ERR_FORMAT;
                break;
            }
            has_format = true;
        } else if (strcmp(kw, "TASKS") == 0) {
            char *tok = next_token(&cursor);
            if (dag != NULL || !parse_int_token(tok, &num_tasks) || num_tasks <= 0 ||
                next_token(&cursor) != NULL) {
                status = DAG_ERR_FORMAT;
                break;
            }
        } else if (strcmp(kw, "CORES") == 0) {
            char *tok = next_token(&cursor);
            if (dag != NULL || !parse_int_token(tok, &num_cores) || num_cores <= 0 ||
                next_token(&cursor) != NULL) {
                status = DAG_ERR_FORMAT;
                break;
            }
        } else if (strcmp(kw, "SEED") == 0) {
            char *tok = next_token(&cursor);
            if (dag != NULL || !parse_u64_token(tok, &seed) || next_token(&cursor) != NULL) {
                status = DAG_ERR_FORMAT;
                break;
            }
        } else if (strcmp(kw, "T") == 0) {
            if (!has_format || num_tasks <= 0 || num_cores <= 0) {
                status = DAG_ERR_FORMAT;
                break;
            }
            if (dag == NULL) {
                dag = dag_create(num_tasks, num_cores);
                seen_tasks = (bool *)calloc((size_t)num_tasks, sizeof(bool));
                cost_buf = (double *)malloc((size_t)num_cores * sizeof(double));
                if (dag == NULL || seen_tasks == NULL || cost_buf == NULL) {
                    status = DAG_ERR_ALLOC;
                    break;
                }
                dag->seed = seed;
                dag_set_desc(dag, desc);
            }

            int id = -1;
            int tclass_int = 0;
            double workload = 0.0;
            double deadline = -1.0;

            if (!parse_int_token(next_token(&cursor), &id) ||
                !parse_int_token(next_token(&cursor), &tclass_int) ||
                !parse_double_token(next_token(&cursor), &workload) ||
                !parse_double_token(next_token(&cursor), &deadline)) {
                status = DAG_ERR_FORMAT;
                break;
            }
            if (id < 0 || id >= num_tasks) {
                status = DAG_ERR_OUT_OF_RANGE;
                break;
            }
            if (seen_tasks[id]) {
                status = DAG_ERR_FORMAT;
                break;
            }

            bool bad_cost = false;
            for (int c = 0; c < num_cores; ++c) {
                if (!parse_double_token(next_token(&cursor), &cost_buf[c])) {
                    bad_cost = true;
                    break;
                }
            }
            if (bad_cost || next_token(&cursor) != NULL) {
                status = DAG_ERR_FORMAT;
                break;
            }

            status = dag_set_task(dag, id, (TaskClass)tclass_int, workload, deadline, cost_buf);
            if (status != DAG_OK) {
                break;
            }
            seen_tasks[id] = true;
            seen_count++;
        } else if (strcmp(kw, "E") == 0) {
            if (!has_format || num_tasks <= 0 || num_cores <= 0) {
                status = DAG_ERR_FORMAT;
                break;
            }
            if (dag == NULL) {
                dag = dag_create(num_tasks, num_cores);
                seen_tasks = (bool *)calloc((size_t)num_tasks, sizeof(bool));
                cost_buf = (double *)malloc((size_t)num_cores * sizeof(double));
                if (dag == NULL || seen_tasks == NULL || cost_buf == NULL) {
                    status = DAG_ERR_ALLOC;
                    break;
                }
                dag->seed = seed;
                dag_set_desc(dag, desc);
            }

            int src = -1;
            int dst = -1;
            double data_size = 0.0;
            if (!parse_int_token(next_token(&cursor), &src) ||
                !parse_int_token(next_token(&cursor), &dst) ||
                !parse_double_token(next_token(&cursor), &data_size) ||
                next_token(&cursor) != NULL) {
                status = DAG_ERR_FORMAT;
                break;
            }

            status = dag_add_edge(dag, src, dst, data_size);
            if (status != DAG_OK) {
                break;
            }
        } else {
            status = DAG_ERR_FORMAT;
            break;
        }
    }

    if (rc < 0 && status == DAG_OK) {
        status = (rc == -2) ? DAG_ERR_FORMAT : DAG_ERR_IO;
    }
    if (status == DAG_OK) {
        if (!has_format || dag == NULL || seen_count != num_tasks) {
            status = DAG_ERR_FORMAT;
        } else {
            status = dag_kahn_sort(dag);
        }
    }

    free(line_buf);
    free(seen_tasks);
    free(cost_buf);
    (void)fclose(fp);

    if (status != DAG_OK) {
        dag_destroy(dag);
        (void)set_status(out_status, status);
        return NULL;
    }

    (void)set_status(out_status, DAG_OK);
    return dag;
}

DAGStatus dag_save_file(const DAG *dag, const char *path)
{
    if (dag == NULL || dag->nodes == NULL || dag->num_tasks <= 0 || dag->num_core_types <= 0 ||
        path == NULL || *path == '\0') {
        return DAG_ERR_INVALID_ARG;
    }

    FILE *fp = fopen(path, "w");
    if (fp == NULL) {
        return DAG_ERR_IO;
    }

    /* %.17g restores every double exactly; %.15g can change the last bits. */
    bool write_ok = true;
    write_ok = write_ok && (fprintf(fp, "DAG_FORMAT 1.0\n") >= 0);
    write_ok = write_ok && (fprintf(fp, "TASKS %d\n", dag->num_tasks) >= 0);
    write_ok = write_ok && (fprintf(fp, "CORES %d\n", dag->num_core_types) >= 0);
    write_ok = write_ok && (fprintf(fp, "SEED %llu\n", (unsigned long long)dag->seed) >= 0);
    if (dag->desc[0] != '\0') {
        write_ok = write_ok && (fprintf(fp, "DESC %s\n", dag->desc) >= 0);
    }

    write_ok =
        write_ok &&
        (fprintf(fp, "\n# Tasks: T <id> <class> <workload> <deadline> <exec_costs...>\n") >= 0);
    for (int i = 0; write_ok && i < dag->num_tasks; ++i) {
        const TaskNode *node = &dag->nodes[i];
        write_ok = write_ok && (fprintf(fp, "T %d %d %.17g %.17g", node->id, (int)node->task_class,
                                        node->workload, node->deadline) >= 0);
        for (int c = 0; write_ok && c < dag->num_core_types; ++c) {
            write_ok = write_ok && (fprintf(fp, " %.17g", node->exec_cost[c]) >= 0);
        }
        write_ok = write_ok && (fprintf(fp, "\n") >= 0);
    }

    write_ok = write_ok && (fprintf(fp, "\n# Edges: E <src_id> <dst_id> <data_size>\n") >= 0);
    for (int i = 0; write_ok && i < dag->num_tasks; ++i) {
        for (const AdjEdge *e = dag->nodes[i].succ_head; write_ok && e != NULL; e = e->next) {
            int n = fprintf(fp, "E %d %d %.17g\n", i, e->target_id, e->data_size);
            write_ok = write_ok && (n >= 0);
        }
    }

    bool io_err = (!write_ok) || (ferror(fp) != 0);
    if (fclose(fp) != 0 || io_err) {
        return DAG_ERR_IO;
    }

    return DAG_OK;
}

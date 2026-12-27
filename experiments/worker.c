#include "sched_cost.h"
#include "sched_csv.h"
#include "sched_heft.h"
#include "sched_options.h"
#include "sched_policies.h"
#include "workload.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>

enum { RUNS, TASKS, CORES, TRANSFERS, SETTINGS, N_FILES };
static const char *const filenames[N_FILES] = {"runs.csv", "tasks.csv", "cores.csv",
                                               "transfers.csv", "settings.csv"};

typedef struct {
    const char *name;
    const char *variant;
    const Policy *policy;
    int (*build)(const Dag *, int, StaticPlan *);
} Strategy;

static int write_run(FILE **streams, const CsvFiles *files, Config cfg, const Strategy *strategy,
                     const char *dag_id, const char *prefix, int index, const CostParams *weights)
{
    char id[96];
    int length = snprintf(id, sizeof id, "%s-%d", prefix, index);
    if (length < 0 || (size_t)length >= sizeof id) {
        return -1;
    }
    StaticPlan plan = {0};
    RunTrace trace = {0};
    Result result = {0};
    int rc = SCHED_OK;
    cfg.policy = strategy->policy;
    if (strategy->build != NULL) {
        rc = strategy->build(cfg.dag, cfg.n_p + cfg.n_e, &plan);
        cfg.table = &plan.table;
    }
    if (rc == SCHED_OK) {
        rc = run_with(&cfg, NULL, &result, NULL, &trace);
    }
    CsvRunInfo info = {
        id, dag_id, strategy->name, strategy->variant, plan.planned_start, plan.planned_finish};
    int io = csv_write_run(files, &info, &cfg, rc, &result, &trace);
    FILE *meta = streams[SETTINGS];
    if (fprintf(meta, "%s,%s,", id, prefix) < 0 ||
        (strategy->build != NULL && rc == SCHED_OK && isfinite(plan.offline_plan_us) &&
         fprintf(meta, "%.9f", plan.offline_plan_us) < 0)) {
        io = SCHED_ERR_IO;
    }
    if (fprintf(meta, ",%.17g,%.17g,%.17g\n", weights->beta, weights->gamma, weights->delta) < 0) {
        io = SCHED_ERR_IO;
    }
    run_trace_free(&trace);
    sched_static_free(&plan);
    return io;
}

static int run_grid(Config cfg, const char *id, const char *prefix, CostParams weights)
{
    CostParams wait_weights = weights;
    wait_weights.wait = 1;
    const Policy idle = sched_policy_weighted(&weights);
    const Policy wait = sched_policy_weighted(&wait_weights);
    const Strategy strategies[] = {{"static-heft", NULL, NULL, sched_heft_build},
                                   {"static-peft", NULL, NULL, sched_peft_build},
                                   {"static-cpop", NULL, NULL, sched_cpop_build},
                                   {"round-robin", NULL, &sched_policy_rr, NULL},
                                   {"dynamic-eft", NULL, &sched_policy_eft, NULL},
                                   {"dynamic-eft-wait", NULL, &sched_policy_eft_wait, NULL},
                                   {"weighted", "idle", &idle, NULL},
                                   {"weighted", "wait", &wait, NULL}};
    FILE *streams[N_FILES] = {0};
    int rc = 0;
    for (int i = 0; i < N_FILES; i++) {
        streams[i] = fopen(filenames[i], "ab");
        if (streams[i] == NULL) {
            perror(filenames[i]);
            rc = -1;
            break;
        }
    }
    CsvFiles files = {streams[RUNS], streams[TASKS], streams[CORES], streams[TRANSFERS]};
    if (rc == 0) {
        if (fseek(files.runs, 0, SEEK_END) != 0) {
            rc = -1;
        } else {
            long position = ftell(files.runs);
            if (position < 0 ||
                (position == 0 && (csv_write_headers(&files) != SCHED_OK ||
                                   fputs("run_id,case_id,offline_plan_us,beta,gamma,delta\n",
                                         streams[SETTINGS]) == EOF))) {
                rc = -1;
            }
        }
    }
    size_t n = sizeof strategies / sizeof strategies[0];
    for (size_t step = 0; step < n && rc == 0; step++) {
        size_t i = ((size_t)(cfg.seed % n) + step) % n;
        rc = write_run(streams, &files, cfg, &strategies[i], id, prefix, (int)i, &weights);
    }
    for (int i = 0; i < N_FILES; i++) {
        if (streams[i] != NULL && fclose(streams[i]) != 0) {
            rc = -1;
        }
    }
    return rc;
}

static int number(const char *s, double *out)
{
    char *end = NULL;
    errno = 0;
    *out = strtod(s, &end);
    return end != s && *end == '\0' && errno == 0 && isfinite(*out) && *out >= 0;
}

int main(int argc, char **argv)
{
    if (argc < 9 || argc > 11) {
        (void)fprintf(stderr,
                      "Usage: %s dag_id prefix seed sigma n_p beta gamma delta [dag_file [n_e]]\n",
                      argv[0]);
        return 2;
    }
    char *end = NULL;
    errno = 0;
    uintmax_t seed = strtoumax(argv[3], &end, 10);
    if (argv[3][0] < '0' || argv[3][0] > '9' || *end != '\0' || errno != 0 || seed > UINT64_MAX) {
        return 2;
    }
    errno = 0;
    long n_p = strtol(argv[5], &end, 10);
    double sigma;
    CostParams weights = {0};
    if (end == argv[5] || *end != '\0' || errno != 0 || n_p < 0 || n_p > INT_MAX ||
        !number(argv[4], &sigma) || !number(argv[6], &weights.beta) ||
        !number(argv[7], &weights.gamma) || !number(argv[8], &weights.delta)) {
        return 2;
    }
    long n_e = -1;
    if (argc == 11) {
        errno = 0;
        n_e = strtol(argv[10], &end, 10);
        if (end == argv[10] || *end != '\0' || errno != 0 || n_e < 0 || n_e > INT_MAX - n_p) {
            return 2;
        }
    }
    int cores = 0;
    Dag dag = {0};
    if (workload_load(argc >= 10 ? argv[9] : NULL, (int)n_p, (int)n_e, &dag, &cores) != 0) {
        return 2;
    }
    Config cfg = {&dag, (int)n_p, cores - (int)n_p, (uint64_t)seed, sigma, NULL, NULL};
    int rc = run_grid(cfg, argv[1], argv[2], weights);
    workload_free();
    return rc == 0 ? 0 : 1;
}

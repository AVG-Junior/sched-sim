#include "noise.h"
#include "sched_cost.h"
#include "sched_csv.h"
#include "sched_heft.h"
#include "sched_options.h"
#include "sched_peft.h"
#include "sched_policies.h"
#include "workload.h"

#ifdef SCHED_EXPERIMENT_USE_B
#include "sched_model.h"
#endif

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { RUNS, TASKS, CORES, TRANSFERS, SETTINGS, N_FILES };
static const char *const filenames[N_FILES] = {"runs.csv", "tasks.csv", "cores.csv",
                                               "transfers.csv", "settings.csv"};
#ifdef SCHED_EXPERIMENT_USE_B
static const char *const model_name = "module-b";
#else
static const char *const model_name = "reference";
#endif

typedef enum { PEFT_OFF, PEFT_IDLE, PEFT_WAIT, PEFT_RANK_ONLY, PEFT_CORE_ONLY } PeftMode;

typedef struct {
    const char *name;
    const char *variant;
    const Policy *policy;
    int (*build)(const Dag *, int, StaticPlan *);
    int use_not_before;
    PeftMode dynamic_peft;
} Strategy;

typedef struct {
    RunOptions options;
    double bias_amplitude;
    double p_active, p_idle, e_active, e_idle;
    double deadline_k, graph_deadline;
    double ccr, comm_latency, comm_bandwidth;
} ExperimentOptions;

static double edf_priority(const SimState *state, int task, void *ctx)
{
    const Dag *dag = sim_dag(state);
    if (dag->deadline == NULL || !isfinite(dag->deadline[task])) {
        return -(double)INFINITY;
    }
    int shift = *(const int *)ctx;
    return -ldexp(nearbyint(ldexp(dag->deadline[task], shift)), -shift);
}

static int make_bias(Config cfg, double amplitude, ExperimentOptions *experiment, double **storage)
{
    *storage = NULL;
    if (!(amplitude > 0.0) && !(experiment->options.ema_lambda > 0.0)) {
        return SCHED_OK;
    }
    int n_types = 1;
    for (int task = 0; cfg.dag->task_type != NULL && task < cfg.dag->v; task++) {
        int type = cfg.dag->task_type[task];
        if (type < 0 || type == INT_MAX) {
            return SCHED_ERR_ARG;
        }
        if (type >= n_types) {
            n_types = type + 1;
        }
    }
    experiment->options.n_types = n_types;
    if (!(amplitude > 0.0)) {
        return SCHED_OK;
    }
    int n_cores = cfg.n_p + cfg.n_e;
    if ((size_t)n_types > SIZE_MAX / sizeof(double) / (size_t)n_cores) {
        return SCHED_ERR_NOMEM;
    }
    *storage = calloc((size_t)n_types * (size_t)n_cores, sizeof **storage);
    if (*storage == NULL) {
        return SCHED_ERR_NOMEM;
    }
#ifdef SCHED_EXPERIMENT_USE_B
    int rc = bias_build(cfg.seed, amplitude, n_types, cfg.n_p, n_cores, *storage);
    if (rc != SCHED_OK) {
        free(*storage);
        *storage = NULL;
        return rc;
    }
#else
    Rng rng;
    rng_seed(&rng, cfg.seed ^ UINT64_C(0x62696173)); /* Separate bias stream, as in B's model. */
    for (int type = 0; type < n_types; type++) {
        double p_bias = 1.0 + amplitude * (2.0 * rng_uniform_pos(&rng) - 1.0);
        double e_bias = 1.0 + amplitude * (2.0 * rng_uniform_pos(&rng) - 1.0);
        double *row = *storage + (size_t)type * (size_t)n_cores;
        for (int core = 0; core < n_cores; core++) {
            row[core] = core < cfg.n_p ? p_bias : e_bias;
        }
    }
#endif
    experiment->options.bias = *storage;
    return SCHED_OK;
}

static int timed_oct(Config cfg, PeftOct *oct, double *elapsed)
{
    struct timespec start, end;
    int timed = clock_gettime(CLOCK_MONOTONIC, &start) == 0;
    int rc = sched_peft_oct_build(cfg.dag, cfg.n_p + cfg.n_e, oct);
    if (rc == SCHED_OK && timed && clock_gettime(CLOCK_MONOTONIC, &end) == 0) {
        *elapsed =
            (double)(end.tv_sec - start.tv_sec) * 1e6 + (double)(end.tv_nsec - start.tv_nsec) / 1e3;
    }
    return rc;
}

static int write_run(FILE **streams, const CsvFiles *files, Config cfg, const Strategy *strategy,
                     const char *dag_id, const char *prefix, int index, const CostParams *weights,
                     const ExperimentOptions *experiment)
{
    char id[96];
    int length = snprintf(id, sizeof id, "%s-%d", prefix, index);
    if (length < 0 || (size_t)length >= sizeof id) {
        return -1;
    }
    StaticPlan plan = {0};
    PeftOct oct = {0};
    Policy peft = {0};
    RunOptions options = experiment->options;
    double offline = (double)NAN;
    RunTrace trace = {0};
    Result result = {0};
    int rc = SCHED_OK;
    cfg.policy = strategy->policy;
    if (strategy->build != NULL) {
        rc = strategy->build(cfg.dag, cfg.n_p + cfg.n_e, &plan);
        cfg.table = &plan.table;
        offline = plan.offline_plan_us;
        options.not_before = strategy->use_not_before ? plan.planned_start : NULL;
    } else if (strategy->dynamic_peft != PEFT_OFF) {
        rc = timed_oct(cfg, &oct, &offline);
        if (rc == SCHED_OK) {
            peft = sched_policy_peft(&oct, strategy->dynamic_peft == PEFT_WAIT);
            /* Keep the other PEFT callback so the engine still validates OCT. */
            if (strategy->dynamic_peft == PEFT_RANK_ONLY) {
                peft.select_core = sched_policy_eft.select_core;
            } else if (strategy->dynamic_peft == PEFT_CORE_ONLY) {
                peft.priority = sched_policy_eft.priority;
            }
            cfg.policy = &peft;
        }
    }
    if (rc == SCHED_OK) {
        rc = run_with(&cfg, &options, &result, NULL, &trace);
    }
    CsvRunInfo info = {
        id, dag_id, strategy->name, strategy->variant, plan.planned_start, plan.planned_finish};
    int io = csv_write_run(files, &info, &cfg, rc, &result, &trace);
    FILE *meta = streams[SETTINGS];
    if (fprintf(meta, "%s,%s,", id, prefix) < 0 ||
        (rc == SCHED_OK && isfinite(offline) && fprintf(meta, "%.9f", offline) < 0)) {
        io = SCHED_ERR_IO;
    }
    if (fprintf(meta, ",%.17g,%.17g,%.17g,%.17g,%.17g,%s,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g",
                weights->beta, weights->gamma, weights->delta, options.ema_lambda,
                experiment->bias_amplitude, model_name, experiment->p_active, experiment->p_idle,
                experiment->e_active, experiment->e_idle, experiment->deadline_k,
                experiment->graph_deadline) < 0) {
        io = SCHED_ERR_IO;
    }
    const double conditions[] = {experiment->ccr, experiment->comm_latency,
                                 experiment->comm_bandwidth};
    for (size_t i = 0; i < sizeof conditions / sizeof conditions[0]; i++) {
        if (fputc(',', meta) == EOF ||
            (isfinite(conditions[i]) && fprintf(meta, "%.17g", conditions[i]) < 0)) {
            io = SCHED_ERR_IO;
        }
    }
    if (fputc('\n', meta) == EOF) {
        io = SCHED_ERR_IO;
    }
    run_trace_free(&trace);
    sched_peft_oct_free(&oct);
    sched_static_free(&plan);
    return io;
}

static int run_grid(Config cfg, const char *id, const char *prefix, CostParams weights,
                    const ExperimentOptions *experiment, int weighted_wait_only)
{
    CostParams wait_weights = weights;
    wait_weights.wait = 1;
    const Policy idle = sched_policy_weighted(&weights);
    const Policy wait = sched_policy_weighted(&wait_weights);
    Policy fifo_eft = sched_policy_eft;
    fifo_eft.priority = sched_policy_rr.priority;
    Policy edf_eft = sched_policy_eft;
    edf_eft.priority = edf_priority;
    double max_deadline = 0.0;
    for (int task = 0; cfg.dag->deadline != NULL && task < cfg.dag->v; task++) {
        if (isfinite(cfg.dag->deadline[task])) {
            max_deadline = fmax(max_deadline, cfg.dag->deadline[task]);
        }
    }
    int exponent = 0;
    (void)frexp(max_deadline, &exponent);
    int deadline_shift = 40 - exponent;
    edf_eft.ctx = &deadline_shift;
    const Strategy strategies[] = {
        {.name = "static-heft", .build = sched_heft_build},
        {.name = "static-peft", .build = sched_peft_build},
        {.name = "static-cpop", .build = sched_cpop_build},
        {.name = "round-robin", .policy = &sched_policy_rr},
        {.name = "dynamic-eft", .policy = &sched_policy_eft},
        {.name = "dynamic-eft-wait", .policy = &sched_policy_eft_wait},
        {.name = "weighted", .variant = "idle", .policy = &idle},
        {.name = "weighted", .variant = "wait", .policy = &wait},
        {.name = "dynamic-peft", .dynamic_peft = PEFT_IDLE},
        {.name = "dynamic-peft-wait", .dynamic_peft = PEFT_WAIT},
        {.name = "static-heft",
         .variant = "not-before",
         .build = sched_heft_build,
         .use_not_before = 1},
        {.name = "static-peft",
         .variant = "not-before",
         .build = sched_peft_build,
         .use_not_before = 1},
        {.name = "static-cpop",
         .variant = "not-before",
         .build = sched_cpop_build,
         .use_not_before = 1},
        {.name = "fifo-eft", .policy = &fifo_eft},
        {.name = "edf-eft", .policy = &edf_eft},
        {.name = "static-pets", .build = sched_pets_build},
        {.name = "dynamic-peft-rank-only", .dynamic_peft = PEFT_RANK_ONLY},
        {.name = "dynamic-peft-core-only", .dynamic_peft = PEFT_CORE_ONLY},
    };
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
                (position == 0 &&
                 (csv_write_headers(&files) != SCHED_OK ||
                  fputs("run_id,case_id,offline_plan_us,beta,gamma,delta,ema_lambda,bias_amplitude,"
                        "model,p_active,p_idle,e_active,e_idle,deadline_k,graph_deadline,"
                        "ccr,comm_latency,comm_bandwidth\n",
                        streams[SETTINGS]) == EOF))) {
                rc = -1;
            }
        }
    }
    size_t n = sizeof strategies / sizeof strategies[0];
    for (size_t step = 0; step < n && rc == 0; step++) {
        size_t i = ((size_t)(cfg.seed % n) + step) % n;
        if (weighted_wait_only && (strcmp(strategies[i].name, "weighted") != 0 ||
                                   strcmp(strategies[i].variant, "wait") != 0)) {
            continue;
        }
        rc = write_run(streams, &files, cfg, &strategies[i], id, prefix, (int)i, &weights,
                       experiment);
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
    if (argc == 5 && strcmp(argv[1], "--check-dag") == 0) {
        char *end = NULL;
        long p = strtol(argv[3], &end, 10);
        if (end == argv[3] || *end != '\0' || p < 0 || p > INT_MAX) {
            return 2;
        }
        long e = strtol(argv[4], &end, 10);
        if (end == argv[4] || *end != '\0' || e < -1 || e > INT_MAX - p) {
            return 2;
        }
        Dag dag = {0};
        int cores = 0;
        WorkloadParams params = {.bandwidth = 1.0};
        int rc = workload_load(argv[2], (int)p, (int)e, params, &dag, &cores);
        workload_free();
        return rc == 0 ? 0 : 2;
    }
    if (argc < 9 || argc > 28) {
        (void)fprintf(stderr,
                      "Usage: %s dag_id prefix seed sigma n_p beta gamma delta "
                      "[--adaptation lambda bias_amplitude] "
                      "[--network latency bandwidth graph_deadline] [--ccr value] "
                      "[--deadline-k value] [--power p_active p_idle e_active e_idle] "
                      "[--weighted-wait-only] [dag_file [n_e]]\n",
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
    ExperimentOptions experiment = {
        .ccr = (double)NAN, .comm_latency = (double)NAN, .comm_bandwidth = (double)NAN};
    int file_arg = 9;
    if (argc > file_arg && strcmp(argv[file_arg], "--adaptation") == 0) {
        if (argc < 12 || !number(argv[10], &experiment.options.ema_lambda) ||
            experiment.options.ema_lambda > 1.0 || !number(argv[11], &experiment.bias_amplitude) ||
            experiment.bias_amplitude >= 1.0) {
            return 2;
        }
        file_arg += 3;
    }
    WorkloadParams params = {.bandwidth = 1.0};
    if (argc > file_arg && strcmp(argv[file_arg], "--network") == 0) {
        if (argc < file_arg + 5 || !number(argv[file_arg + 1], &params.latency) ||
            !number(argv[file_arg + 2], &params.bandwidth) || params.bandwidth <= 0.0 ||
            !number(argv[file_arg + 3], &params.graph_deadline)) {
            return 2;
        }
        file_arg += 4;
    }
    if (argc > file_arg && strcmp(argv[file_arg], "--ccr") == 0) {
        if (argc < file_arg + 3 || !number(argv[file_arg + 1], &experiment.ccr)) {
            return 2;
        }
        file_arg += 2;
    }
    if (argc > file_arg && strcmp(argv[file_arg], "--deadline-k") == 0) {
        if (argc < file_arg + 3 || !number(argv[file_arg + 1], &params.deadline_k) ||
            !(params.deadline_k > 0.0) || params.graph_deadline > 0.0) {
            return 2;
        }
        file_arg += 2;
    }
    if (argc > file_arg && strcmp(argv[file_arg], "--power") == 0) {
        if (argc < file_arg + 6 || !number(argv[file_arg + 1], &params.p_active) ||
            !number(argv[file_arg + 2], &params.p_idle) ||
            !number(argv[file_arg + 3], &params.e_active) ||
            !number(argv[file_arg + 4], &params.e_idle)) {
            return 2;
        }
        params.custom_power = 1;
        file_arg += 5;
    }
    int weighted_wait_only = 0;
    if (argc > file_arg && strcmp(argv[file_arg], "--weighted-wait-only") == 0) {
        weighted_wait_only = 1;
        file_arg++;
    }
    if (argc > file_arg + 2) {
        return 2;
    }
    long n_e = -1;
    if (argc == file_arg + 2) {
        const char *value = argv[file_arg + 1];
        errno = 0;
        n_e = strtol(value, &end, 10);
        if (end == value || *end != '\0' || errno != 0 || n_e < 0 || n_e > INT_MAX - n_p) {
            return 2;
        }
    }
    int cores = 0;
    Dag dag = {0};
    if (workload_load(argc > file_arg ? argv[file_arg] : NULL, (int)n_p, (int)n_e, params, &dag,
                      &cores) != 0) {
        return 2;
    }
    int e_cores = n_e < 0 ? cores - (int)n_p : (int)n_e;
    experiment.deadline_k = params.deadline_k;
    experiment.graph_deadline = params.graph_deadline;
    if (argc > file_arg) {
        experiment.comm_latency = params.latency;
        experiment.comm_bandwidth = params.bandwidth;
    }
#ifdef SCHED_EXPERIMENT_USE_B
    ModelParams power = sched_model_default((int)n_p);
    experiment.p_active = params.custom_power ? params.p_active : power.p.active;
    experiment.p_idle = params.custom_power ? params.p_idle : power.p.idle;
    experiment.e_active = params.custom_power ? params.e_active : power.e.active;
    experiment.e_idle = params.custom_power ? params.e_idle : power.e.idle;
#else
    experiment.p_active = 1.0;
    experiment.e_active = 1.0;
#endif
    Config cfg = {&dag, (int)n_p, e_cores, (uint64_t)seed, sigma, NULL, NULL};
    double *bias = NULL;
    int rc = make_bias(cfg, experiment.bias_amplitude, &experiment, &bias);
#if defined(SCHED_HAS_IDLE_POWER) && defined(SCHED_EXPERIMENT_USE_B)
    double *idle_power = calloc((size_t)cores, sizeof *idle_power);
    if (idle_power == NULL) {
        rc = SCHED_ERR_NOMEM;
    } else {
        for (int core = 0; core < cores; core++) {
            idle_power[core] = core < (int)n_p ? experiment.p_idle : experiment.e_idle;
        }
        experiment.options.idle_power = idle_power;
    }
#endif
    if (rc == SCHED_OK) {
        rc = run_grid(cfg, argv[1], argv[2], weights, &experiment, weighted_wait_only);
    } else {
        (void)fprintf(stderr, "Could not initialize EMA/bias for workload: rc=%d\n", rc);
    }
    free(bias);
#if defined(SCHED_HAS_IDLE_POWER) && defined(SCHED_EXPERIMENT_USE_B)
    free(idle_power);
#endif
    workload_free();
    return rc == 0 ? 0 : 1;
}

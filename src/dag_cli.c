#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "dag.h"
#include "dag_algo.h"
#include "dag_gen.h"
#include "dag_io.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog)
{
    (void)printf("Usage:\n");
    (void)printf("  %s heft [-o out.dag]\n", prog);
    (void)printf("  %s random [-v tasks] [-c cores] [-f fat] [-r reg] [-d den]"
                 " [-j jump] [-ccr ccr] [-s seed] [--virtual] [-o out.dag]\n",
                 prog);
    (void)printf("  %s main [-v tasks] [-c types] [-a alpha] [-deg max_out] [-ccr ccr]"
                 " [-ratio e_over_p] [-s seed] [--virtual] [-o out.dag]\n",
                 prog);
    (void)printf("  %s gaussian [-m size] [-c cores] [-ccr ccr] [-s seed] [-o out.dag]\n", prog);
    (void)printf("  %s fft [-n points] [-c cores] [-ccr ccr] [-s seed] [-o out.dag]\n", prog);
    (void)printf("  %s inspect <input.dag> [--bw bandwidth] [--verbose]\n", prog);
}

static bool parse_int_arg(const char *arg, int *out, const char *flag)
{
    if (arg == NULL || *arg == '\0') {
        (void)fprintf(stderr, "Missing integer value for %s\n", flag);
        return false;
    }
    errno = 0;
    char *end = NULL;
    long val = strtol(arg, &end, 10);
    if (errno != 0 || end == arg || *end != '\0' || val < INT_MIN || val > INT_MAX) {
        (void)fprintf(stderr, "Invalid integer for %s: '%s'\n", flag, arg);
        return false;
    }
    *out = (int)val;
    return true;
}

static bool parse_double_arg(const char *arg, double *out, const char *flag)
{
    if (arg == NULL || *arg == '\0') {
        (void)fprintf(stderr, "Missing numeric value for %s\n", flag);
        return false;
    }
    errno = 0;
    char *end = NULL;
    double val = strtod(arg, &end);
    if (errno != 0 || end == arg || *end != '\0' || !isfinite(val)) {
        (void)fprintf(stderr, "Invalid number for %s: '%s'\n", flag, arg);
        return false;
    }
    *out = val;
    return true;
}

static bool parse_u64_arg(const char *arg, uint64_t *out, const char *flag)
{
    if (arg == NULL || *arg == '\0' || *arg == '-') {
        (void)fprintf(stderr, "Missing unsigned seed for %s\n", flag);
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long val = strtoull(arg, &end, 10);
    if (errno != 0 || end == arg || *end != '\0') {
        (void)fprintf(stderr, "Invalid unsigned integer for %s: '%s'\n", flag, arg);
        return false;
    }
    *out = (uint64_t)val;
    return true;
}

/* Prints nothing to stdout and returns false if the DAG cannot be analysed. */
static bool print_dag_summary(DAG *dag, double bw, bool verbose)
{
    DagStats stats;
    DAGStatus st = dag_compute_stats(dag, bw, &stats);
    if (st != DAG_OK) {
        (void)fprintf(stderr, "Error computing stats: %s\n", dag_status_str(st));
        return false;
    }
    st = dag_compute_rank_u(dag, bw);
    if (st != DAG_OK) {
        (void)fprintf(stderr, "Error computing rank_u: %s\n", dag_status_str(st));
        return false;
    }

    (void)printf("DAG Description : %s\n", dag->desc[0] ? dag->desc : "(none)");
    (void)printf("Tasks / Edges   : %d / %d\n", stats.num_tasks, stats.num_edges);
    (void)printf("Core Types      : %d\n", dag->num_core_types);
    (void)printf("Roots / Sinks   : %d / %d\n", stats.num_roots, stats.num_sinks);
    (void)printf("Max Depth       : %d layers\n", stats.max_depth_layers);
    (void)printf("Total Work/Comm : %.4f / %.4f (CCR = %.4f)\n", stats.total_avg_work,
                 stats.total_comm, stats.ccr);
    (void)printf("Min Seq / CP_MIN: %.4f / %.4f\n", stats.min_seq_time, stats.cp_min);

    if (verbose || dag->num_tasks <= 32) {
        (void)printf("\nTopo Order: ");
        for (int i = 0; i < dag->num_tasks; ++i) {
            (void)printf("%d%s", dag->topo_order[i], (i + 1 < dag->num_tasks) ? " -> " : "\n");
        }
        (void)printf("\nTasks (id, class, in, out, avg_cost, rank_u):\n");
        for (int i = 0; i < dag->num_tasks; ++i) {
            const TaskNode *t = &dag->nodes[i];
            (void)printf("  T%-4d %-13s in=%-2d out=%-2d avg_w=%-8.3f rank_u=%.3f\n", t->id,
                         dag_task_class_str(t->task_class), t->in_degree, t->out_degree,
                         dag_avg_exec_cost(dag, i), t->rank_u);
        }
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    const char *cmd = argv[1];
    const char *out_path = NULL;
    double bw = 1.0;
    bool verbose = false;
    DAG *dag = NULL;
    DAGStatus st = DAG_OK;

    if (strcmp(cmd, "heft") == 0) {
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
                out_path = argv[++i];
            } else if (strcmp(argv[i], "--verbose") == 0) {
                verbose = true;
            } else {
                print_usage(argv[0]);
                return 1;
            }
        }
        dag = dag_gen_heft_example(&st);
    } else if (strcmp(cmd, "random") == 0) {
        DagRandomConfig cfg = dag_random_config_default();
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "-v") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cfg.num_tasks, "-v")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cfg.num_core_types, "-c")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &cfg.fat, "-f")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &cfg.regularity, "-r")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &cfg.density, "-d")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-j") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cfg.jump, "-j")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-ccr") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &cfg.ccr, "-ccr")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
                if (!parse_u64_arg(argv[++i], &cfg.seed, "-s")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "--virtual") == 0) {
                cfg.add_virtual_entry_exit = true;
            } else if (strcmp(argv[i], "--verbose") == 0) {
                verbose = true;
            } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
                out_path = argv[++i];
            } else {
                print_usage(argv[0]);
                return 1;
            }
        }
        dag = dag_gen_random(&cfg, &st);
    } else if (strcmp(cmd, "main") == 0) {
        DagHeftRandomConfig cfg = dag_main_experiment_config();
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "-v") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cfg.num_tasks, "-v")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cfg.num_core_types, "-c")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-a") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &cfg.alpha, "-a")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-deg") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cfg.max_out_degree, "-deg")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-ccr") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &cfg.ccr, "-ccr")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-ratio") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &cfg.speed_ratio, "-ratio")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
                if (!parse_u64_arg(argv[++i], &cfg.seed, "-s")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "--virtual") == 0) {
                cfg.add_virtual_entry_exit = true;
            } else if (strcmp(argv[i], "--verbose") == 0) {
                verbose = true;
            } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
                out_path = argv[++i];
            } else {
                print_usage(argv[0]);
                return 1;
            }
        }
        dag = dag_gen_heft_random(&cfg, &st);
    } else if (strcmp(cmd, "gaussian") == 0) {
        int m = 5;
        int cores = 2;
        double ccr = 1.0;
        uint64_t seed = 42;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &m, "-m")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cores, "-c")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-ccr") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &ccr, "-ccr")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
                if (!parse_u64_arg(argv[++i], &seed, "-s")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "--verbose") == 0) {
                verbose = true;
            } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
                out_path = argv[++i];
            } else {
                print_usage(argv[0]);
                return 1;
            }
        }
        dag = dag_gen_gaussian(m, cores, ccr, 2.0, seed, &st);
    } else if (strcmp(cmd, "fft") == 0) {
        int n = 4;
        int cores = 2;
        double ccr = 1.0;
        uint64_t seed = 42;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &n, "-n")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
                if (!parse_int_arg(argv[++i], &cores, "-c")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-ccr") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &ccr, "-ccr")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
                if (!parse_u64_arg(argv[++i], &seed, "-s")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "--verbose") == 0) {
                verbose = true;
            } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
                out_path = argv[++i];
            } else {
                print_usage(argv[0]);
                return 1;
            }
        }
        dag = dag_gen_fft(n, cores, ccr, 2.0, seed, &st);
    } else if (strcmp(cmd, "inspect") == 0) {
        if (argc < 3) {
            print_usage(argv[0]);
            return 1;
        }
        const char *in_path = argv[2];
        for (int i = 3; i < argc; ++i) {
            if (strcmp(argv[i], "--bw") == 0 && i + 1 < argc) {
                if (!parse_double_arg(argv[++i], &bw, "--bw")) {
                    return 1;
                }
            } else if (strcmp(argv[i], "--verbose") == 0) {
                verbose = true;
            } else {
                print_usage(argv[0]);
                return 1;
            }
        }
        dag = dag_load_file(in_path, &st);
    } else {
        print_usage(argv[0]);
        return 1;
    }

    if (dag == NULL) {
        (void)fprintf(stderr, "Failed: %s\n", dag_status_str(st));
        return 1;
    }

    if (!print_dag_summary(dag, bw, verbose)) {
        dag_destroy(dag);
        return 1;
    }

    if (out_path != NULL) {
        st = dag_save_file(dag, out_path);
        if (st != DAG_OK) {
            (void)fprintf(stderr, "Failed to save %s: %s\n", out_path, dag_status_str(st));
            dag_destroy(dag);
            return 1;
        }
        (void)printf("\nSaved DAG to %s\n", out_path);
    }

    dag_destroy(dag);
    return 0;
}

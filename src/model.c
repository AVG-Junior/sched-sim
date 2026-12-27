/* model.c — time, communication, energy and bias model (module B, see sched_model.h). */
#include "sched_model.h"

#include "noise.h"

#include <math.h>
#include <stddef.h>

/* Powers: ARM Juno r2, A72 and A53 core costs at the highest frequency and in the
 * shallowest idle state, from juno-sched-energy.dtsi of the Android 4.14 kernel. */
#define DEFAULT_MODEL(np)                                                                          \
    {                                                                                              \
        .n_p = (np), .latency = 0.0, .bandwidth = 1.0, .p = {526.0, 48.0}, .e = { 117.0, 33.0 }    \
    }

static ModelParams model = DEFAULT_MODEL(0);

ModelParams sched_model_default(int n_p)
{
    ModelParams m = DEFAULT_MODEL(n_p);
    return m;
}

static int nonneg(double x)
{
    return isfinite(x) && x >= 0.0;
}

int sched_model_set(const ModelParams *m)
{
    if (m == NULL || m->n_p < 0 || !nonneg(m->latency) || !nonneg(m->bandwidth) ||
        !(m->bandwidth > 0.0) || !nonneg(m->p.active) || !nonneg(m->p.idle) ||
        !nonneg(m->e.active) || !nonneg(m->e.idle)) {
        return SCHED_ERR_ARG;
    }
    model = *m;
    return SCHED_OK;
}

static struct {
    const double *cost; /* [v * n_types], owned by the caller */
    int v, n_types, n_cores;
} times;

int sched_model_set_times(const double *exec_cost, int v, int n_types, int n_cores)
{
    if (exec_cost == NULL || v <= 0 || n_types <= 0 || n_cores <= 0 ||
        (n_types != 2 && n_types != n_cores)) {
        return SCHED_ERR_ARG;
    }
    times.cost = exec_cost;
    times.v = v;
    times.n_types = n_types;
    times.n_cores = n_cores;
    return SCHED_OK;
}

double est_time(int task, int core)
{
    if (task < 0 || task >= times.v || core < 0 || core >= times.n_cores) {
        return (double)NAN;
    }
    int type = core;
    if (times.n_types == 2) {
        type = core < model.n_p ? 0 : 1;
    }
    return times.cost[(size_t)task * (size_t)times.n_types + (size_t)type];
}

static CorePower power_of(int core)
{
    return core < model.n_p ? model.p : model.e;
}

double comm_time(int src_core, int dst_core, double bytes)
{
    /* No data, no message: edges of virtual entry/exit tasks must not cost L.
     * Only an exact 0 is free; NaN and negative sizes reach the engine's check. */
    if (src_core == dst_core || (bytes >= 0.0 && bytes <= 0.0)) {
        return 0.0;
    }
    return model.latency + bytes / model.bandwidth;
}

double energy(int task, int core, double dur)
{
    (void)task;
    return power_of(core).active * dur;
}

double idle_energy(int core, double makespan, double busy)
{
    double idle = makespan - busy;
    return idle < 0.0 ? 0.0 : power_of(core).idle * idle; /* < 0 only by rounding */
}

int bias_build(uint64_t seed, double amp, int n_types, int n_p, int n_cores, double *bias)
{
    if (bias == NULL || n_types <= 0 || n_cores <= 0 || n_p < 0 || n_p > n_cores || !(amp >= 0.0) ||
        !(amp < 1.0)) {
        return SCHED_ERR_ARG;
    }
    Rng r;
    rng_seed(&r, seed ^ 0x62696173ULL); /* "bias": not the noise stream of this seed */
    for (int t = 0; t < n_types; t++) {
        /* Both are drawn even without P- or E-cores, so the next types keep theirs. */
        double p = 1.0 + amp * (2.0 * rng_uniform_pos(&r) - 1.0);
        double e = 1.0 + amp * (2.0 * rng_uniform_pos(&r) - 1.0);
        for (int c = 0; c < n_cores; c++) {
            *bias++ = c < n_p ? p : e;
        }
    }
    return SCHED_OK;
}

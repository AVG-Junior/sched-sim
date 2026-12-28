"""Plot the paired experiment summaries produced by formal.py."""

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt


POLICIES = [
    ("static-heft", "", "Static HEFT"),
    ("static-peft", "", "Static PEFT"),
    ("static-cpop", "", "Static CPOP"),
    ("static-pets", "", "Static PETS"),
    ("fifo-eft", "", "FIFO + EFT"),
    ("edf-eft", "", "EDF + EFT"),
    ("dynamic-eft", "", "EFT"),
    ("dynamic-eft-wait", "", "EFT wait"),
    ("dynamic-peft", "", "Dynamic PEFT"),
    ("dynamic-peft-wait", "", "Dynamic PEFT wait"),
]
ABLATION = [
    ("dynamic-eft", "", "rank_u + EFT"),
    ("dynamic-peft-rank-only", "", "rank_oct + EFT"),
    ("dynamic-peft-core-only", "", "rank_u + EFT + OCT"),
    ("dynamic-peft", "", "rank_oct + EFT + OCT"),
]


def load_rows(directory):
    with (directory / "summary_across_dags.csv").open(encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def matches(row, **conditions):
    for key, value in conditions.items():
        actual = row.get(key, "")
        if isinstance(value, (int, float)):
            if not actual or not math.isclose(float(actual), value, rel_tol=1e-10, abs_tol=1e-12):
                return False
        elif actual != value:
            return False
    return True


def metric(row, field):
    value = row.get("mean_" + field, "")
    if value == "":
        raise ValueError(f"missing {field} for {row['policy']} in CCR {row['ccr']}")
    sd = row.get("sd_" + field, "")
    count = int(row["graphs"])
    return float(value), float(sd) / math.sqrt(count) if sd and count > 1 else math.nan


def one(rows, **conditions):
    found = [row for row in rows if matches(row, **conditions)]
    if len(found) != 1:
        raise ValueError(f"expected one summary for {conditions}, got {len(found)}")
    return found[0]


def save(fig, out, name, sigma, ratio, power_label="Juno r2 relative power"):
    caption = (f"2P + 4E · mean E/P={ratio:g} · σ={sigma:g} · {power_label}. "
               "Error bars: ±1 standard error across DAGs (unavailable for n < 2).")
    fig.text(0.5, 0.005, caption,
             ha="center", fontsize=8)
    fig.tight_layout(rect=(0, 0.025, 1, 1))
    fig.savefig(out / (name + ".png"), dpi=180, bbox_inches="tight")
    fig.savefig(out / (name + ".pdf"), bbox_inches="tight")
    plt.close(fig)


def plot_policy_lines(ax, rows, ccrs, policies, field, offsets=False, **fixed):
    markers = ("o", "s", "^", "D", "v", "P", "X", "<", ">", "h")
    for index, (policy, variant, label) in enumerate(policies):
        points = [metric(one(rows, ccr=ccr, policy=policy, variant=variant, **fixed), field)
                  for ccr in ccrs]
        offset = (index - (len(policies) - 1) / 2) * 0.035 if offsets else 0
        ax.errorbar([i + offset for i in range(len(ccrs))], [point[0] for point in points],
                    yerr=[point[1] for point in points], marker=markers[index % len(markers)],
                    capsize=2, label=label)
    ax.set_xticks(range(len(ccrs)), [str(ccr) for ccr in ccrs])
    ax.set_xlabel("CCR")
    ax.grid(alpha=0.2)


def main():
    script_hash = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("study", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--sigma", type=float, default=0.3)
    args = parser.parse_args()
    study = args.study.resolve()
    manifest = json.loads((study / "study.json").read_text(encoding="utf-8"))
    if manifest.get("status") != "complete":
        parser.error("study is incomplete; inspect study.json and retained batch outputs")
    if args.sigma not in manifest["sigmas"]:
        parser.error("requested sigma is absent from this study")
    output = args.out.resolve()
    if output.exists():
        parser.error(f"output already exists: {output}")
    output.mkdir(parents=True)
    ccrs = sorted(manifest["ccrs"])
    main_rows = []
    for ccr in ccrs:
        main_rows.extend(load_rows(study / "batches" / f"ccr-{str(float(ccr)).replace('.', 'p')}-main"))
    if any(row["model"] != "module-b" for row in main_rows):
        raise ValueError("the study must use module B for energy comparisons")

    base = dict(sigma=args.sigma, bias_amplitude=0.2, ema_lambda=0, beta=1,
                gamma=0, delta=0, deadline_k=1.2)
    n = manifest["graphs_per_ccr"]
    fig, ax = plt.subplots(figsize=(9, 5.5))
    plot_policy_lines(ax, main_rows, ccrs, POLICIES, "makespan", **base)
    ax.set_ylabel("Mean makespan (µs)")
    ax.set_title(f"Policy comparison · k=1.2 · bias ±0.2 · n={n} DAGs/CCR")
    ax.legend(ncol=2, fontsize=8)
    save(fig, output, "makespan-by-ccr", args.sigma, manifest["e_p_ratio"])

    fields = [("task_miss_rate", "Task miss rate"), ("dag_miss_rate", "DAG miss rate")]
    if manifest["e_p_ratio"] == 2:
        fields.insert(0, ("energy_total", "Energy (relative power × µs)"))
    fig, axes = plt.subplots(1, len(fields), figsize=(5.3 * len(fields), 5))
    for ax, (field, label) in zip(axes, fields):
        plot_policy_lines(ax, main_rows, ccrs, POLICIES, field, **base)
        ax.set_ylabel(label)
    axes[0].legend(ncol=2, fontsize=7)
    chart_name = "energy-deadline-by-ccr" if manifest["e_p_ratio"] == 2 else "deadline-by-ccr"
    title = "Energy and deadlines" if manifest["e_p_ratio"] == 2 else "Deadlines"
    fig.suptitle(f"{title} · k=1.2 · bias ±0.2 · n={n}")
    save(fig, output, chart_name, args.sigma, manifest["e_p_ratio"])

    fig, ax = plt.subplots(figsize=(9, 5.5))
    plot_policy_lines(ax, main_rows, ccrs, ABLATION, "speedup", offsets=True, **base)
    ax.axhline(1, color="black", linewidth=0.8)
    ax.set_ylabel("Mean paired speedup vs EFT")
    ax.set_title(f"PEFT ablation · bias ±0.2 · n={n}\n(horizontal offsets separate overlapping points)")
    ax.legend(fontsize=8)
    save(fig, output, "peft-ablation-by-ccr", args.sigma, manifest["e_p_ratio"])

    fig, ax = plt.subplots(figsize=(9, 5.5))
    plot_policy_lines(ax, main_rows, ccrs, POLICIES, "total_sched_us", **base)
    ax.set_ylabel("Offline planning + engine decisions (µs)")
    ax.set_title(f"Scheduling overhead · bias ±0.2 · n={n}")
    ax.legend(ncol=2, fontsize=8)
    save(fig, output, "scheduling-overhead-by-ccr", args.sigma, manifest["e_p_ratio"])

    for ccr in ccrs:
        label = str(float(ccr)).replace(".", "p")
        fig, ax = plt.subplots(figsize=(7.5, 5))
        for policy, title in (("dynamic-eft-wait", "EFT wait"), ("dynamic-peft-wait", "PEFT wait")):
            points = []
            for bias in (0, 0.2, 0.4):
                row = one(main_rows, ccr=ccr, sigma=args.sigma, bias_amplitude=bias,
                          ema_lambda=0.2, beta=1, gamma=0, delta=0, deadline_k=1.2,
                          policy=policy, variant="")
                points.append((float(row["mean_ema_ratio"]),
                               float(row["se_ema_ratio"]) if row["se_ema_ratio"] else math.nan))
            ax.errorbar((0, 0.2, 0.4), [p[0] for p in points], yerr=[p[1] for p in points],
                        marker="o", capsize=3, label=title)
        ax.axhline(1, color="black", linewidth=0.8)
        ax.set_xlabel("Bias amplitude (±)")
        ax.set_ylabel("Mean paired makespan ratio, EMA / no EMA")
        ax.set_title(f"EMA λ=0.2 · CCR {ccr} · n={n}")
        ax.grid(alpha=0.2)
        ax.legend()
        save(fig, output, f"ema-ccr-{label}", args.sigma, manifest["e_p_ratio"])

        deadline_rows = list(main_rows)
        for k in (1.1, 1.5):
            deadline_rows.extend(load_rows(study / "batches" / f"ccr-{label}-deadline-{k}"))
        fig, axes = plt.subplots(1, 2, figsize=(11, 4.8))
        for ax, field in zip(axes, ("task_miss_rate", "dag_miss_rate")):
            for bias in (0, 0.2, 0.4):
                points = [metric(one(deadline_rows, ccr=ccr, sigma=args.sigma, bias_amplitude=bias,
                                     ema_lambda=0, beta=1, gamma=0, delta=0, deadline_k=k,
                                     policy="static-heft", variant=""), field)
                          for k in (1.1, 1.2, 1.5)]
                ax.errorbar((1.1, 1.2, 1.5), [p[0] for p in points], yerr=[p[1] for p in points],
                            marker="o", capsize=3, label=f"bias ±{bias:g}")
            ax.set_xlabel("Deadline factor k")
            ax.set_ylabel("Task miss rate" if field == "task_miss_rate" else "DAG miss rate")
            ax.grid(alpha=0.2)
        axes[0].legend()
        fig.suptitle(f"Static HEFT deadlines · CCR {ccr} · n={n}")
        save(fig, output, f"deadline-ccr-{label}", args.sigma, manifest["e_p_ratio"])

    if 1 in ccrs:
        sensitivity = load_rows(study / "batches" / "ccr-1p0-ema-sensitivity")
        fig, axes = plt.subplots(1, 2, figsize=(11, 4.8), sharey=True)
        for ax, policy, title in zip(axes, ("dynamic-eft-wait", "dynamic-peft-wait"),
                                     ("EFT wait", "PEFT wait")):
            for bias in (0, 0.2, 0.4):
                points = [(1.0, 0.0)]
                for smoothing in (0.1, 0.2, 0.3):
                    source = main_rows if smoothing == 0.2 else sensitivity
                    row = one(source, ccr=1, sigma=args.sigma, bias_amplitude=bias,
                              ema_lambda=smoothing, beta=1, gamma=0, delta=0, deadline_k=1.2,
                              policy=policy, variant="")
                    points.append((float(row["mean_ema_ratio"]),
                                   float(row["se_ema_ratio"]) if row["se_ema_ratio"] else math.nan))
                ax.errorbar((0, 0.1, 0.2, 0.3), [p[0] for p in points], yerr=[p[1] for p in points],
                            marker="o", capsize=3, label=f"bias ±{bias:g}")
            ax.axhline(1, color="black", linewidth=0.8)
            ax.set_xlabel("EMA λ")
            ax.set_title(title)
            ax.grid(alpha=0.2)
        axes[0].set_ylabel("Mean paired makespan ratio, EMA / no EMA")
        axes[0].legend()
        fig.suptitle(f"EMA sensitivity · CCR 1 · n={n}")
        save(fig, output, "ema-sensitivity", args.sigma, manifest["e_p_ratio"])

    if 1 in ccrs and manifest["e_p_ratio"] == 2:
        beta_rows = load_rows(study / "batches" / "ccr-1p0-beta")
        betas = (0, 0.25, 0.5, 1, 1.5, 2)
        fig, axes = plt.subplots(1, 2, figsize=(10.5, 4.8))
        for ax, field, label in zip(axes, ("makespan", "energy_total"),
                                    ("Mean makespan (µs)", "Energy (relative power × µs)")):
            points = [metric(one(beta_rows, ccr=1, sigma=args.sigma, bias_amplitude=0.2,
                                 ema_lambda=0, beta=beta, gamma=0, delta=0, deadline_k=1.2,
                                 policy="weighted", variant="wait"), field) for beta in betas]
            ax.errorbar(betas, [p[0] for p in points], yerr=[p[1] for p in points],
                        marker="o", capsize=3)
            ax.set_xlabel("Energy weight β")
            ax.set_ylabel(label)
            ax.grid(alpha=0.2)
        fig.suptitle(f"Weighted wait · CCR 1 · bias ±0.2 · n={n}")
        save(fig, output, "beta-tradeoff", args.sigma, manifest["e_p_ratio"])
    if manifest.get("include_r0"):
        with (study / "analysis" / "juno_r0_summary.csv").open(encoding="utf-8", newline="") as file:
            sensitivity = list(csv.DictReader(file))
        policies = [("static-heft", "", "Static HEFT (recomputed)"),
                    ("dynamic-eft", "", "EFT (recomputed)"),
                    ("dynamic-eft-wait", "", "EFT wait (recomputed)"),
                    ("dynamic-peft-wait", "", "PEFT wait (recomputed)"),
                    ("weighted", "wait", "Weighted wait (rerun)")]
        fig, ax = plt.subplots(figsize=(9, 5.5))
        plot_policy_lines(ax, sensitivity, ccrs, policies, "energy_ratio", **base)
        ax.axhline(1, color="black", linewidth=0.8, linestyle="--")
        ax.set_ylabel("Paired total energy ratio (r0 / r2)")
        ax.set_title(f"Juno power sensitivity · β=1 · bias ±0.2 · n={n}")
        ax.legend(fontsize=8)
        save(fig, output, "juno-r0-energy-by-ccr", args.sigma, manifest["e_p_ratio"],
             "Juno r0 / r2 relative power")
        if 1 in ccrs:
            betas = (0, 0.25, 0.5, 1, 1.5, 2)
            fig, axes = plt.subplots(1, 2, figsize=(11, 4.8))
            for ax, field, label in zip(axes, ("makespan_ratio", "energy_ratio"),
                                        ("Paired makespan ratio (r0 / r2)",
                                         "Paired total energy ratio (r0 / r2)")):
                points = [metric(one(sensitivity, ccr=1, sigma=args.sigma, bias_amplitude=0.2,
                                     ema_lambda=0, beta=beta, gamma=0, delta=0, deadline_k=1.2,
                                     policy="weighted", variant="wait", r0_source="rerun"), field)
                          for beta in betas]
                ax.errorbar(betas, [p[0] for p in points], yerr=[p[1] for p in points],
                            marker="o", capsize=3)
                ax.axhline(1, color="black", linewidth=0.8, linestyle="--")
                ax.set_xlabel("Energy weight β")
                ax.set_ylabel(label)
                ax.grid(alpha=0.2)
            fig.suptitle(f"Weighted wait rerun · CCR 1 · bias ±0.2 · n={n}")
            save(fig, output, "juno-r0-weighted-beta", args.sigma, manifest["e_p_ratio"],
                 "Juno r0 / r2 relative power")
    figures = {
        "study_sha256": hashlib.sha256((study / "study.json").read_bytes()).hexdigest(),
        "plot_script_sha256": script_hash,
        "matplotlib_version": matplotlib.__version__,
        "sigma": args.sigma,
        "outputs": sorted(path.name for path in output.iterdir()),
    }
    (output / "figures.json").write_text(json.dumps(figures, indent=2) + "\n", encoding="utf-8")
    print("Charts:", output)


if __name__ == "__main__":
    main()

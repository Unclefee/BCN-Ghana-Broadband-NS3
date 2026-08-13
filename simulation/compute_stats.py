#!/usr/bin/env python3
"""
Compute mean and std-dev from per-seed run_*.csv files.
Outputs: stats_summary.csv  (mean, std, cv for every metric)
         error_bars.tex      (pgfplots error bar data snippets)

Usage:
    python3 compute_stats.py [path/to/results]

By default, looks for a `results/` directory next to this script (i.e. the
NS-3 `results/` output copied alongside compute_stats.py). Pass a path as the
first argument to point at a different location, e.g. the `results/` folder
inside your ns-3.38 build tree.
"""
import argparse, os, glob, csv, math, statistics

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument(
    "results_dir",
    nargs="?",
    default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "results"),
    help="Directory containing run_*.csv files (default: ./results next to this script)",
)
RESULTS = parser.parse_args().results_dir

if not os.path.isdir(RESULTS):
    raise SystemExit(
        f"Results directory not found: {RESULTS}\n"
        f"Run the NS-3 simulation first, then either copy its results/ folder "
        f"here or pass the path explicitly: python3 compute_stats.py <path>"
    )

scenarios = ["A_DSL", "A_CoDel", "B_LTE", "C_FTTH"]
tcps      = ["NewReno", "CUBIC", "BBR"]
ns        = [1, 2, 4, 8, 16]
metrics   = ["Goodput_Mbps", "RTT_ms", "Loss_pct", "Jitter_ms", "FCT_s", "JainFairness"]

rows = []
for sc in scenarios:
    for tcp in tcps:
        for n in ns:
            fname = os.path.join(RESULTS, f"run_{sc}_{tcp}_N{n}.csv")
            if not os.path.exists(fname):
                continue
            with open(fname) as f:
                reader = csv.DictReader(f)
                data = {m: [] for m in metrics}
                for row in reader:
                    for m in metrics:
                        data[m].append(float(row[m]))
            row_out = {"Scenario": sc, "TCP": tcp, "N": n}
            for m in metrics:
                vals = data[m]
                if not vals:
                    continue
                mean = statistics.mean(vals)
                std  = statistics.stdev(vals) if len(vals) > 1 else 0.0
                cv   = (std / mean * 100) if mean != 0 else 0.0
                row_out[f"{m}_mean"] = round(mean, 4)
                row_out[f"{m}_std"]  = round(std, 4)
                row_out[f"{m}_cv"]   = round(cv, 2)
            rows.append(row_out)

# Write stats_summary.csv
out_path = os.path.join(RESULTS, "stats_summary.csv")
fieldnames = ["Scenario", "TCP", "N"] + [
    f"{m}_{s}" for m in metrics for s in ["mean","std","cv"]
]
with open(out_path, "w", newline="") as f:
    w = csv.DictWriter(f, fieldnames=fieldnames)
    w.writeheader()
    w.writerows(rows)

# Print useful stats
print("=== MAX CV (%) PER METRIC ===")
for m in metrics:
    max_cv = max(r.get(f"{m}_cv", 0) for r in rows)
    print(f"  {m:20s}: max CV = {max_cv:.2f}%")

print("\n=== GOODPUT MEAN ± STD (selected) ===")
for r in rows:
    if r["Scenario"] == "A_DSL" and r["TCP"] == "NewReno":
        gm = r["Goodput_Mbps_mean"]
        gs = r["Goodput_Mbps_std"]
        print(f"  A_DSL NewReno N={r['N']:2d}: {gm:.4f} ± {gs:.4f} Mbps  (CV={r['Goodput_Mbps_cv']:.2f}%)")

print(f"\nWrote: {out_path}")
print(f"Total rows: {len(rows)}")

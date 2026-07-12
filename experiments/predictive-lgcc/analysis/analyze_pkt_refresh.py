#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Metrics + manuscript table bodies for the refreshed packet-level runs."""
import glob

import numpy as np
import pandas as pd

OUT = "results/pkt_refresh"
FIGDIR = ("/mnt/c/Users/pteym/OneDrive - USN/Research/Paper writing/LGCC 6G/"
          "ToN_submission_working_2026-06-03/manuscript/figures")


def run_metrics(path):
    df = pd.read_csv(path)
    w = df[df.time >= 1.0]
    goodput = w.aggregate_rate.mean() / 1e6
    p999 = w.queue_delay.quantile(0.999) * 1000
    blk = df[df.blockage == 1]
    peaks = []
    lead = 0.0
    if len(blk):
        t = blk.time.to_numpy()
        splits = np.where(np.diff(t) > 0.002)[0]
        starts = [t[0]] + list(t[splits + 1])
        ends = list(t[splits]) + [t[-1]]
        for s, e in zip(starts, ends):
            win = df[(df.time >= s - 0.001) & (df.time <= e + 0.005)]
            peaks.append(win.queue_delay.max() * 1000)
        pre = df[df.time < starts[0]]
        capmax = pre.carrying_capacity.max()
        low = pre[pre.carrying_capacity < 0.9 * capmax]
        if len(low):
            # Operative pre-drain = the final contiguous low-cap stretch
            # before onset (earlier stretches are false drains that
            # released) -- and it only counts if it HOLDS to the onset.
            t = low.time.to_numpy()
            gaps = np.where(np.diff(t) > 0.002)[0]
            segStart = t[gaps[-1] + 1] if len(gaps) else t[0]
            holds = (starts[0] - t[-1]) < 0.002
            lead = (starts[0] - segStart) * 1000 if holds else 0.0
    return goodput, p999, peaks, lead


def agg(pattern):
    rows = []
    for p in sorted(glob.glob(pattern)):
        g, q, peaks, lead = run_metrics(p)
        rows.append((g, q, max(peaks) if peaks else 0.0, lead))
    a = np.array(rows)
    return a, len(rows)


print("=== S1 deterministic (table tab:pkt_s1 rows) ===")
for key, label in [("s1_lgccp", "LGCC-P (tau=5ms)"), ("s1_lgccr", "LGCC-R"),
                   ("s1_cubic", "CUBIC"), ("s1_bbr", "BBR")]:
    g, q, peaks, lead = run_metrics(f"{OUT}/{key}.csv")
    print(f"{label:<18} goodput {g/1000:.2f} Gbps  first-peak {peaks[0]:.2f} ms  "
          f"3-event max {max(peaks):.2f} ms  p99.9 {q:.2f} ms  lead {lead:.1f} ms")

print("\n=== tau sweep (tab:pkt_tau_sweep rows) ===")
g, q, peaks, _ = run_metrics(f"{OUT}/s1_lgccr.csv")
print(f"tau=0  goodput {g/1000:.3f}  first {peaks[0]:.2f}  max {max(peaks):.2f}")
for T in ["0.001", "0.002", "0.003", "0.004", "0.005"]:
    g, q, peaks, _ = run_metrics(f"{OUT}/tau_{T}.csv")
    print(f"tau={float(T)*1000:.0f}ms goodput {g/1000:.3f}  first {peaks[0]:.2f}  "
          f"max {max(peaks):.2f}")

print("\n=== randomized 20-seed (stochastic + predictor tables) ===")
stoch_rows = []
pred_rows = []
labels = {
    "lgcc-p": ("LGCC-P", "Oracle LGCC-P"),
    "learned": (None, "GRU LGCC-P"),
    "sensing": (None, "Sensing LGCC-P"),
    "lgcc-r": ("LGCC-R", "LGCC-R"),
    "cubic": ("CUBIC", "CUBIC"),
    "bbr": ("BBR", "BBR\\,v1"),
}
for key in ["lgcc-p", "learned", "sensing", "lgcc-r", "cubic", "bbr"]:
    a, n = agg(f"{OUT}/rnd_{key}_s*.csv")
    m, s = a.mean(axis=0), a.std(axis=0)
    print(f"{key:<8} n={n:2d}  goodput {m[0]:.1f}±{s[0]:.1f}  "
          f"p99.9 {m[1]:.2f}±{s[1]:.2f}  peak {m[2]:.2f}±{s[2]:.2f}  "
          f"lead {m[3]:.2f}±{s[3]:.2f}")
    sl, pl = labels[key]
    row_s = (f"{sl} & {n} & {m[0]:.1f} $\\pm$ {s[0]:.1f} & "
             f"{m[1]:.2f} $\\pm$ {s[1]:.2f} & {m[2]:.2f} $\\pm$ {s[2]:.2f} \\\\"
             if sl else None)
    row_p = (f"{pl} & {n} & {m[0]:.1f} $\\pm$ {s[0]:.1f} & "
             f"{m[1]:.2f} $\\pm$ {s[1]:.2f} & {m[2]:.2f} $\\pm$ {s[2]:.2f} & "
             f"{m[3]:.2f} $\\pm$ {s[3]:.2f} \\\\")
    if row_s:
        stoch_rows.append(row_s)
    pred_rows.append(row_p)

with open(f"{FIGDIR}/table_pkt_stochastic.tex", "w") as f:
    f.write("\\begin{tabular}{lrrrr}\n\\toprule\n"
            "Algorithm & Runs & Goodput (Mb/s) & p99.9 delay (ms) & "
            "Peak blockage delay (ms) \\\\\n\\midrule\n")
    f.write("\n".join(stoch_rows))
    f.write("\n\\bottomrule\n\\end{tabular}\n")

with open(f"{FIGDIR}/table_pkt_predictor.tex", "w") as f:
    f.write("\\begin{tabular}{lrrrrr}\n\\toprule\n"
            "Algorithm & Runs & Goodput (Mb/s) & p99.9 delay (ms) & "
            "Peak blockage delay (ms) & Pre-drain lead (ms) \\\\\n\\midrule\n")
    f.write("\n".join(pred_rows))
    f.write("\n\\bottomrule\n\\end{tabular}\n")

print("\nwrote table_pkt_stochastic.tex / table_pkt_predictor.tex")

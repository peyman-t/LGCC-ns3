#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Analyze the targeted post-review simulation extensions.

Generates:
  - E6 high-N marking/guard isolation
  - E7 30-s split-TCP fairness robustness
  - E8 relay stress summary
"""
import argparse
import re
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd


CAP_CLAMP = 0.99
OI = ["#0072B2", "#E69F00", "#009E73", "#D55E00", "#CC79A7"]
plt.rcParams.update({
    "font.family": "serif", "font.size": 6.5, "axes.labelsize": 7,
    "legend.fontsize": 5.5, "xtick.labelsize": 6, "ytick.labelsize": 6,
    "axes.grid": True, "grid.alpha": 0.3,
})


def ms(values):
    a = np.asarray(values, dtype=float)
    return a.mean(), a.std(ddof=1) if len(a) > 1 else 0.0


def savefig(fig, out, name):
    fig.tight_layout(pad=0.45)
    fig.savefig(out / f"{name}.pdf")
    fig.savefig(out / f"{name}.png", dpi=300)
    plt.close(fig)


def write_table(out, name, spec, header, rows):
    body = [f"\\begin{{tabular}}{{{spec.strip('{}')}}}", "\\toprule", header, "\\midrule"]
    body.extend(rows)
    body.extend(["\\bottomrule", "\\end{tabular}"])
    (out / f"{name}.tex").write_text("\n".join(body) + "\n", encoding="utf-8")


def highn(root, out):
    records = []
    labels = {
        "bern_prod": ("Bernoulli", "on"),
        "periodic_prod": ("periodic", "on"),
        "bern_noguard": ("Bernoulli", "off"),
        "periodic_noguard": ("periodic", "off"),
    }
    for n in (10, 20):
        for cfg, (marking, guards) in labels.items():
            utils, pstds, app, back, wins = [], [], [], [], []
            for path in sorted((root / "highn").glob(f"n{n}_{cfg}_r[1-5].csv")):
                df = pd.read_csv(path)
                w = df[df.time >= 7.0]
                utils.append(w.aggregate_rate.mean() / 1e9 * 100)
                diag = pd.read_csv(path.with_name(path.stem + "_diag.csv"))
                med = diag.groupby("flow").k_mbps.median()
                term = diag[(diag.flow.isin(med.nlargest(n).index)) & (diag.time >= 7.0)]
                pstds.append(term.p_hat.std())
                app.append(term.app_guard.mean() * 100)
                back.append(term.backoff_guard.mean() * 100)
                wins.append(term.window_bytes.median())
            u, us = ms(utils)
            records.append(dict(n=n, cfg=cfg, marking=marking, guards=guards,
                                util=u, util_sd=us, pstd=np.mean(pstds),
                                app=np.mean(app), back=np.mean(back),
                                window=np.median(wins)))

    rows = []
    for r in records:
        rows.append(f"{r['n']} & {r['marking']} & {r['guards']} & "
                    f"${r['util']:.1f}\\pm{r['util_sd']:.1f}$ & "
                    f"${r['pstd']:.3f}$ & ${r['window']:.0f}$ & "
                    f"${r['app']:.2f}/{r['back']:.2f}$ \\\\")
    write_table(out, "tablec_highn_diagnostic", "{rllrrrr}",
                "$N$ & marking & guards & Util. & $\\sigma(\\hat p)$ & "
                r"window B & clamp \% \\" , rows)

    prod = [r for r in records if r["guards"] == "on"]
    fig, axes = plt.subplots(1, 2, figsize=(3.35, 1.65))
    x = np.arange(2)
    width = 0.34
    for j, (cfg, label, color) in enumerate((("bern_prod", "Bernoulli", OI[0]),
                                             ("periodic_prod", "periodic", OI[1]))):
        pts = [next(r for r in prod if r["n"] == n and r["cfg"] == cfg)
               for n in (10, 20)]
        axes[0].bar(x + (j - .5) * width, [p["util"] for p in pts], width,
                    yerr=[p["util_sd"] for p in pts], capsize=2,
                    label=label, color=color)
        axes[1].bar(x + (j - .5) * width, [p["pstd"] for p in pts], width,
                    label=label, color=color)
    for ax in axes:
        ax.set_xticks(x)
        ax.set_xticklabels(["10", "20"])
        ax.set_xlabel("flows $N$")
    axes[0].set_ylabel("utilization (%)")
    axes[0].set_ylim(75, 100)
    axes[1].set_ylabel(r"within-run $\sigma(\hat p)$")
    axes[1].legend(loc="upper left")
    savefig(fig, out, "figc6_highn")
    return records


def fairness(root, out):
    records = []
    times = np.array([7.5, 12.5, 17.5, 22.5, 27.5])
    evolution = {}
    for tcp in ("cubic", "bbr"):
        for scen in ("steady", "stochastic"):
            jains_by_window, alive_by_window = [], []
            final_utils, final_jains, final_alive = [], [], []
            for path in sorted((root / "fairness").glob(f"{tcp}_{scen}_r*.csv")):
                df = pd.read_csv(path)
                flows = [c for c in df.columns if c.startswith("flow") and c.endswith("_rate")]
                run_j, run_alive = [], []
                for start in (5, 10, 15, 20, 25):
                    w = df[(df.time >= start) & (df.time < start + 5)]
                    means = np.array([w[c].mean() for c in flows])
                    alive = means.sum() > 1e7  # 1% of the nominal 1-Gb/s link
                    denom = len(means) * np.sum(means ** 2)
                    run_j.append(means.sum() ** 2 / denom if alive and denom > 0 else np.nan)
                    run_alive.append(alive)
                jains_by_window.append(run_j)
                alive_by_window.append(run_alive)
                w = df[df.time >= 25]
                final_utils.append((w.aggregate_rate / w.link_capacity).mean() * 100)
                final_alive.append(run_alive[-1])
                if run_alive[-1]:
                    final_jains.append(run_j[-1])
            ja = np.asarray(jains_by_window, dtype=float)
            aa = np.asarray(alive_by_window, dtype=float)
            evolution[(tcp, scen)] = (np.nanmedian(ja, axis=0), aa.mean(axis=0))
            u, us = ms(final_utils)
            j, js = ms(final_jains) if final_jains else (np.nan, np.nan)
            records.append(dict(tcp=tcp, scen=scen, util=u, util_sd=us,
                                jain=j, jain_sd=js, alive=sum(final_alive)))

    rows = []
    for r in records:
        jtxt = f"${r['jain']:.2f}\\pm{r['jain_sd']:.2f}$" if np.isfinite(r["jain"]) else "--"
        rows.append(f"{r['tcp'].upper()} & {r['scen']} & "
                    f"${r['util']:.1f}\\pm{r['util_sd']:.1f}$ & {jtxt} & "
                    f"{r['alive']}/10 \\\\")
    write_table(out, "tablec_longrun_fairness", "{llrrr}",
                r"split TCP & condition & Util. & Jain (live) & live at 30 s \\" , rows)

    fig, axes = plt.subplots(1, 2, figsize=(3.35, 1.65))
    styles = {
        ("cubic", "steady"): (OI[0], "-", "CUBIC steady"),
        ("cubic", "stochastic"): (OI[0], "--", "CUBIC blockage"),
        ("bbr", "steady"): (OI[1], "-", "BBRv1 steady"),
        ("bbr", "stochastic"): (OI[1], "--", "BBRv1 blockage"),
    }
    for key, (color, ls, label) in styles.items():
        medj, alive = evolution[key]
        axes[0].plot(times, medj, color=color, ls=ls, marker="o", ms=2, label=label)
        axes[1].plot(times, alive, color=color, ls=ls, marker="o", ms=2, label=label)
    axes[0].set_ylabel("median Jain (live runs)")
    axes[0].set_ylim(0, 1.02)
    axes[1].set_ylabel("fraction of live runs")
    axes[1].set_ylim(0, 1.05)
    for ax in axes:
        ax.set_xlabel("window midpoint (s)")
    axes[1].legend(loc="lower left")
    savefig(fig, out, "figc7_fairness")
    return records


def relay(root, out):
    rows_raw = []
    for path in sorted((root / "relay").glob("*.csv")):
        m = re.match(r"l([23])_d([0-9.]+)_b([0-9]+)_r([0-9]+)", path.stem)
        loops, duration, level = int(m.group(1)), float(m.group(2)), int(m.group(3))
        df = pd.read_csv(path)
        pre = df[(df.time >= 1.5) & (df.time < 1.9)]
        event = df[(df.time >= 1.9) & (df.time <= 3.2)]
        if loops == 2:
            base = pre.relay_backlog.mean() / 1e6
            peak = event.relay_backlog.max() / 1e6
            qmax = (event.queue_delay * 1000).max()
        else:
            base = max(pre.backlog1.mean(), pre.backlog2.mean()) / 1e6
            peak = max(event.backlog1.max(), event.backlog2.max()) / 1e6
            qmax = max((event.q1_delay * 1000).max(), (event.q2_delay * 1000).max())
        rows_raw.append(dict(loops=loops, duration=duration, level=level,
                             peak=peak, increment=peak-base, qmax=qmax))
    df = pd.DataFrame(rows_raw)
    rows = []
    for loops in (2, 3):
        d = df[df.loops == loops]
        rows.append(f"{loops} & $10$--$100$ & $50$--$0.1$ & "
                    f"${d.peak.max():.2f}$ & ${d.increment.max():.2f}$ & "
                    f"${d.qmax.max():.2f}$ \\\\")
    write_table(out, "tablec_relay_stress", "{rrrrrr}",
                r"loops & outage ms & residual \% & peak MB & increment MB & Qmax ms \\" , rows)
    return df


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--extension", required=True)
    ap.add_argument("--figdir", required=True)
    args = ap.parse_args()
    root = Path(args.extension)
    out = Path(args.figdir)
    out.mkdir(parents=True, exist_ok=True)
    h = highn(root, out)
    f = fairness(root, out)
    r = relay(root, out)
    print("E6 high-N rows:")
    for x in h: print(x)
    print("E7 fairness rows:")
    for x in f: print(x)
    print("E8 relay maxima:")
    print(r.groupby("loops")[["peak", "increment", "qmax"]].max())


if __name__ == "__main__":
    main()

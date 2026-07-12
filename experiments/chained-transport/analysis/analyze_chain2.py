#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Analysis for the chained-transport paper: metrics, table bodies, figures.

Usage: python3 analyze_chain2.py --results ns-3-dev/results/chain2 \
          --figdir /path/to/manuscript/figures
"""
import argparse
import glob
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

plt.rcParams.update({
    "font.family": "serif",
    "font.size": 8, "axes.labelsize": 8, "axes.titlesize": 8.5,
    "legend.fontsize": 6.5, "xtick.labelsize": 7, "ytick.labelsize": 7,
    "figure.dpi": 300, "savefig.dpi": 300, "savefig.bbox": "tight",
    "lines.linewidth": 0.9, "lines.markersize": 3,
    "axes.grid": True, "grid.alpha": 0.3,
})
OI = ["#0072B2", "#E69F00", "#009E73", "#D55E00", "#CC79A7", "#56B4E9", "#000000"]

ALPHA = np.log(5) / np.log(10)
CAP_CLAMP = 0.99
WIN = (1.5, 8.4)  # E1 analysis window (matches the companion paper)
EXTENSION = None


def savefig(fig, figdir, name):
    fig.savefig(os.path.join(figdir, name + ".pdf"))
    fig.savefig(os.path.join(figdir, name + ".png"), dpi=300)
    plt.close(fig)
    print("wrote", name)


def ms(vals, ddof=1):
    a = np.asarray([v for v in vals if np.isfinite(v)], dtype=float)
    if a.size == 0:
        return np.nan, np.nan
    return a.mean(), (a.std(ddof=ddof) if a.size > 1 else 0.0)


# ---------------- E1: isolation ----------------
def e1_metrics(path):
    df = pd.read_csv(path)
    w = df[(df.time >= WIN[0]) & (df.time <= WIN[1])]
    util = (w.aggregate_rate / w.link_capacity).clip(upper=1.5).mean() * 100
    qms = w.queue_delay * 1000.0
    # Relay-backlog delay equivalent: sampled relay-held bytes divided by
    # current bottleneck rate.  This is an occupancy proxy, not a sojourn time.
    relay_ms = (w.relay_backlog * 8.0 / w.link_capacity) * 1000.0
    path_ms = qms + relay_ms  # combined occupancy proxy in time units
    flows = [c for c in df.columns if c.startswith("flow") and c.endswith("_rate")]
    means = np.array([w[f].mean() for f in flows])
    s2 = (means ** 2).sum()
    jain = means.sum() ** 2 / (len(means) * s2) if s2 > 0 else np.nan
    return dict(util=util, q_mean=qms.mean(), q_p99=qms.quantile(0.99),
                relay_p99=relay_ms.quantile(0.99), path_p99=path_ms.quantile(0.99),
                jain=jain)


def run_e1(R, figdir, lines):
    cfgs = [("e2e_cubic", "CUBIC (e2e)"),
            ("split_cubic", "Split CUBIC"),
            ("e2e_bbr", "BBR\\,v1 (e2e)"),
            ("split_bbr", "Split BBR\\,v1"),
            ("chain_lgcc", "Chained LGCC")]
    print("\n=== E1: isolation (stochastic blockage, window [1.5,8.4] s) ===")
    rows = []
    for key, label in cfgs:
        ms_rows = [e1_metrics(p) for p in sorted(glob.glob(f"{R}/e1/{key}_s*.csv"))]
        if not ms_rows:
            print(f"  {key}: NO FILES")
            continue
        agg = {k: ms([r[k] for r in ms_rows]) for k in ms_rows[0]}
        n = len(ms_rows)
        print(f"  {key:12s} n={n:2d} util {agg['util'][0]:5.1f}+-{agg['util'][1]:.1f}  "
              f"qp99 {agg['q_p99'][0]:6.2f}+-{agg['q_p99'][1]:.2f}  "
              f"relay_p99 {agg['relay_p99'][0]:7.2f}+-{agg['relay_p99'][1]:.2f}  "
              f"path_p99 {agg['path_p99'][0]:7.2f}+-{agg['path_p99'][1]:.2f}  "
              f"jain {agg['jain'][0]:.3f}")
        rows.append((label, agg, n))
        lines.append(
            f"{label} & ${agg['util'][0]:.1f}\\pm{agg['util'][1]:.1f}$ & "
            f"${agg['q_p99'][0]:.1f}\\pm{agg['q_p99'][1]:.1f}$ & "
            f"${agg['relay_p99'][0]:.1f}\\pm{agg['relay_p99'][1]:.1f}$ & "
            f"${agg['path_p99'][0]:.1f}\\pm{agg['path_p99'][1]:.1f}$ & "
            f"${agg['jain'][0]:.2f}$ \\\\")

    # Figure: grouped component p99s.  Do not stack them: a sum of separately
    # averaged p99s is not the p99 of the combined proxy reported in the table.
    fig, ax = plt.subplots(figsize=(3.15, 1.9))
    labels = ["CUBIC\n(e2e)", "CUBIC\n(split)", "BBRv1\n(e2e)",
              "BBRv1\n(split)", "LGCC\n(chain)"][:len(rows)]
    q = [r[1]["q_p99"][0] for r in rows]
    rl = [r[1]["relay_p99"][0] for r in rows]
    x = np.arange(len(rows))
    width = 0.36
    ax.bar(x - width / 2, q, width, label="bottleneck queue", color=OI[0])
    ax.bar(x + width / 2, rl, width, label="relay equivalent", color=OI[1])
    ax.set_xticks(x)
    ax.set_xticklabels(labels, fontsize=6)
    ax.set_ylabel("standing delay (ms)")
    ax.set_yscale("log")
    ax.set_ylim(0.005, 500)
    ax.legend()
    savefig(fig, figdir, "figc2_isolation")
    return rows


# ---------------- E2: scaling ----------------
def conv_time(df, N, c=1e9, tol=0.10, hold=0.10):
    """Earliest t (s) after the last flow start where all per-flow rates stay
    within tol of the implemented 0.99*c/N target for a hold period."""
    flows = [f"flow{i}_rate" for i in range(N)]
    if not all(f in df.columns for f in flows):
        flows = [f"lgcc{i}_rate" for i in range(N)]
    tgt = CAP_CLAMP * c / N
    ok = np.ones(len(df), dtype=bool)
    for f in flows:
        r = df[f].rolling(25, center=True, min_periods=1).mean().to_numpy()
        ok &= (r > (1 - tol) * tgt) & (r < (1 + tol) * tgt)
    t = df.time.to_numpy()
    start = 0.01 + 0.1 * (N - 1)  # last flow start (stagger 0.1)
    holdn = int(hold / max(1e-9, t[1] - t[0]))
    idx = np.where(ok)[0]
    run = 0
    for i in range(len(df)):
        run = run + 1 if ok[i] else 0
        if run >= holdn and t[i] >= start:
            return t[i - holdn + 1] - start
    return np.nan


def run_e2(R, figdir, lines):
    print("\n=== E2: scaling (steady state; p_hat vs p*(N); convergence) ===")
    marks = []
    for L, pref in ((2, "l2"), (3, "l3")):
        for N in (2, 5, 10, 20):
            paths = sorted(glob.glob(f"{R}/e2/{pref}_n{N}_r*.csv"))
            paths = [p for p in paths if "diag" not in p]
            if EXTENSION:
                extra = sorted(glob.glob(f"{EXTENSION}/e2/{pref}_n{N}_r*.csv"))
                extra = [p for p in extra if "diag" not in p]
                # L3 was rerun for seeds 1-10 to add diagnostics; use that
                # coherent set. L2 extension files are the new seeds 6-10.
                paths = extra if L == 3 and extra else paths + extra
            if not paths:
                continue
            utils, jains, convs, phats = [], [], [], []
            for p in paths:
                df = pd.read_csv(p)
                w = df[df.time >= 3.0]
                utils.append(w.aggregate_rate.mean() / 1e9 * 100)
                fl = [c for c in df.columns if c.endswith("_rate") and c.startswith("flow")]
                m = np.array([w[f].mean() for f in fl])
                jains.append(m.sum() ** 2 / (len(m) * (m ** 2).sum()))
                convs.append(conv_time(df, N))
                dpath = p.replace(".csv", "_diag.csv")
                if os.path.exists(dpath):
                    d = pd.read_csv(dpath)
                    d.columns = [c.strip() for c in d.columns]
                    med = d.groupby("flow").k_mbps.median()
                    # Each runner logs every loop. The terminal-loop sockets
                    # are the N instances with the largest carrying caps.
                    terminal_flows = med.nlargest(N).index
                    # The paper reports the final second of each trace.
                    late = d[(d.flow.isin(terminal_flows)) &
                             (d.time >= d.time.max() - 1.0)]
                    if len(late):
                        phats.append(late.p_hat.mean())
            pstar = 1 - (1 / N) ** ALPHA
            u, us = ms(utils)
            j, js = ms(jains)
            cv, cvs = ms(convs)
            ph, phs = ms(phats)
            print(f"  L={L} N={N:2d}: util {u:5.1f}+-{us:.1f}  jain {j:.3f}  "
                  f"conv {cv*1000 if np.isfinite(cv) else float('nan'):6.0f}+-{(cvs*1000) if np.isfinite(cvs) else 0:4.0f} ms  "
                  f"p_hat {ph:.3f}+-{phs:.3f} vs p*={pstar:.3f}")
            marks.append((L, N, pstar, ph, phs, cv, u, us, j))
            lines.append(
                f"{L} & {N} & ${pstar:.3f}$ & " +
                (f"${ph:.3f}$" if np.isfinite(ph) else "--") +
                f" & ${u:.1f}\\pm{us:.1f}$ & ${j:.3f}$ & " +
                (f"${cv*1000:.0f}\\pm{cvs*1000:.0f}$" if np.isfinite(cv) else "--") + " \\\\")

    # Figure: p_hat vs p*(N) and convergence times
    fig, axes = plt.subplots(1, 2, figsize=(3.35, 1.55))
    Ns = np.linspace(1.5, 22, 200)
    axes[0].plot(Ns, 1 - (1 / Ns) ** ALPHA, "k--", lw=0.8,
                 label=r"$p^{\star}(N)=1-(1/N)^{\alpha}$")
    for L, marker, color in ((2, "o", OI[0]), (3, "s", OI[3])):
        pts = [(N, ph, phs) for (Li, N, ps, ph, phs, cv, u, us, j) in marks
               if Li == L and np.isfinite(ph)]
        if pts:
            axes[0].errorbar([m[0] for m in pts], [m[1] for m in pts],
                             yerr=[m[2] for m in pts], fmt=marker, color=color,
                             capsize=2, label=f"measured ({L}-loop)")
    axes[0].set_xlabel("flows $N$")
    axes[0].set_ylabel(r"marking $\hat{p}$")
    axes[0].set_xscale("log")
    axes[0].set_xticks([2, 5, 10, 20])
    axes[0].set_xticklabels(["2", "5", "10", "20"])
    axes[0].legend(loc="lower right", fontsize=5, handlelength=1.5,
                   borderpad=0.25, labelspacing=0.25)
    for L, mk, col in ((2, "o", OI[0]), (3, "s", OI[3])):
        pts = [(N, cv) for (Li, N, ps, ph, phs, cv, u, us, j) in marks
               if Li == L and np.isfinite(cv)]
        if pts:
            axes[1].plot([p[0] for p in pts], [1000 * p[1] for p in pts],
                         mk + "-", color=col, label=f"{L}-loop")
    axes[1].set_xlabel("flows $N$")
    axes[1].set_ylabel("convergence (ms)")
    axes[1].set_xscale("log")
    axes[1].set_xticks([2, 5, 10, 20])
    axes[1].set_xticklabels(["2", "5", "10", "20"])
    axes[1].legend(loc="lower right", fontsize=5, handlelength=1.5,
                   borderpad=0.25, labelspacing=0.25)
    savefig(fig, figdir, "figc3_scaling")


# ---------------- E3: coexistence ----------------
def run_e3(R, figdir, lines):
    print("\n=== E3: coexistence (5 LGCC + 5 cross) ===")
    for key, label in (("coex_proxy_cubic", "native, CUBIC"),
                       ("coex_red_cubic", "RED, CUBIC"),
                       ("coex_red_bbr", "RED, BBR\\,v1$^{\\dagger}$")):
        Ls, Cs, Js, Qs = [], [], [], []
        for p in sorted(glob.glob(f"{R}/e3/{key}_r*.csv")):
            df = pd.read_csv(p)
            w = df[df.time >= 2.5]
            Ls.append(w.lgcc_rate.mean() / 1e6)
            Cs.append(w.cross_rate.mean() / 1e6)
            Js.append(w.jain_all.mean())
            Qs.append((w.queue_delay * 1000).quantile(0.99))
        lm, ls = ms(Ls)
        cm, cs = ms(Cs)
        jm, js = ms(Js)
        qm, qs = ms(Qs)
        print(f"  {key:18s} n={len(Ls):2d}  lgcc {lm:6.1f}+-{ls:.1f}  cross {cm:6.1f}+-{cs:.1f}  "
              f"jain_all {jm:.3f}  qp99 {qm:.2f}+-{qs:.2f} ms")
        if key == "coex_red_bbr":
            # Highly non-Gaussian across runs: report median [IQR] and per-run
            # points; the text describes the regimes.
            lmed, l25, l75 = np.percentile(Ls, [50, 25, 75])
            cmed, c25, c75 = np.percentile(Cs, [50, 25, 75])
            print("    per-run (lgcc/cross Mb/s): " +
                  "  ".join(f"{a:.0f}/{b:.0f}" for a, b in zip(Ls, Cs)))
            lines.append(
                f"{label} & ${lmed:.0f}$ [{l25:.0f},{l75:.0f}] & "
                f"${cmed:.0f}$ [{c25:.0f},{c75:.0f}] & "
                f"${jm:.3f}\\pm{js:.3f}$ & ${qm:.2f}\\pm{qs:.2f}$ \\\\")
        else:
            lines.append(f"{label} & ${lm:.0f}\\pm{ls:.0f}$ & ${cm:.0f}\\pm{cs:.0f}$ & "
                         f"${jm:.3f}\\pm{js:.3f}$ & ${qm:.2f}\\pm{qs:.2f}$ \\\\")

    # Figure: representative time series (run 1) for the two CUBIC configs
    fig, axes = plt.subplots(1, 2, figsize=(3.15, 1.5), sharey=True)
    for ax, key, title in ((axes[0], "coex_proxy_cubic", "(a) native marking"),
                           (axes[1], "coex_red_cubic", "(b) shared RED")):
        p = f"{R}/e3/{key}_r1.csv"
        if os.path.exists(p):
            df = pd.read_csv(p)
            t = df.time.to_numpy()
            ax.plot(t, (df.lgcc_rate.rolling(25, center=True).mean() / 1e6).to_numpy(),
                    color=OI[0], ls="-", label="chained LGCC (5)")
            ax.plot(t, (df.cross_rate.rolling(25, center=True).mean() / 1e6).to_numpy(),
                    color=OI[3], ls=(0, (4, 2)), label="e2e CUBIC (5)")
        ax.set_xlabel("time (s)")
        ax.set_title(title)
    axes[0].set_ylabel("class goodput (Mb/s)")
    axes[0].legend()
    savefig(fig, figdir, "figc4_coexistence")


# ---------------- E4: churn ----------------
def run_e4(R, figdir, lines):
    print("\n=== E4: churn (6 -> 3 at t=3..3.3, +3 at t=5..5.3) ===")
    c = 1e9
    reeq_stop, reeq_join = [], []
    util_min_stop, util_min_join = [], []
    for p in sorted(glob.glob(f"{R}/e4/churn_r*.csv")):
        df = pd.read_csv(p)
        cols = [col for col in df.columns
                if col.startswith("lgcc") and col.endswith("_rate") and col != "lgcc_rate"]

        def settle(after, active_cols, N, deadline):
            tgt = CAP_CLAMP * c / N
            w = df[(df.time > after) & (df.time < deadline)]
            ok = np.ones(len(w), dtype=bool)
            for f in active_cols:
                r = w[f].rolling(25, center=True, min_periods=1).mean().to_numpy()
                ok &= (r > 0.85 * tgt) & (r < 1.15 * tgt)
            t = w.time.to_numpy()
            run = 0
            holdn = 100  # 100 ms at 1 ms logging
            for i in range(len(w)):
                run = run + 1 if ok[i] else 0
                if run >= holdn:
                    return t[i - holdn + 1] - after
            return np.nan

        # After last departure: flows 0-2 target the implemented 0.99*c/3.
        reeq_stop.append(settle(3.3, cols[0:3], 3, 5.0))
        # After last join: flows 0-2 + 6-8 target the implemented 0.99*c/6.
        reeq_join.append(settle(5.3, cols[0:3] + cols[6:9], 6, 8.0))
        # utilization dips across the transition windows (100-ms rolling mean)
        roll = (df.lgcc_rate.rolling(100, center=True).mean() / 1e9).to_numpy()
        t = df.time.to_numpy()
        stop_win = (t >= 2.9) & (t <= 4.5)
        join_win = (t >= 4.9) & (t <= 6.5)
        util_min_stop.append(np.nanmin(roll[stop_win]) * 100)
        util_min_join.append(np.nanmin(roll[join_win]) * 100)
    sm, ss = ms(reeq_stop)
    jm, js = ms(reeq_join)
    us_m, us_s = ms(util_min_stop)
    uj_m, uj_s = ms(util_min_join)
    print(f"  re-equilibration after departures: {sm*1000:.0f}+-{ss*1000:.0f} ms  "
          f"after arrivals: {jm*1000:.0f}+-{js*1000:.0f} ms")
    print(f"  min 100-ms utilization: departures {us_m:.0f}+-{us_s:.0f} %  "
          f"arrivals {uj_m:.0f}+-{uj_s:.0f} %")
    lines.append(f"departures ($6\\to3$) & ${sm*1000:.0f}\\pm{ss*1000:.0f}$ \\\\")
    lines.append(f"arrivals ($3\\to6$) & ${jm*1000:.0f}\\pm{js*1000:.0f}$ \\\\")

    # Figure: per-flow shares, run 1
    p = f"{R}/e4/churn_r1.csv"
    if os.path.exists(p):
        df = pd.read_csv(p)
        fig, ax = plt.subplots(figsize=(3.15, 1.7))
        t = df.time.to_numpy()
        cols = [col for col in df.columns
                if col.startswith("lgcc") and col.endswith("_rate") and col != "lgcc_rate"]
        styles = ["-", (0, (4, 2)), (0, (1, 1)), (0, (5, 1, 1, 1)), "-", (0, (4, 2)),
                  (0, (1, 1)), (0, (5, 1, 1, 1)), "-"]
        for i, col in enumerate(cols):
            ax.plot(t, (df[col].rolling(25, center=True).mean() / 1e6).to_numpy(),
                    color=OI[i % 7], ls=styles[i % len(styles)], lw=0.7)
        for N, lo, hi in ((6, 0.9, 2.9), (3, 3.45, 4.9), (6, 5.45, 7.9)):
            ax.hlines(CAP_CLAMP * 1000 / N, lo, hi, colors="k",
                      linestyles=(0, (4, 3)), lw=0.8)
        ax.axvspan(3.0, 3.3, color="0.6", alpha=0.15, lw=0)
        ax.axvspan(5.0, 5.3, color="0.6", alpha=0.15, lw=0)
        ax.set_xlabel("time (s)")
        ax.set_ylabel("per-flow goodput (Mb/s)")
        ax.set_ylim(0, 450)
        savefig(fig, figdir, "figc5_churn")


# ---------------- E5: loop-delay heterogeneity ----------------
def run_e5(R, figdir, lines):
    print("\n=== E5: loop-delay heterogeneity (100-ms outage at t=2) ===")
    for bd in ("0.5ms", "5ms"):
        utils, recov = [], []
        paths = sorted(glob.glob(f"{R}/e5/blk_bd{bd}_r*.csv"))
        if EXTENSION:
            paths += sorted(glob.glob(f"{EXTENSION}/e5/blk_bd{bd}_r*.csv"))
        for p in paths:
            df = pd.read_csv(p)
            blk = df[(df.time >= 2.01) & (df.time <= 2.1)]
            cb = blk.link_capacity.min()
            utils.append(blk.lgcc_rate.mean() / cb * 100)
            pre = df[(df.time >= 1.5) & (df.time < 2.0)].lgcc_rate.mean()
            post = df[df.time > 2.1]
            roll = post.lgcc_rate.rolling(5, center=True).mean()
            rec = np.nan
            for i in range(2, len(post)):
                if roll.iloc[i] >= 0.95 * pre:
                    rec = (post.time.iloc[i] - 2.1) * 1000
                    break
            recov.append(rec)
        um, us = ms(utils)
        rm, rs = ms(recov)
        print(f"  bDelay={bd:6s}: blocked-window util {um:5.1f}+-{us:.1f} %  "
              f"recovery {rm:4.0f}+-{rs:.0f} ms")
        lines.append(f"{bd} & ${um:.1f}\\pm{us:.1f}$ & ${rm:.0f}\\pm{rs:.0f}$ \\\\")


def main():
    global EXTENSION
    ap = argparse.ArgumentParser()
    ap.add_argument("--results", required=True)
    ap.add_argument("--figdir", required=True)
    ap.add_argument("--extension", help="Optional traces_extension root")
    args = ap.parse_args()
    EXTENSION = args.extension
    os.makedirs(args.figdir, exist_ok=True)

    HEAD = {
        "tablec_e1": ("{lccccc}",
                      "Transport & Util. & Qp99 & Relay & Path & Jain \\\\"),
        "tablec_e2": ("{ccccccc}",
                      "$L$ & $N$ & $p^{\\star}(N)$ & $\\hat p$ & Util. & Jain & Conv. \\\\"),
        "tablec_e3": ("{lcccc}",
                      "Config & LGCC & Cross & Jain & Qp99 \\\\"),
        "tablec_churn_summary": ("{lc}", "Transition & Re-equilibration (ms) \\\\"),
        "tablec_e5": ("{lcc}",
                      "Terminal-loop delay & Blocked-win.\\ util.\\ (\\%) & Recovery (ms) \\\\"),
    }
    tables = {}
    for name, fn in (("tablec_e1", run_e1), ("tablec_e2", run_e2),
                     ("tablec_e3", run_e3), ("tablec_churn_summary", run_e4),
                     ("tablec_e5", run_e5)):
        lines = []
        fn(args.results, args.figdir, lines)
        tables[name] = lines

    for name, lines in tables.items():
        spec, header = HEAD[name]
        body = "\n".join(
            ["\\begin{tabular}" + spec, "\\toprule", header, "\\midrule"]
            + lines + ["\\bottomrule", "\\end{tabular}"])
        with open(os.path.join(args.figdir, name + ".tex"), "w") as f:
            f.write(body + "\n")
        print("wrote", name + ".tex")


if __name__ == "__main__":
    main()

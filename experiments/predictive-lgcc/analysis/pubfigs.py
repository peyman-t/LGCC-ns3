#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Publication-quality figures for the ToN packet-level chained-LGCC section.

IEEEtran single column ~3.5 in. STIX serif, Okabe-Ito palette, vector PDF.
"""
import glob

import numpy as np
import pandas as pd
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Patch

FIGDIR = ("/mnt/c/Users/pteym/OneDrive - USN/Research/Paper writing/LGCC 6G/"
          "ToN_submission_working_2026-06-03/manuscript/figures")
SEG = 1448.0

# --- Okabe-Ito colorblind-safe palette ---
OI = ["#0072B2", "#E69F00", "#009E73", "#D55E00", "#CC79A7", "#56B4E9", "#000000"]

plt.rcParams.update({
    "font.family": "serif",
    "font.serif": ["STIXGeneral", "Times New Roman", "Nimbus Roman", "DejaVu Serif"],
    "mathtext.fontset": "stix",
    "font.size": 8,
    "axes.labelsize": 8,
    "axes.titlesize": 8,
    "xtick.labelsize": 7,
    "ytick.labelsize": 7,
    "legend.fontsize": 6.8,
    "axes.linewidth": 0.6,
    "xtick.major.width": 0.6,
    "ytick.major.width": 0.6,
    "xtick.major.size": 2.5,
    "ytick.major.size": 2.5,
    "xtick.direction": "out",
    "ytick.direction": "out",
    "axes.spines.top": False,
    "axes.spines.right": False,
    "grid.linewidth": 0.4,
    "grid.alpha": 0.25,
    "axes.grid": True,
    "legend.frameon": False,
    "legend.handlelength": 1.6,
    "legend.columnspacing": 1.0,
    "legend.labelspacing": 0.25,
    "lines.linewidth": 1.0,
    "pdf.fonttype": 42,
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.02,
})


def save(fig, name):
    fig.savefig(f"{FIGDIR}/{name}.pdf")
    fig.savefig(f"{FIGDIR}/{name}.png", dpi=300)
    print("wrote", name)
    plt.close(fig)


# =====================================================================
# fig12: chained multi-flow steady state (rates / queue / p_hat)
# =====================================================================
df = pd.read_csv("results/chain/px_steady.csv")
d = pd.read_csv("results/chain/px_steady_diag.csv")
d.columns = [c.strip() for c in d.columns]

fig, ax = plt.subplots(3, 1, figsize=(3.5, 4.4), sharex=True,
                       gridspec_kw={"hspace": 0.32})
t = df.time.to_numpy()
for i in range(5):
    r = (df[f"flow{i}_rate"] / 1e6).rolling(25, center=True).mean()
    ax[0].plot(t, r.to_numpy(), color=OI[i], lw=0.9)
ax[0].axhline(200, color="k", ls=(0, (4, 3)), lw=0.7, alpha=0.8)
ax[0].annotate("fair share $c_\\ell/5$", xy=(0.05, 212), fontsize=6.5, alpha=0.85)
ax[0].set_ylabel("goodput (Mb/s)")
ax[0].set_ylim(0, 1020)
ax[0].set_yticks([0, 200, 500, 1000])
ax[0].set_title("(a) per-flow goodput", loc="left", fontsize=7.5)

qp = df.queue_delay * 1e9 / 8.0 / SEG
ax[1].plot(t, qp.to_numpy(), color=OI[2], lw=0.9)
ax[1].set_ylabel("queue (packets)")
ax[1].set_ylim(-0.5, 10)
ax[1].set_title("(b) bottleneck queue occupancy", loc="left", fontsize=7.5)

med = d.groupby("flow").k_mbps.median()
l2 = sorted(med[med > 500].index)
for j, f in enumerate(l2):
    g = d[d.flow == f]
    ax[2].plot(g.time.to_numpy(), g.p_hat.to_numpy(), color=OI[j], lw=0.7,
               alpha=0.9)
pstar = 1.0 - (1.0 / 5.0) ** (np.log(5) / np.log(10))
ax[2].axhline(pstar, color="k", ls=(0, (4, 3)), lw=0.7, alpha=0.8)
ax[2].annotate(f"$p^*={pstar:.3f}$", xy=(0.05, pstar + 0.05), fontsize=6.5,
               alpha=0.85)
ax[2].set_ylabel(r"$\hat{p}$ at senders")
ax[2].set_ylim(0, 1)
ax[2].set_xlabel("time (s)")
ax[2].set_xlim(0, 3)
ax[2].set_title("(c) sender marking estimate vs. EMP", loc="left", fontsize=7.5)
save(fig, "fig12_pkt_chain_steady")

# =====================================================================
# fig13: 3-loop cascade
# =====================================================================
df = pd.read_csv("results/chain3/blkR.csv")
w = df[(df.time >= 1.92) & (df.time <= 2.32)]
t = w.time.to_numpy()

fig, ax = plt.subplots(2, 1, figsize=(3.5, 3.2), sharex=True,
                       gridspec_kw={"hspace": 0.3})
for a in ax:
    a.axvspan(2.0, 2.1, color="0.55", alpha=0.16, lw=0)
g = (w.aggregate_rate / 1e6).rolling(5, center=True).mean()
ax[0].plot(t, (w.link_capacity / 1e6).to_numpy(), color="k",
           ls=(0, (4, 3)), lw=0.8, label="last-hop capacity")
ax[0].plot(t, g.to_numpy(), color=OI[0], lw=1.1, label="aggregate goodput")
ax[0].set_ylabel("rate (Mb/s)")
ax[0].set_ylim(0, 1080)
ax[0].legend(loc="center right", fontsize=6.5)
ax[0].set_title("(a) goodput tracks the blocked hop", loc="left", fontsize=7.5)

ax[1].semilogy(t, (w.flow0_k2 / 1e6).to_numpy(), color=OI[3], lw=1.1,
               label=r"$k_2$ (relay 2 $\rightarrow$ loop-2 sender)")
ax[1].semilogy(t, (w.flow0_k1 / 1e6).to_numpy(), color=OI[2], lw=1.1,
               label=r"$k_1$ (relay 1 $\rightarrow$ end sender)")
ax[1].set_ylabel(r"$k$ in rwnd (Mb/s)")
ax[1].set_ylim(3, 400)
ax[1].set_xlabel("time (s)")
ax[1].legend(loc="lower right", fontsize=6.5)
ax[1].set_title("(b) in-band carrying-capacity cascade (flow 0)", loc="left",
                fontsize=7.5)
save(fig, "fig13_pkt_chain3_cascade")

# =====================================================================
# fig14: blockage, reactive vs GRU (long local loop)
# =====================================================================
dr = pd.read_csv("results/chain/px/blk_longR.csv")
dg = pd.read_csv("results/chain/px/blk_longGRU.csv")

fig, ax = plt.subplots(2, 1, figsize=(3.5, 3.2), sharex=True,
                       gridspec_kw={"hspace": 0.3})
for a in ax:
    a.axvspan(2.5, 2.6, color="0.55", alpha=0.16, lw=0)
for dd, c, lab in [(dr, OI[0], "reactive"), (dg, OI[3], "GRU predictor")]:
    w = dd[(dd.time >= 2.42) & (dd.time <= 2.82)]
    g = (w.aggregate_rate / 1e6).rolling(8, center=True).mean()
    ax[0].plot(w.time.to_numpy(), g.to_numpy(), color=c, lw=1.1, label=lab)
w = dr[(dr.time >= 2.42) & (dr.time <= 2.82)]
ax[0].plot(w.time.to_numpy(), (w.link_capacity / 1e6).to_numpy(), color="k",
           ls=(0, (4, 3)), lw=0.8, label="capacity")
ax[0].set_ylabel("rate (Mb/s)")
ax[0].set_ylim(0, 1080)
ax[0].legend(loc="center right", fontsize=6.5)
ax[0].set_title("(a) aggregate goodput", loc="left", fontsize=7.5)

for dd, c, lab in [(dr, OI[0], "reactive"), (dg, OI[3], "GRU predictor")]:
    w = dd[(dd.time >= 2.42) & (dd.time <= 2.82)]
    q = w.queue_delay * w.link_capacity / 8.0 / SEG
    ax[1].plot(w.time.to_numpy(), q.to_numpy(), color=c, lw=0.9, label=lab)
ax[1].set_ylabel("queue (packets)")
ax[1].set_xlabel("time (s)")
ax[1].set_ylim(-0.4, 10)
ax[1].annotate("queue remains empty through onset, outage, and restore",
               xy=(0.5, 0.55), xycoords="axes fraction", ha="center",
               fontsize=6.5, alpha=0.75)
ax[1].legend(loc="upper right", fontsize=6.5)
ax[1].set_title("(b) wireless-hop queue", loc="left", fontsize=7.5)
save(fig, "fig14_pkt_chain_blockage")

# =====================================================================
# fig15: queueing-delay distribution box plot (stochastic sweep)
# =====================================================================
def pool(pattern):
    vals = []
    for p in sorted(glob.glob(pattern)):
        df = pd.read_csv(p)
        w = df[(df.time >= 1.5) & (df.time <= 8.4)]
        vals.append((w.queue_delay * 1000.0).to_numpy())
    return np.concatenate(vals)

cfgs = [
    ("chainR_short", "Chained LGCC\n(1 ms loop)"),
    ("chainR_long", "Chained LGCC\n(10 ms loop)"),
    ("cubic", "CUBIC\n(end-to-end)"),
    ("bbr", "BBR v1\n(end-to-end)"),
]
data = [pool(f"results/chain/tbl/{k}_s*.csv") for k, _ in cfgs]
labels = [l for _, l in cfgs]

fig, ax = plt.subplots(figsize=(3.5, 2.4))
floor = 5e-4
shifted = [np.maximum(v, floor) for v in data]
bp = ax.boxplot(shifted, labels=labels, whis=(5, 99), showfliers=False,
                widths=0.55, patch_artist=True,
                medianprops={"color": "k", "lw": 0.9},
                boxprops={"lw": 0.6},
                whiskerprops={"lw": 0.6},
                capprops={"lw": 0.6})
fills = [OI[0], OI[2], OI[1], OI[3]]
for patch, c in zip(bp["boxes"], fills):
    patch.set_facecolor(c)
    patch.set_alpha(0.45)
    patch.set_edgecolor("k")
p99 = [np.percentile(v, 99.9) for v in data]
ax.plot(range(1, len(cfgs) + 1), np.maximum(p99, floor), marker="D", ls="none",
        ms=3, color="k", label="p99.9")
ax.set_yscale("log")
ax.set_ylim(floor, 80)
ax.set_ylabel("queueing delay (ms)")
ax.legend(loc="upper left", fontsize=6.5)
ax.annotate("$\\leq$ one packet\n(log floor)", xy=(1, 7.5e-4), fontsize=6,
            alpha=0.7, ha="center")
save(fig, "fig15_pkt_delay_box")

# =====================================================================
# table_pkt_chain.tex (booktabs body for \input)
# =====================================================================
def metrics(path):
    df = pd.read_csv(path)
    w = df[(df.time >= 1.5) & (df.time <= 8.4)]
    relUtil = (w.aggregate_rate / w.link_capacity).clip(upper=1.5).mean() * 100
    qms = w.queue_delay * 1000.0
    flows = [c for c in df.columns if c.startswith("flow") and c.endswith("_rate")]
    means = np.array([w[f].mean() for f in flows])
    s2 = (means**2).sum()
    jain = means.sum() ** 2 / (len(means) * s2) if s2 > 0 else np.nan
    return relUtil, qms.mean(), qms.quantile(0.99), jain

rows = [
    ("chainR_short", "Chained LGCC (1\\,ms loop), reactive"),
    ("chainGRU_short", "Chained LGCC (1\\,ms loop), GRU"),
    ("chainR_long", "Chained LGCC (10\\,ms loop), reactive"),
    ("chainGRU_long", "Chained LGCC (10\\,ms loop), GRU"),
    ("cubic", "CUBIC (end-to-end)"),
    ("bbr", "BBR\\,v1 (end-to-end)"),
]
lines = ["\\begin{tabular}{lcccc}", "\\toprule",
         "Configuration & Util.\\ (\\%) & Queue mean (ms) & "
         "Queue p99 (ms) & Jain \\\\", "\\midrule"]
for key, label in rows:
    a = np.array([metrics(p)
                  for p in sorted(glob.glob(f"results/chain/tbl/{key}_s*.csv"))])
    m, s = a.mean(axis=0), a.std(axis=0)
    lines.append(
        f"{label} & ${m[0]:.1f}\\pm{s[0]:.1f}$ & ${m[1]:.2f}\\pm{s[1]:.2f}$ & "
        f"${m[2]:.2f}\\pm{s[2]:.2f}$ & ${m[3]:.3f}\\pm{s[3]:.3f}$ \\\\")
lines += ["\\bottomrule", "\\end{tabular}"]
with open(f"{FIGDIR}/table_pkt_chain.tex", "w") as f:
    f.write("\n".join(lines) + "\n")
print("wrote table_pkt_chain.tex")

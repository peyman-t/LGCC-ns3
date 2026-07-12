#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Publication-quality replacement for fig9_pkt_S1 (deterministic S1 run)."""
import numpy as np
import pandas as pd
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

FIGDIR = ("/mnt/c/Users/pteym/OneDrive - USN/Research/Paper writing/LGCC 6G/"
          "ToN_submission_working_2026-06-03/manuscript/figures")
OUT = "results/pkt_refresh"
OI = ["#0072B2", "#E69F00", "#009E73", "#D55E00", "#CC79A7"]

plt.rcParams.update({
    "font.family": "serif",
    "font.serif": ["STIXGeneral", "Times New Roman", "DejaVu Serif"],
    "mathtext.fontset": "stix",
    "font.size": 8, "axes.labelsize": 8, "xtick.labelsize": 7,
    "ytick.labelsize": 7, "legend.fontsize": 6.8, "axes.linewidth": 0.6,
    "xtick.major.width": 0.6, "ytick.major.width": 0.6,
    "xtick.major.size": 2.5, "ytick.major.size": 2.5,
    "axes.spines.top": False, "axes.spines.right": False,
    "grid.linewidth": 0.4, "grid.alpha": 0.25, "axes.grid": True,
    "legend.frameon": False, "lines.linewidth": 1.0,
    "pdf.fonttype": 42, "savefig.bbox": "tight", "savefig.pad_inches": 0.02,
})

runs = {
    "LGCC-P ($\\tau$=5 ms)": ("s1_lgccp", OI[0]),
    "LGCC-R": ("s1_lgccr", OI[2]),
    "CUBIC": ("s1_cubic", OI[1]),
    "BBR v1": ("s1_bbr", OI[3]),
}
data = {lab: pd.read_csv(f"{OUT}/{key}.csv") for lab, (key, _) in runs.items()}

SPAN = (1.5, 7.0)
fig, ax = plt.subplots(3, 1, figsize=(3.5, 4.8),
                       gridspec_kw={"hspace": 0.46})

# (a) zoom on the first event: the 5 ms pre-drain is visible here
Z = (1.985, 2.045)
ax[0].axvspan(2.0, 2.010, color="0.5", alpha=0.18, lw=0)
dfp = data["LGCC-P ($\\tau$=5 ms)"]
dfr = data["LGCC-R"]
w = dfp[(dfp.time >= Z[0]) & (dfp.time <= Z[1])]
ax[0].plot(w.time.to_numpy(), (w.link_capacity / 1e6).to_numpy(), "k--",
           lw=0.9, label="link capacity")
ax[0].plot(w.time.to_numpy(), (w.carrying_capacity / 1e6).to_numpy(),
           color=OI[0], lw=1.1, label="$k$, LGCC-P (pre-drain)")
w = dfr[(dfr.time >= Z[0]) & (dfr.time <= Z[1])]
ax[0].plot(w.time.to_numpy(), (w.carrying_capacity / 1e6).to_numpy(),
           color=OI[2], lw=1.1, ls=(0, (3, 1.5)), label="$k$, LGCC-R")
ax[0].set_ylabel("rate (Mb/s)")
ax[0].set_ylim(0, 1120)
ax[0].set_xlim(Z)
ax[0].legend(loc="center right", fontsize=6.0)
ax[0].set_title("(a) first event: capacity and carrying capacity",
                loc="left", fontsize=7.5)

# (b)/(c): full span
for a in ax[1:]:
    for t0 in (2.0, 4.0, 6.0):
        a.axvspan(t0, t0 + 0.010, color="0.5", alpha=0.18, lw=0)

order = ["BBR v1", "CUBIC", "LGCC-R", "LGCC-P ($\\tau$=5 ms)"]
for lab in order:
    key, c = runs[lab]
    df = data[lab]
    w = df[(df.time >= SPAN[0]) & (df.time <= SPAN[1])]
    g = (w.aggregate_rate / 1e6).rolling(25, center=True).mean()
    ax[1].plot(w.time.to_numpy(), g.to_numpy(), color=c, lw=0.9, label=lab)
ax[1].set_ylabel("goodput (Mb/s)")
ax[1].set_ylim(0, 1080)
ax[1].set_xlim(SPAN)
ax[1].legend(loc="lower right", ncol=2, fontsize=6.0)
ax[1].set_title("(b) goodput (25 ms average)", loc="left", fontsize=7.5)

for lab in order:
    key, c = runs[lab]
    df = data[lab]
    w = df[(df.time >= SPAN[0]) & (df.time <= SPAN[1])]
    q = np.maximum(w.queue_delay * 1000, 1e-2)
    ax[2].semilogy(w.time.to_numpy(), q.to_numpy(), color=c, lw=0.8, label=lab)
ax[2].set_ylabel("peak queue delay (ms)")
ax[2].set_ylim(8e-3, 200)
ax[2].set_xlim(SPAN)
ax[2].set_xlabel("time (s)")
ax[2].set_title("(c) per-millisecond peak queueing delay", loc="left",
                fontsize=7.5)

fig.savefig(f"{FIGDIR}/fig9_pkt_S1.pdf")
fig.savefig(f"{FIGDIR}/fig9_pkt_S1.png", dpi=300)
print("wrote fig9_pkt_S1")

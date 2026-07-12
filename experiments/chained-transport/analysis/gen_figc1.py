#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Fig. 1: chained-transport architecture with the three protocol components."""
import os
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.patches as mpatches
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch

OUT = sys.argv[1] if len(sys.argv) > 1 else "."

C_NODE, C_RELAY, C_MARK, C_WIRE = "#2c7bb6", "#d7191c", "#fdae61", "#555555"
FS = 7.5

fig, ax = plt.subplots(figsize=(6.30, 1.75))
ax.set_xlim(0, 16)
ax.set_ylim(0, 5.9)
ax.axis("off")


def box(x, y, w, h, color, label, sub=None, fs=FS):
    ax.add_patch(FancyBboxPatch((x - w / 2, y - h / 2), w, h,
                                boxstyle="round,pad=0.08", linewidth=0.8,
                                edgecolor="black", facecolor=color, zorder=3))
    ax.text(x, y + (0.14 if sub else 0), label, ha="center", va="center",
            fontsize=fs, fontweight="bold", color="white", zorder=4)
    if sub:
        ax.text(x, y - 0.30, sub, ha="center", va="center", fontsize=fs - 1.5,
                color="white", zorder=4)


def arrow(x0, x1, y, color=C_WIRE, lw=1.3, style="-", double=False):
    ax.annotate("", xy=(x1, y), xytext=(x0, y),
                arrowprops=dict(arrowstyle="<->" if double else "->",
                                color=color, lw=lw, linestyle=style))


# nodes
box(1.1, 2.6, 1.7, 1.0, C_NODE, "senders", r"$N$ flows")
box(5.2, 2.6, 2.45, 1.0, C_RELAY, "relay 1", "terminate/re-originate")
box(9.3, 2.6, 2.45, 1.0, C_RELAY, "relay 2", "terminate/re-originate")
box(14.6, 2.6, 1.3, 1.0, C_NODE, "sink")
box(12.05, 4.75, 3.2, 0.82, C_MARK, "terminal control",
    r"$k=0.99c$; $p^{\star}=1-(1/N)^{\alpha}$")

# links / loops
arrow(1.95, 3.90, 2.6)
ax.text(3.1, 3.30, "loop 1 (wired)", ha="center", fontsize=FS - 1.5, color=C_WIRE)
arrow(6.50, 8.00, 2.6)
ax.text(7.25, 3.30, "loop 2", ha="center", fontsize=FS - 1.5, color=C_WIRE)
arrow(10.60, 13.95, 2.6, color="#1a9641", lw=1.6)
ax.text(12.25, 3.30, "loop 3: wireless bottleneck $c(t)$", ha="center",
        fontsize=FS - 1.5, color="#1a9641")
ax.annotate("", xy=(12.05, 4.33), xytext=(12.05, 3.1),
            arrowprops=dict(arrowstyle="-", color=C_MARK, lw=1.0,
                            linestyle="dotted"))

# in-band feedback annotations under the links
ax.annotate("", xy=(1.95, 1.85), xytext=(3.90, 1.85),
            arrowprops=dict(arrowstyle="->", color="#984ea3", lw=1.0,
                            linestyle="dashed"))
ax.text(3.1, 1.45, r"$\tilde b_i\leftarrow.9\tilde b_i+.1(b_i+o_i)$",
        ha="center", fontsize=FS - 1.3, color="#984ea3")
ax.annotate("", xy=(6.50, 1.85), xytext=(8.00, 1.85),
            arrowprops=dict(arrowstyle="->", color="#984ea3", lw=1.0,
                            linestyle="dashed"))
ax.text(7.25, 1.45,
        r"$k_i^{raw}=r_i\psi(z_i)$ (24 kb/s floor; BDP offset)",
        ha="center",
        fontsize=FS - 1.3, color="#984ea3")
ax.annotate("", xy=(10.60, 1.85), xytext=(13.95, 1.85),
            arrowprops=dict(arrowstyle="->", color="#1a9641", lw=1.0,
                            linestyle="dashed"))
ax.text(12.05, 1.45,
        r"ECN $\to\hat p_i$; $x_i=k_i(1-\hat p_i)^{1/\alpha}$",
        ha="center", fontsize=FS - 1.3, color="#1a9641")

ax.text(5.2, 0.58, r"$k_i$: $-15\%/+15\%$ per tick; drops reseeded",
        ha="center", fontsize=FS - 1.5, color=C_RELAY)
ax.text(12.05, 0.58, r"mean target $x_i^{\star}=0.99c/N$; terminal marking only",
        ha="center", fontsize=FS - 1.5, color="#1a9641")

fig.tight_layout(pad=0.3)
for ext in ("pdf", "png"):
    fig.savefig(os.path.join(OUT, f"figc1_architecture.{ext}"),
                bbox_inches="tight", dpi=300)
print("wrote figc1_architecture")

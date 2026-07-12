#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""Generate Fig. 1 — system model diagram for predictive LGCC paper."""

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import matplotlib.patches as mpatches
from matplotlib.patches import FancyBboxPatch, FancyArrowPatch
import numpy as np
import os, sys

OUT_DIR = sys.argv[1] if len(sys.argv) > 1 else 'results/figures'

fig, axes = plt.subplots(1, 2, figsize=(6.30, 1.75))  # authored at placed width (0.88\textwidth)

# ── colour palette ──────────────────────────────────────────────
C_NODE   = '#2c7bb6'
C_PROXY  = '#d7191c'
C_WIRE   = '#555555'
C_THZ    = '#1a9641'
C_PRED   = '#fdae61'
FS       = 7.5   # base font size (prints at true size: figure placed at authored width)

# ──────────────────────────────────────────────────────────────────
# Sub-figure (a): single-hop (S1/S2/S3/S5)
# ──────────────────────────────────────────────────────────────────
ax = axes[0]
ax.set_xlim(0, 10)
ax.set_ylim(0, 5)
ax.axis('off')
ax.set_title('(a) Single-hop (S1, S2, S3, S5)', fontsize=FS, fontweight='bold', pad=4)

def box(ax, x, y, w, h, color, label, sublabel=None, fs=FS):
    rect = FancyBboxPatch((x - w/2, y - h/2), w, h,
                          boxstyle="round,pad=0.08", linewidth=0.8,
                          edgecolor='black', facecolor=color, zorder=3)
    ax.add_patch(rect)
    ax.text(x, y + (0.12 if sublabel else 0), label,
            ha='center', va='center', fontsize=fs, fontweight='bold',
            color='white', zorder=4)
    if sublabel:
        ax.text(x, y - 0.28, sublabel, ha='center', va='center',
                fontsize=fs - 1.5, color='white', zorder=4)

def arrow(ax, x0, x1, y, color=C_WIRE, lw=1.4, style='-'):
    ax.annotate('', xy=(x1, y), xytext=(x0, y),
                arrowprops=dict(arrowstyle='->', color=color, lw=lw,
                                linestyle=style, connectionstyle='arc3,rad=0'))

# Nodes
box(ax, 1.0, 2.5, 1.2, 0.9, C_NODE, 'Source')
box(ax, 4.0, 2.5, 2.1, 0.95, C_PROXY, 'Split Proxy', 'LGCC controller', fs=FS)
box(ax, 7.5, 2.5, 1.2, 0.9, C_NODE, 'Dest.')
box(ax, 4.0, 4.2, 1.9, 0.75, C_PRED, 'Predictor', r'$\tilde{k}(t)$', fs=FS - 0.5)

# Wired segment
arrow(ax, 1.65, 2.85, 2.5, C_WIRE)
ax.text(2.25, 2.85, 'wired core', ha='center', fontsize=FS - 1.5, color=C_WIRE)

# THz segment
arrow(ax, 5.1, 6.85, 2.5, C_THZ)
ax.text(5.85, 2.72, '140 GHz link', ha='center', fontsize=FS - 1.5, color=C_THZ)
ax.text(5.85, 2.28, '(20 Gb/s nom.)', ha='center', fontsize=FS - 2.0, color=C_THZ)

# ECN feedback arrow (dashed, bottom)
ax.annotate('', xy=(4.8, 2.1), xytext=(6.9, 2.1),
            arrowprops=dict(arrowstyle='->', color=C_THZ, lw=1.0,
                            linestyle='dashed'))
ax.text(5.85, 1.88, r'ECN / $\hat{p}(t)$', ha='center', fontsize=FS - 2, color=C_THZ)

# Predictor interface
ax.annotate('', xy=(4.0, 3.86), xytext=(4.0, 2.95),
            arrowprops=dict(arrowstyle='->', color=C_PRED, lw=1.0))
ax.text(4.6, 3.4, 'cross-layer\nstate s(t)', ha='left', va='center',
        fontsize=FS - 2, color=C_PRED)

# ──────────────────────────────────────────────────────────────────
# Sub-figure (b): two-hop chain (S4/S6)
# ──────────────────────────────────────────────────────────────────
ax = axes[1]
ax.set_xlim(0, 12)
ax.set_ylim(0, 5)
ax.axis('off')
ax.set_title('(b) Two-hop chain (S4, S6)', fontsize=FS, fontweight='bold', pad=4)

# Nodes & proxies
box(ax, 0.9,  2.5, 1.1, 0.9, C_NODE,  'Source')
box(ax, 3.3,  2.5, 1.6, 0.95, C_PROXY, 'Proxy 1', 'LGCC-P', fs=FS)
box(ax, 3.3,  4.2, 1.5, 0.75, C_PRED, 'Pred. 1', r'$\tilde{k}_1(t)$', fs=FS - 0.5)
box(ax, 7.0,  2.5, 1.6, 0.95, C_PROXY, 'Proxy 2', 'LGCC-P', fs=FS)
box(ax, 7.0,  4.2, 1.5, 0.75, C_PRED, 'Pred. 2', r'$\tilde{k}_2(t)$', fs=FS - 0.5)
box(ax, 11.0, 2.5, 1.1, 0.9, C_NODE,  'Dest.')

# Wired
arrow(ax, 1.45, 2.6, 2.5, C_WIRE)
ax.text(2.02, 2.72, 'wired', ha='center', fontsize=FS - 2, color=C_WIRE)

# Hop 1: 140 GHz
arrow(ax, 4.0, 6.3, 2.5, C_THZ)
ax.text(5.15, 2.72, '140 GHz', ha='center', fontsize=FS - 1.5, color=C_THZ)
ax.text(5.15, 2.28, '1 ev/s', ha='center', fontsize=FS - 2, color=C_THZ)

# ECN 1
ax.annotate('', xy=(4.0, 2.08), xytext=(6.3, 2.08),
            arrowprops=dict(arrowstyle='->', color=C_THZ, lw=0.9, linestyle='dashed'))
ax.text(5.15, 1.88, r'ECN $\hat{p}_1$', ha='center', fontsize=FS - 2, color=C_THZ)

# Hop 2: 220 GHz
arrow(ax, 7.7, 10.45, 2.5, '#7b3294')
ax.text(9.07, 2.72, '220 GHz', ha='center', fontsize=FS - 1.5, color='#7b3294')
ax.text(9.07, 2.28, '1.5 ev/s', ha='center', fontsize=FS - 2, color='#7b3294')

# ECN 2
ax.annotate('', xy=(7.7, 2.08), xytext=(10.45, 2.08),
            arrowprops=dict(arrowstyle='->', color='#7b3294', lw=0.9, linestyle='dashed'))
ax.text(9.07, 1.88, r'ECN $\hat{p}_2$', ha='center', fontsize=FS - 2, color='#7b3294')

# Predictor feeds
ax.annotate('', xy=(3.3, 3.86), xytext=(3.3, 2.95),
            arrowprops=dict(arrowstyle='->', color=C_PRED, lw=0.9))
ax.annotate('', xy=(7.0, 3.86), xytext=(7.0, 2.95),
            arrowprops=dict(arrowstyle='->', color=C_PRED, lw=0.9))

# Upstream capacity propagation
ax.annotate('', xy=(4.0, 3.3), xytext=(6.3, 3.3),
            arrowprops=dict(arrowstyle='<-', color='#984ea3', lw=0.9,
                            linestyle='dotted'))
ax.text(5.15, 3.48, r'$\tilde{k}_2 \rightarrow \tilde{k}_1$', ha='center', fontsize=FS - 2, color='#984ea3')

# Legend
leg_elements = [
    mpatches.Patch(facecolor=C_PROXY,  label='Split proxy (LGCC)'),
    mpatches.Patch(facecolor=C_PRED,   label='Predictor interface'),
    mpatches.Patch(facecolor=C_THZ,    label='Above-100 GHz segment'),
]
axes[1].legend(handles=leg_elements, loc='lower right', fontsize=FS - 2,
               framealpha=0.85, edgecolor='gray', ncol=1)

fig.tight_layout(pad=0.4)
for ext in ['pdf', 'png']:
    path = os.path.join(OUT_DIR, f'fig1_system_model.{ext}')
    fig.savefig(path, dpi=300, bbox_inches='tight')
plt.close(fig)
print(f'  ✓ fig1_system_model saved to {OUT_DIR}')

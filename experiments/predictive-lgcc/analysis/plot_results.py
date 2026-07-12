#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

"""
plot_results.py

Publication-quality figure generation for the paper placeholders (Figs 1--8)
and summary table (Table III).

Maps experiment-runner outputs (S1--S6) to paper figures:
  Fig 1  -- System model diagram (drawn, not simulated)
  Fig 2  -- S1: reactive vs predictive carrying-capacity & rate trajectories
  Fig 3  -- S1: service trace, sender rates, queue length (all baselines)
  Fig 4  -- S2: Jain fairness, per-flow goodput, delay CDFs
  Fig 5  -- S3: sensitivity of delay/goodput to prediction horizon tau
  Fig 6  -- S4: per-hop queueing and end-to-end recovery (two-hop)
  Fig 7  -- S5: HRLLC tail latency and deadline-miss rate
  Fig 8  -- S6: predictor mode comparison

Usage:
    python3 plot_results.py [--results-dir results] [--figures-dir figures]
"""

import os
import sys
import glob
import argparse
import numpy as np

try:
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    from matplotlib.ticker import FuncFormatter
except ImportError:
    print("ERROR: matplotlib required. Install with: pip install matplotlib")
    sys.exit(1)

# ---- Publication Style (IEEE two-column) ----
plt.rcParams.update({
    'font.family': 'serif',
    # Figures are authored at their PLACED width in the IEEEtran manuscript
    # (scale 1.0), so these are the final printed font sizes.
    'font.size': 8,
    'axes.labelsize': 8,
    'axes.titlesize': 8.5,
    'legend.fontsize': 6.5,
    'xtick.labelsize': 7,
    'ytick.labelsize': 7,
    'figure.figsize': (3.5, 2.8),
    'figure.dpi': 300,
    'savefig.dpi': 300,
    'savefig.bbox': 'tight',
    'lines.linewidth': 0.9,
    'lines.markersize': 3,
    'axes.grid': True,
    'grid.alpha': 0.3,
})

COLORS = {
    'LGCC-P': '#1f77b4',
    'LGCC-R': '#ff7f0e',
    'ABC':    '#2ca02c',
    'BBR':    '#d62728',
    'CUBIC':  '#9467bd',
    'Sprout': '#17becf',
    'Oracle': '#8c564b',
}
MARKERS = {
    'LGCC-P': 'o', 'LGCC-R': 's', 'ABC': '^',
    'BBR': 'D', 'CUBIC': 'v', 'Sprout': 'P', 'Oracle': '*',
}
LINESTYLES = {
    'LGCC-P': '-', 'LGCC-R': '--', 'ABC': '-.',
    'BBR': ':', 'CUBIC': (0, (3, 1, 1, 1)), 'Sprout': (0, (1, 1)), 'Oracle': (0, (5, 2)),
}

BASELINES = ['LGCC-P', 'LGCC-R', 'ABC', 'BBR', 'CUBIC', 'Sprout']

# Display names for LaTeX output
DISPLAY_NAME = {
    'LGCC-P': 'LGCC-P', 'LGCC-R': 'LGCC-R', 'ABC': 'ABC',
    'BBR': 'BBR', 'CUBIC': 'CUBIC', 'Sprout': 'Sprout',
}


# ---- Helper utilities ----
def load_csv(filepath):
    """Load a CSV file with a header row into a dict of numpy arrays."""
    data = {}
    with open(filepath) as f:
        headers = f.readline().strip().split(',')
        for h in headers:
            data[h] = []
        for line in f:
            vals = line.strip().split(',')
            for h, v in zip(headers, vals):
                try:
                    data[h].append(float(v))
                except ValueError:
                    data[h].append(v)
    for h in headers:
        try:
            data[h] = np.array(data[h], dtype=float)
        except (ValueError, TypeError):
            pass  # keep as list for string columns
    return data


def find_results(results_dir, pattern):
    return sorted(glob.glob(os.path.join(results_dir, pattern)))


def extract_alg_name(filepath):
    basename = os.path.basename(filepath)
    for alg in BASELINES + ['Oracle']:
        if alg in basename:
            return alg
    return basename.split('_')[0]


def save_fig(fig, fig_dir, name):
    for ext in ['pdf', 'png']:
        fig.savefig(os.path.join(fig_dir, f'{name}.{ext}'))
    plt.close(fig)


def downsample(arr, n=2000):
    step = max(1, len(arr) // n)
    return arr[::step]


def _bins(arr, n=2000):
    m = max(1, len(arr) // n)
    k = (len(arr) // m) * m
    return np.asarray(arr[:k]).reshape(-1, m)


def bin_mean(arr, n=2000):
    """Peak-agnostic decimation: per-bin mean (for rates/time axes)."""
    return _bins(arr, n).mean(axis=1)


def bin_max(arr, n=2000):
    """Peak-preserving decimation: per-bin max (for queue-delay traces),
    so short blockage spikes survive plotting (stride decimation deletes them)."""
    return _bins(arr, n).max(axis=1)


# ============================================================
#  Fig 2 -- S1: Reactive vs Predictive carrying capacity & rate
# ============================================================
def plot_fig2_s1_reactive_vs_predictive(results_dir, fig_dir):
    """Two-panel: (a) carrying-capacity signals, (b) rate trajectories
    for LGCC-P vs LGCC-R from Scenario S1."""
    fp_p = find_results(results_dir, 'LGCC-P_S1_seed*.csv')
    fp_r = find_results(results_dir, 'LGCC-R_S1_seed*.csv')
    if not fp_p or not fp_r:
        print("  Skipping Fig 2: need LGCC-P_S1 and LGCC-R_S1 files")
        return

    dp = load_csv(fp_p[0])
    dr = load_csv(fp_r[0])

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(3.15, 2.30), sharex=True)

    t = downsample(dp['time'])
    cap = downsample(dp['link_capacity']) / 1e9

    # (a) Carrying-capacity signals vs. service rate
    ax1.fill_between(t, 0, cap, alpha=0.15, color='gray', label='Service rate')
    if 'carrying_capacity' in dp and np.any(dp['carrying_capacity'] > 0):
        ax1.plot(t, downsample(dp['carrying_capacity']) / 1e9,
                 color=COLORS['LGCC-P'], label='LGCC-P carrying cap.')
        ax1.plot(downsample(dr['time']), downsample(dr['carrying_capacity']) / 1e9,
                 color=COLORS['LGCC-R'], linestyle='--', label='LGCC-R carrying cap.')
    else:
        # Fallback: plot send rates if carrying_capacity not populated
        ax1.plot(t, downsample(dp['send_rate']) / 1e9,
                 color=COLORS['LGCC-P'], label='LGCC-P send rate')
        ax1.plot(downsample(dr['time']), downsample(dr['send_rate']) / 1e9,
                 color=COLORS['LGCC-R'], linestyle='--', label='LGCC-R send rate')
    ax1.set_ylabel('Rate (Gb/s)')
    ax1.legend(fontsize=6, loc='lower right')
    ax1.set_ylim(bottom=0)
    ax1.set_title('(a) Carrying-capacity signals')

    # Inset: zoom on the t = 5 s blockage onset so the tau = 1 ms early
    # carrying-capacity reduction of LGCC-P vs LGCC-R is actually visible.
    if 'carrying_capacity' in dp and np.any(dp['carrying_capacity'] > 0):
        axin = ax1.inset_axes([0.24, 0.14, 0.34, 0.52])
        tpf, trf = dp['time'], dr['time']
        mp = (tpf >= 4.988) & (tpf <= 5.016)
        mr = (trf >= 4.988) & (trf <= 5.016)
        axin.fill_between(tpf[mp], 0, dp['link_capacity'][mp] / 1e9,
                          alpha=0.15, color='gray')
        axin.plot(tpf[mp], dp['carrying_capacity'][mp] / 1e9,
                  color=COLORS['LGCC-P'], linewidth=1.0)
        axin.plot(trf[mr], dr['carrying_capacity'][mr] / 1e9,
                  color=COLORS['LGCC-R'], linestyle='--', linewidth=1.0)
        axin.set_xlim(4.988, 5.016)
        axin.set_ylim(0, 22)
        axin.set_xticks([4.99, 5.00, 5.01])
        axin.tick_params(labelsize=5)
        axin.grid(False)
        axin.set_title('onset zoom (t = 5 s)', fontsize=5.5, pad=1.5)
        ax1.indicate_inset_zoom(axin, edgecolor='gray', linewidth=0.6)

    # (b) Rate trajectories
    ax2.fill_between(t, 0, cap, alpha=0.10, color='gray', label='Service rate')
    ax2.plot(t, downsample(dp['send_rate']) / 1e9,
             color=COLORS['LGCC-P'], label='Predictive LGCC')
    ax2.plot(downsample(dr['time']), downsample(dr['send_rate']) / 1e9,
             color=COLORS['LGCC-R'], linestyle='--', label='Reactive LGCC')
    ax2.set_ylabel('Send Rate (Gb/s)')
    ax2.set_xlabel('Time (s)')
    ax2.legend(fontsize=6)
    ax2.set_ylim(bottom=0)
    ax2.set_title('(b) Rate trajectories')

    fig.tight_layout()
    save_fig(fig, fig_dir, 'fig2_S1_reactive_vs_predictive')
    print("  ✓ fig2_S1_reactive_vs_predictive  [Paper Fig. 2]")


# ============================================================
#  Fig 3 -- S1: All baselines time series
# ============================================================
def plot_fig3_s1_all_baselines(results_dir, fig_dir):
    """Three-panel: (a) service trace, (b) sender rates, (c) queue length."""
    files = {}
    for alg in BASELINES:
        found = find_results(results_dir, f'{alg}_S1_seed*.csv')
        if found:
            files[alg] = found[0]

    if len(files) < 2:
        print("  Skipping Fig 3: need at least 2 S1 baseline files")
        return

    fig, (ax1, ax2, ax3) = plt.subplots(3, 1, figsize=(3.22, 3.00), sharex=True)

    # Use first file for link capacity
    first = load_csv(list(files.values())[0])
    t_cap = downsample(first['time'])
    cap = downsample(first['link_capacity']) / 1e9

    # (a) Service trace
    ax1.plot(t_cap, cap, 'k-', linewidth=1.2, label='Service rate')
    ax1.set_ylabel('Service (Gb/s)')
    ax1.legend(fontsize=6)
    ax1.set_title('(a) Service trace')
    ax1.set_ylim(bottom=0)

    # Draw LGCC curves LAST so they are not buried under the baselines.
    plot_order = ([a for a in files if a not in ('LGCC-P', 'LGCC-R')]
                  + [a for a in ('LGCC-R', 'LGCC-P') if a in files])

    # (b) Sender rates
    for alg in plot_order:
        d = load_csv(files[alg])
        is_lgcc = alg in ('LGCC-P', 'LGCC-R')
        ax2.plot(bin_mean(d['time']), bin_mean(d['send_rate']) / 1e9,
                 color=COLORS.get(alg, 'gray'),
                 linestyle=LINESTYLES.get(alg, '-'),
                 label=DISPLAY_NAME.get(alg, alg),
                 alpha=0.95 if is_lgcc else 0.6,
                 zorder=3 if is_lgcc else 2)
    ax2.set_ylabel('Rate (Gb/s)')
    ax2.legend(fontsize=6, ncol=3, loc='lower right')
    ax2.set_title('(b) Sender rates')
    ax2.set_ylim(bottom=0)

    # (c) Queue delay (peak-preserving decimation so blockage spikes survive)
    for alg in plot_order:
        d = load_csv(files[alg])
        is_lgcc = alg in ('LGCC-P', 'LGCC-R')
        ax3.plot(bin_mean(d['time']), bin_max(d['queue_delay']) * 1000,
                 color=COLORS.get(alg, 'gray'),
                 linestyle=LINESTYLES.get(alg, '-'),
                 label=DISPLAY_NAME.get(alg, alg),
                 alpha=0.95 if is_lgcc else 0.6,
                 zorder=3 if is_lgcc else 2)
    ax3.set_ylabel('Queue Delay (ms)')
    ax3.set_xlabel('Time (s)')
    ax3.legend(fontsize=6, ncol=3, loc='upper right')
    ax3.set_title('(c) Proxy queue delay')
    ax3.set_ylim(bottom=0)

    fig.tight_layout()
    save_fig(fig, fig_dir, 'fig3_S1_all_baselines')
    print("  ✓ fig3_S1_all_baselines           [Paper Fig. 3]")


# ============================================================
#  Fig 4 -- S2: Fairness, per-flow goodput, delay CDFs
# ============================================================
def plot_fig4_s2_fairness(results_dir, fig_dir):
    """Three-panel: (a) Jain fairness over time windows, (b) per-flow goodput bar,
    (c) delay CDF comparison."""
    files = {}
    for alg in BASELINES:
        found = find_results(results_dir, f'{alg}_S2_seed*.csv')
        if found:
            files[alg] = found[0]

    if len(files) < 2:
        print("  Skipping Fig 4: need at least 2 S2 baseline files")
        return

    fig, (ax1, ax2, ax3) = plt.subplots(1, 3, figsize=(4.58, 1.45))

    # (a) Fairness time series
    for alg, fp in files.items():
        d = load_csv(fp)
        if 'fairness' in d:
            ax1.plot(downsample(d['time']), downsample(d['fairness']),
                     color=COLORS.get(alg, 'gray'),
                     linestyle=LINESTYLES.get(alg, '-'),
                     label=DISPLAY_NAME.get(alg, alg), alpha=0.8)
    ax1.set_xlabel('Time (s)')
    ax1.set_ylabel("Jain's Fairness Index")
    ax1.set_title('(a) Fairness')
    ax1.legend(fontsize=7)
    ax1.set_ylim(0.5, 1.05)

    # (b) Throughput bars (goodput = min of sender rate and link capacity)
    algs = list(files.keys())
    throughputs = []
    for alg in algs:
        d = load_csv(files[alg])
        goodput = np.minimum(d['send_rate'], d['link_capacity'])
        throughputs.append(np.mean(goodput) / 1e9)
    colors = [COLORS.get(a, 'gray') for a in algs]
    bars = ax2.bar(range(len(algs)), throughputs, color=colors,
                   edgecolor='black', linewidth=0.5)
    ax2.set_xticks(range(len(algs)))
    ax2.set_xticklabels([DISPLAY_NAME.get(a, a) for a in algs], rotation=30, ha='right', fontsize=8)
    ax2.set_ylabel('Avg. Throughput (Gbps)')
    ax2.set_title('(b) Goodput')
    for bar, val in zip(bars, throughputs):
        ax2.text(bar.get_x() + bar.get_width() / 2, bar.get_height() + 0.1,
                 f'{val:.1f}', ha='center', va='bottom', fontsize=7)

    # (c) Delay CDF
    for alg, fp in files.items():
        d = load_csv(fp)
        delays = np.sort(d['queue_delay']) * 1000
        cdf = np.arange(1, len(delays) + 1) / len(delays)
        ax3.plot(delays, cdf,
                 color=COLORS.get(alg, 'gray'),
                 linestyle=LINESTYLES.get(alg, '-'),
                 label=DISPLAY_NAME.get(alg, alg))
    ax3.set_xlabel('Queue Delay (ms)')
    ax3.set_ylabel('CDF')
    ax3.set_title('(c) Delay CDF')
    ax3.legend(fontsize=7)
    ax3.set_xlim(left=0)

    fig.tight_layout()
    save_fig(fig, fig_dir, 'fig4_S2_fairness')
    print("  ✓ fig4_S2_fairness                [Paper Fig. 4]")


# ============================================================
#  Fig 5 -- S3: tau sensitivity (goodput and delay vs tau)
# ============================================================
def plot_fig5_s3_tau_sensitivity(results_dir, fig_dir):
    """Dual-axis: throughput and queue spike duration vs prediction horizon tau.

    The queue spike duration is the average number of 1-ms samples with
    queue_delay > 0 during a ±20 ms window around each blockage event.
    """
    # --- Try loading per-tau time series CSVs for blockage-window metrics ---
    blockage_times = [5.0, 10.0, 15.0]
    window_half = 0.020  # ±20 ms

    # Map tau_ms -> filepath
    tau_files = {}
    for tau10 in range(0, 60):  # 0..59 covers tau 0..5.9 ms
        fname = f'LGCC-P_S3_tau_{tau10}tenths_ms.csv'
        fp = os.path.join(results_dir, fname)
        if os.path.exists(fp):
            tau_files[tau10 / 10.0] = fp

    # Also try the summary CSV for throughput
    summary_fp = os.path.join(results_dir, 'S3_tau_sweep.csv')
    summary_data = {}
    if os.path.exists(summary_fp):
        with open(summary_fp) as f:
            f.readline()
            for line in f:
                parts = line.strip().split(',')
                if len(parts) >= 3:
                    tau = float(parts[0])
                    tp = float(parts[2])
                    max_qd = float(parts[6]) if len(parts) > 6 and parts[6] else 0
                    summary_data.setdefault(tau, {'tp': [], 'max_qd': []})
                    summary_data[tau]['tp'].append(tp)
                    summary_data[tau]['max_qd'].append(max_qd)

    if not tau_files and not summary_data:
        print("  Skipping Fig 5: no S3 data found")
        return

    # Compute blockage-window metrics from time series
    taus = sorted(tau_files.keys()) if tau_files else sorted(summary_data.keys())
    tp_vals = []
    spike_durations = []  # average queue spike duration per event (ms)
    max_qdelays = []

    for tau in taus:
        if tau in tau_files:
            d = load_csv(tau_files[tau])
            t = d['time']
            qd = d['queue_delay']
            sr = d['send_rate']

            # Throughput
            tp_vals.append(np.mean(sr) / 1e9)

            # Max queue delay
            max_qdelays.append(np.max(qd) * 1000)

            # Spike duration: count ms-samples with qd > 0.01ms around blockage
            event_durations = []
            for bt in blockage_times:
                mask = (t >= bt - window_half) & (t <= bt + window_half)
                if np.any(mask):
                    window_qd = qd[mask]
                    # Count samples with queue delay > 10 µs
                    num_spike = np.sum(window_qd > 1e-5)
                    # Each sample is ~1 ms (recording interval)
                    dt_rec = t[1] - t[0] if len(t) > 1 else 0.001
                    event_durations.append(num_spike * dt_rec * 1000)  # ms
            spike_durations.append(np.mean(event_durations) if event_durations else 0)
        elif tau in summary_data:
            tp_vals.append(np.mean(summary_data[tau]['tp']) / 1e9)
            max_qdelays.append(np.mean(summary_data[tau]['max_qd']) * 1000)
            spike_durations.append(0)

    fig, ax1 = plt.subplots(figsize=(2.60, 1.55))
    ax2 = ax1.twinx()

    l1 = ax1.plot(taus, tp_vals, 'o-', color='steelblue', label='Throughput', markersize=5)
    l2 = ax2.plot(taus, spike_durations, 's--', color='coral', label='Spike duration', markersize=5)

    ax1.set_xlabel('Prediction Horizon $\\tau$ (ms)')
    ax1.set_ylabel('Throughput (Gbps)', color='steelblue')
    ax2.set_ylabel('Queue Spike Duration (ms)', color='coral')
    ax1.set_title('LGCC-P: Throughput & Disruption vs. $\\tau$')

    # Prevent matplotlib offset notation
    ax1.ticklabel_format(useOffset=False, axis='y')
    ax2.ticklabel_format(useOffset=False, axis='y')
    ax2.set_ylim(bottom=0)
    # Widen throughput axis to show flatness
    ax1.set_ylim(19.0, 20.0)

    lines = l1 + l2
    labels = [l.get_label() for l in lines]
    ax1.legend(lines, labels, loc='center right', fontsize=6)

    save_fig(fig, fig_dir, 'fig5_S3_tau_sensitivity')
    print("  ✓ fig5_S3_tau_sensitivity          [Paper Fig. 5]")


# ============================================================
#  Fig 6 -- S4: Two-hop per-hop queueing & e2e recovery
# ============================================================
def plot_fig6_s4_twohop(results_dir, fig_dir):
    """Two-panel: (a) rate time series, (b) e2e delay for all baselines."""
    files = {}
    for alg in BASELINES:
        found = find_results(results_dir, f'{alg}_S4_seed*.csv')
        if found:
            files[alg] = found[0]

    if len(files) < 2:
        print("  Skipping Fig 6: need at least 2 S4 baseline files")
        return

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(3.22, 2.30), sharex=True)

    first = load_csv(list(files.values())[0])
    t_cap = downsample(first['time'])
    cap = downsample(first['link_capacity']) / 1e9

    # Draw LGCC curves LAST so they are not buried under the baselines.
    plot_order = ([a for a in files if a not in ('LGCC-P', 'LGCC-R')]
                  + [a for a in ('LGCC-R', 'LGCC-P') if a in files])

    ax1.fill_between(t_cap, 0, cap, alpha=0.15, color='gray', label='Bottleneck cap.')
    for alg in plot_order:
        d = load_csv(files[alg])
        is_lgcc = alg in ('LGCC-P', 'LGCC-R')
        ax1.plot(bin_mean(d['time']), bin_mean(d['send_rate']) / 1e9,
                 color=COLORS.get(alg, 'gray'),
                 linestyle=LINESTYLES.get(alg, '-'),
                 label=DISPLAY_NAME.get(alg, alg),
                 alpha=0.95 if is_lgcc else 0.6,
                 zorder=3 if is_lgcc else 2)
    ax1.set_ylabel('Rate (Gb/s)')
    ax1.legend(fontsize=6, ncol=3, loc='lower right', framealpha=0.95)
    ax1.set_title('(a) Sender rate (two-hop chain)')
    ax1.set_ylim(bottom=0)

    # Peak-preserving decimation for the delay traces: the previous stride
    # decimation capped the plotted maxima and deleted short spikes.
    for alg in plot_order:
        d = load_csv(files[alg])
        is_lgcc = alg in ('LGCC-P', 'LGCC-R')
        ax2.plot(bin_mean(d['time']), bin_max(d['queue_delay']) * 1000,
                 color=COLORS.get(alg, 'gray'),
                 linestyle=LINESTYLES.get(alg, '-'),
                 label=DISPLAY_NAME.get(alg, alg),
                 alpha=0.95 if is_lgcc else 0.6,
                 zorder=3 if is_lgcc else 2)
    ax2.set_ylabel('Queue Delay (ms)')
    ax2.set_xlabel('Time (s)')
    ax2.legend(fontsize=6, ncol=3, loc='upper right', framealpha=0.95)
    ax2.set_title('(b) Queue delay')
    ax2.set_ylim(0, 0.48)

    fig.tight_layout()
    save_fig(fig, fig_dir, 'fig6_S4_twohop')
    print("  ✓ fig6_S4_twohop                   [Paper Fig. 6]")


# ============================================================
#  Fig 7 -- S5: HRLLC tail latency + deadline-miss rate
# ============================================================
def plot_fig7_s5_hrllc(results_dir, fig_dir):
    """Two-panel: (a) delay CDF with deadline marker, (b) throughput bars."""
    files = {}
    for alg in BASELINES:
        found = find_results(results_dir, f'{alg}_S5_seed*.csv')
        if found:
            files[alg] = found[0]

    if len(files) < 2:
        print("  Skipping Fig 7: need at least 2 S5 baseline files")
        return

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(3.22, 1.50))

    deadline_ms = 2.0  # Paper: 2 ms budget

    # (a) Delay CDF with deadline line
    for alg, fp in files.items():
        d = load_csv(fp)
        delays = np.sort(d['queue_delay']) * 1000
        cdf = np.arange(1, len(delays) + 1) / len(delays)
        ax1.plot(delays, cdf,
                 color=COLORS.get(alg, 'gray'),
                 linestyle=LINESTYLES.get(alg, '-'),
                 label=DISPLAY_NAME.get(alg, alg))
    ax1.axvline(deadline_ms, color='red', linestyle=':', linewidth=1,
                label='2 ms budget')
    ax1.set_xlabel('Queue Delay (ms)')
    ax1.set_ylabel('CDF')
    ax1.set_title('(a) Delay CDF (HRLLC)')
    ax1.legend(fontsize=5.5, loc='lower right')
    ax1.set_xlim(left=0)

    # (b) Throughput comparison
    algs = list(files.keys())
    tps = []
    for alg in algs:
        d = load_csv(files[alg])
        tps.append(np.mean(d['send_rate']) / 1e9)
    colors = [COLORS.get(a, 'gray') for a in algs]
    ax2.bar(range(len(algs)), tps, color=colors, edgecolor='black', linewidth=0.5)
    ax2.set_xticks(range(len(algs)))
    ax2.set_xticklabels([DISPLAY_NAME.get(a, a) for a in algs], rotation=30, ha='right', fontsize=6)
    ax2.set_ylabel('Avg. Throughput (Gb/s)')
    ax2.set_title('(b) Goodput Retention')

    fig.tight_layout()
    save_fig(fig, fig_dir, 'fig7_S5_hrllc')
    print("  ✓ fig7_S5_hrllc                    [Paper Fig. 7]")


# ============================================================
#  Fig 8 -- S6: Predictor mode comparison
# ============================================================
def plot_fig8_s6_predictor_comparison(results_dir, fig_dir):
    """Bar chart comparing predictor modes, averaged across all seeds.

    Metrics: throughput, p99.9 queue delay (the blockage-event tail), onset-only
    peak QD, and peak (max) QD. The p99.9 tail and the onset/peak metrics are the
    ones in which a perfect-precursor oracle actually dominates; the shallow p99
    used previously (single-seed) was dominated by sub-microsecond normal-operation
    queueing and was therefore an unreliable discriminator.
    """
    modes = ['reactive', 'learned', 'sensing', 'oracle']

    def per_seed_metrics(d):
        sr = d['send_rate']; lc = d['link_capacity']; qd = d['queue_delay']
        blk = d['blockage']; t = d['time']
        dt = t[1] - t[0] if len(t) > 1 else 0.001
        tp = np.mean(np.minimum(sr, lc)) / 1e9
        p999_qd = np.percentile(qd, 99.9) * 1e3
        max_qd = np.max(qd) * 1e3
        onsets = np.where(np.diff((blk > 0.5).astype(int)) == -1)[0] + 1
        window = int(0.010 / dt)
        peaks = [np.max(qd[max(0, i - window):min(len(qd), i + window)]) for i in onsets]
        onset_peak = (np.mean(peaks) * 1e3) if peaks else 0.0
        return tp, p999_qd, max_qd, onset_peak

    agg = {}
    for m in modes:
        files = find_results(results_dir, f'{m}_S6_seed*.csv')
        if not files:
            single = os.path.join(results_dir, f'{m}_S6.csv')
            files = [single] if os.path.exists(single) else []
        if not files:
            print(f"  Skipping Fig 8: no {m}_S6 time series found")
            return
        rows = np.array([per_seed_metrics(load_csv(f)) for f in files])
        agg[m] = {'mean': rows.mean(0),
                  'std': rows.std(0, ddof=1) if len(rows) > 1 else np.zeros(4),
                  'n': len(rows)}

    sfp = os.path.join(results_dir, 'S6_improved_metrics.csv')
    with open(sfp, 'w') as f:
        f.write('mode,n_seeds,throughput_Gbps,p999_qd_ms,max_qd_ms,onset_peak_qd_ms,'
                'throughput_sd,p999_sd,max_sd,onset_sd\n')
        for m in modes:
            mu, sd, n = agg[m]['mean'], agg[m]['std'], agg[m]['n']
            f.write(f"{m},{n},{mu[0]:.3f},{mu[1]:.4f},{mu[2]:.4f},{mu[3]:.4f},"
                    f"{sd[0]:.3f},{sd[1]:.4f},{sd[2]:.4f},{sd[3]:.4f}\n")

    fig, axes = plt.subplots(2, 2, figsize=(3.15, 2.35))
    x = np.arange(len(modes))
    mode_colors = ['#ff7f0e', '#1f77b4', '#2ca02c', '#8c564b']
    panels = [
        (0, 0, 0, 'Throughput (Gb/s)', '(a) Throughput'),
        (0, 1, 1, 'p99.9 QD (ms)', '(b) p99.9 Queue Delay'),
        (1, 0, 3, 'Onset Peak QD (ms)', '(c) Onset-Only Peak QD'),
        (1, 1, 2, 'Peak QD (ms)', '(d) Peak Queue Delay'),
    ]
    for r, c, k, ylabel, title in panels:
        ax = axes[r, c]
        vals = [agg[m]['mean'][k] for m in modes]
        errs = [agg[m]['std'][k] for m in modes]
        # Clip the lower whisker at zero: delays are non-negative.
        lower = [min(e, v) for e, v in zip(errs, vals)]
        ax.bar(x, vals, yerr=[lower, errs], capsize=2, color=mode_colors,
               edgecolor='black', linewidth=0.5, error_kw={'elinewidth': 0.7})
        ax.set_xticks(x)
        ax.set_xticklabels(modes, fontsize=5.5, rotation=20, ha='right')
        ax.set_ylabel(ylabel, fontsize=6.5)
        ax.tick_params(axis='y', labelsize=6)
        ax.set_title(title, fontsize=7)

    fig.tight_layout()
    save_fig(fig, fig_dir, 'fig8_S6_predictor_comparison')
    print("  [ok] fig8_S6_predictor_comparison     [Paper Fig. 8]")


# ============================================================
#  Table III -- Summary table (LaTeX)
# ============================================================
def generate_summary_table(results_dir, fig_dir):
    """Generate LaTeX Table III: mean across all seeds, all baselines per scenario."""

    def load_seeds(pattern):
        """Return concatenated array means across all matching seed files."""
        files = find_results(results_dir, pattern)
        if not files:
            return None
        datasets = [load_csv(f) for f in files]
        return datasets  # list of dicts

    def mean_goodput(datasets):
        return np.mean([np.mean(d['send_rate']) for d in datasets]) / 1e9

    def std_goodput(datasets):
        return np.std([np.mean(d['send_rate']) for d in datasets], ddof=1) / 1e9 if len(datasets) > 1 else 0.0

    def mean_peak_qd(datasets):
        return np.mean([np.max(d['queue_delay']) for d in datasets]) * 1000

    def std_peak_qd(datasets):
        return np.std([np.max(d['queue_delay']) for d in datasets], ddof=1) * 1000 if len(datasets) > 1 else 0.0

    def mean_fairness(datasets):
        vals = [np.mean(d['fairness']) for d in datasets if 'fairness' in d]
        return np.mean(vals) if vals else None

    def recovery_str(datasets):
        """Mean recovery time after t=15.01 s (S1 third blockage)."""
        rec_times = []
        for d in datasets:
            mask = d['time'] > 15.01
            if not np.any(mask):
                continue
            sub_t = d['time'][mask]
            sub_q = d['queue_delay'][mask]
            if len(sub_q) > 0 and sub_q[0] > 0.00005:
                recovered = np.where(sub_q < 0.00005)[0]
                if len(recovered) > 0:
                    rec_times.append((sub_t[recovered[0]] - sub_t[0]) * 1000)
        if rec_times:
            return f'${np.mean(rec_times):.1f}$\\,ms'
        return '--'

    rows = []
    midrules = set()  # scenario boundaries

    # ---- S1: all five baselines ----
    for alg in BASELINES:
        ds = load_seeds(f'{alg}_S1_seed*.csv')
        if ds is None:
            continue
        tp = mean_goodput(ds); tp_s = std_goodput(ds)
        pk = mean_peak_qd(ds); pk_s = std_peak_qd(ds)
        rec = recovery_str(ds)
        rows.append(('S1', alg, tp, tp_s, pk, pk_s, rec, None))
    midrules.add(len(rows))

    # ---- S2: all five baselines ----
    for alg in BASELINES:
        ds = load_seeds(f'{alg}_S2_seed*.csv')
        if ds is None:
            continue
        tp = mean_goodput(ds); tp_s = std_goodput(ds)
        pk = mean_peak_qd(ds); pk_s = std_peak_qd(ds)
        fair = mean_fairness(ds)
        rows.append(('S2', alg, tp, tp_s, pk, pk_s, None, fair))
    midrules.add(len(rows))

    # ---- S4: all five baselines ----
    for alg in BASELINES:
        ds = load_seeds(f'{alg}_S4_seed*.csv')
        if ds is None:
            continue
        tp = mean_goodput(ds); tp_s = std_goodput(ds)
        pk = mean_peak_qd(ds); pk_s = std_peak_qd(ds)
        rows.append(('S4', alg, tp, tp_s, pk, pk_s, None, None))
    midrules.add(len(rows))

    # ---- S5: all five baselines ----
    for alg in BASELINES:
        ds = load_seeds(f'{alg}_S5_seed*.csv')
        if ds is None:
            continue
        tp = mean_goodput(ds); tp_s = std_goodput(ds)
        pk = mean_peak_qd(ds); pk_s = std_peak_qd(ds)
        rows.append(('S5', alg, tp, tp_s, pk, pk_s, None, None))
    midrules.add(len(rows))

    # ---- S6: four predictor modes (five-seed summary if available) ----
    s6_modes = [
        ('reactive',  'LGCC-P (reactive)'),
        ('learned',   'LGCC-P (GRU-style)'),
        ('sensing',   'LGCC-P (sensing)'),
        ('oracle',    'LGCC-P (oracle)'),
    ]
    s6_summary = os.path.join(results_dir, 'S6_predictor_comparison.csv')
    if os.path.exists(s6_summary):
        d = load_csv(s6_summary)
        modes = np.array(d['mode'])
        for mode, label in s6_modes:
            mask = modes == mode
            if not np.any(mask):
                continue
            tp_values = d['throughput_bps'][mask] / 1e9
            pk_values = d['max_qdelay_s'][mask] * 1000
            rows.append(('S6', label,
                         float(np.mean(tp_values)), float(np.std(tp_values, ddof=1)),
                         float(np.mean(pk_values)), float(np.std(pk_values, ddof=1)),
                         None, None))
    else:
        for fname, label in s6_modes:
            f = os.path.join(results_dir, f'{fname}_S6.csv')
            if not os.path.exists(f):
                continue
            d = load_csv(f)
            tp = np.mean(d['send_rate']) / 1e9
            pk = np.max(d['queue_delay']) * 1000
            rows.append(('S6', label, tp, 0.0, pk, 0.0, None, None))  # single run fallback

    if not rows:
        print("  Skipping Table III: no result files found")
        return

    # ---- determine best (lowest) peak delay per scenario ----
    from collections import defaultdict
    scenario_min_pk = defaultdict(lambda: float('inf'))
    for r in rows:
        scen, _, _, _, pk, _, _, _ = r
        if pk is not None and pk < scenario_min_pk[scen]:
            scenario_min_pk[scen] = pk

    # ---- write LaTeX ----
    out_path = os.path.join(fig_dir, 'table_results_summary.tex')
    with open(out_path, 'w') as f:
        f.write("% Auto-generated by plot_results.py\n")
        f.write("\\begin{tabular}{llrrrr}\n\\toprule\n")
        f.write("Scenario & Scheme & Goodput ($\\pm\\sigma$) & Peak delay ($\\pm\\sigma$) & Fairness \\\\\n")
        f.write("\\midrule\n")
        prev_scen = None
        for i, (scen, alg, tp, tp_s, pk, pk_s, rec, fair) in enumerate(rows):
            if prev_scen is not None and scen != prev_scen:
                f.write("\\midrule\n")
            prev_scen = scen
            # Goodput: mean ± σ (suppress if σ rounds to 0.00)
            if tp_s >= 0.005:
                tp_str = f'{tp:.1f}$\\,\\pm\\,${tp_s:.2f}\\,Gbps'
            else:
                tp_str = f'{tp:.1f}\\,Gbps'
            # Peak delay: mean ± σ (suppress if σ rounds to 0.00)
            pk_base = f'{pk:.2f}\\,ms'
            if pk_s >= 0.005:
                pk_str = f'{pk_base} $\\pm$ {pk_s:.2f}\\,ms'
            else:
                pk_str = pk_base
            if abs(pk - scenario_min_pk[scen]) < 0.005:
                pk_str = f'\\textbf{{{pk_str}}}'
            fair_str = f'{fair:.3f}' if fair is not None else '--'
            f.write(f"{scen} & {DISPLAY_NAME.get(alg, alg)} & {tp_str} & {pk_str} & {fair_str} \\\\\n")
        f.write("\\bottomrule\n\\end{tabular}\n")

    print(f"  ✓ table_results_summary.tex        [Paper Table III]")


# ============================================================
#  Fig 9 -- Packet-level S1 corroboration
# ============================================================
def plot_fig9_packet_s1(pkt_dir, fig_dir):
    """Three-panel time-series: link/carrying capacity, throughput, queue delay."""
    files = {
        'LGCC-P': os.path.join(pkt_dir, 'LGCC-P_pkt_S1.csv'),
        'LGCC-R': os.path.join(pkt_dir, 'LGCC-R_pkt_S1.csv'),
        'CUBIC':  os.path.join(pkt_dir, 'CUBIC_pkt_S1.csv'),
        'BBR':    os.path.join(pkt_dir, 'BBR_pkt_S1.csv'),
    }

    # Check all files exist
    for lbl, fp in files.items():
        if not os.path.exists(fp):
            print(f"  [skip] fig9_pkt_S1: missing {fp}")
            return

    datasets = {lbl: load_csv(fp) for lbl, fp in files.items()}

    COLORS9 = {
        'LGCC-P': '#1f77b4',
        'LGCC-R': '#ff7f0e',
        'CUBIC':  '#9467bd',
        'BBR':    '#d62728',
    }
    LS9 = {
        'LGCC-P': '-',
        'LGCC-R': '--',
        'CUBIC':  (0, (3, 1, 1, 1)),
        'BBR':    ':',
    }
    LABELS9 = {'LGCC-P': 'LGCC-P (τ=5ms)', 'LGCC-R': 'LGCC-R', 'CUBIC': 'CUBIC', 'BBR': 'BBR'}

    fig, axes = plt.subplots(3, 1, figsize=(3.5, 5.5), sharex=True)
    fig.subplots_adjust(hspace=0.08)

    d = datasets['LGCC-P']
    t = d['time']

    # ── Panel 1: link capacity + LGCC-P carrying capacity ──
    ax = axes[0]
    ax.step(t, d['link_capacity'] / 1e9, color='black', lw=1.0, where='post', label='Link cap.')
    ax.step(t, d['carrying_capacity'] / 1e9, color=COLORS9['LGCC-P'], lw=1.2,
            where='post', linestyle='--', label='Carrying cap.\n(LGCC-P)')
    ax.set_ylabel('Capacity (Gbps)')
    ax.set_ylim(-0.05, 1.25)
    ax.legend(loc='upper right', fontsize=7, ncol=1)
    ax.set_title('(a) Packet-level S1 corroboration', fontsize=9, pad=3)

    # ── Panel 2: throughput ──
    ax = axes[1]
    for lbl in ['LGCC-P', 'LGCC-R', 'CUBIC', 'BBR']:
        d2 = datasets[lbl]
        ax.plot(d2['time'], d2['send_rate'] / 1e9,
                color=COLORS9[lbl], linestyle=LS9[lbl],
                lw=1.0, label=LABELS9[lbl])
    ax.set_ylabel('Throughput (Gbps)')
    ax.set_ylim(-0.05, 1.15)
    ax.legend(loc='lower right', fontsize=7, ncol=2)

    # ── Panel 3: queue delay (log-scale to show LGCC-P advantage) ──
    ax = axes[2]
    for lbl in ['LGCC-P', 'LGCC-R', 'CUBIC', 'BBR']:
        d3 = datasets[lbl]
        qd_ms = d3['queue_delay'] * 1e3
        # Clip zeros for log scale
        qd_ms_plot = np.where(qd_ms < 0.005, 0.005, qd_ms)
        ax.plot(d3['time'], qd_ms_plot,
                color=COLORS9[lbl], linestyle=LS9[lbl],
                lw=1.0, label=LABELS9[lbl])
    ax.set_yscale('log')
    ax.set_ylabel('Queue delay (ms)')
    ax.set_xlabel('Time (s)')
    ax.set_xlim(0, 8.5)
    ax.legend(loc='upper right', fontsize=7, ncol=2)

    # Mark blockage intervals
    for ax in axes:
        for t0 in [2.0, 4.0, 6.0]:
            ax.axvspan(t0, t0 + 0.010, color='gray', alpha=0.15, zorder=0)

    save_fig(fig, fig_dir, 'fig9_pkt_S1')
    print("  ✓ fig9_pkt_S1                       [Packet-level corroboration]")


# ============================================================
#  Main
# ============================================================
def main():
    parser = argparse.ArgumentParser(
        description='Plot LGCC sub-THz results (paper Figs 2--8)')
    parser.add_argument('--results-dir', default='results',
                        help='Results directory')
    parser.add_argument('--figures-dir', default='figures',
                        help='Figures output directory')
    args = parser.parse_args()

    os.makedirs(args.figures_dir, exist_ok=True)

    print(f"Generating figures from {args.results_dir} -> {args.figures_dir}")
    print(f"(Fig. 1 is a system-model diagram -- not generated from simulation.)\n")

    plot_fig2_s1_reactive_vs_predictive(args.results_dir, args.figures_dir)
    plot_fig3_s1_all_baselines(args.results_dir, args.figures_dir)
    plot_fig4_s2_fairness(args.results_dir, args.figures_dir)
    plot_fig5_s3_tau_sensitivity(args.results_dir, args.figures_dir)
    plot_fig6_s4_twohop(args.results_dir, args.figures_dir)
    plot_fig7_s5_hrllc(args.results_dir, args.figures_dir)
    plot_fig8_s6_predictor_comparison(args.results_dir, args.figures_dir)
    generate_summary_table(args.results_dir, args.figures_dir)

    pkt_dir = os.path.join(args.results_dir, 'packet_level')
    if os.path.isdir(pkt_dir):
        plot_fig9_packet_s1(pkt_dir, args.figures_dir)

    print(f"\nDone. Figures saved to {args.figures_dir}/")


if __name__ == '__main__':
    main()

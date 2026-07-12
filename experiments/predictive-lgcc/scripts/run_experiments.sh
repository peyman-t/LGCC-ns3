#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

#
# run_experiments.sh
#
# Run all LGCC sub-THz experiments and generate figures.
#
# Prerequisites: Python 3 with NumPy, pandas, and Matplotlib.
#
# Usage:
#   bash experiments/predictive-lgcc/scripts/run_experiments.sh
#

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../../lib/ns3.sh
source "$SCRIPT_DIR/../../lib/ns3.sh"
ROOT="$(lgcc_repo_root)"
NS3_DIR="$(lgcc_ns3_dir)"
RESULTS_DIR="${RESULTS_DIR:-$NS3_DIR/results/predictive-lgcc}"
FIGURES_DIR="${FIGURES_DIR:-$ROOT/figures/predictive-lgcc}"
ANALYSIS_DIR="$ROOT/experiments/predictive-lgcc/analysis"

mkdir -p "$RESULTS_DIR" "$FIGURES_DIR"

echo "============================================================"
echo "  LGCC Sub-THz ns-3 Experiment Suite"
echo "============================================================"
echo ""
echo "ns-3 directory: $NS3_DIR"
echo "Results:        $RESULTS_DIR"
echo "Figures:        $FIGURES_DIR"
echo ""

# ---- Build ----
echo ">>> Building ns-3 with lgcc-subthz module..."
cd "$NS3_DIR"
./ns3 configure -d default --enable-examples --enable-tests
./ns3 build lgcc-subthz lgcc-experiment-runner
echo ""

# ---- Run All Experiments ----
echo ">>> Running all scenarios (S1--S6)..."
./ns3 run "lgcc-experiment-runner --scenario=0 --output=$RESULTS_DIR --seed=42 --seeds=10"
echo ""

# ---- Alternatively, run individual scenarios ----
# echo ">>> Scenario S1: Single-flow abrupt blockage, 140-GHz hotspot"
# ./ns3 run "lgcc-experiment-runner --scenario=1 --output=$RESULTS_DIR --seed=42 --seeds=10"

# ---- Generate Figures ----
echo ">>> Generating publication figures..."
python3 "$ANALYSIS_DIR/plot_results.py" \
    --results-dir "$RESULTS_DIR" \
    --figures-dir "$FIGURES_DIR"

echo ""
echo "============================================================"
echo "  All experiments complete!"
echo ""
echo "  Results: $RESULTS_DIR/"
echo "  Figures: $FIGURES_DIR/"
echo "  LaTeX:   $RESULTS_DIR/table_*.tex"
echo "============================================================"

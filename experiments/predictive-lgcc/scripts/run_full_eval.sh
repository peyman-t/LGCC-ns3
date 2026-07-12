#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

# Comprehensive re-evaluation with the trained GRU predictor and the corrected
# fluid baselines (CUBIC epoch reset + once-per-RTT congestion events).
#
# Deterministic scenarios (S1,S3,S5) use 5 seeds (near-zero across-seed variance);
# stochastic scenarios (S2,S4,S6) use 20 seeds for tighter confidence.
#
# Usage: bash run_full_eval.sh [gru_weights_path] [out_dir]
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../../lib/ns3.sh
source "$SCRIPT_DIR/../../lib/ns3.sh"
NS3_DIR="$(lgcc_ns3_dir)"
cd "$NS3_DIR"
W=${1:-$(lgcc_weights_file)}
OUT=${2:-$NS3_DIR/results/predictive-full}
RUN="./ns3 run --no-build"

if [ -e "$OUT" ] && [ -n "$(ls -A "$OUT" 2>/dev/null)" ]; then
  echo "ERROR: $OUT exists and is not empty; move it aside first." >&2
  exit 1
fi
mkdir -p "$OUT"
echo "=== full eval -> $OUT (weights: $W) ==="

$RUN "lgcc-experiment-runner --scenario=1 --seeds=5  --output=$OUT"
$RUN "lgcc-experiment-runner --scenario=3 --seeds=5  --output=$OUT"
$RUN "lgcc-experiment-runner --scenario=5 --seeds=5  --output=$OUT"
$RUN "lgcc-experiment-runner --scenario=2 --seeds=20 --output=$OUT"
$RUN "lgcc-experiment-runner --scenario=4 --seeds=20 --output=$OUT"
$RUN "lgcc-experiment-runner --scenario=6 --seeds=20 --gruWeights=$W --output=$OUT"

echo "FULL-EVAL-DONE -> $OUT"

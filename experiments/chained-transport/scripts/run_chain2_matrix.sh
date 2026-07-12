#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

# Experiment matrix for the chained-transport paper (E1-E5).
#
# Usage: bash run_chain2_matrix.sh [results-subdir]
#
# The script refuses to reuse a non-empty results directory (no silent mixing
# of stale and fresh traces), logs every run, and stops on the first failure
# of a foreground step; per-run failures surface in the logs and the final
# completeness check.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../../lib/ns3.sh
source "$SCRIPT_DIR/../../lib/ns3.sh"
NS3_DIR="$(lgcc_ns3_dir)"
SUB="${1:-chain2}"
cd "$NS3_DIR"
R="results/$SUB"
if [ -e "$R" ] && [ -n "$(ls -A "$R" 2>/dev/null)" ]; then
  echo "ERROR: $R exists and is not empty; move it aside first." >&2
  exit 1
fi
mkdir -p "$R"/e1 "$R"/e2 "$R"/e3 "$R"/e4 "$R"/e5 "$R"/logs

SPLIT="$(lgcc_binary "$NS3_DIR" ton-split-chain default)"
COEX="$(lgcc_binary "$NS3_DIR" ton-chain-coexist default)"
CHAIN="$(lgcc_binary "$NS3_DIR" ton-lgcc-chain default)"
CHAIN3="$(lgcc_binary "$NS3_DIR" ton-lgcc-chain3 default)"

STOCH="--scenario=stochastic --lambda=1.0 --durationMean=0.01 --durationJitter=0.005 --warmup=1.0 --simTime=8.5"
SEEDS="1 2 3 4 5 6 7 8 9 10"

run() { # run <logname> <cmd...>
  local log="$R/logs/$1.log"; shift
  ( "$@" >"$log" 2>&1 || echo "FAILED: $log" >>"$R/logs/FAILURES" ) &
}

# E1: isolation under stochastic blockage
for CFG in "none cubic e2e_cubic" "split cubic split_cubic" "none bbr e2e_bbr" "split bbr split_bbr"; do
  set -- $CFG
  for S in $SEEDS; do
    run "e1_${3}_s$S" $SPLIT $STOCH --relayMode=$1 --tcp=$2 --numFlows=5 --seed=$S --RngRun=$S --output=$R/e1/${3}_s$S.csv
  done
  wait; echo "E1 $3 done"
done
for S in $SEEDS; do
  run "e1_chain_s$S" $CHAIN $STOCH --queue=proxy --numFlows=5 --seed=$S --RngRun=$S --output=$R/e1/chain_lgcc_s$S.csv
done
wait; echo "E1 chain_lgcc done"

# E2: scaling (12-s runs for N>=10 so the convergence criterion has room)
for N in 2 5 10 20; do
  T=5; [ "$N" -ge 10 ] && T=12
  for RUN in 1 2 3 4 5; do
    run "e2_l2_n${N}_r$RUN" $CHAIN  --numFlows=$N --stagger=0.1 --simTime=$T --queue=proxy --RngRun=$RUN --diag=$R/e2/l2_n${N}_r${RUN}_diag.csv --output=$R/e2/l2_n${N}_r${RUN}.csv
    run "e2_l3_n${N}_r$RUN" $CHAIN3 --numFlows=$N --stagger=0.1 --simTime=$T --RngRun=$RUN --output=$R/e2/l3_n${N}_r${RUN}.csv
  done
  wait; echo "E2 N=$N done"
done

# E3: coexistence
for CFG in "proxy cubic coex_proxy_cubic" "red cubic coex_red_cubic" "red bbr coex_red_bbr"; do
  set -- $CFG
  for S in $SEEDS; do
    run "e3_${3}_r$S" $COEX --numFlows=5 --crossFlows=5 --crossTcp=$2 --queue=$1 --simTime=5 --RngRun=$S --output=$R/e3/${3}_r$S.csv
  done
  wait; echo "E3 $3 done"
done
for S in $SEEDS; do
  run "e3_blk_s$S" $COEX --numFlows=5 --crossFlows=5 --crossTcp=cubic --queue=red $STOCH --seed=$S --RngRun=$S --output=$R/e3/coexblk_red_cubic_s$S.csv
done
wait; echo "E3 blockage done"

# E4: churn
for RUN in $SEEDS; do
  run "e4_r$RUN" $COEX --numFlows=6 --churnStop=3.0 --joinFlows=3 --churnJoin=5.0 --queue=proxy --simTime=8 --stagger=0.15 --RngRun=$RUN --output=$R/e4/churn_r$RUN.csv
done
wait; echo "E4 done"

# E5: loop-delay heterogeneity
for RUN in 1 2 3 4 5; do
  for BD in 0.5ms 5ms; do
    run "e5_bd${BD}_r$RUN" $COEX --numFlows=5 --crossFlows=0 --queue=proxy --bDelay=$BD --blkStart=2.0 --blkDur=0.1 --simTime=4 --RngRun=$RUN --output=$R/e5/blk_bd${BD}_r$RUN.csv
  done
done
wait; echo "E5 done"

echo "expected result CSVs: 150 (+20 E2 diag CSVs)"
if [ -f "$R/logs/FAILURES" ]; then
  echo "SOME RUNS FAILED:"; cat "$R/logs/FAILURES"; exit 1
fi
EXPECTED=170
ACTUAL=$(find "$R"/e1 "$R"/e2 "$R"/e3 "$R"/e4 "$R"/e5 -name '*.csv' | wc -l)
echo "actual: $ACTUAL"
if [ "$ACTUAL" -ne "$EXPECTED" ]; then
  echo "INCOMPLETE MATRIX: expected $EXPECTED CSV files, found $ACTUAL" >&2
  exit 1
fi
echo MATRIXDONE

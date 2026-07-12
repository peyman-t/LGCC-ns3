#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

# Targeted post-review simulations for the chained-transport paper.
# Usage: NS3_DIR=/path/to/ns-3 bash run_extension_matrix.sh <subdir> <category>
# Categories: highn | e2 | e5 | fairness | relay
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../../lib/ns3.sh
source "$SCRIPT_DIR/../../lib/ns3.sh"
NS3_DIR="$(lgcc_ns3_dir)"
SUB="${1:-chain2_extension_20260712}"
CAT="${2:?choose highn, e2, e5, fairness, or relay}"
cd "$NS3_DIR"
ROOT="results/$SUB"
R="$ROOT/$CAT"
if [ -e "$R" ] && [ -n "$(ls -A "$R" 2>/dev/null)" ]; then
  echo "ERROR: $R exists and is not empty" >&2
  exit 1
fi
mkdir -p "$R" "$ROOT/logs/$CAT"

CHAIN="$(lgcc_binary "$NS3_DIR" ton-lgcc-chain optimized)"
CHAIN3="$(lgcc_binary "$NS3_DIR" ton-lgcc-chain3 optimized)"
SPLIT="$(lgcc_binary "$NS3_DIR" ton-split-chain optimized)"
COEX="$(lgcc_binary "$NS3_DIR" ton-chain-coexist optimized)"

run() {
  local name="$1"; shift
  ( "$@" >"$ROOT/logs/$CAT/$name.log" 2>&1 ||
    echo "FAILED: $name" >>"$ROOT/logs/$CAT/FAILURES" ) &
}
check_group() {
  wait
  if [ -f "$ROOT/logs/$CAT/FAILURES" ]; then
    cat "$ROOT/logs/$CAT/FAILURES" >&2
    exit 1
  fi
}

case "$CAT" in
  highn)
    # 2x2 mechanism isolation: Bernoulli/periodic marking x guards on/off.
    for N in 10 20; do
      for CFG in "bern_prod 0 1 0.7" "periodic_prod 1 1 0.7" \
                 "bern_noguard 0 0 0" "periodic_noguard 1 0 0"; do
        set -- $CFG; LABEL=$1; DET=$2; APP=$3; BACK=$4
        for RUN in 1 2 3 4 5; do
          run "n${N}_${LABEL}_r${RUN}" "$CHAIN" --numFlows="$N" --stagger=0.1 \
            --simTime=12 --queue=proxy --deterministicMarking="$DET" \
            --appGuard="$APP" --backoff="$BACK" --RngRun="$RUN" \
            --diag="$R/n${N}_${LABEL}_r${RUN}_diag.csv" \
            --output="$R/n${N}_${LABEL}_r${RUN}.csv"
        done
        check_group
        echo "highn N=$N $LABEL done"
      done
    done
    EXPECTED=80
    ;;

  e2)
    # Complete L2 to ten seeds and export L3 terminal diagnostics for ten seeds.
    for N in 2 5 10 20; do
      T=5; [ "$N" -ge 10 ] && T=12
      for RUN in 6 7 8 9 10; do
        run "l2_n${N}_r${RUN}" "$CHAIN" --numFlows="$N" --stagger=0.1 \
          --simTime="$T" --queue=proxy --RngRun="$RUN" \
          --diag="$R/l2_n${N}_r${RUN}_diag.csv" \
          --output="$R/l2_n${N}_r${RUN}.csv"
      done
      check_group
      for RUN in 1 2 3 4 5 6 7 8 9 10; do
        run "l3_n${N}_r${RUN}" "$CHAIN3" --numFlows="$N" --stagger=0.1 \
          --simTime="$T" --RngRun="$RUN" \
          --diag="$R/l3_n${N}_r${RUN}_diag.csv" \
          --output="$R/l3_n${N}_r${RUN}.csv"
      done
      check_group
      echo "e2 N=$N done"
    done
    EXPECTED=120
    ;;

  e5)
    for RUN in 6 7 8 9 10; do
      for BD in 0.5ms 5ms; do
        run "bd${BD}_r${RUN}" "$COEX" --numFlows=5 --crossFlows=0 \
          --queue=proxy --bDelay="$BD" --blkStart=2.0 --blkDur=0.1 \
          --simTime=4 --RngRun="$RUN" --output="$R/blk_bd${BD}_r${RUN}.csv"
      done
    done
    check_group
    EXPECTED=10
    ;;

  fairness)
    STOCH="--scenario=stochastic --lambda=1.0 --durationMean=0.01 --durationJitter=0.005 --warmup=1.0"
    for TCP in cubic bbr; do
      for SCEN in steady stochastic; do
        for RUN in 1 2 3 4 5 6 7 8 9 10; do
          EXTRA="--scenario=single --blkStart=0"
          [ "$SCEN" = stochastic ] && EXTRA="$STOCH --seed=$RUN"
          # shellcheck disable=SC2086
          run "${TCP}_${SCEN}_r${RUN}" "$SPLIT" --relayMode=split --tcp="$TCP" \
            --numFlows=5 --stagger=0.1 --simTime=30 --RngRun="$RUN" $EXTRA \
            --output="$R/${TCP}_${SCEN}_r${RUN}.csv"
        done
        check_group
        echo "fairness $TCP $SCEN done"
      done
    done
    EXPECTED=40
    ;;

  relay)
    # 0.1% of nominal is the near-outage case; a literal zero-rate ns-3 link
    # is invalid. Three seeds per stress point, both two- and three-loop chains.
    for DUR in 0.01 0.05 0.10; do
      for LEVEL in 500000000 100000000 1000000; do
        for RUN in 1 2 3; do
          run "l2_d${DUR}_b${LEVEL}_r${RUN}" "$CHAIN" --numFlows=5 --stagger=0.1 \
            --simTime=4 --queue=proxy --blkStart=2 --blkDur="$DUR" \
            --blkBps="$LEVEL" --RngRun="$RUN" \
            --output="$R/l2_d${DUR}_b${LEVEL}_r${RUN}.csv"
          run "l3_d${DUR}_b${LEVEL}_r${RUN}" "$CHAIN3" --numFlows=5 --stagger=0.1 \
            --simTime=4 --blkStart=2 --blkDur="$DUR" --blkBps="$LEVEL" \
            --RngRun="$RUN" --output="$R/l3_d${DUR}_b${LEVEL}_r${RUN}.csv"
        done
        check_group
        echo "relay duration=$DUR level=$LEVEL done"
      done
    done
    EXPECTED=54
    ;;

  *) echo "unknown category: $CAT" >&2; exit 2 ;;
esac

ACTUAL=$(find "$R" -name '*.csv' | wc -l)
echo "$CAT expected=$EXPECTED actual=$ACTUAL"
[ "$ACTUAL" -eq "$EXPECTED" ] || exit 1
echo "${CAT^^}DONE"

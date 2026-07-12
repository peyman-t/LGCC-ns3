#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

# Refresh of the manuscript's single-flow packet-level experiments on the
# current stack (PrimalDual snaps, fixed ECN, RED 1/100 qw=0.05, alpha=0.2,
# buffer 1666, backoff 0.7).  Uniform AQM and buffer for all algorithms.
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=../../lib/ns3.sh
source "$SCRIPT_DIR/../../lib/ns3.sh"
NS3_DIR="$(lgcc_ns3_dir)"
cd "$NS3_DIR"
BIN="$(lgcc_binary "$NS3_DIR" ton-lgcc-loop default)"
OUT="${OUT:-$NS3_DIR/results/pkt_refresh}"
if [ -e "$OUT" ] && [ -n "$(ls -A "$OUT" 2>/dev/null)" ]; then
  echo "ERROR: $OUT exists and is not empty; move it aside first." >&2
  exit 1
fi
mkdir -p "$OUT"

CFG="--numFlows=1 --simTime=8.5 --queue=red --redMinPkts=1 --redMaxPkts=100 --bufPkts=1666 --backoff=0.7 --method=PrimalDual --alpha=0.2 --qw=0.05"
RND="--scenario=random-single --randomStartMin=1.2 --randomStartMax=2.2 --durationMean=0.01 --durationJitter=0.002"

# A: S1 deterministic (blockages at t=2,4,6; 10 ms; 1G->100M)
$BIN $CFG --scenario=deterministic --mode=lgcc-p --tau=0.005 --output=$OUT/s1_lgccp.csv >/dev/null 2>&1 &
$BIN $CFG --scenario=deterministic --mode=lgcc-r --output=$OUT/s1_lgccr.csv >/dev/null 2>&1 &
$BIN $CFG --scenario=deterministic --mode=cubic --output=$OUT/s1_cubic.csv >/dev/null 2>&1 &
$BIN $CFG --scenario=deterministic --mode=bbr --output=$OUT/s1_bbr.csv >/dev/null 2>&1 &
# tau sweep (tau=0 row comes from lgcc-r)
for T in 0.001 0.002 0.003 0.004 0.005; do
  $BIN $CFG --scenario=deterministic --mode=lgcc-p --tau=$T --output=$OUT/tau_$T.csv >/dev/null 2>&1 &
done
wait
echo batchA

# B: randomized single blockage, 20 seeds x 4 algorithms
for M in lgcc-p lgcc-r cubic bbr; do
  for S in 1 2 3 4 5 6 7 8 9 10; do
    $BIN $CFG $RND --mode=$M --tau=0.005 --seed=$S --output=$OUT/rnd_${M}_s$S.csv >/dev/null 2>&1 &
  done
  wait
  for S in 11 12 13 14 15 16 17 18 19 20; do
    $BIN $CFG $RND --mode=$M --tau=0.005 --seed=$S --output=$OUT/rnd_${M}_s$S.csv >/dev/null 2>&1 &
  done
  wait
  echo batchB-$M
done

# C: learned + sensing predictors over the same seeds
for M in learned sensing; do
  for S in 1 2 3 4 5 6 7 8 9 10; do
    $BIN $CFG $RND --mode=$M --seed=$S --output=$OUT/rnd_${M}_s$S.csv >/dev/null 2>&1 &
  done
  wait
  for S in 11 12 13 14 15 16 17 18 19 20; do
    $BIN $CFG $RND --mode=$M --seed=$S --output=$OUT/rnd_${M}_s$S.csv >/dev/null 2>&1 &
  done
  wait
  echo batchC-$M
done
echo REFRESHDONE

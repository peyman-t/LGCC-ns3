#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NS3_DIR="${NS3_DIR:-$ROOT/ns-3-dev}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

cd "$NS3_DIR"
./ns3 run --no-build "lgcc-packet-s1 --simTime=0.2 --mode=lgcc-r --output=$OUT/packet.csv"
./ns3 run --no-build "ton-lgcc-loop --simTime=0.3 --numFlows=1 --scenario=deterministic --mode=lgcc-r --output=$OUT/loop.csv"
./ns3 run --no-build "ton-lgcc-chain --simTime=0.3 --numFlows=1 --output=$OUT/chain.csv"

for file in "$OUT/packet.csv" "$OUT/loop.csv" "$OUT/chain.csv"; do
  [ -s "$file" ] || { echo "ERROR: smoke test did not produce $file" >&2; exit 1; }
done

echo "LGCC smoke tests passed."

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PROFILE="${1:-default}"

if [ ! -f "$ROOT/ns-3-dev/ns3" ]; then
  echo "Initializing the ns-3 submodule..."
  git -C "$ROOT" submodule update --init --recursive
fi

bash "$ROOT/tools/apply-patches.sh"

cd "$ROOT/ns-3-dev"
./ns3 configure -d "$PROFILE" --enable-examples --enable-tests
./ns3 build lgcc-subthz lgcc-packet-s1 lgcc-experiment-runner \
  ton-lgcc-loop ton-packet-eval \
  ton-lgcc-chain ton-lgcc-chain3 ton-split-chain ton-chain-coexist

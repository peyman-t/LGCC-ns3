#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NS3_DIR="$ROOT/ns-3-dev"
PATCH="$ROOT/patches/ns-3.46.1-peer-rwnd.patch"

if git -C "$NS3_DIR" apply --reverse --check "$PATCH" 2>/dev/null; then
  echo "ns-3 peer-rwnd patch is already applied."
elif git -C "$NS3_DIR" apply --check "$PATCH"; then
  git -C "$NS3_DIR" apply "$PATCH"
  echo "Applied ns-3 peer-rwnd patch."
else
  echo "ERROR: peer-rwnd patch does not apply cleanly to the ns-3 submodule." >&2
  exit 1
fi

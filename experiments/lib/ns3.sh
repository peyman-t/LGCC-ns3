#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Peyman Teymoori


lgcc_repo_root() {
  local source_dir
  source_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  cd "$source_dir/../.." && pwd
}

lgcc_ns3_dir() {
  printf '%s\n' "${NS3_DIR:-$(lgcc_repo_root)/ns-3-dev}"
}

lgcc_weights_file() {
  printf '%s\n' "$(lgcc_repo_root)/ns-3-external-contrib/lgcc-subthz/model/gru_weights.txt"
}

lgcc_binary() {
  local ns3_dir="$1" target="$2" profile="$3" binary
  binary="$(find "$ns3_dir/build/contrib/lgcc-subthz/examples" -type f \
    -name "ns3.*-${target}-${profile}" -perm -111 -print -quit 2>/dev/null)"
  if [ -z "$binary" ]; then
    echo "ERROR: missing $target ($profile); configure and build examples first" >&2
    return 1
  fi
  printf '%s\n' "$binary"
}

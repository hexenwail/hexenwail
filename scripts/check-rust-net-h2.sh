#!/usr/bin/env bash
# Hexen II driver tables, loopback and UDP: independent of HexenWorld's gate.
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
echo '== Hexen II native transport fixtures (client and dedicated) =='
WORKDIR="$work/fixture" bash "$root/scripts/check-rust-net-h2-fixture.sh"
build=$(rust_gate_engine_build "$work")
for tgt in hexenwail h2ded; do
  # Captured, not piped into grep -q: grep -q exits at the first line, find
  # (or nm below) dies of SIGPIPE, and pipefail turns the pipeline false, so
  # what it found went unseen.
  found=$(find "$build/CMakeFiles/$tgt.dir" -type f \
      \( -name 'net_bsd.c.o' -o -name 'net_udp.c.o' -o -name 'net_loop.c.o' \) || true)
  if [ -n "$found" ]; then
    echo "FAIL: $tgt still compiles a Hexen II transport C original" >&2
    exit 1
  fi
  for sym in net_drivers net_landrivers UDP_Init; do
    n=$(nm -g --defined-only "$build/bin/$tgt" | grep -cE " [A-Z] $sym\$" || true)
    [ "$n" -eq 1 ] || { echo "FAIL: $tgt defines $sym $n times" >&2; exit 1; }
  done
done
for sym in Loop_Init Loop_Connect; do
  n=$(nm -g --defined-only "$build/bin/hexenwail" | grep -cE " [A-Z] $sym\$" || true)
  [ "$n" -eq 1 ] || { echo "FAIL: hexenwail defines $sym $n times" >&2; exit 1; }
done
syms=$(nm -g --defined-only "$build/bin/h2ded")
if grep -qE ' [A-Z] Loop_Init$' <<<"$syms"; then
  echo 'FAIL: h2ded unexpectedly exports loopback' >&2; exit 1;
fi
syms=$(nm -g --defined-only "$build/bin/hwsv")
if grep -qE ' [A-Z] (Loop_Init|UDP_Init|net_drivers)$' <<<"$syms"; then
  echo 'FAIL: hwsv unexpectedly exports Hexen II transport' >&2; exit 1;
fi
echo 'PASS: Hexen II transport replay, archive symbol ownership and no C transport objects'

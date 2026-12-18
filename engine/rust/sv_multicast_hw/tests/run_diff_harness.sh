#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_multicast_hw}"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -O2 -Wall -Wno-unused-function
       -fno-fast-math -ffp-contract=off -ffunction-sections -fdata-sections)
rename=()
for symbol in SV_Multicast SV_MulticastSpecific SV_StopSound SV_UpdateSoundPos SV_StartSound \
              SV_StartParticle SV_StartParticle2 SV_StartParticle3 SV_StartParticle4 SV_StartRainEffect; do
	rename+=("-D$symbol=c_$symbol")
done
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
cc "${flags[@]}" "${rename[@]}" -c "$here/original.c" -o "$OUT/original.o"
cc "${flags[@]}" "$here/diff_harness.c" "$engine/rust/sv_multicast_hw_target.c" \
	"$OUT/original.o" "$RUST_LIB" "$gc" -lm -o "$OUT/sv_multicast_hw_diff"
echo "== sv_multicast_hw: $VARIANT =="
timeout 30 "$OUT/sv_multicast_hw_diff"

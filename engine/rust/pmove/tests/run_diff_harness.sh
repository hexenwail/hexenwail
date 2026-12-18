#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Each movement implementation uses its own player globals and collision queries.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
shared=$engine/hexenworld/shared
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features pmove}"
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
case ${VARIANT:-} in
	client) flags=(-DGLQUAKE -DH2W_INTEGRATED -I"$engine/hexen2") ;;
	hwsv)   flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$shared") ;;
	*) echo 'set VARIANT=client or VARIANT=hwsv' >&2; exit 2 ;;
esac
flags+=(-I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -O2 -Wall
        -Wno-unused-function -fno-fast-math -ffp-contract=off)
rename=()
for symbol in PM_InitBoxHull PM_HullPointContents PM_PointContents PM_TestPlayerPosition PM_PlayerMove \
              Pmove_Init PlayerMove pmove movevars onground waterlevel watertype \
              player_mins player_maxs player_maxs_crouch beast_mins beast_maxs; do
	rename+=("-D$symbol=c_$symbol")
done

case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
cc "${flags[@]}" "${rename[@]}" -c "$shared/pmovetst.c" -o "$OUT/c_queries.o"
cc "${flags[@]}" "${rename[@]}" -c "$shared/pmove.c" -o "$OUT/c_movement.o"
cc "${flags[@]}" "$here/diff_harness.c" "$engine/rust/pmove_target.c" "$engine/rust/pmovetst_target.c" \
	"$OUT/c_queries.o" "$OUT/c_movement.o" "$RUST_LIB" "$gc" -lm -o "$OUT/pmove_diff"
echo "== pmove: $VARIANT =="
timeout 30 "$OUT/pmove_diff"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Compare the extracted replay and the Rust port, each with its own movement
# implementation, player globals and collision queries.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
shared=$engine/hexenworld/shared
server=$engine/hexenworld/server
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_user_hw}"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
flags=(-DH2W -DSERVERONLY -I"$server" -I"$shared" -I"$engine/h2shared" -I"$engine/../common"
       -std=gnu11 -O2 -Wall -Wno-unused-function -fno-fast-math -ffp-contract=off
       -ffunction-sections -fdata-sections)
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then
	flags+=(-DVM_CALLBACKS -I"$engine/rust")
	VM_HOST_CHECK=$(bash "$engine/../scripts/build-vm-disposition.sh" "$OUT" hwsv)
	export VM_HOST_CHECK
fi
rename=()
for symbol in SV_ReplayCommands PM_InitBoxHull PM_HullPointContents PM_PointContents \
              PM_TestPlayerPosition PM_PlayerMove Pmove_Init PlayerMove pmove movevars \
              onground waterlevel watertype player_mins player_maxs player_maxs_crouch \
              beast_mins beast_maxs; do
	rename+=("-D$symbol=c_$symbol")
done
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
for source in "$shared/pmovetst.c" "$shared/pmove.c" "$here/sv_user_replay.c"; do
	cc "${flags[@]}" "${rename[@]}" -c "$source" -o "$OUT/c_$(basename "$source" .c).o"
done
# Both walks read world.c's actual area nodes. Only the replay oracle contains
# the C walker; the production sv_user.c supplies player storage and roll cvars.
cc "${flags[@]}" "$here/diff_harness.c" "$server/sv_user.c" "$engine/h2shared/world.c" \
	"$engine/rust/"{sv_user_hw,pmove,pmovetst,world,phys}_target.c \
	"$OUT/"c_{sv_user_replay,pmove,pmovetst}.o "$RUST_LIB" "$gc" -lm -o "$OUT/sv_user_hw_diff"
echo "== sv_user_hw: $VARIANT =="
timeout 30 "$OUT/sv_user_hw_diff"

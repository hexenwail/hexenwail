#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
engine=$(cd "$rust/.." && pwd)
flags=(-DSERVERONLY -DVM_CALLBACKS -Wall -Wno-unused-function -ffp-contract=off
    -I"$engine/h2shared" -I"$engine/../common" -I"$rust")
case $VARIANT in
    h2) flags=(-I"$engine/hexen2" "${flags[@]}") ;;
    hw) flags=(-DH2W -DSV_HW -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared" "${flags[@]}") ;;
    *) echo 'VARIANT must be h2 or hw' >&2; exit 2 ;;
esac
mkdir -p "$OUT/$1"
cd "$OUT/$1"
case $1 in
    opt|cov)
        opt=(-O2)
        link=()
        if [[ $1 == cov ]]; then
            opt=(-O0 -g --coverage)
            link=(--coverage)
        fi
        # Only the existing dependencies are Rust; no sv_move feature.
        cc "${flags[@]}" "${opt[@]}" -DSV_FIXTURE="\"sv_move_$VARIANT.c\"" \
            -c "$here/c_ref.c" -o original.o
        cc "${flags[@]}" -O2 "$here/gen_fixtures.c" "$rust/world_target.c" \
            original.o "$OUT/world/release/libengine_rs.a" "${link[@]}" -lm -o movement ;;
    replay)
        [[ $VM_CALLBACKS == 1 ]] || { echo 'sv_move requires VM_CALLBACKS=1' >&2; exit 2; }
        cc "${flags[@]}" -O2 -DREPLAY "$here/gen_fixtures.c" "$rust/world_target.c" \
            "$RUST_LIB" -lm -o movement ;;
    *) exit 2 ;;
esac

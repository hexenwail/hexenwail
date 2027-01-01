#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Compile the selected driver: the generator has only the two C effects
# implementations, the replay only the production Rust archive and adapter.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
case ${VARIANT:-} in
	client) variant=(-DGLQUAKE) ;;
	h2ded) variant=(-DSERVERONLY) ;;
	*) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
flags=("${variant[@]}" -I"$engine/hexen2" -I"$engine/h2shared" -I"$engine/../common"
       -std=gnu11 -Wall -Wno-unused-function -Wno-unused-result -ffunction-sections -fdata-sections)
ieee=(-fno-fast-math -ffp-contract=off)
oracle=(-ftrivial-auto-var-init=zero)
rename() { # prefix
	for symbol in SV_ParseEffect SV_UpdateEffects SV_SaveEffects SV_LoadLightstyles SV_LoadEffects; do
		printf -- '-D%s=%s%s\n' "$symbol" "$1" "$symbol"
	done
}
mapfile -t f_names < <(rename f_)
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
dir=$OUT/$1
mkdir -p "$dir"
case $1 in
    opt|cov)
        opts=(-O2)
        if [[ $1 == cov ]]; then opts=(-O0 -g --coverage -Wno-cpp -DHARNESS_GCOV); fi
        cc "${flags[@]}" "${ieee[@]}" "${oracle[@]}" "${opts[@]}" -c "$here/original.c" -o "$dir/original.o"
        cc "${flags[@]}" "${oracle[@]}" -O2 -ffast-math "${f_names[@]}" -c "$here/original.c" -o "$dir/fastmath.o"
        opts+=(-DGENERATE)
        objects=("$dir/original.o" "$dir/fastmath.o" "$OUT/support/release/libengine_rs.a") ;;
    replay)
        opts=(-O2)
        objects=("$engine/../common/qsnprint.c" -DSV_EFFECT_H2_LAYOUT "$engine/rust/tests/server_layout.c" "${RUST_LIB:?set the sv_effect_h2 release archive}") ;;
    *) exit 2 ;;
esac
cc "${flags[@]}" "${ieee[@]}" "${opts[@]}" "$here/scenarios.c" "${objects[@]}" "$gc" -lm -ldl -o "$dir/effects"

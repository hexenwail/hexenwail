#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Compile exactly one side. The reference archive contains only earlier
# slices: base for walk; base, push and walk for movetype (not movetype).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
phys=$(cd "$here/../.." && pwd)
rust=$(cd "$phys/.." && pwd)
engine=$(cd "$rust/.." && pwd)
port=$1
out=$2
mode=$3
flags=(-Wall -ffp-contract=off -DSERVERONLY -I"$rust" -I"$engine/h2shared" -I"$engine/../common")
case "$VARIANT" in
	h2) flags=(-I"$engine/hexen2" "${flags[@]}") ;;
	hw) flags=(-DH2W -DSV_HW -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared" "${flags[@]}") ;;
	*) exit 2 ;;
esac
if [[ $VM_CALLBACKS == 1 ]]; then flags+=(-DVM_CALLBACKS); fi
mkdir -p "$out"
objects=()
if [[ $mode == generate ]]; then
	defs=()
	case $port in
		walk)
			features=sv_phys
			ref=c_ref.c
			# SV_WalkMove can read a steptrace with no wall stored.
			# The legacy harness and port both define that trace as zero.
			defs+=(-ftrivial-auto-var-init=zero) ;;
		move)
			features=sv_phys_walk,sv_phys_push
			ref=c_ref_move.c
			# Keep the static wrappers, but let the walk dependency call
			# the original SV_Physics_Toss under its production name.
			for symbol in SV_Physics_None SV_Physics_Noclip SV_CheckWaterTransition SV_Physics_Step SV_RunEntity; do
				defs+=("-D$symbol=c_$symbol")
			done ;;
		*) exit 2 ;;
	esac
	if [[ $VARIANT == hw ]]; then features+=,world_trace_hw; fi
	if [[ $VM_CALLBACKS == 1 ]]; then features+=,vm_callbacks; fi
	cargo build --release --offline --manifest-path "$rust/Cargo.toml" --target-dir "$out/deps" --features "$features"
	lib=$out/deps/release/libengine_rs.a
	fixture="$phys/tests/sv_phys_${port}_$VARIANT.c"
	cc "${flags[@]}" -O0 -g --coverage "${defs[@]}" -DSV_FIXTURE="\"$fixture\"" \
		-c "$phys/tests/$ref" -o "$out/c_ref.o"
	flags+=(-DGENERATOR)
	objects+=("$out/c_ref.o" -lgcov)
else
	lib=${RUST_LIB:?set RUST_LIB to the release archive}
fi
cc "${flags[@]}" -O2 "$here/$port.c" "$rust/world_target.c" "$rust/phys_target.c" \
	"${objects[@]}" "$lib" -lm -o "$out/$mode"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Shared by the oracle audit, the replay and the private mutation runs.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
if [[ -z ${OUT:-} ]]; then
	OUT=$(mktemp -d)
	trap 'rm -rf "$OUT"' EXIT
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
export OUT
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -I"$engine/rust" -Wall -Wno-comment
       -Wno-unused-function -ffunction-sections -fdata-sections)
targets=("$engine/rust/world_target.c" "$engine/rust/sv_ents_hw_target.c")

select_slice() {
	[[ ${VARIANT:-hw} == hw && ${VM_CALLBACKS:-0} == 0 ]] || {
		echo 'sv_ents_hw needs VARIANT=hw and VM_CALLBACKS=0' >&2; exit 2;
	}
	part=${1:-}
	case $part in
		g[123]) LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 300 || echo 900)} ;;
		g4) LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)} ;;
		*) echo 'expected g1, g2, g3 or g4' >&2; exit 2 ;;
	esac
	export LIMIT
}

floor() {
	local n
	n=$(sed -n 's/^outcomes:.* '"$1"'=\([0-9]*\).*/\1/p' "$log")
	[ -n "$n" ] && [ "$n" -ge "$2" ] || {
		echo "FAIL: outcome floor: $1 is ${n:-missing}, need >= $2" >&2
		exit 1
	}
}

check_floors() {
	local log=$1 o
	case $part in
	g1)
		floor fat 100000
		floor fat_leaf 50000
		floor fat_solid 10000
		floor fat_both 10000
		floor packed 100000
		floor missiles 10000
		floor ravens 10000
		floor raven2_only 1000
		floor raven_only 1000
		floor full_missiles 100
		floor full_ravens 100
		floor full_raven2s 100
		floor ice 1000
		floor not_added 10000
		floor empty 1000
		floor overflowed 1000
		floor fatal 1000
		floor twice 1000
		;;
	g2)
		floor resolve 100000
		floor found 50000
		floor none 40000
		floor null_def 10000
		floor emit 100000
		floor nodelta 30000
		floor delta 60000
		floor update 20000
		floor new 30000
		floor remove 100000
		floor same_frame 1000
		for o in origin angle colormap skin drawflags frame effects model8 model16 \
			scale abslight alpha morebits2; do
			floor "$o" 100000
		done
		floor sound 50000
		floor alpha_gated 30000
		floor class_dep 50000
		floor class_oor 20000
		floor unset 5000
		floor ge512 3000
		floor u_remove 500
		floor bad_edict 3000
		floor not_precached 3000
		floor sz_fatal 10000
		floor overflowed 3000
		;;
	g3)
		floor send_all 15000
		floor send_all_odd 8000
		floor quiet_end 10000
		floor message 60000
		floor sz_fatal 8000
		floor overflowed 3000
		for o in test1 test2 test4 test8 test16 test32 test64; do
			floor "$o" 50000
		done
		# only send_all_v sets a bit of sc2's top byte
		floor test128 10000
		floor int_min 100000
		floor byte_wrap 500000
		floor empty_string 20000
		# which of sc1 and sc2 the message carried
		floor sc1_only 10000
		floor sc2_only 3000
		floor sc_both 50000
		# each field SV_WriteInventory diffs, by its bit in the C's message
		for o in health level intelligence wisdom strength dexterity teleport_time \
			bluemana greenmana experience cnt_torch cnt_h_boost cnt_sh_boost \
			cnt_mana_boost cnt_teleport cnt_tome cnt_summon cnt_invisibility \
			cnt_glyph cnt_haste cnt_blast cnt_polymorph cnt_flight \
			cnt_cubeofforce cnt_invincibility artifact_active artifact_low \
			movetype cameramode hasted inventory rings_active rings_low \
			armor_amulet armor_bracer armor_breastplate armor_helmet ring_flight \
			ring_water ring_turning ring_regeneration puzzle_inv1 puzzle_inv2 \
			puzzle_inv3 puzzle_inv4 puzzle_inv5 puzzle_inv6 puzzle_inv7 \
			puzzle_inv8 max_health max_mana flags; do
			floor "$o" 30000
		done
		;;
	g4)
		floor message 30000
		floor sz_fatal 4000
		floor overflowed 2500
		# EDICT_NUM (MAX_CLIENTS+1) runs before the loop test, so a server of
		# 33 edicts or fewer still reaches it
		floor edict33_fatal 1000
		floor loop_empty 2000
		# the players
		floor playerinfo 400000
		floor player_sound 150000
		floor self 60000
		floor spectator_rec 15000
		floor spec_track 3000
		floor dwarf_sees 25000
		floor not_visible 100000
		floor msec_clamp 150000
		floor msec_neg 60000
		floor corpse 200000
		floor pm_match 250000
		# sv_playermodel[5]: 0 as the engine leaves it, and drawn
		floor pm_zero 80000
		floor pm5 7000
		floor siege_skin 40000
		# playermodel set by an earlier client and never cleared
		floor sticky 12000
		# effects past the 32-bit range through the 64-bit long
		floor effects_long 40000
		for o in pf_msec pf_command pf_velocity1 pf_velocity2 pf_velocity3 pf_model \
			pf_skinnum pf_effects pf_weaponframe pf_dead pf_crouch pf_effects2 \
			pf_drawflags pf_scale pf_abslight pf_sound; do
			floor "$o" 25000
		done
		# the entities
		floor delta 20000
		floor full 8000
		floor alias 3000
		floor pack_full 1000
		floor packed 100000
		floor entity 700000
		floor no_model 300000
		floor empty_model 130000
		floor nodraw_ent 500000
		floor hidden_ent 250000
		floor neg_leafs 50000
		floor alpha_field 15000
		floor alpha_set 8000
		floor alpha_past 7000
		;;
	esac
}

# Only the Rust archive varies between mutants.
prepare_replay() {
	test_args=(--release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/replay-target")
	cc "${flags[@]}" -O2 -g -c "$here/${part}_cases.c" -o "$OUT/cases.o"
	cc "${flags[@]}" -O2 -g -c "${targets[0]}" -o "$OUT/world.o"
	cc "${flags[@]}" -O2 -g -c "${targets[1]}" -o "$OUT/entities.o"
	cargo test "${test_args[@]}" --no-run
}

rust_replay() {
	local cases=${1:-200000}
	cc "$OUT/cases.o" "$OUT/world.o" "$OUT/entities.o" \
		"${RUST_LIB:?build the sv_ents_hw,world_trace_hw archive}" -Wl,--gc-sections -lm -o "$OUT/$part" || return 2
	REPLAY_CASES=$cases cargo test "${test_args[@]}" -- --exact "replay_$part" --show-output 2>&1 | tee "$OUT/replay.log" || return 1
	grep -Fxq "test replay_$part ... ok" "$OUT/replay.log" || return 1
	grep -Fxq "sv_ents_hw replay: PASS ($cases cases)" "$OUT/replay.log" || return 1
	if [[ $cases == 200000 ]]; then check_floors "$OUT/replay.log"; fi
}

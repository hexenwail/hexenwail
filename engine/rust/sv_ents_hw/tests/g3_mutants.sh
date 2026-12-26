#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_ents_hw slice G3 differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_ents_hw.rs in turn, rebuilds the
# archive with sv_ents_hw,world_trace_hw, runs run_g3_harness.sh without the
# coverage pass, and requires a MISMATCH -- a difference between the Rust and
# the C -- for every mutant except the CONTROL, which only edits a comment
# and must survive.  The file is restored on exit.
#
#   bash engine/rust/sv_ents_hw/tests/g3_mutants.sh            # all mutants
#   bash engine/rust/sv_ents_hw/tests/g3_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when the G3 part of sv_ents_hw.rs or g3_harness.c changes.  HARNESS_CASES
# sets the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.  g1_mutants.sh and g2_mutants.sh cover the rest of
# the module.
#
# Not listed, because they are equivalent by construction rather than
# untested (each is the mutation one would try first):
#   * core::ptr::copy (memmove) as copy_nonoverlapping (memcpy) for the
#     old_v refresh: old_v is a client_t member and v an edict's, so the two
#     never overlap and both copy the same bytes.
#   * The test byte's `sc as u32 >> 8k' as the i32 shift `sc >> 8k': the
#     arithmetic shift only fills the bits above 8k + 7 that `& 0xff' then
#     drops, so the two agree on every int.
#   * Reordering the diff checks: none has a side effect (World_SvTime reads
#     sv.time), so the bits come out the same in any order.  The order of
#     the writes is what the wire sees, and its mutants are listed.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
src="$crate/src/sv_ents_hw.rs"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
orig="$work/sv_ents_hw.rs.orig"
cp "$src" "$orig"
trap 'cp "$orig" "$src"' EXIT
export HARNESS_CASES="${HARNESS_CASES:-50000}"
export HARNESS_FAIL_FAST=1

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH) or
# CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/the C.s `end:., reached with or without a message/the end label, reached either way/'
	# send_all_v
	'KILL|send_all_v not cleared|s/\n        \*send_all_v = 0;\n/\n/'
	'KILL|send_all_v sets sc1 alone|s/sc1 = -1;\n        sc2 = -1;/sc1 = -1;\n        sc2 = 0;/'
	'KILL|send_all_v true only as 1|s/if \*send_all_v != 0 \{/if *send_all_v == 1 {/'
	'KILL|send_all_v read as a byte|s/\.add\(h\.client_send_all_v\)\.cast::<c_int>\(\)/.add(h.client_send_all_v).cast::<u8>()/'
	'KILL|the diff starts with the health bit|s/        sc1 = 0;\n        sc2 = 0;\n/        sc1 = 1;\n        sc2 = 0;\n/'
	# the diff
	'KILL|health compares level|s/diff!\(sc1, f_changed, h\.v_health, sc1_health\)/diff!(sc1, f_changed, h.v_level, sc1_health)/'
	'KILL|health sets the level bit|s/diff!\(sc1, f_changed, h\.v_health, sc1_health\)/diff!(sc1, f_changed, h.v_health, sc1_level)/'
	'KILL|dexterity never diffed|s/\n        diff!\(sc1, f_changed, h\.v_dexterity, sc1_dexterity\);\n/\n/'
	'KILL|bluemana compared as an int|s/diff!\(sc1, f_changed, h\.v_bluemana/diff!(sc1, i_changed, h.v_bluemana/'
	'KILL|floats compared by their bits|s/\*v\.add\(member\)\.cast::<f32>\(\) != \*old\.add\(member\)\.cast::<f32>\(\)/(*v.add(member).cast::<f32>()).to_bits() != (*old.add(member).cast::<f32>()).to_bits()/'
	'KILL|cameramode compared as a float|s/diff!\(sc1, i_changed, h\.v_cameramode/diff!(sc1, f_changed, h.v_cameramode/'
	'KILL|movetype never diffed|s/\n        diff!\(sc1, f_changed, w\.v_movetype, sc1_movetype\);\n/\n/'
	'KILL|rings_low compares rings_active|s/diff!\(sc2, f_changed, h\.v_rings_low/diff!(sc2, f_changed, h.v_rings_active/'
	'KILL|puzzle1 compares puzzle2|s/diff!\(sc2, i_changed, h\.v_puzzle_inv1, sc2_puzzle1\)/diff!(sc2, i_changed, h.v_puzzle_inv2, sc2_puzzle1)/'
	'KILL|max_mana sets an sc1 bit|s/diff!\(sc2, f_changed, h\.v_max_mana, sc2_maxmana\)/diff!(sc1, f_changed, h.v_max_mana, sc2_maxmana)/'
	'KILL|flags compares max_mana|s/diff!\(sc2, f_changed, w\.v_flags, sc2_flags\)/diff!(sc2, f_changed, h.v_max_mana, sc2_flags)/'
	'KILL|teleport_time at sv.time|s/as f64 > World_SvTime\(\)/as f64 >= World_SvTime()/'
	'KILL|teleport_time compared in float|s/\*v\.add\(h\.v_teleport_time\)\.cast::<f32>\(\) as f64 > World_SvTime\(\)/*v.add(h.v_teleport_time).cast::<f32>() > World_SvTime() as f32/'
	'KILL|teleport_time never sets its bit|s/            sc1 \|= h\.sc1_teleport_time;\n//'
	# the header
	'KILL|nothing sent for sc2 alone|s/if sc1 != 0 \|\| sc2 != 0 \{/if sc1 != 0 {/'
	'KILL|nothing sent for sc1 alone|s/if sc1 != 0 \|\| sc2 != 0 \{/if sc2 != 0 {/'
	'KILL|svc_update_inv off by one|s/MSG_WriteByte\(msg, h\.msg_update_inv\)/MSG_WriteByte(msg, h.msg_update_inv + 1)/'
	'KILL|the test byte from three bytes each|s/for k in 0\.\.4 \{\n            if \(sc1 as u32/for k in 0..3 {\n            if (sc1 as u32/'
	'KILL|sc2 test bits from sc1|s/if \(sc2 as u32 >> \(8 \* k\)\) & 0xff != 0/if (sc1 as u32 >> (8 * k)) \& 0xff != 0/'
	'KILL|sc2 test bits one low|s/test \|= 16 << k;/test |= 8 << k;/'
	'KILL|sc1 mask bytes of 7 bits|s/MSG_WriteByte\(msg, \(sc1 >> \(8 \* k\)\) & 0xff\)/MSG_WriteByte(msg, (sc1 >> (8 * k)) \& 0x7f)/'
	'KILL|sc2 mask bytes before sc1|s/(        for k in 0\.\.4 \{\n            if test & \(1 << k\) != 0 \{\n.*?\n        \}\n)(        for k in 0\.\.4 \{\n            if test & \(16 << k\) != 0 \{\n.*?\n        \}\n)/$2$1/s'
	# the fields
	'KILL|health as a byte|s/put!\(sc1, sc1_health, MSG_WriteShort/put!(sc1, sc1_health, MSG_WriteByte/'
	'KILL|level read saturating|s/cvt_c\(fv\(h\.v_level\)\)/fv(h.v_level) as c_int/'
	'KILL|intelligence before level|s/(        put!\(sc1, sc1_level, .*?\n)(        put!\(sc1, sc1_intelligence, .*?\n)/$2$1/'
	'KILL|experience as a short|s/put!\(sc1, sc1_experience, MSG_WriteLong/put!(sc1, sc1_experience, MSG_WriteShort/'
	'KILL|cnt_glyph written from cnt_haste|s/macro_rules! put_count \{/macro_rules! put_count {\n            (sc1_cnt_glyph, v_cnt_glyph, 9) => { put!(sc1, sc1_cnt_glyph, MSG_WriteByte, cvt_c(fv(h.v_cnt_haste))); };/'
	'KILL|cameramode through a float|s/put!\(sc1, sc1_cameramode, MSG_WriteByte, iv\(h\.v_cameramode\)\)/put!(sc1, sc1_cameramode, MSG_WriteByte, cvt_c(fv(h.v_cameramode)))/'
	'KILL|hasted as a byte|s/put!\(sc1, sc1_hasted, MSG_WriteFloat, fv\(h\.v_hasted\)\)/put!(sc1, sc1_hasted, MSG_WriteByte, cvt_c(fv(h.v_hasted)))/'
	'KILL|rings_active before inventory|s/(        put!\(sc1, sc1_inventory, .*?\n)(        put!\(sc1, sc1_rings_active, .*?\n)/$2$1/'
	'KILL|rings_active never written|s/\n        put!\(sc1, sc1_rings_active, [^\n]*\n/\n/'
	'KILL|amulet tested in sc1|s/put!\(sc2, sc2_amulet,/put!(sc1, sc2_amulet,/'
	'KILL|puzzle3 written from puzzle4|s/put!\(sc2, sc2_puzzle3, MSG_WriteString, PR_GetString\(iv\(h\.v_puzzle_inv3\)\)\)/put!(sc2, sc2_puzzle3, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv4)))/'
	'KILL|max_health as a byte|s/put!\(sc2, sc2_maxhealth, MSG_WriteShort/put!(sc2, sc2_maxhealth, MSG_WriteByte/'
	'KILL|flags as a long|s/put!\(sc2, sc2_flags, MSG_WriteFloat, fv\(w\.v_flags\)\)/put!(sc2, sc2_flags, MSG_WriteLong, cvt_c(fv(w.v_flags)))/'
	# the refresh
	'KILL|old_v never refreshed|s/\n    core::ptr::copy\(v, old, h\.entvars_size\);\n/\n/'
	'KILL|old_v refreshed short|s/core::ptr::copy\(v, old, h\.entvars_size\)/core::ptr::copy(v, old, h.entvars_size - 4)/'
	'KILL|old_v refreshed only with a message|s/(        put!\(sc2, sc2_flags, [^\n]*\n    \}\n)\n    \/\/ the C.s `end:., reached with or without a message\n    core::ptr::copy\(v, old, h\.entvars_size\);\n/        core::ptr::copy(v, old, h.entvars_size);\n$1/'
)

# select by 1-based index, or all
if [ $# -gt 0 ]; then
	sel=("$@")
else
	sel=()
	for i in "${!mutants[@]}"; do sel+=("$((i + 1))"); done
fi

lib="$work/target/release/libengine_rs.a"
killed=0 bad=0
for n in "${sel[@]}"; do
	m="${mutants[$((n - 1))]}"
	kind="${m%%|*}"; rest="${m#*|}"
	name="${rest%%|*}"; sub="${rest#*|}"
	perl -0pe "$sub" "$orig" >"$src"
	if cmp -s "$src" "$orig"; then
		echo "BROKEN MUTANT #$n (no change): $name" >&2
		exit 2
	fi
	if ! cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$work/target" --features sv_ents_hw,world_trace_hw >"$work/build.log" 2>&1; then
		cat "$work/build.log" >&2
		echo "BROKEN MUTANT #$n (does not compile): $name" >&2
		exit 2
	fi
	rc=0
	HARNESS_SKIP_COVERAGE=1 RUST_LIB="$lib" OUT="$work/run" \
		bash "$here/run_g3_harness.sh" >"$work/run.log" 2>&1 || rc=$?
	if grep -q '^MISMATCH' "$work/run.log"; then
		verdict=killed
		why=$(grep -m1 '^MISMATCH' "$work/run.log")
	elif [ "$rc" -ne 0 ]; then
		verdict=other
		why=$(grep -m1 -E 'FAIL|error|harness bug' "$work/run.log" || tail -1 "$work/run.log")
	else
		verdict=survived
		why=""
	fi
	case "$kind:$verdict" in
	KILL:killed) killed=$((killed + 1)); echo "killed     #$n: $name -- $why" ;;
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict ${why}" ;;
	esac
done
cp "$orig" "$src"
echo "mutants: ${#sel[@]} run, $killed killed, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"

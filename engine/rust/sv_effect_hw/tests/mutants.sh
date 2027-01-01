#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Rebuild isolated copies of the effect sources and the real target adapter.
# With no arguments run every mutant; a list of indices selects a subset.
# Always run the comment-only positive control first.
set -euo pipefail
# shellcheck source=engine/rust/sv_effect_hw/tests/build.sh
source "$(dirname "${BASH_SOURCE[0]}")/build.sh"
mkdir -p "${WORKDIR:-${TMPDIR:-/tmp}}"
OUT=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/effects.XXXXXXXX")
trap 'rm -rf "$OUT"' EXIT
crate=$OUT/rust
mkdir -p "$crate"
cp -R "$engine/rust"/{Cargo.toml,build.rs,src,sv_effect_hw_target.c,sv_effect_target.h,sv_effect_adapter.inc} "$crate/"
ln -s "$engine/hexenworld" "$OUT/hexenworld"
export EFFECT_DRIVER=$OUT/effects EFFECT_SEEDS=${MUTANT_SEEDS:-3000} HARNESS_SKIP_BENCH=1
compile_driver
replay --no-run

# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/Kept, as #61 asks\./Kept, as #61 wants./'
	'KILL|sv_ce_scale 0 counts as on|s/let mut do_test = scale > 0\.0;/let mut do_test = scale >= 0.0;/'
	'KILL|crossbow tested from the fifth bolt|s/CE_HWSHEEPINATOR \| CE_HWXBOWSHOOT => test = e\.get\(f\.xbow_origin\.element\(BOLTS\)\)/CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => test = e.get(f.xbow_origin.element(4))/'
	'KILL|bubble owner num_edicts allowed|s/owner < 0 \|\| owner >= num_edicts\(\)/owner < 0 || owner > num_edicts()/'
	'KILL|bubble origin from inside the world edict (#1156)|s/\*EDICT_NUM\(owner\)\.add\(f\.runtime\.edict_origin\)\.cast::<Vec3>\(\)/(*f.edicts).wrapping_add(owner as usize).wrapping_add(f.runtime.edict_origin).cast::<Vec3>().read_unaligned()/'
	'KILL|tripmine sent to all|s/CE_SCARABCHAIN \| CE_TRIPMINE => test = e\.get\(f\.chain_origin\),/CE_SCARABCHAIN => test = e.get(f.chain_origin),\n            CE_TRIPMINE => do_test = false,/'
	'WIRE|rain wait as a coord|s/impl Message \{/impl Message {\n    fn coord(self, v: f32) { unsafe { crate::msg_io::MSG_WriteCoord(self.0, v) } }/; s/self\.float\(e\.get\(f\.rain_wait\)\);/self.coord(e.get(f.rain_wait));/'
	'WIRE|fountain count as a short|s/self\.byte\(e\.get\(f\.fountain_cnt\)\);/self.short(e.get(f.fountain_cnt));/'
	'KILL|drilla speed by a saturating cast|s/cvt_c\(e\.get\(f\.missile_speed\)\)/e.get(f.missile_speed) as c_int/'
	'KILL|bubble offsets by a saturating cast|s/msg\.byte\(cvt_c\(value\)\);/msg.byte(value as c_int);/'
	'KILL|scarab chain without its material|s/msg\.short\(owner\.wrapping_add\(e\.get\(f\.chain_material\)\)\);/msg.short(owner);/'
	'KILL|crossbow volley without its seed|s/msg\.byte\(e\.get\(f\.xbow_randseed\)\);//'
	'KILL|four bolts can turn|s/for i in 0\.\.BOLTS \{/for i in 0..4 {/'
	'KILL|client_list not kept|s/e\.set\(f\.client_list, unsafe \{ HW_RECIPIENTS \}\);//'
	'KILL|PVS and all swapped|s/if do_test \{ f\.pvs_r \} else \{ f\.all_r \}/if do_test { f.all_r } else { f.pvs_r }/'
	'KILL|staging left full after a buffer write|s/SZ_Clear\(msg\);//'
	'INIT|a slot expiring now is still taken|s/expire as c_double <= now\(\)/(expire as c_double) < now()/'
	'INIT|type byte by a saturating cast|s/cvt_c\(self\.float\(0\)\) as u8/self.float(0) as u8/'
	'INIT|claimed slot not cleared|s/e\.clear\(\);//'
	'INIT|starteffect returns 0|s/p\.result\(idx as c_float\);/p.result(0.0);/'
	'INIT|flame frame length 0.5|s/e\.set\(f\.smoke_framelength, 0\.05\);/e.set(f.smoke_framelength, 0.5);/'
	'INIT|bone avelocity from the angle|s/e\.set\(f\.missile_avelocity, p\.vector\(2\)\)/e.set(f.missile_avelocity, p.vector(3))/'
	'KILL|still tripmine lasts 10s|s/CE_TRIPMINESTILL \{ 70\.0 \}/CE_TRIPMINESTILL { 10.0 }/'
	'KILL|three-bolt volley all active|s/if bolts == 3 \{ 7 \} else \{ MASK \}/if bolts == 3 { 31 } else { 31 }/'
	'KILL|multieffect keeps the id count|s/unsafe \{ MULTI_EFFECT_ID_COUNT = 0 \};//'
	'KILL|multieffect velocity as floats|s/msg\.coords\(velocity\);/msg.floats(velocity);/'
	'SEED|seed modulus 9967|s/wrapping_add\(573\) % 9968/wrapping_add(573) % 9967/'
	'SEED|seedrand divides (the IEEE quotient)|s/\*seed as f32 \* \(scale \/ 9968\.0\)/\*seed as f32 * scale \/ 9968.0/'
	'SAVE|quake radius without its newline|s/visit\(Saved::FloatLine\(f\.quake_radius\)\);/visit(Saved::Float(f.quake_radius));/'
	'SAVE|load ignores a bad effect header|s/let mut err = \(header != 2\) as c_int;/let mut err = 0;/'
	'SAVE|load refuses 256 effects|s/0\.\.=Table::CAPACITY/0..Table::CAPACITY/'
	'POOL|load takes index 256|s/0\.\.Self::CAPACITY\)\.contains/0..=Self::CAPACITY).contains/'
	'SAVE|load keeps the old slots|s/table\.clear\(\);//'
	'ADAPTER|load bad type leaves the file open|s/fclose \(fh\);/if (result.status != SV_EFFECT_BAD_TYPE) fclose (fh);/'
	'KILL|multieffect ids off by one|s/count\.wrapping_sub\(1\)/count/'
	'SAVE|save counts each slot twice|s/table\.occupied\(\)\.count\(\)/2 * table.occupied().count()/'
	'WIRE|teleporter body without its skin|s/self\.float\(e\.get\(f\.teleporter_skinnum\)\);//'
	'INIT|expire_time may round to sv.time (#1156)|s/logic::next_up\(deadline\)/deadline/'
	'KILL|expire_time stepped down, not up (#1156)|s/f32::from_bits\(if x > 0\.0 \{ bits \+ 1 \} else \{ bits - 1 \}\)/f32::from_bits(if x > 0.0 { bits - 1 } else { bits + 1 })/'
	'INIT|multieffect slot not cleared (#1156)|s/e\.clear\(\);/if multi.is_none() { e.clear(); }/'
	'INIT|bad starteffect type claims its slot (#1156)|s/if !fill\(/e.set_kind(kind);\n        if !fill(/'
	'INIT|bad starteffect type sets the return (#1156)|s/if !fill\(/p.result(idx as c_float);\n        if !fill(/'
	'SAVE|line tails never saved (#1156, #1173)|s/if required \|\| fields\.iter\(\)\.any\(\|&o\| float_set\(e, o\)\) \{/if false {/'
	'SAVE|line tails saved when unset (#1156, #1173)|s/if required \|\| fields\.iter\(\)\.any\(\|&o\| float_set\(e, o\)\) \{/if true {/'
	'SAVE|a tail saved by its first field alone (#1156)|s/if required \|\| fields\.iter\(\)\.any\(/if required || fields[..1].iter().any(/'
	'SAVE|-0 counts as set (#1156)|s/\.to_bits\(\) & 0x7fff_ffff != 0/.to_bits() != 0/'
	'SAVE|line tails never read (#1156, #1173)|s/if c == b.\\n. as c_int \|\| c == b.\\r. as c_int \|\| c == EOF \{/if true {/'
	'SAVE|line tail read at EOF (#1156, #1173)|s/ \|\| c == EOF \{/ {/'
	'SAVE|line blanks not skipped (#1156, #1173)|s/    while c == b. . as c_int \|\| c == b.\\t. as c_int \{/    while false {/'
	'SAVE|old line end not skipped (#1156, #1173)|s/input\.skip_space\(\);//'
	'SAVE|tail scans unchecked (#1156, #1173)|s/err \+= input\.tail\(e, o, i \+ 1 == n\);/input.tail(e, o, i + 1 == n);/'
	'SAVE|tail last field without its newline (#1156)|s/output\.tail\(e\.get\(o\), i \+ 1 == n\);/output.tail(e.get(o), false);/'
	'SAVE|smoke tail is the frame length (#1173)|s/Tail::Smoke => \(\[f\.smoke_frame; 4\]/Tail::Smoke => ([f.smoke_framelength; 4]/'
	'SAVE|smoke saved without its frame again (#1173)|s/visit\(Saved::End\(f\.smoke_framelength, Tail::Smoke\)\)/visit(Saved::FloatLine(f.smoke_framelength))/'
	'INIT|bone spin from PARM4 again (#1201)|s/e\.set\(f\.missile_avelocity, p\.vector\(2\)\)/e.set(f.missile_avelocity, p.vector(4))/'
	'SAVE|a repeated load index keeps the old slot (#1173)|s/\be\.clear\(\);//'
	'INIT|expire_time added in float|s/\(now \+ seconds\) as c_float/(now as c_float + seconds as c_float)/'
	'INIT|CE_FLOOR_EXPLOSION3 fatal again (#1156)|s/if effect as c_int == CE_FLOOR_EXPLOSION3 \{/if effect as c_int == CE_FLOOR_EXPLOSION3 + 256 {/'
	'INIT|dropped start keeps the stale return (#1156)|s/p\.result\(-1\.0\);//'
	'INIT|dropped start returns slot 0 (#1156)|s/p\.result\(-1\.0\);/p.result(0.0);/'
	'KILL|drop warns every time (#1156)|s/            FLOOR_EXPLOSION3_WARNED = true;\n//'
	'KILL|drop never warns (#1156)|s/if !FLOOR_EXPLOSION3_WARNED \{/if FLOOR_EXPLOSION3_WARNED {/'
	'INIT|drop clears the slot the scan finds (#1156)|s/p\.result\(-1\.0\);/let _ = parse::take_slot(table, None);\n        p.result(-1.0);/'
	'KILL|NUM_FOR_EDICT given the global as a number|s/NUM_FOR_EDICT\(\(\*f\.edicts\)\.wrapping_offset\(offset as isize\)\)/NUM_FOR_EDICT((*f.edicts).wrapping_offset(offset as isize * 4))/'
)

killed=0 survived=0
for i in "${!mutants[@]}"; do
	if (( i && $# )) && ! printf '%s\n' "$@" | grep -Fxq "$i"; then continue; fi
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	case $kind in
		INIT|SAVE|WIRE|POOL) file=src/sv_effect_${kind,,}.rs ;;
		SEED) file=src/effect_seed.rs ;;
		ADAPTER) file=sv_effect_hw_target.c ;;
		*) file=src/sv_effect_hw.rs ;;
	esac
	src=$crate/$file
	perl -0pi -e "$subst" "$src"
	if cmp -s "$engine/rust/$file" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 2
	fi
	cargo build -q -j1 --release --offline --manifest-path "$crate/Cargo.toml" --features sv_effect_hw \
		--target-dir "$OUT/target" || { echo "FAIL: mutant $i ($name) does not build" >&2; exit 2; }
	link_driver "$crate/sv_effect_hw_target.c" "$OUT/target/release/libengine_rs.a"
	cp "$engine/rust/$file" "$src"
	status=0
	replay -- --test-threads=1 >"$OUT/run.log" 2>"$OUT/run.err" || status=$?
	if [[ $kind == CONTROL ]]; then
		if [[ $status != 0 ]] || ! grep -Fxq 'test effect_records ... ok' "$OUT/run.log"; then
			cat "$OUT/run.err" "$OUT/run.log" >&2; echo 'FAIL: control' >&2; exit 1;
		fi
		echo "control $i survives: $name"
	elif (( status == 0 )); then
		((++survived))
		echo "SURVIVED $i: $name"
	elif [[ $status == 101 ]] && grep -Eq '^test (effect_records|save_load_state|seed_recurrence) \.\.\. FAILED$' "$OUT/run.log" &&
		! grep -Eq 'exit status: (124|137)' "$OUT/run.log"; then
		((++killed))
		echo "killed $i: $name"
	else
		cat "$OUT/run.err" "$OUT/run.log" >&2; echo "FAIL: mutant $i ($name) infrastructure failure" >&2; exit 2
	fi
done
echo "mutants: $killed killed, $survived survived (+1 control)"
(( survived == 0 ))

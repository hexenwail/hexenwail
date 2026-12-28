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
cp -R "$engine/rust"/{Cargo.toml,build.rs,src,sv_effect_hw_target.c,sv_effect_target.h} "$crate/"
ln -s "$engine/hexenworld" "$OUT/hexenworld"
export EFFECT_DRIVER=$OUT/effects EFFECT_SEEDS=${MUTANT_SEEDS:-3000} HARNESS_SKIP_BENCH=1
compile_driver
replay --no-run

# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/Kept, as #61 asks\./Kept, as #61 wants./'
	'KILL|sv_ce_scale 0 counts as on|s/let mut do_test = \*f\.ce_scale > 0\.0;/let mut do_test = *f.ce_scale >= 0.0;/'
	'KILL|crossbow tested from the fifth bolt|s/CE_HWSHEEPINATOR \| CE_HWXBOWSHOOT => test = vec3\(e, f\.xbow_origin \+ 5 \* VEC3\)/CE_HWSHEEPINATOR | CE_HWXBOWSHOOT => test = vec3(e, f.xbow_origin + 4 * VEC3)/'
	'KILL|bubble owner num_edicts allowed|s/owner < 0 \|\| owner >= \*f\.num_edicts/owner < 0 || owner > *f.num_edicts/'
	'KILL|bubble origin from inside the world edict (#1156)|s/test = vec3\(EDICT_NUM\(owner\), f\.origin\);/test = (*f.edicts).wrapping_add(owner as usize).wrapping_add(f.origin).cast::<Vec3>().read_unaligned();/'
	'KILL|tripmine sent to all|s/CE_SCARABCHAIN \| CE_TRIPMINE => test = vec3\(e, f\.chain_origin\),/CE_SCARABCHAIN => test = vec3(e, f.chain_origin),\n        CE_TRIPMINE => do_test = false,/'
	'WIRE|rain wait as a coord|s/MSG_WriteFloat\(msg, \*at::<f32>\(e, f\.rain_wait\)\);/MSG_WriteCoord(msg, *at::<f32>(e, f.rain_wait));/'
	'WIRE|fountain count as a short|s/MSG_WriteByte\(msg, \*at::<c_int>\(e, f\.fountain_cnt\)\);/MSG_WriteShort(msg, *at::<c_int>(e, f.fountain_cnt));/'
	'KILL|drilla speed by a saturating cast|s/cvt_c\(\*at::<c_float>\(e, f\.missile_speed\)\)/*at::<c_float>(e, f.missile_speed) as c_int/'
	'KILL|bubble offsets by a saturating cast|s/MSG_WriteByte\(msg, cvt_c\(value\)\);/MSG_WriteByte(msg, value as c_int);/'
	'KILL|scarab chain without its material|s/MSG_WriteShort\(msg, owner\.wrapping_add\(\*at::<c_int>\(e, f\.chain_material\)\)\);/MSG_WriteShort(msg, owner);/'
	'KILL|crossbow volley without its seed|s/                MSG_WriteByte\(msg, \*at::<c_int>\(e, f\.xbow_randseed\)\);\n//'
	'KILL|four bolts can turn|s/for i in 0\.\.5 \{/for i in 0..4 {/'
	'KILL|client_list not kept|s/        \*at::<c_uint>\(e, f\.client_list\) = clients_multicast;\n//'
	'KILL|PVS and all swapped|s/if do_test \{ f\.pvs_r \} else \{ f\.all_r \}/if do_test { f.all_r } else { f.pvs_r }/'
	'KILL|staging left full after a buffer write|s/(SZ_Write\(sb, \(\*msg\)\.data as \*const c_void, \(\*msg\)\.cursize\);)\n        SZ_Clear\(msg\);/$1/'
	'INIT|a slot expiring now is still taken|s/expire as c_double <= \*f\.time/(expire as c_double) < *f.time/'
	'KILL|type byte by a saturating cast|s/let effect = cvt_c\(g_float\(OFS_PARM0\)\) as u8;\n\n    \/\/ #1156: no HexenWorld/let effect = g_float(OFS_PARM0) as u8;\n\n    \/\/ #1156: no HexenWorld/'
	'INIT|claimed slot not cleared|s/    ptr::write_bytes\(e, 0, facts\(\)\.effect_size\);\n//'
	'KILL|starteffect returns 0|s/\*\(\*f\.globals\)\.add\(OFS_RETURN\) = idx as c_float;/*(*f.globals).add(OFS_RETURN) = 0.0;/'
	'INIT|flame frame length 0.5|s/\*at::<c_float>\(e, f\.smoke_framelength\) = 0\.05;/*at::<c_float>(e, f.smoke_framelength) = 0.5;/'
	'INIT|bone avelocity from the angle|s/copy_parm_vec\(2, e, f\.missile_avelocity\)/copy_parm_vec(3, e, f.missile_avelocity)/'
	'KILL|still tripmine lasts 10s|s/CE_TRIPMINESTILL \{ 70\.0 \}/CE_TRIPMINESTILL { 10.0 }/'
	'KILL|three-bolt volley all active|s/if bolts == 3 \{ 7 \} else \{ 31 \}/if bolts == 3 { 31 } else { 31 }/'
	'KILL|multieffect keeps the id count|s/    MULTI_EFFECT_ID_COUNT = 0;\n//'
	'KILL|multieffect velocity as floats|s/    coords\(sb, velocity\);/    wire::floats(sb, velocity);/'
	'SEED|seed modulus 9967|s/wrapping_add\(573\) % 9968/wrapping_add(573) % 9967/'
	'SEED|seedrand divides (the IEEE quotient)|s/\*seed as f32 \* \(scale \/ 9968\.0\)/\*seed as f32 * scale \/ 9968.0/'
	'SAVE|quake radius without its newline|s/visit\(Saved::FloatLine\(f\.quake_radius\)\);/visit(Saved::Float(f.quake_radius));/'
	'SAVE|load ignores a bad effect header|s/let mut err = \(header != 2\) as c_int;/let mut err = 0;/'
	'SAVE|load refuses 256 effects|s/total < 0 \|\| total > f\.max_effects/total < 0 || total >= f.max_effects/'
	'SAVE|load takes index 256|s/if idx < 0 \|\| idx >= f\.max_effects \{/if idx < 0 || idx > f.max_effects {/'
	'SAVE|load keeps the old slots|s/    ptr::write_bytes\(f\.effects, 0, f\.max_effects as usize \* f\.effect_size\);\n//'
	'ADAPTER|load bad type leaves the file open|s/fclose \(fh\);/if (result.status != SV_EFFECT_BAD_TYPE) fclose (fh);/'
	'KILL|multieffect ids off by one|s/MULTI_EFFECT_ID_COUNT\.wrapping_sub\(1\)/MULTI_EFFECT_ID_COUNT/'
	'SAVE|save counts each slot twice|s/            count \+= 1;/            count += 2;/'
	'KILL|teleporter body without its skin|s/            MSG_WriteFloat\(msg, \*at::<c_float>\(e, f\.teleporter_skinnum\)\);\n//'
	'KILL|expire_time may round to sv.time (#1156)|s/    if t as c_double <= \*f\.time \{\n        t = next_up\(t\);\n    \}\n//'
	'KILL|expire_time stepped down, not up (#1156)|s/f32::from_bits\(if x > 0\.0 \{ bits \+ 1 \} else \{ bits - 1 \}\)/f32::from_bits(if x > 0.0 { bits - 1 } else { bits + 1 })/'
	'KILL|multieffect slot not cleared (#1156)|s/        \/\/ #1156: cleared, so nothing of the slot.s last effect carries over\.\n        ptr::write_bytes\(e, 0, f\.effect_size\);\n//'
	'KILL|bad starteffect type claims its slot (#1156)|s/    match effect as c_int \{/    *at::<c_int>(e, f.kind) = effect as c_int;\n    match effect as c_int {/'
	'KILL|bad starteffect type sets the return (#1156)|s/    match effect as c_int \{/    *(*f.globals).add(OFS_RETURN) = idx as c_float;\n    match effect as c_int {/'
	'SAVE|line tails never saved (#1156, #1173)|s/if required \|\| fields\.iter\(\)\.any\(\|&o\| float_set\(e, o\)\) \{/if false {/'
	'SAVE|line tails saved when unset (#1156, #1173)|s/if required \|\| fields\.iter\(\)\.any\(\|&o\| float_set\(e, o\)\) \{/if true {/'
	'SAVE|a tail saved by its first field alone (#1156)|s/if required \|\| fields\.iter\(\)\.any\(/if required || fields[..1].iter().any(/'
	'SAVE|-0 counts as set (#1156)|s/\.to_bits\(\) & 0x7fff_ffff != 0/.to_bits() != 0/'
	'SAVE|line tails never read (#1156, #1173)|s/if c == b.\\n. as c_int \|\| c == b.\\r. as c_int \|\| c == EOF \{\n        fscanf/if true {\n        fscanf/'
	'SAVE|line tail read at EOF (#1156, #1173)|s/ \|\| c == EOF \{\n        fscanf/ {\n        fscanf/'
	'SAVE|line blanks not skipped (#1156, #1173)|s/    while c == b. . as c_int \|\| c == b.\\t. as c_int \{/    while false {/'
	'SAVE|old line end not skipped (#1156, #1173)|s/\n        fscanf\(fh, c"\\n"\.as_ptr\(\)\);//'
	'SAVE|tail scans unchecked (#1156, #1173)|s/        err \+= \(fscanf\(fh, format, e\.add\(o\)\) != 1\) as c_int;/        fscanf(fh, format, e.add(o));/'
	'SAVE|tail last field without its newline (#1156)|s/(\{ c")%f\\n("\.as_ptr\(\) \};\n\s+fprintf)/$1%f $2/'
	'SAVE|smoke tail is the frame length (#1173)|s/Tail::Smoke => \(\[f\.smoke_frame, /Tail::Smoke => ([f.smoke_framelength, /'
	'SAVE|smoke saved without its frame again (#1173)|s/visit\(Saved::End\(f\.smoke_framelength, Tail::Smoke\)\)/visit(Saved::FloatLine(f.smoke_framelength))/'
	'INIT|bone spin from PARM4 again (#1201)|s/copy_parm_vec\(2, e, f\.missile_avelocity\)/copy_parm_vec(4, e, f.missile_avelocity)/'
	'SAVE|a repeated load index keeps the old slot (#1173)|s/        ptr::write_bytes\(e, 0, f\.effect_size\);\n//'
	'KILL|expire_time added in float|s/\(\*f\.time \+ seconds\) as c_float/(*f.time as c_float + seconds as c_float)/'
	'KILL|CE_FLOOR_EXPLOSION3 fatal again (#1156)|s/if effect as c_int == CE_FLOOR_EXPLOSION3 \{/if effect as c_int == CE_FLOOR_EXPLOSION3 + 256 {/'
	'KILL|dropped start keeps the stale return (#1156)|s/        \*\(\*f\.globals\)\.add\(OFS_RETURN\) = -1\.0;\n//'
	'KILL|dropped start returns slot 0 (#1156)|s/\.add\(OFS_RETURN\) = -1\.0;/.add(OFS_RETURN) = 0.0;/'
	'KILL|drop warns every time (#1156)|s/            FLOOR_EXPLOSION3_WARNED = true;\n//'
	'KILL|drop never warns (#1156)|s/if !FLOOR_EXPLOSION3_WARNED \{/if FLOOR_EXPLOSION3_WARNED {/'
	'KILL|drop clears the slot the scan finds (#1156)|s/(        \*\(\*f\.globals\)\.add\(OFS_RETURN\) = -1\.0;)/        if let Some(i) = init::free_slot(f.kind, f.expire_time) { ptr::write_bytes(slot(i), 0, f.effect_size); }\n$1/'
	'KILL|NUM_FOR_EDICT given the global as a number|s/NUM_FOR_EDICT\(\(\*facts\(\)\.edicts\)\.wrapping_offset\(g_int\(ofs\) as isize\)\)/NUM_FOR_EDICT((*facts().edicts).wrapping_offset(g_int(ofs) as isize * 4))/'
)

killed=0 survived=0
for i in "${!mutants[@]}"; do
	if (( i && $# )) && ! printf '%s\n' "$@" | grep -Fxq "$i"; then continue; fi
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	case $kind in
		INIT|SAVE|WIRE) file=src/sv_effect_${kind,,}.rs ;;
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

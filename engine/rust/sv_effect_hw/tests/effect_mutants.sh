#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Proves the sv_effect_hw differential harness can fail (#1153).  Applies each
# mutant to the host or a shared module, rebuilds
# with sv_effect_hw, runs run_diff_harness.sh without the coverage pass, and
# requires it to fail for every mutant except the CONTROL, which only edits a
# comment and must survive.  The files are restored on exit.
#
#   bash engine/rust/sv_effect_hw/tests/effect_mutants.sh          # all mutants
#   bash engine/rust/sv_effect_hw/tests/effect_mutants.sh 3 7      # mutants 3 and 7
#
# Not part of any gate (it rewrites tracked sources); run it when a
# source or diff_harness.c changes.  MUTANT_SEEDS sets the case count
# per run (default 3000).  Needs perl, cargo, cc: run inside `nix develop`.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
host="$crate/src/sv_effect_hw.rs"
init="$crate/src/sv_effect_init.rs"
wire="$crate/src/sv_effect_wire.rs"
save="$crate/src/sv_effect_save.rs"
sources=("$host" "$init" "$save" "$wire")
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
for file in "${sources[@]}"; do cp "$file" "$work/"; done
restore() {
	for file in "${sources[@]}"; do cp "$work/${file##*/}" "$file"; done
}
trap restore EXIT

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
	'KILL|drilla speed by a saturating cast|s/integer\(\*at::<c_float>\(e, f\.missile_speed\)\)/*at::<c_float>(e, f.missile_speed) as c_int/'
	'KILL|bubble offsets by a saturating cast|s/MSG_WriteByte\(msg, integer\(value\)\);/MSG_WriteByte(msg, value as c_int);/'
	'KILL|scarab chain without its material|s/MSG_WriteShort\(msg, owner\.wrapping_add\(\*at::<c_int>\(e, f\.chain_material\)\)\);/MSG_WriteShort(msg, owner);/'
	'KILL|crossbow volley without its seed|s/                MSG_WriteByte\(msg, \*at::<c_int>\(e, f\.xbow_randseed\)\);\n//'
	'KILL|four bolts can turn|s/for i in 0\.\.5 \{/for i in 0..4 {/'
	'KILL|client_list not kept|s/        \*at::<c_uint>\(e, f\.client_list\) = clients_multicast;\n//'
	'KILL|PVS and all swapped|s/if do_test \{ f\.pvs_r \} else \{ f\.all_r \}/if do_test { f.all_r } else { f.pvs_r }/'
	'KILL|staging left full after a buffer write|s/(SZ_Write\(sb, \(\*msg\)\.data as \*const c_void, \(\*msg\)\.cursize\);)\n        SZ_Clear\(msg\);/$1/'
	'INIT|a slot expiring now is still taken|s/expire as c_double <= \*f\.time/(expire as c_double) < *f.time/'
	'KILL|type byte by a saturating cast|s/let effect = integer\(g_float\(OFS_PARM0\)\) as u8;\n\n    \/\/ #1156: no HexenWorld/let effect = g_float(OFS_PARM0) as u8;\n\n    \/\/ #1156: no HexenWorld/'
	'INIT|claimed slot not cleared|s/    ptr::write_bytes\(e, 0, facts\(\)\.effect_size\);\n//'
	'KILL|starteffect returns 0|s/\*\(\*f\.globals\)\.add\(OFS_RETURN\) = idx as c_float;/*(*f.globals).add(OFS_RETURN) = 0.0;/'
	'INIT|flame frame length 0.5|s/\*at::<c_float>\(e, f\.smoke_framelength\) = 0\.05;/*at::<c_float>(e, f.smoke_framelength) = 0.5;/'
	'INIT|bone avelocity from the angle|s/copy_parm_vec\(2, e, f\.missile_avelocity\)/copy_parm_vec(3, e, f.missile_avelocity)/'
	'KILL|still tripmine lasts 10s|s/CE_TRIPMINESTILL \{ 70\.0 \}/CE_TRIPMINESTILL { 10.0 }/'
	'KILL|three-bolt volley all active|s/if bolts == 3 \{ 7 \} else \{ 31 \}/if bolts == 3 { 31 } else { 31 }/'
	'KILL|multieffect keeps the id count|s/    MULTI_EFFECT_ID_COUNT = 0;\n//'
	'KILL|multieffect velocity as floats|s/    coords\(sb, velocity\);/    wire::floats(sb, velocity);/'
	'KILL|seed modulus 9967|s/wrapping_add\(573\) % 9968/wrapping_add(573) % 9967/'
	'KILL|seedrand divides (the IEEE quotient)|s/RANDOMSEED as c_float \* \(1\.0 \/ 9968\.0\)/RANDOMSEED as c_float \/ 9968.0/'
	'SAVE|quake radius without its newline|s/visit\(Saved::FloatLine\(f\.quake_radius\)\);/visit(Saved::Float(f.quake_radius));/'
	'SAVE|load ignores a bad effect header|s/let mut err = \(header != 2\) as c_int;/let mut err = 0;/'
	'SAVE|load refuses 256 effects|s/total < 0 \|\| total > f\.max_effects/total < 0 || total >= f.max_effects/'
	'SAVE|load takes index 256|s/if idx < 0 \|\| idx >= f\.max_effects \{/if idx < 0 || idx > f.max_effects {/'
	'SAVE|load keeps the old slots|s/    ptr::write_bytes\(f\.effects, 0, f\.max_effects as usize \* f\.effect_size\);\n//'
	'KILL|load bad type leaves the file open|s/        fclose\(fh\);\n        let name = c"SV_LoadEffects"/        if !matches!(error, LoadError::BadType) { fclose(fh); }\n        let name = c"SV_LoadEffects"/'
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
	'KILL|drop clears the slot the scan finds (#1156)|s/(        \*\(\*f\.globals\)\.add\(OFS_RETURN\) = -1\.0;)/        let i = init::free_slot(f.kind, f.expire_time);\n        if i < f.max_effects { ptr::write_bytes(slot(i), 0, f.effect_size); }\n$1/'
	'KILL|NUM_FOR_EDICT given the global as a number|s/NUM_FOR_EDICT\(\(\*facts\(\)\.edicts\)\.wrapping_offset\(g_int\(ofs\) as isize\)\)/NUM_FOR_EDICT((*facts().edicts).wrapping_offset(g_int(ofs) as isize * 4))/'
)

pick=("$@")
killed=0 survived=0 total=0
for i in "${!mutants[@]}"; do
	if [ ${#pick[@]} -gt 0 ] && ! printf '%s\n' "${pick[@]}" | grep -qx "$i"; then continue; fi
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	restore
	src=$host
	if [ "$kind" = SAVE ]; then src=$save; fi
	if [ "$kind" = INIT ]; then src=$init; fi
	if [ "$kind" = WIRE ]; then src=$wire; fi
	orig="$work/${src##*/}"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	target="$work/target"
	cargo build -q --release --offline --manifest-path "$crate/Cargo.toml" --target-dir "$target" \
		--features sv_effect_hw 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
	status=0
	VARIANT=hwsv HARNESS_SKIP_COVERAGE=1 OUT="$work/out-$i" RUST_LIB="$target/release/libengine_rs.a" \
		bash "$here/run_diff_harness.sh" "${MUTANT_SEEDS:-3000}" >"$work/run-$i.log" 2>&1 || status=$?
	total=$((total + 1))
	if [ "$kind" = CONTROL ]; then
		[ "$status" -eq 0 ] || { echo "FAIL: control $i ($name) failed the harness" >&2; tail "$work/run-$i.log" >&2; exit 1; }
		echo "control $i survives: $name"
	elif [ "$status" -ne 0 ]; then
		killed=$((killed + 1))
		echo "killed $i: $name ($(grep -m1 -E 'differ|: .*!|CHECK|seed' "$work/run-$i.log" | sed 's/.*diff_harness.c:[0-9]*: //' | cut -c1-90))"
	else
		survived=$((survived + 1))
		echo "SURVIVED $i: $name"
	fi
done
echo "mutants: $killed killed, $survived survived, of $((total - 1)) (+1 control)"
[ "$survived" -eq 0 ]

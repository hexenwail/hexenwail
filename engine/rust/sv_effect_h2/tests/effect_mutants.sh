#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Proves the sv_effect_h2 differential harness can fail (#1152).  Applies
# each mutant to the host or a shared module in turn, rebuilds the
# archive with sv_effect_h2, runs run_diff_harness.sh (h2ded, no coverage
# pass), and requires it to fail for every mutant except the CONTROL, which
# only edits a comment and must survive.  The files are restored on exit.
#
#   bash engine/rust/sv_effect_h2/tests/effect_mutants.sh        # all mutants
#   bash engine/rust/sv_effect_h2/tests/effect_mutants.sh 3 7    # mutants 3 and 7
#
# Not part of any gate (it rewrites tracked sources); run it when a
# source or diff_harness.c changes.  MUTANT_SEEDS sets the seed
# count per run (default 300).  Needs perl, cargo, cc: run inside
# `nix develop`.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
host="$crate/src/sv_effect_h2.rs"
init="$crate/src/sv_effect_init.rs"
save="$crate/src/sv_effect_save.rs"
casts="$crate/src/c_cast.rs"
sources=("$host" "$init" "$save" "$casts")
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
	'CONTROL|a comment changes|s/read one char, see what it is/read a char, see what it is/'
	'KILL|range test at a zero sv_ce_scale|s/&& \*f\.ce_scale > 0\.0;/\&\& *f.ce_scale >= 0.0;/'
	'KILL|earthquake range 701|s/origin\(f\.quake_origin, 700\.0\)/origin(f.quake_origin, 701.0)/'
	'KILL|teleporter puffs range 300|s/CE_TELEPORTERPUFFS => origin\(f\.tele_origin, 350\.0\)/CE_TELEPORTERPUFFS => origin(f.tele_origin, 300.0)/'
	'KILL|range not squared|s/\n        test_distance \*= test_distance;//'
	'KILL|a client exactly at the range gets it|s/if size > test_distance \{/if size >= test_distance {/'
	'KILL|sv_ce_max_size inclusive|s/\(\*sb\)\.cursize as c_float > \*f\.ce_max_size/(*sb).cursize as c_float >= *f.ce_max_size/'
	'KILL|inactive clients tested|s/client\.add\(f\.client_active\) as \*const c_int\) == 0/client.add(f.client_active) as *const c_int) == 2/'
	'KILL|smoke frame sent at protocol 18|s/if \*f\.protocol > f\.raven_111 \{\n                    MSG_WriteFloat/if *f.protocol >= f.raven_111 {\n                    MSG_WriteFloat/'
	'KILL|fountain float angles for any js client|s/\*f\.js_protocol19 != 0 && \*f\.protocol == f\.raven_112/*f.js_protocol19 != 0/'
	'KILL|snow flags as a short|s/MSG_WriteByte\(sb, \*int_at\(e, f\.rain_flags\)\)/MSG_WriteShort(sb, *int_at(e, f.rain_flags))/'
	'INIT|a slot expiring now is not free|s/expire as c_double <= \*f\.time/(expire as c_double) < *f.time/'
	'CAST|NaN to int is not INT_MIN|s/if f\.is_nan\(\) \|\| f >= 2147483648\.0/if f >= 2147483648.0/'
	'INIT|bone avelocity from PARM4 again (#1201)|s/copy_parm_vec\(2, e, f\.missile_avelocity\)/copy_parm_vec(4, e, f.missile_avelocity)/'
	'INIT|bones expire after 1|s/expire_in\(e, 10\.0\);/expire_in(e, 1.0);/'
	'SAVE|loaded chunk type masked to 7 bits|s/\(u & 0xff\) as u8/(u \& 0x7f) as u8/'
	'KILL|smoke saved 1.12 style at protocol 18|s/f\.e_expire_time, \*f\.protocol > f\.raven_111/f.e_expire_time, *f.protocol >= f.raven_111/'
	'SAVE|protocol-18 save drops the smoke frame again (#1158)|s/if required \|\| fields\.iter/if required || !matches!(tail, Tail::Smoke) \&\& fields.iter/'
	'SAVE|-0 counts as set (#1158)|s/\.to_bits\(\) & 0x7fff_ffff != 0/.to_bits() != 0/'
	'SAVE|body saved origin only again (#1158)|s/if required \|\| fields\.iter/if required || !matches!(tail, Tail::Body) \&\& fields.iter/'
	'SAVE|body tail written when unset (#1158)|s/if required \|\| fields\.iter/if required || matches!(tail, Tail::Body) || fields.iter/'
	'SAVE|body tail never read (#1158)|s/if c == b.\\n. as c_int \|\| c == b.\\r. as c_int \|\| c == EOF \{\n        fscanf/if true {\n        fscanf/'
	'SAVE|body tail read at EOF (#1158)|s/ \|\| c == EOF \{\n        fscanf/ {\n        fscanf/'
	'SAVE|body line blanks not skipped (#1158)|s/    while c == b. . as c_int \|\| c == b.\\t. as c_int \{/    while false {/'
	'SAVE|old body line end not skipped (#1158)|s/\n        fscanf\(fh, c"\\n"\.as_ptr\(\)\);//'
	'SAVE|body skin scan unchecked (#1158)|s/err \+= \(fscanf\(fh, format, e\.add\(o\)\) != 1\) as c_int;/let failed = fscanf(fh, format, e.add(o)) != 1; err += (failed \&\& i != 3) as c_int;/'
	'KILL|1.11 smoke load does not push back|s/            ungetc\(c, fh\);\n//'
	'SAVE|effect count doubled|s/            count \+= 1;/            count += 2;/'
	'KILL|jsHexen2 layout named at 63|s/if i == 64 \{/if i == 63 {/'
	'KILL|truncated lightstyles leave the file open|s/        if fscanf\(f_, c"%32767s\\n"\.as_ptr\(\), str_\) != 1 \{\n            fclose\(f_\);/        if fscanf(f_, c"%32767s\\n".as_ptr(), str_) != 1 {/'
	'SAVE|a chunk forgets the last u|s/        let mut err = \(header/        u = 0;\n        let mut err = (header/'
	'KILL|QC gets the slot plus one|s/\*g_float\(f\.ofs_return\) = idx as c_float;/*g_float(f.ofs_return) = (idx + 1) as c_float;/'
	'INIT|rain color saturates|s/\*at::<c_int>\(e, f\.rain_color\) = cvt_c\(\*parm\(5\)\);/*at::<c_int>(e, f.rain_color) = *parm(5) as c_int;/'
	'KILL|effect type saturates|s/let effect = byte_f\(\*parm\(0\)\);/let effect = *parm(0) as u8;/'
	'SAVE|load does not clear the table|s/    ptr::write_bytes\(f\.effects, 0, f\.max_effects as usize \* f\.effect_size\);\n//'
	'KILL|teleporter body skin not sent|s/                MSG_WriteFloat\(sb, \*float_at\(e, f\.tele_skinnum\)\);\n//'
	'KILL|bad starteffect type claims its slot (#1158)|s/    match effect as c_int \{/    *int_at(e, f.e_type) = effect as c_int;\n    match effect as c_int {/'
	'KILL|bad starteffect type sets the return (#1158)|s/    match effect as c_int \{/    *g_float(f.ofs_return) = idx as c_float;\n    match effect as c_int {/'
	'SAVE|a repeated load index keeps the old slot (#1158)|s/        ptr::write_bytes\(e, 0, f\.effect_size\);\n//'
	'KILL|bad load index leaves the file open (#1158)|s/        fclose\(fh\);\n        let name = c"SV_LoadEffects"/        if !matches!(error, LoadError::BadIndex | LoadError::MissingIndex) { fclose(fh); }\n        let name = c"SV_LoadEffects"/'
	'KILL|bad load type leaves the file open (#1158)|s/        fclose\(fh\);\n        let name = c"SV_LoadEffects"/        if !matches!(error, LoadError::BadType) { fclose(fh); }\n        let name = c"SV_LoadEffects"/'
	'KILL|malformed effect leaves the file open (#1158)|s/        fclose\(fh\);\n        let name = c"SV_LoadEffects"/        if !matches!(error, LoadError::Malformed(_)) { fclose(fh); }\n        let name = c"SV_LoadEffects"/'
	'SAVE|a short effect loads (#1158)|s/if err != 0 \{/if false \&\& err != 0 {/'
	'SAVE|a vector.s last scan unchecked (#1158)|s/err \+= \(fscanf\(fh, field\.format\(\), e\.add\(o\)\) != 1\) as c_int;/let failed = fscanf(fh, field.format(), e.add(o)) != 1; err += (failed \&\& !matches!(field, Saved::FloatLine(_) | Saved::End(..))) as c_int;/'
	'SAVE|a failed effect header ignored (#1158)|s/let mut err = \(header != 2\) as c_int;/let mut err = 0;/'
	'SAVE|a legacy gravity well refused (#1158)|s/                    fscanf\(fh, field\.format\(\), at::<c_int>\(e, o\)\);/                    err += (fscanf(fh, field.format(), at::<c_int>(e, o)) != 1) as c_int;/'
	'KILL|gravity well saved without color|s/            visit\(Saved::GravityColor\(f\.rd_color\)\);\n//'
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
	if [ "$kind" = CAST ]; then src=$casts; fi
	orig="$work/${src##*/}"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	target="$work/target"
	cargo build -q --release --offline --manifest-path "$crate/Cargo.toml" --target-dir "$target" \
		--features sv_effect_h2 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
	status=0
	VARIANT=h2ded HARNESS_SKIP_COVERAGE=1 HARNESS_SKIP_BENCH=1 OUT="$work/out-$i" \
		RUST_LIB="$target/release/libengine_rs.a" \
		bash "$here/run_diff_harness.sh" "${MUTANT_SEEDS:-300}" >"$work/run-$i.log" 2>&1 || status=$?
	total=$((total + 1))
	if [ "$kind" = CONTROL ]; then
		[ "$status" -eq 0 ] || { echo "FAIL: control $i ($name) failed the harness" >&2; tail "$work/run-$i.log" >&2; exit 1; }
		echo "control $i survives: $name"
	elif [ "$status" -ne 0 ]; then
		killed=$((killed + 1))
		echo "killed $i: $name ($(grep -m1 -E 'FAIL|differ in|died|CHECK' "$work/run-$i.log" | cut -c1-110))"
	else
		survived=$((survived + 1))
		echo "SURVIVED $i: $name"
	fi
done
echo "mutants: $killed killed, $survived survived, of $((total - 1)) (+1 control)"
[ "$survived" -eq 0 ]

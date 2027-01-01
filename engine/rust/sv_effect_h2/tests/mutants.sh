#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Apply only to a private engine tree. Arguments select mutant indices;
# the short lane uses all directed cases and the first six seed blocks.
set -euo pipefail
source_dir=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
crate=$work/engine/rust
mkdir -p "$crate/sv_effect_h2" "$crate/tests"
cp "$source_dir/tests/server_layout.c" "$crate/tests/"
cp -R "$source_dir"/{src,Cargo.toml,build.rs,sv_effect_h2_target.c} "$crate/"
cp -R "$source_dir"/sv_effect_h2/{Cargo.toml,tests} "$crate/sv_effect_h2/"
ln -s "$source_dir"/{sv_effect_target.h,sv_effect_adapter.inc} "$crate/"
ln -s "$source_dir"/../{h2shared,hexen2,hexenworld} "$work/engine/"
ln -s "$source_dir/../../common" "$work/"
here=$crate/sv_effect_h2/tests
host="$crate/src/sv_effect_h2.rs"
init="$crate/src/sv_effect_init.rs"
save="$crate/src/sv_effect_save.rs"
wire="$crate/src/sv_effect_wire.rs"
casts="$crate/src/c_cast.rs"
# The host owns fclose; the isolated replay performs that handoff in finish_file.
replay="$here/scenarios.c"
sources=("$host" "$init" "$save" "$wire" "$casts" "$replay")
for file in "${sources[@]}"; do cp "$file" "$work/"; done
restore() {
	for file in "${sources[@]}"; do cp "$work/${file##*/}" "$file"; done
}
# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/only an immediate line break/only an immediate newline/'
	'KILL|range test at a zero sv_ce_scale|s/unsafe \{ sv_ce_scale\.value \} > 0\.0;/unsafe { sv_ce_scale.value } >= 0.0;/'
	'WIRE|earthquake range 701|s/origin\(f\.quake_origin, 700\.0\)/origin(f.quake_origin, 701.0)/'
	'WIRE|teleporter puffs range 300|s/CE_TELEPORTERPUFFS \| CE_TELEPORTERBODY =>/CE_TELEPORTERPUFFS => origin(f.teleporter_origin, 300.0),\n                CE_TELEPORTERBODY =>/'
	'KILL|range not squared|s/test_distance \*= test_distance;//'
	'KILL|a client exactly at the range gets it|s/size > test_distance/size >= test_distance/'
	'KILL|sv_ce_max_size inclusive|s/as c_float > limit/as c_float >= limit/'
	'KILL|inactive clients tested|s/if active == 0 \{/if active == 2 {/'
	'WIRE|smoke frame sent at protocol 18|s/if protocol\(\) > PROTOCOL_RAVEN_111 \{/if protocol() >= PROTOCOL_RAVEN_111 {/'
	'KILL|fountain float angles for any js client|s/crate::h2_protocol::is_js19\(protocol\(\), enabled\)/enabled != 0/'
	'KILL|snow flags as a short|s/msg\.byte\(e\.get\(f\.rain_flags\)\)/msg.short(e.get(f.rain_flags))/'
	'INIT|a slot expiring now is not free|s/expire as c_double <= now\(\)/(expire as c_double) < now()/'
	'CAST|NaN to int is not INT_MIN|s/if f\.is_nan\(\) \|\| f >= 2147483648\.0/if f >= 2147483648.0/'
	'INIT|bone avelocity from PARM4 again (#1201)|s/e\.set\(f\.missile_avelocity, p\.vector\(2\)\)/e.set(f.missile_avelocity, p.vector(4))/'
	'INIT|bones expire after 1|s/expire_in\(e, 10\.0\);/expire_in(e, 1.0);/'
	'SAVE|loaded chunk type masked to 7 bits|s/\(self\.u & 0xff\) as u8/(self.u & 0x7f) as u8/'
	'SAVE|smoke saved 1.12 style at protocol 18|s/protocol\(\) > PROTOCOL_RAVEN_111/protocol() >= PROTOCOL_RAVEN_111/'
	'SAVE|protocol-18 save drops the smoke frame again (#1158)|s/if required \|\| fields\.iter/if required || !matches!(tail, Tail::Smoke) \&\& fields.iter/'
	'SAVE|-0 counts as set (#1158)|s/\.to_bits\(\) & 0x7fff_ffff != 0/.to_bits() != 0/'
	'SAVE|body saved origin only again (#1158)|s/if required \|\| fields\.iter/if required || !matches!(tail, Tail::Body) \&\& fields.iter/'
	'SAVE|body tail written when unset (#1158)|s/if required \|\| fields\.iter/if required || matches!(tail, Tail::Body) || fields.iter/'
	'SAVE|body tail never read (#1158)|s/if c == b.\\n. as c_int \|\| c == b.\\r. as c_int \|\| c == EOF \{/if true {/'
	'SAVE|body tail read at EOF (#1158)|s/ \|\| c == EOF \{/ {/'
	'SAVE|body line blanks not skipped (#1158)|s/    while c == b. . as c_int \|\| c == b.\\t. as c_int \{/    while false {/'
	'SAVE|old body line end not skipped (#1158)|s/input\.skip_space\(\);//'
	'SAVE|body skin scan unchecked (#1158)|s/err \+= input\.tail\(e, o, i \+ 1 == n\);/let failed = input.tail(e, o, i + 1 == n); if i != 3 { err += failed; }/'
	'SAVE|1.11 smoke load does not push back|s/if !input\.eof\(\) \{\s+input\.unget\(c\);\s+\}//'
	'SAVE|effect count doubled|s/table\.occupied\(\)\.count\(\)/2 * table.occupied().count()/'
	'SAVE|jsHexen2 layout named at 63|s/if i == JS_MAX_LIGHTSTYLES as c_int \{/if i == 63 {/'
	'REPLAY|truncated lightstyles leave the file open|s/if \(!writing\)/if (!writing && result.status != SV_EFFECT_MISSING_STYLE)/'
	'SAVE|a chunk forgets the last u|s/let mut err = \(header/input.u = 0;\n            let mut err = (header/'
	'INIT|QC gets the slot plus one|s/p\.result\(idx as c_float\);/p.result((idx + 1) as c_float);/'
	'INIT|rain color saturates|s/e\.set\(f\.rain_color, cvt_c\(p\.float\(5\)\)\);/e.set(f.rain_color, p.float(5) as c_int);/'
	'INIT|effect type saturates|s/cvt_c\(self\.float\(0\)\) as u8/self.float(0) as u8/'
	'SAVE|load does not clear the table|s/table\.clear\(\);//'
	'WIRE|teleporter body skin not sent|s/self\.float\(e\.get\(f\.teleporter_skinnum\)\);//'
	'INIT|bad starteffect type claims its slot (#1158)|s/if !fill\(/e.set_kind(kind);\n        if !fill(/'
	'INIT|bad starteffect type sets the return (#1158)|s/if !fill\(/p.result(idx as c_float);\n        if !fill(/'
	'SAVE|a repeated load index keeps the old slot (#1158)|s/\be\.clear\(\);//'
	'REPLAY|bad load index leaves the file open (#1158)|s/if \(!writing\)/if (!writing && result.status != SV_EFFECT_BAD_INDEX && result.status != SV_EFFECT_MISSING_INDEX)/'
	'REPLAY|bad load type leaves the file open (#1158)|s/if \(!writing\)/if (!writing && result.status != SV_EFFECT_BAD_TYPE)/'
	'REPLAY|malformed effect leaves the file open (#1158)|s/if \(!writing\)/if (!writing && result.status != SV_EFFECT_MALFORMED)/'
	'SAVE|a short effect loads (#1158)|s/if err != 0 \{/if false \&\& err != 0 {/'
	'SAVE|a vector.s last scan unchecked (#1158)|s/err \+= input\.field\(e, field\);/let failed = input.field(e, field); if !matches!(field, Saved::FloatLine(_) | Saved::End(..)) { err += failed; }/'
	'SAVE|a failed effect header ignored (#1158)|s/let mut err = \(header != 2\) as c_int;/let mut err = 0;/'
	'SAVE|a legacy gravity well refused (#1158)|s/unsafe \{ fscanf\(self\.fh, format, e\.ptr\(o\)\) \};\n                return 0;/return (unsafe { fscanf(self.fh, format, e.ptr(o)) } != 1) as c_int;/'
	'KILL|gravity well saved without color|s/            visit\(Saved::GravityColor\(f\.rd_color\)\);\n//'
)

pick=("$@")
killed=0 survived=0 controls=0
for i in "${!mutants[@]}"; do
	if [ ${#pick[@]} -gt 0 ] && ! printf '%s\n' "${pick[@]}" | grep -qx "$i"; then continue; fi
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	restore
	src=$host
	if [ "$kind" = REPLAY ]; then src=$replay; fi
	if [ "$kind" = SAVE ] || [ "$kind" = CONTROL ]; then src=$save; fi
	if [ "$kind" = INIT ]; then src=$init; fi
	if [ "$kind" = WIRE ]; then src=$wire; fi
	if [ "$kind" = CAST ]; then src=$casts; fi
	orig="$work/${src##*/}"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	target="$work/target"
	cargo build -q --release --offline --manifest-path "$crate/Cargo.toml" --target-dir "$target" \
		--features sv_effect_h2,server_layout 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
	status=0
    VARIANT=h2ded MUTANT_RUN=1 HARNESS_SKIP_BENCH=1 OUT="$work/out" \
        MUTANT_SEEDS=${MUTANT_SEEDS:-300} RUST_LIB="$target/release/libengine_rs.a" \
        bash "$here/replay.sh" >"$work/run-$i.log" 2>&1 || status=$?
	if [ "$kind" = CONTROL ]; then
		[ "$status" -eq 0 ] || { echo "FAIL: control $i ($name) failed the harness" >&2; tail "$work/run-$i.log" >&2; exit 1; }
		controls=$((controls+1))
		echo "control $i survives: $name"
    elif ((status)) && grep -Eq 'effect mismatch:|CHECK failed:|FAIL: #1158|test slot_expiry \.\.\. FAILED' "$work/run-$i.log"; then
        killed=$((killed+1))
        echo "killed $i: $name"
    elif ((status)); then
        tail -30 "$work/run-$i.log" >&2
        echo "FAIL: inconclusive mutant $i" >&2
        exit 2
	else
		survived=$((survived + 1))
		echo "SURVIVED $i: $name"
	fi
done
echo "mutants: $killed killed, $survived survived, of $((killed + survived)) (+$controls control)"
[ "$survived" -eq 0 ]

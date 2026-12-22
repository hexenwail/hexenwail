#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_ents_hw differential harness can fail (#469 slice G1).
# Applies each mutant to sv_ents_hw.rs or sv_fat_pvs.rs, rebuilds the
# archive with sv_ents_hw,world_trace_hw, runs run_g1_harness.sh without the
# coverage pass, and requires a MISMATCH -- a difference between the Rust and
# the C -- for every mutant except the ones marked EQUIVALENT, whose proofs
# are below, and the CONTROL, which only edits a comment and must survive.
# Both modules are restored on exit.
#
#   bash engine/rust/sv_ents_hw/tests/g1_mutants.sh            # all mutants
#   bash engine/rust/sv_ents_hw/tests/g1_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites tracked sources); run it
# when either module or the harness changes. HARNESS_CASES sets the case
# count per run (default 50000).  Needs perl, cargo, cc -- run inside
# `nix develop`.
#
# EQUIVALENT, with proofs:
#   * "list full at >= 32": a count starts at 0 (static initialiser, or
#     SV_ClearPackedEntities) and add_to increments it only when it is not
#     32, so it never exceeds 32 and `>=' and `==' agree on every value it
#     takes.
#   * "ice mace window closed": `|(double) s - 0.1| <= 0.05' differs from
#     `< 0.05' only where the double difference is exactly +-0.05.  For a
#     float s outside [0.04, 0.16] it is at least 0.06 away; inside, all
#     16,777,217 floats were checked in IEEE double and none lands on it
#     (python3: struct-pack every bit pattern from 0.04f to 0.16f, test
#     abs(s - 0.1) == 0.05).
#   * "raven frame 4 bits": the frame is only ever used as `frame << 5' in
#     the sixth byte, stored as its low eight bits.  `(f & 15) << 5' and
#     `(f & 7) << 5' differ only in bit 8, which that store drops, so the
#     byte is the same for every frame (the C's own `& 7' says what the wire
#     carries, and the port keeps it).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
host="$crate/src/sv_ents_hw.rs"
walk="$crate/src/sv_fat_pvs.rs"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
sources=("$host" "$walk")
for file in "${sources[@]}"; do cp "$file" "$work/"; done
restore() {
	for file in "${sources[@]}"; do cp "$work/${file##*/}" "$file"; done
}
trap restore EXIT
export HARNESS_CASES="${HARNESS_CASES:-50000}"
export HARNESS_FAIL_FAST=1

# kind|name|perl -0 substitution. KILL and WALK (shared traversal) must mismatch,
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/the inclusive OR/the bitwise OR/'
	# the fat PVS walk
	'WALK|a node with contents 0 is a leaf|s/if contents < 0 \{/if contents <= 0 {/'
	'WALK|solid leaves read too|s/if contents != solid \{/if true {/'
	'WALK|only solid leaves read|s/if contents != solid \{/if contents == solid {/'
	'WALK|PVS asked of another model|s/Mod_LeafPVS\(node, world\)/Mod_LeafPVS(node, core::ptr::null_mut())/'
	'WALK|first row mixed with stale bits|s/if !filled \{/if false {/'
	'WALK|last byte not ORed|s/zip\(row\)/zip(\&row[..row.len() - 1])/'
	'WALK|PVS copied, not ORed|s/\Q*dst |= *src;\E/*dst = *src;/'
	'WALK|8 units in front goes one way|s/if d > 8.0 \{/if d >= 8.0 {/'
	'WALK|8 units behind goes one way|s/\} else if d < -8.0 \{/} else if d <= -8.0 {/'
	'WALK|a 16-unit window|s/if d > 8.0 \{/if d > 16.0 {/'
	'WALK|front goes back|s/if d > 8.0 \{\n            node = \*children;/if d > 8.0 {\n            node = *children.add(1);/'
	'WALK|back goes front|s/\} else if d < -8.0 \{\n            node = \*children.add\(1\);/} else if d < -8.0 {\n            node = *children;/'
	'WALK|straddling goes back only|s/\n            filled = walk\(org, world, solid, \*children, fat, filled\);\n/\n/'
	'WALK|plane z ignored|s/ \+ \*org.add\(2\) \* \*plane.add\(2\)\)/)/'
	'WALK|distance added|s/- \*plane.add\(3\);/+ *plane.add(3);/'
	'WALK|dot product grouped right|s/\(\*org \* \*plane \+ \*org.add\(1\) \* \*plane.add\(1\) \+ \*org.add\(2\) \* \*plane.add\(2\)\)/(*org * *plane + (*org.add(1) * *plane.add(1) + *org.add(2) * *plane.add(2)))/'
	# SV_FatPVS
	'KILL|fatbytes rounds to 8 leafs|s/wrapping_add\(31\) >> 3/wrapping_add(7) >> 3/'
	'KILL|fatbytes in 16-bit units|s/wrapping_add\(31\) >> 3/wrapping_add(31) >> 4/'
	'WALK|one byte short cleared|s/\Qfat.fill(0);\E/fat[1..].fill(0);/'
	'WALK|first row flag lost on return|s/return true;/return false;/'
	'KILL|the guard one byte loose|s/if n as u32 as usize > hf\(\).fatpvs_size \{/if n as u32 as usize > hf().fatpvs_size + 1 {/'
	'KILL|the guard one byte tight|s/if n as u32 as usize > hf\(\).fatpvs_size \{/if n as u32 as usize >= hf().fatpvs_size {/'
	'KILL|the guard message|s/fat PVS bytes, more than/fat PVS bytes, over/'
	# the lists
	'KILL|raven2s not cleared|s/\n    \*\(&raw mut NUMRAVEN2S\) = 0;\n/\n/'
	'KILL|missiles not cleared|s/\n    \*\(&raw mut NUMMISSILES\) = 0;\n/\n/'
	'EQUIVALENT|list full at >= 32|s/if \*count == MAX_MISSILES as c_int \{/if *count >= MAX_MISSILES as c_int {/'
	'KILL|list full at 31|s/if \*count == MAX_MISSILES as c_int \{/if *count == MAX_MISSILES as c_int - 1 {/'
	'KILL|ravens tested before missiles|s/(    if modelindex == \*\(&raw const sv_magicmissmodel\) as f32 \{\n[^\n]*\n    \}\n)(    if modelindex == \*\(&raw const sv_ravenmodel\) as f32 \{\n[^\n]*\n    \}\n)/$2$1/'
	'KILL|model index compared as an int|s/if modelindex == \*\(&raw const sv_magicmissmodel\) as f32/if cvt_c(modelindex) == *(\&raw const sv_magicmissmodel)/'
	'KILL|raven2 not taken|s/return Some\(PackedModel::Raven2\);/return None;/'
	'KILL|raven2s filed as ravens|s/add_to\(&raw mut RAVEN2S, &raw mut NUMRAVEN2S, ent\)/add_to(\&raw mut RAVENS, \&raw mut NUMRAVENS, ent)/'
	# the packing
	'KILL|origin offset 4095|s/cvt_c\(\*o \+ 4096.0\) >> 1,/cvt_c(*o + 4095.0) >> 1,/'
	'KILL|z at full resolution|s/cvt_c\(\*o.add\(2\) \+ 4096.0\) >> 1,/cvt_c(*o.add(2) + 4096.0),/'
	'KILL|y nibble shifted 3|s/\(\(x >> 8\) \| \(y << 4\)\)/((x >> 8) | (y << 3))/'
	'KILL|x high bits shifted 7|s/\(\(x >> 8\) \| \(y << 4\)\)/((x >> 7) | (y << 4))/'
	'KILL|y high byte shifted 3|s/\(y >> 4\) as u8,/(y >> 3) as u8,/'
	'KILL|top nibble shifted 3|s/\(top << 4\)/(top << 3)/'
	# the missiles
	'KILL|missile count one short|s/MSG_WriteByte\(msg, n\);/MSG_WriteByte(msg, n - 1);/'
	'KILL|missiles under svc_nails|s/MSG_WriteByte\(msg, hf\(\).msg_packmissile\);/MSG_WriteByte(msg, hf().msg_nails);/'
	'KILL|ice mace test in float|s/\(\(scale as f64\) - 0.1\).abs\(\) < 0.05/(scale - 0.1f32).abs() < 0.05f32/'
	'KILL|ice mace test without fabs|s/\(\(scale as f64\) - 0.1\).abs\(\) < 0.05/((scale as f64) - 0.1) < 0.05/'
	'EQUIVALENT|ice mace window closed|s/\(\(scale as f64\) - 0.1\).abs\(\) < 0.05/((scale as f64) - 0.1).abs() <= 0.05/'
	'KILL|types swapped|s/            1 \/\/ assume ice mace/            2 \/\/ assume ice mace/'
	# the ravens
	'KILL|ravens skipped when only raven2s|s/if nr == 0 && nr2 == 0 \{/if nr == 0 {/'
	'KILL|raven count not written|s/\n    MSG_WriteByte\(msg, nr\);\n/\n/'
	'KILL|raven2 count not written|s/\n    MSG_WriteByte\(msg, nr2\);\n/\n/'
	'KILL|raven pitch from the yaw|s/let p = cvt_c\(16.0 \* angle\(ent, 0\) \/ 360.0\) & 15;\n        let frame/let p = cvt_c(16.0 * angle(ent, 1) \/ 360.0) \& 15;\n        let frame/'
	'KILL|raven pitch as the engine flags read it|s/let p = cvt_c\(16.0 \* angle\(ent, 0\) \/ 360.0\) & 15;\n        let frame/let p = cvt_c(angle(ent, 0) * (16.0f32 \/ 360.0)) \& 15;\n        let frame/'
	'EQUIVALENT|raven frame 4 bits|s/cvt_c\(vf\(ent, hf\(\).v_frame\)\) & 7/cvt_c(vf(ent, hf().v_frame)) \& 15/'
	'KILL|raven frame 2 bits|s/cvt_c\(vf\(ent, hf\(\).v_frame\)\) & 7/cvt_c(vf(ent, hf().v_frame)) \& 3/'
	'KILL|raven yaw 16 steps|s/cvt_c\(32.0 \* angle\(ent, 1\) \/ 360.0\) & 31/cvt_c(16.0 * angle(ent, 1) \/ 360.0) \& 31/'
	'KILL|raven frame shifted 4|s/\(yaw \| \(frame << 5\)\)/(yaw | (frame << 4))/'
	'KILL|raven2 pitch 3 bits|s/let p = cvt_c\(16.0 \* angle\(ent, 0\) \/ 360.0\) & 15;\n        let yaw = cvt_c\(256.0/let p = cvt_c(16.0 * angle(ent, 0) \/ 360.0) \& 7;\n        let yaw = cvt_c(256.0/'
	'KILL|raven2 yaw 255 steps|s/cvt_c\(256.0 \* angle\(ent, 1\) \/ 360.0\)/cvt_c(255.0 * angle(ent, 1) \/ 360.0)/'
	'KILL|ravens before missiles|s/    emit_missile_update\(msg\);\n    emit_raven_update\(msg\);/    emit_raven_update(msg);\n    emit_missile_update(msg);/'
)

# select by 1-based index, or all
if [ $# -gt 0 ]; then
	sel=("$@")
else
	sel=()
	for i in "${!mutants[@]}"; do sel+=("$((i + 1))"); done
fi

lib="$work/target/release/libengine_rs.a"
killed=0 equivalent=0 bad=0
for n in "${sel[@]}"; do
	m="${mutants[$((n - 1))]}"
	kind="${m%%|*}"; rest="${m#*|}"
	name="${rest%%|*}"; sub="${rest#*|}"
	restore
	src=$host
	if [ "$kind" = WALK ]; then src=$walk; kind=KILL; fi
	orig="$work/${src##*/}"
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
		bash "$here/run_g1_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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
	EQUIVALENT:survived) equivalent=$((equivalent + 1)); echo "equivalent #$n: $name (survives, as proved above)" ;;
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict ${why}" ;;
	esac
done
echo "mutants: ${#sel[@]} run, $killed killed, $equivalent equivalent, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"

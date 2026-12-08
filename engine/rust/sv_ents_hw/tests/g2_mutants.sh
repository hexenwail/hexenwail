#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_ents_hw slice G2 differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_ents_hw.rs in turn, rebuilds the
# archive with sv_ents_hw,world_trace_hw, runs run_g2_harness.sh without the
# coverage pass, and requires a MISMATCH -- a difference between the Rust and
# the C, or between the Rust and the documented behaviour in a directed case
# -- for every mutant except the CONTROL, which only edits a comment and must
# survive.  The file is restored on exit.
#
#   bash engine/rust/sv_ents_hw/tests/g2_mutants.sh            # all mutants
#   bash engine/rust/sv_ents_hw/tests/g2_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when the G2 half of sv_ents_hw.rs or g2_harness.c changes.  HARNESS_CASES
# sets the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.  g1_mutants.sh covers the G1 half.
#
# Not listed, because they are equivalent by construction rather than
# untested (each is the mutation one would try first):
#   * `bits & 511' (U_MOREBITS) as `bits & 255', and the header's
#     `bits & ~511' as `bits & ~255': no U_ bit is bit 8 (protocol.h), so
#     the two masks agree on every value `bits' takes.
#   * `0xff0000' (U_MOREBITS2) as `0x7f0000': no U_ bit is bit 23.
#   * `newnum < oldnum' as `newnum <= oldnum': the equal case has already
#     continued.
#   * EDICT_NUM(oldnum) for EDICT_NUM(newnum) in the delta branch: they are
#     equal there.
#   * The old side's end marker 9999 as 10000 (run once: it survived 50,000
#     cases).  It changes a branch only where the new side holds 9999 when
#     the old side has run out, and there both branches call EDICT_NUM(9999)
#     first, which fails the same way (sv_max_edicts is 768 in HexenWorld,
#     600 in the harness).  A new number above 9999 never ends the C's loop,
#     so neither side is given one.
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
	'CONTROL|a comment changes|s/\/\/ send an update/\/\/ send the update/'
	# SV_ResolveAlphaField
	'KILL|the offset not reset|s/\n    \*\(&raw mut sv_alpha_field_ofs\) = -1;\n/\n/'
	'KILL|the first def skipped|s/let mut i: c_int = 0;\n    while i < n \{\n        let d = ED_FieldDefAt/let mut i: c_int = 1;\n    while i < n {\n        let d = ED_FieldDefAt/'
	'KILL|one def too many|s/while i < n \{\n        let d = ED_FieldDefAt/while i <= n {\n        let d = ED_FieldDefAt/'
	'KILL|a prefix of the name matches|s/b"alpha\\0"\)/b"alpha")/'
	'KILL|the name misspelt|s/b"alpha\\0"\)/b"alph\\0")/'
	'KILL|the last alpha wins|s/(sv_alpha_field_ofs\) = \*d.add\(h.ddef_ofs\).cast::<c_int>\(\);)\n            return;/$1/'
	'KILL|the name read as the offset|s/\*d.add\(h.ddef_ofs\)/*d.add(h.ddef_s_name)/'
	# the class-dependent model name
	'KILL|a 64-character copy|s/clamp\(1, new_name.len\(\)\) - 1;/clamp(1, new_name.len());/'
	'KILL|the fourth character from the end|s/new_name\[len - 5\] = /new_name[len - 4] = /'
	'KILL|class out of range reads 2|s/            b.1.\n/            b\x272\x27\n/'
	'KILL|class 0 in range|s/if pc <= 0 \|\| pc > h.max_player_class/if pc < 0 || pc > h.max_player_class/'
	'KILL|the last class out of range|s/if pc <= 0 \|\| pc > h.max_player_class/if pc <= 0 || pc >= h.max_player_class/'
	'KILL|the digit one too high|s/\(pc \+ 48\) as u8/(pc + 49) as u8/'
	'KILL|five-character names not rewritten|s/if len >= 5 \{/if len > 5 {/'
	'KILL|a null model rewritten|s/ != 0 && model != 0 \{/ != 0 {/'
	'KILL|the flag test inverted|s/& h.fl_class_dependent\) != 0 && model/\& h.fl_class_dependent) == 0 \&\& model/'
	# SV_WriteDelta: the bits
	'KILL|origin window 0.2|s/\(miss as f64\) < -0.1 \|\| \(miss as f64\) > 0.1/(miss as f64) < -0.2 || (miss as f64) > 0.2/'
	'KILL|origin window in float|s/\(miss as f64\) < -0.1 \|\| \(miss as f64\) > 0.1/miss < -0.1f32 || miss > 0.1f32/'
	'KILL|every origin is origin1|s/bits \|= h.u_origin1 << i;/bits |= h.u_origin1;/'
	'KILL|angle1 sets angle2|s/bits \|= h.u_angle1;\n/bits |= h.u_angle2;\n/'
	'KILL|angle3 compares angle2|s/if to.angles\[2\] != from.angles\[2\]/if to.angles[1] != from.angles[2]/'
	'KILL|colormap never sent|s/if to.colormap != from.colormap \{/if false {/'
	'KILL|skin sets colormap|s/bits \|= h.u_skin;\n/bits |= h.u_colormap;\n/'
	'KILL|model16 from 255|s/if temp_index > 255 \{/if temp_index >= 255 {/'
	'KILL|the class index not compared|s/if temp_index != from.modelindex/if to.modelindex != from.modelindex/'
	'KILL|scale never sent|s/if to.scale != from.scale \{/if false {/'
	'KILL|abslight compares scale|s/if to.abslight != from.abslight/if to.abslight != from.scale/'
	'KILL|alpha gate above 100|s/>= h.protocol_hexenwail_1 &&/> h.protocol_hexenwail_1 \&\&/'
	'KILL|alpha ungated|s/\*client.add\(h.client_protocol\).cast::<c_int>\(\) >= h.protocol_hexenwail_1 && //'
	'KILL|negative sounds dropped|s/if to.wpn_sound != 0 \{/if to.wpn_sound > 0 {/'
	'KILL|morebits2 misses U_MODEL|s/if bits & 0xff0000 != 0 \{/if bits \& 0xfe0000 != 0 {/'
	'KILL|morebits misses morebits2|s/if bits & 511 != 0 \{/if bits \& 127 != 0 {/'
	'KILL|morebits2 tested after morebits|s/(    if bits & 0xff0000 != 0 \{\n.*?\n    \}\n)(    if bits & 511 != 0 \{\n.*?\n    \}\n)/$2$1/s'
	# SV_WriteDelta: the checks
	'KILL|negative numbers unset|s/if to.number == 0 \{/if to.number <= 0 {/'
	'KILL|512 allowed|s/if to.number >= 512 \{/if to.number > 512 {/'
	'KILL|the >= 512 message|s/c"Entity number >= 512"/c"Entity number > 511"/'
	'KILL|unchanged entities written|s/if bits == 0 && !force \{/if bits == 0 \&\& false {/'
	'KILL|forced entities skipped|s/if bits == 0 && !force \{/if bits == 0 {/'
	'KILL|U_REMOVE never fatal|s/if i & h.u_remove != 0 \{/if false {/'
	'KILL|U_REMOVE through SV_Error|s/Sys_Error\(c"U_REMOVE"/SV_Error(c"U_REMOVE"/'
	# SV_WriteDelta: the writes
	'KILL|origin1 dropped from the header|s/to.number \| \(bits & !511\)/to.number | (bits \& !1023)/'
	'KILL|the header short 15 bits|s/MSG_WriteShort\(msg, i & 0xffff\)/MSG_WriteShort(msg, i \& 0x7fff)/'
	'KILL|morebits byte 7 bits|s/MSG_WriteByte\(msg, bits & 255\)/MSG_WriteByte(msg, bits \& 127)/'
	'KILL|morebits2 byte from bit 15|s/MSG_WriteByte\(msg, \(bits >> 16\) & 0xff\)/MSG_WriteByte(msg, (bits >> 15) \& 0xff)/'
	'KILL|model16 as a byte|s/            MSG_WriteShort\(msg, temp_index\);/            MSG_WriteByte(msg, temp_index);/'
	'KILL|the model from the state, not the class|s/MSG_WriteByte\(msg, temp_index\);/MSG_WriteByte(msg, to.modelindex);/'
	'KILL|frame written as colormap|s/MSG_WriteByte\(msg, to.frame\);/MSG_WriteByte(msg, to.colormap);/'
	'KILL|skin before colormap|s/(    if bits & h.u_colormap != 0 \{\n.*?\n    \}\n)(    if bits & h.u_skin != 0 \{\n.*?\n    \}\n)/$2$1/s'
	'KILL|effects as a short|s/MSG_WriteLong\(msg, to.effects\)/MSG_WriteShort(msg, to.effects)/'
	'KILL|origin1 as an angle|s/MSG_WriteCoord\(msg, to.origin\[0\]\)/MSG_WriteAngle(msg, to.origin[0])/'
	'KILL|angle2 before origin2|s/(    if bits & h.u_origin2 != 0 \{\n.*?\n    \}\n)(    if bits & h.u_angle2 != 0 \{\n.*?\n    \}\n)/$2$1/s'
	'KILL|angle3 written from angle2|s/MSG_WriteAngle\(msg, to.angles\[2\]\)/MSG_WriteAngle(msg, to.angles[1])/'
	'KILL|abslight before scale|s/(    if bits & h.u_scale != 0 \{\n.*?\n    \}\n)(    if bits & h.u_abslight != 0 \{\n.*?\n    \}\n)/$2$1/s'
	'KILL|alpha after the sound|s/(    \/\/ Between U_ABSLIGHT.*?\n    if bits & h.u_alpha != 0 \{\n.*?\n    \}\n)(    if bits & h.u_sound != 0 \{\n.*?\n    \}\n)/$2$1/s'
	'KILL|alpha off by one|s/MSG_WriteByte\(msg, to.alpha as c_int\)/MSG_WriteByte(msg, to.alpha as c_int + 1)/'
	'KILL|sound as a byte|s/MSG_WriteShort\(msg, to.wpn_sound\)/MSG_WriteByte(msg, to.wpn_sound)/'
	# SV_EmitPacketEntities
	'KILL|negative delta sequences ignored|s/if delta_sequence != -1 \{/if delta_sequence >= 0 {/'
	'KILL|frame picked by 5 bits|s/\(delta_sequence & h.update_mask\)/(delta_sequence \& 31)/'
	'KILL|the old count from the new frame|s/oldmax = \(\*from\).num_entities;/oldmax = (*to).num_entities;/'
	'KILL|the delta header svc_packetentities|s/MSG_WriteByte\(msg, h.msg_deltapacketentities\);/MSG_WriteByte(msg, h.msg_packetentities);/'
	'KILL|the delta sequence not written|s/\n        MSG_WriteByte\(msg, delta_sequence\);\n/\n/'
	'KILL|the full header svc_deltapacketentities|s/MSG_WriteByte\(msg, h.msg_packetentities\);/MSG_WriteByte(msg, h.msg_deltapacketentities);/'
	'KILL|a delta from the baseline|s/write_delta\(entity_at\(from, oldindex\), entity_at\(to, newindex\), msg, false/write_delta(ent.add(h.edict_baseline).cast::<EntityStateHw>(), entity_at(to, newindex), msg, false/'
	'KILL|a delta forced|s/entity_at\(to, newindex\), msg, false, ent, client\)/entity_at(to, newindex), msg, true, ent, client)/'
	'KILL|a new entity not forced|s/                msg,\n                true,/                msg,\n                false,/'
	'KILL|a removal without U_REMOVE|s/MSG_WriteShort\(msg, oldnum \| h.u_remove\)/MSG_WriteShort(msg, oldnum)/'
	'KILL|no end of packetentities|s/\n    MSG_WriteShort\(msg, 0\); \/\/ end of packetentities\n/\n/'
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
		bash "$here/run_g2_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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

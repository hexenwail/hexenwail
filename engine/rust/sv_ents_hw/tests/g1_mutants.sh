#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Run all G1 mutants, or supply their 1-based numbers as arguments.
# Each is applied to a private copy; the comment control must survive.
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

# kind|name|perl -0 substitution. PACKED: selects the shared codec in lib.rs.
# KILL and WALK (shared traversal) must mismatch,
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/the inclusive OR/the bitwise OR/'
	# the fat PVS walk
	'WALK|a node with contents 0 is a leaf|s/if contents < 0 \{/if contents <= 0 {/'
	'WALK|solid leaves read too|s/if contents != CONTENTS_SOLID \{/if true {/'
	'WALK|only solid leaves read|s/if contents != CONTENTS_SOLID \{/if contents == CONTENTS_SOLID {/'
	'WALK|PVS asked of another model|s/Mod_LeafPVS\(node, world\)/Mod_LeafPVS(node, core::ptr::null_mut())/'
	'WALK|first row mixed with stale bits|s/if !filled \{/if false {/'
	'WALK|last byte not ORed|s/zip\(row\)/zip(\&row[..row.len() - 1])/'
	'WALK|PVS copied, not ORed|s/\Q*dst |= *src;\E/*dst = *src;/'
	'WALK|8 units in front goes one way|s/if d > 8.0 \{/if d >= 8.0 {/'
	'WALK|8 units behind goes one way|s/\} else if d < -8.0 \{/} else if d <= -8.0 {/'
	'WALK|a 16-unit window|s/if d > 8.0 \{/if d > 16.0 {/'
	'WALK|front goes back|s~\Qnode = unsafe { *children };\E~node = unsafe { *children.add(1) };~'
	'WALK|back goes front|s~\Qnode = unsafe { *children.add(1) };\E~node = unsafe { *children };~'
	'WALK|straddling goes back only|s~\Qfilled = unsafe { walk(org, world, *children, fat, filled) };\E~~'
	'WALK|plane z ignored|s~\Q[x, y, z], dist\E~[x, y, 0.0], dist~'
	'VECTOR|distance added|s~\Qdot(point, normal) - dist\E~dot(point, normal) + dist~'
	'VECTOR|dot product grouped right|s~\Qa[0] * b[0] + a[1] * b[1] + a[2] * b[2]\E~a[0] * b[0] + (a[1] * b[1] + a[2] * b[2])~'
	# SV_FatPVS
	'WALK|fatbytes rounds to 8 leafs|s/wrapping_add\(31\) >> 3/wrapping_add(7) >> 3/'
	'WALK|fatbytes in 16-bit units|s/wrapping_add\(31\) >> 3/wrapping_add(31) >> 4/'
	'WALK|one byte short cleared|s~\Q(&mut *fat).fill(0)\E~(\&mut *fat)[1..].fill(0)~'
	'WALK|first row flag lost on return|s/return true;/return false;/'
	'WALK|the guard one byte loose|s/if n as usize > CAPACITY \{/if n as usize > CAPACITY + 1 {/'
	'WALK|the guard one byte tight|s/if n as usize > CAPACITY \{/if n as usize >= CAPACITY {/'
	'WALK|the guard message|s/fat PVS bytes, more than/fat PVS bytes, over/'
	# the lists
	'KILL|raven2s not cleared|s~\QNUMRAVEN2S = 0;\E~~'
	'KILL|missiles not cleared|s~\Qunsafe { NUMMISSILES = 0 };\E~~'
	'EQUIVALENT|list full at >= 32|s/if \*count == list\.len\(\) as c_int \{/if *count >= list.len() as c_int {/'
	'KILL|list full at 31|s/if \*count == list\.len\(\) as c_int \{/if *count == list.len() as c_int - 1 {/'
	'KILL|ravens tested before missiles|s/(        if modelindex == missile as f32 \{\n[^\n]*\n        \}\n)(        if modelindex == raven as f32 \{\n[^\n]*\n        \}\n)/$2$1/'
	'KILL|model index compared as an int|s~\Qif modelindex == missile as f32\E~if super::cvt_c(modelindex) == missile~'
	'KILL|raven2 not taken|s/return Some\(PackedModel::Raven2\);/return None;/'
	'KILL|raven2s filed as ravens|s~\Q(&raw mut RAVEN2S, &raw mut NUMRAVEN2S)\E~(\&raw mut RAVENS, \&raw mut NUMRAVENS)~'
	# the packing
	'PACKED:KILL|origin offset 4095|s~\Qcvt_c(v + BIAS as f32)\E~cvt_c(v + 4095.0)~'
	'PACKED:KILL|z at full resolution|s~\Qcvt_c(v + BIAS as f32) >> UNIT_SHIFT);\E~$&\n                let z = cvt_c(origin[2] + BIAS as f32);~'
	'PACKED:KILL|y nibble shifted 3|s~\Q(y << NIBBLE)\E~(y << 3)~'
	'PACKED:KILL|x high bits shifted 7|s~\Q((x >> 8) | (y << NIBBLE))\E~((x >> 7) | (y << NIBBLE))~'
	'PACKED:KILL|y high byte shifted 3|s~\Q(y >> NIBBLE) as u8\E~(y >> 3) as u8~'
	'PACKED:KILL|top nibble shifted 3|s~\Q(top << NIBBLE)\E~(top << 3)~'
	# the missiles
	'KILL|missile count one short|s/MSG_WriteByte\(msg, n\);/MSG_WriteByte(msg, n - 1);/'
	'KILL|missiles under svc_nails|s/MSG_WriteByte\(msg, HW_SVC_PACKMISSILE\);/MSG_WriteByte(msg, HW_SVC_NAILS);/'
	'KILL|ice mace test in float|s/\(\(scale as f64\) - 0.1\).abs\(\) < 0.05/(scale - 0.1f32).abs() < 0.05f32/'
	'KILL|ice mace test without fabs|s/\(\(scale as f64\) - 0.1\).abs\(\) < 0.05/((scale as f64) - 0.1) < 0.05/'
	'EQUIVALENT|ice mace window closed|s/\(\(scale as f64\) - 0.1\).abs\(\) < 0.05/((scale as f64) - 0.1).abs() <= 0.05/'
	'KILL|types swapped|s/            MISSILE_ICE_MACE\n/            MISSILE_MAGIC\n/'
	# the ravens
	'KILL|ravens skipped when only raven2s|s/if nr == 0 && nr2 == 0 \{/if nr == 0 {/'
	'KILL|raven count not written|s~\Qunsafe { MSG_WriteByte(msg, n) };\E~if !first { unsafe { MSG_WriteByte(msg, n) }; }~'
	'KILL|raven2 count not written|s~\Qunsafe { MSG_WriteByte(msg, n) };\E~if first { unsafe { MSG_WriteByte(msg, n) }; }~'
	'PACKED:KILL|raven pitch from the yaw|s~\QPITCH_STEPS as f32 * angles[0]\E~PITCH_STEPS as f32 * angles[if frame.is_some() { 1 } else { 0 }]~'
	'PACKED:KILL|raven pitch as the engine flags read it|s~\QPITCH_STEPS as f32 * angles[0] / 360.0\E~if frame.is_some() { angles[0] * (PITCH_STEPS as f32 / 360.0) } else { $& }~'
	'PACKED:EQUIVALENT|raven frame 4 bits|s~\Qcvt_c(frame) & 7\E~cvt_c(frame) \& 15~'
	'PACKED:KILL|raven frame 2 bits|s~\Qcvt_c(frame) & 7\E~cvt_c(frame) \& 3~'
	'PACKED:KILL|raven yaw 16 steps|s~\Qsteps as f32 * angles[1]\E~(if frame.is_some() { 16.0 } else { steps as f32 }) * angles[1]~'
	'PACKED:KILL|raven frame shifted 4|s~\Q(frame << FRAME_SHIFT)\E~(frame << 4)~'
	'PACKED:KILL|raven2 pitch 3 bits|s~\Qangles[0] / 360.0) & (PITCH_STEPS - 1)\E~angles[0] / 360.0) \& if frame.is_some() { 15 } else { 7 }~'
	'PACKED:KILL|raven2 yaw 255 steps|s~\Qsteps as f32 * angles[1]\E~(if frame.is_some() { steps as f32 } else { 255.0 }) * angles[1]~'
	'KILL|ravens before missiles|s/emit_missile_update\(msg\)(.*?)emit_raven_update\(msg\)/emit_raven_update(msg)$1emit_missile_update(msg)/s'
	'PACKED:KILL|mask X spill into Y|s~\Q((x >> 8) | (y << NIBBLE))\E~(((x >> 8) \& 15) | (y << NIBBLE))~'
	'PACKED:KILL|mask Z spill into kind or pitch|s~\Q((z >> 8) | (top << NIBBLE))\E~(((z >> 8) \& 15) | (top << NIBBLE))~'
)

# shellcheck source=engine/rust/sv_ents_hw/tests/mutants.sh
source "$(dirname "${BASH_SOURCE[0]}")/mutants.sh"
mutate g1 "$@"

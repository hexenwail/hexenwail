#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Run all G2 mutants, or supply their 1-based numbers as arguments.
# Each is applied to a private copy; the comment control must survive.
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

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH) or
# CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\/\/ send an update/\/\/ send the update/'
	# SV_ResolveAlphaField
	'KILL|the offset not reset|s~\Qunsafe { sv_alpha_field_ofs = -1 };\E~~'
	'KILL|the first def skipped|s~\Qlet mut i: c_int = 0;\E~let mut i: c_int = 1;~'
	'KILL|one def too many|s~\Qwhile i < n {\E~while i <= n {~'
	'KILL|a prefix of the name matches|s/b"alpha\\0"\)/b"alpha")/'
	'KILL|the name misspelt|s/b"alpha\\0"\)/b"alph\\0")/'
	'KILL|the last alpha wins|s/(sv_alpha_field_ofs = \*d.add\(h.ddef_ofs\).cast::<c_int>\(\) \};)\n            return;/$1/'
	'KILL|the name read as the offset|s/\*d.add\(h.ddef_ofs\)/*d.add(h.ddef_s_name)/'
	# the class-dependent model name
	'APPEARANCE|a 62-character copy|s/while len < new_name.len\(\) - 1/while len < new_name.len() - 2/'
	'APPEARANCE|the fourth character from the end|s/new_name\[len - 5\] = /new_name[len - 4] = /'
	'KILL|class out of range reads 2|s/                b.1.\n/                b\x272\x27\n/'
	'KILL|class 0 in range|s/if pc <= 0 \|\| pc > PLAYER_MODELS as c_int/if pc < 0 || pc > PLAYER_MODELS as c_int/'
	'KILL|the last class out of range|s/if pc <= 0 \|\| pc > PLAYER_MODELS as c_int/if pc <= 0 || pc >= PLAYER_MODELS as c_int/'
	'KILL|the digit one too high|s/\(pc \+ 48\) as u8/(pc + 49) as u8/'
	'APPEARANCE|five-character names not rewritten|s/if len >= 5 \{/if len > 5 {/'
	'KILL|a null model rewritten|s/ != 0 && model != 0 \{/ != 0 {/'
	'KILL|the flag test inverted|s/& FL_CLASS_DEPENDENT\) != 0 && model/\& FL_CLASS_DEPENDENT) == 0 \&\& model/'
	# SV_WriteDelta: the bits
	'POSE|origin window 0.2|s/\(miss as f64\) < -0.1 \|\| \(miss as f64\) > 0.1/(miss as f64) < -0.2 || (miss as f64) > 0.2/'
	'POSE|origin window in float|s/\(miss as f64\) < -0.1 \|\| \(miss as f64\) > 0.1/miss < -0.1f32 || miss > 0.1f32/'
	'POSE|every origin is origin1|s/bits \|= pos;/bits |= hw::U_ORIGIN1;/'
	'POSE|angle1 sets angle2|s/bits \|= rot;/bits |= if i == 0 { hw::U_ANGLE2 } else { rot };/'
	'POSE|angle3 compares angle2|s/if angles\[i\] != old_angles\[i\]/if angles[i.min(1)] != old_angles[i]/'
	'KILL|colormap never sent|s/if to.colormap != from.colormap \{/if false {/'
	'KILL|skin sets colormap|s/bits \|= U_SKIN;\n/bits |= U_COLORMAP;\n/'
	'KILL|model16 from 255|s/if temp_index > 255 \{/if temp_index >= 255 {/'
	'KILL|the class index not compared|s/if temp_index != from.modelindex/if to.modelindex != from.modelindex/'
	'KILL|scale never sent|s/if to.scale != from.scale \{/if false {/'
	'KILL|abslight compares scale|s/if to.abslight != from.abslight/if to.abslight != from.scale/'
	'KILL|alpha gate above 100|s/>= PROTOCOL_VERSION_HEXENWAIL_1/> PROTOCOL_VERSION_HEXENWAIL_1/'
	'KILL|alpha ungated|s~\Qprotocol >= PROTOCOL_VERSION_HEXENWAIL_1 && \E~~'
	'KILL|negative sounds dropped|s/if to.wpn_sound != 0 \{/if to.wpn_sound > 0 {/'
	'KILL|morebits2 misses U_MODEL|s/if bits & 0xff0000 != 0 \{/if bits \& 0xfe0000 != 0 {/'
	'KILL|morebits misses morebits2|s/if bits & ENTITY_MASK != 0 \{/if bits \& 127 != 0 {/'
	'KILL|morebits2 tested after morebits|s/(        if bits & 0xff0000 != 0 \{\n.*?\n        \}\n)(        if bits & ENTITY_MASK != 0 \{\n.*?\n        \}\n)/$2$1/s'
	# SV_WriteDelta: the checks
	'KILL|negative numbers unset|s~\Qif number == 0 {\E~if number <= 0 {~'
	'KILL|512 allowed|s~\Qif number > ENTITY_MASK {\E~if number > 512 {~'
	'KILL|the >= 512 message|s/c"Entity number >= 512"/c"Entity number > 511"/'
	'KILL|unchanged entities written|s/if bits == 0 && !force \{/if bits == 0 \&\& false {/'
	'KILL|forced entities skipped|s/if bits == 0 && !force \{/if bits == 0 {/'
	'KILL|U_REMOVE never fatal|s/if i & U_REMOVE != 0 \{/if false {/'
	'KILL|U_REMOVE through SV_Error|s/Sys_Error\(c"U_REMOVE"/SV_Error(c"U_REMOVE"/'
	# SV_WriteDelta: the writes
	'KILL|origin1 dropped from the header|s~\Qnumber | (bits & !ENTITY_MASK)\E~number | (bits \& !1023)~'
	'KILL|the header short 15 bits|s/MSG_WriteShort\(msg, i & 0xffff\)/MSG_WriteShort(msg, i \& 0x7fff)/'
	'KILL|morebits byte 7 bits|s/MSG_WriteByte\(msg, bits & 255\)/MSG_WriteByte(msg, bits \& 127)/'
	'KILL|morebits2 byte from bit 15|s/MSG_WriteByte\(msg, \(bits >> 16\) & 0xff\)/MSG_WriteByte(msg, (bits >> 15) \& 0xff)/'
	'KILL|model16 as a byte|s/            MSG_WriteShort\(msg, temp_index\);/            MSG_WriteByte(msg, temp_index);/'
	'KILL|the model from the state, not the class|s~\QMSG_WriteByte(msg, temp_index);\E~MSG_WriteByte(msg, (*to).modelindex);~'
	'KILL|frame written as colormap|s~\QMSG_WriteByte(msg, (*to).frame);\E~MSG_WriteByte(msg, (*to).colormap);~'
	'KILL|skin before colormap|s/(        if bits & U_COLORMAP != 0 \{\n.*?\n        \}\n)(        if bits & U_SKIN != 0 \{\n.*?\n        \}\n)/$2$1/s'
	'KILL|effects as a short|s~\QMSG_WriteLong(msg, (*to).effects)\E~MSG_WriteShort(msg, (*to).effects)~'
	'KILL|origin1 as an angle|s~\QMSG_WriteCoord(msg, (*to).origin[i])\E~if i == 0 { MSG_WriteAngle(msg, (*to).origin[i]) } else { MSG_WriteCoord(msg, (*to).origin[i]) }~'
	'POSE|angle before origin|s/( +if bits & pos != 0 \{ field\(PoseField::Origin\(i\)\); \}\n)( +if bits & rot != 0 \{ field\(PoseField::Angle\(i\)\); \}\n)/$2$1/'
	'KILL|angle3 written from angle2|s~\QMSG_WriteAngle(msg, (*to).angles[i])\E~MSG_WriteAngle(msg, (*to).angles[i.min(1)])~'
	'KILL|abslight before scale|s/(        if bits & U_SCALE != 0 \{\n.*?\n        \}\n)(        if bits & U_ABSLIGHT != 0 \{\n.*?\n        \}\n)/$2$1/s'
	'KILL|alpha after the sound|s/(        \/\/ Between U_ABSLIGHT.*?\n        if bits & U_ALPHA != 0 \{\n.*?\n        \}\n)(        if bits & U_SOUND != 0 \{\n.*?\n        \}\n)/$2$1/s'
	'KILL|alpha off by one|s~\QMSG_WriteByte(msg, (*to).alpha as c_int)\E~MSG_WriteByte(msg, (*to).alpha as c_int + 1)~'
	'KILL|sound as a byte|s~\QMSG_WriteShort(msg, (*to).wpn_sound)\E~MSG_WriteByte(msg, (*to).wpn_sound)~'
	# SV_EmitPacketEntities
	'KILL|negative delta sequences ignored|s/if delta_sequence != -1 \{/if delta_sequence >= 0 {/'
	'KILL|frame picked by 5 bits|s/hw_frame_offset\(delta_sequence,/hw_frame_offset(delta_sequence \& 31,/'
	'KILL|the old count from the new frame|s/oldmax = \(\*from\).num_entities;/oldmax = (*to).num_entities;/'
	'KILL|the delta header svc_packetentities|s/MSG_WriteByte\(msg, HW_SVC_DELTAPACKETENTITIES\);/MSG_WriteByte(msg, HW_SVC_PACKETENTITIES);/'
	'KILL|the delta sequence not written|s~\QMSG_WriteByte(msg, delta_sequence);\E~~'
	'KILL|the full header svc_deltapacketentities|s~\QMSG_WriteByte(msg, HW_SVC_PACKETENTITIES)\E~MSG_WriteByte(msg, HW_SVC_DELTAPACKETENTITIES)~'
	'KILL|a delta from the baseline|s/write_delta\(entity_at\(from, oldindex\), entity_at\(to, newindex\), msg, false/write_delta(ent.add(h.edict_baseline).cast::<EntityStateHw>(), entity_at(to, newindex), msg, false/'
	'KILL|a delta forced|s/entity_at\(to, newindex\), msg, false, ent, client\)/entity_at(to, newindex), msg, true, ent, client)/'
	'KILL|a new entity not forced|s/                    msg,\n                    true,/                    msg,\n                    false,/'
	'KILL|a removal without U_REMOVE|s/MSG_WriteShort\(msg, oldnum \| U_REMOVE\)/MSG_WriteShort(msg, oldnum)/'
	'KILL|no end of packetentities|s~\Qunsafe { MSG_WriteShort(msg, 0) }; // end of packetentities\E~~'
)

# shellcheck source=engine/rust/sv_ents_hw/tests/mutants.sh
source "$(dirname "${BASH_SOURCE[0]}")/mutants.sh"
mutate g2 "$@"

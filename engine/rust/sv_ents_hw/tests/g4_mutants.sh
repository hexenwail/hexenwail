#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Run all G4 mutants, or supply their 1-based numbers as arguments.
# Each is applied to a private copy; the comment control must survive.
#
# Not listed, because they are equivalent by construction rather than
# untested (each is the mutation one would try first):
#   * Reading cl->spectator before the EF_NODRAW test rather than in its
#     else-if: a plain load, no side effect, and the value is the same.
#   * The six sv_playermodel comparisons as an iterator's all() rather than
#     an && chain: both stop at the first match and neither has a side effect.
#   * siege() evaluated twice per client rather than once: dmMode.integer and
#     sv_globals.defLosses do not change during the call.
#   * The entity loop's body as a function with early returns rather than
#     continue: the edict number and pointer advance after it either way.
#   * A wrong NEXT_EDICT stride (sizeof (edict_t) without the progs fields,
#     or rounded): it reads misaligned edicts, whose garbage leaf counts and
#     string indices crash the harness (SIGSEGV) before any comparison, which
#     catches it but not as a MISMATCH.  Listed instead: EDICT_NUM per step,
#     the same edicts with extra calls.
set -euo pipefail

# kind|name|perl -0 substitution. Only CONTROL survives.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\/\/ ZOID visibility tracking/\/\/ visibility tracking, after ZOID/'
	# the players: who is seen
	'KILL|unspawned clients sent|s/!= CS_SPAWNED \{/== CS_SPAWNED {/'
	'KILL|spec_track ignored|s/ && !\(spec_track != 0 && spec_track\.wrapping_sub\(1\) == j\)//'
	'KILL|spec_track off by one|s/spec_track\.wrapping_sub\(1\) == j/spec_track == j/'
	'KILL|EF_NODRAW players treated as drawn|s~\Qif cvt_c(unsafe { vf(ent, h.v_effects) }) & EF_NODRAW != 0 {\E~if false {~'
	'KILL|any class sees EF_NODRAW in siege|s/vf\(clent, h\.v_playerclass\) == CLASS_DWARF as f32/true/'
	'KILL|the seen player.s class, not the viewer.s|s/vf\(clent, h\.v_playerclass\)/vf(ent, h.v_playerclass)/'
	'KILL|siege without the progs test|s/\Qcrate::hw_score::siege(hf().def_losses)\E/crate::cvar::hw_game::dmMode.integer == crate::hw_score::DM_SIEGE/'
	'KILL|spectators tested against the PVS|s/\} else if spectator \{\n                invis_level = 2; \/\/ no vis or weaponsound\n//'
	'KILL|PVS test inverted for players|s~\Q} else if !unsafe { touches_pvs(ent, pvs) } {\E~} else if unsafe { touches_pvs(ent, pvs) } {~'
	'KILL|weapon sound for the unseen too|s/if invis_level == 1 \{/if invis_level >= 1 {/'
	'KILL|weapon sound as a byte|s~\QMSG_WriteShort(msg, cvt_c(wpn_sound));\E~MSG_WriteByte(msg, cvt_c(wpn_sound));~'
	'KILL|heard players also sent|s/if invis_level > 0 \{\n            continue;/if invis_level > 1 {\n            continue;/'
	# the players: pflags
	'KILL|sv_playermodel[5] not compared|s/pm\.iter\(\)\.all\(/pm[..5].iter().all(/'
	'KILL|sv_playermodel[5] assumed 0|s/pm\.iter\(\)\.all\(\|&m\| modelindex != m as f32\)/pm[..5].iter().all(|\&m| modelindex != m as f32) \&\& modelindex != 0.0/'
	'KILL|playermodel reset per client|s~\Qlet mut pflags = PF_MSEC | PF_COMMAND;\E~let mut pflags = PF_MSEC | PF_COMMAND; *playermodel = false;~'
	'PLAYER|one velocity bit for all axes|s~\Qif velocity[i] != 0.0 { flags |= bit; }\E~if velocity[i] != 0.0 { flags |= PF_VELOCITY1; }~'
	'KILL|effects through a 32-bit int|s~\Qcvt_c_long(vf(ent, h.v_effects))\E~cvt_c(vf(ent, h.v_effects)) as core::ffi::c_long~'
	'PLAYER|PF_EFFECTS2 on seven bits|s~\Qif effect_byte(effects, shift) != 0\E~if effect_byte(effects, shift) \& (if shift == 8 { 127 } else { 255 }) != 0~'
	'KILL|siege skin 2 suppressed|s~\Qsiege && *playermodel && skin == 1.0\E~siege \&\& *playermodel \&\& skin == 2.0~'
	'KILL|siege skin without the player model|s~\Qsiege && *playermodel && skin == 1.0\E~siege \&\& skin == 1.0~'
	'KILL|PF_DEAD at below 0|s/if health <= 0\.0 \{\n            pflags \|= PF_DEAD;/if health < 0.0 {\n            pflags |= PF_DEAD;/'
	'KILL|PF_CROUCH inverted|s~\Qif hull == HULL_CROUCH as f32\E~if hull != HULL_CROUCH as f32~'
	'KILL|spectators lose PF_VELOCITY3|s/pflags = velocity_bits;/pflags = velocity_bits \& !PF_VELOCITY3;/'
	'KILL|self keeps PF_MSEC|s/pflags &= !\(PF_MSEC \| PF_COMMAND\);/pflags \&= !PF_COMMAND;/'
	'KILL|the self test inverted|s~\Q} else if personal {\E~} else if !personal {~'
	'KILL|PF_SCALE at scale 1|s/if scale != 0\.0 && scale as f64 != 1\.0 \{/if scale != 0.0 {/'
	# the players: the record
	'KILL|pflags before the player number|s/(MSG_WriteByte\(msg, HW_SVC_PLAYERINFO\);\n)(            MSG_WriteByte\(msg, j\);\n)(            MSG_WriteShort\(msg, pflags\);\n)/$1$3$2/'
	'KILL|the frame as a short|s/MSG_WriteByte\(msg, cvt_c\(vf\(ent, h\.v_frame\)\)\);/MSG_WriteShort(msg, cvt_c(vf(ent, h.v_frame)));/'
	'KILL|msec clamped at 256|s/if msec > 255 \{\n                msec = 255;/if msec > 256 {\n                msec = 256;/'
	'KILL|msec in float|s~\Qcvt_c_f64(1000.0 * (unsafe { World_SvTime() } - localtime))\E~cvt_c((1000.0 * (unsafe { World_SvTime() } - localtime)) as f32)~'
	'KILL|the corpse keeps its yaw|s~\Qcmd.angles[1] = yaw;\E~~'
	'KILL|the corpse loses its roll too|s~\Qcmd.angles[0] = 0.0;\E~cmd.angles[0] = 0.0; cmd.angles[2] = 0.0;~'
	'KILL|buttons sent|s~\Qcmd.buttons = 0; // never send buttons\E~~'
	'KILL|the long usercmd|s~\QMSG_WriteUsercmd(msg, &cmd, 0)\E~MSG_WriteUsercmd(msg, \&cmd, 1)~'
	'KILL|velocity as a coord|s~\QMSG_WriteShort(msg, cvt_c(vf3(ent, h.v_velocity, i)))\E~MSG_WriteCoord(msg, vf3(ent, h.v_velocity, i))~'
	'KILL|modelindex as a byte|s/MSG_WriteShort\(msg, cvt_c\(modelindex\)\);/MSG_WriteByte(msg, cvt_c(modelindex));/'
	'KILL|effects2 unshifted|s~\Qplayerinfo::effect_byte(effects, shift)\E~(effects \& (0xff << shift)) as c_int~'
	'KILL|player abslight by 255|s~\Qpercent_byte(abslight)\E~light_byte(abslight)~'
	'KILL|player scale in float|s~\Qpercent_byte(scale)\E~cvt_c(scale * 100.0) \& 255~'
	'KILL|sound before abslight|s/(            if pflags & PF_ABSLIGHT != 0 \{\n.*?\n            \}\n)(            if pflags & PF_SOUND != 0 \{\n.*?\n            \}\n)/$2$1/s'
	# the entity frame
	'KILL|the frame of the delta sequence|s/\Qlet sequence = crate::int_at(client, h.client_incoming_sequence)\E/let sequence = crate::int_at(client, h.client_delta_sequence)/'
	'PVS|the eye without view_ofs|s/\Q + *view_ofs.add(i)\E//'
	'KILL|players after the entities|s/(    unsafe \{ write_players_to_client\(client, clent, pvs, msg\) \};\n)(.*?    unsafe \{ SV_EmitPacketEntities\(client, pack, msg\) \};\n)/$2$1/s'
	'KILL|num_entities not reset|s~\Qunsafe { (*pack).num_entities = 0 };\E~~'
	'KILL|packed lists not cleared|s~\Qunsafe { SV_ClearPackedEntities() };\E~~'
	'KILL|the loop from MAX_CLIENTS|s/let mut e = HW_MAX_CLIENTS as c_int \+ 1;/let mut e = HW_MAX_CLIENTS as c_int;/'
	'KILL|EDICT_NUM only when the loop runs|s~\Qlet mut ent = unsafe { EDICT_NUM(e) };\E~let mut ent = unsafe { if e < *h.num_edicts { EDICT_NUM(e) } else { core::ptr::null_mut() } };~'
	'KILL|EDICT_NUM per step, not NEXT_EDICT|s~\Qent = ent.wrapping_offset(edict_size);\E~ent = unsafe { EDICT_NUM(e) };~'
	'PVS|modelindex 0 kept|s/\Qmodelindex != 0.0 && \E//'
	'PVS|empty model names kept|s~\Q && unsafe { *PR_GetString(model()) != 0 }\E~~'
	'KILL|EF_NODRAW entities kept|s/if cvt_c\(unsafe \{ vf\(ent, h\.v_effects\) \}\) & EF_NODRAW != 0 \{\n        return;/if false {\n        return;/'
	'KILL|entities outside the PVS kept|s/if !unsafe \{ touches_pvs\(ent, pvs\) \} \{\n        return; \/\/ not visible/if false {\n        return; \/\/ not visible/'
	'KILL|packed models also in the frame|s~\Qreturn; // added to the special update list\E~if n == MAX_PACKET_ENTITIES as c_int { return; }~'
	'KILL|the frame full at 63|s/if n == MAX_PACKET_ENTITIES as c_int && packed/if n == MAX_PACKET_ENTITIES as c_int - 1 \&\& packed/'
	'KILL|state.number one up|s/state\.number = e;/state.number = e + 1;/'
	'KILL|state.flags not cleared|s/\n    state\.flags = 0;\n/\n/'
	'KILL|origin from angles|s/state\.origin\[i\] = vf3\(ent, w\.v_origin, i\);/state.origin[i] = vf3(ent, w.v_angles, i);/'
	'KILL|colormap from skin|s/state\.colormap = cvt_c\(vf\(ent, h\.v_colormap\)\);/state.colormap = cvt_c(vf(ent, h.v_skin));/'
	'KILL|entity scale in float|s~\Qpercent_byte(vf(ent, h.v_scale))\E~cvt_c(vf(ent, h.v_scale) * 100.0) \& 255~'
	'KILL|entity abslight by 100|s~\Qlight_byte(vf(ent, h.v_abslight))\E~percent_byte(vf(ent, h.v_abslight))~'
	'KILL|alpha field 0 ignored|s/state\.alpha = if ofs >= 0 \{/state.alpha = if ofs > 0 {/'
	'KILL|alpha offset in bytes|s/wrapping_offset\(ofs\.wrapping_mul\(4\) as isize\)/wrapping_offset(ofs as isize)/'
	'APPEARANCE|alpha rounded down|s~\Qcvt_c_f64(c as f64 + 0.5)\E~cvt_c_f64(c as f64)~'
	'APPEARANCE|alpha clamped at 254|s~\Q.clamp(1.0, 255.0)\E~.clamp(1.0, 254.0)~'
	'APPEARANCE|alpha -0.0 encoded|s~\Qif a == 0.0 {\E~if a.to_bits() == 0 {~'
	'KILL|entity sound cleared|s~\Qstate.wpn_sound = cvt_c(unsafe { vf(ent, h.v_wpn_sound) });\E~state.wpn_sound = 0;~'
	'KILL|packed before the packet entities|s/(    unsafe \{ SV_EmitPacketEntities\(client, pack, msg\) \};\n)(.*?)(    unsafe \{ SV_EmitPackedEntities\(msg\) \};\n)/$3$2$1/s'
	# the PVS test
	'PVS_BIT|leaf bits high first|s/\Qread(bit >> 3) & (1 << (bit & 7))\E/read(bit >> 3) \& (0x80 >> (bit \& 7))/'
	'PVS|a negative leaf count invisible|s/        i != n\n    \}/        i < n\n    }/'
	'KILL|edict count cached across model lookups|s~\Qwhile e < unsafe { *h.num_edicts } {\E~let end = unsafe { *h.num_edicts }; while e < end {~'
)

# shellcheck source=engine/rust/sv_ents_hw/tests/mutants.sh
source "$(dirname "${BASH_SOURCE[0]}")/mutants.sh"
mutate g4 "$@"

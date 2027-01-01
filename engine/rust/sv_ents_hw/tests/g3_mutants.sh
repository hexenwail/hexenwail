#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Run all G3 mutants, or supply their 1-based numbers as arguments.
# Each is applied to a private copy; the comment control must survive.
#
# Not listed, because they are equivalent by construction rather than
# untested (each is the mutation one would try first):
#   * core::ptr::copy (memmove) as copy_nonoverlapping (memcpy) for the
#     old_v refresh: old_v is a client_t member and v an edict's, so the two
#     never overlap and both copy the same bytes.
#   * The test byte's `sc as u32 >> 8k' as the i32 shift `sc >> 8k': the
#     arithmetic shift only fills the bits above 8k + 7 that `& 0xff' then
#     drops, so the two agree on every int.
#   * Reordering the diff checks: none has a side effect (World_SvTime reads
#     sv.time), so the bits come out the same in any order.  The order of
#     the writes is what the wire sees, and its mutants are listed.
set -euo pipefail

# kind|name|perl -0 substitution. INVENTORY targets the shared wire runs.
# DIFF/PUT use bit|replacement body to override a single visitor arm.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/the C.s `end:., reached with or without a message/the end label, reached either way/'
	# send_all_v
	'KILL|send_all_v not cleared|s~\Qunsafe { *send_all_v = 0 };\E~~'
	'KILL|send_all_v sets sc1 alone|s/sc1 = -1;\n        sc2 = -1;/sc1 = -1;\n        sc2 = 0;/'
	'KILL|send_all_v true only as 1|s~\Qif unsafe { *send_all_v } != 0\E~if unsafe { *send_all_v } == 1~'
	'KILL|send_all_v read as a byte|s/\.add\(h\.client_send_all_v\)\.cast::<c_int>\(\)/.add(h.client_send_all_v).cast::<u8>()/'
	'KILL|the diff starts with the health bit|s/        sc1 = 0;\n        sc2 = 0;\n/        sc1 = 1;\n        sc2 = 0;\n/'
	# the diff
	'DIFF|health compares level|sc1_health|diff!(sc1, sc1_health, v_level, f32);'
	'DIFF|health sets the level bit|sc1_health|diff!(sc1, sc1_level, v_health, f32);'
	'DIFF|dexterity never diffed|sc1_dexterity|'
	'DIFF|bluemana compared as an int|sc1_bluemana|diff!(sc1, sc1_bluemana, v_bluemana, i32);'
	'KILL|floats compared by their bits|s/\.add\(offset\)\.cast::<\$ty>\(\)/.add(offset).cast::<u32>()/g'
	'DIFF|cameramode compared as a float|sc1_cameramode|diff!(sc1, sc1_cameramode, v_cameramode, f32);'
	'DIFF|movetype never diffed|sc1_movetype|'
	'DIFF|rings_low compares rings_active|sc2_rings_low|diff!(sc2, sc2_rings_low, v_rings_active, f32);'
	'DIFF|puzzle1 compares puzzle2|sc2_puzzle1|diff!(sc2, sc2_puzzle1, v_puzzle_inv2, i32);'
	'DIFF|max_mana sets an sc1 bit|sc2_maxmana|diff!(sc1, sc2_maxmana, v_max_mana, f32);'
	'DIFF|flags compares max_mana|sc2_flags|diff!(sc2, sc2_flags, v_max_mana, f32);'
	'KILL|teleport_time at sv.time|s/as f64 > World_SvTime\(\)/as f64 >= World_SvTime()/'
	'KILL|teleport_time compared in float|s/\*v\.add\(h\.v_teleport_time\)\.cast::<f32>\(\) as f64 > World_SvTime\(\)/*v.add(h.v_teleport_time).cast::<f32>() > World_SvTime() as f32/'
	'KILL|teleport_time never sets its bit|s/            sc1 \|= h\.sc1_teleport_time;\n//'
	# the header
	'KILL|nothing sent for sc2 alone|s/if sc1 != 0 \|\| sc2 != 0 \{/if sc1 != 0 {/'
	'KILL|nothing sent for sc1 alone|s/if sc1 != 0 \|\| sc2 != 0 \{/if sc2 != 0 {/'
	'KILL|svc_update_inv off by one|s/MSG_WriteByte\(msg, HW_SVC_UPDATE_INV\)/MSG_WriteByte(msg, HW_SVC_UPDATE_INV + 1)/'
	'INVENTORY|the test byte from three bytes each|s/\.into_iter\(\)\.enumerate\(\)/.into_iter().take(3).enumerate()/'
	'INVENTORY|sc2 test bits from sc1|s/presence\(sc2\)/presence(sc1)/'
	'INVENTORY|sc2 test bits one low|s/presence\(sc2\) << 4/presence(sc2) << 3/'
	'INVENTORY|mask bytes of 7 bits|s/i32::from\(byte\)/i32::from(byte) \& 0x7f/'
	'INVENTORY|sc2 mask bytes before sc1|s/(    mask_bytes\(msg, sc1\);\n)(    mask_bytes\(msg, sc2\);\n)/$2$1/'
	# the fields
	'PUT|health as a byte|sc1_health|put!(sc1, sc1_health, v_health, f32, byte);'
	'PUT|level read saturating|sc1_level|if sc1 & h.sc1_level != 0 { unsafe { MSG_WriteByte(msg, *v.add(h.v_level).cast::<f32>() as c_int) }; }'
	'INVENTORY|intelligence before level|s/(        \$visit!\(sc1_level, [^\n]*\n)(        \$visit!\(sc1_intelligence, [^\n]*\n)/$2$1/'
	'PUT|experience as a short|sc1_experience|put!(sc1, sc1_experience, v_experience, f32, short);'
	'PUT|cnt_glyph written from cnt_haste|sc1_cnt_glyph|put!(sc1, sc1_cnt_glyph, cnt_haste, f32, byte);'
	'PUT|cameramode through a float|sc1_cameramode|put!(sc1, sc1_cameramode, v_cameramode, f32, byte);'
	'PUT|hasted as a byte|sc1_hasted|put!(sc1, sc1_hasted, v_hasted, f32, byte);'
	'INVENTORY|rings_active before inventory|s/(        \$visit!\(sc1_inventory, [^\n]*\n)(        \$visit!\(sc1_rings_active, [^\n]*\n)/$2$1/'
	'PUT|rings_active never written|sc1_rings_active|'
	'PUT|amulet tested in sc1|sc2_amulet|put!(sc1, sc2_amulet, v_armor_amulet, f32, byte);'
	'PUT|puzzle3 written from puzzle4|sc2_puzzle3|put!(sc2, sc2_puzzle3, v_puzzle_inv4, i32, puzzle);'
	'PUT|max_health as a byte|sc2_maxhealth|put!(sc2, sc2_maxhealth, v_max_health, f32, byte);'
	'PUT|flags as a long|sc2_flags|put!(sc2, sc2_flags, v_flags, f32, long);'
	# the refresh
	'KILL|old_v never refreshed|s~\Qunsafe { core::ptr::copy(v, old, h.entvars_size) };\E~~'
	'KILL|old_v refreshed short|s/core::ptr::copy\(v, old, h\.entvars_size\)/core::ptr::copy(v, old, h.entvars_size - 4)/'
	'KILL|old_v refreshed only with a message|s~\Qunsafe { core::ptr::copy(v, old, h.entvars_size) };\E~if sc1 != 0 || sc2 != 0 { unsafe { core::ptr::copy(v, old, h.entvars_size) }; }~'
)

# shellcheck source=engine/rust/sv_ents_hw/tests/mutants.sh
source "$(dirname "${BASH_SOURCE[0]}")/mutants.sh"
mutate g3 "$@"

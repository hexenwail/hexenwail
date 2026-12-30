#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# H4A: require a replay mismatch for every KILL, survival for
# equivalents and the comment control. Only a private copy is mutated.
#
#   bash engine/rust/sv_main_hw/tests/h4a_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h4a_mutants.sh 12 30      # mutants 12 and 30
#
# Run under nix develop .#rust-harness. HARNESS_CASES selects a prefix
# in batches of 250 (default 50000).
#
# EQUIVALENT, with proofs:
#   * "zombie test as else": SV_CheckTimeouts' zombie test made the else of
#     the timeout test.  When the timeout test is taken, the slot ends the
#     branch cs_free whatever the progs did during the drop, so the zombie
#     test that follows it in the C cannot pass; when it is not taken, the
#     else runs.  The two run the same calls and writes in every state.
#
# Killed by the whole-svs comparison alone (one case in 97): "the whole name
# cleared".  The per-call report prints the name as a string, which is
# empty either way; the 31 bytes after the C's name[0] = 0 stay, and only
# the comparison of all of svs sees them.
#
# Killed only through the progs stand-in (PR_ExecuteProgram's stub changing
# what the C reads after the call): "spectator read before the progs",
# "edict frags cleared before the progs", "zombietime read once",
# "timeout read per client".
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).  \Q...\E
# quotes the Rust.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q\/\/ become free in a few seconds\E/\/\/ becomes free soon/'
	# SV_DropClient: the disconnect
	'KILL|the disconnect not written|s/\Q    unsafe { MSG_WriteByte(drop.add(h.client_netchan_message).cast::<SizeBufC>(), h.msg_disconnect) };\E\n\Q\E//'
	'KILL|the disconnect to everyone|s/\QMSG_WriteByte(drop.add(h.client_netchan_message).cast::<SizeBufC>(), h.msg_disconnect)\E/MSG_WriteByte(SvMainHw_ReliableDatagram(), h.msg_disconnect)/'
	'KILL|the wrong svc|s/\Qcast::<SizeBufC>(), h.msg_disconnect)\E/cast::<SizeBufC>(), h.msg_disconnect + 1)/'
	# SV_DropClient: the progs
	'KILL|connected clients run the progs|s/\Qunsafe { int_at(drop, h.client_state) } == h.cs_spawned\E/unsafe { int_at(drop, h.client_state) } >= h.cs_connected/'
	'KILL|spectator 1 alone is a spectator|s/\Qunsafe { int_at(drop, h.client_spectator) } == 0\E/unsafe { int_at(drop, h.client_spectator) } != 1/'
	'KILL|SpectatorDisconnect not tested|s/\Q} else if unsafe { SvMainHw_SpectatorDisconnect() } != 0 {\E/} else {/'
	'KILL|ClientDisconnect for a spectator|s/\Qexecute(SvMainHw_SpectatorDisconnect(),\E/execute(SvMainHw_ClientDisconnect(),/'
	'KILL|self not set for a player|s/\Q            *SvMainHw_GlobalSelf() = edict_to_prog(edict_of(drop));\E\n//'
	'KILL|self saturates|s/\Q(e as isize).wrapping_sub(unsafe { SvMainHw_SvEdicts() } as isize) as c_int\E/(e as isize).wrapping_sub(unsafe { SvMainHw_SvEdicts() } as isize).clamp(c_int::MIN as isize, c_int::MAX as isize) as c_int/'
	'KILL|self as an edict number|s/\Q(e as isize).wrapping_sub(unsafe { SvMainHw_SvEdicts() } as isize) as c_int\E/((e as isize).wrapping_sub(unsafe { SvMainHw_SvEdicts() } as isize) \/ 4) as c_int/'
	'KILL|siege without the siege progs|s/\Q} else if unsafe { SvMainHw_DmMode() == h.dm_siege && SvMainHw_ProgsHaveSiege() != 0 } {\E/} else if unsafe { SvMainHw_DmMode() } == h.dm_siege {/'
	'KILL|the puzzle in any mode|s/\Q} else if unsafe { SvMainHw_DmMode() == h.dm_siege && SvMainHw_ProgsHaveSiege() != 0 } {\E/} else if unsafe { SvMainHw_ProgsHaveSiege() } != 0 {/'
	'KILL|the puzzle test inverted|s/\Q*PR_GetString(*ent.add(h.edict_v + h.v_puzzle_inv1).cast::<c_int>()) != 0\E/*PR_GetString(*ent.add(h.edict_v + h.v_puzzle_inv1).cast::<c_int>()) == 0/'
	'KILL|the puzzle read from frags|s/\Q*ent.add(h.edict_v + h.v_puzzle_inv1)\E/*ent.add(h.edict_v + h.v_frags)/'
	'KILL|the puzzle drop not printed|s/\Q            CON_Printf(print_normal(), c"Client in unspawned state had puzzle piece, forcing drop\E\\n\Q".as_ptr());\E\n//'
	'KILL|the puzzle drop under the spectator function|s/\Q                *SvMainHw_GlobalSelf() = edict_to_prog(edict_of(drop));\E\n\Q                execute(SvMainHw_ClientDisconnect(), c"ClientDisconnect".as_ptr())?;\E\n\Q\E/                *SvMainHw_GlobalSelf() = edict_to_prog(edict_of(drop));\n                execute(SvMainHw_SpectatorDisconnect(), c"ClientDisconnect".as_ptr())?;\n/'
	# SV_DropClient: after the progs
	'KILL|removal lines swapped|s/\Q        if int_at(drop, h.client_spectator) != 0 {\E\n\Q\E/        if int_at(drop, h.client_spectator) == 0 {\n/'
	'KILL|spectator read before the progs|s/\Q    \/\/ add the disconnect\E\n\Q\E/    let spec0 = unsafe { int_at(drop, h.client_spectator) };\n    \/\/ add the disconnect\n/; s/\Q        if int_at(drop, h.client_spectator) != 0 {\E\n\Q\E/        if spec0 != 0 {\n/'
	'KILL|the download not closed|s/\Q        fclose(*download);\E\n//'
	'KILL|the download not cleared|s/\Q        *download = core::ptr::null_mut();\E\n//'
	'KILL|the slot freed, not a zombie|s/\Q= h.cs_zombie; \/\/ become free\E/= h.cs_free; \/\/ become free/'
	'KILL|the drop not stamped|s/\Q    *drop.add(h.client_connection_started).cast::<f64>() = SvMainHw_Realtime(); \/\/ for zombie timeout\E\n//'
	'KILL|old_frags kept|s/\Q    *drop.add(h.client_old_frags).cast::<c_int>() = 0;\E\n//'
	'KILL|edict frags kept|s/\Q    *v_float(edict_of(drop), h.v_frags) = 0.0;\E\n//'
	'KILL|edict frags cleared before the progs|s/\Q        *v_float(edict_of(drop), h.v_frags) = 0.0;\E\n\Q\E//; s/\Q    \/\/ add the disconnect\E\n\Q\E/    unsafe { *v_float(edict_of(drop), h.v_frags) = 0.0 };\n    \/\/ add the disconnect\n/'
	'KILL|the name kept|s/\Q    *name = 0;\E\n//'
	'KILL|the whole name cleared|s/\Q    *name = 0;\E/    core::ptr::write_bytes(name, 0, h.name_size);/'
	'KILL|userinfo only begun|s/\Qcore::ptr::write_bytes(drop.add(h.client_userinfo), 0, h.userinfo_size);\E/core::ptr::write_bytes(drop.add(h.client_userinfo), 0, 1);/'
	'KILL|the scoreboard to the client alone|s/\QSV_FullClientUpdate(drop, SvMainHw_ReliableDatagram());\E/SV_FullClientUpdate(drop, drop.add(h.client_netchan_message).cast());/'
	'KILL|no scoreboard update|s/\Q    unsafe { SV_FullClientUpdate(drop, SvMainHw_ReliableDatagram()) };\E\n\Q\E//'
	'KILL|the scoreboard before the clearing|s/\Q    unsafe { SV_FullClientUpdate(drop, SvMainHw_ReliableDatagram()) };\E\n\Q\E//; s/\Q        *drop.add(h.client_state).cast::<c_int>() = h.cs_zombie; \/\/ become free in a few seconds\E\n\Q\E/        SV_FullClientUpdate(drop, SvMainHw_ReliableDatagram());\n        *drop.add(h.client_state).cast::<c_int>() = h.cs_zombie; \/\/ become free in a few seconds\n/'
	# SV_CheckTimeouts
	'KILL|droptime kept in double|s/\Q&& unsafe { *cl.add(h.client_netchan_last_received).cast::<f32>() } < droptime\E/&& unsafe { (*cl.add(h.client_netchan_last_received).cast::<f32>() as f64) < (SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) }/'
	'KILL|droptime subtracted in float|s/\Q(SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) as f32\E/SvMainHw_Realtime() as f32 - (*(&raw const timeout)).value/'
	'KILL|the timeout inclusive|s/\Qcast::<f32>() } < droptime\E/cast::<f32>() } <= droptime/'
	'KILL|connected clients never time out|s/\Qif (state == h.cs_connected || state == h.cs_spawned)\E\n\Q            &&\E/if state == h.cs_spawned\n            \&\&/'
	'KILL|the loop stops a client short|s/\Q    while i < h.max_clients {\E\n\Q        let cl = clients.wrapping_add(i as usize * h.client_size);\E\n\Q\E/    while i < h.max_clients - 1 {\n        let cl = clients.wrapping_add(i as usize * h.client_size);\n/'
	'KILL|a timed-out client left a zombie|s/\Q            *cl.add(h.client_state).cast::<c_int>() = h.cs_free; \/\/ don\E\x27\Qt bother with zombie state\E\n//'
	'KILL|the timeout broadcast low|s/\QSV_BroadcastPrintf(h.print_high,\E/SV_BroadcastPrintf(h.print_high - 1,/'
	'KILL|the broadcast after the drop|s/\Q                SV_BroadcastPrintf(h.print_high, c"%s timed out\n".as_ptr(), cl.add(h.client_name).cast::<c_char>());\E\n\Q                drop_client(cl)?;\E\n\Q\E/                drop_client(cl)?;\n                SV_BroadcastPrintf(h.print_high, c"%s timed out\\n".as_ptr(), cl.add(h.client_name).cast::<c_char>());\n/'
	'EQUIVALENT|zombie test as else|s/\Q        }\E\n\Q        \/\/ SAFETY: Re-read the slot and zombie timeout after any callback.\E\n\Q        \/\/ Only zombie slots need an initialized connection start.\E\n\Q        let expired = unsafe {\E\n\Q\E/        } else {\n        \/\/ SAFETY: Re-read the slot and zombie timeout after any callback.\n        \/\/ Only zombie slots need an initialized connection start.\n        let expired = unsafe {\n/; s/\Q            unsafe { *cl.add(h.client_state).cast::<c_int>() = h.cs_free }; \/\/ can now be reused\E\n\Q        }\E\n\Q\E/            unsafe { *cl.add(h.client_state).cast::<c_int>() = h.cs_free }; \/\/ can now be reused\n        }\n        }\n/'
	'KILL|the zombie time inclusive|s/\Q                > (*(&raw const zombietime)).value as f64\E/                >= (*(\&raw const zombietime)).value as f64/'
	'KILL|zombies freed at once|s/\Q                && SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>()\E\n\Q                    > (*(&raw const zombietime)).value as f64\E\n\Q\E//'
	'KILL|the zombie age in float|s/\Q                && SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>()\E\n\Q                    > (*(&raw const zombietime)).value as f64\E\n\Q\E/                && ((SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>()) as f32)\n                    > (*(&raw const zombietime)).value\n/'
	'KILL|zombietime read once|s/\Q    let droptime = unsafe { (SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) as f32 };\E\n\Q\E/    let droptime = unsafe { (SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) as f32 };\n    let zt = unsafe { (*(&raw const zombietime)).value as f64 };\n/; s/\Q> (*(&raw const zombietime)).value as f64\E/> zt/'
	'KILL|timeout read per client|s/\Q        if (state == h.cs_connected || state == h.cs_spawned)\E\n\Q            && unsafe { *cl.add(h.client_netchan_last_received).cast::<f32>() } < droptime\E\n\Q\E/        let droptime = unsafe { (SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) as f32 };\n        if (state == h.cs_connected || state == h.cs_spawned)\n            && unsafe { *cl.add(h.client_netchan_last_received).cast::<f32>() } < droptime\n/'
	# SV_GetConsoleCommands
	'KILL|an empty line ends the input|s/\Qif cmd.is_null() {\E/if cmd.is_null() || unsafe { *cmd == 0 } {/'
	'KILL|one line a frame|s/\Q        unsafe { Cbuf_AddText(cmd) };\E\n\Q\E/        unsafe { Cbuf_AddText(cmd) };\n        break;\n/'
	# SV_CheckVars
	'KILL|no early return|s/\Q    if unsafe { ((*pw).flags | (*spw).flags) & changed } == 0 {\E\n\Q        return;\E\n\Q    }\E\n\Q\E//'
	'KILL|the spectator flag not tested|s/\Q((*pw).flags | (*spw).flags) & changed\E/(*pw).flags \& changed/'
	'KILL|the password flag kept|s/\Q    (*pw).flags &= !changed;\E\n//'
	'KILL|the spectator flag kept|s/\Q    (*spw).flags &= !changed;\E\n//'
	'KILL|every flag cleared|s/\Q    (*pw).flags &= !changed;\E/    (*pw).flags = 0;/'
	'KILL|"none" in any case|s/\Qpw != b"none"\E/!pw.eq_ignore_ascii_case(b"none")/'
	'KILL|an empty password set|s/\Qif !pw.is_empty() && pw !=\E/if pw !=/'
	'KILL|the spectator bit as 1|s/\Q        v |= 2;\E/        v |= 1;/'
	'KILL|needpass not announced|s/\Q    unsafe { CON_Printf(print_normal(), c"Updated needpass.\n".as_ptr()) };\E\n\Q\E//'
	'KILL|needpass 0, not removed|s/\QInfo_SetValueForKey(info, c"needpass".as_ptr(), c"".as_ptr(), size);\E/Info_SetValueForKey(info, c"needpass".as_ptr(), c"0".as_ptr(), size);/'
	'KILL|the info a byte smaller|s/\Qlet size = h.max_serverinfo_string as usize;\E/let size = h.max_serverinfo_string as usize - 1;/'
	'KILL|needpass under another key|s/\QInfo_SetValueForKey(info, c"needpass".as_ptr(), va(\E/Info_SetValueForKey(info, c"needpas".as_ptr(), va(/'
)

exec bash "$here/../clients/tests/mutants.sh" h4a "$@" -- "${mutants[@]}"

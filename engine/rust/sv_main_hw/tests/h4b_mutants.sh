#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# H4B: require a replay mismatch for every KILL, survival for
# equivalents and the comment control. Only a private copy is mutated.
#
#   bash engine/rust/sv_main_hw/tests/h4b_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h4b_mutants.sh 12 30      # mutants 12 and 30
#
# Run under nix develop .#rust-harness. HARNESS_CASES selects a prefix
# in batches of 250 (default 50000).
#
# EQUIVALENT, with proofs:
#   * "floodprot not reset" and "spectator stored after the userinfo": the
#     C's whensaid, whensaidhead and lockedtill writes store 0 over the 0
#     the copy of the zeroed temp put there, and nothing between the copy
#     and them writes those fields (Netchan_Setup writes the netchan, SZ_Init
#     the datagram, ED_ClearEdict the edict, SV_ExtractFromUserinfo the name,
#     userinfo, rate and classes); and nothing between the spectator store
#     and SV_ExtractFromUserinfo reads the spectator flag (EDICT_NUM and
#     ED_ClearEdict take an edict, SV_ExtractFromUserinfo compares the names
#     of spawned clients other than this one).  The engine's callees are no
#     different there.
#
# Killed only through the progs stand-in (PR_ExecuteProgram's stub changing
# what the C reads after the call): "parms read before the progs", "the
# announcement from the local flag", "counted before the drop".
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).  \Q...\E
# quotes the Rust; \\n in a pattern is the Rust's backslash and n.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q\/\/ so every client gets a unique id\E/\/\/ unique ids/'
	# the spectator password
	'KILL|a spectator value of "0" is one|s/\Qif unsafe { *s != 0 && strcmp(s, c"0".as_ptr()) != 0 } {\E/if unsafe { *s != 0 } {/'
	'KILL|an empty spectator value is one|s/\Qif unsafe { *s != 0 && strcmp(s, c"0".as_ptr()) != 0 } {\E/if unsafe { strcmp(s, c"0".as_ptr()) != 0 } {/'
	'KILL|the spectator "none" by strcmp|s/\Q&& q_strcasecmp((*spw).string, c"none".as_ptr()) != 0\E/\&\& strcmp((*spw).string, c"none".as_ptr()) != 0/'
	'KILL|an empty spectator password checked|s/\Q*(*spw).string != 0\E\n\Q\E/true\n/'
	'KILL|the spectator password in any case|s/\Q&& strcmp((*spw).string, s) != 0\E/\&\& q_strcasecmp((*spw).string, s) != 0/'
	'KILL|the spectator refusal sent from a copy|s/\Qconnect_reply(net_from(), h.a2c_print\E/connect_reply(\&core::ptr::read(net_from()), h.a2c_print/'
	'KILL|the spectator refusal not printed|s/\Q                CON_Printf(PRINT_NORMAL, c"%s:spectator password failed\E[^\n]*\n//'
	'KILL|the spectator refusal goes on|s/\Q                connect_reply(net_from(), h.a2c_print, *b"\0\nrequires a spectator password\n\n");\E\n\Q            }\E\n\Q            return Ok(());\E\n\Q\E/                connect_reply(net_from(), h.a2c_print, *b"\\0\\nrequires a spectator password\\n\\n");\n            }\n/'
	'KILL|*spectator not set|s/\Q        Info_SetValueForStarKey(ui, c"*spectator".as_ptr(), c"1".as_ptr(), h.max_info_string as usize);\E\n//'
	'KILL|*spectator set at 1024|s/\Qc"1".as_ptr(), h.max_info_string as usize);\E/c"1".as_ptr(), CONNECT_USERINFO);/'
	'KILL|the spectator key kept|s/\Q        Info_RemoveKey(ui, c"spectator".as_ptr()); \/\/ remove passwd\E\n//'
	'KILL|the spectator key removed first|s/\Q            Info_SetValueForStarKey(ui, c"*spectator".as_ptr(), c"1".as_ptr(), h.max_info_string as usize);\E\n\Q            spectator = 1;\E\n\Q            Info_RemoveKey(ui, c"spectator".as_ptr()); \/\/ remove passwd\E\n\Q\E/            Info_RemoveKey(ui, c"spectator".as_ptr()); \/\/ remove passwd\n            spectator = 1;\n            Info_SetValueForStarKey(ui, c"*spectator".as_ptr(), c"1".as_ptr(), h.max_info_string as usize);\n/'
	'KILL|the spectator flag 2|s/\Q        spectator = 1;\E/        spectator = 2;/'
	# the game password
	'KILL|the password "none" by strcmp|s/\Qq_strcasecmp((*pw).string, c"none".as_ptr()) != 0 && strcmp((*pw).string, s)\E/strcmp((*pw).string, c"none".as_ptr()) != 0 \&\& strcmp((*pw).string, s)/'
	'KILL|the password in any case|s/\Q&& strcmp((*pw).string, s) != 0\E/&& q_strcasecmp((*pw).string, s) != 0/'
	'KILL|the password from the spectator key|s/\QInfo_ValueForKey(ui, c"password".as_ptr())\E/Info_ValueForKey(ui, c"spectator".as_ptr())/'
	'KILL|the password refusal goes on|s/\Q                connect_reply(net_from(), h.a2c_print, *b"\0\nserver requires a password\n\n");\E\n\Q            }\E\n\Q            return Ok(());\E\n\Q\E/                connect_reply(net_from(), h.a2c_print, *b"\\0\\nserver requires a password\\n\\n");\n            }\n/'
	'KILL|the password key kept|s/\Q        unsafe { Info_RemoveKey(ui, c"password".as_ptr()) }; \/\/ remove passwd\E\n\Q\E//'
	# the id, the qport and the userinfo copy
	'KILL|the id not counted|s/\Q*userid = (*userid).wrapping_add(1)\E/*userid = *userid/'
	'KILL|the id before the count|s/\Q*temp.add(h.client_userid).cast::<c_int>() = *userid;\E/*temp.add(h.client_userid).cast::<c_int>() = (*userid).wrapping_sub(1);/'
	# the temp's guard, killed by the harness's directed check before the cases
	'KILL|the temp unguarded|s/\Q    if client_size > CLIENT_TEMP {\E\n.*?\n    }\n//s'
	'KILL|the temp guard a byte short|s/\Qif client_size > CLIENT_TEMP {\E/if client_size >= CLIENT_TEMP {/'
	'KILL|temp not cleared|s/\Q    core::ptr::write_bytes(temp, 0, h.client_size);\E\n//'
	'KILL|temp cleared up to the userinfo only|s/\Qcore::ptr::write_bytes(temp, 0, h.client_size);\E/core::ptr::write_bytes(temp, 0, h.client_userinfo);/'
	'KILL|portals from the userinfo token|s/\Q*temp.add(h.client_portals).cast::<c_int>() = atoi(Cmd_Argv(1));\E/*temp.add(h.client_portals).cast::<c_int>() = atoi(Cmd_Argv(2));/'
	'KILL|the filter keeps DEL|s/\Qif q > 31 && q <= 127 {\E/if q > 31 && q < 127 {/'
	'KILL|the filter keeps 31|s/\Qif q > 31 && q <= 127 {\E/if q >= 31 && q <= 127 {/'
	'KILL|the filter keeps high bytes|s/\Qif q > 31 && q <= 127 {\E/if q > 31 {/'
	'KILL|the filter a byte longer|s/\Qtemp.add(h.client_userinfo), h.userinfo_size - 1)\E/temp.add(h.client_userinfo), h.userinfo_size)/'
	'KILL|the filter with sv_highchars on|s/\Qif unsafe { hw_game::sv_highchars.integer } == 0 {\E/if unsafe { hw_game::sv_highchars.integer } != 0 {/'
	'KILL|the copy a byte short|s/\Qui, h.userinfo_size)\E/ui, h.userinfo_size - 1)/'
	# the reconnect
	'KILL|free slots compared|s/\Qint_at(cl, h.client_state) != h.cs_free\E\n\Q                && NET_CompareAdr\E/true\n                && NET_CompareAdr/'
	'KILL|every match dropped|s/(if reconnect \{.*?drop_client\(cl\)\?;\n\s*\}\n)\s*break;\n/$1/s'
	'KILL|net_from compared, not the copy|s/\QNET_CompareAdr(&adr,\E/NET_CompareAdr(net_from(),/'
	'KILL|the reconnect named from net_from|s/(reconnect[^\n]*)NET_AdrToString\(&adr\)/$1NET_AdrToString(net_from())/'
	'KILL|the reconnect not dropped|s/(reconnect[^\n]*\n)\s*drop_client\(cl\)\?;\n/$1/'
	# the count
	'KILL|counted before the drop|s/\Q    \/\/ if there is already a slot for this ip, drop it\E\n\Q\E/    let early = unsafe { let mut n = 0; for cl in client_slots() { if int_at(cl, h.client_state) != h.cs_free && int_at(cl, h.client_spectator) == 0 { n += 1; } } n };\n    \/\/ if there is already a slot for this ip, drop it\n/; s/\Qrules::full(spectator, nclients,\E/rules::full(spectator, early,/'
	'KILL|spectators counted as clients|s/\Q                spectators += 1;\E/                nclients += 1;/'
	'KILL|free slots counted|s/\Qif int_at(cl, h.client_state) != h.cs_free {\E/if true {/'
	'KILL|spectator 1 alone a spectator|s/\Qif int_at(cl, h.client_spectator) != 0 {\E/if int_at(cl, h.client_spectator) == 1 {/'
	# the limits
	'KILL|maxclients clamped at 32|s/\Q    if unsafe { (*maxclients).integer } > MAX_CLIENTS as c_int {\E\n\Q\E/    if unsafe { (*maxclients).integer } >= MAX_CLIENTS as c_int {\n/'
	'KILL|maxclients not clamped|s/\Q        unsafe { Cvar_SetValueQuick(maxclients, MAX_CLIENTS as f32) };\E\n\Q\E//'
	'KILL|maxspectators clamped at 32|s/\Q    if unsafe { (*maxspectators).integer } > MAX_CLIENTS as c_int {\E\n\Q\E/    if unsafe { (*maxspectators).integer } >= MAX_CLIENTS as c_int {\n/'
	'KILL|maxspectators not clamped|s/\Q        unsafe { Cvar_SetValueQuick(maxspectators, MAX_CLIENTS as f32) };\E\n\Q\E//'
	'KILL|the clamp bug fixed|s/\Qmax.wrapping_sub(spectators).wrapping_add(players) as f32\E/max.wrapping_sub(players) as f32/'
	'KILL|the sum clamped at 32|s/\Qspectators.wrapping_add(players) > max\E/spectators.wrapping_add(players) >= max/'
	'KILL|the full test on the limits as first read|s/\Q    \/\/ SAFETY: both registered cvars have stable addresses. Read fresh\E\n\Q    \/\/ integers after each setter; its callback may change either limit.\E\n\Q    let (maxclients, maxspectators) = (&raw mut hw_game::maxclients, &raw mut hw_game::maxspectators);\E\n\Q\E/    \/\/ SAFETY: both registered cvars have stable addresses. Read fresh\n    \/\/ integers after each setter; its callback may change either limit.\n    let (maxclients, maxspectators) = (&raw mut hw_game::maxclients, &raw mut hw_game::maxspectators);\n    let (mc0, ms0) = unsafe { ((*maxclients).integer, (*maxspectators).integer) };\n/; s/\Qrules::full(spectator, nclients, spectators, players, viewers)\E/rules::full(spectator, nclients, spectators, mc0.min(MAX_CLIENTS as c_int), ms0.min(MAX_CLIENTS as c_int))/'
	'KILL|spectators full past the limit|s/\Qspectators >= viewers\E/spectators > viewers/'
	'KILL|players full past the limit|s/\Qnclients >= players\E/nclients > players/'
	'KILL|spectators against maxclients|s/\Qspectators >= viewers\E/spectators >= players/'
	'KILL|the full refusal sent to net_from|s/\Qconnect_reply(&adr, h.a2c_print\E/connect_reply(net_from(), h.a2c_print/'
	'KILL|the full refusal goes on|s/\Q            connect_reply(&adr, h.a2c_print, *b"\0\nserver is full\n\n");\E\n\Q        }\E\n\Q        return Ok(());\E\n\Q\E/            connect_reply(&adr, h.a2c_print, *b"\\0\\nserver is full\\n\\n");\n        }\n/'
	# the slot
	'KILL|the last free slot|s/\Qclient_slots().enumerate().find\E(\(.*?\}\)) else/client_slots().enumerate().filter$1.last() else/s'
	'KILL|the miscount not printed|s/\Q        unsafe { CON_Printf(PRINT_NORMAL, c"WARNING: miscounted available clients\E[^\n]*\n//'
	'KILL|the copy a word short|s/\Qcopy_nonoverlapping(temp.cast_const(), newcl, h.client_size);\E/copy_nonoverlapping(temp.cast_const(), newcl, h.client_size - 8);/'
	# the protocol
	'KILL|"c" tested before "A"|s/\Qs.contains(&b'"'"'A'"'"') {\E\n\Q            h.protocol_version_hexenwail_1\E\n\Q        } else if s.contains(&b'"'"'c'"'"') {\E\n\Q            h.protocol_version_ext\E/s.contains(&b'"'"'c'"'"') {\n            h.protocol_version_ext\n        } else if s.contains(&b'"'"'A'"'"') {\n            h.protocol_version_hexenwail_1/'
	'KILL|"a" for "A"|s/\Qs.contains(&b'"'"'A'"'"')\E/s.contains(&b'"'"'a'"'"')/'
	'KILL|sv_protocol ignored|s/\Qif protocol != 0 {\E/if false {/'
	'KILL|*cap from the stored userinfo|s/\QInfo_ValueForKey(ui, c"*cap".as_ptr())\E/Info_ValueForKey(newcl.add(h.client_userinfo).cast::<c_char>(), c"*cap".as_ptr())/'
	# the new connection
	'KILL|the connection sent to net_from|s/\Qconnect_reply(&adr, h.s2c_connection\E/connect_reply(net_from(), h.s2c_connection/'
	'KILL|the edict one off|s/\Qlet edictnum = slot as c_int + 1;\E/let edictnum = slot as c_int;/'
	'KILL|the channel from net_from|s/\QNetchan_Setup(newcl.add(h.client_netchan).cast(), &adr);\E/Netchan_Setup(newcl.add(h.client_netchan).cast(), net_from());/'
	'KILL|the client spawned|s/\Q*newcl.add(h.client_state).cast::<c_int>() = h.cs_connected;\E/*newcl.add(h.client_state).cast::<c_int>() = h.cs_spawned;/'
	'KILL|the datagram cannot overflow|s/\Q(*datagram).allowoverflow = 1;\E/(*datagram).allowoverflow = 0;/'
	'KILL|the datagram a byte short|s/\Qh.datagram_buf_size as c_int);\E/h.datagram_buf_size as c_int - 1);/'
	'KILL|the spectator flag not stored|s/\Q    *newcl.add(h.client_spectator).cast::<c_int>() = spectator;\E\n//'
	'EQUIVALENT|spectator stored after the userinfo|s/\Q        *newcl.add(h.client_spectator).cast::<c_int>() = spectator;\E\n\Q\E//; s/\Q    unsafe { SV_ExtractFromUserinfo(newcl) };\E\n\Q\E/    unsafe { SV_ExtractFromUserinfo(newcl) };\n    unsafe { *newcl.add(h.client_spectator).cast::<c_int>() = spectator };\n/'
	'KILL|the edict not cleared|s/\Q    ED_ClearEdict(ent);\E\n//'
	'KILL|the userinfo not parsed|s/\Q    unsafe { SV_ExtractFromUserinfo(newcl) };\E\n\Q\E//'
	'EQUIVALENT|floodprot not reset|s/\Q    while i < h.whensaid_count {\E/    while i < 0 {/; s/\Q    *newcl.add(h.client_whensaidhead).cast::<c_int>() = 0;\E\n//; s/\Q    *newcl.add(h.client_lockedtill).cast::<f64>() = 0.0;\E\n//'
	# the spawn parms
	'KILL|ClientDisconnect for SetNewParms|s/\Qexecute(**h.set_new_parms,\E/execute(**h.client_disconnect,/'
	'KILL|parms read before the progs|s/\Q    unsafe { execute(**h.set_new_parms, c"SetNewParms".as_ptr()) }?;\E\n\Q    \/\/ copied as bits: parm3 is a string_t the progs keep among the floats,\E\n\Q    \/\/ and the C'"'"'s float load and store moves any bit pattern unchanged\E\n\Q    \/\/ SAFETY: The VM and the client each own num_spawn_parms aligned words;\E\n\Q    \/\/ copy the post-callback bits, not converted floating-point values.\E\n\Q    unsafe {\E\n\Q        let parm = *h.parms;\E\n\Q\E/    let parm = unsafe { *h.parms };\n    unsafe { execute(**h.set_new_parms, c"SetNewParms".as_ptr()) }?;\n    \/\/ copied as bits: parm3 is a string_t the progs keep among the floats,\n    \/\/ and the C'"'"'s float load and store moves any bit pattern unchanged\n    \/\/ SAFETY: The VM and the client each own num_spawn_parms aligned words;\n    \/\/ copy the post-callback bits, not converted floating-point values.\n    unsafe {\n/'
	'KILL|a parm short|s/\Qwhile i < h.num_spawn_parms {\E/while i < h.num_spawn_parms - 1 {/'
	'KILL|the parms shifted|s/\Q*spawn_parms.add(i as usize) = *parm.add(i as usize);\E/*spawn_parms.add(i as usize) = *parm.add(i as usize + 1);/'
	# the announcement
	'KILL|the announcement from the local flag|s/\Qif int_at(newcl, h.client_spectator) != 0 {\E/if spectator != 0 {/'
	'KILL|a player announced to all|s/\QCON_Printf(PRINT_DEVEL, c"Client %s connected\E/CON_Printf(PRINT_NORMAL, c"Client %s connected/'
)

exec bash "$here/../clients/tests/mutants.sh" h4b "$@" -- "${mutants[@]}"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Exercise the I1 frozen master traces (#469) using private source copies.
#
#   bash engine/rust/sv_main_hw/tests/i1_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/i1_mutants.sh 12 30      # mutants 12 and 30
#
# Run inside `nix develop .#rust-harness` when I1 or its fixtures change.
#
# No mutant here is EQUIVALENT.
#
# Killed only by a NaN in the times: "NaN taken for not due" (the C sends
# when the difference is NaN).
#
# Killed only by a client state outside the enum: "the transmit test
# signed" (client_state_t is unsigned to GCC, so a negative state is past
# cs_spawned) and "odd states counted active".
#
# Killed only through the callees changing what the C reads after them:
# "cursize read before the loop" (Netchan_Transmit's stub moves cursize),
# "sv_fraglogfile read before the masters" (the send stubs open or close
# it), "argc read before COM_CheckParm" (its stub shortens the command
# line), "last_heartbeat set before NET_Init" (the init stubs write it) and
# "the fraglog branch clears nothing" (fclose's stub opens sv_logfile, which
# the C then clears).
#
# "the fraglog branch clears sv_fraglogfile" is the C bug the port keeps:
# SV_Shutdown clears sv_logfile, not sv_fraglogfile, after closing the
# latter, so a second SV_Shutdown closes it again.  Fixing it is a
# behaviour change and must show as one.
set -euo pipefail

part=i1

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH) or
# CONTROL (must survive).  \Q...\E quotes the Rust.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q    \/\/ count active users\E\n/    \/\/ count the active users\n/'
	# Master_Heartbeat: the time test
	'KILL|due at exactly HEARTBEAT_SECONDS refused|s/\Qnow - last < HEARTBEAT_SECONDS as f64\E/now - last <= HEARTBEAT_SECONDS as f64/'
	'KILL|NaN taken for not due|s/\Qnow - last < HEARTBEAT_SECONDS as f64\E/!(now - last >= HEARTBEAT_SECONDS as f64)/'
	'KILL|the difference reversed|s/\Qnow - last < HEARTBEAT_SECONDS as f64\E/last - now < HEARTBEAT_SECONDS as f64/'
	'KILL|the time not kept|s/\Q    unsafe { *last_heartbeat() = SvMainHw_Realtime() };\E\n\Q\E//'
	'KILL|the time kept before the test|s/\Q    unsafe { *last_heartbeat() = SvMainHw_Realtime() };\E\n\Q\E//; s/\Q    if unsafe { rules::too_early(SvMainHw_Realtime(), *last_heartbeat()) } {\E\n\Q\E/    let rt0 = unsafe { *last_heartbeat() };\n    unsafe { *last_heartbeat() = SvMainHw_Realtime() };\n    if unsafe { rules::too_early(SvMainHw_Realtime(), rt0) } {\n/'
	# Master_Heartbeat: the count and the text
	'KILL|only the spawned counted|s/\Qif state == h.cs_connected || state == h.cs_spawned {\E/if state == h.cs_spawned {/'
	'KILL|odd states counted active|s/\Qif state == h.cs_connected || state == h.cs_spawned {\E/if state as c_uint >= h.cs_connected as c_uint {/'
	'KILL|the count a slot short|s/(\Q    let mut active: c_int = 0;\E\n\Q    let mut i: c_int = 0;\E\n)\Q    while i < h.max_clients {\E/$1    while i < h.max_clients - 1 {/'
	'KILL|the sequence not counted|s/\Q    *sequence = (*sequence).wrapping_add(1);\E\n//'
	'KILL|the sequence saturates|s/\Q*sequence = (*sequence).wrapping_add(1);\E/*sequence = (*sequence).saturating_add(1);/'
	'KILL|the sequence counted after the text|s/\Q        *sequence = (*sequence).wrapping_add(1);\E\n\Q\E//; s/\Q            active,\E\n\Q        );\E\n\Q\E/            active,\n        );\n        *sequence = (*sequence).wrapping_add(1);\n/'
	'KILL|the sequence and the count swapped|s/\Q            *sequence,\E\n\Q            active,\E\n\Q\E/            active,\n            *sequence,\n/'
	'KILL|the text sent with its NUL|s/\QNET_SendPacket(strlen(text.as_ptr()) as c_int,\E/NET_SendPacket(strlen(text.as_ptr()) as c_int + 1,/'
	'KILL|the text cut to 12 bytes|s/\Q        text.len(),\E/        12,/'
	# Master_Heartbeat: the masters
	'KILL|the heartbeat stops at the first master without a port|s/\Q                NET_SendPacket(strlen(text.as_ptr()) as c_int, text.as_mut_ptr().cast(), adr);\E\n\Q            }\E\n\Q        }\E\n\Q\E/                NET_SendPacket(strlen(text.as_ptr()) as c_int, text.as_mut_ptr().cast(), adr);\n            }\n        } else { break; }\n/'
	'KILL|the heartbeat skips the last master|s/\Q    \/\/ send to group master\E\n\Q    let mut i: c_int = 0;\E\n\Q    while i < h.max_masters {\E\n\Q\E/    \/\/ send to group master\n    let mut i: c_int = 0;\n    while i < h.max_masters - 1 {\n/'
	'KILL|the heartbeat not printed|s/\Q                CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));\E\n\Q\E//'
	'KILL|the heartbeat to masters by ip|s/\Q        if unsafe { master_port(adr) } != 0 {\E\n\Q\E/        if unsafe { (*adr).ip[0] } != 0 {\n/'
	# Master_Shutdown
	'KILL|the shutdown sends 4 bytes|s/\QNET_SendPacket(3, text.as_mut_ptr().cast(), adr);\E/NET_SendPacket(4, text.as_mut_ptr().cast(), adr);/'
	'KILL|the shutdown says heartbeat|s/\Q[h.s2m_shutdown as c_char,\E/[h.s2m_heartbeat as c_char,/'
	'KILL|the shutdown stops at the first master without a port|s/\Q                NET_SendPacket(3, text.as_mut_ptr().cast(), adr);\E\n\Q            }\E\n\Q        }\E\n\Q\E/                NET_SendPacket(3, text.as_mut_ptr().cast(), adr);\n            }\n        } else { break; }\n/'
	'KILL|the shutdown not printed|s/\Q                \/\/ "heartbeat", as the C prints it\E\n\Q                CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));\E\n\Q\E//'
	'KILL|the masters not told|s/\Q    unsafe { master_shutdown() };\E\n\Q\E//'
	'KILL|the masters told after the logs|s/\Q    unsafe { master_shutdown() };\E\n\Q\E//; s/\Q    unsafe { NET_Shutdown() };\E\n\Q\E/    unsafe { master_shutdown() };\n    unsafe { NET_Shutdown() };\n/'
	# SV_FinalMessage
	'KILL|net_message not cleared|s/\Q    SZ_Clear(msg);\E\n//'
	'KILL|the print at PRINT_NORMAL|s/\QMSG_WriteByte(msg, h.print_high);\E/MSG_WriteByte(msg, h.print_normal);/'
	'KILL|no disconnect|s/\Q    MSG_WriteByte(msg, h.msg_disconnect);\E\n//'
	'KILL|the transmit test signed|s/\Qif unsafe { int_at(cl, h.client_state) } as c_uint >= h.cs_spawned as c_uint {\E/if unsafe { int_at(cl, h.client_state) } >= h.cs_spawned {/'
	'KILL|only cs_spawned transmitted|s/\Qif unsafe { int_at(cl, h.client_state) } as c_uint >= h.cs_spawned as c_uint {\E/if unsafe { int_at(cl, h.client_state) } == h.cs_spawned {/'
	'KILL|connected clients transmitted|s/\Qif unsafe { int_at(cl, h.client_state) } as c_uint >= h.cs_spawned as c_uint {\E/if unsafe { int_at(cl, h.client_state) } as c_uint >= h.cs_connected as c_uint {/'
	'KILL|cursize read before the loop|s/\Q        MSG_WriteByte(msg, h.msg_disconnect);\E\n\Q    }\E\n\Q\E/        MSG_WriteByte(msg, h.msg_disconnect);\n    }\n    let size0 = unsafe { (*msg).cursize };\n/; s/\Q            unsafe { Netchan_Transmit(cl.add(h.client_netchan).cast(), (*msg).cursize, (*msg).data) };\E\n\Q\E/            unsafe { Netchan_Transmit(cl.add(h.client_netchan).cast(), size0, (*msg).data) };\n/'
	'KILL|the whole buffer transmitted|s/\QNetchan_Transmit(cl.add(h.client_netchan).cast(), (*msg).cursize, (*msg).data);\E/Netchan_Transmit(cl.add(h.client_netchan).cast(), (*msg).maxsize, (*msg).data);/'
	# SV_Shutdown
	'KILL|the fraglog branch clears sv_fraglogfile|s/\Q            \/\/ sv_logfile, not sv_fraglogfile: kept as the C does\E\n\Q            *logfile = core::ptr::null_mut();\E\n\Q\E/            extern "C" { static mut sv_fraglogfile: *mut CFile; }\n            *(&raw mut sv_fraglogfile) = core::ptr::null_mut();\n/'
	'KILL|the fraglog branch clears nothing|s/\Q            \/\/ sv_logfile, not sv_fraglogfile: kept as the C does\E\n\Q            *logfile = core::ptr::null_mut();\E\n\Q\E//'
	'KILL|sv_logfile left open|s/\Q        fclose(*logfile);\E\n//'
	'KILL|sv_logfile not cleared|s/\Q            fclose(*logfile);\E\n\Q            *logfile = core::ptr::null_mut();\E\n\Q\E/            fclose(*logfile);\n/'
	'KILL|the fraglog left open|s/\Q        fclose(SvMainHw_FragLogFile());\E\n//'
	'KILL|sv_fraglogfile read before the masters|s/\Q    unsafe { master_shutdown() };\E\n\Q\E/    let frag0 = unsafe { SvMainHw_FragLogFile() };\n    unsafe { master_shutdown() };\n/; s/\Q    if !unsafe { SvMainHw_FragLogFile().is_null() } {\E\n\Q\E/    if !frag0.is_null() {\n/'
	'KILL|the network left up|s/\Q    unsafe { NET_Shutdown() };\E\n\Q\E//'
	'KILL|the network down before the logs|s/\Q    unsafe { NET_Shutdown() };\E\n\Q\E//; s/\Q    unsafe { master_shutdown() };\E\n\Q\E/    unsafe { master_shutdown() };\n    unsafe { NET_Shutdown() };\n/'
	# SV_InitNet
	'KILL|another default port|s/\Q    let mut port = h.port_server;\E/    let mut port = h.port_server + 1;/'
	'KILL|-port taken only before two more words|s/\Qp < unsafe { SvMainHw_Argc() }.wrapping_sub(1)\E/p < unsafe { SvMainHw_Argc() }.wrapping_sub(2)/'
	'KILL|argc read before COM_CheckParm|s/\Q    let mut port = h.port_server;\E\n\Q\E/    let mut port = h.port_server;\n    let argc0 = unsafe { SvMainHw_Argc() };\n/; s/\Q    if p != 0 && p < unsafe { SvMainHw_Argc() }.wrapping_sub(1) {\E\n\Q\E/    if p != 0 && p < argc0.wrapping_sub(1) {\n/'
	'KILL|the port read from -port itself|s/\Q*SvMainHw_Argv().offset(p as isize + 1)\E/*SvMainHw_Argv().offset(p as isize)/'
	'KILL|the port not printed|s/\Q        CON_Printf(print_normal(), c"Port: %i\n".as_ptr(), port);\E\n//'
	'KILL|the channels before the socket|s/\Q        NET_Init(port);\E\n\Q\E\n\Q        Netchan_Init();\E\n\Q\E/        Netchan_Init();\n        NET_Init(port);\n/'
	'KILL|the first heartbeat not at once|s/\Q    unsafe { *last_heartbeat() = -99999.0 }; \/\/ send immediately\E\n\Q\E//'
	'KILL|last_heartbeat set before NET_Init|s/\Q    unsafe { *last_heartbeat() = -99999.0 }; \/\/ send immediately\E\n\Q\E//; s/\Q        NET_Init(port);\E\n\Q\E/        *last_heartbeat() = -99999.0;\n        NET_Init(port);\n/'
)

# shellcheck source=engine/rust/sv_main_hw/master/tests/mutants.sh
source "$(dirname "$0")/../master/tests/mutants.sh"

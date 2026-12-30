#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the HW connectionless packet replay can fail (#469 slice H3).
# Each requested sv_main_hw.rs mutant is compiled in a private engine
# crate. Only a MISMATCH is a kill; controls and equivalent edits must
# survive. HARNESS_CASES chooses a prefix (default 50000, rounded up to
# the next recorded boundary). Run in nix develop .#rust-harness.
#
#   bash engine/rust/sv_main_hw/tests/h3_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h3_mutants.sh 12 30      # mutants 12 and 30
#
# EQUIVALENT, with proofs:
#   * "ping tests swapped": `c == b"ping" || one_char_token(c,
#     A2A_PING)' and the two the other way round.  Both read only the token
#     and have no effect, and `||' of two such tests is the same either way.
#   * "one-character token: first byte unsigned": the first byte read as
#     unsigned rather than as the C's signed char.  The two readings differ
#     only for bytes from 0x80 up, and A2A_PING ('k') and A2A_ACK ('l') are
#     below 0x80, so a byte equals either under both readings or neither.
#     The harness feeds first bytes from 0x80 up (scripted argvs); the test
#     matters only if a protocol.h constant moved there.
#
# Killed by the odd times alone: "status minutes divided as a double".
# `(int)(t)/60' and `(int)(t/60)' both truncate toward zero, and for t
# inside the int range trunc(trunc(t)/60) == trunc(t/60); they part only
# when t is NaN or past the int range, where cvttsd2si gives INT_MIN and
# INT_MIN/60 is -35791394 while (int)(t/60) is the quotient or INT_MIN.
#
# Not listed: dropping a Cmd_Argc call from the rcon loop by hoisting it
# (the harness records every Cmd_Argc call, so it is killed, but it is a
# change of call count, not of result); SVC_Ping sending more than its one
# byte (it would read past the byte on the stack).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).  \Q...\E
# quotes the Rust; \x27 is a single quote.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q\/\/ skip the -1 marker\E/\/\/ skip the marker/'
	# SV_ConnectionlessPacket
	'KILL|the marker not skipped|s/\Q    MSG_ReadLong(); \/\/ skip the -1 marker\E\n//'
	'KILL|the line not tokenized|s/\QCmd_TokenizeString(s);\E/Cmd_TokenizeString(c"".as_ptr());/'
	'KILL|ping as a word dropped|s/\Qc == b"ping" || one_char_token(c, h.a2a_ping)\E/one_char_token(c, h.a2a_ping)/'
	'KILL|A2A_PING dropped|s/\Qc == b"ping" || one_char_token(c, h.a2a_ping)\E/c == b"ping"/'
	'EQUIVALENT|ping tests swapped|s/\Qc == b"ping" || one_char_token(c, h.a2a_ping)\E/one_char_token(c, h.a2a_ping) || c == b"ping"/'
	'KILL|one-character token: newline not accepted|s/\Qmatches!(c.get(1), None | Some(b'"'"'\n'"'"'))\E/c.len() == 1/'
	'KILL|one-character token: second byte unchecked|s/\Q && matches!(c.get(1), None | Some(b'"'"'\n'"'"'))\E//'
	'EQUIVALENT|one-character token: first byte unsigned|s/\Qfirst as c_char as c_int == ch\E/first as c_int == ch/'
	'KILL|A2A_ACK reworded|s/\Qc"A2A_ACK from %s\E\\n\Q"\E/c"A2A_ACK from %s"/'
	'KILL|echo one byte short|s/\QNET_SendPacket((*message).cursize,\E/NET_SendPacket((*message).cursize - 1,/'
	'KILL|echo for a one-character token only|s/\Qc.first().is_some_and(|&b| b as c_char as c_int == h.a2s_echo)\E/one_char_token(c, h.a2s_echo)/'
	'KILL|status by prefix|s/\Qc == b"status"\E/c.starts_with(b"s")/'
	'KILL|log not dispatched|s/\Qc == b"log"\E/false/'
	'KILL|connect not dispatched|s/\QPacket::Connect => unsafe { direct_connect()? }\E/Packet::Connect => ()/'
	'KILL|rcon test inverted|s/\Qc == b"rcon"\E/c != b"rcon"/'
	'KILL|bad packet prints the token|s/\Q                s,\E\n\Q            );\E\n\Q        },\E/                c,\n            );\n        },/'
	# SVC_Ping
	'KILL|ping answered with A2A_NACK|s/\Qlet mut data = f().a2a_ack as c_char;\E/let mut data = f().a2a_nack as c_char;/'
	# SVC_Status
	'KILL|status not retokenized|s/\Q    Cmd_TokenizeString(c"status".as_ptr());\E\n//'
	'KILL|status redirected to a client|s/\Q        SV_BeginRedirect(h.rd_packet);\E\n\Q        CON_Printf(print_normal(), c"%s\n".as_ptr(), SvMainHw_Svs().add(h.svs_info));\E\n\Q\E/        SV_BeginRedirect(h.rd_packet - 1);\n        CON_Printf(print_normal(), c"%s\\n".as_ptr(), SvMainHw_Svs().add(h.svs_info));\n/'
	'KILL|serverinfo without its newline|s/\QCON_Printf(print_normal(), c"%s\E\\n\Q".as_ptr(), SvMainHw_Svs()\E/CON_Printf(print_normal(), c"%s".as_ptr(), SvMainHw_Svs()/'
	'KILL|spectators listed|s/\Q && int_at(cl, h.client_spectator) == 0\E//'
	'KILL|spectator test as 1|s/\Qint_at(cl, h.client_spectator) == 0\E/int_at(cl, h.client_spectator) != 1/'
	'KILL|connecting clients skipped|s/\Q(state == h.cs_connected || state == h.cs_spawned)\E/state == h.cs_spawned/'
	'KILL|zombies and odd states listed|s/\Q(state == h.cs_connected || state == h.cs_spawned)\E/state != 0/'
	'KILL|colors swapped|s/\Q                    top,\E\n\Q                    bottom,\E/                    bottom,\n                    top,/'
	'KILL|ping not computed|s/\Qlet ping = SV_CalcPing(cl);\E/let ping: c_int = 0;/'
	'KILL|status minutes divided as a double|s/\Qcvt_c_f64(since) \/ 60,\E/cvt_c_f64(since \/ 60.0),/'
	'KILL|status minutes in seconds|s/\Qcvt_c_f64(since) \/ 60,\E/cvt_c_f64(since),/'
	'KILL|status redirect left open|s/\Q    unsafe { SV_EndRedirect() };\E\n\Q\E//'
	# SV_CheckLog
	'KILL|the high-water mark inclusive|s/\Qsize > LOG_HIGHWATER\E/size >= LOG_HIGHWATER/'
	'KILL|ten minutes inclusive|s/\Qelapsed() > LOG_FLUSH\E/elapsed() >= LOG_FLUSH/'
	'KILL|an empty buffer swapped|s/\Q && size != 0)\E/)/'
	'KILL|the swap time not kept|s/\Q        *logtime() = SvMainHw_Realtime();\E\n//'
	'KILL|the sequence saturates|s/\Q(*seq).wrapping_add(1)\E/(*seq).saturating_add(1)/'
	'KILL|the new buffer not emptied|s/\Q            (*sz).cursize = 0;\E\n\Q\E//'
	'KILL|the old buffer emptied|s/\Q            sz = log_sizebuf(*seq);\E\n\Q            (*sz).cursize = 0;\E\n\Q\E/            (*sz).cursize = 0;\n            sz = log_sizebuf(*seq);\n/'
	'KILL|the other buffer tested|s/\Qlog_sizebuf(unsafe { *seq })\E/log_sizebuf(unsafe { (*seq).wrapping_add(1) })/'
	'KILL|the old sequence printed|s/\Qc"beginning fraglog sequence %i\E\\n\Q".as_ptr(), *seq);\E/c"beginning fraglog sequence %i\\n".as_ptr(), (*seq).wrapping_sub(1));/'
	# SVC_Log
	'KILL|a sequence taken from more arguments|s/\Qif Cmd_Argc() == 2 {\E/if Cmd_Argc() >= 2 {/'
	'KILL|NACK for the current sequence|s/\Qseq == (*logsequence()).wrapping_sub(1)\E/seq == *logsequence()/'
	'KILL|no fraglog file not NACKed|s/\Q || SvMainHw_FragLogFile().is_null()\E//'
	'KILL|NACK sent as ACK|s/\Qdata[0] = h.a2a_nack as c_char;\E/data[0] = h.a2a_ack as c_char;/'
	'KILL|sending printed as normal|s/\Qh.print_devel as c_uint,\E/print_normal(),/'
	'KILL|the current buffer sent|s/\Qlog_buf((*logsequence()).wrapping_sub(1))\E/log_buf(*logsequence())/'
	'KILL|room without the 64|s/\Q(h.max_datagram as usize + 64).min(LOG_DATA)\E/(h.max_datagram as usize).min(LOG_DATA)/'
	'KILL|the NUL not sent|s/\Q(strlen(data.as_ptr()) + 1) as c_int\E/strlen(data.as_ptr()) as c_int/'
	'KILL|stdlog without its newline|s/\Qc"stdlog %i\E\\n\Q"\E/c"stdlog %i"/'
	# Rcon_Validate
	'KILL|an empty password accepted|s/\Q    if unsafe { *password } == 0 {\E\n\Q        return 0;\E\n\Q    }\E\n\Q\E//'
	'KILL|the first character compared|s/\Qstrcmp(Cmd_Argv(1), password) != 0\E/*Cmd_Argv(1) != *password/'
	'KILL|the password from argv 2|s/\Qstrcmp(Cmd_Argv(1), password)\E/strcmp(Cmd_Argv(2), password)/'
	# SVC_RemoteCommand
	'KILL|a bad password answered outside the redirect|s/\Q            SV_BeginRedirect(h.rd_packet);\E\n\Q            CON_Printf(print_normal(), c"Bad rcon_password.\n".as_ptr());\E\n\Q\E/            CON_Printf(print_normal(), c"Bad rcon_password.\\n".as_ptr());\n            SV_BeginRedirect(h.rd_packet);\n/'
	'KILL|the packet printed from its fifth byte|s/\Q(*message).data.add(4)\E/(*message).data.add(5)/'
	'KILL|Rcon line without its newline|s/\Qc"Rcon from %s:\n%.*s\n"\E/c"Rcon from %s:\\n%.*s"/'
	'KILL|the command not redirected|s/\Q            SV_BeginRedirect(h.rd_packet);\E\n\Q\E//'
	'KILL|the password in the command|s/\Q        let mut i: c_int = 2;\E\n\Q\E/        let mut i: c_int = 1;\n/'
	'KILL|no separator|s/\Q            q_strlcat(remaining.as_mut_ptr(), c" ".as_ptr(), REMAINING);\E\n//'
	'KILL|the command one byte shorter|s/\Qq_strlcat(remaining.as_mut_ptr(), Cmd_Argv(i), REMAINING);\E/q_strlcat(remaining.as_mut_ptr(), Cmd_Argv(i), REMAINING - 1);/'
	'KILL|run as from a client|s/\Qexecute_string(remaining.as_ptr(), h.src_command)\E/execute_string(remaining.as_ptr(), h.src_command - 1)/'
	'KILL|the rcon redirect left open|s/\Q    unsafe { SV_EndRedirect() };\E\n\Q\E//'
)

printf '%s\n' "${mutants[@]}" | bash "$here/../packets/tests/mutate.sh" h3 "$@"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_hw slice H3 differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_main_hw.rs in turn, rebuilds the
# archive with sv_main_hw, runs run_h3_harness.sh without the coverage pass,
# and requires a MISMATCH -- a difference between the Rust and the C -- for
# every mutant except the ones marked EQUIVALENT, whose proofs are below, and
# the CONTROL, which only edits a comment and must survive.  The file is
# restored on exit.
#
#   bash engine/rust/sv_main_hw/tests/h3_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h3_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_hw.rs's slice H3 or the harness changes.  HARNESS_CASES sets
# the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.
#
# EQUIVALENT, with proofs:
#   * "ping tests swapped": `strcmp(c, "ping") == 0 || one_char_token(c,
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
crate="$(cd "$here/../.." && pwd)"
src="$crate/src/sv_main_hw.rs"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
orig="$work/sv_main_hw.rs.orig"
cp "$src" "$orig"
trap 'cp "$orig" "$src"' EXIT
export HARNESS_CASES="${HARNESS_CASES:-50000}"
export HARNESS_FAIL_FAST=1

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).  \Q...\E
# quotes the Rust; \x27 is a single quote.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q\/\/ skip the -1 marker\E/\/\/ skip the marker/'
	# SV_ConnectionlessPacket
	'KILL|the marker not skipped|s/\Q    MSG_ReadLong(); \/\/ skip the -1 marker\E\n//'
	'KILL|the line not tokenized|s/\QCmd_TokenizeString(s);\E/Cmd_TokenizeString(c"".as_ptr());/'
	'KILL|ping as a word dropped|s/\Qstrcmp(c, c"ping".as_ptr()) == 0 || one_char_token(c, h.a2a_ping)\E/one_char_token(c, h.a2a_ping)/'
	'KILL|A2A_PING dropped|s/\Qstrcmp(c, c"ping".as_ptr()) == 0 || one_char_token(c, h.a2a_ping)\E/strcmp(c, c"ping".as_ptr()) == 0/'
	'EQUIVALENT|ping tests swapped|s/\Qstrcmp(c, c"ping".as_ptr()) == 0 || one_char_token(c, h.a2a_ping)\E/one_char_token(c, h.a2a_ping) || strcmp(c, c"ping".as_ptr()) == 0/'
	'KILL|one-character token: newline not accepted|s/\Q(*c.add(1) == 0 || *c.add(1) == b\E\x27\\n\x27\Q as c_char)\E/(*c.add(1) == 0)/'
	'KILL|one-character token: second byte unchecked|s/\Q*c as c_int == ch && (*c.add(1) == 0 || *c.add(1) == b\E\x27\\n\x27\Q as c_char)\E/*c as c_int == ch/'
	'EQUIVALENT|one-character token: first byte unsigned|s/\Q*c as c_int == ch &&\E/*c as u8 as c_int == ch \&\&/'
	'KILL|A2A_ACK reworded|s/\Qc"A2A_ACK from %s\E\\n\Q"\E/c"A2A_ACK from %s"/'
	'KILL|echo one byte short|s/\QNET_SendPacket((*message).cursize,\E/NET_SendPacket((*message).cursize - 1,/'
	'KILL|echo for a one-character token only|s/\Q} else if *c as c_int == h.a2s_echo {\E/} else if one_char_token(c, h.a2s_echo) {/'
	'KILL|status by prefix|s/\Qstrcmp(c, c"status".as_ptr()) == 0\E/*c as u8 == b\x27s\x27/'
	'KILL|log not dispatched|s/\Q} else if strcmp(c, c"log".as_ptr()) == 0 {\E\n\Q        svc_log();\E/} else if false {\n        svc_log();/'
	'KILL|connect not dispatched|s/\Q        direct_connect()?;\E/        {}/'
	'KILL|rcon test inverted|s/\Qstrcmp(c, c"rcon".as_ptr()) == 0\E/strcmp(c, c"rcon".as_ptr()) != 0/'
	'KILL|bad packet prints the token|s/\QNET_AdrToString(net_from()),\E\n\Q            s,\E/NET_AdrToString(net_from()),\n            c,/'
	# SVC_Ping
	'KILL|ping answered with A2A_NACK|s/\Qlet mut data = f().a2a_ack as c_char;\E/let mut data = f().a2a_nack as c_char;/'
	# SVC_Status
	'KILL|status not retokenized|s/\Q    Cmd_TokenizeString(c"status".as_ptr());\E\n//'
	'KILL|status redirected to a client|s/\QSV_BeginRedirect(h.rd_packet);\E\n\Q    CON_Printf(print_normal(), c"%s\E\\n\Q"\E/SV_BeginRedirect(h.rd_packet - 1);\n    CON_Printf(print_normal(), c"%s\\n"/'
	'KILL|serverinfo without its newline|s/\QCON_Printf(print_normal(), c"%s\E\\n\Q".as_ptr(), SvMainHw_Svs()\E/CON_Printf(print_normal(), c"%s".as_ptr(), SvMainHw_Svs()/'
	'KILL|spectators listed|s/\Q && int_at(cl, h.client_spectator) == 0\E//'
	'KILL|spectator test as 1|s/\Qint_at(cl, h.client_spectator) == 0\E/int_at(cl, h.client_spectator) != 1/'
	'KILL|connecting clients skipped|s/\Q(state == h.cs_connected || state == h.cs_spawned)\E/state == h.cs_spawned/'
	'KILL|zombies and odd states listed|s/\Q(state == h.cs_connected || state == h.cs_spawned)\E/state != 0/'
	'KILL|colors swapped|s/\Q                top,\E\n\Q                bottom,\E/                bottom,\n                top,/'
	'KILL|ping not computed|s/\Qlet ping = SV_CalcPing(cl);\E/let ping: c_int = 0;/'
	'KILL|status minutes divided as a double|s/\Qcvt_c_f64(since) \/ 60,\E/cvt_c_f64(since \/ 60.0),/'
	'KILL|status minutes in seconds|s/\Qcvt_c_f64(since) \/ 60,\E/cvt_c_f64(since),/'
	'KILL|status redirect left open|s/\Q        i += 1;\E\n\Q    }\E\n\Q    SV_EndRedirect();\E/        i += 1;\n    }/'
	# SV_CheckLog
	'KILL|the high-water mark inclusive|s/\Q(*sz).cursize > LOG_HIGHWATER\E/(*sz).cursize >= LOG_HIGHWATER/'
	'KILL|ten minutes inclusive|s/\Q*logtime() > LOG_FLUSH as f64\E/*logtime() >= LOG_FLUSH as f64/'
	'KILL|an empty buffer swapped|s/\Q && (*sz).cursize != 0)\E/)/'
	'KILL|the swap time not kept|s/\Q        *logtime() = SvMainHw_Realtime();\E\n//'
	'KILL|the sequence saturates|s/\Q(*seq).wrapping_add(1)\E/(*seq).saturating_add(1)/'
	'KILL|the new buffer not emptied|s/\Q        sz = log_sizebuf(*seq);\E\n\Q        (*sz).cursize = 0;\E/        sz = log_sizebuf(*seq);/'
	'KILL|the old buffer emptied|s/\Q        sz = log_sizebuf(*seq);\E\n\Q        (*sz).cursize = 0;\E/        (*sz).cursize = 0;\n        sz = log_sizebuf(*seq);/'
	'KILL|the other buffer tested|s/\Qlet mut sz = log_sizebuf(*seq);\E/let mut sz = log_sizebuf((*seq).wrapping_add(1));/'
	'KILL|the old sequence printed|s/\Qc"beginning fraglog sequence %i\E\\n\Q".as_ptr(), *seq);\E/c"beginning fraglog sequence %i\\n".as_ptr(), (*seq).wrapping_sub(1));/'
	# SVC_Log
	'KILL|a sequence taken from more arguments|s/\Qif Cmd_Argc() == 2 {\E/if Cmd_Argc() >= 2 {/'
	'KILL|NACK for the current sequence|s/\Qif seq == (*logsequence()).wrapping_sub(1) ||\E/if seq == *logsequence() ||/'
	'KILL|no fraglog file not NACKed|s/\Q || SvMainHw_FragLogFile().is_null()\E//'
	'KILL|NACK sent as ACK|s/\Qdata[0] = h.a2a_nack as c_char;\E/data[0] = h.a2a_ack as c_char;/'
	'KILL|sending printed as normal|s/\Qh.print_devel as c_uint,\E/print_normal(),/'
	'KILL|the current buffer sent|s/\Qlog_buf((*logsequence()).wrapping_sub(1))\E/log_buf(*logsequence())/'
	'KILL|room without the 64|s/\Q(h.max_datagram as usize + 64).min(LOG_DATA)\E/(h.max_datagram as usize).min(LOG_DATA)/'
	'KILL|the NUL not sent|s/\Q(strlen(data.as_ptr()) + 1) as c_int\E/strlen(data.as_ptr()) as c_int/'
	'KILL|stdlog without its newline|s/\Qc"stdlog %i\E\\n\Q"\E/c"stdlog %i"/'
	# Rcon_Validate
	'KILL|an empty password accepted|s/\Q    if *password == 0 {\E\n\Q        return 0;\E\n\Q    }\E\n//'
	'KILL|the first character compared|s/\Qstrcmp(Cmd_Argv(1), password) != 0\E/*Cmd_Argv(1) != *password/'
	'KILL|the password from argv 2|s/\Qstrcmp(Cmd_Argv(1), password)\E/strcmp(Cmd_Argv(2), password)/'
	# SVC_RemoteCommand
	'KILL|a bad password answered outside the redirect|s/\Q        SV_BeginRedirect(h.rd_packet);\E\n\Q        CON_Printf(print_normal(), c"Bad rcon_password.\E\\n\Q".as_ptr());\E/        CON_Printf(print_normal(), c"Bad rcon_password.\\n".as_ptr());\n        SV_BeginRedirect(h.rd_packet);/'
	'KILL|the packet printed from its fifth byte|s/\Q(*message).data.add(4)\E/(*message).data.add(5)/'
	'KILL|Rcon line without its newline|s/\Qc"Rcon from %s:\E\\n\Q%s\E\\n\Q"\E/c"Rcon from %s:\\n%s"/'
	'KILL|the command not redirected|s/\Q        SV_BeginRedirect(h.rd_packet);\E\n\Q        let mut remaining\E/        let mut remaining/'
	'KILL|the password in the command|s/\Qlet mut i: c_int = 2;\E\n\Q        while i < Cmd_Argc() {\E/let mut i: c_int = 1;\n        while i < Cmd_Argc() {/'
	'KILL|no separator|s/\Q            q_strlcat(remaining.as_mut_ptr(), c" ".as_ptr(), REMAINING);\E\n//'
	'KILL|the command one byte shorter|s/\Qq_strlcat(remaining.as_mut_ptr(), Cmd_Argv(i), REMAINING);\E/q_strlcat(remaining.as_mut_ptr(), Cmd_Argv(i), REMAINING - 1);/'
	'KILL|run as from a client|s/\Qcrate::vm_call!(Cmd_ExecuteString, Cmd_TryExecuteString, remaining.as_ptr(), h.src_command)?;\E/crate::vm_call!(Cmd_ExecuteString, Cmd_TryExecuteString, remaining.as_ptr(), h.src_command - 1)?;/'
	'KILL|the rcon redirect left open|s/\Q    }\E\n\n\Q    SV_EndRedirect();\E\n\Q}\E/    }\n}/'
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
		--target-dir "$work/target" --features sv_main_hw >"$work/build.log" 2>&1; then
		cat "$work/build.log" >&2
		echo "BROKEN MUTANT #$n (does not compile): $name" >&2
		exit 2
	fi
	rc=0
	HARNESS_SKIP_COVERAGE=1 RUST_LIB="$lib" OUT="$work/run" \
		bash "$here/run_h3_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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
	EQUIVALENT:survived) echo "equivalent #$n: $name (survives; proof in the header)" ;;
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict ${why}" ;;
	esac
done
cp "$orig" "$src"
echo "mutants: ${#sel[@]} run, $killed killed, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"

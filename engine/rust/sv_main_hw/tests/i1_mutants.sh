#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_hw slice I1 differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_main_hw.rs in turn, rebuilds the
# archive with sv_main_hw, runs run_i1_harness.sh without the coverage pass,
# and requires a MISMATCH -- a difference between the Rust and the C -- for
# every mutant except the CONTROL, which only edits a comment and must
# survive.  The file is restored on exit.
#
#   bash engine/rust/sv_main_hw/tests/i1_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/i1_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_hw.rs's slice I1 or the harness changes.  HARNESS_CASES sets
# the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.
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

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH) or
# CONTROL (must survive).  \Q...\E quotes the Rust.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q    \/\/ count active users\E\n/    \/\/ count the active users\n/'
	# Master_Heartbeat: the time test
	'KILL|due at exactly HEARTBEAT_SECONDS refused|s/\Q*last_heartbeat() < HEARTBEAT_SECONDS as f64 {\E/*last_heartbeat() <= HEARTBEAT_SECONDS as f64 {/'
	'KILL|NaN taken for not due|s/\Qif SvMainHw_Realtime() - *last_heartbeat() < HEARTBEAT_SECONDS as f64 {\E/if !(SvMainHw_Realtime() - *last_heartbeat() >= HEARTBEAT_SECONDS as f64) {/'
	'KILL|the difference reversed|s/\Qif SvMainHw_Realtime() - *last_heartbeat() < HEARTBEAT_SECONDS\E/if *last_heartbeat() - SvMainHw_Realtime() < HEARTBEAT_SECONDS/'
	'KILL|the time not kept|s/\Q    *last_heartbeat() = SvMainHw_Realtime();\E\n//'
	'KILL|the time kept before the test|s/\Q    *last_heartbeat() = SvMainHw_Realtime();\E\n//; s/(\Q    let mut text = [0 as c_char; 32];\E\n)/$1    let rt0 = *last_heartbeat();\n    *last_heartbeat() = SvMainHw_Realtime();\n/; s/\QSvMainHw_Realtime() - *last_heartbeat() < HEARTBEAT_SECONDS\E/SvMainHw_Realtime() - rt0 < HEARTBEAT_SECONDS/'
	# Master_Heartbeat: the count and the text
	'KILL|only the spawned counted|s/\Qif state == h.cs_connected || state == h.cs_spawned {\E/if state == h.cs_spawned {/'
	'KILL|odd states counted active|s/\Qif state == h.cs_connected || state == h.cs_spawned {\E/if state as c_uint >= h.cs_connected as c_uint {/'
	'KILL|the count a slot short|s/(\Q    let mut active: c_int = 0;\E\n\Q    let mut i: c_int = 0;\E\n)\Q    while i < h.max_clients {\E/$1    while i < h.max_clients - 1 {/'
	'KILL|the sequence not counted|s/\Q    *sequence = (*sequence).wrapping_add(1);\E\n//'
	'KILL|the sequence saturates|s/\Q*sequence = (*sequence).wrapping_add(1);\E/*sequence = (*sequence).saturating_add(1);/'
	'KILL|the sequence counted after the text|s/\Q    *sequence = (*sequence).wrapping_add(1);\E\n//; s/(\Q        active,\E\n\Q    );\E\n)/$1    *sequence = (*sequence).wrapping_add(1);\n/'
	'KILL|the sequence and the count swapped|s/\Q        *sequence,\E\n\Q        active,\E/        active,\n        *sequence,/'
	'KILL|the text sent with its NUL|s/\QNET_SendPacket(strlen(text.as_ptr()) as c_int,\E/NET_SendPacket(strlen(text.as_ptr()) as c_int + 1,/'
	'KILL|the text cut to 12 bytes|s/\Q        text.len(),\E/        12,/'
	# Master_Heartbeat: the masters
	'KILL|the heartbeat stops at the first master without a port|s/(\Q            NET_SendPacket(strlen(text.as_ptr()) as c_int, text.as_mut_ptr().cast(), adr);\E\n\Q        }\E)/$1 else {\n            break;\n        }/'
	'KILL|the heartbeat skips the last master|s/\Q    while i < h.max_masters {\E(\n\Q        let adr = master_adr(i);\E\n\Q        if master_port(adr) != 0 {\E\n\Q            CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));\E\n\Q            NET_SendPacket(strlen\E)/    while i < h.max_masters - 1 {$1/'
	'KILL|the heartbeat not printed|s/\Q            CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));\E\n(\Q            NET_SendPacket(strlen\E)/$1/'
	'KILL|the heartbeat to masters by ip|s/\Q        if master_port(adr) != 0 {\E(\n\Q            CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));\E\n\Q            NET_SendPacket(strlen\E)/        if (*adr).ip[0] != 0 {$1/'
	# Master_Shutdown
	'KILL|the shutdown sends 4 bytes|s/\QNET_SendPacket(3, text.as_mut_ptr().cast(), adr);\E/NET_SendPacket(4, text.as_mut_ptr().cast(), adr);/'
	'KILL|the shutdown says heartbeat|s/\Q[h.s2m_shutdown as c_char,\E/[h.s2m_heartbeat as c_char,/'
	'KILL|the shutdown stops at the first master without a port|s/(\Q            NET_SendPacket(3, text.as_mut_ptr().cast(), adr);\E\n\Q        }\E)/$1 else {\n            break;\n        }/'
	'KILL|the shutdown not printed|s/\Q            \/\/ "heartbeat", as the C prints it\E\n\Q            CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));\E\n//'
	'KILL|the masters not told|s/\Q    master_shutdown();\E\n//'
	'KILL|the masters told after the logs|s/\Q    master_shutdown();\E\n//; s/(\Q    NET_Shutdown();\E\n)/    master_shutdown();\n$1/'
	# SV_FinalMessage
	'KILL|net_message not cleared|s/\Q    SZ_Clear(msg);\E\n//'
	'KILL|the print at PRINT_NORMAL|s/\QMSG_WriteByte(msg, h.print_high);\E/MSG_WriteByte(msg, h.print_normal);/'
	'KILL|no disconnect|s/\Q    MSG_WriteByte(msg, h.msg_disconnect);\E\n//'
	'KILL|the transmit test signed|s/\Qif int_at(cl, h.client_state) as c_uint >= h.cs_spawned as c_uint {\E/if int_at(cl, h.client_state) >= h.cs_spawned {/'
	'KILL|only cs_spawned transmitted|s/\Qif int_at(cl, h.client_state) as c_uint >= h.cs_spawned as c_uint {\E/if int_at(cl, h.client_state) == h.cs_spawned {/'
	'KILL|connected clients transmitted|s/\Qif int_at(cl, h.client_state) as c_uint >= h.cs_spawned as c_uint {\E/if int_at(cl, h.client_state) as c_uint >= h.cs_connected as c_uint {/'
	'KILL|cursize read before the loop|s/(\Q    MSG_WriteByte(msg, h.msg_disconnect);\E\n)/$1    let size0 = (*msg).cursize;\n/; s/\QNetchan_Transmit(cl.add(h.client_netchan), (*msg).cursize, (*msg).data);\E/Netchan_Transmit(cl.add(h.client_netchan), size0, (*msg).data);/'
	'KILL|the whole buffer transmitted|s/\QNetchan_Transmit(cl.add(h.client_netchan), (*msg).cursize, (*msg).data);\E/Netchan_Transmit(cl.add(h.client_netchan), (*msg).maxsize, (*msg).data);/'
	# SV_Shutdown
	'KILL|the fraglog branch clears sv_fraglogfile|s/\Q        \/\/ sv_logfile, not sv_fraglogfile: kept as the C does\E\n\Q        *logfile = core::ptr::null_mut();\E/        extern "C" {\n            static mut sv_fraglogfile: *mut CFile;\n        }\n        *(\&raw mut sv_fraglogfile) = core::ptr::null_mut();/'
	'KILL|the fraglog branch clears nothing|s/\Q        \/\/ sv_logfile, not sv_fraglogfile: kept as the C does\E\n\Q        *logfile = core::ptr::null_mut();\E\n//'
	'KILL|sv_logfile left open|s/\Q        fclose(*logfile);\E\n//'
	'KILL|sv_logfile not cleared|s/(\Q        fclose(*logfile);\E\n)\Q        *logfile = core::ptr::null_mut();\E\n/$1/'
	'KILL|the fraglog left open|s/\Q        fclose(SvMainHw_FragLogFile());\E\n//'
	'KILL|sv_fraglogfile read before the masters|s/\Q    master_shutdown();\E\n/    let frag0 = SvMainHw_FragLogFile();\n    master_shutdown();\n/; s/\Qif !SvMainHw_FragLogFile().is_null() {\E/if !frag0.is_null() {/'
	'KILL|the network left up|s/\Q    NET_Shutdown();\E\n//'
	'KILL|the network down before the logs|s/\Q    NET_Shutdown();\E\n//; s/(\Q    master_shutdown();\E\n)/$1    NET_Shutdown();\n/'
	# SV_InitNet
	'KILL|another default port|s/\Q    let mut port = h.port_server;\E/    let mut port = h.port_server + 1;/'
	'KILL|-port taken only before two more words|s/\Qp < SvMainHw_Argc().wrapping_sub(1)\E/p < SvMainHw_Argc().wrapping_sub(2)/'
	'KILL|argc read before COM_CheckParm|s/(\Q    let mut port = h.port_server;\E\n)/$1    let argc0 = SvMainHw_Argc();\n/; s/\Qp < SvMainHw_Argc().wrapping_sub(1)\E/p < argc0.wrapping_sub(1)/'
	'KILL|the port read from -port itself|s/\Q*SvMainHw_Argv().offset(p as isize + 1)\E/*SvMainHw_Argv().offset(p as isize)/'
	'KILL|the port not printed|s/\Q        CON_Printf(print_normal(), c"Port: %i\n".as_ptr(), port);\E\n//'
	'KILL|the channels before the socket|s/\Q    NET_Init(port);\E\n\n\Q    Netchan_Init();\E\n/    Netchan_Init();\n    NET_Init(port);\n/'
	'KILL|the first heartbeat not at once|s/\Q    *last_heartbeat() = -99999.0;\E[^\n]*\n//'
	'KILL|last_heartbeat set before NET_Init|s/\Q    *last_heartbeat() = -99999.0;\E[^\n]*\n//; s/(\Q    NET_Init(port);\E\n)/    *last_heartbeat() = -99999.0;\n$1/'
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
		bash "$here/run_i1_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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

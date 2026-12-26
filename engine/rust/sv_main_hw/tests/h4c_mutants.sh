#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_hw slice H4c differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_main_hw.rs in turn, rebuilds the
# archive with sv_main_hw, runs run_h4c_harness.sh without the coverage pass,
# and requires a MISMATCH -- a difference between the Rust and the C -- for
# every mutant except the ones marked EQUIVALENT, whose proofs are below, and
# the CONTROL, which only edits a comment and must survive.  The file is
# restored on exit.
#
#   bash engine/rust/sv_main_hw/tests/h4c_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h4c_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_hw.rs's slice H4c or the harness changes.  HARNESS_CASES sets
# the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.
#
# EQUIVALENT, with proofs:
#   * "start as a local": SV_Frame's start written to a local instead of the
#     static START.  The C's `start' is written at the top of every call and
#     read only later in the same call (by the idle and the active sums); no
#     callee can name a function-local static, and the frame is not
#     reentrant, so a local holds the same value at every read.
#
# Killed only by the snapshot the rand stub logs: "rand after the times"
# (nothing else runs between the call and the two additions).
#
# Killed only through the stubs changing what the C reads after them:
# "the zombie state read before the channel" (Netchan_Process's stub moves
# the client to or from cs_zombie), "active read before the calls" and
# "count read before the calls" (the frame stubs add to active and set count
# to STATFRAMES - 1).
#
# Killed only by the timing sums, the -ffast-math kind: "idle summed as
# -ffast-math sums it" and "active summed as -ffast-math sums it".  They
# prove the harness holds the port to the IEEE reading of the source, bit
# for bit, where the engine's own build of the C does not.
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

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).  \Q...\E
# quotes the Rust.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q    \/\/ get packets\E\n/    \/\/ read the packets\n/'
	# SV_ReadPackets: the filter
	'KILL|the ban not sent|s/\Q            SV_SendBan();\E[^\n]*\n//'
	'KILL|a banned packet read on|s/(\Q            SV_SendBan();\E[^\n]*\n)\Q            continue;\E\n/$1/'
	'KILL|the filter result taken as 1 only|s/\Qif SV_FilterPacket() != 0 {\E/if SV_FilterPacket() == 1 {/'
	# SV_ReadPackets: the connectionless test
	'KILL|connectionless by the first byte|s/\Q(*message).data.cast::<c_int>().read_unaligned() == -1\E/*(*message).data == 0xff/'
	'KILL|connectionless only from 4 bytes|s/\Qif (*message).data.cast::<c_int>().read_unaligned() == -1 {\E/if (*message).cursize >= 4 \&\& (*message).data.cast::<c_int>().read_unaligned() == -1 {/'
	'KILL|a connectionless packet searched for a client too|s/(\Q            connectionless_packet()?;\E\n)\Q            continue;\E\n/$1/'
	'KILL|the reading stops at a short packet|s/\Qwhile NET_GetPacket() != 0 {\E/while NET_GetPacket() > 3 {/'
	# SV_ReadPackets: the client search
	'KILL|free slots searched|s/\Q            if int_at(cl, h.client_state) == h.cs_free {\E\n\Q                continue;\E\n\Q            }\E\n//'
	'KILL|zombies skipped in the search|s/\Q            if int_at(cl, h.client_state) == h.cs_free {\E/            if int_at(cl, h.client_state) == h.cs_free || int_at(cl, h.client_state) == h.cs_zombie {/'
	'KILL|the addresses swapped|s/\QNET_CompareAdr(net_from(), cl.add(h.client_netchan_remote_address).cast::<NetAdrC>())\E/NET_CompareAdr(cl.add(h.client_netchan_remote_address).cast::<NetAdrC>(), net_from())/'
	'KILL|the search goes on past a match|s/\Q            }\E\n\Q            break;\E\n\Q        }\E\n\n\Q        \/\/ a packet not\E/            }\n        }\n\n        \/\/ a packet not/'
	'KILL|the search stops only at an accepted packet|s/\Q                    crate::vm_call!(SV_ExecuteClientMessage, SV_TryExecuteClientMessage, cl)?;\E\n\Q                }\E\n\Q            }\E\n\Q            break;\E\n/                    crate::vm_call!(SV_ExecuteClientMessage, SV_TryExecuteClientMessage, cl)?;\n                }\n                break;\n            }\n/'
	'KILL|the search a slot short|s/\Qwhile i < h.max_clients {\E(\n\Q            let cl = clients.add(i as usize * h.client_size);\E)/while i < h.max_clients - 1 {$1/'
	# SV_ReadPackets: an accepted packet
	'KILL|packets not counted|s/\Q                *packets = (*packets).wrapping_add(1);\E\n//'
	'KILL|packets saturate|s/\Q*packets = (*packets).wrapping_add(1);\E/*packets = (*packets).saturating_add(1);/'
	'KILL|send_message not set|s/\Q                *cl.add(h.client_send_message).cast::<c_int>() = 1;\E[^\n]*\n//'
	'KILL|send_message 2|s/\Q*cl.add(h.client_send_message).cast::<c_int>() = 1;\E/*cl.add(h.client_send_message).cast::<c_int>() = 2;/'
	'KILL|send_message set before the channel|s/\Q                *cl.add(h.client_send_message).cast::<c_int>() = 1;\E[^\n]*\n//; s/(\Q            if Netchan_Process(\E)/            *cl.add(h.client_send_message).cast::<c_int>() = 1;\n$1/'
	'KILL|the zombie state read before the channel|s/(\Q            if Netchan_Process(\E)/            let st0 = int_at(cl, h.client_state);\n$1/; s/\Qif int_at(cl, h.client_state) != h.cs_zombie {\E/if st0 != h.cs_zombie {/'
	'KILL|zombies executed|s/\Q                if int_at(cl, h.client_state) != h.cs_zombie {\E\n\Q                    crate::vm_call!(SV_ExecuteClientMessage, SV_TryExecuteClientMessage, cl)?;\E\n\Q                }\E/                crate::vm_call!(SV_ExecuteClientMessage, SV_TryExecuteClientMessage, cl)?;/'
	# SV_Frame: the start and the times
	'KILL|idle summed as -ffast-math sums it|s/\Q*idle += START - END;\E/*idle = (*idle - END) + START;/'
	'KILL|idle from the last start|s/\Q    START = Sys_DoubleTime();\E\n(\Q    let idle = stats_at::<f64>(h.stats_idle);\E\n\Q    *idle += START - END;\E\n)/$1    START = Sys_DoubleTime();\n/'
	'EQUIVALENT|start as a local|s/\Q    START = Sys_DoubleTime();\E/    let start = Sys_DoubleTime();/; s/\Q*idle += START - END;\E/*idle += start - END;/; s/\Q*active += END - START;\E/*active += END - start;/'
	'KILL|rand not called|s/\Q    rand();\E\n//'
	'KILL|rand after the times|s/\Q    rand();\E\n//; s/(\Q    *SvMainHw_SvTimeAddr() += time as f64;\E\n)/$1    rand();\n/'
	'KILL|realtime advanced in float|s/\Q*SvMainHw_RealtimeAddr() += time as f64;\E/*SvMainHw_RealtimeAddr() = (*SvMainHw_RealtimeAddr() as f32 + time) as f64;/'
	'KILL|sv.time not advanced|s/\Q    *SvMainHw_SvTimeAddr() += time as f64;\E\n//'
	'KILL|realtime advanced after the timeouts|s/\Q    *SvMainHw_RealtimeAddr() += time as f64;\E\n//; s/(\Q    check_timeouts()?;\E\n)/$1    *SvMainHw_RealtimeAddr() += time as f64;\n/'
	# SV_Frame: the order of the calls
	'KILL|the log before the timeouts|s/\Q    check_timeouts()?;\E\n/    SV_CheckLog();\n/; s/\Q    SV_CheckLog();\E\n(\n\Q    \/\/ move autonomous\E)/    check_timeouts()?;\n$1/'
	'KILL|physics after the packets|s/\Q    crate::vm_call!(SV_Physics, Phys_TryPhysicsHw)?;\E\n//; s/(\Q    sv_read_packets()?;\E\n)/$1    crate::vm_call!(SV_Physics, Phys_TryPhysicsHw)?;\n/'
	'KILL|no packets read|s/\Q    sv_read_packets()?;\E\n//'
	'KILL|the terminal read after Cbuf_Execute|s/\Q    SV_GetConsoleCommands();\E\n//; s/(\Q    crate::vm_call!(Cbuf_Execute, Cbuf_TryExecute)?;\E\n)/$1    SV_GetConsoleCommands();\n/'
	'KILL|needpass after the replies|s/\Q    SV_CheckVars();\E\n//; s/(\Q    crate::vm_call!(SV_SendClientMessages, SV_TrySendClientMessages)?;\E\n)/$1    SV_CheckVars();\n/'
	'KILL|no timeouts|s/\Q    check_timeouts()?;\E\n//'
	'KILL|no heartbeat|s/\Q    Master_Heartbeat();\E\n//'
	'KILL|the end taken before the heartbeat|s/\Q    END = Sys_DoubleTime();\E\n//; s/(\Q    Master_Heartbeat();\E\n)/    END = Sys_DoubleTime();\n$1/'
	# SV_Frame: the statistics
	'KILL|active summed as -ffast-math sums it|s/\Q*active += END - START;\E/*active = (*active - START) + END;/'
	'KILL|the end not kept|s/(\Q    *active += END - START;\E\n)/$1    END = START;\n/'
	'KILL|active read before the calls|s/(\Q    rand();\E\n)/$1    let active0 = *stats_at::<f64>(h.stats_active);\n/; s/\Q    *active += END - START;\E/    *active = active0 + (END - START);/'
	'KILL|count read before the calls|s/(\Q    rand();\E\n)/$1    let count0 = *stats_at::<c_int>(h.stats_count);\n/; s/\Q    *count = (*count).wrapping_add(1);\E/    *count = count0.wrapping_add(1);/'
	'KILL|count saturates|s/\Q*count = (*count).wrapping_add(1);\E/*count = (*count).saturating_add(1);/'
	'KILL|the latch at or past STATFRAMES|s/\Qif *count == h.statframes {\E/if *count >= h.statframes {/'
	'KILL|the latch before the active sum|s/\Q    let active = stats_at::<f64>(h.stats_active);\E\n\Q    *active += END - START;\E\n//; s/(\Q        *stats_at::<c_int>(h.stats_count) = 0;\E\n\Q    }\E\n)/$1    let active = stats_at::<f64>(h.stats_active);\n    *active += END - START;\n/'
	'KILL|latched_active from idle|s/\Q*stats_at::<f64>(h.stats_latched_active) = *stats_at::<f64>(h.stats_active);\E/*stats_at::<f64>(h.stats_latched_active) = *stats_at::<f64>(h.stats_idle);/'
	'KILL|idle not latched|s/\Q        *stats_at::<f64>(h.stats_latched_idle) = *stats_at::<f64>(h.stats_idle);\E\n//'
	'KILL|packets not latched|s/\Q        *stats_at::<c_int>(h.stats_latched_packets) = *stats_at::<c_int>(h.stats_packets);\E\n//'
	'KILL|active not cleared|s/\Q        *stats_at::<f64>(h.stats_active) = 0.0;\E\n//'
	'KILL|idle not cleared|s/\Q        *stats_at::<f64>(h.stats_idle) = 0.0;\E\n//'
	'KILL|packets not cleared|s/\Q        *stats_at::<c_int>(h.stats_packets) = 0;\E\n//'
	'KILL|count not cleared|s/\Q        *stats_at::<c_int>(h.stats_count) = 0;\E\n//'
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
		bash "$here/run_h4c_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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

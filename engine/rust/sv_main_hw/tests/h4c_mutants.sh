#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# H4C: require a replay mismatch for every KILL, survival for
# equivalents and the comment control. Only a private copy is mutated.
#
#   bash engine/rust/sv_main_hw/tests/h4c_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h4c_mutants.sh 12 30      # mutants 12 and 30
#
# Run under nix develop .#rust-harness. HARNESS_CASES selects a prefix
# in batches of 250 (default 50000).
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

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).  \Q...\E
# quotes the Rust.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q    \/\/ get packets\E\n/    \/\/ read the packets\n/'
	# SV_ReadPackets: the filter
	'KILL|the ban not sent|s/\Q            unsafe { SV_SendBan() }; \/\/ tell them we aren'"'"'t listening...\E\n\Q\E//'
	'KILL|a banned packet read on|s/\Q            unsafe { SV_SendBan() }; \/\/ tell them we aren'"'"'t listening...\E\n\Q            continue;\E\n\Q\E/            unsafe { SV_SendBan() }; \/\/ tell them we aren'"'"'t listening...\n/'
	'KILL|the filter result taken as 1 only|s/\Qif unsafe { SV_FilterPacket() } != 0\E/if unsafe { SV_FilterPacket() } == 1/'
	# SV_ReadPackets: the connectionless test
	'KILL|connectionless by the first byte|s/\Qif unsafe { (*message).data.cast::<c_int>().read_unaligned() } == -1 {\E/if unsafe { *(*message).data == 0xff } {/'
	'KILL|connectionless only from 4 bytes|s/\Qif unsafe { (*message).data.cast::<c_int>().read_unaligned() } == -1 {\E/if unsafe { (*message).cursize >= 4 && (*message).data.cast::<c_int>().read_unaligned() == -1 } {/'
	'KILL|a connectionless packet searched for a client too|s/\Q            unsafe { connectionless_packet() }?;\E\n\Q            continue;\E\n\Q\E/            unsafe { connectionless_packet() }?;\n/'
	'KILL|the reading stops at a short packet|s/\Qwhile unsafe { NET_GetPacket() } != 0\E/while unsafe { NET_GetPacket() } > 3/'
	# SV_ReadPackets: the client search
	'KILL|free slots searched|s/\Q            if unsafe { int_at(cl, h.client_state) } == h.cs_free {\E\n\Q                continue;\E\n\Q            }\E\n\Q\E//'
	'KILL|zombies skipped in the search|s/\Q            if unsafe { int_at(cl, h.client_state) } == h.cs_free {\E\n\Q\E/            if unsafe { int_at(cl, h.client_state) } == h.cs_free || unsafe { int_at(cl, h.client_state) } == h.cs_zombie {\n/'
	'KILL|the addresses swapped|s/\QNET_CompareAdr(net_from(), cl.add(h.client_netchan_remote_address).cast::<NetAdrC>())\E/NET_CompareAdr(cl.add(h.client_netchan_remote_address).cast::<NetAdrC>(), net_from())/'
	'KILL|the search goes on past a match|s/\Q            }\E\n\Q            break;\E\n\Q        }\E\n\n\Q        \/\/ a packet not\E/            }\n        }\n\n        \/\/ a packet not/'
	'KILL|the search stops only at an accepted packet|s/\Q                    unsafe { execute_client_message(cl) }?;\E\n\Q                }\E\n\Q            }\E\n\Q            break;\E\n\Q\E/                    unsafe { execute_client_message(cl) }?;\n                }\n                break;\n            }\n/'
	'KILL|the search a slot short|s/\Q        while i < h.max_clients {\E\n\Q            let cl = clients.wrapping_add(i as usize * h.client_size);\E\n\Q\E/        while i < h.max_clients - 1 {\n            let cl = clients.wrapping_add(i as usize * h.client_size);\n/'
	# SV_ReadPackets: an accepted packet
	'KILL|packets not counted|s/\Q                *packets = (*packets).wrapping_add(1);\E\n//'
	'KILL|packets saturate|s/\Q*packets = (*packets).wrapping_add(1);\E/*packets = (*packets).saturating_add(1);/'
	'KILL|send_message not set|s/\Q                *cl.add(h.client_send_message).cast::<c_int>() = 1;\E[^\n]*\n//'
	'KILL|send_message 2|s/\Q*cl.add(h.client_send_message).cast::<c_int>() = 1;\E/*cl.add(h.client_send_message).cast::<c_int>() = 2;/'
	'KILL|send_message set before the channel|s/\Q                    *cl.add(h.client_send_message).cast::<c_int>() = 1; \/\/ reply at end of frame\E\n\Q\E//; s/\Q            if unsafe { Netchan_Process(cl.add(h.client_netchan).cast()) } != 0 {\E\n\Q\E/            unsafe { *cl.add(h.client_send_message).cast::<c_int>() = 1 };\n            if unsafe { Netchan_Process(cl.add(h.client_netchan).cast()) } != 0 {\n/'
	'KILL|the zombie state read before the channel|s/\Q            if unsafe { Netchan_Process(cl.add(h.client_netchan).cast()) } != 0 {\E\n\Q\E/            let st0 = unsafe { int_at(cl, h.client_state) };\n            if unsafe { Netchan_Process(cl.add(h.client_netchan).cast()) } != 0 {\n/; s/\Q                if unsafe { int_at(cl, h.client_state) } != h.cs_zombie {\E\n\Q\E/                if st0 != h.cs_zombie {\n/'
	'KILL|zombies executed|s/\Q                if unsafe { int_at(cl, h.client_state) } != h.cs_zombie {\E\n\Q                    \/\/ SAFETY: The accepted packet belongs to this non-zombie\E\n\Q                    \/\/ slot; no client borrow survives the VM call.\E\n\Q                    unsafe { execute_client_message(cl) }?;\E\n\Q                }\E\n\Q\E/                    \/\/ SAFETY: The accepted packet belongs to this non-zombie\n                    \/\/ slot; no client borrow survives the VM call.\n                    unsafe { execute_client_message(cl) }?;\n/'
	# SV_Frame: the start and the times
	'KILL|idle summed as -ffast-math sums it|s/\Q*idle += START - END;\E/*idle = (*idle - END) + START;/'
	'KILL|idle from the last start|s/\Q        START = Sys_DoubleTime();\E\n\Q        let idle = stats_at::<f64>(h.stats_idle);\E\n\Q        *idle += START - END;\E\n\Q\E/        let idle = stats_at::<f64>(h.stats_idle);\n        *idle += START - END;\n        START = Sys_DoubleTime();\n/'
	'EQUIVALENT|start as a local|s/\Q        START = Sys_DoubleTime();\E\n\Q\E/        let start = Sys_DoubleTime();\n/; s/\Q        *idle += START - END;\E\n\Q\E\n\Q    }\E\n\Q\E/        *idle += start - END;\n        start\n    };\n/; s/\Q    \/\/ SAFETY: The frame owns the timing statics and target idle accumulator.\E\n\Q    \/\/ The initial END is zero, as for the C static.\E\n\Q    unsafe {\E\n\Q\E/    \/\/ SAFETY: The frame owns the timing statics and target idle accumulator.\n    \/\/ The initial END is zero, as for the C static.\n    let start = unsafe {\n/; s/\Q        *active += END - START;\E\n\Q\E/        *active += END - start;\n/'
	'KILL|rand not called|s/\Q    unsafe { rand() };\E\n\Q\E//'
	'KILL|rand after the times|s/\Q    unsafe { rand() };\E\n\Q\E//; s/\Q        *SvMainHw_SvTimeAddr() += time as f64;\E\n\Q\E/        *SvMainHw_SvTimeAddr() += time as f64;\n        rand();\n/'
	'KILL|realtime advanced in float|s/\Q*SvMainHw_RealtimeAddr() += time as f64;\E/*SvMainHw_RealtimeAddr() = (*SvMainHw_RealtimeAddr() as f32 + time) as f64;/'
	'KILL|sv.time not advanced|s/\Q    *SvMainHw_SvTimeAddr() += time as f64;\E\n//'
	'KILL|realtime advanced after the timeouts|s/\Q        *SvMainHw_RealtimeAddr() += time as f64;\E\n\Q\E//; s/\Q    unsafe { check_timeouts() }?;\E\n\Q\E/    unsafe { check_timeouts() }?;\n    unsafe { *SvMainHw_RealtimeAddr() += time as f64 };\n/'
	# SV_Frame: the order of the calls
	'KILL|the log before the timeouts|s/\Q    unsafe { check_timeouts() }?;\E\n\Q\E/    unsafe { SV_CheckLog() };\n/; s/\Q    unsafe { SV_CheckLog() };\E\n\Q\E\n\Q    \/\/ move autonomous things around if enough time has passed\E\n\Q\E/    unsafe { check_timeouts() }?;\n\n    \/\/ move autonomous things around if enough time has passed\n/'
	'KILL|physics after the packets|s/\Q    unsafe { physics_frame_hw() }?;\E\n\Q\E//; s/\Q    unsafe { sv_read_packets() }?;\E\n\Q\E/    unsafe { sv_read_packets() }?;\n    unsafe { physics_frame_hw() }?;\n/'
	'KILL|no packets read|s/\Q    unsafe { sv_read_packets() }?;\E\n\Q\E//'
	'KILL|the terminal read after Cbuf_Execute|s/\Q    unsafe { SV_GetConsoleCommands() };\E\n\Q\E//; s/\Q    unsafe { execute_buffer() }?;\E\n\Q\E/    unsafe { execute_buffer() }?;\n    unsafe { SV_GetConsoleCommands() };\n/'
	'KILL|needpass after the replies|s/\Q    unsafe { SV_CheckVars() };\E\n\Q\E//; s/\Q    unsafe { send_client_messages() }?;\E\n\Q\E/    unsafe { send_client_messages() }?;\n    unsafe { SV_CheckVars() };\n/'
	'KILL|no timeouts|s/\Q    unsafe { check_timeouts() }?;\E\n\Q\E//'
	'KILL|no heartbeat|s/\Q    unsafe { Master_Heartbeat() };\E\n\Q\E//'
	'KILL|the end taken before the heartbeat|s/\Q        END = Sys_DoubleTime();\E\n\Q\E//; s/\Q    unsafe { Master_Heartbeat() };\E\n\Q\E/    unsafe { END = Sys_DoubleTime() };\n    unsafe { Master_Heartbeat() };\n/'
	# SV_Frame: the statistics
	'KILL|active summed as -ffast-math sums it|s/\Q*active += END - START;\E/*active = (*active - START) + END;/'
	'KILL|the end not kept|s/(\Q    *active += END - START;\E\n)/$1    END = START;\n/'
	'KILL|active read before the calls|s/\Q    unsafe { rand() };\E\n\Q\E/    unsafe { rand() };\n    let active0 = unsafe { *stats_at::<f64>(h.stats_active) };\n/; s/\Q        *active += END - START;\E\n\Q\E/        *active = active0 + (END - START);\n/'
	'KILL|count read before the calls|s/\Q    unsafe { rand() };\E\n\Q\E/    unsafe { rand() };\n    let count0 = unsafe { *stats_at::<c_int>(h.stats_count) };\n/; s/\Q        *count = (*count).wrapping_add(1);\E\n\Q\E/        *count = count0.wrapping_add(1);\n/'
	'KILL|count saturates|s/\Q*count = (*count).wrapping_add(1);\E/*count = (*count).saturating_add(1);/'
	'KILL|the latch at or past STATFRAMES|s/\Qif count == h.statframes {\E/if count >= h.statframes {/'
	'KILL|the latch before the active sum|s/\Q        let active = stats_at::<f64>(h.stats_active);\E\n\Q        *active += END - START;\E\n\Q\E//; s/\Q            *stats_at::<c_int>(h.stats_count) = 0;\E\n\Q        }\E\n\Q    }\E\n\Q\E/            *stats_at::<c_int>(h.stats_count) = 0;\n        }\n    }\n    unsafe { *stats_at::<f64>(h.stats_active) += END - START };\n/'
	'KILL|latched_active from idle|s/\Q*stats_at::<f64>(h.stats_latched_active) = *stats_at::<f64>(h.stats_active);\E/*stats_at::<f64>(h.stats_latched_active) = *stats_at::<f64>(h.stats_idle);/'
	'KILL|idle not latched|s/\Q        *stats_at::<f64>(h.stats_latched_idle) = *stats_at::<f64>(h.stats_idle);\E\n//'
	'KILL|packets not latched|s/\Q        *stats_at::<c_int>(h.stats_latched_packets) = *stats_at::<c_int>(h.stats_packets);\E\n//'
	'KILL|active not cleared|s/\Q        *stats_at::<f64>(h.stats_active) = 0.0;\E\n//'
	'KILL|idle not cleared|s/\Q        *stats_at::<f64>(h.stats_idle) = 0.0;\E\n//'
	'KILL|packets not cleared|s/\Q        *stats_at::<c_int>(h.stats_packets) = 0;\E\n//'
	'KILL|count not cleared|s/\Q        *stats_at::<c_int>(h.stats_count) = 0;\E\n//'
)

exec bash "$here/../clients/tests/mutants.sh" h4c "$@" -- "${mutants[@]}"

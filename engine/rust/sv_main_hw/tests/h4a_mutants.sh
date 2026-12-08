#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_hw slice H4a differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_main_hw.rs in turn, rebuilds the
# archive with sv_main_hw, runs run_h4a_harness.sh without the coverage pass,
# and requires a MISMATCH -- a difference between the Rust and the C -- for
# every mutant except the ones marked EQUIVALENT, whose proofs are below, and
# the CONTROL, which only edits a comment and must survive.  The file is
# restored on exit.
#
#   bash engine/rust/sv_main_hw/tests/h4a_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h4a_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_hw.rs's slice H4a or the harness changes.  HARNESS_CASES sets
# the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.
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
	'CONTROL|a comment changes|s/\Q\/\/ become free in a few seconds\E/\/\/ becomes free soon/'
	# SV_DropClient: the disconnect
	'KILL|the disconnect not written|s/\Q    MSG_WriteByte(drop.add(h.client_netchan_message).cast::<SizeBufC>(), h.msg_disconnect);\E\n//'
	'KILL|the disconnect to everyone|s/\QMSG_WriteByte(drop.add(h.client_netchan_message).cast::<SizeBufC>(), h.msg_disconnect)\E/MSG_WriteByte(SvMainHw_ReliableDatagram(), h.msg_disconnect)/'
	'KILL|the wrong svc|s/\Qcast::<SizeBufC>(), h.msg_disconnect)\E/cast::<SizeBufC>(), h.msg_disconnect + 1)/'
	# SV_DropClient: the progs
	'KILL|connected clients run the progs|s/\Qif int_at(drop, h.client_state) == h.cs_spawned {\E/if int_at(drop, h.client_state) >= h.cs_connected {/'
	'KILL|spectator 1 alone is a spectator|s/\Qif int_at(drop, h.client_spectator) == 0 {\E/if int_at(drop, h.client_spectator) != 1 {/'
	'KILL|SpectatorDisconnect not tested|s/\Q} else if SvMainHw_SpectatorDisconnect() != 0 {\E/} else {/'
	'KILL|ClientDisconnect for a spectator|s/\QPR_ExecuteProgram(SvMainHw_SpectatorDisconnect(),\E/PR_ExecuteProgram(SvMainHw_ClientDisconnect(),/'
	'KILL|self not set for a player|s/\Q            *SvMainHw_GlobalSelf() = edict_to_prog(edict_of(drop));\E\n//'
	'KILL|self saturates|s/\Q(e as isize).wrapping_sub(SvMainHw_SvEdicts() as isize) as c_int\E/(e as isize).wrapping_sub(SvMainHw_SvEdicts() as isize).clamp(c_int::MIN as isize, c_int::MAX as isize) as c_int/'
	'KILL|self as an edict number|s/\Q(e as isize).wrapping_sub(SvMainHw_SvEdicts() as isize) as c_int\E/((e as isize).wrapping_sub(SvMainHw_SvEdicts() as isize) \/ 4) as c_int/'
	'KILL|siege without the siege progs|s/\Q} else if SvMainHw_DmMode() == h.dm_siege && SvMainHw_ProgsHaveSiege() != 0 {\E/} else if SvMainHw_DmMode() == h.dm_siege {/'
	'KILL|the puzzle in any mode|s/\Q} else if SvMainHw_DmMode() == h.dm_siege && SvMainHw_ProgsHaveSiege() != 0 {\E/} else if SvMainHw_ProgsHaveSiege() != 0 {/'
	'KILL|the puzzle test inverted|s/\Q.cast::<c_int>()) != 0 {\E/.cast::<c_int>()) == 0 {/'
	'KILL|the puzzle read from frags|s/\Q*ent.add(h.edict_v + h.v_puzzle_inv1)\E/*ent.add(h.edict_v + h.v_frags)/'
	'KILL|the puzzle drop not printed|s/\Q            CON_Printf(print_normal(), c"Client in unspawned state had puzzle piece, forcing drop\E\\n\Q".as_ptr());\E\n//'
	'KILL|the puzzle drop under the spectator function|s/\Q            PR_ExecuteProgram(SvMainHw_ClientDisconnect(), c"ClientDisconnect".as_ptr());\E\n\Q        }\E\n\Q    }\E/            PR_ExecuteProgram(SvMainHw_SpectatorDisconnect(), c"ClientDisconnect".as_ptr());\n        }\n    }/'
	# SV_DropClient: after the progs
	'KILL|removal lines swapped|s/\Qif int_at(drop, h.client_spectator) != 0 {\E\n\Q        CON_Printf(print_normal(), c"Spectator\E/if int_at(drop, h.client_spectator) == 0 {\n        CON_Printf(print_normal(), c"Spectator/'
	'KILL|spectator read before the progs|s/\Q    \/\/ add the disconnect\E\n/    let spec0 = int_at(drop, h.client_spectator);\n    \/\/ add the disconnect\n/; s/\Qif int_at(drop, h.client_spectator) != 0 {\E\n\Q        CON_Printf(print_normal(), c"Spectator\E/if spec0 != 0 {\n        CON_Printf(print_normal(), c"Spectator/'
	'KILL|the download not closed|s/\Q        fclose(*download);\E\n//'
	'KILL|the download not cleared|s/\Q        *download = core::ptr::null_mut();\E\n//'
	'KILL|the slot freed, not a zombie|s/\Q= h.cs_zombie; \/\/ become free\E/= h.cs_free; \/\/ become free/'
	'KILL|the drop not stamped|s/\Q    *drop.add(h.client_connection_started).cast::<f64>() = SvMainHw_Realtime(); \/\/ for zombie timeout\E\n//'
	'KILL|old_frags kept|s/\Q    *drop.add(h.client_old_frags).cast::<c_int>() = 0;\E\n//'
	'KILL|edict frags kept|s/\Q    *v_float(edict_of(drop), h.v_frags) = 0.0;\E\n//'
	'KILL|edict frags cleared before the progs|s/\Q    *v_float(edict_of(drop), h.v_frags) = 0.0;\E\n//; s/\Q    \/\/ add the disconnect\E\n/    *v_float(edict_of(drop), h.v_frags) = 0.0;\n    \/\/ add the disconnect\n/'
	'KILL|the name kept|s/\Q    *name = 0;\E\n//'
	'KILL|the whole name cleared|s/\Q    *name = 0;\E/    core::ptr::write_bytes(name, 0, h.name_size);/'
	'KILL|userinfo only begun|s/\Qcore::ptr::write_bytes(drop.add(h.client_userinfo), 0, h.userinfo_size);\E/core::ptr::write_bytes(drop.add(h.client_userinfo), 0, 1);/'
	'KILL|the scoreboard to the client alone|s/\QSV_FullClientUpdate(drop, SvMainHw_ReliableDatagram());\E/SV_FullClientUpdate(drop, drop.add(h.client_netchan_message).cast());/'
	'KILL|no scoreboard update|s/\Q    SV_FullClientUpdate(drop, SvMainHw_ReliableDatagram());\E\n//'
	'KILL|the scoreboard before the clearing|s/\Q    SV_FullClientUpdate(drop, SvMainHw_ReliableDatagram());\E\n//; s/\Q    *drop.add(h.client_state).cast::<c_int>() = h.cs_zombie;\E/    SV_FullClientUpdate(drop, SvMainHw_ReliableDatagram());\n    *drop.add(h.client_state).cast::<c_int>() = h.cs_zombie;/'
	# SV_CheckTimeouts
	'KILL|droptime kept in double|s/\Q*cl.add(h.client_netchan_last_received).cast::<f32>() < droptime\E/(*cl.add(h.client_netchan_last_received).cast::<f32>() as f64) < (SvMainHw_Realtime() - (*(\&raw const timeout)).value as f64)/'
	'KILL|droptime subtracted in float|s/\Q(SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) as f32;\E/SvMainHw_Realtime() as f32 - (*(\&raw const timeout)).value;/'
	'KILL|the timeout inclusive|s/\Q.cast::<f32>() < droptime\E/.cast::<f32>() <= droptime/'
	'KILL|connected clients never time out|s/\Qif (state == h.cs_connected || state == h.cs_spawned)\E\n\Q            &&\E/if state == h.cs_spawned\n            \&\&/'
	'KILL|the loop stops a client short|s/\Qwhile i < h.max_clients {\E(\n\Q        let cl = clients.add(i as usize * h.client_size);\E\n\Q        let state = int_at(cl, h.client_state);\E\n\Q        if (state == h.cs_connected || state == h.cs_spawned)\E\n)/while i < h.max_clients - 1 {$1/'
	'KILL|a timed-out client left a zombie|s/\Q            *cl.add(h.client_state).cast::<c_int>() = h.cs_free; \/\/ don\E\x27\Qt bother with zombie state\E\n//'
	'KILL|the timeout broadcast low|s/\QSV_BroadcastPrintf(h.print_high,\E/SV_BroadcastPrintf(h.print_high - 1,/'
	'KILL|the broadcast after the drop|s/\Q            SV_BroadcastPrintf(h.print_high, c"%s timed out\E\\n\Q".as_ptr(), cl.add(h.client_name).cast::<c_char>());\E\n\Q            SV_DropClient(cl);\E/            SV_DropClient(cl);\n            SV_BroadcastPrintf(h.print_high, c"%s timed out\\n".as_ptr(), cl.add(h.client_name).cast::<c_char>());/'
	'EQUIVALENT|zombie test as else|s/\Q        }\E\n\Q        if int_at(cl, h.client_state) == h.cs_zombie\E/        } else if int_at(cl, h.client_state) == h.cs_zombie/'
	'KILL|the zombie time inclusive|s/\Q                > (*(&raw const zombietime)).value as f64\E/                >= (*(\&raw const zombietime)).value as f64/'
	'KILL|zombies freed at once|s/\Q        if int_at(cl, h.client_state) == h.cs_zombie\E\n\Q            && SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>()\E\n\Q                > (*(&raw const zombietime)).value as f64\E/        if int_at(cl, h.client_state) == h.cs_zombie/'
	'KILL|the zombie age in float|s/\Q            && SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>()\E\n\Q                > (*(&raw const zombietime)).value as f64\E/            \&\& ((SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>()) as f32)\n                > (*(\&raw const zombietime)).value/'
	'KILL|zombietime read once|s/(\Q    let droptime = (SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) as f32;\E\n)/$1    let zt = (*(\&raw const zombietime)).value as f64;\n/; s/\Q                > (*(&raw const zombietime)).value as f64\E/                > zt/'
	'KILL|timeout read per client|s/\Q        if (state == h.cs_connected || state == h.cs_spawned)\E\n\Q            && *cl.add(h.client_netchan_last_received).cast::<f32>() < droptime\E/        let droptime = (SvMainHw_Realtime() - (*(\&raw const timeout)).value as f64) as f32;\n        if (state == h.cs_connected || state == h.cs_spawned)\n            \&\& *cl.add(h.client_netchan_last_received).cast::<f32>() < droptime/'
	# SV_GetConsoleCommands
	'KILL|an empty line ends the input|s/\Q        if cmd.is_null() {\E/        if cmd.is_null() || *cmd == 0 {/'
	'KILL|one line a frame|s/\Q        Cbuf_AddText(cmd);\E\n\Q    }\E/        Cbuf_AddText(cmd);\n        break;\n    }/'
	# SV_CheckVars
	'KILL|no early return|s/\Q    if ((*pw).flags | (*spw).flags) & changed == 0 {\E\n\Q        return;\E\n\Q    }\E\n//'
	'KILL|the spectator flag not tested|s/\Q((*pw).flags | (*spw).flags) & changed\E/(*pw).flags \& changed/'
	'KILL|the password flag kept|s/\Q    (*pw).flags &= !changed;\E\n//'
	'KILL|the spectator flag kept|s/\Q    (*spw).flags &= !changed;\E\n//'
	'KILL|every flag cleared|s/\Q    (*pw).flags &= !changed;\E/    (*pw).flags = 0;/'
	'KILL|"none" in any case|s/\Q*(*pw).string != 0 && strcmp((*pw).string, c"none".as_ptr()) != 0\E/*(*pw).string != 0 \&\& q_strcasecmp((*pw).string, c"none".as_ptr()) != 0/'
	'KILL|an empty password set|s/\Qif *(*pw).string != 0 && strcmp(\E/if strcmp(/'
	'KILL|the spectator bit as 1|s/\Q        v |= 2;\E/        v |= 1;/'
	'KILL|needpass not announced|s/\Q    CON_Printf(print_normal(), c"Updated needpass.\E\\n\Q".as_ptr());\E\n//'
	'KILL|needpass 0, not removed|s/\QInfo_SetValueForKey(info, c"needpass".as_ptr(), c"".as_ptr(), size);\E/Info_SetValueForKey(info, c"needpass".as_ptr(), c"0".as_ptr(), size);/'
	'KILL|the info a byte smaller|s/\Qlet size = h.max_serverinfo_string as usize;\E/let size = h.max_serverinfo_string as usize - 1;/'
	'KILL|needpass under another key|s/\QInfo_SetValueForKey(info, c"needpass".as_ptr(), va(\E/Info_SetValueForKey(info, c"needpas".as_ptr(), va(/'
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
		bash "$here/run_h4a_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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

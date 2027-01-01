#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Run the #1171 controls in a private engine crate. Optional arguments:
# numeric mutant IDs, then -- and a replacement test command. The command
# receives the seed count, OUT and RUST_LIB; only a behavioral mismatch kills.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
if [[ -n ${WORKDIR:-} ]]; then
	mkdir -p "$WORKDIR"
	work=$(mktemp -d "$WORKDIR/ccmds.XXXXXXXX")
	echo "logs: $work"
else
	work=$(mktemp -d)
	trap 'rm -rf "$work"' EXIT
fi
mkdir "$work/rust"
cp -R "$crate"/{src,build.rs,Cargo.toml} "$work/rust/"
ln -s "$crate/../hexenworld" "$work/hexenworld"

# kind|name|[source.rs:]perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/make a master server current\./make a master server current, once./'
	'KILL|master port left in host order|s/\(f\.port_master as u16\)\.to_be\(\)/(f.port_master as u16)/'
	'KILL|setmaster sets the heartbeat clock to -9999|s/\*f\.last_heartbeat = -99999\.0/*f.last_heartbeat = -9999.0/'
	'KILL|setmaster writes past master_adr again (#1179 undone)|s/if i > max && !none \{/if false \&\& i > max \&\& !none {/'
	'KILL|setmaster keeps only seven masters (#1179 off by one)|s/if i > max && !none \{/if i >= max \&\& !none {/'
	'KILL|setmaster past MAX_MASTERS ignores "none" (#1179)|s/if i > max && !none \{/if i > max {/'
	'KILL|setmaster miscounts the ignored addresses (#1179)|s/Cmd_Argc\(\) - i\)/Cmd_Argc() - i - 1)/'
	'KILL|setmaster pings with A2A_ACK|s/f\.a2a_ping as c_char/b'"'"'l'"'"' as c_char/'
	'KILL|logfile never flushed|s/unsafe \{ fflush\(sv_logfile\) \};//'
	'KILL|fraglogfile gives up after 999|s/while i < 1000 \{/while i < 999 {/'
	'KILL|fraglogfile keeps the closed file on failure|s/(Can.t open any logfiles\.\\n"\);)\n            sv_fraglogfile = ptr::null_mut\(\);/$1/'
	'KILL|SV_SetPlayer matches free slots|s/else \{ state != CS_FREE \}/else { true }/'
	'KILL|god ORs instead of toggling|player_commands.rs:s/cast\(\*flags\) \^ mask/cast(*flags) | mask/'
	'KILL|noclip off sets movetype 0|player_commands.rs:s/else \{ WALK \}/else { 0.0 }/'
	'KILL|noclip on the fast-math side of NaN|player_commands.rs:s/\*movetype != NOCLIP;/*movetype != NOCLIP \&\& !(*movetype).is_nan();/'
	'KILL|give 2 is IT_SHOTGUN << 1|player_commands.rs:s/first_weapon << \(key - b.2.\)/first_weapon << (key - b'"'"'1'"'"')/'
	'KILL|give h ignored|player_commands.rs:s/b.h. => give_health/b'"'"'H'"'"' => give_health/'
	'KILL|give by a saturating cast|player_commands.rs:s/cast\(\*items\)/(*items as i32)/'
	'KILL|map always without a start spot|s/let startspot = if unsafe \{ Cmd_Argc\(\) \} == 2/let startspot = if unsafe { Cmd_Argc() } >= 2/'
	'KILL|map does not flush the clients first|s/    \Qsend_messages_to_all()?;\E\n//'
	'KILL|kick runs ClientKill on sv_player again (#1180 undone)|s/\Qdrop_client(cl)?\E/drop_client(cl)?; **f.g_self = crate::edict_offset(*f.edicts, player()); execute(0, c"ClientKill".as_ptr())?/'
	'KILL|kick runs ClientKill on the kicked client, self restored (#1180)|s/\Qdrop_client(cl)?\E/drop_client(cl)?; let old_self = **f.g_self; **f.g_self = crate::edict_offset(*f.edicts, edict_of(cl)); execute(0, c"ClientKill".as_ptr())?; **f.g_self = old_self/'
	'KILL|kick sets the QuakeC clock (#1180)|s/\Qdrop_client(cl)?\E/drop_client(cl)?; **f.g_time = *f.time as c_float/'
	'KILL|smite leaves self pointing at the victim|s/unsafe \{ \*\*f\.g_self = old_self \};//'
	'KILL|smite at zero health|s/f\.old_health\) \} <= 0\.0/f.old_health) } < 0.0/'
	'KILL|smite reaches connected clients|s/find_user\(uid, true\)/find_user(uid, false)/'
	'KILL|status CPU by a saturating cast|s/cvt_c\(cpu\)/cpu as i32/'
	'KILL|status packets by the reciprocal|s/packets as f32 \/ STATFRAMES as f32/packets as f32 * 0.01/'
	'KILL|status siege losses floored as float|s/floor_int\(\*\*f\.g_def_losses as c_double\)/cvt_c(**f.g_def_losses)/'
	'KILL|status drop rate in integers|s/100\.0 \* drops as f64 \/ sequence as f64/100.0 * (drops \/ sequence.max(1)) as f64/'
	'KILL|status pads to 15|s/16usize\.wrapping_sub/15usize.wrapping_sub/'
	'KILL|status necromancer is n|s/CLASS_NECROMANCER => c"N"/CLASS_NECROMANCER => c"n"/'
	'KILL|status siege key is bit 18|s/flags2 & 524288/flags2 \& 262144/'
	'KILL|status siege clock runs past 0:00 (#1180)|s/\)\.max\(0\);/);/'
	'KILL|status siege seconds unpadded (#1180)|s/c"%02i\\n"/c"%2i\\n"/'
	'KILL|status siege clock in hours (#1180)|s/left \/ 60,/left \/ 3600,/'
	'KILL|status remote layout without the zombie line|s/if state == CS_ZOMBIE \{/if !remote \&\& state == CS_ZOMBIE {/'
	'KILL|say strips the last character blindly again (#1180 undone)|chat_tail.rs:s/b.". if quoted =>/_ if quoted =>/'
	'KILL|say keeps the closing quote|chat_tail.rs:s/if quoted => quoted = false/if false => quoted = false/'
	'KILL|say reaches connected clients|sv_command_fields_hw.rs:s/\} == CS_SPAWNED \{/} != crate::hw_client_state::CS_FREE {/'
	'KILL|say is GOD without the siege progs|s/let prefix = if unsafe \{ progs_have_siege\(\) \}/let prefix = if unsafe { crate::cvar::hw_game::dmMode.integer == crate::hw_score::DM_SIEGE }/'
	'KILL|heartbeat clock -99999|s/\*f\.last_heartbeat = -9999\.0/*f.last_heartbeat = -99999.0/'
	'KILL|serverinfo sets star keys|s/if unsafe \{ \*Cmd_Argv\(1\) \} == b.\*. as c_char \{/if false {/'
	'KILL|serverinfo writes the cvar string past its flags (#1180 undone)|s/Cvar_SetQuick\(var, Cmd_Argv\(2\)\);/*at::<*const c_char>(var.cast(), f.cvar_string) = Cmd_Argv(2);/'
	'KILL|serverinfo key gets the asked value, not the cvar'"'"'s (#1180)|s/\*at::<\*const c_char>\(var\.cast\(\), f\.cvar_string\)/Cmd_Argv(2)/'
	'KILL|serverinfo sets the key before the cvar (#1180)|s/(    let var = unsafe \{ Cvar_FindVar)/    unsafe { Info_SetValueForKey(f.info, Cmd_Argv(1), Cmd_Argv(2), f.max_serverinfo as usize) };\n$1/'
	'KILL|localinfo capped at the serverinfo size|s/, MAX_LOCALINFO_STRING\)/, facts().max_serverinfo as usize)/'
	'KILL|sv_gamedir allows a drive colon|s/ \| b.:.//'
	'KILL|floodprot tracks 11|s/if arg1 > 10 \{/if arg1 > 11 {/'
	'KILL|floodprot prints the usage after "No floodprots enabled." again (#1180 undone)|s/(con\(c"No floodprots enabled\.\\n"\) \};)\n        return;/$1/'
	'KILL|floodprotmsg one byte shorter|s/q_snprintf\(msg, FP_MSG_SIZE/q_snprintf(msg, FP_MSG_SIZE - 1/'
	'KILL|cheats without -cheats|s/if unsafe \{ COM_CheckParm\(c"-cheats"\.as_ptr\(\)\) \} != 0 \{/if true {/'
	'KILL|give registered before god|s/(        Cmd_AddCommand\(c"god"\.as_ptr\(\), Some\(god_f\)\);\n)(        Cmd_AddCommand\(c"give"\.as_ptr\(\), Some\(give_f\)\);\n)/$2$1/'
	'KILL|cheat commands open without the flag|s/if unsafe \{ ALLOW_CHEATS \} == 0 \{/if unsafe { ALLOW_CHEATS } < 0 {/'
	'KILL|restart not registered (#1149 undone)|s/        Cmd_AddCommand\(c"restart"\.as_ptr\(\), Some\(restart_f\)\);\n//'
	'KILL|restart prints a line (#1149)|s/fn restart_f\(\) \{\}/fn restart_f() { unsafe { con(c"restart\\n") } }/'
	'KILL|restart reloads the map (#1149)|s/fn restart_f\(\) \{\}/fn restart_f() { unsafe { map_f() } }/'
	'KILL|restart registered under another name (#1149)|s/c"restart"\.as_ptr\(\)/c"restart_hw".as_ptr()/'
	'KILL|operator chat sent as a high priority message|s/\QSV_ClientPrintf(cl, PRINT_CHAT,\E/SV_ClientPrintf(cl, PRINT_HIGH,/'
	'KILL|status gives the demoness the dwarf label|s/CLASS_DEMON => c"S"/CLASS_DEMON => c"D"/'
)

pick=()
while (($#)) && [[ $1 != -- ]]; do
	if [[ ! $1 =~ ^[0-9]+$ ]] || ((10#$1 >= ${#mutants[@]})); then
		echo "invalid mutant: $1" >&2; exit 2
	fi
	pick+=("$((10#$1))")
	shift
done
if (($#)); then
	shift
	(($#)) || exit 2
	command=("$@")
else
	# The immutable oracle and the adapter objects are identical for all
	# mutants. Audit and compile them once, relink the archive every time.
	export VARIANT=hwsv VM_CALLBACKS=0 HARNESS_SKIP_COVERAGE=1 HARNESS_SKIP_BENCH=1 OUT="$work/out"
	# shellcheck source=engine/rust/sv_ccmds_hw/tests/host.sh
	source "$here/host.sh"
	bash "$here/gen_fixtures.sh" --check
	prepare_replay
	command=(run_replay)
fi
killed=0 survived=0 controls=0
for i in "${!mutants[@]}"; do
	if ((i && ${#pick[@]})) && ! printf '%s\n' "${pick[@]}" | grep -Fxq "$i"; then continue; fi
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	file=sv_ccmds_hw.rs
	if [[ $subst == *.rs:* ]]; then
		file=${subst%%:*}
		subst=${subst#*:}
	fi
	orig="$crate/src/$file"
	src="$work/rust/src/$file"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	target="$work/target"
	cargo build -q -j1 --release --offline --manifest-path "$work/rust/Cargo.toml" --target-dir "$target" \
		--features sv_ccmds_hw,server_layout 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
	cp "$orig" "$src"
	status=0
	VARIANT=hwsv VM_CALLBACKS=0 HARNESS_SKIP_COVERAGE=1 HARNESS_SKIP_BENCH=1 OUT="$work/out" \
		HARNESS_MISMATCH_EXIT=1 RUST_LIB="$target/release/libengine_rs.a" \
		"${command[@]}" "${MUTANT_SEEDS:-3000}" >"$work/run-$i.log" 2>&1 || status=$?
	if [ "$kind" = CONTROL ]; then
		[ "$status" -eq 0 ] || { echo "FAIL: control $i ($name) failed the harness" >&2; tail "$work/run-$i.log" >&2; exit 1; }
		echo "control $i survives: $name"
		controls=$((controls + 1))
	elif [[ $status != 0 ]] && grep -Eq 'C and Rust differ in|#(1179|1180|1149) invariant|ccmds record mismatch' "$work/run-$i.log"; then
		killed=$((killed + 1))
		echo "killed $i: $name ($(grep -m1 -E 'differ in|invariant|ccmds record mismatch' "$work/run-$i.log" | cut -c1-100))"
	elif [[ $status != 0 ]]; then
		echo "FAIL: mutant $i ($name) failed outside a comparison" >&2
		tail -30 "$work/run-$i.log" >&2
		exit 2
	else
		survived=$((survived + 1))
		echo "SURVIVED $i: $name"
	fi
done
echo "mutants: $killed killed, $survived survived, of $((killed + survived)) (+$controls control)"
[ "$survived" -eq 0 ]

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
orig="$crate/src/sv_ccmds_hw.rs"
src="$work/rust/src/sv_ccmds_hw.rs"

# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/make a master server current\./make a master server current, once./'
	'KILL|master port left in host order|s/\(f\.port_master as u16\)\.to_be\(\)/(f.port_master as u16)/'
	'KILL|setmaster sets the heartbeat clock to -9999|s/\*f\.last_heartbeat = -99999\.0;/*f.last_heartbeat = -9999.0;/'
	'KILL|setmaster writes past master_adr again (#1179 undone)|s/if i > f\.max_masters && !none \{/if false \&\& i > f.max_masters \&\& !none {/'
	'KILL|setmaster keeps only seven masters (#1179 off by one)|s/if i > f\.max_masters && !none \{/if i >= f.max_masters \&\& !none {/'
	'KILL|setmaster past MAX_MASTERS ignores "none" (#1179)|s/if i > f\.max_masters && !none \{/if i > f.max_masters {/'
	'KILL|setmaster miscounts the ignored addresses (#1179)|s/Cmd_Argc\(\) - i,/Cmd_Argc() - i - 1,/'
	'KILL|setmaster pings with A2A_ACK|s/data\[0\] = f\.a2a_ping as c_char;/data[0] = b'"'"'l'"'"' as c_char;/'
	'KILL|logfile never flushed|s/        fflush\(\*f\.logfile\);\n//'
	'KILL|fraglogfile gives up after 999|s/while i < 1000 \{/while i < 999 {/'
	'KILL|fraglogfile keeps the closed file on failure|s/(Can.t open any logfiles\.\\n"\);)\n        \*f\.fraglogfile = ptr::null_mut\(\);/$1/'
	'KILL|SV_SetPlayer matches free slots|s/        if int_of\(cl, f\.state_off\) == 0 \{\n            continue;\n        \}\n        if int_of\(cl, f\.userid\) == idnum/        if int_of(cl, f.userid) == idnum/'
	'KILL|god ORs instead of toggling|s/\(cvt_c\(\*flags\) \^ f\.fl_godmode\)/(cvt_c(*flags) | f.fl_godmode)/'
	'KILL|noclip off sets movetype 0|s/\*movetype = f\.movetype_walk as c_float;/*movetype = 0.0;/'
	'KILL|noclip on the fast-math side of NaN|s/if \*movetype != f\.movetype_noclip as c_float \{/if *movetype != f.movetype_noclip as c_float \&\& !(*movetype).is_nan() {/'
	'KILL|give 2 is IT_SHOTGUN << 1|s/f\.it_shotgun << \(c - b.2.\)/f.it_shotgun << (c - b'"'"'1'"'"')/'
	'KILL|give h ignored|s/b.h. => \*at/b'"'"'H'"'"' => *at/'
	'KILL|give by a saturating cast|s/\*items = \(cvt_c\(\*items\)/*items = ((*items as c_int)/'
	'KILL|map always without a start spot|s/let startspot = if Cmd_Argc\(\) == 2 \{/let startspot = if Cmd_Argc() >= 2 {/'
	'KILL|map does not flush the clients first|s/    \Qsend_messages_to_all()?;\E\n//'
	'KILL|kick runs ClientKill on sv_player again (#1180 undone)|s/(            \Qdrop_client(cl)?;\E\n)/$1            **f.g_self = edict_to_prog(player());\n            execute(0, c"ClientKill".as_ptr())?;\n/'
	'KILL|kick runs ClientKill on the kicked client, self restored (#1180)|s/(            \Qdrop_client(cl)?;\E\n)/$1            let old_self = **f.g_self;\n            **f.g_self = edict_to_prog(edict_of(cl));\n            execute(0, c"ClientKill".as_ptr())?;\n            **f.g_self = old_self;\n/'
	'KILL|kick sets the QuakeC clock (#1180)|s/(            \Qdrop_client(cl)?;\E\n)/$1            **f.g_time = *f.time as c_float;\n/'
	'KILL|smite leaves self pointing at the victim|s/            \*\*f\.g_self = old_self;\n//'
	'KILL|smite at zero health|s/\*at::<c_float>\(cl, f\.old_health\) <= 0\.0/*at::<c_float>(cl, f.old_health) < 0.0/'
	'KILL|smite reaches connected clients|s/if int_of\(cl, f\.state_off\) != f\.cs_spawned \{\n            continue;\n        \}\n        if int_of\(cl, f\.userid\) == uid \{\n            if \*at/if int_of(cl, f.state_off) == 0 {\n            continue;\n        }\n        if int_of(cl, f.userid) == uid {\n            if *at/'
	'KILL|status CPU by a saturating cast|s/cvt_c\(cpu\)\)/cpu as c_int)/'
	'KILL|status packets by the reciprocal|s/\*f\.latched_packets as c_float \/ STATFRAMES as c_float/*f.latched_packets as c_float * 0.01/'
	'KILL|status siege losses floored as float|s/cvt_c_f64\(floor\(\*\*f\.g_def_losses as c_double\)\)/cvt_c(**f.g_def_losses)/'
	'KILL|status drop rate in integers|s/100\.0 \* int_of\(cl, f\.drop_count\) as c_double \/ int_of\(cl, f\.incoming_sequence\) as c_double/100.0 * (int_of(cl, f.drop_count) \/ int_of(cl, f.incoming_sequence).max(1)) as c_double/'
	'KILL|status pads to 15|s/16usize\.wrapping_sub/15usize.wrapping_sub/'
	'KILL|status necromancer is n|s/c"N"/c"n"/'
	'KILL|status siege key is bit 18|s/flags2 & 524288/flags2 \& 262144/'
	'KILL|status siege clock runs past 0:00 (#1180)|s/\)\)\.max\(0\);/));/'
	'KILL|status siege seconds unpadded (#1180)|s/c"%02i\\n"/c"%2i\\n"/'
	'KILL|status siege clock in hours (#1180)|s/left \/ 60\)/left \/ 3600)/'
	'KILL|status remote layout without the zombie line|s/            if int_of\(cl, f\.state_off\) == f\.cs_zombie \{\n                con\(c"ZOMBIE\\n"\);\n                continue;\n            \}\n            let rate = cvt_c\(1000\.0 \* \*at::<c_float>\(cl, f\.frame_rate\)\);\n            CON_Printf\(PRINT_NORMAL, c"%4i %4i %5\.2f\\n"/            let rate = cvt_c(1000.0 * *at::<c_float>(cl, f.frame_rate));\n            CON_Printf(PRINT_NORMAL, c"%4i %4i %5.2f\\n"/'
	'KILL|say strips the last character blindly again (#1180 undone)|s/if quoted && text\[last\] == b.". as c_char \{/if quoted {/'
	'KILL|say keeps the closing quote|s/        text\[last\] = 0;\n//'
	'KILL|say reaches connected clients|s/if int_of\(cl, f\.state_off\) != f\.cs_spawned \{\n            continue;\n        \}\n        SV_ClientPrintf\(cl, f\.print_chat/if int_of(cl, f.state_off) == 0 {\n            continue;\n        }\n        SV_ClientPrintf(cl, f.print_chat/'
	'KILL|say is GOD without the siege progs|s/    if progs_have_siege\(\) \{\n        q_strlcpy\(text/    if *f.dm_mode == f.dm_siege {\n        q_strlcpy(text/'
	'KILL|heartbeat clock -99999|s/\*facts\(\)\.last_heartbeat = -9999\.0;/*facts().last_heartbeat = -99999.0;/'
	'KILL|serverinfo sets star keys|s/if \*Cmd_Argv\(1\) == b.\*. as c_char \{/if false {/'
	'KILL|serverinfo writes the cvar string past its flags (#1180 undone)|s/        Cvar_SetQuick\(var, Cmd_Argv\(2\)\);\n        \*at::<\*const c_char>\(var\.cast\(\), f\.cvar_string\)/        *at::<*const c_char>(var.cast(), f.cvar_string) = Cmd_Argv(2);\n        Cmd_Argv(2)/'
	'KILL|serverinfo key gets the asked value, not the cvar'"'"'s (#1180)|s/        \*at::<\*const c_char>\(var\.cast\(\), f\.cvar_string\)\n    \};/        Cmd_Argv(2)\n    };/'
	'KILL|serverinfo sets the key before the cvar (#1180)|s/(    let var = Cvar_FindVar)/    Info_SetValueForKey(f.info, Cmd_Argv(1), Cmd_Argv(2), f.max_serverinfo as usize);\n$1/'
	'KILL|localinfo capped at the serverinfo size|s/f\.max_localinfo as usize/f.max_serverinfo as usize/'
	'KILL|sv_gamedir allows a drive colon|s/        \|\| !strstr\(dir, c":"\.as_ptr\(\)\)\.is_null\(\)\n//'
	'KILL|floodprot tracks 11|s/if arg1 > 10 \{/if arg1 > 11 {/'
	'KILL|floodprot prints the usage after "No floodprots enabled." again (#1180 undone)|s/(        con\(c"No floodprots enabled\.\\n"\);\n)        return;\n/$1/'
	'KILL|floodprotmsg one byte shorter|s/q_snprintf\(f\.fp_msg, FP_MSG_SIZE/q_snprintf(f.fp_msg, FP_MSG_SIZE - 1/'
	'KILL|cheats without -cheats|s/if COM_CheckParm\(c"-cheats"\.as_ptr\(\)\) != 0 \{/if true {/'
	'KILL|give registered before god|s/(    Cmd_AddCommand\(c"god"\.as_ptr\(\), Some\(god_f\)\);\n)(    Cmd_AddCommand\(c"give"\.as_ptr\(\), Some\(give_f\)\);\n)/$2$1/'
	'KILL|cheat commands open without the flag|s/if \*facts\(\)\.allow_cheats == 0 \{/if *facts().allow_cheats < 0 {/'
	'KILL|restart not registered (#1149 undone)|s/    Cmd_AddCommand\(c"restart"\.as_ptr\(\), Some\(restart_f\)\);\n//'
	'KILL|restart prints a line (#1149)|s/fn restart_f\(\) \{\}/fn restart_f() {\n    con(c"restart\\n");\n}/'
	'KILL|restart reloads the map (#1149)|s/fn restart_f\(\) \{\}/fn restart_f() {\n    map_f();\n}/'
	'KILL|restart registered under another name (#1149)|s/c"restart"\.as_ptr\(\)/c"restart_hw".as_ptr()/'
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
	cp "$orig" "$src"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	target="$work/target"
	cargo build -q -j1 --release --offline --manifest-path "$work/rust/Cargo.toml" --target-dir "$target" \
		--features sv_ccmds_hw 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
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

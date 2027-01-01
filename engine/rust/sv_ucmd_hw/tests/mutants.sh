#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# #1151 controls, in a private copy of the archive crate. Run all by
# default, or pass mutant numbers; 0 (comment-only) runs first either way.
# Optional -- COMMAND [ARG...] selects a historical kill command; for the
# live comparison use -- bash /path/to/run_diff_harness.sh (exit 42 only).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
mkdir -p "${WORKDIR:-${TMPDIR:-/tmp}}"
work=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/ucmd.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
work=$(cd "$work" && pwd)
private=$work/rust
mkdir "$private"
cp -R "$crate"/{Cargo.toml,build.rs,src} "$private/"
mkdir -p "$work/hexenworld/shared"
cp "$crate/../hexenworld/shared/hufffreq.h" "$work/hexenworld/shared/"
export VARIANT=hwsv VM_CALLBACKS=0 HARNESS_SKIP_COVERAGE=1 HARNESS_SKIP_BENCH=1
export HARNESS_MISMATCH_EXIT=1 HARNESS_FASTMATH=0 CARGO_BUILD_JOBS=1
export OUT=$work/out RUST_LIB=$private/target/release/libengine_rs.a

# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/has no NULL terminator\./has no NULL terminator at all./'
	'KILL|chunks stop at a third of a datagram|s/HW_MAX_DATAGRAM \/ 2 \{/HW_MAX_DATAGRAM \/ 3 {/'
	'KILL|classic sound list drops the last of a full precache (#964)|s/\Qclassic_list(list, 1, max)\E/classic_list(list, 1, if models { max } else { max - 1 })/'
	'KILL|classic model list bounded by the array|s/if full \&\& models \{/if false {/'
	'KILL|prespawn accepts a negative index (#1161)|s/if buf < 0 \|\| buf >= count \{/if buf >= count {/'
	'KILL|spectator player number bit 64|s/playernum \|= 128;/playernum |= 64;/'
	'KILL|level stats by a saturating cast|sv_signon.rs:s/\Qcvt_c(read(global))\E/read(global) as i32/'
	'KILL|flood window wraps by nine|s/tmp \+= HW_FLOOD_HISTORY;/tmp += 9;/'
	'KILL|taunt 251 refused|s/speaknum > 255 - PRINT_SOUND/speaknum >= 255 - PRINT_SOUND/'
	'KILL|kill allowed at zero health|player_commands.rs:s/health <= 0\.0/health < 0.0/'
	'KILL|rate floor 501|s/clamp\(500, 10000\)/clamp(501, 10000)/'
	'KILL|current rate by a saturating cast|s{\Qcvt_c_f64(1.0 / interval + 0.5)\E}{(1.0 / interval + 0.5) as i32}'
	'KILL|models policy on six bytes (#1161)|s{bytes\.starts_with\(b"models/"\)}{bytes.starts_with(b"models")}'
	'KILL|leading backslash allowed|s/\|\| bytes\.first\(\) == Some\(\&b.\\\\.\)/|| false/'
	'KILL|download chunk of 1000|s/\.min\(1024\)/.min(1000)/'
	'KILL|begin leaves the client connected|s/\*at::<c_int>\(host\(\), f\.state_off\) = CS_SPAWNED;/*at::<c_int>(host(), f.state_off) = CS_CONNECTED;/'
	'KILL|unspawned clients replay moves|s/                if unsafe \{ int_of\(cl, f\.state_off\) \} != CS_SPAWNED \{\n                    continue;\n                \}\n//'
	'KILL|equal sequences slip|s/incoming >= outgoing/incoming > outgoing/'
	'KILL|sent frame ping 0|s/\*at::<c_float>\(frame, f\.ping_time\) = -1\.0;/*at::<c_float>(frame, f.ping_time) = 0.0;/'
	'KILL|spectators announce their drop|s/if !unsafe \{ is_spectator\(host\(\)\) \} \{/if unsafe { is_spectator(host()) } {/'
	'KILL|ptrack off by one|s/i \+ 1 \/\/ tracking numbers/i \/\/ tracking numbers/'
	'KILL|setinfo sets privileged keys|s/if unsafe \{ \*Cmd_Argv\(1\) \} == b.\*. as c_char \{/if false {/'
	'KILL|string commands keep the old sv_player|s/\Qsv_player = f.edict.read(host());\E//'
	'KILL|siege team without the siege progs check|s/if progs_have_siege\(\) \{/if crate::cvar::hw_game::dmMode.integer == crate::hw_score::DM_SIEGE {/'
	'KILL|spectator spot search from the first non-client|s/let mut i = HW_MAX_CLIENTS as c_int - 1;/let mut i = HW_MAX_CLIENTS as c_int + 1;/'
	'KILL|team chat reaches spectators|s/strcmp\(sender_team\.as_ptr\(\), t2\) == 0 \&\& !is_spectator\(cl\)/strcmp(sender_team.as_ptr(), t2) == 0/'
	'KILL|default gamedir h2|s/gamedir = c"hw"/gamedir = c"h2"/'
	'KILL|chunk index at the last slot accepted|s/if n >= last \{/if n > last {/'
	'KILL|sv_allowtaunts never registered|s/\QCvar_RegisterVariable(&raw mut sv_allowtaunts);\E//'
	'KILL|effects sent without a type|s/\Qe.kind() != 0\E/e.kind() != 1/'
	'KILL|flood lock on the IEEE side of NaN|s/if realtime < locked \{/if !(realtime >= locked) {/'
	'KILL|maps policy before lowercasing only|s/Some\(is_map\)/Some(false)/'
	'KILL|client say loses the newline like operator chat|s/finish\(tail, Ending::Client\)/finish(tail, Ending::Operator)/'
	'KILL|taunt keeps the name separator|chat_tail.rs:s/self\.len -= 2;/self.len -= 0;/'
	'KILL|wrong HexenWorld inventory opcode|lib.rs:s/HW_CLC_INV_SELECT: u8 = 7/HW_CLC_INV_SELECT: u8 = 9/'
	'KILL|literal 255 mistaken for end of packet|s/if cmd == -1 \{/if cmd == -1 || cmd == 255 {/'
	'KILL|protocol 26 gets classic precache lists|s/protocol < PROTOCOL_VERSION_EXT/protocol <= PROTOCOL_VERSION_EXT/'
	'KILL|kill mistakes a dying player for a live one|player_commands.rs:s/DEAD_NO: f32 = 0\.0/DEAD_NO: f32 = 1.0/'
	'KILL|spawn omits the last lightstyle|s/f\.lightstyles, HW_MAX_LIGHTSTYLES\)/f.lightstyles, HW_MAX_LIGHTSTYLES - 1)/'
	'KILL|spawn leaves the last stat cached|lib.rs:s/MAX_CL_STATS: usize = 32/MAX_CL_STATS: usize = 31/'
	'KILL|MIDI name framed as stufftext|s/Byte\(HW_SVC_MIDI_NAME\)/Byte(SVC_STUFFTEXT)/'
	'KILL|cache the signon movevars before overflow|movement.rs:s/\$\(crate::msg_io::MSG_WriteFloat/let saved = (\&raw const movevars).read(); $&/; s/movevars\.\$field/saved.\$field/'
	'KILL|cache the signon channel before overflow|movement.rs:s/\$\(crate::msg_io::MSG_WriteFloat/let msg = out(); $&/; s/MSG_WriteFloat\(out\(\),/MSG_WriteFloat(msg,/'
)

pick=()
while (($#)) && [[ $1 != -- ]]; do
	[[ $1 =~ ^[0-9]+$ && -n ${mutants[$1]:-} ]] || { echo "bad mutant: $1" >&2; exit 2; }
	pick+=("$1")
	shift
done
if (($#)); then
	shift
	(($#)) || exit 2
	run=("$@" "${MUTANT_SEEDS:-3000}")
else
	export REPLAY_MUTANT=1
	run=(bash "$here/replay.sh" "${MUTANT_SEEDS:-3000}")
fi
killed=0 survived=0
for i in "${!mutants[@]}"; do
	if ((i && ${#pick[@]})) && ! printf '%s\n' "${pick[@]}" | grep -qx "$i"; then continue; fi
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	file=sv_ucmd_hw.rs
	if [[ $subst == *.rs:* ]]; then
		file=${subst%%:*}
		subst=${subst#*:}
	fi
	orig="$crate/src/$file"
	src="$private/src/$file"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	cargo build -q --release --offline --manifest-path "$private/Cargo.toml" \
		--features sv_ucmd_hw,server_layout 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
	cp "$orig" "$src"
	status=0
	"${run[@]}" >"$work/run-$i.log" 2>&1 || status=$?
	if [ "$kind" = CONTROL ]; then
		[ "$status" -eq 0 ] || { echo "FAIL: control $i ($name) failed the harness" >&2; tail "$work/run-$i.log" >&2; exit 1; }
		echo "control $i survives: $name"
	elif [ "$status" -eq 42 ]; then
		killed=$((killed + 1))
		echo "killed $i: $name ($(grep -m1 -E 'differ in|mismatch|#1161 prespawn' "$work/run-$i.log" | cut -c1-120))"
	elif [ "$status" -ne 0 ]; then
		echo "FAIL: $i ($name) failed outside comparison ($status)" >&2
		tail -30 "$work/run-$i.log" >&2
		exit 2
	else
		survived=$((survived + 1))
		echo "SURVIVED $i: $name"
	fi
done
echo "mutants: $killed killed, $survived survived, of $((killed + survived)) (+1 control)"
[ "$survived" -eq 0 ]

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
orig=$crate/src/sv_ucmd_hw.rs
src=$private/src/sv_ucmd_hw.rs
export VARIANT=hwsv VM_CALLBACKS=0 HARNESS_SKIP_COVERAGE=1 HARNESS_SKIP_BENCH=1
export HARNESS_MISMATCH_EXIT=1 HARNESS_FASTMATH=0 CARGO_BUILD_JOBS=1
export OUT=$work/out RUST_LIB=$private/target/release/libengine_rs.a

# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/has no NULL terminator\./has no NULL terminator at all./'
	'KILL|chunks stop at a third of a datagram|s/f\.max_datagram \/ 2 \{/f.max_datagram \/ 3 {/'
	'KILL|classic sound list drops the last of a full precache (#964)|s/while i < f\.max_sounds \&\&/while i < f.max_sounds - 1 \&\&/'
	'KILL|classic model list bounded by the array|s/    while !\(\*s\)\.is_null\(\) \{/    while !(*s).is_null() \&\& s < f.model_precache.wrapping_add(f.max_models as usize) {/'
	'KILL|prespawn accepts a negative index (#1161)|s/if buf < 0 \|\| buf >= \*f\.num_signon \{/if buf >= *f.num_signon {/'
	'KILL|spectator player number bit 64|s/playernum \|= 128;/playernum |= 64;/'
	'KILL|level stats by a saturating cast|s/MSG_WriteLong\(out\(\), cvt_c\(\*\*global\)\);/MSG_WriteLong(out(), **global as c_int);/'
	'KILL|flood window wraps by nine|s/tmp \+= 10;/tmp += 9;/'
	'KILL|taunt 251 refused|s/speaknum > 255 - f\.print_sound/speaknum >= 255 - f.print_sound/'
	'KILL|kill allowed at zero health|s/f\.v_health\) <= 0\.0 \&\&/f.v_health) < 0.0 \&\&/'
	'KILL|rate floor 501|s/clamp\(500, 10000\)/clamp(501, 10000)/'
	'KILL|current rate by a saturating cast|s/let rate = cvt_c_f64\(1\.0 \/ \*at::<c_double>\(host\(\), f\.rate\) \+ 0\.5\);/let rate = (1.0 \/ *at::<c_double>(host(), f.rate) + 0.5) as c_int;/'
	'KILL|models policy on six bytes (#1161)|s/starts_with\(bytes, b"models\/"\)/starts_with(bytes, b"models")/'
	'KILL|leading backslash allowed|s/\|\| bytes\.first\(\) == Some\(\&b.\\\\.\)/|| false/'
	'KILL|download chunk of 1000|s/if r > 1024 \{\n        r = 1024;/if r > 1000 {\n        r = 1000;/'
	'KILL|begin leaves the client connected|s/\*at::<c_int>\(host\(\), f\.state\) = f\.spawned;/*at::<c_int>(host(), f.state) = f.connected;/'
	'KILL|unspawned clients replay moves|s/            if int_of\(cl, f\.state\) != f\.spawned \{\n                continue;\n            \}\n//'
	'KILL|equal sequences slip|s/>= int_of\(cl, f\.outgoing_sequence\)/> int_of(cl, f.outgoing_sequence)/'
	'KILL|sent frame ping 0|s/\*at::<c_float>\(frame, f\.ping_time\) = -1\.0;/*at::<c_float>(frame, f.ping_time) = 0.0;/'
	'KILL|spectators announce their drop|s/    if int_of\(host\(\), f\.spectator\) == 0 \{\n        SV_BroadcastPrintf/    if int_of(host(), f.spectator) != 0 {\n        SV_BroadcastPrintf/'
	'KILL|ptrack off by one|s/f\.spec_track\) = i \+ 1;/f.spec_track) = i;/'
	'KILL|setinfo sets privileged keys|s/if \*Cmd_Argv\(1\) == b.\*. as c_char \{/if false {/'
	'KILL|string commands keep the old sv_player|s/    \*f\.sv_player = edict_of\(host\(\)\);\n\n    SV_BeginRedirect/    SV_BeginRedirect/'
	'KILL|siege team without the siege progs check|s/    if \*f\.dm_mode == f\.dm_siege \&\& !\(\*f\.g_def_losses\)\.is_null\(\) \{\n        \*at/    if *f.dm_mode == f.dm_siege {\n        *at/'
	'KILL|spectator spot search from the first non-client|s/let mut i = f\.max_clients - 1;/let mut i = f.max_clients + 1;/'
	'KILL|team chat reaches spectators|s/strcmp\(t1\.as_ptr\(\), t2\) != 0 \|\| int_of\(cl, f\.spectator\) != 0/strcmp(t1.as_ptr(), t2) != 0/'
	'KILL|default gamedir h2|s/gamedir = c"hw"/gamedir = c"h2"/'
	'KILL|chunk index at the last slot accepted|s/if n >= last \{/if n > last {/'
	'KILL|sv_allowtaunts never registered|s/    Cvar_RegisterVariable\(f\.allowtaunts\.cast\(\)\);\n//'
	'KILL|effects sent without a type|s/\* f\.effect_size\)\.cast::<c_int>\(\) != 0/* f.effect_size).cast::<c_int>() != 1/'
	'KILL|flood lock on the IEEE side of NaN|s/if realtime < \*at::<c_double>\(host\(\), f\.lockedtill\) \{/if !(realtime >= *at::<c_double>(host(), f.lockedtill)) {/'
	'KILL|maps policy before lowercasing only|s/let is_map = starts_with\(name, b"maps\/"\);/let is_map = false;/'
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
	cp "$orig" "$src"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	cargo build -q --release --offline --manifest-path "$private/Cargo.toml" \
		--features sv_ucmd_hw 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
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

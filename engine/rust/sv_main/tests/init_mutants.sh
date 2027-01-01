#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Mutate a private engine archive and run the sv_main_init release replay.
# Build failures are not kills. Equivalent mutants and controls must survive.
#
#   bash engine/rust/sv_main/tests/init_mutants.sh            # all mutants
#   bash engine/rust/sv_main/tests/init_mutants.sh 12 30      # mutants 12 and 30
#
# Outside the regular gate: run this campaign
# when sv_main_init.rs or the harness changes.  HARNESS_CASES sets the case
# count per run (default 20000, enough for every outcome floor).
# Needs perl, cargo, cc -- run inside `nix develop`.
#
# EQUIVALENT, with proofs:
#   * "localmodel bound one tighter": even one extra byte fits: four digits,
#     a star and a NUL take six bytes of each eight-byte slot.
#   * "argc - 1 without wrapping": argc - 1 overflows only for
#     argc == INT_MIN; release builds wrap either way (no overflow checks),
#     so the two spellings compile to the same code.
#
# Mutants that make the port read out of bounds (entvars from the edict's
# start, say, which turns random bytes into function indices) crash the
# harness rather than mismatch, so the list mutates within the layout.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root=$(cd "$here/../.." && pwd)
work=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/map-mutants.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
crate=$work/engine/rust
mkdir -p "$crate"
cp -r "$root"/{Cargo.toml,build.rs,src} "$crate/"
ln -s "$root"/{mathlib,hashindex} "$crate/"
ln -s "$root"/../{hexenworld,hexen2} "$work/engine/"
export MAP_MUTATION=1 CARGO_INCREMENTAL=1
export HARNESS_CASES="${HARNESS_CASES:-20000}"
export HARNESS_FAIL_FAST=1

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/initialize King of Hill to world/initialize the King of Hill to world/'
	# Max_Edicts_f
	'KILL|max_edicts note without a map|s/if unsafe \{ sv\.active \} != 0/if true/'
	'KILL|max_edicts note only for active 1|s/if unsafe \{ sv\.active \} != 0/if unsafe { sv.active } == 1/'
	'KILL|max_edicts note printed safe|s/PRINT_NORMAL,(\s+c"max_edicts)/PRINT_SAFE,$1/'
	# SV_Protocol_f
	'KILL|argc 0 shows instead of usage|s/1 => Command::Show/0 | 1 => Command::Show/'
	'KILL|argc 3 parses instead of usage|s/2 => Command::Set/2 | 3 => Command::Set/'
	'KILL|shown name is the next protocol|s/SV_ProtocolName\(sv_protocol\),/SV_ProtocolName(sv_protocol + 1),/'
	'KILL|the verb word is parsed|s/atoi\(Cmd_Argv\(1\)\)/atoi(Cmd_Argv(0))/'
	'KILL|a refused value is still set|s/(PROTOCOL_HEXENWAIL_1,\s+\);\s+\})\s+return;/$1/'
	'KILL|refusal lists 19 before 18|s/PROTOCOL_RAVEN_111,\s+PROTOCOL_RAVEN_112,/PROTOCOL_RAVEN_112, PROTOCOL_RAVEN_111,/'
	'KILL|the verb does not mark userset|s/sv_protocol_userset = TRUE;//'
	'KILL|the verb marks userset 2|s/sv_protocol_userset = TRUE;/sv_protocol_userset = 2;/'
	'KILL|the verb does not store|s/sv_protocol = i;//'
	'KILL|next-map note without a map|s/(Re-read after[^\n]*\n\s+)if unsafe \{ sv\.active \} != 0/${1}if true/'
	'KILL|usage printed normal|s/PRINT_SAFE, c"usage/PRINT_NORMAL, c"usage/'
	# Shared inline model names
	'MODELS:KILL|model digits reversed|s/\.iter_mut\(\)\.rev\(\)/.iter_mut()/'
	'MODELS:KILL|model name not terminated|s/\n        dst\[1 \+ len\] = 0;\n/\n/'
	'MODELS:KILL|model name without its star|s/dst\[0\] = b.\*. as c_char;/dst[0] = b'"'"'#'"'"' as c_char;/'
	'MODELS:KILL|model slot padded with a NUL|s/(dst\[1 \+ len\] = 0;\n)/$1        dst[dst.len() - 1] = 0;\n/'
	'MODELS:EQUIVALENT|localmodel bound one tighter|s/digits \+ 2 <=/digits + 3 <=/'
	'MODELS:KILL|last model unnamed|s/for i in 0\.\.N \{/for i in 0..N - 1 {/'
	'MODELS:KILL|model slots overlap|s/mut names\[i\]/mut names[i \& !1]/'
	# SV_Init's registrations
	'KILL|sv_sound_distance not registered|s/Cvar_RegisterVariable\(&raw mut settings::sv_sound_distance\);//'
	'KILL|two registrations swapped|s/(Cvar_RegisterVariable\(&raw mut settings::sv_update_player\);)(\s+)(Cvar_RegisterVariable\(&raw mut settings::sv_update_monsters\);)/$3$2$1/'
	'KILL|maxspeed gets the movestep callback|s/Cvar_SetCallback\(&raw mut sv_maxspeed, Some\(Host_Callback_Notify\)\)/Cvar_SetCallback(&raw mut sv_maxspeed, Some(SV_DebugMoveStep_Changed))/'
	'KILL|max_edicts callback set early|s/(Cvar_RegisterVariable\(&raw mut settings::sv_maxdatagram\);)(\s+)(Cvar_SetCallback\(&raw mut settings::max_edicts, Some\(max_edicts_f\)\);)/$3$2$1/'
	'KILL|version stamped one high|s/HW_VERSION_NUM as f32/(HW_VERSION_NUM + 1) as f32/'
	'KILL|version stamped on another name|s/c"hexenwail".as_ptr\(\)/c"hexenwail_version".as_ptr()/'
	'KILL|SV_UserInit skipped|s/SV_UserInit\(\);//'
	'KILL|the verbs swapped|s/Some\(sv_edicts_f\)\);(\s+Cmd_AddCommand\(c"sv_protocol".as_ptr\(\), )Some\(sv_protocol_f\)/Some(sv_protocol_f));$1Some(sv_edicts_f)/'
	'KILL|king of the hill kept|s/crate::sv_settings_h2::sv_kingofhill = 0;//'
	# SV_Init's -protocol
	'KILL|another parameter checked|s/c"-protocol".as_ptr/c"-proto".as_ptr/'
	'KILL|-protocol first is ignored|s/if i == 0 \{/if i <= 1 {/'
	'KILL|-protocol next to last ignored|s/argc\.wrapping_sub\(1\)/argc.wrapping_sub(2)/'
	'EQUIVALENT|argc - 1 without wrapping|s/argc\.wrapping_sub\(1\)/argc - 1/'
	'KILL|-protocol parses itself|s/add\(i as usize \+ 1\)/add(i as usize)/'
	'KILL|-protocol does not mark userset|s/(sv_protocol = value;\s+)sv_protocol_userset = TRUE;/$1/'
	'KILL|a bad protocol is not fatal|s/if p.is_null\(\) \{/if false {/'
	'KILL|Sys_Error reports 0|s/sv_protocol,(\s+PROTOCOL_RAVEN_111)/0,$1/'
	'KILL|startup line printed normal|s/PRINT_TERMONLY, c"Server using/PRINT_NORMAL, c"Server using/'
	# SV_Edicts
	'KILL|file in another base|s/FS_MakePath\(MAKEPATH_USERDIR,/FS_MakePath(MAKEPATH_USERDIR + 1,/'
	'KILL|file opened for append|s/c"w".as_ptr\(\)\)/c"a".as_ptr())/'
	'KILL|open failure worded differently|s/c"Could not open %s/c"Could not open: %s/'
	'KILL|edict count one low|s/c"Number of Edicts: %d\\n".as_ptr\(\), sv\.map\.num_edicts/c"Number of Edicts: %d\\n".as_ptr(), sv.map.num_edicts - 1/'
	'KILL|server time through a float|s/sv\.time\);/sv.time as f32 as f64);/'
	'KILL|blank line dropped|s/fprintf\(fh, c"\\n".as_ptr\(\)\);//'
	'KILL|the world listed|s/let mut i: c_int = 1;/let mut i: c_int = 0;/'
	'KILL|one edict past the end|s/while i < unsafe \{ sv\.map\.num_edicts/while i <= unsafe { sv.map.num_edicts/'
	'KILL|nextthink truncated|s/\Q(*v).nextthink as f64\E/(*v).nextthink as i32 as f64/'
	'KILL|classname and model swapped|s/(\QPR_GetString((*v).classname),\E)(\s+)(\QPR_GetString((*v).model),\E)/$3$2$1/'
	'KILL|think column reads touch|s/\Qfunction_name((*v).think)\E/function_name((*v).touch)/'
	'KILL|use column reads touch|s/\Qfunction_name((*v).r#use)\E/function_name((*v).touch)/'
	'KILL|function name read 4 bytes on|s/\)\.name \}/).file }/'
	'KILL|function stride 4 short|s/pr_functions\.offset\(func as isize\)/pr_functions.byte_offset(func as isize * (core::mem::size_of::<crate::pr_records::Function>() as isize - 4))/'
	'KILL|nextthink read from the model field|s/\Q(*v).nextthink as f64\E/f32::from_bits((*v).model as u32) as f64/'
	'KILL|each row reads the next edict|s/EDICT_NUM\(i\)/EDICT_NUM(i + 1)/'
	'KILL|file never closed|s/unsafe \{ fclose\(fh\) \};//'
	'KILL|class column right-aligned|s/%-30s %-30s %-40s/%30s %-30s %-40s/'
	# Sv_Edicts_f
	'KILL|map check inverted|s/if unsafe \{ sv\.active \} == 0/if unsafe { sv.active } != 0/'
	'KILL|no-map message printed safe|s/PRINT_NORMAL,(\s+c"This command)/PRINT_SAFE,$1/'
	'KILL|runs without a map|s/(running a map\\n".as_ptr\(\),\s+\);\s+\})\s+return;/$1/'
	'KILL|default file renamed|s/c"edicts.txt".as_ptr\(\)/c"edict.txt".as_ptr()/'
	'KILL|a named file ignored at argc 2|s/if unsafe \{ Cmd_Argc\(\) \} < 2/if unsafe { Cmd_Argc() } < 3/'
)

# select by 1-based index, or all
if [ $# -gt 0 ]; then
	sel=("$@")
else
	sel=()
	for i in "${!mutants[@]}"; do sel+=("$((i + 1))"); done
fi

lib="$work/target/release/libengine_rs.a"
killed=0 equivalent=0 bad=0
for n in "${sel[@]}"; do
	m="${mutants[$((n - 1))]}"
	kind="${m%%|*}"; rest="${m#*|}"
	name="${rest%%|*}"; sub="${rest#*|}"
	file=sv_main_init.rs
	if [[ $kind == MODELS:* ]]; then file=sv_localmodels.rs; kind=${kind#MODELS:}; fi
	src="$crate/src/$file"
	orig="$root/src/$file"
	perl -0pe "$sub" "$orig" >"$src"
	if cmp -s "$src" "$orig"; then
		echo "BROKEN MUTANT #$n (no change): $name" >&2
		exit 2
	fi
	if ! cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$work/target" --features sv_main_init >"$work/build.log" 2>&1; then
		cat "$work/build.log" >&2
		echo "BROKEN MUTANT #$n (does not compile): $name" >&2
		exit 2
	fi
	rc=0
	RUST_LIB="$lib" OUT="$work/run" bash "$here/../map/tests/replay.sh" init >"$work/run.log" 2>&1 || rc=$?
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
	EQUIVALENT:survived) equivalent=$((equivalent + 1)); echo "equivalent #$n: $name (survives, as proved above)" ;;
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict ${why}" ;;
	esac
	cp "$orig" "$src"
done
echo "mutants: ${#sel[@]} run, $killed killed, $equivalent equivalent, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"

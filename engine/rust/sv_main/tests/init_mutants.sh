#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_init differential harness can fail (#469 slice F).
# Applies each mutant to engine/rust/src/sv_main_init.rs in turn, rebuilds
# the archive with sv_main_init, runs run_init_harness.sh without the
# coverage pass, and requires a MISMATCH -- a difference between the Rust and
# the C -- for every mutant except the ones marked EQUIVALENT, whose proofs
# are below, and the CONTROL, which only edits a comment and must survive.
# The file is restored on exit.
#
#   bash engine/rust/sv_main/tests/init_mutants.sh            # all mutants
#   bash engine/rust/sv_main/tests/init_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_init.rs or the harness changes.  HARNESS_CASES sets the case
# count per run (default 20000, enough for every outcome floor).
# Needs perl, cargo, cc -- run inside `nix develop`.
#
# EQUIVALENT, with proofs:
#   * "localmodel bound one tighter": write_localmodel aborts when "*<i>" and
#     its NUL do not fit.  SV_Init calls it for i < MAX_MODELS = 2048, at most
#     four digits, six bytes with the star and the NUL, against
#     sizeof localmodels[0] = 8; the bound changes the answer only for names
#     of seven or more bytes, which no i reaches.
#   * "argc - 1 without wrapping": SvMainInit_Argc() - 1 overflows only for
#     argc == INT_MIN; release builds wrap either way (no overflow checks),
#     so the two spellings compile to the same code.
#
# Mutants that make the port read out of bounds (entvars from the edict's
# start, say, which turns random bytes into function indices) crash the
# harness rather than mismatch, so the list mutates within the layout.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
src="$crate/src/sv_main_init.rs"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
orig="$work/sv_main_init.rs.orig"
cp "$src" "$orig"
trap 'cp "$orig" "$src"' EXIT
export HARNESS_CASES="${HARNESS_CASES:-20000}"
export HARNESS_FAIL_FAST=1

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/initialize King of Hill to world/initialize the King of Hill to world/'
	# Max_Edicts_f
	'KILL|max_edicts note without a map|s/if SvMainInit_Active\(\) != 0 \{\n        CON_Printf\(\n            facts\(\).print_normal/if true {\n        CON_Printf(\n            facts().print_normal/'
	'KILL|max_edicts note only for active 1|s/if SvMainInit_Active\(\) != 0 \{\n        CON_Printf\(\n            facts\(\).print_normal/if SvMainInit_Active() == 1 {\n        CON_Printf(\n            facts().print_normal/'
	'KILL|max_edicts note printed safe|s/facts\(\).print_normal as c_uint,\n            c"max_edicts/facts().print_safe as c_uint,\n            c"max_edicts/'
	# SV_Protocol_f
	'KILL|argc 0 shows instead of usage|s/        1 => \{/        0 | 1 => {/'
	'KILL|argc 3 parses instead of usage|s/        2 => \{/        2 | 3 => {/'
	'KILL|shown name is the next protocol|s/SV_ProtocolName\(\*protocol\),/SV_ProtocolName(*protocol + 1),/'
	'KILL|the verb word is parsed|s/atoi\(Cmd_Argv\(1\)\)/atoi(Cmd_Argv(0))/'
	'KILL|a refused value is still set|s/(f.protocol_hexenwail_1,\n                \);\n)                return;\n/$1/'
	'KILL|refusal lists 19 before 18|s/f.protocol_raven_111,\n                    f.protocol_raven_112,/f.protocol_raven_112,\n                    f.protocol_raven_111,/'
	'KILL|the verb does not mark userset|s/\n            \*SvMainInit_ProtocolUserset\(\) = TRUE;\n/\n/'
	'KILL|the verb marks userset 2|s/(            \*SvMainInit_ProtocolUserset\(\) = )TRUE/${1}2/'
	'KILL|the verb does not store|s/\n            \*protocol = i;\n/\n/'
	'KILL|next-map note without a map|s/if SvMainInit_Active\(\) != 0 \{\n                CON_Printf/if true {\n                CON_Printf/'
	'KILL|usage printed normal|s/f.print_safe as c_uint, c"usage/f.print_normal as c_uint, c"usage/'
	# write_localmodel and the loop
	'KILL|model digits reversed|s/digits\[len - 1 - k\]/digits[k]/'
	'KILL|model name not terminated|s/\n    \*dst.add\(1 \+ len\) = 0;\n/\n/'
	'KILL|model name without its star|s/\*dst = b.\*. as c_char;/*dst = b'"'"'#'"'"' as c_char;/'
	'KILL|model slot padded with a NUL|s/(\*dst.add\(1 \+ len\) = 0;\n)/$1    *dst.add(size - 1) = 0;\n/'
	'EQUIVALENT|localmodel bound one tighter|s/if len \+ 2 > size/if len + 3 > size/'
	'KILL|last model unnamed|s/while i < f.max_models \{/while i < f.max_models - 1 {/'
	'KILL|model slots overlap|s/i as usize \* f.localmodel_size/i as usize * (f.localmodel_size - 1)/'
	# SV_Init's registrations
	'KILL|sv_sound_distance not registered|s/\n    Cvar_RegisterVariable\(f.sv_sound_distance\);\n/\n/'
	'KILL|two registrations swapped|s/Cvar_RegisterVariable\(f.sv_update_player\);\n    Cvar_RegisterVariable\(f.sv_update_monsters\);/Cvar_RegisterVariable(f.sv_update_monsters);\n    Cvar_RegisterVariable(f.sv_update_player);/'
	'KILL|maxspeed gets the movestep callback|s/Cvar_SetCallback\(f.sv_maxspeed, Some\(Host_Callback_Notify\)\)/Cvar_SetCallback(f.sv_maxspeed, Some(SV_DebugMoveStep_Changed))/'
	'KILL|max_edicts callback set early|s/    Cvar_RegisterVariable\(f.sv_maxdatagram\);\n    Cvar_SetCallback\(f.max_edicts, Some\(max_edicts_f\)\);\n/    Cvar_SetCallback(f.max_edicts, Some(max_edicts_f));\n    Cvar_RegisterVariable(f.sv_maxdatagram);\n/'
	'KILL|version stamped one high|s/f.hw_version_num as f32/(f.hw_version_num + 1) as f32/'
	'KILL|version stamped on another name|s/c"hexenwail".as_ptr\(\)/c"hexenwail_version".as_ptr()/'
	'KILL|SV_UserInit skipped|s/\n    SV_UserInit\(\);\n/\n/'
	'KILL|the verbs swapped|s/Some\(sv_edicts_f\)\);\n    Cmd_AddCommand\(c"sv_protocol".as_ptr\(\), Some\(sv_protocol_f\)\)/Some(sv_protocol_f));\n    Cmd_AddCommand(c"sv_protocol".as_ptr(), Some(sv_edicts_f))/'
	'KILL|king of the hill kept|s/\n    \*SvMainInit_KingOfHill\(\) = 0;\n/\n/'
	# SV_Init's -protocol
	'KILL|another parameter checked|s/c"-protocol".as_ptr/c"-proto".as_ptr/'
	'KILL|-protocol first is ignored|s/if i != 0 && i < SvMainInit_Argc/if i > 1 \&\& i < SvMainInit_Argc/'
	'KILL|-protocol next to last ignored|s/i < SvMainInit_Argc\(\).wrapping_sub\(1\)/i < SvMainInit_Argc().wrapping_sub(2)/'
	'EQUIVALENT|argc - 1 without wrapping|s/SvMainInit_Argc\(\).wrapping_sub\(1\)/SvMainInit_Argc() - 1/'
	'KILL|-protocol parses itself|s/add\(i as usize \+ 1\)/add(i as usize)/'
	'KILL|-protocol does not mark userset|s/\n        \*SvMainInit_ProtocolUserset\(\) = TRUE;\n    \}/\n    }/'
	'KILL|a bad protocol is not fatal|s/if p.is_null\(\) \{/if false {/'
	'KILL|Sys_Error reports 0|s/as_ptr\(\),\n            \*protocol,\n            f.protocol_raven_111/as_ptr(),\n            0,\n            f.protocol_raven_111/'
	'KILL|startup line printed normal|s/f.print_termonly as c_uint/f.print_normal as c_uint/'
	# SV_Edicts
	'KILL|file in another base|s/FS_MakePath\(f.fs_userdir,/FS_MakePath(f.fs_userdir + 1,/'
	'KILL|file opened for append|s/c"w".as_ptr\(\)\);/c"a".as_ptr());/'
	'KILL|open failure worded differently|s/c"Could not open %s/c"Could not open: %s/'
	'KILL|edict count one low|s/c"Number of Edicts: %d\\n".as_ptr\(\), SvMain_NumEdicts\(\)/c"Number of Edicts: %d\\n".as_ptr(), SvMain_NumEdicts() - 1/'
	'KILL|server time through a float|s/SvMain_Time\(\)\);/SvMain_Time() as f32 as f64);/'
	'KILL|blank line dropped|s/\n    fprintf\(fh, c"\\n".as_ptr\(\)\);\n/\n/'
	'KILL|the world listed|s/let mut i: c_int = 1;\n    while i < SvMain_NumEdicts/let mut i: c_int = 0;\n    while i < SvMain_NumEdicts/'
	'KILL|one edict past the end|s/while i < SvMain_NumEdicts\(\) \{/while i <= SvMain_NumEdicts() {/'
	'KILL|nextthink truncated|s/\*\(v.add\(f.v_nextthink\) as \*const f32\) as f64/(*(v.add(f.v_nextthink) as *const f32) as i32) as f64/'
	'KILL|classname and model swapped|s/PR_GetString\(int_at\(f.v_classname\)\),\n            PR_GetString\(int_at\(f.v_model\)\),/PR_GetString(int_at(f.v_model)),\n            PR_GetString(int_at(f.v_classname)),/'
	'KILL|think column reads touch|s/function_name\(f, int_at\(f.v_think\)\)/function_name(f, int_at(f.v_touch))/'
	'KILL|use column reads touch|s/function_name\(f, int_at\(f.v_use\)\)/function_name(f, int_at(f.v_touch))/'
	'KILL|function name read 4 bytes on|s/.add\(f.function_s_name\)/.add(f.function_s_name + 4)/'
	'KILL|function stride 4 short|s/func as isize \* f.function_size as isize/func as isize * (f.function_size as isize - 4)/'
	'KILL|nextthink read from the model field|s/v.add\(f.v_nextthink\)/v.add(f.v_model)/'
	'KILL|each row reads the next edict|s/EDICT_NUM\(i\)/EDICT_NUM(i + 1)/'
	'KILL|file never closed|s/\n    fclose\(fh\);\n/\n/'
	'KILL|class column right-aligned|s/%-30s %-30s %-40s/%30s %-30s %-40s/'
	# Sv_Edicts_f
	'KILL|map check inverted|s/if SvMainInit_Active\(\) == 0 \{/if SvMainInit_Active() != 0 {/'
	'KILL|no-map message printed safe|s/facts\(\).print_normal as c_uint,\n            c"This command/facts().print_safe as c_uint,\n            c"This command/'
	'KILL|runs without a map|s/(running a map\\n".as_ptr\(\),\n        \);\n)        return;\n/$1/'
	'KILL|default file renamed|s/c"edicts.txt".as_ptr\(\)/c"edict.txt".as_ptr()/'
	'KILL|a named file ignored at argc 2|s/if Cmd_Argc\(\) < 2 \{/if Cmd_Argc() < 3 {/'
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
	HARNESS_SKIP_COVERAGE=1 RUST_LIB="$lib" OUT="$work/run" \
		bash "$here/run_init_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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
done
cp "$orig" "$src"
echo "mutants: ${#sel[@]} run, $killed killed, $equivalent equivalent, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"

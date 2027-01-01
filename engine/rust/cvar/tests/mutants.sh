#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the release replay, or pass -- command ... to test another oracle.
# A custom command receives the isolated source in $CVAR_MUTANT and must
# return 0 for pass, 1 for test failure, and 2 for any build/link error.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
orig=$here/../../src/cvar.rs
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/src"
export CVAR_MUTANT="$work/src/cvar.rs" CARGO_TARGET_DIR="$work/target"
cp "$orig" "$CVAR_MUTANT"

replay() {
	local args=(test --release --offline --manifest-path "$work/cvar/Cargo.toml" --test replay)
	cargo "${args[@]}" --no-run || return 2
	# Only the scenario child is timed (alarm); compilation is never timed.
	cargo "${args[@]}" || return 1
}
if [[ ${1:-} == -- ]]; then
	shift
	kill_cmd=("$@")
else
	mkdir "$work/cvar" "$work/tests"
	cp -r "$here/../"{Cargo.toml,build.rs,src,tests} "$work/cvar/"
	cp "$here/../../src/"{lib,pr_mod_cvars,strlcpy}.rs "$work/src/"
	cp "$here/../../tests/shared_abi.rs" "$work/tests/"
	kill_cmd=(replay)
fi
log=$work/log
if ! "${kill_cmd[@]}" >"$log" 2>&1; then
	cat "$log" >&2; echo 'Broken unmutated baseline' >&2; exit 2
fi

# Exact source fragments, first occurrence only. No compile-time layout
# assertion can count as a kill: mutants touch runtime behavior only.
mutants=(
	'layout accessor|core::mem::offset_of!(CvarC, name)\n}|core::mem::offset_of!(CvarC, name) + 1\n}'
	'filter ignored|with_flags == 0|true'
	'lock forgotten|(*var).flags \x7c= CVAR_LOCKED|(*var).flags &= !CVAR_LOCKED'
	'unlock all stops early|(*var).flags &= !CVAR_LOCKED;\n            var = (*var).next;|(*var).flags &= !CVAR_LOCKED;\n            break;'
	'missing value|return 0.0;|return 1.0;'
	'config not cleared|CVAR_CONFIG_DIRTY.store(false,|CVAR_CONFIG_DIRTY.store(true,'
	'ROM bypass|flags & (CVAR_ROM \x7c CVAR_LOCKED \x7c CVAR_REGISTERED)|flags & (CVAR_LOCKED \x7c CVAR_REGISTERED)'
	'redundant set fires callback|if unsafe { strcmp(old, value) } == 0 {|if false {'
	'changed bit lost|(*var).flags \x7c= CVAR_CHANGED|(*var).flags &= !CVAR_CHANGED'
	'nonarchive dirties config|if flags & CVAR_ARCHIVE != 0 {|if true {'
	'reallocate equal length|if len != old_len {|if true {'
	'grow only|if len != old_len {|if len > old_len {'
	'old string leaked|Z_Free(old.cast::<c_void>());|// no free'
	'oversize allocation|Z_Malloc((len + 1)|Z_Malloc((len + 2)'
	'integer rounding|(*var).integer = (*var).value as c_int;|(*var).integer = ((*var).value + 0.9) as c_int;'
	'callback dropped|unsafe { callback(var) };|let _ = callback;'
	'float trim disabled|while end > 1 &&|while false && end > 1 &&'
	'integer formatting|c"%i"|c"%+i"'
	'unknown set silent|c"%s: variable %s not found\n"|c""'
	'ROM not restored|(*var).flags \x7c= CVAR_ROM;|(*var).flags &= !CVAR_ROM;'
	'duplicate accepted|if !unsafe { Cvar_FindVar(name) }.is_null() {|if false {'
	'command clash allowed|if unsafe { Cmd_Exists(name) } != 0 {|if false {'
	'list tail lost|(*variable).next = CVAR_VARS;|(*variable).next = core::ptr::null_mut();'
	'numeric spelling ignored|(Some(a), Some(b)) => a == b,|(Some(_), Some(_)) => text_equal(),'
	'text compare inverted|strcmp(current, value) == 0|strcmp(current, value) != 0'
	'cycle direction|c"cycle".as_ptr()) == 0|c"cycle".as_ptr()) != 0'
	'inc amount|as f64 + amount|as f64 - amount'
	'toggle reversed|if value != 0.0 {|if value == 0.0 {'
	'command omitted|add(c"resetcfg"|add(c"resetcfg2"'
	'callback flag|(*var).flags \x7c= CVAR_CALLBACK|(*var).flags &= !CVAR_CALLBACK'
	'alias chain dropped|(*a).target_callback = (*target).callback;|(*a).target_callback = None;'
	'alias mirror dropped|unsafe { Cvar_SetQuick(alias, (*var).string) };|// no mirror'
	'alias target check|if flags & CVAR_REGISTERED == 0 {|if false {'
	'alias capacity|MAX_CVAR_ALIASES: c_int = 64|MAX_CVAR_ALIASES: c_int = 63'
	'alias archived|(*alias).flags &= !CVAR_ARCHIVE;|// leave flags'
	'command unhandled|Cvar_Set((*v).name, Cmd_Argv(1)) };\n    1|Cvar_Set((*v).name, Cmd_Argv(1)) };\n    0'
	'write unarchived|if rules::selected(flags, CVAR_ARCHIVE) {|if true {'
)
survived=0
for mutant in "${mutants[@]}"; do
	IFS='|' read -r name from to <<<"$mutant"
	# Newline escapes separate source lines; preserve C string escapes.
	FROM="$from" TO="$to" perl -0pe '
		s/^const _: \(\) = \{.*?^\};\n//ms or die "layout assertions not found\n";
		for ($ENV{FROM}, $ENV{TO}) { s/\\x7c/|/g; s/\\n(?=[ }])/\n/g }
		s/\Q$ENV{FROM}\E/$ENV{TO}/ or die "source fragment not found: $ENV{FROM}\n";
	' "$orig" >"$CVAR_MUTANT"
	rc=0
	"${kill_cmd[@]}" >"$log" 2>&1 || rc=$?
	case $rc in
		0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
		1) echo "killed: $name"; grep -m1 -E 'FAIL:|panicked at|assertion .*failed' "$log" || true ;;
		*) cat "$log" >&2; echo "BROKEN: $name" >&2; exit 2 ;;
	esac
done
(( survived == 0 )) || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

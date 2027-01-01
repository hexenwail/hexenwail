#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# After --, run a custom check in the private engine crate (1 = mismatch,
# 2 = broken build). Never edit the checkout or reuse its engine archive.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ulimit -c 0
mkdir "$work/rust"
cd "$work/rust"
ln -s "$here/../../../hexenworld" ../hexenworld
cp -R "$here/../../"{src,Cargo.toml,build.rs,sys_unix_dir.c} .
export CARGO_TARGET_DIR=$work/target SYS_UNIX_ENGINE=$PWD

replay() {
    local status=0
    local cargo_test=(cargo test --offline --release --manifest-path "$here/../Cargo.toml")
    "${cargo_test[@]}" --no-run || return 2
    "${cargo_test[@]}" > "$work/tests.log" 2>&1 || status=$?
    cat "$work/tests.log"
    if ((status != 0)); then
        if ((status == 101)) && grep -q '^test result: FAILED' "$work/tests.log"; then return 1; fi
        return 2
    fi
}

if [[ ${1:-} == -- && $# -gt 1 ]]; then
    shift
    check=("$@")
elif (($# == 0)); then
    check=(replay)
else
    echo 'usage: mutants.sh [-- command ...]' >&2
    exit 2
fi
"${check[@]}" > "$work/check.log" 2>&1 || { cat "$work/check.log" >&2; exit 2; }

# macOS always uses Application Support; the XDG branch is compiled out.
legacy='legacy@using_xdg = unsafe { Sys_FileType(dst) } != DIRECTORY;@using_xdg = true;'
if [[ $(uname -s) == Darwin ]]; then
    legacy='legacy@c"Library/Application Support/Hexen2"@c".hexen2"'
fi
mutants=(
    'mkdir-file@&& unsafe { Sys_FileType(path) } == DIRECTORY@'
    'size-nonfile@size as c_long } else { -1@size as c_long } else { 0'
    'copy-short@if remaining != 0 {@if remaining > size as usize {'
    'copy-mtime@HW_UnixUtime(to, modified);@HW_UnixUtime(to, modified + 1);'
    'find-filter@&& unsafe { Sys_FileType(dst) } == FILE@'
    "list-hidden@unsafe { *name } != b'.' as c_char@true"
    'fatal-state@errstate.wrapping_add(1)@errstate.wrapping_add(2)'
    'fatal-log@if unsafe { con_debuglog } != 0@if unsafe { con_debuglog } == 0'
    'quit-shutdown@pub unsafe extern "C" fn Sys_Quit() -> ! {@pub unsafe extern "C" fn Sys_Quit() -> ! { unsafe { exit(0); }'
    'web-fatal@if let Some(notify) = unsafe { HW_UnixWebFatal }@if let Some(notify) = None::<unsafe extern "C" fn(Str)>'
    'web-quit@if let Some(notify) = unsafe { HW_UnixWebQuit }@if let Some(notify) = None::<unsafe extern "C" fn()>'
    'stdout@fputs(text, HW_UnixStdout());@fputs(c"wrong".as_ptr(), HW_UnixStdout());'
    'line-limit@if self.len == 255@if self.len == 254'
    'backspace@self.len.saturating_sub(1)@self.len.saturating_sub(2)'
    'eof@INPUT_DISABLED = true;@INPUT_DISABLED = false;'
    "hw-newline@self.bytes[end] = b'\\n' as c_char;@self.bytes[end] = 0;"
    'hw-tty@b"raw" | b"dumb"@b"raw"'
    'hw-log@if !log.is_null()@if false'
    'clock@usec as f64 / 1e6@usec as f64 / 2e6'
    'year@year / 100 + 19@year / 100 + 20'
    'sleep@ms.wrapping_mul(1000)@ms.wrapping_mul(100)'
    'home@getenv(c"HOME".as_ptr())@getenv(c"XDG_DATA_HOME".as_ptr())'
    "$legacy"
    'explicit-parents@q_strlcpy(dst, path, PATH_MAX);@q_strlcpy(dst, path, 7);'
    'long-path@(PATH_MAX - 50) as c_int@(PATH_MAX - 51) as c_int'
    'dedicated@isDedicated = (COM_CheckParm(c"-dedicated".as_ptr()) != 0)@isDedicated = (COM_CheckParm(c"-dedicated".as_ptr()) == 0)'
    'help-gl@if options & 4 != 0@if options & 4 == 0'
    'devlog@devlog = COM_CheckParm(c"-devlog".as_ptr());@devlog = 0;'
)
survived=0
for mutation in "${mutants[@]}"; do
    IFS=@ read -r name from to <<< "$mutation"
    case $name in
        fatal-state|fatal-log|quit-shutdown|hw-log|help-gl|dedicated|devlog) file=sys_start.rs ;;
        *) file=sys_unix.rs ;;
    esac
    FROM="$from" TO="$to" perl -0pe '
        die "expected one match\n" unless s/\Q$ENV{FROM}\E/$ENV{TO}/g == 1;
    ' "$here/../../src/$file" > "src/$file"
    status=0
    "${check[@]}" > "$work/check.log" 2>&1 || status=$?
    cp "$here/../../src/$file" "src/$file"
    case $status in
        0) echo "SURVIVED $name"; survived=$((survived + 1)) ;;
        1) echo "killed $name" ;;
        *) echo "broken mutant: $name" >&2; cat "$work/check.log" >&2; exit 2 ;;
    esac
done
echo "Killed $((${#mutants[@]} - survived))/${#mutants[@]} sys_unix mutants"
((survived == 0))

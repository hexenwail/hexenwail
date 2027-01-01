#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# -- COMMAND runs a historical gate in a private engine/rust tree. Exit 1
# only for a runtime mismatch, 2 for build/setup errors. Never edit the port.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CARGO_TARGET_DIR="$work/target"
crate="$work/engine/rust"
mkdir -p "$crate/src" "$crate/sys_win/tests"
cp src/{sys_win,sys_start,win_path}.rs "$work/"
cp sys_win_target.c sys_target.h "$crate/"

replay() {
    local target binary tests=()
    for target in sys_win h2ded_target hwsv_target; do
        cargo test --release --offline --manifest-path sys_win/Cargo.toml --features "$target" \
            --test replay --no-run --message-format=json >"$work/build.json" || return 2
        binary=$(sed -n 's/.*"executable":"\([^"]*\)".*/\1/p' "$work/build.json")
        [[ -x $binary ]] || return 2
        tests+=("$binary")
    done
    for binary in "${tests[@]}"; do
        "$binary" || return 1
    done
}

if [[ $# -gt 0 ]]; then
    [[ $1 == -- && $# -gt 1 ]] || { echo "usage: $0 [-- command ...]" >&2; exit 2; }
    shift
    mkdir -p "$work/engine/hexenworld/shared"
    cp ../hexenworld/shared/hufffreq.h "$work/engine/hexenworld/shared/"
    cp -R Cargo.toml build.rs src "$crate/"
    cp -R sys_win/tests/. "$crate/sys_win/tests/"
    kill_cmd=("$@")
else
    mkdir "$crate/tests"
    cp tests/shared_abi.rs "$crate/tests/"
    cp src/{lib,cvar,host_args,zone}.rs "$crate/src/"
    cp sys_win/{Cargo.toml,build.rs} "$crate/sys_win/"
    cp -R sys_win/tests/{fixtures,replay.rs,native.c,process.h} "$crate/sys_win/tests/"
    kill_cmd=(replay)
fi
cd "$crate"
cp "$work"/*.rs src/
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log"; echo 'baseline failed' >&2; exit 2; }

count=0
survived=0
while IFS='|' read -r file name before after; do
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$work/$file.rs" >"src/$file.rs"
    status=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || status=$?
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
        1) echo "killed: $name ($(grep -m1 -E 'panicked at|FAIL sys_win' "$work/log" || true))" ;;
        *) cat "$work/log"; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    cp "$work/$file.rs" "src/$file.rs"
    count=$((count + 1))
done <<'MUTANTS'
sys_win|previous instance|if !previous.is_null() {|if false && !previous.is_null() {
sys_win|argument cap|MAX_ARGS: usize = 50|MAX_ARGS: usize = 49
sys_win|undersize argv|let size = unsafe { Sys_ArgvUTF8Size(count, wide, max) };|let size = unsafe { Sys_ArgvUTF8Size(count, wide, max) }.saturating_sub(1);
sys_win|argv byte spacing|used += n as usize;|used += n as usize - 1;
sys_win|shell release|LocalFree(wide.cast());|if count == 0 { LocalFree(wide.cast()); }
sys_win|fallback split|&& (33..=126).contains(&line[pos])|&& (32..=126).contains(&line[pos])
sys_win|relative program name|*argv = exe;|if argc == 0 { *argv = exe; }
sys_win|root trimming|while end > 1|while end > 0
sys_win|ignore cwd fallback|let rc = unsafe { GetCurrentDirectoryA(cap as u32, dst) } as usize;|let rc = 0usize;
sys_win|report suffix|b".RPT\0"|b".TXT\0"
sys_win|console failure|Couldn't create dedicated server console|Console creation failed
sys_start|skip byteorder|unsafe { COM_ValidateByteorder(); }|if cfg!(feature = "hwsv_target") { unsafe { COM_ValidateByteorder(); } }
sys_win|ACP retry|GetLastError() } == ERROR_NO_UNICODE_TRANSLATION|GetLastError() } == 0
sys_win|mkdir exists|GetLastError() } == ERROR_ALREADY_EXISTS|GetLastError() } == 5
sys_win|transfer action|if rename {|if !rename {
sys_win|maximum file size|low > i32::MAX|low >= i32::MAX
sys_win|directory count| !HWSV {| false {
sys_win|directory truncation|(n as usize - 1).min(63)|(n as usize - 1).min(62)
sys_win|echo when silent|dedicated() && sys_start::sys_nostdout.integer == 0|dedicated()
sys_win|console wrap|self.len.wrapping_add(1)|self.len.wrapping_add(1) & 127
sys_win|world line separator|self.bytes[end] = b'\n'|self.bytes[end] = b' '
sys_win|short read diagnostic|Couldn't read console input|Short console read
sys_win|fatal wait|Sys_DoubleTime() } - begin < 60.0|Sys_DoubleTime() } - begin <= 60.0
sys_win|GUI dialog|if !unsafe { dedicated() } {|if unsafe { dedicated() } {
sys_win|quit console|if CLIENT && unsafe { dedicated() }|if !CLIENT && unsafe { dedicated() }
sys_start|world devlog index|devlog = COM_CheckParm(c"-devlog".as_ptr());|devlog = 1;
sys_win|clock wrap|u32::MAX - start + now|u32::MAX - start + now + 1
sys_win|date month|(0, st.month)|(0, st.day)
sys_start|help priority|b"-?" => return Action::Help|b"-!" => return Action::Help
sys_start|heap scale|wrapping_mul(1024)|wrapping_mul(512)
sys_start|heap failure|Insufficient memory.|Out of memory.
sys_start|dedicated sleep|sleep(1);|sleep(2);
sys_start|world wait|wait(0, 10000)|wait(0, 1000)
sys_start|world heartbeat|HEARTBEAT: f64 = 0.05|HEARTBEAT: f64 = 0.04
sys_start|SDL shutdown|atexit(Sys_SDLShutdown);|if false { atexit(Sys_SDLShutdown); }
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"

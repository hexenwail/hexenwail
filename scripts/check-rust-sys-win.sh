#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Native, offline differential gate for all three Win32 entry points. Each
# invocation starts with pristine process state and runs through real exit.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
crate="$root/engine/rust"
tests="$crate/sys_win/tests"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --manifest-path "$crate/Cargo.toml" --target-dir "$work/target" \
    --offline --release --no-default-features --features sys_win
archive="$work/target/release/libengine_rs.a"

# Both arms use the fixture's Windows and host declarations, not the native
# platform headers. Keep the production C adapters and sys_cmdline.c intact.
touch "$work"/{quakedef,winquake,sys_sdl,debuglog,windows,mmsystem,shellapi,sys_cmdline}.h
common=(ansi many default missing-size alloc-error cwd-root cwd-race cwd-error cwd-long
        files mkdir-error convert-error input events-error read-error read-short fatal timeout quit)
for target in client h2ded hwsv; do
    case "$target" in
        client) caller=hexen2; extra=(previous gui module-error no-dll no-native no-setter console-error handles-error) ;;
        h2ded) caller=hexen2/server; extra=(help version wrap) ;;
        hwsv) caller=hexenworld/server; extra=(help version wrap) ;;
    esac
    dir="$root/engine/$caller"
    case $(uname -s) in
        Darwin) gc=-Wl,-dead_strip ;;
        *) gc=-Wl,--gc-sections ;;
    esac
    for arm in original port; do
        libs=()
        if [[ $arm == original ]]; then
            cp "$tests/original_$target.c" "$work/system_under_test.c"
        else
            cp "$dir/sys_win.c" "$work/system_under_test.c"
            libs=("$archive" "$gc")
        fi
        cc -std=c11 -fshort-wchar -O2 -Wall -Werror -Wno-unused-function -Wno-unused-variable \
            -I"$work" -I"$dir" -D"${target^^}" "$tests/diff_harness.c" "${libs[@]}" -o "$work/$arm"
    done
    cases=("${common[@]}" "${extra[@]}")
    for scenario in "${cases[@]}"; do
        for arm in original port; do
            "$work/$arm" "$scenario" >"$work/$arm.trace" || {
                echo "FAIL sys_win $target $scenario $arm" >&2
                exit 1
            }
        done
        diff -au "$work/original.trace" "$work/port.trace" || {
            echo "FAIL sys_win $target $scenario" >&2
            exit 1
        }
    done
    echo "PASS sys_win $target: ${#cases[@]} process traces match"
done

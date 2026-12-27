#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Recreate the foreground transcripts from the archived C only.
set -euo pipefail
cd "$(dirname "$0")"
suite=native
if [[ ${1:-} == --wasm ]]; then suite=wasm; shift; fi
if [[ $# -gt 1 || ( $# == 1 && $1 != --check ) ]]; then
    echo 'usage: gen_fixtures.sh [--wasm] [--check]' >&2
    exit 2
fi
export TZ=UTC LC_ALL=C
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
work=$(cd "$work" && pwd -P)
bash build.sh generator "$work" "$suite"
fixture=fixtures/$suite.txt

# Match only the exact native path for this scenario. The replay expands
# these tokens independently; a wrong directory is never normalized away.
run() {
    local expected=$1 scenario=$2 status=0 arg home=xdg/hexen2
    shift 2
    printf '@@%s|%s|' "$target" "$scenario"
    if [[ $target == wasm ]]; then
        node "$work/wasm.js" "$scenario" "$@" > "$work/output" 2>&1 || status=$?
    else
        rm -rf "$work/cwd"
        mkdir "$work/cwd"
        (cd "$work/cwd" && HOME=$PWD/profile XDG_DATA_HOME=$PWD/profile/xdg UNIX_SCENARIO=$scenario \
            exec -a hexenwail "$work/$target" "$@") > "$work/output" 2>&1 || status=$?
    fi
    if [[ $status != "$expected" ]]; then
        cat "$work/output" >&2
        echo "FAIL $target $scenario exit $status (expected $expected)" >&2
        exit 1
    fi
    printf '%d' "$status"
    for arg in "$@"; do
        if [[ $scenario == long && $arg != -userdir ]]; then arg='<long>'; fi
        printf '|%s' "$arg"
    done
    printf '\n'
    if [[ $target == wasm ]]; then cat "$work/output"; return; fi
    if [[ $platform == Darwin ]]; then
        home='Library/Application Support/Hexen2'
    elif [[ $scenario == legacy ]]; then home=.hexen2
    elif [[ $scenario == relative ]]; then home=.local/share/hexen2
    fi
    CWD="$work/cwd" awk -v home="$home" -v limit="$limit" '
        function replace(s, from, to,    pos) {
            while ((pos = index(s, from)))
                s = substr(s, 1, pos - 1) to substr(s, pos + length(from))
            return s
        }
        {
            $0 = replace($0, ENVIRON["CWD"] "/profile/" home, "<userdir>")
            $0 = replace($0, ENVIRON["CWD"], "<cwd>")
            $0 = replace($0, "(max " limit ")", "(max <limit>)")
            gsub(/\211/, "<89>")
            print
        }' "$work/output"
}

record() {
    if [[ $suite == wasm ]]; then
        target=wasm
        run 0 loop -heapsize 128
        run 0 quit -heapsize 128
        run 1 fatal -heapsize 128
        return
    fi
    platform=$(uname -s)
    limit=$(( $(getconf PATH_MAX .) - 50 ))
    for target in client web h2ded hwsv; do
        run 0 version -v --help
        run 0 help -ignored '-?' --version
        run 0 help --help
        run 0 default
        run 0 dedicated -dedicated -devlog -heapsize 64
        run 0 missing-size -heapsize
        run 0 console -heapsize 128
        run 0 terminal
        run 0 files
        run 0 quit
        run 1 cwd-error
        run 1 alloc-error -heapsize -1
        run 1 fatal
        run 1 nolog
        run 1 mkdir-error
        if [[ $target == web ]]; then
            run 0 ignore-userdir -userdir -bad
        else
            run 0 explicit -userdir 'custom paths/slot 1'
            run 0 fallback-home
            run 0 legacy
            run 0 relative
            run 1 no-home
            run 1 missing -userdir
            run 1 empty -userdir ''
            run 1 flag -userdir -notadir
            run 1 long -userdir "$(printf '%04100d' 0)"
        fi
        if [[ $target == hwsv ]]; then
            run 0 pipe
            run 0 dumb
            run 0 raw
        fi
    done
}
record > "$work/fixture"
if [[ ${1:-} == --check ]]; then
    diff -u "$fixture" "$work/fixture"
else
    mkdir -p fixtures
    cp "$work/fixture" "$fixture"
fi

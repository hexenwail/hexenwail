#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# The oracle consists only of the historical Win32 entry points and argv code.
set -euo pipefail
cd "$(dirname "$0")"
[[ $# == 0 || ( $# == 1 && $1 == --check ) ]] || { echo "usage: $0 [--check]" >&2; exit 2; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
touch "$work"/{quakedef,winquake,sys_sdl,debuglog,windows,mmsystem,shellapi,sys_cmdline}.h
common=(ansi argv-size-error argv-write-error many default missing-size alloc-error cwd-root cwd-race cwd-error cwd-long
        files mkdir-error convert-error input events-error read-error read-short fatal timeout quit)

record() {
    local sign=$1 scenario=$2 status=0
    "$work/$sign" "$scenario" >"$work/trace" || status=$?
    # Require a real exit (including failures), never a signal or a failed assert.
    perl -0777 -e '
        my ($name, $code) = splice @ARGV, 0, 2;
        my $trace = <>;
        die "bad exit for $name: $code\n" unless $code <= 1 && $trace =~ /^exit=$code errstate=\d+$/m;
        $trace =~ s/\\/\\\\/g;
        $trace =~ s/\n/\\n/g;
        $trace =~ s/([^ -~])/sprintf "\\x%02x", ord $1/ge;
        print "$name $code $trace\n";
    ' "$scenario" "$status" "$work/trace"
}

for target in client h2ded hwsv; do
    case $target in
        client) define=CLIENT; extra=(previous gui module-error no-dll no-native no-setter console-error handles-error sdl-error loop-return) ;;
        h2ded) define=H2DED; extra=(help version wrap ticrate-change) ;;
        hwsv) define=HWSV; extra=(help version wrap) ;;
    esac
    cp "original_$target.c" "$work/system_under_test.c"
    for sign in signed unsigned; do
        cc -std=c11 -fshort-wchar -f"$sign"-char -O2 -Wall -Werror -Wno-unused-function -Wno-unused-variable \
            -I"$work" -D"$define" gen_fixtures.c -o "$work/$sign"
    done
    for scenario in "${common[@]}" "${extra[@]}"; do
        record signed "$scenario" >"$work/s"
        record unsigned "$scenario" >"$work/u"
        if [[ $scenario == input ]]; then
            sed 's/^input /input-signed /' "$work/s"
            sed 's/^input /input-unsigned /' "$work/u"
        else
            diff -u "$work/s" "$work/u" >&2
            cat "$work/s"
        fi
    done >"$work/$target.txt"
    if [[ ${1:-} == --check ]]; then
        diff -u "fixtures/$target.txt" "$work/$target.txt"
    else
        mkdir -p fixtures
        cp "$work/$target.txt" "fixtures/$target.txt"
    fi
done

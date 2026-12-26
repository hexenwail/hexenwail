#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Compare complete foreground process traces and real exit statuses. No game
# assets, network, display, user data or checked-out Git history are needed.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/emscripten"
touch "$work/emscripten/emscripten.h"
export TZ=UTC LC_ALL=C
flags=(-std=gnu11 -O2 -Wall -Werror -Wno-unused-function -Wno-unused-variable
       -ffunction-sections -fdata-sections -Icommon -Iengine/h2shared -I"$work")
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac

run() {
    local expected=$1 scenario=$2 status arm
    shift 2
    for arm in original port; do
        rm -rf "$work/cwd"
        mkdir "$work/cwd"
        status=0
        if [[ $target == wasm ]]; then
            node "$work/$arm.js" "$scenario" "$@" >"$work/$arm.trace" 2>&1 || status=$?
        else
            (cd "$work/cwd" && HOME=$PWD XDG_DATA_HOME=$PWD/xdg UNIX_SCENARIO=$scenario \
                exec -a hexenwail "$work/$arm" "$@") \
                >"$work/$arm.trace" 2>&1 || status=$?
        fi
        if [[ $status != "$expected" ]]; then
            cat "$work/$arm.trace" >&2
            echo "FAIL sys_unix $target $arm $scenario exit $status (expected $expected)" >&2
            exit 1
        fi
    done
    diff -au "$work/original.trace" "$work/port.trace" || {
        echo "FAIL sys_unix $target $scenario" >&2
        exit 1
    }
    count=$((count + 1))
}

# nix develop .#wasm -c scripts/check-rust-sys-unix.sh --wasm
# Exercise the real browser ABI, the return to the C entry point, and both
# JS notifications. The default native gate also covers their C arguments.
if [[ ${1-} == --wasm ]]; then
    target=wasm
    count=0
    triple=wasm32-unknown-emscripten
    cargo build --quiet --offline --release --no-default-features --features sys_unix \
        --manifest-path engine/rust/Cargo.toml --target "$triple" --target-dir "$work/rust"
    for arm in original port; do
        libs=(-DORIGINAL)
        if [[ $arm == port ]]; then
            libs=("$work/rust/$triple/release/libengine_rs.a")
        fi
        emcc -std=gnu11 -O2 -DWEBSOFT -DWEBQUAKE -D_NO_SOUND -Icommon -Iengine/hexen2 -Iengine/h2shared \
            engine/rust/sys_unix/tests/diff_harness.c common/qsnprint.c "${libs[@]}" \
            -sEXIT_RUNTIME=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=node -o "$work/$arm.js"
    done
    run 0 loop -heapsize 128
    run 0 quit -heapsize 128
    run 1 fatal -heapsize 128
    echo "PASS sys_unix wasm: $count Emscripten process traces match"
    exit 0
fi

for target in client web h2ded hwsv; do
    case $target in
        client) feature=sys_unix; defs=(-Iengine/hexen2 -DGLQUAKE -DSDLQUAKE -DGL_DLSYM) ;;
        web) feature=sys_unix; defs=(-Iengine/hexen2 -DWEB_FIXTURE -DWEBSOFT -DWEBQUAKE -D_NO_SOUND -DDEMOBUILD) ;;
        h2ded) feature=sys_unix_server; defs=(-Iengine/hexen2 -DSERVERONLY -DH2MP) ;;
        hwsv) feature=sys_unix_hw; defs=(-Iengine/hexenworld/server -Iengine/hexenworld/shared -DH2W -DSERVERONLY) ;;
    esac
    if [[ $target != web ]]; then
        cargo build --quiet --offline --release --no-default-features --features "$feature" \
            --manifest-path engine/rust/Cargo.toml --target-dir "$work/rust"
    fi
    for arm in original port; do
        libs=()
        if [[ $arm == original ]]; then
            libs=(-DORIGINAL)
        else
            libs=("$work/rust/release/libengine_rs.a" "$gc")
        fi
        "${CC:-cc}" "${defs[@]}" "${flags[@]}" engine/rust/sys_unix/tests/diff_harness.c \
            common/qsnprint.c "${libs[@]}" -lm -o "$work/$arm"
    done
    count=0
    run 0 version -v --help
    run 0 help -ignored -? --version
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
    echo "PASS sys_unix $target: $count process traces match"
done

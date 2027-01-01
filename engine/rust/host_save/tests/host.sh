#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build one implementation only. Both use the engine VM lexer and real streams.
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$0")/../../../.."
work=$1
src=engine/rust/host_save/tests
mkdir -p "$work"
flags=(-std=gnu11 -O2 -ffunction-sections -fdata-sections -Wall -Werror -Wno-comment
       -Wno-unused-function -Iengine/hexen2 -Iengine/h2shared -Iengine/rust -Icommon -I"$work")
{
    echo '#define COM_Parse engine_parse'
    echo '#include "quakedef.h"'
    awk '/^char[ \t]+com_token\[1024\];$/ {p = 1} p {print} p && /^}$/ {exit}' engine/h2shared/common.c
} > "$work/token.c"
if [[ ${2-} == original ]]; then
    flags+=(-Wno-unused-result -ftrivial-auto-var-init=zero)
    sources=("$src/gen_fixtures.c" engine/rust/sv_effect_h2/tests/original.c)
else
    sources=("$src/adapter.c" engine/rust/sv_main/tests/sv_main_target.c engine/rust/sv_effect_h2_target.c
             "$work/rust/release/libengine_rs.a")
fi
for target in listen h2ded; do
    def=-DGLQUAKE
    features=host_save,sv_main_inv,sv_effect_h2,vm_callbacks
    if [[ $target == h2ded ]]; then
        def=-DSERVERONLY
        features+=,h2ded_target
    fi
    if [[ ${2-} != original ]]; then
        cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
            --target-dir "$work/rust" --features "$features"
    fi
    cc "${flags[@]}" "$def" "$work/token.c" common/strlcpy.c "${sources[@]}" \
        -Wl,--gc-sections -lm -o "$work/$target"
done
for target in listen h2ded; do
    host=$(mktemp -d "$work/$target.XXXXXX")
    (cd "$host" && timeout 10 "../$target") > "$work/$target.txt" || {
        tail -40 "$work/$target.txt" >&2
        exit 1
    }
    if [[ ${2-} != original ]]; then
        diff -u "$src/$target.txt" "$work/$target.txt"
        echo "$target: matching save/load events, directory tree and file bytes"
    fi
done

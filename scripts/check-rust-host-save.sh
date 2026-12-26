#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-host-save.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=engine/rust/host_save/tests
flags=(-std=gnu11 -O2 -ffunction-sections -fdata-sections -Wall -Werror -Wno-comment
       -Wno-unused-function -Iengine/hexen2 -Iengine/h2shared -Iengine/rust -Icommon -I"$work")
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features host_save,sv_main_inv,sv_effect_h2
lib=$work/rust/release/libengine_rs.a
# Use real stream sharing and token cursor semantics, including light styles,
# effects, extended inventory, the web submission path and the server VM lexer.
sed -n '/^void Host_SubmitSave(const savedata_t \*sd)/,/^}/p' engine/hexen2/host_async.c > "$work/web_submit.inc"
{
    echo '#include "quakedef.h"'
    awk '/^char[ \t]+com_token\[1024\];$/ {p = 1} p {print} p && /^}$/ {exit}' engine/h2shared/common.c
} > "$work/token.c"
for target in listen h2ded; do
    host=$work/$target
    mkdir -p "$host"/{c,rs}
    def=-DGLQUAKE
    if [[ $target == h2ded ]]; then def=-DSERVERONLY; fi
    cc "${flags[@]}" "$def" -DORACLE -Wno-unused-result -ftrivial-auto-var-init=zero \
        -c "$src/adapter.c" -o "$host/reference.o"
    cc "${flags[@]}" "$def" "$src/adapter.c" "$src/diff.c" "$work/token.c" \
        engine/rust/sv_main_target.c engine/rust/sv_effect_h2_target.c common/strlcpy.c \
        "$host/reference.o" "$lib" -Wl,--gc-sections -lm -o "$host/diff"
    for impl in c rs; do
        (cd "$host/$impl" && timeout 10 ../diff "$impl") > "$host/$impl.trace" || {
            tail -40 "$host/$impl.trace" >&2
            exit 1
        }
    done
    # The oracle's __func__ includes its linker prefix.
    sed -i 's/c_SaveGamestate:/SaveGamestate:/g; s/c_Host_SaveGameToName:/Host_SaveGameToName:/g' "$host/c.trace"
    diff -u "$host/c.trace" "$host/rs.trace"
    diff -ru "$host/c" "$host/rs"
    echo "$target: $(wc -l < "$host/c.trace") matching save/load trace lines and byte-identical slots and hub files"
done

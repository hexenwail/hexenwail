#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-client.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features pr_exec_live,vm_callbacks
# Keep only the reachable image, validator and string services.
ccflags=(-std=gnu11 -fno-strict-aliasing -ffunction-sections -fdata-sections
    -Icommon -Iengine/h2shared -Iengine/hexen2 -Iengine/rust)
for renderer in gl soft; do
    if [[ $renderer == gl ]]; then flags=(-DGLQUAKE); else flags=(-DWEBSOFT -DWEBQUAKE); fi
    cc "${ccflags[@]}" "${flags[@]}" -c engine/h2shared/pr_edict.c -o "$work/c.o"
    cc "${ccflags[@]}" "${flags[@]}" -DPR_EXEC_LIVE -c engine/h2shared/pr_edict.c -o "$work/live.o"
    build=(cc "${ccflags[@]}" "${flags[@]}" -O2 -Wall -Werror -Wl,--gc-sections
        engine/rust/pr_client/tests/diff_harness.c common/crc.c common/qsnprint.c)
    "${build[@]}" "$work/c.o" -lm -o "$work/c"
    "${build[@]}" -DPR_EXEC_LIVE "$work/live.o" "$work/rust/release/libengine_rs.a" -lm -o "$work/live"
    "$work/c" > "$work/c.trace"
    "$work/live" > "$work/live.trace"
    diff -u "$work/c.trace" "$work/live.trace"
    echo "$renderer: CSQC admission, entry arguments, builtin actions and return words, abort and image restoration matched"
done

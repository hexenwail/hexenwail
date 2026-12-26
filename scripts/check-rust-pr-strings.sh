#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-strings.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cargo build --quiet --offline --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/rust" --features pr_exec_live
# Compile just the private VM tables and their lookup/storage functions.
sed -n '
    /^dprograms_t[[:space:]]*\*progs;/,/^static.*\*pr_globaldefs;/p
    /^#define[[:space:]]*MAX_FIELD_LEN/,/^static field_cache_t \*previous_field/p
    /^\/\* pr_strings.rs /i #ifdef PR_EXEC_LIVE
    /^\/\* pr_strings.rs /,/^#if !defined(H2W)/ { /^#if !defined(H2W)/!p; }
    /^eval_t \*GetEdictFieldValue(/,/^}/p
    /^#define[[:space:]]*PR_STRING_ALLOCSLOTS/,$p
' engine/h2shared/pr_edict.c > "$work/dictionary.inc"
sed -n '/^int q_strcasecmp(/,/^}/p' engine/h2shared/common.c >> "$work/dictionary.inc"
for target in listen h2ded hwsv; do
    case $target in
        listen) flags=(-DGLQUAKE -Iengine/hexen2) ;;
        h2ded) flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    build=(cc -std=gnu11 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -ffunction-sections
        -fdata-sections -Wl,--gc-sections -Icommon -Iengine/h2shared -Iengine/rust
        "${flags[@]}" -I"$work" engine/rust/pr_strings/tests/diff_harness.c)
    "${build[@]}" -o "$work/c"
    "${build[@]}" -DPR_EXEC_LIVE "$work/rust/release/libengine_rs.a" -o "$work/live"
    for lane in c live; do
        "$work/$lane" > "$work/$lane.trace"
        for test in offset slot field global function folded; do
            status=0
            "$work/$lane" "$test" >> "$work/$lane.trace" || status=$?
            if (( status != 77 )); then
                echo "$target $lane $test: expected Host_Error, got status $status" >&2
                exit 1
            fi
        done
    done
    diff -u "$work/c.trace" "$work/live.trace"
    echo "$target: C and Rust string storage, fields, functions and errors matched"
done

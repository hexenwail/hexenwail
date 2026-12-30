#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
crate=engine/rust/cl_entities_hw
bash "$crate/tests/gen_fixtures.sh" --check
records=$(grep -cvE '^(#|$)' "$crate/tests/fixtures/cl_entities_hw.txt")
if ((records < 497)); then
    echo "FAIL: cl_entities_hw fixture has only $records records" >&2
    exit 1
fi
if ! cargo test --release --offline --manifest-path "$crate/Cargo.toml" >"$work/replay" 2>&1; then
    cat "$work/replay" >&2
    exit 1
fi
cat "$work/replay"
for test in replay_entity_stream delta_source_and_clock; do
    grep -Fxq "test $test ... ok" "$work/replay" || { echo "FAIL: $test did not pass" >&2; exit 1; }
done

# A separate C ABI smoke keeps the integrated client's header, linker and
# panic=abort archive in the gate. No original parser is linked here.
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features cl_entities_hw,cl_predict_hw
cc -std=gnu11 -O2 -Wall -Werror -DGLQUAKE -DH2W_INTEGRATED \
    -Iengine/hexen2 -Iengine/h2shared -Icommon "$crate/tests/abi.c" \
    "$work/target/release/libengine_rs.a" "$gc" -lm -o "$work/abi"
"$work/abi"

# Exercise Siege resync through the production MSG reader and clock ABI.
cc -std=gnu11 -O2 -Wall -Wextra -Werror -DGLQUAKE -DH2W_INTEGRATED \
    -Iengine/hexen2 -Iengine/h2shared -Icommon scripts/hw_clock_test.c \
    "$work/target/release/libengine_rs.a" "$gc" -lm -o "$work/clock"
"$work/clock"

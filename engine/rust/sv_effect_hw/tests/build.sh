#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Sourced by the fixture audit, replay and isolated mutant runner.
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
flags=(-DH2W -DSERVERONLY -I"$engine/hexenworld/server" -I"$engine/hexenworld/shared"
       -I"$engine/h2shared" -I"$engine/../common" -std=gnu11 -Wall -Wno-unused-function
       -ffunction-sections -fdata-sections)
ieee=(-fno-fast-math -ffp-contract=off)
case $(uname -s) in
	Darwin) gc=-Wl,-dead_strip ;;
	*) gc=-Wl,--gc-sections ;;
esac
export EFFECT_TIMEOUT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 400)}

compile_driver() {
	cc "${flags[@]}" "${ieee[@]}" -DVM_CALLBACKS -O2 -c "$here/gen_fixtures.c" -o "$OUT/driver.o"
}

link_driver() { # production adapter, release archive
	cc "${flags[@]}" "${ieee[@]}" -DVM_CALLBACKS -O2 "$OUT/driver.o" "$1" "$2" "$gc" -lm -o "$EFFECT_DRIVER"
}

replay() {
	cargo test --offline --release --manifest-path "$here/../Cargo.toml" --target-dir "$OUT/replay-target" "$@"
}

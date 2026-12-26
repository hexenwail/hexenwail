#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
engine=$root/engine
tests=$engine/rust/sv_redirect_hw/tests
if [[ -n ${WORKDIR:-} ]]; then mkdir -p "$WORKDIR"; fi
work=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/sv-redirect-hw.XXXXXX")
trap 'rm -rf "$work"' EXIT
cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
	--target-dir "$work/target" --features sv_redirect_hw
flags=(-std=gnu11 -DH2W -DSERVERONLY -Wall -Wno-unused-function -ffunction-sections -fdata-sections
	-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared" -I"$engine/h2shared" -I"$root/common")
# The oracle's sender AND receiver use the original C wire primitives. Rename
# the objects after compilation so __thisfunc__ in overflow errors stays exact.
(
	cd "$work"
	for src in msg_io sizebuf; do
		cc "${flags[@]}" -O2 -c "$engine/h2shared/$src.c" -o "$src.o"
	done
	nm -g --defined-only -P msg_io.o sizebuf.o |
		awk '/^(MSG_|SZ_|msg_)/ {print $1, "c_" $1}' > rename
	echo 'CON_Printf c_CON_Printf' >> rename
	for obj in msg_io.o sizebuf.o; do objcopy --redefine-syms=rename "$obj"; done
	for symbol in SV_BeginRedirect SV_EndRedirect SV_ClientPrintf SV_BroadcastPrintf \
		SV_BroadcastCommand sv_redirected clients_multicast; do
		echo "$symbol c_$symbol" >> rename
	done
	build_run() {
		cc "${flags[@]}" "$@" -c "$tests/original.c" -o original.o
		objcopy --redefine-syms=rename original.o
		cc "${flags[@]}" "$@" "$tests/diff_harness.c" "$engine/hexenworld/server/sv_send.c" \
			"$root/common/strlcat.c" "$root/common/qsnprint.c" original.o sizebuf.o msg_io.o \
			target/release/libengine_rs.a -Wl,--gc-sections -lm -o redirect_diff
		./redirect_diff
	}
	build_run -O2 -ffast-math
	build_run -Og --coverage
	gcov original.o >/dev/null
	if grep -E '^ *(#####|=====):' original.c.gcov; then
		echo 'FAIL: unexecuted redirect oracle lines' >&2
		exit 1
	fi
	echo "sv_redirect_hw: every executable C oracle line covered ($(grep -cE '^ *[0-9]+\*?:' original.c.gcov))"
)

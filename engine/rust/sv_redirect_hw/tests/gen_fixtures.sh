#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
engine=$(cd "$here/../../.." && pwd)
common=$engine/../common
fixture=$here/fixtures/sv_redirect_hw.txt
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mode=${1:-generate}
case "$mode:$#" in
	generate:0|--check:1) ;;
	--adapter:2) archive=$(realpath "$2") ;;
	*) echo "usage: $0 [--check | --adapter libengine_rs.a]" >&2; exit 2 ;;
esac
cd "$work"
flags=(-std=gnu11 -DH2W -DSERVERONLY -Wall -Wno-unused-function -ffunction-sections -fdata-sections
	-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared" -I"$engine/h2shared" -I"$common")
link=('-Wl,--gc-sections,--wrap=q_vsnprintf,--wrap=fflush,--wrap=MSG_WriteByte,--wrap=MSG_WriteString' -lm)
cc "${flags[@]}" -O2 -c "$engine/h2shared/msg_io.c" -o msg_io.o
if [[ $mode == --adapter ]]; then
	# Real adapter + Rust archive -> C receiver, distinct from generation.
	# Keep only the reader names visible to the driver; MSG_Write* stays Rust.
	nm -g --defined-only -P msg_io.o | awk '/^(MSG_|msg_)/ {print $1, "c_" $1}' >rename
	objcopy --redefine-syms=rename msg_io.o
	flags+=(-DNET_SendPacket=HWNET_SendPacket -DMSG_BeginReadingFrom=c_MSG_BeginReadingFrom -DMSG_ReadByte=c_MSG_ReadByte
		-Dmsg_readcount=c_msg_readcount -Dmsg_badread=c_msg_badread)
	sender=$engine/hexenworld/server/sv_send.c
	wire=("$archive")
else
	cc "${flags[@]}" -O2 -c "$engine/h2shared/sizebuf.c" -o sizebuf.o
	sender=$here/original.c
	wire=(sizebuf.o "$common/strlcat.c")
fi
capture() {
	local out=$1
	shift
	cc "${flags[@]}" "$@" -c "$sender" -o sender.o
	cc "${flags[@]}" "$@" "$here/gen_fixtures.c" "$common/qsnprint.c" sender.o msg_io.o \
		"${wire[@]}" "${link[@]}" -o record
	./record >"$out"
}
capture release -O2 -ffast-math
capture coverage -Og --coverage
diff -u release coverage
if [[ $mode != --adapter ]]; then
	gcov sender.o >/dev/null
	if grep -E '^ *(#####|=====):' original.c.gcov; then
		echo 'FAIL: unexecuted redirect oracle lines' >&2; exit 1
	fi
	covered=$(grep -cE '^ *[0-9]+\*?:' original.c.gcov)
	(( covered >= 77 )) || { echo "FAIL: only $covered executable lines covered" >&2; exit 1; }
	echo "sv_redirect_hw: every executable C oracle line covered ($covered)"
fi
if [[ $mode == generate ]]; then
	mkdir -p "${fixture%/*}"
	cp release "$fixture"
else
	diff -u "$fixture" release
fi

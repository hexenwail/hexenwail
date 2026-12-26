#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build libengine_rs.a with --features tool_io (or tools). Both binaries use
# the same command and I/O services, including actual on-disk archive copies.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rust=$(cd "$here/../.." && pwd)
root=$(cd "$rust/../.." && pwd)
common=$root/utils/common
lib=${RUST_LIB:-$rust/target/release/libengine_rs.a}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-O2 -Wall -I"$common" -I"$root/common")
deps=("$common/cmdlib.c" "$common/util_io.c" "$root/common/qsnprint.c" "$lib" -Wl,--gc-sections)

# Localize the C oracle after compilation: source-level renames would change
# __func__ in diagnostics, and Rust can share codegen units with the I/O port.
cc "${flags[@]}" -r "$here/diff_harness.c" "$common/pathutil.c" "$common/qdir.c" -o "$work/oracle.o"
objcopy --keep-global-symbol=main "$work/oracle.o"
cc "${flags[@]}" "$work/oracle.o" "${deps[@]}" -o "$work/oracle"
cc "${flags[@]}" "$here/diff_harness.c" "${deps[@]}" -o "$work/port"

mkdir -p "$work/h2mp/data1"
cd "$work/h2mp/data1"
printf 'model\000\377data' >source.dat
for exe in oracle port; do
	"$work/$exe" >"$work/$exe.out"
	cmp source.dat archive/data1/source.dat
	rm archive/data1/source.dat
	for mode in extension temp base append unset missing no-game cwd arg-rel arg-abs path-rel path-abs archive; do
		status=0
		"$work/$exe" "$mode" >>"$work/$exe.out" || status=$?
		if [[ $status != 1 ]]; then
			echo "$exe: $mode exited $status, expected COM_Error" >&2
			exit 1
		fi
	done
done
cmp "$work/oracle.out" "$work/port.out"
echo 'tool_path: filename parts, qdir expansion, archive bytes and errors match C'

#!/usr/bin/env bash
#
# check-rust-wad.sh -- gate for the Rust port of engine/h2shared/wad.c.
#
# Replay the client wad.c fixtures in release, then regenerate them with the C
# original. The observations include each entire mapping, pointer offsets,
# file loads and releases, the fatal paths and their half-updated globals.
#
# The CMake half checks the engine build every gate shares
# (scripts/lib/rust-gate.sh), and covers the shape this port introduced: only
# hexenwail ever compiled wad.c (h2ded removed it -- gfx.wad lumps are
# renderer-only data -- and HWSV_SOURCES never listed it), so hexenwail is the
# only target with a caller, and the other two may only ever have the
# unreferenced archive member pulled in for another port.
#
# --engine is opt-in.  host.c and gl_vidsdl.c call W_LoadWadFile("gfx.wad") at
# startup and the client and menu draw every character, icon and backtile from
# those lumps, so an ON/OFF console diff reaches the code under test -- unlike
# info_str, whose only smoke arm dies before any Info_ call.  It resolves the
# demo data and Xvfb out of nix itself, so it needs network (or a populated
# store).
#
# Requires cc, cargo/rustc, cmake and nm -- run inside `nix develop`.
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

run_engine=0
for arg in "$@"; do
	case "$arg" in
		-h|--help) sed -n '2,/^# SPDX/p' "$0"; exit 0 ;;
		--engine) run_engine=1 ;;
		*) echo "unknown argument: $arg (try --help)" >&2; exit 2 ;;
	esac
done

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"
crate="$root/engine/rust"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
# The four exported functions, and separately the three exported globals: nm
# reports those as .bss/data symbols rather than text.
symbols=(W_LoadWadFile W_GetLumpinfo W_GetLumpName SwapPic)
globals=(wad_numlumps wad_lumps wad_base)
accessors=(LumpInfoC_sizeof LumpInfoC_offsetof_name WadInfoC_sizeof \
	QPicC_sizeof Wad_LittleLong)

for tool in cc cargo cmake nm; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

echo "== 1. frozen wad.c observations and name/alignment grid =="
replay_log="$work/replay.log"
if ! cargo test --release --offline --manifest-path "$crate/wad/Cargo.toml" >"$replay_log" 2>&1; then
	cat "$replay_log" >&2
	exit 1
fi
for t in layout_and_endian replay name_and_alignment_grid; do
	grep -Fxq "test $t ... ok" "$replay_log" || {
		echo "FAIL: $t did not run and pass" >&2
		cat "$replay_log" >&2
		exit 1
	}
done
records=$(grep -cvE '^(#|$)' "$crate/wad/tests/fixtures/wad.txt")
if [ "$records" -lt 80 ]; then
	echo "FAIL: wad fixture has $records records, below the 80 floor" >&2
	exit 1
fi
echo "  wad replay ok ($records records)"

echo
echo "== 2. the fixture still matches engine/h2shared/wad.c =="
bash "$crate/wad/tests/gen_fixtures.sh" --check

echo
echo "== 3. the engine build: hexenwail, h2ded and hwsv =="
engine_build=$(rust_gate_engine_build "$work")
echo "  $engine_build"

echo
echo "== 4. the archive exports the whole ABI exactly once =="
archive="$engine_build/rust/client/libengine_rs.a"
[ -f "$archive" ] || { echo "FAIL: $archive was not built" >&2; exit 1; }
for sym in "${symbols[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
# wad_numlumps is an `int`, wad_lumps a `lumpinfo_t *` and wad_base a `byte *`;
# their values and offsets are checked after every operation by the replay.
for sym in "${globals[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " [BbDd] $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
# The fixture records layout and endian answers from wad.h and LittleLong.
for sym in "${accessors[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
echo "  libengine_rs.a: ${#symbols[@]}/${#symbols[@]} functions, ${#globals[@]}/${#globals[@]} globals and ${#accessors[@]}/${#accessors[@]} accessors once"

echo
echo "== 5. exactly one wad definition where it is reachable =="
# hexenwail is the only target with a caller -- the renderer, the menu and the
# status bar -- so it must define every function, and all three globals.
for sym in "${symbols[@]}"; do
	n=$(nm "$engine_build/bin/hexenwail" | grep -cE " [Tt] $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: hexenwail: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
for sym in "${globals[@]}"; do
	n=$(nm "$engine_build/bin/hexenwail" | grep -cE " [BbDd] $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: hexenwail: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
echo "  hexenwail: ${#symbols[@]}/${#symbols[@]} functions and ${#globals[@]}/${#globals[@]} globals exactly once"
# h2ded removes wad.c from its source list and hwsv never had it, so neither has
# a caller: a definition there is the unreferenced archive member being pulled
# in for another port, which is allowed but must never be more than one.
for bin in h2ded hwsv; do
	path="$engine_build/bin/$bin"
	[ -x "$path" ] || { echo "FAIL: $path was not built" >&2; exit 1; }
	for sym in "${symbols[@]}"; do
		n=$(nm "$path" | grep -cE " [Tt] $sym\$" || true)
		if [ "$n" -gt 1 ]; then
			echo "FAIL: $bin: $sym is defined $n times, expected at most 1" >&2
			exit 1
		fi
	done
	for sym in "${globals[@]}"; do
		n=$(nm "$path" | grep -cE " [BbDd] $sym\$" || true)
		if [ "$n" -gt 1 ]; then
			echo "FAIL: $bin: $sym is defined $n times, expected at most 1" >&2
			exit 1
		fi
	done
	echo "  $bin: every wad symbol at most once (no caller in this target)"
done
stray=$(find "$engine_build" -name 'wad.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray wad.c.o object(s) in the engine build" >&2
	exit 1
}

if [ "$run_engine" -eq 1 ]; then
	echo
	echo "== 6. engine smoke: this engine against a C-only reference =="
	# Reuses the hashindex smoke arm verbatim -- it starts the client, the
	# dedicated server and, where data allows, loads a map, and diffs the two
	# logs.  W_LoadWadFile runs during client startup (host.c:1555,
	# gl_vidsdl.c:2460) and every character, icon and backtile is drawn out of
	# those lumps, so the client half of this diff goes through the port.
	demo="$(nix build "$root#demodata" --no-link --print-out-paths)/share/hexenwail"
	xvfb="$(nix build nixpkgs#xvfb --no-link --print-out-paths)/bin/Xvfb"
	DEMO_DIR="$demo" \
	ON_BIN="$engine_build/bin/hexenwail" \
	OFF_BIN="$(rust_gate_reference_bin)" \
	XVFB="$xvfb" \
	WORK="$work/smoke" \
		"$root/engine/rust/hashindex/tests/run_engine_smoke.sh" wad
fi

echo
echo "PASS: Rust wad -- frozen client mapping and observer traces match,"
echo "      one definition in hexenwail and no stray wad.c object."

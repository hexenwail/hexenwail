#!/usr/bin/env bash
#
# check-rust-link-ops.sh -- gate for the Rust port of h2shared/link_ops.c.
#
# Replay frozen C lists against the Rust operations: normalised topology,
# forward and backward walks, stale pointers, empty lists and aliased inserts.
# Re-derive the fixture from link_ops.c to catch drift. The CMake half
# proves the engine build every gate shares
# (scripts/lib/rust-gate.sh) links it exactly once per binary with no C object
# left in the build.
#
# The --engine arm adds the end-to-end half: it runs the REAL ENGINE with the
# Rust link_ops and with the C original, on a real map load, and diffs the
# output.  SV_LinkEdict and SV_TouchLinks in engine/hexen2/world.c are the call
# sites it reaches, and a map load drives both.  It is opt-in because it needs
# the demo game data and Xvfb, which CI does not provide.
#
# USAGE
#
#   ./scripts/check-rust-link-ops.sh            # fixture replay + C audit + CMake gate
#   ./scripts/check-rust-link-ops.sh --engine   # ... plus the engine smoke
#
# Requires cc, cargo/rustc, cmake and nm -- run inside `nix develop`.
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

run_engine=0
for arg in "$@"; do
	case "$arg" in
		--engine) run_engine=1 ;;
		-h|--help) sed -n '2,/^# SPDX/p' "$0"; exit 0 ;;
		*) echo "unknown argument: $arg (try --help)" >&2; exit 2 ;;
	esac
done

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"
crate="$root/engine/rust"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
symbols=(ClearLink RemoveLink InsertLinkBefore InsertLinkAfter)

for tool in cc cargo cmake nm; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

echo "== 1. build the consolidated crate with all migrated subsystems =="
cargo build --release --offline \
	--manifest-path "$crate/Cargo.toml" \
	--features hashindex,mathlib,sizebuf,crc,link_ops

echo
echo "== 2. replay frozen link_ops.c lists and exercise every relink position =="
replay_log="$work/replay.log"
if ! cargo test --release --offline --manifest-path "$crate/link_ops/Cargo.toml" >"$replay_log" 2>&1; then
	echo "FAIL: link_ops fixture replay failed" >&2
	cat "$replay_log" >&2
	exit 1
fi
for test_name in replay_c_fixtures remove_twice_and_relink_in_every_gap; do
	grep -Fxq "test $test_name ... ok" "$replay_log" || {
		echo "FAIL: $test_name did not run and pass" >&2
		cat "$replay_log" >&2
		exit 1
	}
done
fixture="$crate/link_ops/tests/fixtures/link_ops.txt"
records=$(grep -cvE '^(#|$)' "$fixture" || true)
if [ "$records" -lt 100 ]; then
	echo "FAIL: link_ops fixture has $records records, below the 100 floor" >&2
	exit 1
fi
echo "  replay_c_fixtures ok ($records records)"

echo
echo "== 2b. check the fixture against engine/h2shared/link_ops.c =="
bash "$crate/link_ops/tests/gen_fixtures.sh" --check

echo
echo "== 3. the engine build: hexenwail, h2ded and hwsv =="
engine_build=$(rust_gate_engine_build "$work")
echo "  $engine_build"

echo
echo "== 4. exactly one link_ops definition per binary =="
# The archive must export the whole C ABI.  In a linked binary,
# InsertLinkAfter has no engine caller (world.c links everything through
# InsertLinkBefore), so whether it survives depends on how the linker
# partitions the archive; require it at most once there, and every called
# symbol exactly once.
archive="$engine_build/rust/client/libengine_rs.a"
[ -f "$archive" ] || { echo "FAIL: $archive was not built" >&2; exit 1; }
for sym in "${symbols[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
echo "  libengine_rs.a: ${#symbols[@]}/${#symbols[@]} symbols exported exactly once"
for bin in hexenwail h2ded hwsv; do
	path="$engine_build/bin/$bin"
	[ -x "$path" ] || { echo "FAIL: $path was not built" >&2; exit 1; }
	for sym in "${symbols[@]}"; do
		n=$(nm "$path" | grep -cE " [Tt] $sym\$" || true)
		if [ "$sym" = InsertLinkAfter ]; then
			[ "$n" -le 1 ] && continue
		elif [ "$n" -eq 1 ]; then
			continue
		fi
		echo "FAIL: $bin: $sym has $n definitions" >&2
		exit 1
	done
	echo "  $bin: called link_ops symbols exactly once, InsertLinkAfter at most once"
done
stray=$(find "$engine_build" -name 'link_ops.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray link_ops.c.o object(s) in the engine build" >&2
	exit 1
}

if [ "$run_engine" -eq 1 ]; then
	echo
	echo "== 5. engine smoke: this engine against a C-only reference =="
	reference=$(rust_gate_reference_bin)
	demo="$(nix build "$root#demodata" --no-link --print-out-paths)/share/hexenwail"
	xvfb="$(nix build nixpkgs#xvfb --no-link --print-out-paths)/bin/Xvfb"
	DEMO_DIR="$demo" \
	ON_BIN="$engine_build/bin/hexenwail" \
	OFF_BIN="$reference" \
	XVFB="$xvfb" \
	WORK="$work/smoke" \
		"$root/engine/rust/hashindex/tests/run_engine_smoke.sh" link_ops
fi

echo "PASS: Rust link_ops -- fixture replay and C audit green, the consolidated"
echo "      archive links exactly one symbol per target, and no link_ops.c"
echo "      object is left in the engine build."

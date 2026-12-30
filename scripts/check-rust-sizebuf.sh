#!/usr/bin/env bash
#
# check-rust-sizebuf.sh -- gate for the Rust port of h2shared/sizebuf.c.
#
# The replay checks caller-owned layout, interior pointer returns, allocation,
# exact bytes, overflow state and diagnostics against C fixtures. The CMake
# half proves the engine build every gate shares (scripts/lib/rust-gate.sh)
# links it exactly once per binary with no C object left in the build.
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
symbols=(SZ_Init SZ_Clear SZ_GetSpace SZ_Write SZ_Print)

for tool in cc cargo cmake nm; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

echo "== 1. build the consolidated crate with hashindex, mathlib and sizebuf =="
cargo build --release --offline \
	--manifest-path "$crate/Cargo.toml" \
	--features hashindex,mathlib,sizebuf
archive="${CARGO_TARGET_DIR:-$crate/target}/release/libengine_rs.a"
for sym in "${symbols[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: $archive: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
echo "  libengine_rs.a: 5/5 symbols exported exactly once"

echo
echo "== 2. sizebuf fixture replay and boundary grid =="
replay_log="$work/replay.log"
if ! cargo test --release --offline --manifest-path "$crate/sizebuf/Cargo.toml" >"$replay_log" 2>&1; then
	cat "$replay_log" >&2
	exit 1
fi
for test_name in replay_c_fixtures reservation_and_copy_grid print_restart_preserves_guard_and_retained_suffix; do
	grep -q "^test $test_name \.\.\. ok\$" "$replay_log" || {
		echo "FAIL: $test_name did not run and pass" >&2
		cat "$replay_log" >&2
		exit 1
	}
done
records=$(grep -cvE '^(#|$)' "$crate/sizebuf/tests/fixtures/sizebuf.txt")
if [ "$records" -lt 100 ]; then
	echo "FAIL: too few sizebuf records ($records)" >&2
	exit 1
fi
echo "  replay_c_fixtures ok ($records records); reservation grid and print restart guard ok"

echo
echo "== 2b. fixture still matches engine/h2shared/sizebuf.c =="
"$crate/sizebuf/tests/gen_fixtures.sh" --check

echo
echo "== 3. the engine build: hexenwail, h2ded and hwsv =="
engine_build=$(rust_gate_engine_build "$work")
echo "  $engine_build"

echo
echo "== 4. exactly one sizebuf definition per binary =="
for bin in hexenwail h2ded hwsv; do
	path="$engine_build/bin/$bin"
	[ -x "$path" ] || { echo "FAIL: $path was not built" >&2; exit 1; }
	for sym in "${symbols[@]}"; do
		n=$(nm "$path" | grep -cE " [Tt] $sym\$" || true)
		if [ "$n" -ne 1 ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected exactly 1" >&2
			exit 1
		fi
	done
	echo "  $bin: 5/5 symbols exactly once"
done
stray=$(find "$engine_build" -name 'sizebuf.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray sizebuf.c.o object(s) in the engine build" >&2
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
		"$root/engine/rust/hashindex/tests/run_engine_smoke.sh" sizebuf
fi

echo "PASS: Rust sizebuf -- fixture replay green, the consolidated"
echo "      archive links exactly one symbol per target, and no sizebuf.c"
echo "      object is left in the engine build."

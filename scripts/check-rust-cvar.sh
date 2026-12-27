#!/usr/bin/env bash
#
# check-rust-cvar.sh -- gate for the Rust port of engine/h2shared/cvar.c.
#
# The fixture replay runs every scenario in a fresh process (the list and
# aliases are private statics). It compares layout, ordered node snapshots,
# callbacks, diagnostics, command and config bytes, and zone events. Rebuild
# the fixture from the original C too: cvar.c has no target-specific arms.
#
# --engine is opt-in, as in the wad gate.  cvar registration runs at startup
# (Cvar_Init registers the console commands and every subsystem registers its
# own variables), so an ON/OFF console diff reaches the port; it resolves the
# demo data and Xvfb out of nix itself, so it needs network (or a populated
# store) and a C-only reference hexenwail.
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
crate="$root/engine/rust"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"

# The exported surface, in cvar.h order, and separately the struct-layout
# accessors the replay and engine/rust/tests/abi_layout.c call.
symbols=(
	Cvar_RegisterVariable Cvar_SetCallback Cvar_RegisterAlias Cvar_Set
	Cvar_SetValue Cvar_Reset Cvar_HasValue Cvar_Init Cvar_SetROM
	Cvar_SetValueROM Cvar_SetQuick Cvar_SetValueQuick Cvar_VariableValue
	Cvar_VariableString Cvar_Command Cvar_WriteVariables
	Cvar_MarkConfigDirty Cvar_ConfigDirty Cvar_ConfigWritten Cvar_FindVar
	Cvar_FindVarAfter Cvar_LockVar Cvar_UnlockVar Cvar_UnlockAll
)
accessors=(
	CvarC_sizeof CvarC_alignof CvarC_offsetof_name CvarC_offsetof_string
	CvarC_offsetof_flags CvarC_offsetof_value CvarC_offsetof_integer
	CvarC_offsetof_callback CvarC_offsetof_next CvarC_offsetof_default_string
)

for tool in cc cargo cmake nm; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

echo "== 1. build the crate with cvar alone =="
cargo build --release --offline \
	--manifest-path "$crate/Cargo.toml" \
	--features cvar

echo
echo "== 2. cvar C fixture audit, isolated replay and zone grid =="
"$crate/cvar/tests/gen_fixtures.sh" --check
replay_log="$work/cvar-replay.log"
if ! cargo test --release --offline --manifest-path "$crate/cvar/Cargo.toml" >"$replay_log" 2>&1; then
	cat "$replay_log" >&2
	exit 1
fi
for test_name in layout replay_cases zone_lifetime_grid; do
	grep -q "^test $test_name \.\.\. ok\$" "$replay_log" || {
		echo "FAIL: $test_name did not run and pass" >&2
		cat "$replay_log" >&2
		exit 1
	}
done
fixture="$crate/cvar/tests/fixtures/cvar.txt"
cases=$(grep -c '^case ' "$fixture")
records=$(grep -c '^> ' "$fixture")
bytes=$(wc -c <"$fixture")
if (( cases < 12 || records < 680 || bytes < 50000 )); then
	echo "FAIL: short cvar fixture ($cases scenarios, $records operations, $bytes bytes)" >&2
	exit 1
fi
echo "  layout, zone grid, $cases scenarios, $records operations, $bytes fixture bytes"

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
for sym in "${accessors[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
echo "  libengine_rs.a: ${#symbols[@]}/${#symbols[@]} functions and ${#accessors[@]}/${#accessors[@]} accessors once"

echo
echo "== 5. exactly one cvar definition in every target =="
# cvar.c is compiled into all three: COMMON_SOURCES for hexenwail and h2ded,
# HWSV_SOURCES for hwsv, with no conditional arm.  So every target has callers
# and every target must define the whole surface exactly once.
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
	echo "  $bin: ${#symbols[@]}/${#symbols[@]} cvar symbols exactly once"
done
stray=$(find "$engine_build" -name 'cvar.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray cvar.c object(s) in the engine build" >&2
	exit 1
}

if [ "$run_engine" -eq 1 ]; then
	echo
	echo "== 6. engine smoke: this engine against a C-only reference =="
	# Reuses the hashindex smoke arm verbatim -- it starts the client, the
	# dedicated server and, where data allows, loads a map, and diffs the two
	# logs.  Cvar_Init and every subsystem's registrations run during startup
	# in all three binaries, and the client writes config.cfg through
	# Cvar_WriteVariables, so the arm reaches the port.
	demo="$(nix build "$root#demodata" --no-link --print-out-paths)/share/hexenwail"
	xvfb="$(nix build nixpkgs#xvfb --no-link --print-out-paths)/bin/Xvfb"
	DEMO_DIR="$demo" \
	ON_BIN="$engine_build/bin/hexenwail" \
	OFF_BIN="$(rust_gate_reference_bin)" \
	XVFB="$xvfb" \
	WORK="$work/smoke" \
		"$root/engine/rust/hashindex/tests/run_engine_smoke.sh" cvar
fi

echo
echo "PASS: Rust cvar -- C fixtures, layout, process-isolated replay and zone grid;"
echo "      all three targets link once with no stray cvar.c object."

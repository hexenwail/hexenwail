#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# check-rust-zone.sh -- gate for the Rust port of engine/h2shared/zone.c.
#
# Each test executable links the production target shim with the same defines
# as its engine target. Both replay the Rust allocator against frozen zone.c
# records; the C original runs separately to audit the fixtures and benchmark.
#
# The benchmark is required by #61's quality gates (the first hot-path port) and
# by #288: the same operation mix is timed for both implementations and the
# budget below is checked rather than asserted away.
#
# Requires cc, cargo/rustc, cmake and nm -- run inside `nix develop`.

set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
crate="$root/engine/rust"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"

# The exported surface and the struct-layout accessors used by abi_layout.c.
symbols=(
	Memory_Init Z_Free Z_Malloc Z_Strdup
	Hunk_Alloc Hunk_AllocName Hunk_HighAllocName Hunk_Strdup Hunk_TempAlloc
	Hunk_LowMark Hunk_FreeToLowMark Hunk_HighMark Hunk_FreeToHighMark Hunk_Check
	Cache_Flush Cache_Check Cache_Free Cache_Alloc Cache_Report
)
target_fns=(Zone_TargetDefSize Zone_TargetSecSize Zone_TargetHasCache Zone_TargetDedicated)
accessors=(
	ZonelistC_sizeof ZonelistC_offsetof_id ZonelistC_offsetof_magic
	ZonelistC_offsetof_name ZonelistC_offsetof_zone ZonelistC_offsetof_next
	MemBlockC_sizeof MemBlockC_alignof MemBlockC_offsetof_size
	MemBlockC_offsetof_tag MemBlockC_offsetof_magic MemBlockC_offsetof_pad
	MemBlockC_offsetof_next MemBlockC_offsetof_prev
	MemZoneC_sizeof MemZoneC_offsetof_size MemZoneC_offsetof_blocklist
	MemZoneC_offsetof_rover
	HunkC_sizeof HunkC_offsetof_sentinal HunkC_offsetof_size HunkC_offsetof_name
	CacheUserC_sizeof CacheUserC_offsetof_data
	CacheSystemC_sizeof CacheSystemC_alignof CacheSystemC_offsetof_size
	CacheSystemC_offsetof_user CacheSystemC_offsetof_name
	CacheSystemC_offsetof_prev CacheSystemC_offsetof_next
	CacheSystemC_offsetof_lru_prev CacheSystemC_offsetof_lru_next
	QuakeParmsC_sizeof QuakeParmsC_offsetof_basedir QuakeParmsC_offsetof_userdir
	QuakeParmsC_offsetof_argc QuakeParmsC_offsetof_argv QuakeParmsC_offsetof_membase
	QuakeParmsC_offsetof_memsize QuakeParmsC_offsetof_errstate
)

for tool in cc ar cargo cmake nm timeout; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

# The recorded budget.  The Rust module is held to this multiple of the C
# original's time on the same mix; a port that is an order of magnitude slower
# on the allocator would be a regression the engine cannot absorb, and one that
# is a little slower is acceptable.  See the measured numbers in the output.
BENCH_BUDGET_RATIO="2.0"

tests="$crate/zone/tests"
echo "== 1. audit both allocator fixtures against zone.c =="
bash "$tests/gen_fixtures.sh" --check

echo
echo "== 2. replay client and SERVERONLY snapshots and allocator properties =="
# A bad rover or LRU link can loop forever. Bound execution, not compilation.
for arm in client serveronly; do
	log="$work/$arm.log"
	cargo test --release --offline --manifest-path "$crate/zone/Cargo.toml" \
		--test "$arm" --config "target.'cfg(unix)'.runner=['timeout','-k','5','${HARNESS_TIMEOUT:-120}']" \
		2>&1 | tee "$log"
	for test in fixtures allocation_properties; do
		grep -Fxq "test replay::$test ... ok" "$log" || {
			echo "FAIL: missing $arm $test" >&2; exit 1
		}
	done
	records=$(grep -c ' | ' "$tests/fixtures/$arm.txt")
	floor=51
	if [[ $arm == client ]]; then floor=89; fi
	(( records >= floor )) || { echo "FAIL: $arm only has $records records" >&2; exit 1; }
	echo "  $arm: $records snapshots"
done

echo
echo "== 3. benchmark against the C original (budget: Rust <= ${BENCH_BUDGET_RATIO}x C) =="
cargo build --release --offline --manifest-path "$crate/Cargo.toml" --features zone
bench=(-O1 -Wall -DGLQUAKE -I"$root/engine/hexen2" -I"$root/engine/h2shared" \
	-I"$root/common" "$tests/bench.c" "$root/common/strlcpy.c")
cc "${bench[@]}" "$root/engine/h2shared/zone.c" -o "$work/bench-c"
cc "${bench[@]}" "$crate/zone_target.c" \
	"${CARGO_TARGET_DIR:-$crate/target}/release/libengine_rs.a" -lm -o "$work/bench-rust"
tc=$(timeout -k 5 "${HARNESS_TIMEOUT:-120}" "$work/bench-c")
tr=$(timeout -k 5 "${HARNESS_TIMEOUT:-120}" "$work/bench-rust")
echo "  2000000 iterations of Z_Malloc/Z_Free, low hunk alloc/free and temp alloc"
echo "  C: ${tc}s; Rust: ${tr}s"
mean_ratio=$(awk -v c="$tc" -v r="$tr" 'BEGIN {if (c <= 0 || r <= 0) exit 1; printf "%.3f", r/c}')
if awk "BEGIN{exit !($mean_ratio > $BENCH_BUDGET_RATIO)}"; then
	echo "FAIL: Rust is ${mean_ratio}x the C original, over the ${BENCH_BUDGET_RATIO}x budget" >&2
	exit 1
fi
echo "  ratio ${mean_ratio}x, within the ${BENCH_BUDGET_RATIO}x budget"

echo
echo "== 4. the engine build: hexenwail, h2ded and hwsv =="
engine_build=$(rust_gate_engine_build "$work")
echo "  $engine_build"

echo
echo "== 5. the archive exports the whole ABI exactly once =="
archive="$engine_build/rust/client/libengine_rs.a"
[ -f "$archive" ] || { echo "FAIL: $archive was not built" >&2; exit 1; }
for sym in "${symbols[@]}" "${accessors[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
echo "  libengine_rs.a: ${#symbols[@]}/${#symbols[@]} functions and ${#accessors[@]}/${#accessors[@]} accessors once"

echo
echo "== 6. exactly one zone definition in every target =="
for bin in hexenwail h2ded hwsv; do
	path="$engine_build/bin/$bin"
	[ -x "$path" ] || { echo "FAIL: $path was not built" >&2; exit 1; }
	for sym in "${symbols[@]}" "${target_fns[@]}"; do
		n=$(nm "$path" | grep -cE " [Tt] $sym\$" || true)
		if [ "$n" -ne 1 ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected exactly 1" >&2
			exit 1
		fi
	done
	echo "  $bin: ${#symbols[@]}/${#symbols[@]} zone symbols and ${#target_fns[@]}/${#target_fns[@]} shim symbols exactly once"
done
stray=$(find "$engine_build" -name 'zone.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray zone.c object(s) in the engine build" >&2
	exit 1
}
shim=$(find "$engine_build" -name 'zone_target.c.o' | wc -l)
[ "$shim" -eq 3 ] || {
	echo "FAIL: $shim zone_target.c object(s), expected 3 (one per target)" >&2
	exit 1
}

echo
echo "PASS: Rust zone -- both allocator fixtures and property sweeps passed;"
echo "      all three targets link exactly one definition; benchmark within budget."

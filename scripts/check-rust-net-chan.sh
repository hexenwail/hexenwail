#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# check-rust-net-chan.sh -- gate for the Rust port of HexenWorld's channel
# layer, engine/hexenworld/shared/net_chan.c.
#
# Eight fresh processes exercise both ends of the protocol. Compare every
# emitted datagram before trusting the resulting sender and receiver state.
# The generation audit links the original separately; neither side uses a
# renamed copy or a runtime function table.
#
# The build half proves the naming overlay, which is this port's version of
# what the transport does: net.h renames every symbol under H2W_INTEGRATED, so
# the client's C calls HWNetchan_Transmit and reads hw_net_drop while hwsv
# calls the same Rust function directly and reads net_drop. The module exports the
# HWNetchan_* spelling; engine/rust/net_chan_target.c owns the storage under
# each target's name, the NOT_DEMOPLAYBACK predicate (there is no `cls` in any
# dedicated binary) and the C-variadic Netchan_OutOfBandPrint, which stable
# Rust cannot define.
#
# The structural half compares the port's exported name set and every printf
# format string against the C source, entry for entry: a channel that quietly
# reworded a diagnostic, or that lost an entry point, is exactly the class of
# defect a differential harness run over one packet would miss.  showpackets
# and showdrop are static cvars in the C and private statics here, so no
# harness can set them -- their format strings are checked here instead.
#
# Benchmark decision: none, and for a different reason than the transport's.
# This file's work is header packing and queue arithmetic -- no syscalls at all
# -- but the quantities are a handful of integer and double operations per
# packet, and the operations a benchmark would compare are the two `MSG_Write`
# calls and two `memcpy`s the port shares with the C.  A number from it would
# measure the harness's loop, not the port.
#
# Requires cc, cargo/rustc, cmake and nm -- run inside `nix develop`.
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
crate="$root/engine/rust"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"

# Compare all eight original names, including the variadic C entry point.
hw_functions=(HWNetchan_Init HWNetchan_OutOfBand HWNetchan_Setup
	HWNetchan_CanPacket HWNetchan_CanReliable HWNetchan_Transmit
	HWNetchan_Process)
hw_extra=(HWNetchan_OutOfBandPrint)
accessors=(NetChan_TargetDrop NetChan_TargetNotDemoPlayback)
formats=('--> s=%i(%i) a=%i(%i) %i' '<-- s=%u(%i) a=%u(%i) %i'
	'%s:Outgoing message overflow' '%s:Out of order packet %u at %i'
	'%s:Dropped %u packets at %u')
for tool in cc cargo cmake nm; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

echo "== 1. compare the channel and its peer with frozen C traces =="
args=(--offline --release --manifest-path "$crate/net_chan/Cargo.toml" --test replay)
cargo test "${args[@]}" --no-run
timeout -k 5 "${HARNESS_TIMEOUT:-60}" cargo test "${args[@]}" | tee "$work/replay.log"
grep -q '^HW channel: eight isolated scenarios,' "$work/replay.log"

echo "== 2. regenerate records with the original channel =="
bash "$crate/net_chan/tests/gen_fixtures.sh" --check
echo
echo "== 3. the C's exported names and format strings, against the port =="
c_names=$(sed -n 's/^\(void\|int\|qboolean\|const char \*\)[[:space:]]*\(Netchan_[A-Za-z]*\)[[:space:]]*(.*/\2/p' \
	"$root/engine/hexenworld/shared/net_chan.c" | sort -u)
r_names=$(printf '%s\n' "${hw_functions[@]}" "${hw_extra[@]}" | sed 's/^HWNetchan_/Netchan_/' | sort -u)
if [ "$c_names" != "$r_names" ]; then
	echo "FAIL: the port's function set differs from the C's" >&2
	diff <(printf '%s\n' "$c_names") <(printf '%s\n' "$r_names") >&2 || true
	exit 1
fi
echo "  $(printf '%s\n' "$c_names" | wc -l) functions match the C's, name for name"

for fmt in "${formats[@]}"; do
	grep -qF "\"$fmt" "$root/engine/hexenworld/shared/net_chan.c" || {
		echo "FAIL: the C no longer formats \"$fmt\"" >&2
		exit 1
	}
	grep -qF "c\"$fmt" "$crate/src/net_chan.rs" || {
		echo "FAIL: the port does not format \"$fmt\"" >&2
		exit 1
	}
done
echo "  ${#formats[@]} format strings present in both"

echo
echo "== 4. the engine build: hexenwail, h2ded and hwsv =="
engine_build=$(rust_gate_engine_build "$work")
echo "  $engine_build"

echo
echo "== 5. the archive exports the whole ABI exactly once =="
archive="$engine_build/rust/client/libengine_rs.a"
[ -f "$archive" ] || { echo "FAIL: $archive was not built" >&2; exit 1; }
for sym in "${hw_functions[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
# The accessors are not here: they live in the per-target shim, which is
# compiled into each binary rather than into the archive.  Step 6 checks them
# where they are.
echo "  libengine_rs.a: ${#hw_functions[@]} HWNetchan_* functions once"

echo
echo "== 6. each target gets the spelling its own C calls =="
check_once() { # binary symbol label
	local n
	n=$(nm "$1" | grep -cE " [TtDdBb] $2\$" || true)
	[ "$n" -eq 1 ] || {
		echo "FAIL: $3: $2 has $n definitions, expected exactly 1" >&2
		exit 1
	}
}
check_at_most_once() {
	local n
	n=$(nm "$1" | grep -cE " [TtDdBb] $2\$" || true)
	[ "$n" -le 1 ] || {
		echo "FAIL: $3: $2 is defined $n times, expected at most 1" >&2
		exit 1
	}
}

# hexenwail: H2W_INTEGRATED, so the renamed spellings, and the shim's storage
# for net_drop together with the transport's for the message buffers.
for sym in "${hw_functions[@]}" "${hw_extra[@]}"; do
	check_once "$engine_build/bin/hexenwail" "$sym" hexenwail
done
check_once "$engine_build/bin/hexenwail" hw_net_drop hexenwail
for sym in "${accessors[@]}"; do
	check_once "$engine_build/bin/hexenwail" "$sym" hexenwail
done
echo "  hexenwail: ${#hw_functions[@]} HWNetchan_* functions, the variadic $(printf '%s' "${hw_extra[@]}"), hw_net_drop and ${#accessors[@]} accessors exactly once"

# hwsv needs only the C variadic under its plain name.
for sym in Netchan_OutOfBandPrint "${hw_functions[@]}"; do
	check_once "$engine_build/bin/hwsv" "$sym" hwsv
done
check_once "$engine_build/bin/hwsv" net_drop hwsv
for sym in "${accessors[@]}"; do
	check_once "$engine_build/bin/hwsv" "$sym" hwsv
done
echo "  hwsv: Netchan_OutOfBandPrint, ${#hw_functions[@]} HWNetchan_* entry points, net_drop and ${#accessors[@]} accessors exactly once"

# h2ded builds no channel, but links the archive: its symbols may exist and
# must never be duplicated.
for sym in "${hw_functions[@]}" "${accessors[@]}"; do
	check_at_most_once "$engine_build/bin/h2ded" "$sym" h2ded
done
echo "  h2ded: every channel symbol at most once (no HexenWorld channel in this target)"

stray=$(find "$engine_build" -name 'net_chan.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray net_chan.c object(s) in the engine build" >&2
	exit 1
}

echo
echo "PASS: Rust net_chan -- peer state and wire bytes match the frozen C traces;"
echo "      target names and symbol ownership match with no net_chan.c object."

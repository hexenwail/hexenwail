#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the frozen strlcat fixtures can still fail.  Applies each mutant to
# engine/rust/src/strlcat.rs in turn, runs the kill command, and requires it to
# FAIL (kill) for every mutant.  The file is restored on exit.
#
#   bash engine/rust/strlcat/tests/mutants.sh                 # kill command: the replay
#   bash engine/rust/strlcat/tests/mutants.sh -- some cmd...  # any other kill command
#
# Not part of check-rust-strlcat.sh (it rewrites a tracked source); run it when
# the fixtures or strlcat.rs change.  Needs perl and cargo.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../../src/strlcat.rs"
crate="$here/.."
orig="$(mktemp)"
cp "$src" "$orig"
trap 'cp "$orig" "$src"; rm -f "$orig"' EXIT

# Default kill command: the release-profile replay (what the engine ships) must
# run and fail.  A mutant that merely fails to compile proves nothing, so that
# is an error (return 2, printed by the loop below), not a kill.
replay() {
	local out
	if out=$(cargo test --release --offline --manifest-path "$crate/Cargo.toml" 2>&1); then return 0; fi
	if grep -q 'could not compile' <<<"$out"; then
		echo "BROKEN MUTANT (does not compile)" >&2; echo "$out" >&2; return 2
	fi
	return 1
}
errf="$(mktemp)"
trap 'cp "$orig" "$src"; rm -f "$orig" "$errf"' EXIT
if [ "${1:-}" = "--" ]; then shift; kill_cmd=("$@"); else kill_cmd=(replay); fi

# name|perl -0 substitution (applied to strlcat.rs)
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
# Skipping the write for exactly one remaining byte is equivalent: the
# destination already has a NUL at that position.
mutants=(
	'scan stops one byte early|s/while dlen < siz/while dlen + 1 < siz/'
	'scan ignores the siz bound for siz 0 (reads NULL)|s/while dlen < siz/while dlen < siz || siz == 0/'
	'scan stops on the wrong byte|s/\*dst\.add\(dlen\) \} == 0/*dst.add(dlen) } == 1/'
	'scan never advances the destination|s/\*dst\.add\(dlen\)/*dst/'
	'scan does not count dlen|s/dlen \+= 1;/break;/'
	'room is one byte too large|s/append_len\(slen, siz - dlen\)/append_len(slen, siz - dlen + 1)/'
	'no-room return skipped for small sizes|s/append_len\(slen, siz - dlen\)/append_len(slen, siz - dlen).or_else(|| (siz <= 4).then_some(0))/'
	'no-room return drops the source length|s/return dlen \+ slen;/return dlen;/'
	'no-room return is one short|s/return dlen \+ slen;/return dlen + slen.saturating_sub(1);/'
	'truncates one byte early|s/slen\.min\(room\)/slen.min(room.saturating_sub(1))/'
	'copied byte is not the source byte|s/core::ptr::copy_nonoverlapping\(src, d, n\);/for i in 0..n { *d.add(i) = *src.add(i) ^ 1; }/'
	'destination pointer never advances on copy|s/core::ptr::copy_nonoverlapping\(src, d, n\);/for i in 0..n { *d = *src.add(i); }/'
	'terminator is not NUL|s/\*d\.add\(n\) = 0;/*d.add(n) = 1;/'
	'terminator skipped for a non-empty dst|s/\*d\.add\(n\) = 0;/if dlen == 0 { *d.add(n) = 0; }/'
	'terminator written one byte too far|s/\*d\.add\(n\) = 0;/*d.add(n) = 0; *d.add(n + 1) = 0;/'
	'return drops the initial dst length|s/\n    dlen \+ slen\n/\n    slen\n/'
	'return counts the NUL|s/\n    dlen \+ slen\n/\n    dlen + slen + 1\n/'
	'return is the truncated length|s/\n    dlen \+ slen\n/\n    dlen + n\n/'
)

survived=0
for m in "${mutants[@]}"; do
	name="${m%%|*}"; sub="${m#*|}"
	perl -0pe "$sub" "$orig" >"$src"
	if cmp -s "$src" "$orig"; then echo "BROKEN MUTANT (no change): $name" >&2; exit 2; fi
	rc=0
	"${kill_cmd[@]}" >/dev/null 2>"$errf" || rc=$?
	if [ "$rc" -eq 2 ]; then cat "$errf" >&2; echo "(mutant: $name)" >&2; exit 2; fi
	if [ "$rc" -eq 0 ]; then
		echo "SURVIVED: $name"; survived=$((survived + 1))
	else
		echo "killed:   $name"
	fi
done
cp "$orig" "$src"
[ "$survived" -eq 0 ] || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

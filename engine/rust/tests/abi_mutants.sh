#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves scripts/check-rust-abi.sh can still fail on the FSFindC pin (#1205).
# Applies each mutant to its Rust source in turn, runs the kill command, and
# requires it to FAIL for every mutant.  The files are restored on exit.
#
#   bash engine/rust/tests/abi_mutants.sh                     # kill command: the host ABI gate
#   bash engine/rust/tests/abi_mutants.sh -- bash scripts/check-rust-abi.sh --wasm
#
# Not part of check-rust-abi.sh (it rewrites tracked sources); run it when
# FSFindC, MAX_OSPATH or abi_layout.c's fsfind_t checks change.  The mutants
# edit the glibc/musl arm of the MAX_OSPATH table, so run it on Linux, inside
# `nix develop`.  Needs perl, cc and cargo.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src_dir="$here/../src"
files=(quakestore.rs)

saved="$(mktemp -d)"
work="$(mktemp -d)"
errf="$(mktemp)"
restore() {
	for f in "${files[@]}"; do cp "$saved/$f" "$src_dir/$f"; done
	rm -rf "$saved" "$work" "$errf"
}
for f in "${files[@]}"; do cp "$src_dir/$f" "$saved/$f"; done
trap restore EXIT

# One target dir for every run, so each mutant is an incremental rebuild.  A
# mutant that merely fails to compile proves nothing about the C comparison,
# so that is an error (return 2), not a kill.
gate() {
	local out
	if out=$(WORKDIR="$work" bash "$root/scripts/check-rust-abi.sh" "$@" 2>&1); then return 0; fi
	if grep -q 'could not compile' <<<"$out"; then
		echo "BROKEN MUTANT (does not compile)" >&2; echo "$out" >&2; return 2
	fi
	return 1
}
if [ "${1:-}" = "--" ]; then shift; kill_cmd=("$@"); else kill_cmd=(gate); fi

# file|name|perl -0 substitution.  Only MAX_OSPATH is mutated: a reordered or
# retyped FSFindC field already fails quakefs.rs's own const asserts at
# compile time, which needs no gate to catch it.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'quakestore.rs|MAX_OSPATH is 256 again (#1205): FSFindC smaller than fsfind_t|s/pub const PATH_MAX: usize = 4096;/pub const PATH_MAX: usize = 256;/'
	'quakestore.rs|MAX_OSPATH 4092 pads to the same struct size; only the length check sees it|s/pub const PATH_MAX: usize = 4096;/pub const PATH_MAX: usize = 4092;/'
)

survived=0
for m in "${mutants[@]}"; do
	file="${m%%|*}"; m="${m#*|}"
	name="${m%%|*}"; sub="${m#*|}"
	for f in "${files[@]}"; do cp "$saved/$f" "$src_dir/$f"; done
	perl -0pe "$sub" "$saved/$file" >"$src_dir/$file"
	if cmp -s "$src_dir/$file" "$saved/$file"; then echo "BROKEN MUTANT (no change): $name" >&2; exit 2; fi
	rc=0
	"${kill_cmd[@]}" >/dev/null 2>"$errf" || rc=$?
	if [ "$rc" -eq 2 ]; then cat "$errf" >&2; echo "(mutant: $name)" >&2; exit 2; fi
	if [ "$rc" -eq 0 ]; then
		echo "SURVIVED: $name"; survived=$((survived + 1))
	else
		echo "killed:   $name"
	fi
done
[ "$survived" -eq 0 ] || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the release replay against isolated edits. An alternate command after --
# sees LINK_OPS_SRC (the private link_ops.rs) and must exit 2 on build errors.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
export LINK_OPS_SRC="$work/src/link_ops.rs" CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/src"
original="$here/../../src/link_ops.rs"
cp "$original" "$LINK_OPS_SRC"

replay() {
	local args=(--release --offline --manifest-path "$work/link_ops/Cargo.toml" --test replay)
	cargo test "${args[@]}" --no-run || return 2
	cargo test "${args[@]}" || return 1
}
if [[ ${1:-} == -- && $# -ge 2 ]]; then
	shift
	kill_cmd=("$@")
elif (( $# == 0 )); then
	mkdir -p "$work/link_ops/tests/fixtures" "$work/tests"
	cp -r "$here/../"{Cargo.toml,build.rs,src} "$work/link_ops/"
	cp "$here/../../src/lib.rs" "$work/src/"
	cp "$here/../../tests/shared_abi.rs" "$work/tests/"
	cp "$here/replay.rs" "$work/link_ops/tests/"
	cp "$here/fixtures/link_ops.txt" "$work/link_ops/tests/fixtures/"
	kill_cmd=(replay)
else
	echo "usage: $0 [-- command ...]" >&2; exit 2
fi

# Check the unmodified baseline, then strip the compile-time layout assertions:
# only runtime observations can kill a mutant.
"${kill_cmd[@]}" || { echo "FAIL: unmodified baseline" >&2; exit 2; }
perl -0pe 's/const _: \(\) = \{.*?\n\};\n//s or die "missing layout assertions"' "$original" >"$work/base.rs"

# Function | original statement | replacement (empty drops the statement).
mutants=(
	'LinkC_sizeof|core::mem::size_of::<LinkC>()|PTR_SIZE'
	'LinkC_alignof|PTR_ALIGN|1'
	'LinkC_offsetof_prev|core::mem::offset_of!(LinkC, prev)|PTR_SIZE'
	'LinkC_offsetof_next|core::mem::offset_of!(LinkC, next)|0'
	'ClearLink|(*l).next = l;|'
	'ClearLink|(*l).prev = l;|'
	'RemoveLink|(*(*l).next).prev = (*l).prev;|'
	'RemoveLink|(*(*l).prev).next = (*l).next;|'
	'RemoveLink|(*(*l).prev).next = (*l).next;|(*(*l).prev).next = (*l).next; ClearLink(l);'
	'InsertLinkBefore|(*l).next = before;|(*l).next = l;'
	'InsertLinkBefore|(*l).prev = (*before).prev;|(*l).prev = before;'
	'InsertLinkBefore|(*(*l).prev).next = l;|'
	'InsertLinkBefore|(*(*l).next).prev = l;|'
	'InsertLinkBefore|(*l).next = before;|if (*before).prev == l { return; } (*l).next = before;'
	'InsertLinkAfter|(*l).next = (*after).next;|(*l).next = after;'
	'InsertLinkAfter|(*l).prev = after;|(*l).prev = l;'
	'InsertLinkAfter|(*(*l).prev).next = l;|'
	'InsertLinkAfter|(*(*l).next).prev = l;|'
	'InsertLinkAfter|(*l).next = (*after).next;|if (*after).next == l { return; } (*l).next = (*after).next;'
)

survived=0
for mutant in "${mutants[@]}"; do
	MUTANT="$mutant" perl -pe '
		BEGIN { ($fn, $old, $new) = split /\|/, $ENV{MUTANT}, -1 }
		if (/fn \Q$fn\E\(/ .. /^}/) { $hits += s/\Q$old\E/$new/ }
		END { die "bad mutation: $ENV{MUTANT}" unless $hits == 1 }
	' "$work/base.rs" >"$LINK_OPS_SRC"
	rc=0
	"${kill_cmd[@]}" >"$work/log" 2>&1 || rc=$?
	case "$rc" in
		0) echo "SURVIVED: $mutant"; survived=$((survived + 1)) ;;
		1) echo "killed: $mutant"; grep -m1 -E '^(FAIL |assertion |thread .+ panicked)' "$work/log" || true ;;
		*) cat "$work/log" >&2; echo "BROKEN MUTANT: $mutant" >&2; exit 2 ;;
	esac
done
(( survived == 0 )) || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rust=$(cd "$here/../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/rust"
cp -R "$rust"/{Cargo.toml,build.rs,src} "$work/rust/"
ln -s "$rust/../hexenworld" "$work/hexenworld"
ln -s "$rust"/{mathlib,hashindex} "$work/rust/"
export RUST_LIB="$work/target/release/libengine_rs.a" OUT="$work"

run() {
	cargo build --release --offline --manifest-path "$work/rust/Cargo.toml" \
		--target-dir "$work/target" --features "sv_main_$part" || return 2
	bash "$here/target.sh" "$part"
}

if (($# == 0)); then set -- ents datagram connect; fi
for part in "$@"; do
	case $part in
		ents) change='s/1\.\.SvMain_NumEdicts()/2..SvMain_NumEdicts()/' ;;
		datagram) change='s/SvMain_SetDatagramDropped(0)/SvMain_SetDatagramDropped(1)/' ;;
		connect) change='s@Raven/H2/1.11@Raven/H2/1.10@' ;;
		*) exit 2 ;;
	esac
	file=src/sv_main_$part.rs
	run
	sed "$change" "$rust/$file" >"$work/rust/$file"
	if cmp -s "$rust/$file" "$work/rust/$file"; then echo "no edit: $file" >&2; exit 2; fi
	# Compilation failures, timeouts and unrelated test failures are not kills.
	status=0
	(run) >"$work/log" 2>&1 || status=$?
	if [[ $status != 101 ]] || ! grep -qF "$part batch at " "$work/log"; then
		cat "$work/log" >&2
		echo "FAIL: no fixture mismatch for $part (status $status)" >&2
		exit 1
	fi
	echo "KILLED: $part $change"
	cp "$rust/$file" "$work/rust/$file"
done

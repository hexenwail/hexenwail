#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rust=$(cd "$here/../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/rust"
cp -R "$rust"/{Cargo.toml,build.rs,src} "$work/rust/"
ln -s "$rust"/../{hexenworld,hexen2} "$work/"
ln -s "$rust"/{mathlib,hashindex} "$work/rust/"
export RUST_LIB="$work/target/release/libengine_rs.a" OUT="$work"

run() {
	cargo build --release --offline --manifest-path "$work/rust/Cargo.toml" \
		--target-dir "$work/target" --features "sv_main_$part" || return 2
	bash "$here/target.sh" "$part"
}

if (($# == 0)); then set -- ents datagram datagram-clientdata datagram-mask datagram-page connect connect-text connect-icon; fi
for mutant in "$@"; do
	part=${mutant%%-*}
	file=src/sv_main_$part.rs
	case $mutant in
		ents) file=src/sv_cleanup.rs; change='s/1\.\.count/2..count/' ;;
		datagram) change='s/sv_datagram_dropped = 0/sv_datagram_dropped = 1/' ;;
		datagram-clientdata) file=src/lib.rs; change='s/SU_IDEALROLL: i32 = 1 << 8/SU_IDEALROLL: i32 = 1 << 9/' ;;
		datagram-mask) file=src/sv_artifacts.rs; change='s/second << MASK_BYTES/second << 3/' ;;
		datagram-page)
			# $bit is a literal Rust macro metavariable.
			# shellcheck disable=SC2016
			change='s/INV_UpdateExItem(ex, artifact_id(sc_index(\$bit)), n, 0);/INV_UpdateExItem(ex, artifact_id(sc_index($bit)), n + 1, 0);/' ;;
		connect) change='s@Raven/H2/1.11@Raven/H2/1.10@' ;;
		connect-text) change='s/Byte(SVC_SKYBOX)/Byte(SVC_MOD_NAME)/' ;;
		connect-icon) change='s/default_icon(\&mut tmp, id)/default_icon(\&mut tmp, id - 1)/' ;;
		*) exit 2 ;;
	esac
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

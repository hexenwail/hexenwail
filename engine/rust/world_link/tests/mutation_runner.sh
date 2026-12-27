#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Shared by the two area-tree tests. Input: name, literal, replacement, separated
# by tabs. A custom oracle after -- returns 0 for pass, 1 for a mismatch, 2 for
# a broken run. Both it and replay.sh receive the isolated production archive.
set -euo pipefail
here=$1
shift
port=$(basename "$(dirname "$here")")
rust=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
work=$tmp/rust
export VARIANT=${VARIANT:-h2} OUT="$work/out" VM_CALLBACKS=0
features=$port
if [[ $port == world_link ]]; then features+=,vm_callbacks; VM_CALLBACKS=1; fi
case $VARIANT in h2) ;; hw) features+=,world_trace_hw ;; *) exit 2 ;; esac
mkdir -p "$work/src" "$OUT"
cp "$rust/"{Cargo.toml,build.rs} "$work/"
ln -s "$rust/mathlib" "$work/mathlib"
mkdir -p "$tmp/hexenworld/shared"
ln -s "$rust/../hexenworld/shared/hufffreq.h" "$tmp/hexenworld/shared/"
for file in "$rust"/src/*.rs; do
	if [[ ${file##*/} != "$port.rs" ]]; then ln -s "$file" "$work/src/"; fi
done
export RUST_LIB="$work/target/release/libengine_rs.a"
if [[ ${1:-} == -- ]]; then shift; else set -- bash "$here/replay.sh" --mutant; fi

run() {
	cargo build --quiet --offline --release --manifest-path "$work/Cargo.toml" \
		--features "$features" --target-dir "$work/target" || exit 2
	"$@" >"$work/log" 2>&1 </dev/null
}
cp "$rust/src/$port.rs" "$work/src/"
run "$@" || { cat "$work/log" >&2; exit 2; }
echo "$port $VARIANT: baseline passed"
while IFS=$'\t' read -r name old new; do
	OLD="$old" NEW="$new" perl -0777 -pe '
		die "expected one mutation site" unless s/\Q$ENV{OLD}\E/$ENV{NEW}/g == 1;
	' "$rust/src/$port.rs" >"$work/src/$port.rs"
	status=0
	run "$@" || status=$?
	case $status in
		0) echo "$name survived" >&2; exit 1 ;;
		1) echo "$name killed" ;;
		*) cat "$work/log" >&2; exit 2 ;;
	esac
done

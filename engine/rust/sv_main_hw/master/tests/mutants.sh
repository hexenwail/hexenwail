#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by tests/{i1,i2}_mutants.sh with its named substitution table.
set -euo pipefail
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
# shellcheck source=engine/rust/sv_main_hw/master/tests/host.sh
source "$(dirname "${BASH_SOURCE[0]}")/host.sh"
compile_host replay
crate=$OUT/engine/rust
mkdir -p "$crate" "$OUT/engine/hexenworld/shared"
cp "$engine/hexenworld/shared/hufffreq.h" "$OUT/engine/hexenworld/shared/"
cp -r "$rust_root"/{Cargo.toml,build.rs,src} "$crate/"
RUST_LIB=$OUT/target/release/libengine_rs.a
features=sv_main_hw
if [[ $part == i2 ]]; then features+=,vm_callbacks; fi
declare -a mutants
selected=("$@")
if (( ! $# )); then
	for i in "${!mutants[@]}"; do selected+=("$((i + 1))"); done
fi
killed=0 bad=0
for n in "${selected[@]}"; do
	if [[ ! $n =~ ^[1-9][0-9]*$ ]] || (( n > ${#mutants[@]} )); then
		echo "bad mutant index: $n" >&2
		exit 2
	fi
	m=${mutants[n - 1]}
	kind=${m%%|*}; rest=${m#*|}
	name=${rest%%|*}; sub=${rest#*|}
	file=sv_main_hw.rs
	if [[ $kind == ARGS:KILL ]]; then file=lib.rs; kind=KILL; fi
	if [[ $kind == MODELS:KILL ]]; then file=sv_localmodels.rs; kind=KILL; fi
	orig=$rust_root/src/$file
	src=$crate/src/$file
	# Require each step of a multi-edit mutation, not just any source diff.
	if ! perl -0pe "${sub//'; s/'/' or die; s/'} or die" "$orig" >"$src"; then
		echo "BROKEN MUTANT #$n (stale substitution): $name" >&2
		exit 2
	fi
	if cmp -s "$src" "$orig"; then
		echo "BROKEN MUTANT #$n (no change): $name" >&2
		exit 2
	fi
	if ! CARGO_INCREMENTAL=1 cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$OUT/target" --features "$features" >"$OUT/build.log" 2>&1; then
		cat "$OUT/build.log" >&2
		echo "BROKEN MUTANT #$n (does not compile): $name" >&2
		exit 2
	fi
	if run_replay >"$OUT/run.log" 2>&1; then
		verdict=survived
	elif grep -q '^MISMATCH seeds ' "$OUT/run.log"; then
		verdict=killed
	else
		cat "$OUT/run.log" >&2
		echo "BROKEN MUTANT #$n (no trace verdict): $name" >&2
		exit 2
	fi
	case $kind:$verdict in
		KILL:killed) killed=$((killed + 1)); echo "killed #$n: $name -- $(grep -m1 '^MISMATCH' "$OUT/run.log")" ;;
		CONTROL:survived) echo "control #$n: $name (survives)" ;;
		*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict" ;;
	esac
	cp "$orig" "$src"
done
echo "mutants: ${#selected[@]} run, $killed killed, $bad unexpected"
(( bad == 0 )) || exit 1
echo PASS

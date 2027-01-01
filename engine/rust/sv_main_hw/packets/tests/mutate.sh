#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Invoked with the slice and the original indexed kind|name|substitution
# list on stdin. No source, including c_cast.rs, is changed in the checkout.
set -euo pipefail
part=$1
shift
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../../.." && pwd)
if [[ -n ${WORKDIR:-} ]]; then mkdir -p "$WORKDIR"; fi
work=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/packets.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
crate=$work/rust
mkdir -p "$crate"
cp -R "$rust/src" "$rust/build.rs" "$rust/Cargo.toml" "$crate/"
ln -s "$rust/../hexenworld" "$work/hexenworld"
mapfile -t mutants
sel=("$@")
if ((${#sel[@]} == 0)); then
	for n in "${!mutants[@]}"; do sel+=("$((n+1))"); done
fi
export OUT=$work/run PACKET_DRIVER=$work/run/replay/driver PACKET_PART=$part
export PACKET_MUTATION_CASES=${HARNESS_CASES:-50000} PACKET_TIMEOUT=${HARNESS_TIMEOUT:-1200}
export VM_CALLBACKS=0 RUST_LIB=$work/target/release/libengine_rs.a
runner=(cargo test --release --offline --manifest-path "$here/../Cargo.toml" --target-dir "$work/test" --test packets)
"${runner[@]}" --no-run
build() {
	cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$work/target" --features sv_main_hw &&
		bash "$here/build.sh" "$part" replay "$1"
}
run() {
	"${runner[@]}" -- --exact replay --nocapture >"$work/run.log" 2>&1
}
build compile
run || { cat "$work/run.log" >&2; exit 2; }
grep -q '^sv_main_hw replay: PASS ' "$work/run.log" || exit 2
killed=0 bad=0
for n in "${sel[@]}"; do
	[[ $n =~ ^[1-9][0-9]*$ && $n -le ${#mutants[@]} ]] || exit 2
	m=${mutants[n-1]}
	kind=${m%%|*}; rest=${m#*|}
	name=${rest%%|*}; sub=${rest#*|}
	file=sv_main_hw.rs
	if [[ $kind == CAST:* ]]; then file=c_cast.rs; kind=${kind#CAST:}; fi
	if [[ $kind == SCORE:* ]]; then file=lib.rs; kind=${kind#SCORE:}; fi
	if [[ $kind == PING:* ]]; then file=ping.rs; kind=${kind#PING:}; fi
	perl -0pe "$sub" "$rust/src/$file" >"$crate/src/$file"
	if cmp -s "$rust/src/$file" "$crate/src/$file"; then
		echo "BROKEN MUTANT #$n (no change): $name" >&2
		exit 2
	fi
	if ! build relink >"$work/build.log" 2>&1; then
		cat "$work/build.log" >&2
		echo "BROKEN MUTANT #$n (does not compile): $name" >&2
		exit 2
	fi
	cp "$rust/src/$file" "$crate/src/$file"
	if run; then
		grep -q '^sv_main_hw replay: PASS ' "$work/run.log" || exit 2
		verdict=survived
	elif grep -q '^MISMATCH' "$work/run.log"; then
		verdict=killed
	else
		cat "$work/run.log" >&2
		echo "BROKEN RUN #$n: $name" >&2
		exit 2
	fi
	case "$kind:$verdict" in
	KILL:killed) killed=$((killed + 1)); echo "killed     #$n: $name -- $(grep -m1 '^MISMATCH' "$work/run.log")" ;;
	EQUIVALENT:survived) echo "equivalent #$n: $name (survives; proof in the header)" ;;
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict" ;;
	esac
done
echo "mutants: ${#sel[@]} run, $killed killed, $bad unexpected"
[[ $bad == 0 ]] || exit 1
echo PASS

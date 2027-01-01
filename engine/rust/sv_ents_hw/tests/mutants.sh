#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Sourced by the four mutation inventories. A failed build, timeout, crash or
# missing test line is not a kill: require an explicit behavioral mismatch.
# shellcheck source=engine/rust/sv_ents_hw/tests/driver.sh
source "$(dirname "${BASH_SOURCE[0]}")/driver.sh"

# Each caller defines the mutation inventory before invoking mutate.
# shellcheck disable=SC2154
mutate() {
	select_slice "$1"; shift
	local cases=${HARNESS_CASES:-50000} dir private src orig kind n m name sub rest first g4_start rc
	local visitor bit action
	local killed=0 equivalent=0 bad=0
	local -a sel=("$@")
	if [[ ! $cases =~ ^[1-9][0-9]*$ ]] || ((cases > 200000 || cases % 500)); then
		echo 'HARNESS_CASES must select whole 500-case batches through 200000' >&2; exit 2
	fi
	if (($# == 0)); then
		for n in "${!mutants[@]}"; do sel+=("$((n + 1))"); done
	fi
	dir=$(mktemp -d "$OUT/mutate.XXXXXX")
	private=$dir/rust
	mkdir -p "$private"
	cp -R "$engine/rust/"{Cargo.toml,build.rs,src} "$private/"
	ln -s "$engine/rust/"{mathlib,hashindex} "$private/"
	ln -s "$engine/hexenworld" "$dir/hexenworld"
	RUST_LIB=$dir/target/release/libengine_rs.a
	prepare_replay
	if [[ $part == g4 ]]; then
		g4_start=$(grep -n -- '^// --- the players and the entity frame (slice G4)' "$private/src/sv_ents_hw.rs" | cut -d: -f1)
		[[ -n $g4_start ]] || { echo 'error: no G4 section marker' >&2; exit 2; }
	fi
	for n in "${sel[@]}"; do
		if [[ ! $n =~ ^[1-9][0-9]*$ ]] || ((n > ${#mutants[@]})); then
			echo "invalid mutant: $n" >&2; exit 2
		fi
		m=${mutants[n-1]}; kind=${m%%|*}; rest=${m#*|}
		name=${rest%%|*}; sub=${rest#*|}
		case $kind in
			PVS|WALK) src=sv_fat_pvs.rs; kind=KILL ;;
			APPEARANCE) src=sv_appearance.rs; kind=KILL ;;
			HEADER|POSE|PVS_BIT|VECTOR|PLAYER) src=lib.rs; kind=KILL ;;
			PACKED:*) src=lib.rs; kind=${kind#PACKED:} ;;
			INVENTORY) src=sv_artifacts.rs; kind=KILL ;;
			DIFF|PUT)
				# Override just one visit, not both uses of the shared row.
				src=sv_ents_hw.rs
				visitor=${kind,,}; bit=${sub%%|*}; action=${sub#*|}
				# Keep Perl's $& and Rust's $rest literal for the substitution.
				# shellcheck disable=SC2016
				sub='s@macro_rules! '"$visitor"' \{@$&\n            ('"$bit"', \$(\$rest:tt)*) => { '"$action"' };@'
				kind=KILL ;;
			*) src=sv_ents_hw.rs ;;
		esac
		orig=$engine/rust/src/$src
		perl -0pe "$sub" "$orig" >"$private/src/$src"
		if cmp -s "$private/src/$src" "$orig"; then
			echo "BROKEN MUTANT #$n (no change): $name" >&2; exit 2
		fi
		if [[ $part == g4 && $src == sv_ents_hw.rs ]]; then
			first=$(LC_ALL=C cmp "$private/src/$src" "$orig" | sed -n 's/.* line \([0-9]*\)$/\1/p' || true)
			if [[ ! $first ]] || ((first < g4_start)); then
				echo "BROKEN MUTANT #$n (outside G4): $name" >&2; exit 2
			fi
		fi
		if ! CARGO_INCREMENTAL=1 cargo build --release --offline --manifest-path "$private/Cargo.toml" \
			--target-dir "$dir/target" --features sv_ents_hw,world_trace_hw >"$dir/build.log" 2>&1; then
			cat "$dir/build.log" >&2; echo "BROKEN MUTANT #$n: $name" >&2; exit 2
		fi
		rc=0
		rust_replay "$cases" >"$dir/run.log" 2>&1 || rc=$?
		cp "$orig" "$private/src/$src"
		if ((rc == 0)); then
			case $kind in
				CONTROL) echo "control    #$n: $name (survives)" ;;
				EQUIVALENT) echo "equivalent #$n: $name (survives)"; equivalent=$((equivalent + 1)) ;;
				*) echo "UNEXPECTED #$n: $name survived"; bad=$((bad + 1)) ;;
			esac
		elif ((rc == 1)) && grep -q 'MISMATCH ' "$dir/run.log"; then
			if [[ $kind == KILL ]]; then
				echo "killed     #$n: $name -- $(grep -m1 'MISMATCH ' "$dir/run.log")"
				killed=$((killed + 1))
			else
				echo "UNEXPECTED #$n: $name killed"; bad=$((bad + 1))
			fi
		else
			cat "$dir/run.log" >&2; echo "BROKEN MUTANT #$n: $name" >&2; exit 2
		fi
	done
	rm -rf "$dir"
	echo "mutants: ${#sel[@]} run, $killed killed, $equivalent equivalent, $bad unexpected"
	((bad == 0)) || exit 1
	echo PASS
}

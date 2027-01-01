#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# An optional -- COMMAND receives PORT, VARIANT, OUT, RUST_LIB, VM_CALLBACKS.
# Only an observed test mismatch kills a mutant, never a build/run failure.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/rust"
cp -R "$rust"/{Cargo.toml,build.rs,src} "$work/rust/"
ln -s "$rust/mathlib" "$work/rust/mathlib"
ln -s "$rust/../hexenworld" "$work/hexenworld"
if [[ ${1:-} == -- ]]; then shift; fi
export VM_CALLBACKS=1 PORT VARIANT OUT RUST_LIB
run() {
	local feature=sv_phys_$PORT,vm_callbacks
	if [[ $VARIANT == hw ]]; then feature+=,world_trace_hw; fi
	cargo build --release --offline --manifest-path "$work/rust/Cargo.toml" --features "$feature" || return 2
	if (($#)); then "$@"; else "$here/run.sh" "$PORT"; fi
}
for pair in walk:h2 walk:hw move:h2 move:hw; do
	PORT=${pair%:*}
	VARIANT=${pair#*:}
	OUT=$work/$PORT-$VARIANT
	mkdir "$OUT"
	RUST_LIB=$work/rust/target/release/libengine_rs.a
	file=src/sv_phys_$PORT.rs
	run "$@" >"$work/log" 2>&1 || { cat "$work/log" >&2; exit 2; }
	grep -qx 'RESULT: PASS' "$work/log" || { cat "$work/log" >&2; exit 2; }
	while IFS='|' read -r target name old new; do
		[[ $target == "$pair" ]] || continue
		awk -v old="$old" -v new="$new" '
			p = index($0, old) { ++n; $0 = substr($0,1,p-1) new substr($0,p+length(old)) }
			{ print } END { if (n != 1) exit 2 }' "$rust/$file" >"$work/rust/$file"
		status=0
		run "$@" >"$work/log" 2>&1 || status=$?
		cp "$rust/$file" "$work/rust/$file"
		if ((status == 0)); then echo "SURVIVED $pair $name"; exit 1; fi
		if ((status != 1 && status != 101)) || ! grep -q '^MISMATCH' "$work/log"; then
			cat "$work/log" >&2
			exit 2
		fi
		echo "killed $pair $name: $(grep -m1 '^MISMATCH' "$work/log")"
	done <<'MUTANTS'
walk:h2|waist| (level > 1) as c_int| (level > 0) as c_int
walk:h2|unstick-edge|(oldorg[0] - origin[0]) as f64).abs() > 4.0|(oldorg[0] - origin[0]) as f64).abs() >= 4.0
walk:h2|wall-tangent|if d >= 0.0|if d > 0.0
walk:hw|short-sweep|if trace.fraction < 1.0|if trace.fraction < 0.999
move:h2|bounce-stop|vz < 60.0|vz < 61.0
move:h2|spawn-guard|&& i > max_clients|&& i >= max_clients
move:h2|chain-angle|& FL_MOVECHAIN_ANGLE != 0|& FL_MOVECHAIN_ANGLE == 0
move:hw|last-client|i > HW_MAX_CLIENTS as c_int|i >= HW_MAX_CLIENTS as c_int
move:hw|newmis-frame|host_frametime = 0.05;|host_frametime = 0.1;
move:hw|mintic|if elapsed < min_tic|if elapsed <= min_tic
MUTANTS
done

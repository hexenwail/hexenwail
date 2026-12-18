#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Phase 7: H2 sockets, polls, datagrams and HW movement. The native archive gate
# checks symbol ownership separately, including absence on the other server.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
crate=$root/engine/rust
work=${WORKDIR:-$(mktemp -d)}
mkdir -p "$work"
work=$(cd "$work" && pwd)

check_port() {
	local feature=$1 server=$2 variant target=$work/target-$1
	cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$target" --features "$feature"
	for variant in client "$server"; do
		echo "== $feature: $variant =="
		VARIANT=$variant OUT="$work/$feature-$variant" RUST_LIB="$target/release/libengine_rs.a" \
			bash "$crate/$feature/tests/run_diff_harness.sh"
	done
}

check_port net_dgrm_h2 h2ded
for variant in client h2ded; do
	features=net_dgrm_control
	if [ "$variant" = h2ded ]; then features+=,h2ded_target; fi
	target=$work/target-control-$variant
	cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$target" --features "$features"
	VARIANT=$variant OUT="$work/control-$variant" RUST_LIB="$target/release/libengine_rs.a" \
		bash "$crate/net_dgrm_h2/tests/run_control_harness.sh"
done
check_port net_main_h2 h2ded
check_port pmovetst hwsv
check_port pmove hwsv

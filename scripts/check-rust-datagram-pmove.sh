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
	local feature=$1 variant features target runner callbacks storage
	shift
	for variant in "$@"; do
		features=$feature
		storage=0
		case $feature in
			pmove|sv_user_hw|sv_spawn_hw) features+=,engine_storage; storage=1 ;;
		esac
		case $feature in
			sv_effect_h2|sv_spawn_hw|sv_ucmd_hw|sv_ccmds_hw) features+=,server_layout ;;
		esac
		case $feature in
			net_dgrm_control) runner=$crate/net_dgrm_h2/tests/replay_control.sh ;;
			*) runner=$crate/$feature/tests/replay.sh ;;
		esac
		case $feature:$variant in
			net_dgrm_h2:h2ded|net_dgrm_control:h2ded|net_dispatch_h2:h2ded|net_lifecycle_h2:h2ded|sv_user_h2:h2ded|sv_input_h2:h2ded)
				features+=,h2ded_target ;;
		esac
		callbacks=0
		case $feature in
			sv_send_hw) if [[ $variant == hwsv ]]; then features+=,vm_callbacks; callbacks=1; fi ;;
			sv_input_h2|sv_user_hw|sv_spawn_hw|sv_ucmd_hw|sv_ccmds_hw)
				features+=,vm_callbacks; callbacks=1 ;;
		esac
		target=$work/target-$features
		cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
			--target-dir "$target" --features "$features"
		echo "== $feature: $variant =="
		ENGINE_STORAGE=$storage VM_CALLBACKS=$callbacks VARIANT=${variant%-plain} OUT="$work/$feature-$variant" RUST_LIB="$target/release/libengine_rs.a" \
			bash "$runner"
	done
}

check_port net_dgrm_h2 client h2ded
check_port net_dgrm_control client h2ded
check_port net_main_h2 client h2ded
check_port net_dispatch_h2 client h2ded
check_port net_lifecycle_h2 client h2ded
check_port sv_user_h2 client h2ded
check_port sv_input_h2 client h2ded
check_port sv_effect_h2 client h2ded
check_port pmovetst client hwsv
check_port pmove client hwsv
check_port sv_user_hw hwsv
check_port sv_multicast_hw hwsv
check_port sv_send_hw hwsv-plain hwsv
check_port sv_spawn_hw hwsv
check_port sv_effect_hw hwsv
rustc --edition=2021 --test "$crate/src/chat_tail.rs" -o "$work/chat_tail"
"$work/chat_tail"
check_port sv_ucmd_hw hwsv
check_port sv_ccmds_hw hwsv

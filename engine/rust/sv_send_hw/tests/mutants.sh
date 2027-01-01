#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Pass -- COMMAND for the live baseline. Never rewrite the checkout.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
crate=$(cd "$here/../.." && pwd)
base=${WORKDIR:-${TMPDIR:-/tmp}}
mkdir -p "$base"
work=$(mktemp -d "$base/send-mutants.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/rust"
cp -R "$crate"/{Cargo.toml,build.rs,src} "$work/rust/"
ln -s "$crate/mathlib" "$work/rust/"
ln -s "$crate/../hexenworld" "$work/hexenworld"
export VARIANT=hwsv HARNESS_SKIP_COVERAGE=1 HARNESS_SKIP_BENCH=1 HARNESS_FASTMATH=0
export RUST_LIB="$work/target/release/libengine_rs.a"
features=sv_send_hw
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then features+=,vm_callbacks; fi
# name|perl -0 substitution
mutants=(
	'comment only|s/Every other stat/Each other stat/'
	'missing models use zero|s/\Q*slot = -1;\E/*slot = 0;/'
	'swap damage saved for taken|s/\Qf.damage, save, take,\E/f.damage, take, save,/'
	'leave fixangle set|s/                fixangle,\n/                \&mut (*fixangle).clone(),\n/'
	'NaN target distance not clamped|s/if dist < 255\.0/if !(dist >= 255.0)/'
	'disable spectator tracking|s/track > 0/track > 32/'
	'stat 255 sent long|s/\.\.=255/..255/'
	'leave client datagram staged|s/\Qunsafe { SZ_Clear(datagram) };\E//'
	'delay PIV boundary|s/\Qtime - next >= 1.0\E/time - next > 1.0/'
	'lose reciprocal visibility|s/\Qf.piv) |= 1 << i\E/f.piv) |= 1 << j/'
	'omit connected reliable recipients|s/\Qstate(cl) } >= f.connected as c_uint\E/state(cl) } > f.connected as c_uint/'
	'stage datagrams before spawn|s/\Qif unsafe { state(cl) } == f.spawned as c_uint {\E/if true {/'
	'truncate fractional scores before comparison|s/\Qlet frags = || unsafe { *at::<f32>(edict_of(*hc), f.frags) };\E/let frags = || unsafe { cvt_c(*at::<f32>(edict_of(*hc), f.frags)) as f32 };/'
	'wrong siege losses|s/\Qf.def_losses, f.att_losses\E/f.def_losses, f.def_losses/'
	'leave weapon sounds|s/\QSome(at(ent, f.wpn_sound))\E/None/'
	'leave muzzle flashes|s/\Qf.muzzleflash,\E/0,/'
	'leave disconnect choked|s/\Qf.cleartime) = 0.0\E/f.cleartime) = 42.0/'
	'saturating choke|s/\Q(*choke).wrapping_add(1)\E/(*choke).saturating_add(1)/'
	'send-all skips zombies|s/\Qif unsafe { state(c) } != 0 {\E/if unsafe { state(c) } > 1 {/'
)
export OUT="$work/out"
# shellcheck source=engine/rust/sv_send_hw/tests/driver.sh
source "$here/driver.sh"
runner=(rust_replay)
if [[ ${1:-} == -- ]]; then shift; runner=("$@"); fi
src=$work/rust/src/sv_send_hw.rs
for i in "${!mutants[@]}"; do
	IFS='|' read -r name subst <<<"${mutants[$i]}"
	perl -0 -e "$subst; print" -n "$crate/src/sv_send_hw.rs" >"$src"
	if cmp -s "$src" "$crate/src/sv_send_hw.rs"; then echo "did not apply: $name" >&2; exit 2; fi
	cargo build -q --release --offline --manifest-path "$work/rust/Cargo.toml" \
		--target-dir "$work/target" --features "$features" || exit 2
	status=0
	( "${runner[@]}" "${MUTANT_SEEDS:-1500}" ) >"$work/run.log" 2>&1 || status=$?
	if ((i == 0 && status == 0)); then
		echo "control survives: $name"
	elif ((i && status == 1)) && grep -Eq 'frozen mismatch|[.]c:[0-9]+: .*[(]seed [0-9]+[)]:' "$work/run.log"; then
		echo "killed $i: $name"
	else
		echo "unexpected status $status for $i: $name" >&2
		tail -30 "$work/run.log" >&2
		exit 1
	fi
done
echo "mutants: $((${#mutants[@]} - 1)) killed (+1 control)"

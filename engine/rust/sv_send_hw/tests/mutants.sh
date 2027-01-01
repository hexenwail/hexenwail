#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# Pass mutant numbers to select a subset, or -- COMMAND for a live baseline.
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
# module|name|perl -0 substitution
mutants=(
	'sv_send_hw|comment only|s/Every other stat/Each other stat/'
	'sv_send_hw|missing models use zero|s/\Q*slot = -1;\E/*slot = 0;/'
	'sv_send_hw|swap damage saved for taken|s/\Qwrite_damage(msg, save, take,\E/write_damage(msg, take, save,/'
	'sv_clientdata|leave fixangle set|s/\Q*fixangle = 0.0\E/*fixangle = 1.0/'
	'sv_send_hw|NaN target distance not clamped|s/if dist < 255\.0/if !(dist >= 255.0)/'
	'sv_send_hw|disable spectator tracking|s/track > 0/track > 32/'
	'sv_send_hw|stat 255 sent long|s/\.\.=255/..255/'
	'sv_send_hw|leave client datagram staged|s/\Qunsafe { SZ_Clear(datagram) };\E//'
	'sv_send_hw|delay PIV boundary|s/\Qtime - next >= 1.0\E/time - next > 1.0/'
	'sv_send_hw|lose reciprocal visibility|s/\Qf.piv) |= 1 << i\E/f.piv) |= 1 << j/'
	'sv_send_hw|omit connected reliable recipients|s/\Qstate(cl) } >= CS_CONNECTED as c_uint\E/state(cl) } > CS_CONNECTED as c_uint/'
	'sv_send_hw|stage datagrams before spawn|s/\Qif unsafe { state(cl) } == CS_SPAWNED as c_uint {\E/if true {/'
	'sv_send_hw|truncate fractional scores before comparison|s/\Qlet frags = || unsafe { *at::<f32>(f.edict.read(*hc), f.frags) };\E/let frags = || unsafe { cvt_c(*at::<f32>(f.edict.read(*hc), f.frags)) as f32 };/'
	'sv_send_hw|wrong siege losses|s/\Qf.def_losses, f.att_losses\E/f.def_losses, f.def_losses/'
	'sv_cleanup|leave weapon sounds|s/\Qunsafe { *ptr_at::<f32>(ent, offset) = 0.0 };\E//'
	'lib|leave muzzle flashes|s/EF_MUZZLEFLASH: i32 = 2/EF_MUZZLEFLASH: i32 = 0/'
	'sv_send_hw|leave disconnect choked|s/\Qf.cleartime) = 0.0\E/f.cleartime) = 42.0/'
	'sv_send_hw|saturating choke|s/\Q(*choke).wrapping_add(1)\E/(*choke).saturating_add(1)/'
	'sv_send_hw|send-all skips zombies|s/\Qif unsafe { state(c) } != CS_FREE as c_uint {\E/if unsafe { state(c) } > 1 {/'
	'lib|wrong weapon stat slot|s/STAT_WEAPON: usize = 2/STAT_WEAPON: usize = 3/'
	'lib|skip last cached stat|s/MAX_CL_STATS: usize = 32/MAX_CL_STATS: usize = 31/'
)
export OUT="$work/out"
# shellcheck source=engine/rust/sv_send_hw/tests/driver.sh
source "$here/driver.sh"
runner=(rust_replay)
pick=()
while (($#)); do
	if [[ $1 == -- ]]; then shift; runner=("$@"); break; fi
	pick+=("$1"); shift
done
killed=0
for i in "${!mutants[@]}"; do
	if ((i && ${#pick[@]})) && ! printf '%s\n' "${pick[@]}" | grep -qx "$i"; then continue; fi
	IFS='|' read -r module name subst <<<"${mutants[$i]}"
	src=$work/rust/src/$module.rs
	original=$crate/src/$module.rs
	perl -0 -e "$subst; print" -n "$original" >"$src"
	if cmp -s "$src" "$original"; then echo "did not apply: $name" >&2; exit 2; fi
	cargo build -q --release --offline --manifest-path "$work/rust/Cargo.toml" \
		--target-dir "$work/target" --features "$features" || exit 2
	status=0
	( "${runner[@]}" "${MUTANT_SEEDS:-1500}" ) >"$work/run.log" 2>&1 || status=$?
	cp "$original" "$src"
	if ((i == 0 && status == 0)); then
		echo "control survives: $name"
	elif ((i && status == 1)) && grep -Eq 'frozen mismatch|[.]c:[0-9]+: .*[(]seed [0-9]+[)]:' "$work/run.log"; then
		echo "killed $i: $name"
		((++killed))
	else
		echo "unexpected status $status for $i: $name" >&2
		tail -30 "$work/run.log" >&2
		exit 1
	fi
done
((killed > 0))
echo "mutants: $killed killed (+1 control)"

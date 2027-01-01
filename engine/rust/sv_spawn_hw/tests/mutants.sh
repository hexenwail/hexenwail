#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Rebuild each mutation in a private engine crate, never in the checkout.
# Pass mutant numbers to select a subset, or -- COMMAND for a live baseline.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
base=${WORKDIR:-${TMPDIR:-/tmp}}
mkdir -p "$base"
work=$(mktemp -d "$base/spawn-mutants.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/rust"
cp -R "$crate"/{Cargo.toml,build.rs,src} "$work/rust/"
ln -s "$crate/../hexenworld" "$work/hexenworld"
export VARIANT=hwsv HARNESS_SKIP_COVERAGE=1 HARNESS_SKIP_BENCH=1 HARNESS_FASTMATH=0
unset HARNESS_MISMATCH_EXIT
export RUST_LIB="$work/target/release/libengine_rs.a"
features=sv_spawn_hw,server_layout
if [[ ${VM_CALLBACKS:-0} == 1 ]]; then features+=,vm_callbacks; fi

# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/No retail map comes near it\./No retail map is anywhere near it./'
	'INDEX|SV_ModelIndex matches on a difference|s/\Qstrcmp(entry, name) == 0\E/strcmp(entry, name) != 0/'
	'INDEX|SV_ModelIndex gives 1 for no name|s/\Qreturn Some(0);\E/return Some(1);/'
	'KILL|SV_FlushSignon flushes one byte later|s/capacity - 100/capacity - 99/'
	'KILL|SV_FlushSignon allows one more buffer|s/\Qnum == HW_MAX_SIGNON_BUFFERS - 1\E/num == HW_MAX_SIGNON_BUFFERS/'
	'APPEARANCE|baseline scale multiplied in float|s~\Qvalue as f64 * 100.0\E~(value * 100.0) as f64~'
	'BASELINE|baseline frame by a saturating cast|s/\Qcvt_c(frame)\E/frame as c_int/'
	'BASELINE|baseline for the first non-player too|s/if number > max_clients && /if number > max_clients + 1 \&\& /'
	'BASELINE|player colormap 0|s/if number <= max_clients \{ number \}/if number <= max_clients { 0 }/'
	'KILL|baselines never flush the signon|s/\Qunsafe { flush_signon()?; }\E//'
	# The last packed byte is masked; dirty word padding starts at the next byte.
	'KILL|PHS expands padding bits using the solid row|s/\Qrows.clone().nth(idx)\E/rows.clone().nth(if idx > n { 0 } else { idx })/'
	'KILL|PVS padding bit kept|s/\(1u8 << \(n & 7\)\) - 1;/(1u8 << (n \& 7)) | ((1u8 << (n \& 7)) - 1);/'
	'KILL|visible count includes row 0|s/if i != 0 \{\n            \*vcount/if i < usize::MAX {\n            *vcount/'
	'KILL|spawn parms go to the old host_client|s/\Qat(host_client, f.client_spawn_parms)\E/at(client, f.client_spawn_parms)/'
	'KILL|skill clamped to 4|s/\Qmap::latch_skill(f.current_skill, 3)\E/map::latch_skill(f.current_skill, 4)/'
	'EDICTS|realtime moves once|s/\Qrules::settle(\E/let mut advanced = false;\n    rules::settle(/; s/\Q*clock += step;\E/if !advanced { *clock += step; advanced = true; }/'
	'KILL|changelevel_issued left set|s/    \*f\.changelevel_issued = 0;/    *f.changelevel_issued = 1;/'
	'LEVEL|last level title unreachable|s/idx <= count/idx < count/'
	'KILL|datagram may not overflow|s/\(\*f\.datagram\.buf\)\.allowoverflow = 1;/(*f.datagram.buf).allowoverflow = 0;/'
	'KILL|spartanPrint without its check|s/    if !\(\*f\.g_spartan_print\)\.is_null\(\) \{/    if true {/'
	'KILL|last client slot not reserved|s/\Q|| HW_MAX_CLIENTS as c_int,\E/|| HW_MAX_CLIENTS as c_int - 1,/'
	'KILL|old frags not reset|s/\Q*at::<c_int>(cl, f.client_old_frags) = 0\E/*at::<c_int>(cl, f.client_old_frags) = 1/'
	'KILL|world name uses server storage|s/\Q(*f.world).add(f.model_name).cast()\E/f.modelname/'
	'KILL|world cleared as in Hexen II|s/\Q    edicts::init_world\E/    memset(ent.cast(), 0, pr_edict_size as usize);\n    edicts::init_world/'
	'KILL|last client excluded from changelevel|s/\Q0..HW_MAX_CLIENTS {\E/0..HW_MAX_CLIENTS - 1 {/'
	'KILL|last player treated as a non-player|s/\Qcolormap(number, HW_MAX_CLIENTS as c_int,\E/colormap(number, HW_MAX_CLIENTS as c_int - 1,/'
	'KILL|PHS diagnostics hidden from normal console|s/\QCON_Printf(PRINT_NORMAL,\E/CON_Printf(PRINT_DEVEL,/'
	'KILL|developer spawn diagnostics on normal console|s/\QCON_Printf(PRINT_DEVEL,\E/CON_Printf(PRINT_NORMAL,/g'
	'KILL|BSP path truncated a byte early|s/\Qf.modelname, MAX_QPATH);\E/f.modelname, MAX_QPATH - 1);/'
	'KILL|PHS accepts one leaf past the BSP limit|s/\Qnum > MAX_MAP_LEAFS as c_int\E/num > MAX_MAP_LEAFS as c_int + 1/'
	'KILL|PVS copy drops the partial byte|s~\Qcrate::pvs::row_bytes(n)\E~n / 8~'
)

export OUT="$work/out"
# shellcheck source=engine/rust/sv_spawn_hw/tests/driver.sh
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
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	case $kind in
		INDEX) file=sv_precache_index.rs ;;
		LEVEL) file=sv_levelname.rs ;;
		BASELINE) file=sv_baseline.rs ;;
		APPEARANCE) file=sv_appearance.rs ;;
		EDICTS) file=sv_spawn_edicts.rs ;;
		*) file=sv_spawn_hw.rs ;;
	esac
	src="$work/rust/src/$file"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$src" "$crate/src/$file"; then echo "did not apply: $name" >&2; exit 2; fi
	cargo build -q --release --offline --manifest-path "$work/rust/Cargo.toml" \
		--target-dir "$work/target" --features "$features" || exit 2
	status=0
	( "${runner[@]}" "${MUTANT_SEEDS:-600}" ) >"$work/run.log" 2>&1 || status=$?
	cp "$crate/src/$file" "$src"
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

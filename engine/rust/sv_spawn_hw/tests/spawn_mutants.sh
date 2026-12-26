#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
#
# Proves the sv_spawn_hw differential harness can fail (#1136).  Applies each
# mutant to sv_spawn_hw.rs or a shared module, rebuilds the archive with
# sv_spawn_hw, runs run_diff_harness.sh without the coverage pass, and
# requires it to fail for every mutant except the CONTROL, which only edits a
# comment and must survive. All sources are restored on exit.
#
#   bash engine/rust/sv_spawn_hw/tests/spawn_mutants.sh          # all mutants
#   bash engine/rust/sv_spawn_hw/tests/spawn_mutants.sh 3 7      # mutants 3 and 7
#
# Not part of any gate (it rewrites tracked sources); run it when either
# module or diff_harness.c changes. MUTANT_SEEDS sets the seed count
# per run (default 600).  Needs perl, cargo, cc: run inside `nix develop`.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
host="$crate/src/sv_spawn_hw.rs"
baseline="$crate/src/sv_baseline.rs"
index="$crate/src/sv_model_index.rs"
level="$crate/src/sv_levelname.rs"
appearance="$crate/src/sv_appearance.rs"
sources=("$host" "$baseline" "$index" "$level" "$appearance")
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
for file in "${sources[@]}"; do cp "$file" "$work/"; done
restore() {
	for file in "${sources[@]}"; do cp "$work/${file##*/}" "$file"; done
}
trap restore EXIT

# kind|name|perl -0 substitution
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	'CONTROL|a comment changes|s/No retail map comes near it\./No retail map is anywhere near it./'
	'INDEX|SV_ModelIndex matches on a difference|s/if strcmp\(entry, name\) == 0 \{/if strcmp(entry, name) != 0 {/'
	'INDEX|SV_ModelIndex gives 1 for no name|s/\Qreturn Some(0);\E/return Some(1);/'
	'KILL|SV_FlushSignon flushes one byte later|s/\(\*signon\)\.maxsize - 100/(*signon).maxsize - 99/'
	'KILL|SV_FlushSignon allows one more buffer|s/if num == f\.max_signon - 1 \{/if num == f.max_signon {/'
	'APPEARANCE|baseline scale multiplied in float|s~\Qvalue as f64 * 100.0\E~(value * 100.0) as f64~'
	'BASELINE|baseline frame by a saturating cast|s/\Qcvt_c(frame)\E/frame as c_int/'
	'KILL|baseline for the first non-player too|s/if number > f\.max_clients && /if number > f.max_clients + 1 \&\& /'
	'KILL|player colormap 0|s/\*at::<c_int>\(e, f\.es_colormap\) = number;/*at::<c_int>(e, f.es_colormap) = 0;/'
	'KILL|baselines never flush the signon|s/\n        flush_signon\(\)\?;\n/\n/'
	'KILL|PHS expands by the bit past leaf num|s/if idx > n \{/if idx > n + 1 {/'
	'KILL|PVS padding bit kept|s/\(1u8 << \(n & 7\)\) - 1;/(1u8 << (n \& 7)) | ((1u8 << (n \& 7)) - 1);/'
	'KILL|visible count includes row 0|s/if i != 0 \{\n            vcount/if i < usize::MAX {\n            vcount/'
	'KILL|spawn parms go to the old host_client|s/            let client = \*f\.host_client;\n            let parms/            let parms/'
	'KILL|skill clamped to 4|s/clamp\(0, 3\)/clamp(0, 4)/'
	'KILL|realtime moves once|s/    \*f\.realtime \+= f\.frame_time;\n(    crate::vm_call!\(SV_Physics, Phys_TryPhysicsHw\)\?;\n)    \*f\.realtime \+= f\.frame_time;/    *f.realtime += f.frame_time;\n$1/'
	'KILL|changelevel_issued left set|s/    \*f\.changelevel_issued = 0;/    *f.changelevel_issued = 1;/'
	'LEVEL|last level title unreachable|s/idx <= count/idx < count/'
	'KILL|datagram may not overflow|s/\(\*f\.datagram\.buf\)\.allowoverflow = 1;/(*f.datagram.buf).allowoverflow = 0;/'
	'KILL|spartanPrint without its check|s/    if !\(\*f\.g_spartan_print\)\.is_null\(\) \{/    if true {/'
	'KILL|last client slot not reserved|s/\Q|| f.max_clients,\E/|| f.max_clients - 1,/'
	'KILL|old frags not reset|s/\Q*at::<c_int>(cl, f.client_old_frags) = 0\E/*at::<c_int>(cl, f.client_old_frags) = 1/'
	'KILL|world name uses server storage|s/\Qent, (*f.world).add(f.model_name).cast()\E/ent, f.modelname/'
	'KILL|world cleared as in Hexen II|s/\Q    edicts::init_world\E/    memset(ent.cast(), 0, *f.edict_size as usize);\n    edicts::init_world/'
)

pick=("$@")
killed=0 survived=0 total=0
for i in "${!mutants[@]}"; do
	if [ ${#pick[@]} -gt 0 ] && ! printf '%s\n' "${pick[@]}" | grep -qx "$i"; then continue; fi
	IFS='|' read -r kind name subst <<<"${mutants[$i]}"
	restore
	src=$host
	if [ "$kind" = BASELINE ]; then src=$baseline; fi
	if [ "$kind" = INDEX ]; then src=$index; fi
	if [ "$kind" = LEVEL ]; then src=$level; fi
	if [ "$kind" = APPEARANCE ]; then src=$appearance; fi
	orig="$work/${src##*/}"
	perl -0pi -e "$subst" "$src"
	if cmp -s "$orig" "$src"; then
		echo "FAIL: mutant $i ($name) did not apply" >&2; exit 1
	fi
	target="$work/target"
	cargo build -q --release --offline --manifest-path "$crate/Cargo.toml" --target-dir "$target" \
		--features sv_spawn_hw 2>"$work/build-$i.log" || { echo "FAIL: mutant $i ($name) does not build" >&2; cat "$work/build-$i.log" >&2; exit 1; }
	status=0
	VARIANT=hwsv HARNESS_SKIP_COVERAGE=1 OUT="$work/out-$i" RUST_LIB="$target/release/libengine_rs.a" \
		bash "$here/run_diff_harness.sh" "${MUTANT_SEEDS:-600}" >"$work/run-$i.log" 2>&1 || status=$?
	total=$((total + 1))
	if [ "$kind" = CONTROL ]; then
		[ "$status" -eq 0 ] || { echo "FAIL: control $i ($name) failed the harness" >&2; tail "$work/run-$i.log" >&2; exit 1; }
		echo "control $i survives: $name"
	elif [ "$status" -ne 0 ]; then
		killed=$((killed + 1))
		echo "killed $i: $name ($(grep -m1 -E 'differ in|: .*!|CHECK|seed' "$work/run-$i.log" | sed 's/.*diff_harness.c:[0-9]*: //' | cut -c1-90))"
	else
		survived=$((survived + 1))
		echo "SURVIVED $i: $name"
	fi
done
echo "mutants: $killed killed, $survived survived, of $((total - 1)) (+1 control)"
[ "$survived" -eq 0 ]

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# shellcheck source=engine/rust/sv_ents_hw/tests/driver.sh
source "$(dirname "${BASH_SOURCE[0]}")/driver.sh"
check=0
if [[ ${1:-} == --check ]]; then check=1; shift; fi
select_slice "$@"
fixture="$here/fixtures/$part.txt"
work=$(mktemp -d "$OUT/audit.XXXXXX")
# Keep the exact dependencies of the extracted C functions. G4 calls the
# already ported G1/G2, including G2's defined handling of short model names.
features=msg_io,sizebuf
ieee=()
case $part in
	g2) ieee=(-Dsv_alpha_field_ofs=c_sv_alpha_field_ofs) ;;
	g4) features=sv_ents_hw,world_trace_hw
		ieee=(-DSV_WriteEntitiesToClient=c_SV_WriteEntitiesToClient) ;;
esac
cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
	--features "$features" --target-dir "$work/deps"

original() { # slice, output, cc flags...
	local slice=$1 dest=$2; shift 2
	cc "${flags[@]}" "$@" -DSV_FIXTURE="\"$here/sv_ents_hw_$slice.c\"" \
		-c "$here/c_ref_$slice.c" -o "$dest"
}

# A second copy of just this slice measures the effect of hwsv's flags.
case $part in
	g1) names=(SV_AddToFatPVS SV_FatPVS fatbytes fatpvs missiles ravens raven2s
		nummissiles numravens numraven2s SV_AddMissileUpdate SV_EmitMissileUpdate
		SV_EmitRavenUpdate SV_EmitPackedEntities) ;;
	g2) names=(sv_alpha_field_ofs SV_ResolveAlphaField SV_WriteDelta SV_EmitPacketEntities) ;;
	g3) names=(SV_WriteInventory) ;;
	g4) names=(SV_WriteEntitiesToClient SV_WritePlayersToClient cardioid_rating) ;;
esac
rename=()
for s in "${names[@]}"; do rename+=("-D$s=f_$s"); done
original "$part" "$work/fast.o" -O2 -ffast-math "${rename[@]}"
build_run() {
	local dir=$work/$1; shift
	mkdir -p "$dir"
	original "$part" "$dir/original.o" "${ieee[@]}" "$@"
	cc "${flags[@]}" -O2 -g -DGENERATE -c "$here/${part}_cases.c" -o "$dir/cases.o"
	cc "${flags[@]}" "$@" -O2 "${targets[@]}" "$dir/cases.o" "$dir/original.o" "$work/fast.o" \
		"$work/deps/release/libengine_rs.a" -lm -Wl,--gc-sections -o "$dir/audit"
	if [[ $part == g4 ]] && nm --defined-only "$dir/audit" | grep -E ' [Tt] SV_WriteEntitiesToClient$'; then
		echo 'FAIL: Rust G4 linked into C audit' >&2; exit 1
	fi
	timeout -k 10 "$LIMIT" "$dir/audit" >"$dir/records" || { tail "$dir/records" >&2; exit 1; }
	check_floors "$dir/records"
}
build_run opt -O2 -g
if ((check)); then diff -u "$fixture" "$work/opt/records"; fi
build_run cov -O0 -g --coverage
diff -u "$work/opt/records" "$work/cov/records"
(cd "$work/cov" && gcov -o . original.o >/dev/null)
file="$work/cov/sv_ents_hw_$part.c.gcov"
[[ -s $file ]] || { echo "FAIL: missing $file" >&2; exit 1; }
if grep -E '^ *(#####|=====):' "$file" >&2; then echo "FAIL: uncovered lines in $part" >&2; exit 1; fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$file")
echo "coverage: every executable line of sv_ents_hw_$part.c ran ($lines), no exemptions"
if ((!check)); then
	mkdir -p "$here/fixtures"
	cp "$work/opt/records" "$fixture"
fi
rm -rf "$work"

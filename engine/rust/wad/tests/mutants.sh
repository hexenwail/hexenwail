#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Test only temporary copies; never rewrite the production module. A custom
# command after -- runs in a private rust/ with src/wad.rs (2 = build error).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/rust/src"
cd "$work/rust"
export CARGO_TARGET_DIR="$work/target"
# The replay, not a const layout assertion, must catch a broken field layout.
perl -0pe 's/^const _: \(\) = \{.*?^\};\n//ms' "$here/../../src/wad.rs" >"$work/base"
cp "$work/base" src/wad.rs

replay() {
	cargo test --release --offline --manifest-path wad/Cargo.toml --test replay --no-run || return 2
	local tests=("$CARGO_TARGET_DIR"/release/deps/replay-*)
	local bin
	for bin in "${tests[@]}"; do
		if [[ -x $bin ]]; then
			timeout -k 5 60 "$bin" && return 0
			return 1
		fi
	done
	return 2
}
if [[ ${1:-} == -- && $# -gt 1 ]]; then
	shift
	kill_cmd=("$@")
elif [[ $# == 0 ]]; then
	mkdir wad
	cp -r "$here"/../{Cargo.toml,build.rs,src,tests} wad/
	kill_cmd=(replay)
else
	echo "usage: $0 [-- command ...]" >&2; exit 2
fi

# One Perl substitution per mutant, applied afresh to the stripped baseline.
# shellcheck disable=SC2016 # Perl capture groups, not shell variables
mutants=(
	'swap size and disksize|s/pub disksize: c_int,\n    pub size: c_int/pub size: c_int,\n    pub disksize: c_int/'
	'byte-swap LittleLong result|s/\n    little_long\(v\)\n/\n    little_long(v).swap_bytes()\n/'
	'skip release|s/free\(wad_base.cast::<c_void>\(\)\);/;/'
	'free an interior pointer|s/free\(wad_base\./free(wad_base.wrapping_add(1)./'
	'non-null path id|s/FS_LoadMallocFile\(filename, core::ptr::null_mut\(\)/FS_LoadMallocFile(filename, \&mut 0/'
	'wrong missing-file diagnostic|s/couldn.t load/cannot load/'
	'wrong bad-id diagnostic|s/have WAD2 id\\n/have WAD2 id/'
	'ignore W|s/if identification\[0\] != .*\n        \|\| /if /'
	'ignore A|s/\n        \|\| identification\[1\] != .*//'
	'ignore D|s/\n        \|\| identification\[2\] != .*//'
	'ignore 2|s/\n        \|\| identification\[3\] != .*//'
	'round down odd table offset|s/wrapping_offset\(infotableofs as isize\)/wrapping_offset((infotableofs \& !3) as isize)/'
	'stop load one lump early|s/while i < wad_numlumps/while i + 1 < wad_numlumps/'
	'overwrite size with disksize|s/(field_ptr::<c_int>\(entry, core::mem::offset_of!\(LumpInfoC, size\)\),\s*)little_long.*?\)\)\),/${1}core::ptr::read_unaligned(field_ptr::<c_int>(entry, 4)),/s'
	'omit in-place cleanup|s/W_CleanupName\(name, name\);/;/'
	'leave final name byte dirty|s/while i < NAME_LEN \{\n        \*out/while i + 1 < NAME_LEN {\n        *out/'
	'stop cleanup at 15|s/while i < NAME_LEN/while i + 1 < NAME_LEN/'
	'fold A incorrectly|s/\(b\x27A\x27\.\./(b\x27B\x27../'
	'fold Z incorrectly|s/\.\.=b\x27Z\x27/..=b\x27Y\x27/'
	'strip high bits|s/let c = \*input.add\(i\) as u8;/let c = *input.add(i) as u8 \& 127;/'
	'case-sensitive lookup|s/strcmp\(clean.as_ptr\(\), name_p\)/strcmp(name, name_p)/'
	'return first table entry|s/return wad_lumps.wrapping_add\(i as usize\)/return wad_lumps/'
	'wrong data offset|s/\.wrapping_offset\(filepos as isize\)\n        \.cast::<c_void>/.wrapping_offset(filepos as isize + 1)\n        .cast::<c_void>/'
	'report cleaned miss|s/(c"W_GetLumpinfo".as_ptr\(\),\n        )name,/${1}clean.as_ptr(),/'
	'write height into width|s/write_unaligned\(width, little_long\(core::ptr::read_unaligned\(width\)/write_unaligned(width, little_long(core::ptr::read_unaligned(height)/'
	'clobber first pixel|s/(let base = pic.cast::<u8>\(\);)/$1\n    *base.add(8) = 0;/'
)

if ! "${kill_cmd[@]}" >"$work/log" 2>&1; then
	cat "$work/log" >&2; echo 'FAIL: unmutated baseline' >&2; exit 2
fi
echo 'PASS: unmutated baseline'
survived=0
for m in "${mutants[@]}"; do
	name=${m%%|*}
	perl -0pe "${m#*|}" "$work/base" >src/wad.rs
	if cmp -s src/wad.rs "$work/base"; then
		echo "BROKEN MUTANT (no change): $name" >&2; exit 2
	fi
	rc=0
	"${kill_cmd[@]}" >"$work/log" 2>&1 || rc=$?
	case "$rc" in
		0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
		1) echo "killed: $name"; grep -m1 -E 'FAIL:|panicked at|signal:' "$work/log" || true ;;
		*) cat "$work/log" >&2; echo "BROKEN MUTANT: $name" >&2; exit 2 ;;
	esac
done
[[ $survived == 0 ]] || { echo "FAIL: $survived survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the release replay, or `-- command ...` from an isolated Rust root
# containing src/sizebuf.rs. A compile failure is an error, never a kill.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/src" "$work/tests" "$work/sizebuf/tests"
cp "$here/../../src/lib.rs" "$work/src/"
cp "$here/../../tests/shared_abi.rs" "$work/tests/"
cp -R "$here/.."/{Cargo.toml,build.rs,src} "$work/sizebuf/"
cp -R "$here/replay.rs" "$here/fixtures" "$work/sizebuf/tests/"
cd "$work"
export CARGO_TARGET_DIR="$work/target"
# Strip the const layout checks in the baseline as well as the mutants.
perl -0pe 's/\nconst _: \(\) = \{.*?\n\};\n//s' "$here/../../src/sizebuf.rs" >original
cp original src/sizebuf.rs

replay() {
	cargo test --release --offline --manifest-path sizebuf/Cargo.toml --test replay --no-run || return 2
	local binary
	for binary in target/release/deps/replay-*; do
		if [[ -x $binary ]]; then
			timeout 60 "$binary"
			return $?
		fi
	done
	return 2
}

kill_cmd=(replay)
if [[ $# -gt 0 ]]; then
	[[ $1 == -- && $# -gt 1 ]] || { echo "usage: $0 [-- command ...]" >&2; exit 2; }
	shift
	kill_cmd=("$@")
fi
"${kill_cmd[@]}" >log 2>&1 || { cat log >&2; echo 'baseline failed' >&2; exit 2; }

# name|perl substitution; the baseline must differ after each substitution.
mutants=(
	'wrong ABI name offset|s/offset_of!\(SizeBufC, name\)\n/offset_of!(SizeBufC, name) + 1\n/'
	'external capacity off by one|s/\(\*buf\).maxsize = length;/(*buf).maxsize = length - 1;/'
	'init overwrites caller storage|s/\(\*buf\).data = data;/(*buf).data = data; *data = 0;/'
	'wrong minimum hunk size|s/length.max\(256\)/length.max(255)/'
	'clear leaves a byte used|s/buf.cursize = 0;/buf.cursize = 1;/'
	'clear leaves overflow set|s/buf.overflowed = 0;/buf.overflowed = 1;/'
	'exact fill overflows|s/wrapping_add\(length\) <= buf.maxsize/wrapping_add(length) < buf.maxsize/'
	'ignore forbidden overflow|s/if buf.allowoverflow == 0/if false/'
	'accept one byte too large|s/if length > buf.maxsize/if length > buf.maxsize + 1/'
	'wrong forbidden overflow text|s/overflow without allowoverflow/overflow without permission/'
	'wrong too-large diagnostic|s/is > full buffer size/is too big/'
	'forget unnamed fallback|s/unnamed buffer/no name/'
	'lose repeated overflow warning|s/Overflow::Restart => CON_Printf/Overflow::Restart if (*buf).overflowed != 0 => (),\n                Overflow::Restart => CON_Printf/'
	'wrong requested count in warning|s/Overflow::Restart => CON_Printf\(.*?name, used, capacity, \Klength,/length + 1,/s'
	'wrong overflow name|s/\n            buf.name\n/\n            c"other".as_ptr()\n/'
	'lose overflow flag|s/buf.overflowed = 1;/buf.overflowed = 0;/'
	'get always returns the base|s/let data = buf.data.wrapping_offset\(buf.cursize as isize\);/let data = buf.data;/'
	'forget previous cursor|s/buf.cursize = buf.cursize.wrapping_add\(length\);/buf.cursize = length;/'
	'write one byte short|s/memcpy\(dst, data, length as usize\)/memcpy(dst, data, (length as usize).saturating_sub(1))/'
	'print drops terminator|s/wrapping_add\(1\)/wrapping_add(0)/'
	'print always appends|s/let replace = used/let replace = false \&\& used/'
	'print fails to back up|s/dst.sub\(1\)/dst.sub(0)/'
)

survived=0
for mutant in "${mutants[@]}"; do
	name=${mutant%%|*}
	perl -0pe "${mutant#*|}" original >src/sizebuf.rs
	if cmp -s original src/sizebuf.rs; then echo "BROKEN MUTANT (no change): $name" >&2; exit 2; fi
	rc=0
	"${kill_cmd[@]}" >log 2>&1 || rc=$?
	case "$rc" in
		0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
		1|42|101|124|134|139) echo "killed: $name (exit $rc)" ;;
		*) cat log >&2; echo "BROKEN MUTANT ($rc): $name" >&2; exit 2 ;;
	esac
done
[[ $survived == 0 ]] || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

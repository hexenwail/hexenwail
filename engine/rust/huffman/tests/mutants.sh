#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the frozen huffman fixtures can still fail.  Applies each mutant to
# engine/rust/src/huffman.rs in turn, runs the kill command, and requires it to
# FAIL (kill) for every mutant.  The file is restored on exit.
#
#   bash engine/rust/huffman/tests/mutants.sh                 # kill command: the replay
#   bash engine/rust/huffman/tests/mutants.sh -- some cmd...  # any other kill command
#
# Not part of check-rust-huffman.sh (it rewrites a tracked source); run it when
# the fixtures or huffman.rs change.  Needs perl and cargo.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../../src/huffman.rs"
crate="$here/.."
orig="$(mktemp)"
cp "$src" "$orig"
trap 'cp "$orig" "$src"; rm -f "$orig"' EXIT

# Default kill command: the release-profile replay (what the engine ships) must
# run and fail.  A mutant that merely fails to compile proves nothing, so that
# is an error (return 2, printed by the loop below), not a kill.
replay() {
	local out
	if out=$(cargo test --release --offline --manifest-path "$crate/Cargo.toml" 2>&1); then return 0; fi
	if grep -q 'could not compile' <<<"$out"; then
		echo "BROKEN MUTANT (does not compile)" >&2; echo "$out" >&2; return 2
	fi
	return 1
}
errf="$(mktemp)"
trap 'cp "$orig" "$src"; rm -f "$orig" "$errf"' EXIT
if [ "${1:-}" = "--" ]; then shift; kill_cmd=("$@"); else kill_cmd=(replay); fi

# name|perl -0 substitution (applied to huffman.rs)
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'Masks 0x10 and 0x20 swapped|s/0x10, 0x20/0x20, 0x10/'
	'HuffEncode clears unused padding bits|s/\(previous\(dst\) & \(0xff << used\)\) \| tail as u8/tail as u8/'
	'GetBit inverted|s/MASKS\[pos % 8\] != 0/MASKS[pos % 8] == 0/'
	'FindTab one-branch code loses its 1 bit|s/\(bits << 1\) \| 1\)/(bits << 1))/'
	'BuildTree min1 tie-break < becomes <=|s/w\.freq < min1/w.freq <= min1/'
	'BuildTree min2 tie-break < becomes <=|s/w\.freq < min2/w.freq <= min2/'
	'BuildTree zero and one children swapped|s/zero = work\[minat2\]/zero = work[minat1]/; s/one = work\[minat1\]/one = work[minat2]/'
	'BuildTree subtracts the two frequencies|s/min2 \+ min1/min2 - min1/'
	'HuffInit perturbs one frequency|s/, &HUFF_FREQ\);/, \&{ let mut f = HUFF_FREQ; f[32] += 1.0; f });/'
	'Huffman_freq reads the neighbour|s/\n    HUFF_FREQ\[index\]\n/\n    HUFF_FREQ[index ^ 1]\n/'
	'HuffEncode omits word bit reversal|s/word\.reverse_bits\(\)\.to_le_bytes\(\)/word.to_le_bytes()/'
	'HuffEncode advances one bit too far|s/bitat \+= tab\.len;/bitat += tab.len + 1;/'
	'HuffEncode writes at out, not out+1|s/let mut dst = 1;/let mut dst = 0;/'
	'HuffEncode padding count off by one|s/\(8 \* \(outlen - 1\) - bitat\) as u8/(8 * (outlen - 1) - bitat + 1) as u8/'
	'HuffEncode rounds the length down a bit early|s/1 \+ \(bitat \+ 7\) \/ 8/1 + (bitat + 6) \/ 8/'
	'HuffEncode raw fallback needs strictly larger|s/outlen >= inlen \+ 1/outlen > inlen + 1/'
	'HuffEncode raw marker 0xff -> 0xfe|s/write\(0, &\[0xff\]\);/write(0, \&[0xfe]);/'
	'HuffEncode raw outlen drops the header|s/return inlen \+ 1;/return inlen;/'
	'HuffDecode inlen guard off by one|s/if inlen <= 0 \{/if inlen < 0 {/'
	'HuffDecode raw copy ignores maxlen|s/payload\.len\(\)\.min\(maxlen\)/payload.len().min(maxlen + 1)/'
	'HuffDecode padding count ignored|s/data_bits.saturating_sub\(header as usize\)/data_bits/'
	'HuffDecode bound removed (reads past the packet)|s/if bits >= data_bits \{\s+return outlen;\s+\}//'
	'HuffDecode bound one bit late|s/if bits >= data_bits \{/if bits > data_bits {/'
	'HuffDecode maxlen check off by one|s/if outlen > maxlen \{/if outlen >= maxlen {/'
	'HuffDecode reads bits from the header byte|s/get_bit\(payload, bits\)/get_bit(input, bits)/'
	'HuffDecode keeps decoding past maxlen|s/return outlen; \/\/ count but do not store the first excess symbol/\/\/ no return/'
)

survived=0
for m in "${mutants[@]}"; do
	name="${m%%|*}"; sub="${m#*|}"
	perl -0pe "$sub" "$orig" >"$src"
	if cmp -s "$src" "$orig"; then echo "BROKEN MUTANT (no change): $name" >&2; exit 2; fi
	rc=0
	"${kill_cmd[@]}" >/dev/null 2>"$errf" || rc=$?
	if [ "$rc" -eq 2 ]; then cat "$errf" >&2; echo "(mutant: $name)" >&2; exit 2; fi
	if [ "$rc" -eq 0 ]; then
		echo "SURVIVED: $name"; survived=$((survived + 1))
	else
		echo "killed:   $name"
	fi
done
cp "$orig" "$src"
[ "$survived" -eq 0 ] || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

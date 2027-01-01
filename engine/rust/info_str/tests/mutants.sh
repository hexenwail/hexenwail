#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the frozen info_str fixtures and reference model can still fail.
# Applies each mutant to engine/rust/src/info_str.rs in turn, runs the kill
# command, and requires it to FAIL (kill) for every mutant.  The file is
# restored on every exit path.
#
#   bash engine/rust/info_str/tests/mutants.sh                 # kill command: the replay
#   bash engine/rust/info_str/tests/mutants.sh -- some cmd...  # any other kill command
#
# A custom kill command exits 0 when the mutant survives, 1 when it is killed
# and 2 when the mutated source does not build (printed, never a kill).
#
# Not part of check-rust-info-str.sh (it rewrites a tracked source); run it
# when the fixtures or info_str.rs change.  Needs perl and cargo.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$here/../../src/info_str.rs"
crate="$here/.."
orig="$(mktemp)"
errf="$(mktemp)"
cp "$src" "$orig"
# Restores the tracked file on every exit path, including a failed mutant.
trap 'cp "$orig" "$src"; rm -f "$orig" "$errf"' EXIT

# Default kill command: the release-profile replay (what the engine ships) must
# run and fail.  A mutant that merely fails to compile proves nothing, so that
# is an error (return 2, printed by the loop below), not a kill.  A mutant that
# loops forever is a kill: timeout exits 124.  Compilation
# runs first and outside the timeout, so a slow build is never read as a kill.
replay() {
	local out
	# Compile first, with no timeout: a slow build must never read as a kill.
	if ! out=$(cargo test --release --offline --no-run --manifest-path "$crate/Cargo.toml" 2>&1); then
		echo "BROKEN MUTANT (does not compile)" >&2; echo "$out" >&2; return 2
	fi
	# Built above, so only a hang of a test binary that ran is a kill (rc 124).
	if timeout 60 cargo test --release --offline --manifest-path "$crate/Cargo.toml" >/dev/null 2>&1; then return 0; fi
	return 1
}
if [ "${1:-}" = "--" ]; then shift; kill_cmd=("$@"); else kill_cmd=(replay); fi

# name|perl -0 substitution (applied to info_str.rs).  Every pattern is
# anchored on code, never on the doc comments that quote it.
#
# Left out as equivalent: `if len < 20` -> `if len <= 20` in Info_Print (at
# len == 20 the pad is zero bytes and key[20] = 0 is the terminator already
# written), and `(*var).integer` -> `((*var).integer != 0) as c_int` (the only
# use is `== 0`).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'key/value limit 63 -> 64|s/const MAX_KEYVALUE: usize = 63;/const MAX_KEYVALUE: usize = 64;/'
	'key/value limit 63 -> 62|s/const MAX_KEYVALUE: usize = 63;/const MAX_KEYVALUE: usize = 62;/'
	'value length not checked|s/ \|\| valuelen > MAX_KEYVALUE//'
	'key length not checked|s/if keylen > MAX_KEYVALUE \|\| valuelen/if valuelen/'
	'maxsize check >= becomes >|s/added \+ len >= maxsize/added + len > maxsize/'
	'maxsize check forgets the second separator|s/added \+ len >= maxsize/keylen + 1 + valuelen + len >= maxsize/'
	'maxsize check forgets the first separator|s/added \+ len >= maxsize/keylen + valuelen + 1 + len >= maxsize/'
	'rotation has three slots|s/INFO_VALUE_INDEX \+ 1\) % 4;/INFO_VALUE_INDEX + 1) % 3;/'
	'rotation never advances|s/INFO_VALUE_INDEX = \(INFO_VALUE_INDEX \+ 1\) % 4;/INFO_VALUE_INDEX = INFO_VALUE_INDEX % 4;/'
	'rotation advances only on a hit|s/        INFO_VALUE_INDEX = \(INFO_VALUE_INDEX \+ 1\) % 4;\n//;s/            return value;/            unsafe { INFO_VALUE_INDEX = (INFO_VALUE_INDEX + 1) % 4; }\n            return value;/'
	'every lookup shares slot 0|s/INFO_VALUE\[INFO_VALUE_INDEX\]\)/INFO_VALUE[0])/'
	'lookup does not skip a leading separator|s/if unsafe \{ \*s \} == BACKSLASH/if false/'
	'lookup returns on a key mismatch|s/strcmp\(key, pkey.as_ptr\(\)\) \} == 0/strcmp(key, pkey.as_ptr()) } != 0/'
	'removal memmove drops the NUL|s/buf\.copy_within\(end\.\., start\)/buf.copy_within(end..buf.len() - 1, start)/'
	'removal keeps the separator before the pair|s/buf\.copy_within\(end\.\., start\)/buf.copy_within(end.., start + 1)/'
	'removal moves from one byte early|s/buf\.copy_within\(end\.\., start\)/buf.copy_within(end - 1.., start)/'
	'removal accepts a backslash in the key|s/if key\.contains\(&b\x27\\\\\x27\)/if false/'
	'prefixed removal matches != prefix|s/unwrap_or\(0\) == prefix/unwrap_or(0) != prefix/'
	'prefixed removal stops after one key|s/len -= end - start;\n                start = 0;/return;/'
	'prefixed removal does not restart|s/len -= end - start;\n                start = 0;/len -= end - start;\n                start = end;/'
	'Info_SetValueForKey allows * keys|s/if first == Some\(b\x27\*\x27\) \{/if false {/'
	'Info_SetValueForKey rejects _ keys instead|s/if first == Some\(b\x27\*\x27\) \{/if first == Some(b\x27_\x27) {/'
	'Info_SetValueForKey caps maxsize by one|s/Info_SetValueForStarKey\(s, key, value, maxsize\)/Info_SetValueForStarKey(s, key, value, maxsize - 1)/'
	'empty value does not delete the key|s/if fvalue\[0\] == 0 \{\n        return;/if false {\n        return;/'
	'set does not remove the old key first|s/    unsafe \{ Info_RemoveKey\(s, fkey\.as_ptr\(\)\.cast::<c_char>\(\)\) \};\n//'
	'set overwrites instead of appending|s/s\.add\(len\)\.cast::<MaybeUninit<u8>>/s.cast::<MaybeUninit<u8>>/'
	'value copy truncated at 62 bytes|s/fvalue\[\.\.valuelen\]/fvalue[..valuelen.min(62)]/'
	'quote check removed|s/if found & FOUND_QUOTE != 0 \{/if false {/'
	'backslash check removed|s/if found & FOUND_BACKSLASH != 0 \{/if false {/'
	'value not scanned for backslash or quote|s/filter_string\(highchars, value, fvalue, &mut found\)/filter_string(highchars, value, fvalue, \&mut 0)/'
	'#687 empty test reads the raw value|s/if fvalue\[0\] == 0 \{/if unsafe { *value } == 0 {/'
	'#687 quote check reads the raw strings|s/if found & FOUND_QUOTE != 0 \{/if key.contains(\&34) || value.contains(\&34) {/'
	'#687 backslash check reads the raw strings|s/if found & FOUND_BACKSLASH != 0 \{/if key.contains(\&92) || value.contains(\&92) {/'
	'#687 old pair removed by the raw key|s/Info_RemoveKey\(s, fkey\.as_ptr\(\)\.cast::<c_char>\(\)\)/Info_RemoveKey(s, key)/'
	'#687 length limit counts the raw bytes|s/if keylen > MAX_KEYVALUE \|\| valuelen > MAX_KEYVALUE/if key.len() > MAX_KEYVALUE || value.len() > MAX_KEYVALUE/'
	'#687 maxsize counts the raw bytes|s/if added \+ len >= maxsize/if unsafe { CStr::from_ptr(key).to_bytes().len() + 1 + CStr::from_ptr(value).to_bytes().len() + 1 } + len >= maxsize/'
	'#687 * ban reads the raw first byte|s/if first == Some\(b\x27\*\x27\) \{/if unsafe { *key } == b\x27*\x27 as c_char {/'
	'filtered length stops counting at the buffer|s/            if len < FILTER_BUF - 1 \{\n                out\[len\] = c;\n            \}\n            len \+= 1;/            if len < FILTER_BUF - 1 {\n                out[len] = c;\n                len += 1;\n            }/'
	'sv_highchars sense inverted|s/if highchars == 0 \{/if highchars != 0 {/'
	'filter keeps byte 13|s/\(c > 13\)\.then_some/(c >= 13).then_some/'
	'filter drops byte 14|s/\(c > 13\)\.then_some/(c > 14).then_some/'
	'filter lower bound 31 not 32|s/\(c >= 32\)\.then_some/(c >= 31).then_some/'
	'high bit not stripped|s/let c = c & 127;/let c = c;/'
	'unregistered sv_highchars reads as on|s/if var\.is_null\(\) \{\n        0/if var.is_null() {\n        1/'
	'reads another cvar|s/c"sv_highchars"/c"sv_highchar"/'
	'print pads to 19 columns|s/if len < 20/if len < 19/;s/key\[len\.\.20\]/key[len..19]/;s/key\[20\] = 0/key[19] = 0/'
	'print drops the MISSING VALUE text|s/c"MISSING VALUE\\n"/c"MISSING\\n"/'
	'print does not skip a leading separator|s/(fn Info_Print\(.*?)(if unsafe \{ \*s \} == BACKSLASH)/${1}if false/s'
	'print does not skip the value separator|s/len \+ usize::from\(boundary == BACKSLASH\)/len/'
	'CON_Printf flags are not _PRINT_NORMAL|s/const PRINT_NORMAL: c_uint = 0;/const PRINT_NORMAL: c_uint = 1;/'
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

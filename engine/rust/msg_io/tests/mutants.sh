#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the release replay (or -- COMMAND... in a scratch engine/rust tree).
# Custom commands return 0 for success, 1 for a test failure, 2 for a build
# error. Never edit the engine sources or reuse the production target dir.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
rust="$(cd "$here/../.." && pwd)"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/rust/src"
cd "$work/rust"
export CARGO_TARGET_DIR="$work/target"
# Strip compile-time layout asserts only in the private copy. The runtime
# layout check must be what kills the swapped-fields mutant.
sed '/^const _: () = {$/,/^};$/d' "$rust/src/msg_io.rs" >"$work/orig"
cp "$work/orig" src/msg_io.rs

replay() {
	local args=(--release --offline --manifest-path msg_io/Cargo.toml)
	cargo test "${args[@]}" --no-run || return 2
	cargo test "${args[@]}" || return 1
}
if [[ ${1:-} == -- ]]; then
	shift
	kill_cmd=("$@")
	cp "$rust"/{Cargo.toml,build.rs} .
	ln -s "$rust/../hexenworld" ../hexenworld
	for path in "$rust"/src/*; do
		[[ ${path##*/} == msg_io.rs ]] || ln -s "$path" src/
	done
	ln -s "$rust"/{hashindex,mathlib} .
else
	kill_cmd=(replay)
	cp "$rust"/src/{sizebuf,lib}.rs src/
	mkdir msg_io tests
	cp "$rust/tests/shared_abi.rs" tests/
	cp -R "$rust/msg_io"/{Cargo.toml,build.rs,src,tests} msg_io/
fi
"${kill_cmd[@]}" || { echo 'FAIL: unmutated baseline failed' >&2; exit 2; }

# name|perl substitution. Anchor on executable code, not prose in msg_io.rs.
# shellcheck disable=SC2016
mutants=(
	'layout: swap button and impulse|s/pub buttons: u8,\n    pub impulse: u8,/pub impulse: u8,\n    pub buttons: u8,/'
	'char: clamp instead of truncating|s/(fn char_byte\([^}]*?)c as u8/${1}c.clamp(-128, 127) as u8/'
	'byte: discard high bit|s/(fn byte\(c: c_int[^}]*?)c as u8/${1}(c \& 127) as u8/'
	'short: wrong shift|s/\(c as i16\).to_le_bytes\(\)/[c as u8, (c >> 7) as u8]/'
	'long: duplicate middle byte|s/c.to_le_bytes\(\)/{ let [a,b,_,d] = c.to_le_bytes(); [a,b,b,d] }/'
	'float: reverse write order|s/to_bits\(\).to_le_bytes/to_bits().to_be_bytes/'
	'string: omit terminator|s/strlen\(s\) \} as c_int \+ 1/strlen(s) } as c_int/'
	'string: omit NULL write|s/if s.is_null\(\) \{/if s.is_null() { return;/'
	'text: format before opcode|s/(        match opcode \{[^}]+\})\n(        let value = text\(\);)/$2\n$1/'
	'text: reuse opcode buffer|s/        match opcode \{/        let buf = out(); let out = || buf;\n        match opcode {/'
	'text: lose char opcode|s/TextOpcode::Char\(code\) => MSG_WriteChar\(out\(\), code\)/TextOpcode::Char(_) => ()/'
	'quantizer: saturate overflow|s/if f >= 2147483648.0/if false/'
	'coord: truncate positive|s/f \* 8.0 \+ 0.5/f * 8.0/'
	'coord: truncate negative|s/f \* 8.0 - 0.5/f * 8.0/'
	'coords: snapshot before overflow|s/(fn write_coords[^{]+\{)/$1\n    let snapshot = unsafe { *v.cast::<[f32; 3]>() };\n    let v = snapshot.as_ptr();/'
	'floats: snapshot before overflow|s/(fn write_floats[^{]+\{)/$1\n    let snapshot = unsafe { *v.cast::<[f32; N]>() };\n    let v = snapshot.as_ptr();/'
	'angle: truncate positive|s/\(256.0 \/ 360.0\) \+ 0.5/(256.0 \/ 360.0)/'
	'angle16: wrong scale|s/\(65536.0 \/ 360.0\)/(65535.0 \/ 360.0)/'
	'command: lose angle3 flag|s/bits \|= CM_ANGLE3;/bits |= CM_ANGLE1;/'
	'command: swap forward and side flags|s/\[CM_FORWARD, CM_SIDE, CM_UP\]/[CM_SIDE, CM_FORWARD, CM_UP]/'
	'command: select scaled moves|s/presence\(MOVE_BITS, \&movement\)/presence(MOVE_BITS, |i| move_byte(movement(i)))/'
	'command: snapshot moves before overflow|s/        emit\(\&\[byte\(bits\)\]\);/        let moves = [movement(0), movement(1), movement(2)]; let movement = |i: usize| moves[i];\n$&/'
	'command: reverse movement bytes|s/move_byte\(movement\(i\)\)/move_byte(movement(2 - i))/'
	'command: wrong movement scale|s/value \/ MOVE_UNIT/value \/ 2/'
	'command: always send light|s/\(long_msg != 0\)\.then/true.then/'
	'begin: ignore selected buffer|s/MSG_READBUF = message/MSG_READBUF = \&raw mut net_message/'
	'begin: retain previous selection|s/MSG_BeginReadingFrom\(default\)/MSG_BeginReadingFrom(MSG_READBUF)/'
	'begin: keep badread|s/    msg_badread = 0;//'
	'begin: keep cursor|s/    msg_readcount = 0;//'
	'char: zero extend|s/b as i8 as i32/b as i32/'
	'byte: reject exact fit|s/Some\(\(\*bytes,/if N == 1 \&\& start + N == packet.len() { return None; } Some((*bytes,/'
	'short: zero extend|s/i16::from_le_bytes/u16::from_le_bytes/'
	'short: advance on failure|s/self.badread = 1/if N == 2 { self.cursor += 1; } self.badread = 1/'
	'long: wrong top shift|s/i32::from_le_bytes/|[a,b,c,d]| i32::from_le_bytes([a,b,c,0]) | ((d as i32) << 23)/'
	'long: skip badread|s/self.badread = 1/if N != 4 { self.badread = 1; }/'
	'float: accept three bytes|s/(scalar::float\(unsafe \{ read\(\|r\| r.next\(\))/$1.or_else(|| r.next::<3>().map(|[a,b,c]| [a,b,c,0]))/'
	'float: lose sign bit|s/f32::from_le_bytes/|b| f32::from_bits(u32::from_le_bytes(b) \& 0x7fffffff)/'
	'float vector: discard complete prefix|s/core::array::from_fn\(\|_\| scalar::float\(r.next\(\)\)\)/{ let values = $&; if r.badread != 0 { [0.0; N] } else { values } }/'
	'string: signed character reader|s/let c = byte\(self.next/let c = signed_byte(self.next/'
	'string: stop one byte early|s/l < 2048 - 1/l < 2048 - 2/'
	'line: stop at CR|s/c == b\x27\\n\x27 as c_int/c == 13/'
	'coord: wrong read scale|s/\(1.0 \/ 8.0\)/(1.0 \/ 4.0)/'
	'angle: unsigned read|s/scalar::angle\(unsafe \{ MSG_ReadChar/scalar::angle(unsafe { MSG_ReadByte/'
	'angle16: wrong read scale|s/360.0 \/ 65536.0/360.0 \/ 65535.0/'
	'command: incomplete clear|s/(memset\(move_.cast\(\), 0, )core::mem::size_of::<UsercmdC>\(\)/${1}16/'
	'command: unsigned movement|s/move_distance\(signed_byte\(self.next\(\)\)\)/move_distance(byte(self.next()))/'
	'command: stop movement after failed angle|s/let movement = \[\&mut cmd.forwardmove/if self.badread != 0 { return; } let movement = [\&mut cmd.forwardmove/'
	'command: always read light|s/if long_msg != 0 \{/if true {/'
)
survived=0
for m in "${mutants[@]}"; do
	name=${m%%|*}
	perl -0pe "${m#*|}" "$work/orig" >src/msg_io.rs
	if cmp -s "$work/orig" src/msg_io.rs; then echo "BROKEN MUTANT (no change): $name" >&2; exit 2; fi
	rc=0
	"${kill_cmd[@]}" >"$work/log" 2>&1 || rc=$?
	case $rc in
		0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
		1) echo "killed: $name" ;;
		*) cat "$work/log" >&2; echo "BROKEN MUTANT: $name" >&2; exit 2 ;;
	esac
done
((survived == 0)) || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# An alternate command after -- builds with the private SV_REDIRECT_HW_SRC.
# It returns 0 on success, 1 on a test failure, 2 on a build failure.
set -euo pipefail
ulimit -c 0
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export SV_REDIRECT_HW_SRC="$work/src/sv_redirect_hw.rs" CARGO_TARGET_DIR="$work/target"
original="$here/../../src/sv_redirect_hw.rs"
mkdir -p "$work/src"
cp "$original" "$SV_REDIRECT_HW_SRC"

replay() {
	local args=(--release --offline --manifest-path "$work/sv_redirect_hw/Cargo.toml" --test replay)
	cargo test "${args[@]}" --no-run || return 2
	cargo test "${args[@]}" || return 1
}
if [[ ${1:-} == -- && $# -ge 2 ]]; then
	shift
	kill_cmd=("$@")
elif (( $# == 0 )); then
	mkdir -p "$work/sv_redirect_hw/tests"
	cp -r "$here/../Cargo.toml" "$here/../src" "$work/sv_redirect_hw/"
	cp -r "$here/replay.rs" "$here/fixtures" "$work/sv_redirect_hw/tests/"
	ln -s "$here/../../msg_io" "$work/msg_io"
	mkdir -p "$work/tests"
	cp "$here/../../tests/"{shared_abi,replay_build}.rs "$work/tests/"
	cp "$here/../../src/lib.rs" "$work/src/"
	kill_cmd=(replay)
else
	echo "usage: $0 [-- command ...]" >&2; exit 2
fi
"${kill_cmd[@]}" || { echo 'FAIL: unmodified baseline' >&2; exit 2; }

# Literal, unique substitutions. No compile-time asserts in sv_redirect_hw.rs.
mutants=(
	'sv_redirected = mode@sv_redirected = RD_NONE'
	'(*(&raw mut OUTPUT)).clear()@'
	'self.bytes[0] = 0;@'
	'self.bytes[end] = 0;@'
	'CAPACITY - 1 - self.used@CAPACITY - 2 - self.used'
	'out.used + msg.len() >= CAPACITY@out.used + msg.len() > CAPACITY'
	'out.append(msg);\n            }\n            Action::Done@out.clear();\n            }\n            Action::Done'
	'*mode = RD_NONE;@*mode = RD_CLIENT;'
	'self.developer == 0@self.developer != 0'
	'self.full_log == 0@self.full_log != 0'
	'self.suppressed() => Log@self.suppressed() => Echo'
	'self.flags & TERM_ONLY != 0@self.flags & TERM_ONLY == 0'
	'Echo => Log@Echo => Done'
	'Source::Client if self.level <@Source::Client if self.level <='
	'Source::Command if self.state == SS_DEAD@Source::Command if self.state != SS_DEAD'
	'Source::Broadcast => BroadcastEcho@Source::Broadcast => self.next_client()'
	'self.index < self.count@self.index < self.count - 1'
	'Lookup if self.level <@Lookup if self.level <='
	'self.threshold || self.state == CS_FREE@self.threshold || self.state != CS_FREE'
	'self.level = PRINT_HIGH;@self.level = 1;'
	'else { SVC_PRINT };@else { SVC_STUFFTEXT };'
	'{ SVC_STUFFTEXT } else@{ SVC_PRINT } else'
	'self.byte = self.level;@self.byte = 0;'
	'Opcode | Level => Text@Opcode | Level => Done'
	'0xff, 0xff, 0xff, 0xff@0xff, 0xff, 0xff, 0xfe'
	'PACKET_HEADER.len() + size)@PACKET_HEADER.len() + size - 1)'
	'RD_PACKET => Action::Packet@RD_PACKET => { out.clear(); Action::Packet }'
)
survived=0
for mutant in "${mutants[@]}"; do
	MUTANT="$mutant" perl -0pe '
		($old, $new) = split /\@/, $ENV{MUTANT}, -1;
		s/\\n/\n/g for $old, $new;
		die "bad mutation: $ENV{MUTANT}" unless (s/\Q$old\E/$new/g) == 1;
	' "$original" >"$SV_REDIRECT_HW_SRC"
	rc=0
	"${kill_cmd[@]}" >"$work/log" 2>&1 || rc=$?
	case "$rc" in
		0) echo "SURVIVED: $mutant"; survived=$((survived + 1)) ;;
		1) echo "killed: $mutant"; grep -m1 -E 'Assertion |panicked at' "$work/log" || true ;;
		*) cat "$work/log" >&2; echo "BROKEN MUTANT: $mutant" >&2; exit 2 ;;
	esac
done
(( survived == 0 )) || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"

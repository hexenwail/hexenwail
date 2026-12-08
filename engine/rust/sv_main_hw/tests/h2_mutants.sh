#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_hw slice H2 differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_main_hw.rs in turn, rebuilds the
# archive with sv_main_hw, runs run_h2_harness.sh without the coverage pass,
# and requires a MISMATCH -- a difference between the Rust and the C -- for
# every mutant except the ones marked EQUIVALENT, whose proofs are below, and
# the CONTROL, which only edits a comment and must survive.  The file is
# restored on exit.
#
#   bash engine/rust/sv_main_hw/tests/h2_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h2_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_hw.rs's slice H2 or the harness changes.  HARNESS_CASES sets
# the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.
#
# EQUIVALENT, with proofs:
#   * "digit test as the C spells it": `!(*s).is_ascii_digit()' and `*s <
#     48 || *s > 57' (the C's `*s < '0' || *s > '9'') are the same test of
#     a byte.  The C's char is signed, so its bytes from 0x80 are negative
#     and below '0'; the port's are above '9'.  Not a digit either way.
#   * "filters scanned last to first": SV_FilterPacket returns
#     filterban.integer when any filter matches and !filterban.integer when
#     none does, so which matching filter it stops at is not observable.
#
# Not listed: writeip carrying on after Sys_fopen fails (fprintf on NULL
# crashes the harness, a failure but not a MISMATCH), and SV_FilterPacket
# reading net_from at the wrong offset (the facts table check in the harness
# refuses a wrong netadr_ip before any case runs).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
src="$crate/src/sv_main_hw.rs"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
orig="$work/sv_main_hw.rs.orig"
cp "$src" "$orig"
trap 'cp "$orig" "$src"' EXIT
export HARNESS_CASES="${HARNESS_CASES:-50000}"
export HARNESS_FAIL_FAST=1

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/break; \/\/ free spot/break; \/\/ a free spot/'
	# StringToFilter
	'EQUIVALENT|digit test as the C spells it|s/        if !\(\*s\).is_ascii_digit\(\) \{\n            CON_Printf/        if *s < 48 || *s > 57 {\n            CON_Printf/'
	'KILL|any first byte read|s/        if !\(\*s\).is_ascii_digit\(\) \{\n            CON_Printf/        if *s == 0 {\n            CON_Printf/'
	'KILL|complaint reworded|s/c"Bad filter address: %s\\n"/c"Bad filter address %s\\n"/'
	'KILL|complaint prints the whole address|s/c"Bad filter address: %s\\n".as_ptr\(\), s\)/c"Bad filter address: %s\\n".as_ptr(), Cmd_Argv(1))/'
	'KILL|group saturates at 255|s/b\[i\] = atoi\(s.cast\(\)\) as u8;/b[i] = atoi(s.cast()).clamp(0, 255) as u8;/'
	'KILL|group keeps 7 bits|s/b\[i\] = atoi\(s.cast\(\)\) as u8;/b[i] = (atoi(s.cast()) \& 0x7f) as u8;/'
	'KILL|group capped at 127 digits|s/b\[i\] = atoi\(s.cast\(\)\) as u8;/b[i] = { let mut t = [0u8; 128]; let mut j = 0; while j < 127 \&\& (*s.add(j)).is_ascii_digit() { t[j] = *s.add(j); j += 1; } atoi(t.as_ptr().cast()) as u8 };/'
	'KILL|digits read past a letter|s/        while \(\*s\).is_ascii_digit\(\) \{\n            s = s.add\(1\);/        while (*s).is_ascii_alphanumeric() {\n            s = s.add(1);/'
	'KILL|every byte masked|s/        if b\[i\] != 0 \{\n            m\[i\] = 255;/        if true {\n            m[i] = 255;/'
	'KILL|mask byte 254|s/            m\[i\] = 255;/            m[i] = 254;/'
	'KILL|the end does not stop it|s/        if \*s == 0 \{\n            break;\n        \}\n//'
	'KILL|separator not skipped|s/            break;\n        \}\n        s = s.add\(1\);\n        i \+= 1;/            break;\n        }\n        i += 1;/'
	'KILL|three groups|s/    let mut i = 0;\n    while i < 4 \{/    let mut i = 0;\n    while i < 3 {/'
	'KILL|mask and compare swapped|s/\(\*out\).mask = c_uint::from_ne_bytes\(m\);\n    \(\*out\).compare = c_uint::from_ne_bytes\(b\);/(*out).mask = c_uint::from_ne_bytes(b);\n    (*out).compare = c_uint::from_ne_bytes(m);/'
	'KILL|compare big-endian|s/\(\*out\).compare = c_uint::from_ne_bytes\(b\);/(*out).compare = c_uint::from_be_bytes(b);/'
	'KILL|refused address clears the mask|s/            CON_Printf\(print_normal\(\), c"Bad filter address: %s\\n".as_ptr\(\), s\);\n            return false;/            CON_Printf(print_normal(), c"Bad filter address: %s\\n".as_ptr(), s);\n            (*out).mask = 0;\n            return false;/'
	# addip
	'KILL|free slots never reused|s/if \(\*list.add\(i as usize\)\).compare == FREE \{/if false {/'
	'KILL|a zero compare is free|s/if \(\*list.add\(i as usize\)\).compare == FREE \{/if (*list.add(i as usize)).compare == 0 {/'
	'KILL|full at 1023|s/if \*n == MAX_IPFILTERS as c_int \{/if *n == MAX_IPFILTERS as c_int - 1 {/'
	'KILL|full list silent|s/            CON_Printf\(print_normal\(\), c"IP filter list is full\\n".as_ptr\(\)\);\n//'
	'KILL|count not raised|s/            return;\n        \}\n        \*n \+= 1;/            return;\n        }/'
	'KILL|refused address not freed|s/        \(\*slot\).compare = FREE;/        {}/'
	'KILL|refused address zeroes the slot|s/        \(\*slot\).compare = FREE;/        (*slot).compare = FREE;\n        (*slot).mask = 0;/'
	# removeip
	'KILL|refused address searched|s/    if !string_to_filter\(Cmd_Argv\(1\), &mut flt\) \{\n        return;\n    \}/    string_to_filter(Cmd_Argv(1), \&mut flt);/'
	'KILL|mask not compared|s/if e.mask == flt.mask && e.compare == flt.compare \{/if e.compare == flt.compare {/'
	'KILL|compare not compared|s/if e.mask == flt.mask && e.compare == flt.compare \{/if e.mask == flt.mask {/'
	'KILL|nothing moved down|s/            while j < \*n \{\n                \*list.add\(\(j - 1\) as usize\) = \*list.add\(j as usize\);\n                j \+= 1;\n            \}\n//'
	'KILL|count not lowered|s/            \*n -= 1;\n//'
	'KILL|removal silent|s/            CON_Printf\(print_normal\(\), c"Removed.\\n".as_ptr\(\)\);\n//'
	'KILL|not-found without the address|s/c"Didn.t find %s.\\n".as_ptr\(\), Cmd_Argv\(1\)\);/c"Didn'"'"'t find %s.\\n".as_ptr(), c"".as_ptr());/'
	# listip
	'KILL|list header dropped|s/    CON_Printf\(print_normal\(\), c"Filter list:\\n".as_ptr\(\)\);\n//'
	'KILL|list one short|s/c"Filter list:\\n".as_ptr\(\)\);\n    let mut i: c_int = 0;\n    while i < NUMIPFILTERS \{/c"Filter list:\\n".as_ptr());\n    let mut i: c_int = 0;\n    while i < NUMIPFILTERS - 1 {/'
	'KILL|list bytes reversed|s/let b = \(\*list.add\(i as usize\)\).compare.to_ne_bytes\(\);\n        CON_Printf/let b = (*list.add(i as usize)).compare.to_be_bytes();\n        CON_Printf/'
	'KILL|list width 2|s/c"%3i.%3i.%3i.%3i\\n"/c"%2i.%2i.%2i.%2i\\n"/'
	# writeip
	'KILL|wrong directory|s/FS_MakePath\(f\(\).fs_userdir,/FS_MakePath(f().fs_userdir + 1,/'
	'KILL|text mode|s/Sys_fopen\(name, c"wb".as_ptr\(\)\)/Sys_fopen(name, c"w".as_ptr())/'
	'KILL|open failure silent|s/        CON_Printf\(print_normal\(\), c"Couldn.t open %s\\n".as_ptr\(\), name\);\n//'
	'KILL|masks written|s/let b = \(\*list.add\(i as usize\)\).compare.to_ne_bytes\(\);\n        fprintf/let b = (*list.add(i as usize)).mask.to_ne_bytes();\n        fprintf/'
	'KILL|file left open|s/    fclose\(fp\);\n//'
	'KILL|writing announced after the open|s/    CON_Printf\(print_normal\(\), c"Writing %s.\\n".as_ptr\(\), name\);\n\n    let fp = Sys_fopen\(name, c"wb".as_ptr\(\)\);/    let fp = Sys_fopen(name, c"wb".as_ptr());\n    CON_Printf(print_normal(), c"Writing %s.\\n".as_ptr(), name);/'
	# SV_SendBan
	'KILL|wrong print byte|s/f\(\).a2c_print as u8,/f().a2c_print as u8 + 1,/'
	'KILL|terminator not sent|s/NET_SendPacket\(15, /NET_SendPacket(14, /'
	'KILL|ban text changed|s/b.b., b.a., b.n., b.n., b.e., b.d.,/b'"'"'b'"'"', b'"'"'a'"'"', b'"'"'n'"'"', b'"'"'n'"'"', b'"'"'e'"'"', b'"'"'D'"'"',/'
	# SV_FilterPacket
	'EQUIVALENT|filters scanned last to first|s/let mut i: c_int = 0;\n    while i < NUMIPFILTERS \{\n        let e = \*list.add\(i as usize\);\n        if \(input & e.mask\) == e.compare \{\n            return ban;\n        \}\n        i \+= 1;/let mut i: c_int = NUMIPFILTERS - 1;\n    while i >= 0 {\n        let e = *list.add(i as usize);\n        if (input \& e.mask) == e.compare {\n            return ban;\n        }\n        i -= 1;/'
	'KILL|mask not applied|s/if \(input & e.mask\) == e.compare \{/if input == e.compare {/'
	'KILL|free slots skipped|s/if \(input & e.mask\) == e.compare \{/if e.compare != FREE \&\& (input \& e.mask) == e.compare {/'
	'KILL|address big-endian|s/let input = c_uint::from_ne_bytes\(/let input = c_uint::from_be_bytes(/'
	'KILL|filterban as 0 or 1|s/            return ban;/            return (ban != 0) as c_int;/'
	'KILL|no match returns filterban|s/    \(ban == 0\) as c_int\n/    ban\n/'
	'KILL|one past the count|s/let ban = \(\*\(&raw const filterban\)\).integer;\n\n    let mut i: c_int = 0;\n    while i < NUMIPFILTERS \{/let ban = (*(\&raw const filterban)).integer;\n\n    let mut i: c_int = 0;\n    while i <= NUMIPFILTERS {/'
)

# select by 1-based index, or all
if [ $# -gt 0 ]; then
	sel=("$@")
else
	sel=()
	for i in "${!mutants[@]}"; do sel+=("$((i + 1))"); done
fi

lib="$work/target/release/libengine_rs.a"
killed=0 bad=0
for n in "${sel[@]}"; do
	m="${mutants[$((n - 1))]}"
	kind="${m%%|*}"; rest="${m#*|}"
	name="${rest%%|*}"; sub="${rest#*|}"
	perl -0pe "$sub" "$orig" >"$src"
	if cmp -s "$src" "$orig"; then
		echo "BROKEN MUTANT #$n (no change): $name" >&2
		exit 2
	fi
	if ! cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$work/target" --features sv_main_hw >"$work/build.log" 2>&1; then
		cat "$work/build.log" >&2
		echo "BROKEN MUTANT #$n (does not compile): $name" >&2
		exit 2
	fi
	rc=0
	HARNESS_SKIP_COVERAGE=1 RUST_LIB="$lib" OUT="$work/run" \
		bash "$here/run_h2_harness.sh" >"$work/run.log" 2>&1 || rc=$?
	if grep -q '^MISMATCH' "$work/run.log"; then
		verdict=killed
		why=$(grep -m1 '^MISMATCH' "$work/run.log")
	elif [ "$rc" -ne 0 ]; then
		verdict=other
		why=$(grep -m1 -E 'FAIL|error|harness bug' "$work/run.log" || tail -1 "$work/run.log")
	else
		verdict=survived
		why=""
	fi
	case "$kind:$verdict" in
	KILL:killed) killed=$((killed + 1)); echo "killed     #$n: $name -- $why" ;;
	EQUIVALENT:survived) echo "equivalent #$n: $name (survives; proof in the header)" ;;
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict ${why}" ;;
	esac
done
cp "$orig" "$src"
echo "mutants: ${#sel[@]} run, $killed killed, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"

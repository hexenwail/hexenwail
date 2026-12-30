#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the HW IP filter replay can fail (#469 slice H2).
# Each requested sv_main_hw.rs mutant is compiled in a private engine
# crate. Only a MISMATCH is a kill; controls and equivalent edits must
# survive. HARNESS_CASES chooses a prefix (default 50000, rounded up to
# the next recorded boundary). Run in nix develop .#rust-harness.
#
#   bash engine/rust/sv_main_hw/tests/h2_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h2_mutants.sh 12 30      # mutants 12 and 30
#
# EQUIVALENT, with proofs:
#   * "digit test as the C spells it": is_ascii_digit and the inclusive
#     range 48..=57 (the C's '0' through '9') are the same test of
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

# kind|name|perl -0 substitution.  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q\/\/ Preserve libc\E/\/\/ Keep libc/'
	# StringToFilter
	'EQUIVALENT|digit test as the C spells it|s/\Q!bytes.next().is_some_and(u8::is_ascii_digit)\E/!bytes.next().is_some_and(|&c| (48..=57).contains(&c))/'
	'KILL|any first byte read|s/\Q!bytes.next().is_some_and(u8::is_ascii_digit)\E/bytes.next().is_none()/'
	'KILL|complaint reworded|s/c"Bad filter address: %s\\n"/c"Bad filter address %s\\n"/'
	'KILL|complaint prints the whole address|s/\Qaddress: %s\n".as_ptr(), bad)\E/address: %s\\n".as_ptr(), Cmd_Argv(1))/'
	'KILL|group saturates at 255|s/\Qb[i] = atoi(s) as u8;\E/b[i] = atoi(s).clamp(0, 255) as u8;/'
	'KILL|group keeps 7 bits|s/\Qb[i] = atoi(s) as u8;\E/b[i] = (atoi(s) & 0x7f) as u8;/'
	'KILL|group capped at 127 digits|s/\Qb[i] = atoi(s) as u8;\E/let mut t = [0; 128]; for (to, from) in t.iter_mut().take(127).zip(s.to_bytes()) { *to = *from; } b[i] = atoi(CStr::from_bytes_until_nul(&t).unwrap()) as u8;/'
	'KILL|digits read past a letter|s/\Qbytes.position(|c| !c.is_ascii_digit())\E/bytes.position(|c| !c.is_ascii_alphanumeric())/'
	'KILL|every byte masked|s/\Qif b[i] != 0 {\E/if true {/'
	'KILL|mask byte 254|s/            m\[i\] = 255;/            m[i] = 254;/'
	'KILL|the end does not stop it|s/\Qelse { break };\E\n\Q            s = &s[n + 2..];\E/else { if i < 3 { return Err(&s[s.to_bytes().len()..]) } break };\n            s = &s[n + 2..];/'
	'KILL|separator not skipped|s/\Qs = &s[n + 2..];\E/s = &s[n + 1..];/'
	'KILL|three groups|s/\Qfor i in 0..4 {\E/for i in 0..3 {/'
	'KILL|mask and compare swapped|s/\Qmask: c_uint::from_ne_bytes(m), compare: c_uint::from_ne_bytes(b)\E/mask: c_uint::from_ne_bytes(b), compare: c_uint::from_ne_bytes(m)/'
	'KILL|compare big-endian|s/\Qcompare: c_uint::from_ne_bytes(b)\E/compare: c_uint::from_be_bytes(b)/'
	'KILL|refused address clears the mask|s/\Q            None\E\n\Q        }\E\n\Q    }\E\n\Q}\E/            Some(IpFilter { mask: 0, compare: FREE })\n        }\n    }\n}/'
	# addip
	'KILL|free slots never reused|s/\Qe.compare == FREE\E/false/'
	'KILL|a zero compare is free|s/\Qe.compare == FREE\E/e.compare == 0/'
	'KILL|full at 1023|s/\Qif count == MAX_IPFILTERS {\E/if count == MAX_IPFILTERS - 1 {/'
	'KILL|full list silent|s/\Qunsafe { CON_Printf(print_normal(), c"IP filter list is full\n".as_ptr()) };\E//'
	'KILL|count not raised|s/\Qunsafe { *n += 1 };\E//'
	'KILL|refused address not freed|s/\QNone => unsafe { (*slot).compare = FREE }\E/None => ()/'
	'KILL|refused address zeroes the slot|s/\QNone => unsafe { (*slot).compare = FREE }\E/None => unsafe { (*slot).compare = FREE; (*slot).mask = 0 }/'
	# removeip
	'KILL|refused address searched|s/\Qlet Some(flt) = (unsafe { string_to_filter() }) else { return };\E/let flt = unsafe { string_to_filter() }.unwrap_or(IpFilter { mask: 0, compare: 0 });/'
	'KILL|mask not compared|s/if e.mask == flt.mask && e.compare == flt.compare \{/if e.compare == flt.compare {/'
	'KILL|compare not compared|s/if e.mask == flt.mask && e.compare == flt.compare \{/if e.mask == flt.mask {/'
	'KILL|nothing moved down|s/\Qlist.copy_within(i + 1.., i);\E//'
	'KILL|count not lowered|s/            \*n -= 1;\n//'
	'KILL|removal silent|s/            CON_Printf\(print_normal\(\), c"Removed.\\n".as_ptr\(\)\);\n//'
	'KILL|not-found without the address|s/c"Didn.t find %s.\\n".as_ptr\(\), Cmd_Argv\(1\)\);/c"Didn'"'"'t find %s.\\n".as_ptr(), c"".as_ptr());/'
	# listip
	'KILL|list header dropped|s/\Q    unsafe { CON_Printf(print_normal(), c"Filter list:\n".as_ptr()) };\E\n\Q\E//'
	'KILL|list one short|s/\Q    while i < unsafe { NUMIPFILTERS } {\E\n\Q\E/    while i < unsafe { NUMIPFILTERS } - 1 {\n/'
	'KILL|list bytes reversed|s/\Q            let b = (*list.add(i as usize)).compare.to_ne_bytes();\E\n\Q\E/            let b = (*list.add(i as usize)).compare.to_be_bytes();\n/'
	'KILL|list width 2|s/c"%3i.%3i.%3i.%3i\\n"/c"%2i.%2i.%2i.%2i\\n"/'
	# writeip
	'KILL|wrong directory|s/FS_MakePath\(f\(\).fs_userdir,/FS_MakePath(f().fs_userdir + 1,/'
	'KILL|text mode|s/Sys_fopen\(name, c"wb".as_ptr\(\)\)/Sys_fopen(name, c"w".as_ptr())/'
	'KILL|open failure silent|s/\Q        unsafe { CON_Printf(print_normal(), c"Couldn'"'"'t open %s\n".as_ptr(), name) };\E\n\Q\E//'
	'KILL|masks written|s/\Q            let b = (*list.add(i as usize)).compare.to_ne_bytes();\E\n\Q            fprintf(\E\n\Q\E/            let b = (*list.add(i as usize)).mask.to_ne_bytes();\n            fprintf(\n/'
	'KILL|file left open|s/\Q    unsafe { fclose(fp) };\E\n\Q\E//'
	'KILL|writing announced after the open|s/\Q        CON_Printf(print_normal(), c"Writing %s.\n".as_ptr(), name);\E\n\Q\E\n\Q        let fp = Sys_fopen(name, c"wb".as_ptr());\E\n\Q\E/        let fp = Sys_fopen(name, c"wb".as_ptr());\n        CON_Printf(print_normal(), c"Writing %s.\\n".as_ptr(), name);\n/'
	# SV_SendBan
	'KILL|wrong print byte|s/f\(\).a2c_print as u8,/f().a2c_print as u8 + 1,/'
	'KILL|terminator not sent|s/NET_SendPacket\(15, /NET_SendPacket(14, /'
	'KILL|ban text changed|s/b.b., b.a., b.n., b.n., b.e., b.d.,/b'"'"'b'"'"', b'"'"'a'"'"', b'"'"'n'"'"', b'"'"'n'"'"', b'"'"'e'"'"', b'"'"'D'"'"',/'
	# SV_FilterPacket
	'EQUIVALENT|filters scanned last to first|s/\Qfor e in list {\E/for e in list.iter().rev() {/'
	'KILL|mask not applied|s/if \(input & e.mask\) == e.compare \{/if input == e.compare {/'
	'KILL|free slots skipped|s/if \(input & e.mask\) == e.compare \{/if e.compare != FREE \&\& (input \& e.mask) == e.compare {/'
	'KILL|address big-endian|s/let input = c_uint::from_ne_bytes\(/let input = c_uint::from_be_bytes(/'
	'KILL|filterban as 0 or 1|s/            return ban;/            return (ban != 0) as c_int;/'
	'KILL|no match returns filterban|s/    \(ban == 0\) as c_int\n/    ban\n/'
	'KILL|one past the count|s/\Qlist, NUMIPFILTERS as usize)\E/list, (NUMIPFILTERS as usize + 1).min(MAX_IPFILTERS))/'
)

printf '%s\n' "${mutants[@]}" | bash "$here/../packets/tests/mutate.sh" h2 "$@"

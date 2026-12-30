#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the HW scoreboard/userinfo replay can fail (#469 slice H1).
# Each requested sv_main_hw.rs or c_cast.rs mutant is compiled in a private
# engine crate. Only a MISMATCH is a kill; controls and equivalent edits
# must survive. HARNESS_CASES chooses a prefix (default 50000, rounded up
# to the next recorded boundary). Run in nix develop .#rust-harness.
#
#   bash engine/rust/sv_main_hw/tests/h1_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h1_mutants.sh 12 30      # mutants 12 and 30
#
# EQUIVALENT, with proofs:
#   * "cvt_c_f64 lower bound strict": `x <= -2147483649.0' and
#     `x < -2147483648.0' differ only for doubles in (-2147483649,
#     -2147483648), which truncate to -2147483648, INT_MIN, either way.
#   * "leading spaces also stop at NUL": the trim loop reads a CStr value
#     without its terminator, so explicitly stopping on NUL does not
#     change any leading-space decision.
#   * "strip guards dropped": the "(n)"/"(nn)" test reads name[1..3] only
#     while the name goes on (#679).  In the Rust that buffer starts zeroed
#     and the only string shorter than 3 it can hold is the first, the
#     userinfo's name, copied into those zeros: past its end every byte is
#     0, never `)', so the unguarded reads decide the same.  Every later
#     content is a rename "(k)...", whose bytes 1 and 2 are a digit and a
#     digit or `)'.  The C fixture's buffer is not zeroed, so it keeps the
#     guards.
#
# Not listed: dropping SV_FullClientUpdate's SV_PROGS_HAVE_SIEGE test.  The
# siege block then reads *sv_globals.defLosses through the NULL that test
# exists to catch and the harness dies of SIGSEGV, a failure but not a
# MISMATCH.  "siege in every mode" drops the other half of the test and is
# killed.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# kind|name|perl substitution. CAST: selects c_cast.rs. KILL must mismatch,
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/send server time upon connection/send the server time upon connection/'
	# the conversions
	'CAST:KILL|cvt_c saturates|s~\Qif f.is_nan() || f >= 2147483648.0 || f < -2147483648.0 {\E~if false {~'
	'CAST:KILL|cvt_c_f64 saturates|s~\Qif d.is_nan() || d >= 2147483648.0 || d <= -2147483649.0 {\E~if false {~'
	'CAST:EQUIVALENT|cvt_c_f64 lower bound strict|s~\Qd <= -2147483649.0\E~d < -2147483648.0~'
	# SV_CalcPing
	'KILL|a zero ping counts|s/if t > 0.0 \{/if t >= 0.0 {/'
	'KILL|NaN pings count|s/if t > 0.0 \{/if !(t <= 0.0) {/'
	'KILL|one frame short|s/\Q0..h.update_backup\E/0..h.update_backup - 1/'
	'KILL|frames at the wrong stride|s/\Qi as usize * h.frame_size\E/i as usize * (h.frame_size + 4)/'
	'KILL|no ping is 999|s/return 9999;/return 999;/'
	'KILL|mean in double|s/\Qping \/= count as f32;\E\n\Q        cvt_c(ping * 1000.0)\E/cvt_c((ping as f64 \/ count as f64 * 1000.0) as f32)/'
	'KILL|seconds not milliseconds|s/cvt_c\(ping \* 1000.0\)/cvt_c(ping * 100.0)/'
	'KILL|rounded not truncated|s/cvt_c\(ping \* 1000.0\)/cvt_c((ping * 1000.0 + 0.5))/'
	# SV_FullClientUpdate
	'KILL|slot off by one|s/\/ h.client_size as isize\) as c_int;/\/ h.client_size as isize) as c_int + 1;/'
	'KILL|dminfo byte dropped|s/    MSG_WriteByte\(buf, h.msg_updatedminfo\);\n//'
	'KILL|frags as a byte|s/MSG_WriteShort\(buf, int_at\(client, h.client_old_frags\)\);/MSG_WriteByte(buf, int_at(client, h.client_old_frags));/'
	'KILL|class shifted by 4|s/wrapping_shl\(5\)/wrapping_shl(4)/'
	'KILL|level masked to 15|s/\Q(cvt_c(level) & 31)\E/(cvt_c(level) & 15)/'
	'KILL|siege in every mode|s/\QSvMainHw_DmMode() == h.dm_siege && SvMainHw_ProgsHaveSiege() != 0\E/SvMainHw_ProgsHaveSiege() != 0/'
	'KILL|limit floored|s/MSG_WriteByte\(buf, cvt_c_f64\(ceil\(SvMainHw_Timelimit\(\) as f64\)\)\);/MSG_WriteByte(buf, cvt_c_f64(SvMainHw_Timelimit() as f64));/'
	'KILL|limits swapped|s/ceil\(SvMainHw_Timelimit\(\) as f64\)\)\);\n            MSG_WriteByte\(buf, cvt_c_f64\(ceil\(SvMainHw_Fraglimit\(\)/ceil(SvMainHw_Fraglimit() as f64)));\n            MSG_WriteByte(buf, cvt_c_f64(ceil(SvMainHw_Timelimit()/'
	'KILL|siege team slot dropped|s/            MSG_WriteByte\(buf, h.msg_updatesiegeteam\);\n            MSG_WriteByte\(buf, i\);\n/            MSG_WriteByte(buf, h.msg_updatesiegeteam);\n/'
	'KILL|losses swapped|s/cvt_c\(SvMainHw_DefLosses\(\)\)\);\n            MSG_WriteByte\(buf, cvt_c\(SvMainHw_AttLosses\(\)\)\);/cvt_c(SvMainHw_AttLosses()));\n            MSG_WriteByte(buf, cvt_c(SvMainHw_DefLosses()));/'
	'KILL|losses saturate|s/MSG_WriteByte\(buf, cvt_c\(SvMainHw_DefLosses\(\)\)\);/MSG_WriteByte(buf, SvMainHw_DefLosses() as c_int);/'
	'KILL|server time dropped|s/            MSG_WriteByte\(buf, h.msg_time\);\n            MSG_WriteFloat\(buf, SvMainHw_SvTime\(\) as f32\);\n//'
	'KILL|realtime for sv.time|s/MSG_WriteFloat\(buf, SvMainHw_SvTime\(\) as f32\);/MSG_WriteFloat(buf, SvMainHw_Realtime() as f32);/'
	'KILL|ping as a long|s/MSG_WriteShort\(buf, SV_CalcPing\(client\)\);/MSG_WriteLong(buf, SV_CalcPing(client));/'
	'KILL|connected time in float|s/\(SvMainHw_Realtime\(\) - \*client.add\(h.client_connection_started\).cast::<f64>\(\)\) as f32/SvMainHw_Realtime() as f32 - *client.add(h.client_connection_started).cast::<f64>() as f32/'
	'KILL|connected time reversed|s/\(SvMainHw_Realtime\(\) - \*client.add\(h.client_connection_started\).cast::<f64>\(\)\)/(*client.add(h.client_connection_started).cast::<f64>() - SvMainHw_Realtime())/'
	'KILL|passwords sent|s/    Info_RemovePrefixedKeys\(info.as_mut_ptr\(\), b.\_. as c_char\);\n//'
	'KILL|star keys stripped|s/Info_RemovePrefixedKeys\(info.as_mut_ptr\(\), b.\_. as c_char\);/Info_RemovePrefixedKeys(info.as_mut_ptr(), b'"'"'*'"'"' as c_char);/'
	'KILL|userinfo copy short|s/let room = \(h.max_info_string as usize\).min\(INFO_BUF\) - 1;/let room = 64;/'
	'KILL|userid as a short|s/MSG_WriteLong\(buf, int_at\(client, h.client_userid\)\);/MSG_WriteShort(buf, int_at(client, h.client_userid));/'
	# SV_ExtractFromUserinfo: the name
	'EQUIVALENT|leading spaces also stop at NUL|s/\Qlen == 0 && r == b'"'"' '"'"'\E/len == 0 && r != 0 && r == b'"'"' '"'"'/'
	'KILL|leading spaces kept|s/\Qif len == 0 && r == b'"'"' '"'"' {\E/if false {/'
	'KILL|a name of spaces emptied|s/\Qif len == 0 && spaces {\E/if false {/'
	'KILL|trailing spaces kept|s/\Qif r != b'"'"' '"'"' {\E/if true {/'
	'KILL|trailing trim to empty|s/\Qend = 1;\E/end = 0;/'
	'KILL|name buffer 32|s/\Qvalue.iter().take(NEWNAME - 1)\E/value.iter().take(31)/'
	'KILL|trimmed name never stored|s/\Q        if strcmp(val, nn) != 0 {\E\n\Q            Info_SetValueForKey(userinfo, c"name".as_ptr(), nn, maxsize);\E\n\Q            val = Info_ValueForKey(userinfo, c"name".as_ptr());\E\n\Q        }\E\n\Q\E//'
	'KILL|trimmed name stored always|s/\Qif strcmp(val, nn) != 0 {\E/{/'
	'KILL|value not refetched|s/\Q            val = Info_ValueForKey(userinfo, c"name".as_ptr());\E\n\Q\E//'
	'KILL|console case-sensitive|s/q_strcasecmp\(val, c"console".as_ptr\(\)\) == 0/strcmp(val, c"console".as_ptr()) == 0/'
	'KILL|empty name kept|s/if \*val == 0 \|\| q_strcasecmp/if q_strcasecmp/'
	# the duplicate check
	'KILL|free and zombie slots count|s/\Qif (state == h.cs_spawned || state == h.cs_connected)\E\n\Q                    && client != cl\E/if client != cl/'
	'KILL|connecting clients ignored (#688)|s/ \|\| state == h.cs_connected\)/)/'
	'KILL|its own name is a duplicate|s/\Q                    && client != cl\E\n\Q\E//'
	'KILL|duplicates by case|s/&& q_strcasecmp\(client.add\(h.client_name\).cast::<c_char>\(\), nm\) == 0/\&\& strcmp(client.add(h.client_name).cast::<c_char>(), nm) == 0/'
	'KILL|first client never checked|s/\Q        let mut i: c_int = 0;\E\n\Q        let mut client = clients;\E\n\Q\E/        let mut i: c_int = 1;\n        let mut client = clients.wrapping_add(h.client_size);\n/'
	'KILL|one rename only|s/\Q            q_strlcpy(name.as_mut_ptr(), nn, name_size);\E\n\Q\E/            q_strlcpy(name.as_mut_ptr(), nn, name_size);\n            break;\n/'
	# #679: the loop retried the userinfo's name, which a refused rename leaves a duplicate
	'KILL|retry the userinfo name (#679)|s/\Qq_strlcpy(name.as_mut_ptr(), nn, name_size);\E/q_strlcpy(name.as_mut_ptr(), Info_ValueForKey(userinfo, c"name".as_ptr()), name_size);/'
	'KILL|compared untruncated (#679)|s/\Qout.iter_mut().take(name_size - 1)\E/out.iter_mut().take(NEWNAME - 1)/'
	'KILL|quotes kept (#679)|s/\Qif r != b'"'"'"'"'"' && (highchars\E/if true && (highchars/'
	'KILL|a byte that filters to a quote kept without sv_highchars (#687)|s/\Q && (highchars != 0 || (r & 127) != b'"'"'"'"'"')\E//'
	'KILL|quotes kept in the compared name (#679)|s/if c != b.". as c_int && c > 13 \{/if c > 13 {/'
	'KILL|control bytes kept in the compared name (#679)|s/if c != b.". as c_int && c > 13 \{/if c != b'"'"'"'"'"' as c_int {/'
	'KILL|high bit kept without sv_highchars (#679)|s/                c &= 127;\n//'
	'KILL|the name byte read signed, high bytes dropped (#679)|s/\Qlet mut c = r as c_int;\E/let mut c = r as c_char as c_int;/'
	'KILL|(n) not stripped|s/\Qreturn 3;\E/return 0;/'
	'KILL|(nn) not stripped|s/\Qreturn 4;\E/return 0;/'
	'KILL|(n) strip reads nm[1]|s/\Qnm[2] == b'"'"')'"'"'\E/nm[1] == b'"'"')'"'"'/'
	'KILL|strip only past 3 bytes|s/\Q&& nm[1] != 0 {\E/&& !nm[..4].contains(&0) {/'
	'EQUIVALENT|strip guards dropped|s/\Q && nm[1] != 0 {\E/ {/; s/\Qnm[2] != 0 && nm[3]\E/nm[3]/'
	'KILL|dupc from 0|s/let mut dupc: c_int = 1;/let mut dupc: c_int = 0;/'
	'KILL|dupc never counts|s/\Q            dupc += 1;\E\n\Q\E//'
	'KILL|rename into 64 bytes|s/\Qq_snprintf(nn, name_size,\E/q_snprintf(nn, 64,/'
	'KILL|name stored at 31|s/\Qname.as_ptr(), h.name_size);\E/name.as_ptr(), h.name_size - 1);/'
	# rate, playerclass, msg
	'KILL|rate floor 400|s/\Qif i < 500 {\E\n\Q            i = 500;\E/if i < 400 {\n            i = 400;/'
	'KILL|rate ceiling open|s/\Q        if i > 10000 {\E\n\Q            i = 10000;\E\n\Q        }\E\n\Q\E//'
	'KILL|rate in float|s/\Q1.0 \/ i as f64\E/(1.0f32 \/ i as f32) as f64/'
	'KILL|empty rate read|s/\Q        val = Info_ValueForKey(userinfo, c"rate".as_ptr());\E\n\Q        if *val != 0 {\E\n\Q\E/        val = Info_ValueForKey(userinfo, c"rate".as_ptr());\n        {\n/'
	'KILL|class 5 is paladin|s/\Qi > h.class_demon && !siege\E/i >= h.class_demon && !siege/; s/\Qrequested > h.class_demon\E/requested >= h.class_demon/'
	'KILL|high classes in any mode|s/\Qi > h.class_demon && !siege\E/false/'
	'KILL|high classes become 0|s/            i = h.class_paladin;/            i = 0;/'
	'KILL|class 6 out of range|s/i > h.max_player_class \|\|/i >= h.max_player_class ||/'
	'KILL|demon without portals|s/\Q || (portals == 0 && i == h.class_demon)\E//'
	'KILL|next class not on the edict|s/        \*v_float\(ent, h.v_next_playerclass\) = next;\n//'
	'KILL|next class not on the client|s/        \*cl.add\(h.client_next_playerclass\).cast::<c_int>\(\) = cvt_c\(next\);\n//'
	'KILL|alive at 0|s/if \*v_float\(ent, h.v_health\) > 0.0 \{/if *v_float(ent, h.v_health) >= 0.0 {/'
	'KILL|NaN health alive|s/if \*v_float\(ent, h.v_health\) > 0.0 \{/if !(*v_float(ent, h.v_health) <= 0.0) {/'
	'KILL|rewrite with the next class|s/sprintf\(nn, c"%d".as_ptr\(\), int_at\(cl, h.client_playerclass\)\);/sprintf(nn, c"%d".as_ptr(), i);/'
	'KILL|msg ignored|s/\Q            *cl.add(h.client_messagelevel).cast::<c_int>() = atoi(val);\E\n\Q\E//'
	'KILL|msg key never looked up|s/\Q        val = Info_ValueForKey(userinfo, c"msg".as_ptr());\E\n\Q        if *val != 0 {\E\n\Q\E/        if *val != 0 {\n/'
)

printf '%s\n' "${mutants[@]}" | bash "$here/../packets/tests/mutate.sh" h1 "$@"

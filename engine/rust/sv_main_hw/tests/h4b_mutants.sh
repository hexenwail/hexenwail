#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_hw slice H4b differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_main_hw.rs in turn, rebuilds the
# archive with sv_main_hw, runs run_h4b_harness.sh without the coverage pass,
# and requires a MISMATCH -- a difference between the Rust and the C -- for
# every mutant except the ones marked EQUIVALENT, whose proofs are below, and
# the CONTROL, which only edits a comment and must survive.  The file is
# restored on exit.
#
#   bash engine/rust/sv_main_hw/tests/h4b_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/h4b_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_hw.rs's slice H4b or the harness changes.  HARNESS_CASES sets
# the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.
#
# EQUIVALENT, with proofs:
#   * "floodprot not reset" and "spectator stored after the userinfo": the
#     C's whensaid, whensaidhead and lockedtill writes store 0 over the 0
#     the copy of the zeroed temp put there, and nothing between the copy
#     and them writes those fields (Netchan_Setup writes the netchan, SZ_Init
#     the datagram, ED_ClearEdict the edict, SV_ExtractFromUserinfo the name,
#     userinfo, rate and classes); and nothing between the spectator store
#     and SV_ExtractFromUserinfo reads the spectator flag (EDICT_NUM and
#     ED_ClearEdict take an edict, SV_ExtractFromUserinfo compares the names
#     of spawned clients other than this one).  The engine's callees are no
#     different there.
#
# Killed only through the progs stand-in (PR_ExecuteProgram's stub changing
# what the C reads after the call): "parms read before the progs", "the
# announcement from the local flag", "counted before the drop".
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

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH),
# EQUIVALENT (must survive; proof above) or CONTROL (must survive).  \Q...\E
# quotes the Rust; \\n in a pattern is the Rust's backslash and n.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q\/\/ so every client gets a unique id\E/\/\/ unique ids/'
	# the spectator password
	'KILL|a spectator value of "0" is one|s/\Qif *s != 0 && strcmp(s, c"0".as_ptr()) != 0 {\E/if *s != 0 {/'
	'KILL|an empty spectator value is one|s/\Qif *s != 0 && strcmp(s, c"0".as_ptr()) != 0 {\E/if strcmp(s, c"0".as_ptr()) != 0 {/'
	'KILL|the spectator "none" by strcmp|s/\Q&& q_strcasecmp((*spw).string, c"none".as_ptr()) != 0\E/\&\& strcmp((*spw).string, c"none".as_ptr()) != 0/'
	'KILL|an empty spectator password checked|s/\Qif *(*spw).string != 0\E\n/if true\n/'
	'KILL|the spectator password in any case|s/\Q&& strcmp((*spw).string, s) != 0\E/\&\& q_strcasecmp((*spw).string, s) != 0/'
	'KILL|the spectator refusal sent from a copy|s/\QNetchan_OutOfBandPrint(net_from(), c"%c\E/Netchan_OutOfBandPrint(\&core::ptr::read(net_from()), c"%c/'
	'KILL|the spectator refusal not printed|s/\Q            CON_Printf(print_normal(), c"%s:spectator password failed\E[^\n]*\n//'
	'KILL|the spectator refusal goes on|s/(requires a spectator password[^\n]*\n)\s*return Ok\(\(\)\);\n/$1/'
	'KILL|*spectator not set|s/\Q        Info_SetValueForStarKey(ui, c"*spectator".as_ptr(), c"1".as_ptr(), h.max_info_string as usize);\E\n//'
	'KILL|*spectator set at 1024|s/\Qc"1".as_ptr(), h.max_info_string as usize);\E/c"1".as_ptr(), CONNECT_USERINFO);/'
	'KILL|the spectator key kept|s/\Q        Info_RemoveKey(ui, c"spectator".as_ptr()); \/\/ remove passwd\E\n//'
	'KILL|the spectator key removed first|s/(        Info_SetValueForStarKey[^\n]*\n)(        spectator = 1;\n)(        Info_RemoveKey[^\n]*\n)/$3$2$1/'
	'KILL|the spectator flag 2|s/\Q        spectator = 1;\E/        spectator = 2;/'
	# the game password
	'KILL|the password "none" by strcmp|s/\Qq_strcasecmp((*pw).string, c"none".as_ptr()) != 0 && strcmp((*pw).string, s)\E/strcmp((*pw).string, c"none".as_ptr()) != 0 \&\& strcmp((*pw).string, s)/'
	'KILL|the password in any case|s/\Q&& strcmp((*pw).string, s) != 0 {\E/\&\& q_strcasecmp((*pw).string, s) != 0 {/'
	'KILL|the password from the spectator key|s/\Qlet s = Info_ValueForKey(ui, c"password".as_ptr());\E/let s = Info_ValueForKey(ui, c"spectator".as_ptr());/'
	'KILL|the password refusal goes on|s/(server requires a password[^\n]*\n)\s*return Ok\(\(\)\);\n/$1/'
	'KILL|the password key kept|s/\Q        Info_RemoveKey(ui, c"password".as_ptr()); \/\/ remove passwd\E\n//'
	# the id, the qport and the userinfo copy
	'KILL|the id not counted|s/\Q*userid = (*userid).wrapping_add(1);\E/*userid = *userid;/'
	'KILL|the id before the count|s/\Q*temp.add(h.client_userid).cast::<c_int>() = *userid;\E/*temp.add(h.client_userid).cast::<c_int>() = (*userid).wrapping_sub(1);/'
	# the temp's guard, killed by the harness's directed check before the cases
	'KILL|the temp unguarded|s/\Q    if client_size > CLIENT_TEMP {\E\n.*?\n    }\n//s'
	'KILL|the temp guard a byte short|s/\Qif client_size > CLIENT_TEMP {\E/if client_size >= CLIENT_TEMP {/'
	'KILL|temp not cleared|s/\Q    core::ptr::write_bytes(temp, 0, h.client_size);\E\n//'
	'KILL|temp cleared up to the userinfo only|s/\Qcore::ptr::write_bytes(temp, 0, h.client_size);\E/core::ptr::write_bytes(temp, 0, h.client_userinfo);/'
	'KILL|portals from the userinfo token|s/\Q*temp.add(h.client_portals).cast::<c_int>() = atoi(Cmd_Argv(1));\E/*temp.add(h.client_portals).cast::<c_int>() = atoi(Cmd_Argv(2));/'
	'KILL|the filter keeps DEL|s/\Qif *q > 31 && *q <= 127 {\E/if *q > 31 \&\& *q < 127 {/'
	'KILL|the filter keeps 31|s/\Qif *q > 31 && *q <= 127 {\E/if *q >= 31 \&\& *q <= 127 {/'
	'KILL|the filter keeps high bytes|s/\Qif *q > 31 && *q <= 127 {\E/if *q > 31 {/'
	'KILL|the filter a byte longer|s/\Qh.client_userinfo + h.userinfo_size - 1);\E/h.client_userinfo + h.userinfo_size);/'
	'KILL|the filter with sv_highchars on|s/\Qif SvMainHw_HighChars() == 0 {\E/if SvMainHw_HighChars() != 0 {/'
	'KILL|the copy a byte short|s/\Qui, h.userinfo_size);\E/ui, h.userinfo_size - 1);/'
	# the reconnect
	'KILL|free slots compared|s/\Qif int_at(cl, h.client_state) != h.cs_free\E\n(\s*)&& NET_CompareAdr/if true\n$1\&\& NET_CompareAdr/'
	'KILL|every match dropped|s/(            drop_client\(cl\)\?;\n)\s*break;\n/$1/'
	'KILL|net_from compared, not the copy|s/\QNET_CompareAdr(&adr,\E/NET_CompareAdr(net_from(),/'
	'KILL|the reconnect named from net_from|s/(reconnect[^\n]*)NET_AdrToString\(&adr\)/$1NET_AdrToString(net_from())/'
	'KILL|the reconnect not dropped|s/(reconnect[^\n]*\n)\s*drop_client\(cl\)\?;\n/$1/'
	# the count
	'KILL|counted before the drop|s/(    \/\/ if there is already a slot for this ip, drop it\n)/    let early = { let mut n = 0; let mut i = 0; while i < h.max_clients { let cl = SvMainHw_Clients().add(i as usize * h.client_size); if int_at(cl, h.client_state) != h.cs_free \&\& int_at(cl, h.client_spectator) == 0 { n += 1; } i += 1; } n };\n$1/; s/\Q        || (spectator == 0 && nclients >= (*maxclients).integer)\E/        || (spectator == 0 \&\& early >= (*maxclients).integer)/'
	'KILL|spectators counted as clients|s/\Q                spectators += 1;\E/                nclients += 1;/'
	'KILL|free slots counted|s/\Qif int_at(cl, h.client_state) != h.cs_free {\E/if true {/'
	'KILL|spectator 1 alone a spectator|s/\Qif int_at(cl, h.client_spectator) != 0 {\E/if int_at(cl, h.client_spectator) == 1 {/'
	# the limits
	'KILL|maxclients clamped at 32|s/\Qif (*maxclients).integer > h.max_clients {\E/if (*maxclients).integer >= h.max_clients {/'
	'KILL|maxclients not clamped|s/\Q        Cvar_SetValueQuick(maxclients, h.max_clients as f32);\E\n//'
	'KILL|maxspectators clamped at 32|s/\Qif (*maxspectators).integer > h.max_clients {\E/if (*maxspectators).integer >= h.max_clients {/'
	'KILL|maxspectators not clamped|s/\Q        Cvar_SetValueQuick(maxspectators, h.max_clients as f32);\E\n//'
	'KILL|the clamp bug fixed|s/\Qh.max_clients.wrapping_sub((*maxspectators).integer).wrapping_add((*maxclients).integer) as f32\E/h.max_clients.wrapping_sub((*maxclients).integer) as f32/'
	'KILL|the sum clamped at 32|s/\Q.wrapping_add((*maxclients).integer) > h.max_clients {\E/.wrapping_add((*maxclients).integer) >= h.max_clients {/'
	'KILL|the full test on the limits as first read|s/(    let maxspectators = SvMainHw_MaxSpectators\(\);\n)/$1    let (mc0, ms0) = ((*maxclients).integer, (*maxspectators).integer);\n/; s/\Q(spectator != 0 && spectators >= (*maxspectators).integer)\E/(spectator != 0 \&\& spectators >= ms0.min(h.max_clients))/; s/\Q(spectator == 0 && nclients >= (*maxclients).integer)\E/(spectator == 0 \&\& nclients >= mc0.min(h.max_clients))/'
	'KILL|spectators full past the limit|s/\Qspectators >= (*maxspectators).integer\E/spectators > (*maxspectators).integer/'
	'KILL|players full past the limit|s/\Qnclients >= (*maxclients).integer\E/nclients > (*maxclients).integer/'
	'KILL|spectators against maxclients|s/\Qspectators >= (*maxspectators).integer\E/spectators >= (*maxclients).integer/'
	'KILL|the full refusal sent to net_from|s/\QNetchan_OutOfBandPrint(&adr, c"%c\E(\\nserver is full)/Netchan_OutOfBandPrint(net_from(), c"%c$1/'
	'KILL|the full refusal goes on|s/(server is full[^\n]*\n)\s*return Ok\(\(\)\);\n/$1/'
	# the slot
	'KILL|the last free slot|s/(            newcl = cl;\n)\s*break;\n/$1/'
	'KILL|the miscount not printed|s/\Q        CON_Printf(print_normal(), c"WARNING: miscounted available clients\E[^\n]*\n//'
	'KILL|the copy a word short|s/\Qcopy_nonoverlapping(temp.cast_const(), newcl, h.client_size);\E/copy_nonoverlapping(temp.cast_const(), newcl, h.client_size - 8);/'
	# the protocol
	'KILL|"c" tested before "A"|s/strstr\(s, c"A"\.as_ptr\(\)\)\.is_null\(\) \{\n(\s*)h\.protocol_version_hexenwail_1\n(\s*)\} else if !strstr\(s, c"c"\.as_ptr\(\)\)\.is_null\(\) \{\n(\s*)h\.protocol_version_ext/strstr(s, c"c".as_ptr()).is_null() {\n$1h.protocol_version_ext\n$2} else if !strstr(s, c"A".as_ptr()).is_null() {\n$3h.protocol_version_hexenwail_1/'
	'KILL|"a" for "A"|s/\Qstrstr(s, c"A".as_ptr())\E/strstr(s, c"a".as_ptr())/'
	'KILL|sv_protocol ignored|s/\Qif protocol != 0 {\E/if false {/'
	'KILL|*cap from the stored userinfo|s/\QInfo_ValueForKey(ui, c"*cap".as_ptr())\E/Info_ValueForKey(newcl.add(h.client_userinfo).cast::<c_char>(), c"*cap".as_ptr())/'
	# the new connection
	'KILL|the connection sent to net_from|s/\QNetchan_OutOfBandPrint(&adr, c"%c".as_ptr(), h.s2c_connection);\E/Netchan_OutOfBandPrint(net_from(), c"%c".as_ptr(), h.s2c_connection);/'
	'KILL|the edict one off|s/\Q\/ h.client_size) as c_int + 1;\E/\/ h.client_size) as c_int;/'
	'KILL|the channel from net_from|s/\QNetchan_Setup(newcl.add(h.client_netchan), &adr);\E/Netchan_Setup(newcl.add(h.client_netchan), net_from());/'
	'KILL|the client spawned|s/\Q*newcl.add(h.client_state).cast::<c_int>() = h.cs_connected;\E/*newcl.add(h.client_state).cast::<c_int>() = h.cs_spawned;/'
	'KILL|the datagram cannot overflow|s/\Q(*datagram).allowoverflow = 1;\E/(*datagram).allowoverflow = 0;/'
	'KILL|the datagram a byte short|s/\Qh.datagram_buf_size as c_int);\E/h.datagram_buf_size as c_int - 1);/'
	'KILL|the spectator flag not stored|s/\Q    *newcl.add(h.client_spectator).cast::<c_int>() = spectator;\E\n//'
	'EQUIVALENT|spectator stored after the userinfo|s/\Q    *newcl.add(h.client_spectator).cast::<c_int>() = spectator;\E\n//; s/(    SV_ExtractFromUserinfo\(newcl\);\n)/$1    *newcl.add(h.client_spectator).cast::<c_int>() = spectator;\n/'
	'KILL|the edict not cleared|s/\Q    ED_ClearEdict(ent);\E\n//'
	'KILL|the userinfo not parsed|s/\Q    SV_ExtractFromUserinfo(newcl);\E\n//'
	'EQUIVALENT|floodprot not reset|s/\Q    while i < h.whensaid_count {\E/    while i < 0 {/; s/\Q    *newcl.add(h.client_whensaidhead).cast::<c_int>() = 0;\E\n//; s/\Q    *newcl.add(h.client_lockedtill).cast::<f64>() = 0.0;\E\n//'
	# the spawn parms
	'KILL|ClientDisconnect for SetNewParms|s/\Qexecute(SvMainHw_SetNewParms(),\E/execute(SvMainHw_ClientDisconnect(),/'
	'KILL|parms read before the progs|s/(    execute\(SvMainHw_SetNewParms[^\n]*\n)((?:\s*\/\/[^\n]*\n)*)(    let parm = SvMainHw_Parms\(\);\n)/$3$1$2/'
	'KILL|a parm short|s/\Qwhile i < h.num_spawn_parms {\E/while i < h.num_spawn_parms - 1 {/'
	'KILL|the parms shifted|s/\Q*spawn_parms.add(i as usize) = *parm.add(i as usize);\E/*spawn_parms.add(i as usize) = *parm.add(i as usize + 1);/'
	# the announcement
	'KILL|the announcement from the local flag|s/\Qif int_at(newcl, h.client_spectator) != 0 {\E/if spectator != 0 {/'
	'KILL|a player announced to all|s/\QCON_Printf(h.print_devel as c_uint, c"Client %s connected\E/CON_Printf(print_normal(), c"Client %s connected/'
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
		bash "$here/run_h4b_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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

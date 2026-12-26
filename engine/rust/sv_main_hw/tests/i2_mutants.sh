#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_main_hw slice I2 differential harness can fail (#469).
# Applies each mutant to engine/rust/src/sv_main_hw.rs in turn, rebuilds the
# archive with sv_main_hw, runs run_i2_harness.sh without the coverage pass,
# and requires a MISMATCH -- a difference between the Rust and the C -- for
# every mutant except the CONTROL, which only edits a comment and must
# survive.  The file is restored on exit.
#
#   bash engine/rust/sv_main_hw/tests/i2_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/i2_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites a tracked source); run it
# when sv_main_hw.rs's slice I2 or the harness changes.  HARNESS_CASES sets
# the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.
#
# No mutant here is EQUIVALENT.
#
# Killed only through the callees changing what the code reads after them:
# "argc read before COM_CheckParm" (its stub shortens the command line),
# "memsize read at the start", "membase read before -protocol" (the stubs
# move host_parms' two), "realtime read before the registrations", "the
# map state read once" (Cmd_ExecuteString's stub brings a map up),
# "host_initialized set before the hunk mark" and "host_hunklevel stored
# before Hunk_AllocName" (the hunk stubs scribble both), "*version written
# before the commands" (Cmd_AddCommand's stub can rewrite svs.info).
#
# Killed only by the cases whose -protocol value is refused: "the protocol
# stored only when accepted"; only by a full svs.info: "*version with one
# byte less".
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

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH) or
# CONTROL (must survive).  \Q...\E quotes the Rust.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q    \/\/ init fraglog stuff\E\n/    \/\/ init the fraglog stuff\n/'
	# SV_Callback_Serverinfo
	'KILL|the callback does not broadcast|s/\Q    SV_BroadcastCommand(c"fullserverinfo\E[^\n]*\n//'
	'KILL|the callback broadcasts before it sets|s/(\Q    Info_SetValueForKey(info, (*var).name, (*var).string, h.max_serverinfo_string as usize);\E\n)(\Q    SV_BroadcastCommand(\E[^\n]*\n)/$2$1/'
	'KILL|the callback sets a star key|s/\Q    Info_SetValueForKey(info, (*var).name,\E/    Info_SetValueForStarKey(info, (*var).name,/'
	'KILL|the callback with one byte less|s/\Q(*var).string, h.max_serverinfo_string as usize);\E/(*var).string, h.max_serverinfo_string as usize - 1);/'
	'KILL|the broadcast unquoted|s/\Qc"fullserverinfo \"%s\"\E/c"fullserverinfo %s/'
	'KILL|the callback broadcasts the value|s/(\Q    SV_BroadcastCommand(c"fullserverinfo\E[^\n]*)\Qinfo);\E/$1(*var).string);/'
	# SV_InitLocal: the first calls and -developer
	'KILL|the user commands before the operator ones|s/\Q    SV_InitOperatorCommands();\E\n\Q    SV_UserInit();\E\n/    SV_UserInit();\n    SV_InitOperatorCommands();\n/'
	'KILL|no user commands|s/\Q    SV_InitOperatorCommands();\E\n\Q    SV_UserInit();\E\n/    SV_InitOperatorCommands();\n/'
	'KILL|developer registered after -developer|s/\Q    Cvar_RegisterVariable(g.developer);\E\n//; s/(\Q        Cvar_LockVar(c"developer".as_ptr());\E\n\Q    }\E\n)/$1    Cvar_RegisterVariable(g.developer);\n/'
	'KILL|-developer misspelt|s/\QCOM_CheckParm(c"-developer".as_ptr())\E/COM_CheckParm(c"-devel".as_ptr())/'
	'KILL|-developer sets 2|s/\QCvar_Set(c"developer".as_ptr(), c"1".as_ptr());\E/Cvar_Set(c"developer".as_ptr(), c"2".as_ptr());/'
	'KILL|developer not locked|s/\Q        Cvar_LockVar(c"developer".as_ptr());\E\n//'
	'KILL|developer locked before it is set|s/(\Q        Cvar_Set(c"developer".as_ptr(), c"1".as_ptr());\E\n)(\Q        Cvar_LockVar(c"developer".as_ptr());\E\n)/$2$1/'
	'KILL|-developer ignored|s/\Qif COM_CheckParm(c"-developer".as_ptr()) != 0 {\E/if COM_CheckParm(c"-developer".as_ptr()) == -1 {/'
	# SV_InitLocal: the cvars
	'KILL|sys_nostdout not registered|s/\Q    Cvar_RegisterVariable(g.sys_nostdout);\E\n//'
	'KILL|the two passwords swapped|s/\Q    Cvar_RegisterVariable(g.password);\E\n\Q    Cvar_RegisterVariable(g.spectator_password);\E\n/    Cvar_RegisterVariable(g.spectator_password);\n    Cvar_RegisterVariable(g.password);\n/'
	'KILL|sv_maxtic not registered|s/\Q    Cvar_RegisterVariable(g.sv_maxtic);\E\n//'
	'KILL|no serverinfo callback on sv_maxspeed|s/\Q        g.noexit,\E\n\Q        g.sv_maxspeed,\E\n(\Q    ] {\E\n\Q        Cvar_SetCallback(var, serverinfo);\E)/        g.noexit,\n$1/'
	'KILL|a serverinfo callback on skill|s/(\Q        g.sv_maxspeed,\E\n\Q    ] {\E\n\Q        Cvar_SetCallback(var, serverinfo);\E)/        g.skill,\n$1/'
	'KILL|the callbacks for coop and deathmatch swapped|s/\Q        g.deathmatch,\E\n\Q        g.coop,\E\n\Q        g.fraglimit,\E\n\Q        g.timelimit,\E\n\Q        g.teamplay,\E\n\Q        g.samelevel,\E\n\Q        g.maxclients,\E\n\Q        g.maxspectators,\E\n\Q        g.randomclass,\E/        g.coop,\n        g.deathmatch,\n        g.fraglimit,\n        g.timelimit,\n        g.teamplay,\n        g.samelevel,\n        g.maxclients,\n        g.maxspectators,\n        g.randomclass,/'
	'KILL|the callbacks set after the registrations|s/(\Q    let serverinfo: Option<unsafe extern "C" fn(*mut CvarC)> = Some(sv_callback_serverinfo);\E\n)(\Q    for var in [\E\n\Q        g.deathmatch,\E.*?\Q        Cvar_SetCallback(var, serverinfo);\E\n\Q    }\E\n\n)(\Q    for var in [\E\n\Q        g.fraglimit,\E.*?\Q        Cvar_RegisterVariable(var);\E\n\Q    }\E\n)/$1$3$2/s'
	'KILL|skill registered before hostname|s/\Q        g.hostname,\E\n\Q        g.skill,\E\n/        g.skill,\n        g.hostname,\n/'
	'KILL|timeout and zombietime not registered|s/\Q        g.timeout,\E\n\Q        g.zombietime,\E\n//'
	'KILL|sv_debugmovestep without its callback|s/\QCvar_SetCallback(g.sv_debugmovestep, Some(SV_DebugMoveStep_Changed));\E/Cvar_SetCallback(g.sv_debugmovestep, None);/'
	'KILL|sv_debugmovestep given the serverinfo callback|s/\QCvar_SetCallback(g.sv_debugmovestep, Some(SV_DebugMoveStep_Changed));\E/Cvar_SetCallback(g.sv_debugmovestep, serverinfo);/'
	'KILL|filterban not registered|s/\Q        g.filterban,\E\n//'
	'KILL|sv_ce_max_size not registered|s/\Q        g.sv_ce_max_size,\E\n//'
	# SV_InitLocal: the commands
	'KILL|addip misspelt|s/\QCmd_AddCommand(c"addip".as_ptr()\E/Cmd_AddCommand(c"addIP".as_ptr()/'
	'KILL|removeip and listip functions swapped|s/\Q(c"removeip".as_ptr(), Some(SV_RemoveIP_f))\E/(c"removeip".as_ptr(), Some(SV_ListIP_f))/; s/\Q(c"listip".as_ptr(), Some(SV_ListIP_f))\E/(c"listip".as_ptr(), Some(SV_RemoveIP_f))/'
	'KILL|no writeip|s/\Q    Cmd_AddCommand(c"writeip".as_ptr(), Some(SV_WriteIP_f));\E\n//'
	# SV_InitLocal: localmodels, *version, the frag log
	'KILL|localmodels from 1|s/\Q    let mut i: c_int = 0;\E\n(\Q    while i < g.max_models {\E)/    let mut i: c_int = 1;\n$1/'
	'KILL|localmodels one short|s/\Q    while i < g.max_models {\E/    while i < g.max_models - 1 {/'
	'KILL|localmodels without the star|s/\Qc"*%i".as_ptr()\E/c"%i".as_ptr()/'
	'KILL|localmodels at the wrong stride|s/\Qlocalmodels.add(i as usize * g.localmodel_size)\E/localmodels.add(i as usize * (g.localmodel_size - 1))/'
	'KILL|*version without its star|s/\Qc"*version".as_ptr()\E/c"version".as_ptr()/'
	'KILL|*version to one decimal|s/\Qva(c"%4.2f".as_ptr(), g.engine_version)\E/va(c"%4.1f".as_ptr(), g.engine_version)/'
	'KILL|*version with one byte less|s/(\Q        va(c"%4.2f".as_ptr(), g.engine_version),\E\n)\Q        h.max_serverinfo_string as usize,\E/$1        h.max_serverinfo_string as usize - 1,/'
	'KILL|*version written before the commands|s/(\Q    Info_SetValueForStarKey(\E\n.*?\Q    );\E\n)//s; s/(\Q    Cmd_AddCommand(c"addip".as_ptr()\E)/    Info_SetValueForStarKey(\n        SvMainHw_Svs().add(h.svs_info).cast::<c_char>(),\n        c"*version".as_ptr(),\n        va(c"%4.2f".as_ptr(), g.engine_version),\n        h.max_serverinfo_string as usize,\n    );\n$1/'
	'KILL|logsequence 0|s/\Q    *logsequence() = 1;\E/    *logsequence() = 0;/'
	'KILL|logtime not set|s/(\Q    *logsequence() = 1;\E\n)\Q    *logtime() = SvMainHw_Realtime();\E\n/$1/'
	'KILL|realtime read before the registrations|s/(\Q    *logsequence() = 1;\E\n)\Q    *logtime() = SvMainHw_Realtime();\E\n/$1    *logtime() = rt0;\n/; s/(\Q    SV_InitOperatorCommands();\E\n)/    let rt0 = SvMainHw_Realtime();\n$1/'
	'KILL|logtime from sv.time|s/(\Q    *logsequence() = 1;\E\n)\Q    *logtime() = SvMainHw_Realtime();\E/$1    *logtime() = SvMainHw_SvTime();/'
	'KILL|log 1 may not overflow|s/\Q    (*log_sizebuf(1)).allowoverflow = 1;\E\n//'
	'KILL|allowoverflow set before SZ_Init|s/\Q    (*log_sizebuf(0)).allowoverflow = 1;\E\n\Q    (*log_sizebuf(1)).allowoverflow = 1;\E\n//; s/(\Q    SZ_Init(log_sizebuf(0),\E)/    (*log_sizebuf(0)).allowoverflow = 1;\n    (*log_sizebuf(1)).allowoverflow = 1;\n$1/'
	'KILL|log 1 on log 0s buffer|s/\QSZ_Init(log_sizebuf(1), log_buf(1) as *mut u8\E/SZ_Init(log_sizebuf(1), log_buf(0) as *mut u8/'
	'KILL|log 0 a byte short|s/\QSZ_Init(log_sizebuf(0), log_buf(0) as *mut u8, h.log_buf_size as c_int);\E/SZ_Init(log_sizebuf(0), log_buf(0) as *mut u8, h.log_buf_size as c_int - 1);/'
	# SV_Init: -protocol
	'KILL|Host_Init to the console|s/\Q    CON_Printf(termonly, c"Host_Init\n".as_ptr());\E/    CON_Printf(print_normal(), c"Host_Init\\n".as_ptr());/'
	'KILL|-protocol taken only before two more words|s/\Qif i != 0 && i < SvMainHw_Argc().wrapping_sub(1) {\E/if i != 0 \&\& i < SvMainHw_Argc().wrapping_sub(2) {/'
	'KILL|-protocol taken when last|s/\Qif i != 0 && i < SvMainHw_Argc().wrapping_sub(1) {\E/if i != 0 \&\& i < SvMainHw_Argc() {/'
	'KILL|argc read before COM_CheckParm|s/(\Q    let i = COM_CheckParm(c"-protocol".as_ptr());\E\n)/    let argc0 = SvMainHw_Argc();\n$1/; s/\Qi < SvMainHw_Argc().wrapping_sub(1) {\E/i < argc0.wrapping_sub(1) {/'
	'KILL|the protocol read from -protocol itself|s/\Q*protocol = atoi(*SvMainHw_Argv().offset(i as isize + 1));\E/*protocol = atoi(*SvMainHw_Argv().offset(i as isize));/'
	'KILL|the protocol stored only when accepted|s/\Q        *protocol = atoi(*SvMainHw_Argv().offset(i as isize + 1));\E\n\Q        let p = *protocol;\E\n/        let p = atoi(*SvMainHw_Argv().offset(i as isize + 1));\n/; s/(\Q        if p == h.protocol_version_hexenwail_1 || p == h.protocol_version_ext || p == h.protocol_version {\E\n)/$1            *protocol = p;\n/'
	'KILL|100 refused|s/\Qif p == h.protocol_version_hexenwail_1 || p == h.protocol_version_ext\E/if p == h.protocol_version_ext/'
	'KILL|the accepted values out of order in the error|s/(\Q                *protocol,\E\n)\Q                h.protocol_version,\E\n\Q                h.protocol_version_ext,\E\n/$1                h.protocol_version_ext,\n                h.protocol_version,\n/'
	'KILL|the protocol line to the console|s/\QCON_Printf(termonly, c"Server using protocol %i\n".as_ptr(), *protocol);\E/CON_Printf(print_normal(), c"Server using protocol %i\\n".as_ptr(), *protocol);/'
	# SV_Init: the subsystems
	'KILL|membase read before -protocol|s/\Q    Memory_Init(SvMainHw_MemBase(), SvMainHw_MemSize());\E/    Memory_Init(mb0, SvMainHw_MemSize());/; s/(\Q    CON_Printf(termonly, c"Host_Init\E)/    let mb0 = SvMainHw_MemBase();\n$1/'
	'KILL|Huffman after the command buffer|s/\Q    HuffInit();\E\n\Q    Cbuf_Init();\E\n/    Cbuf_Init();\n    HuffInit();\n/'
	'KILL|no COM_Init|s/\Q    COM_Init();\E\n//'
	'KILL|the filesystem before COM_Init|s/\Q    COM_Init();\E\n\Q    FS_Init();\E\n/    FS_Init();\n    COM_Init();\n/'
	'KILL|models before progs|s/\Q    PR_Init();\E\n\Q    Mod_Init();\E\n/    Mod_Init();\n    PR_Init();\n/'
	'KILL|the network after the locals|s/\Q    SV_InitNet();\E\n\n\Q    sv_init_local();\E\n/    sv_init_local();\n\n    SV_InitNet();\n/'
	'KILL|pmove before the locals|s/\Q    sv_init_local();\E\n\Q    Pmove_Init();\E\n/    Pmove_Init();\n    sv_init_local();\n/'
	'KILL|the hunk mark allocates a byte|s/\QHunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\E/Hunk_AllocName(1, c"-HOST_HUNKLEVEL-".as_ptr());/'
	'KILL|host_hunklevel stored before Hunk_AllocName|s/\Q    Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\E\n\Q    *SvMainHw_HostHunkLevel() = Hunk_LowMark();\E\n/    *SvMainHw_HostHunkLevel() = Hunk_LowMark();\n    Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\n/'
	'KILL|host_initialized not set|s/\Q    *SvMainHw_HostInitialized() = 1;\E\n//'
	'KILL|host_initialized set before the hunk mark|s/\Q    *SvMainHw_HostInitialized() = 1;\E\n//; s/(\Q    Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\E\n)/    *SvMainHw_HostInitialized() = 1;\n$1/'
	# SV_Init: the banner and what follows
	'KILL|the Exe line to the terminal only|s/\QCON_Printf(print_normal(), SvMainHw_ExeStamp());\E/CON_Printf(termonly, SvMainHw_ExeStamp());/'
	'KILL|memsize read at the start|s/\Q        SvMainHw_MemSize() as f64 \/ (1024.0 * 1024.0),\E/        ms0 as f64 \/ (1024.0 * 1024.0),/; s/(\Q    CON_Printf(termonly, c"Host_Init\E)/    let ms0 = SvMainHw_MemSize();\n$1/'
	'KILL|the heap in millions|s/\QSvMainHw_MemSize() as f64 \/ (1024.0 * 1024.0)\E/SvMainHw_MemSize() as f64 \/ (1000.0 * 1000.0)/'
	'KILL|no Initialized banner|s/\Q    CON_Printf(print_normal(), c"======== HexenWorld Initialized\E[^\n]*\n//'
	'KILL|the cvars left locked|s/\Q    Cvar_UnlockAll();\E[^\n]*\n//'
	'KILL|the cvars unlocked after server.cfg|s/\Q    Cvar_UnlockAll();\E[^\n]*\n//; s/(\Q    Cmd_StuffCmds_f();\E)/    Cvar_UnlockAll();\n$1/'
	'KILL|server.cfg without its newline|s/\QCbuf_InsertText(c"exec server.cfg\n".as_ptr());\E/Cbuf_InsertText(c"exec server.cfg".as_ptr());/'
	'KILL|server.cfg not run before the command line|s/\Q    Cbuf_InsertText(c"exec server.cfg\n".as_ptr());\E\n\Q    crate::vm_call!(Cbuf_Execute, Cbuf_TryExecute)?;\E\n/    Cbuf_InsertText(c"exec server.cfg\\n".as_ptr());\n/'
	'KILL|the command line before server.cfg|s/(\Q    Cbuf_InsertText(c"exec server.cfg\n".as_ptr());\E\n)/    Cmd_StuffCmds_f();\n$1/; s/\Q    Cmd_StuffCmds_f(); \/\/ process command line arguments\E\n//'
	'KILL|the fallback on a live map|s/\Q    if SvMainHw_SvState() == g.ss_dead {\E\n(\Q        \/\/ no map\E)/    if SvMainHw_SvState() != g.ss_dead {\n$1/'
	'KILL|the map state read once|s/(\Q    if SvMainHw_SvState() == g.ss_dead {\E\n\Q        \/\/ no map\E)/    let st0 = SvMainHw_SvState();\n$1/; s/\Q    if SvMainHw_SvState() == g.ss_dead {\E\n(\Q        SV_Error(\E)/    if st0 == g.ss_dead {\n$1/'
	'KILL|the fallback from a client|s/\Qcrate::vm_call!(Cmd_ExecuteString, Cmd_TryExecuteString, c"map demo1".as_ptr(), h.src_command)?;\E/crate::vm_call!(Cmd_ExecuteString, Cmd_TryExecuteString, c"map demo1".as_ptr(), 0)?;/'
	'KILL|the fallback map demo2|s/\Qc"map demo1".as_ptr()\E/c"map demo2".as_ptr()/'
	'KILL|no SV_Error without a map|s/\Q    if SvMainHw_SvState() == g.ss_dead {\E\n\Q        SV_Error(c"Couldn'"'"'t spawn a server".as_ptr());\E\n\Q    }\E\n//'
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
		bash "$here/run_i2_harness.sh" >"$work/run.log" 2>&1 || rc=$?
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
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict ${why}" ;;
	esac
done
cp "$orig" "$src"
echo "mutants: ${#sel[@]} run, $killed killed, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"

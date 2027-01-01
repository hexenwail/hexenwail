#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Exercise the I2 frozen initialization traces (#469) using private source copies.
#
#   bash engine/rust/sv_main_hw/tests/i2_mutants.sh            # all mutants
#   bash engine/rust/sv_main_hw/tests/i2_mutants.sh 12 30      # mutants 12 and 30
#
# Run inside `nix develop .#rust-harness` when I2 or its fixtures change.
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

part=i2

# kind|name|perl -0 substitution(s).  kind is KILL (must be a MISMATCH) or
# CONTROL (must survive).  \Q...\E quotes the Rust.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\Q    \/\/ init fraglog stuff\E\n/    \/\/ init the fraglog stuff\n/'
	# SV_Callback_Serverinfo
	'KILL|the callback does not broadcast|s/\Q    SV_BroadcastCommand(c"fullserverinfo\E[^\n]*\n//'
	'KILL|the callback broadcasts before it sets|s/\Q        Info_SetValueForKey(info, (*var).name, (*var).string, h.max_serverinfo_string as usize);\E\n\Q        SV_BroadcastCommand(c"fullserverinfo \"%s\"\n".as_ptr(), info);\E\n\Q\E/        SV_BroadcastCommand(c"fullserverinfo \\"%s\\"\\n".as_ptr(), info);\n        Info_SetValueForKey(info, (*var).name, (*var).string, h.max_serverinfo_string as usize);\n/'
	'KILL|the callback sets a star key|s/\Q    Info_SetValueForKey(info, (*var).name,\E/    Info_SetValueForStarKey(info, (*var).name,/'
	'KILL|the callback with one byte less|s/\Q(*var).string, h.max_serverinfo_string as usize);\E/(*var).string, h.max_serverinfo_string as usize - 1);/'
	'KILL|the broadcast unquoted|s/\Qc"fullserverinfo \"%s\"\E/c"fullserverinfo %s/'
	'KILL|the callback broadcasts the value|s/(\Q    SV_BroadcastCommand(c"fullserverinfo\E[^\n]*)\Qinfo);\E/$1(*var).string);/'
	# SV_InitLocal: the first calls and -developer
	'KILL|the user commands before the operator ones|s/\Q        SV_InitOperatorCommands();\E\n\Q        SV_UserInit();\E\n\Q\E/        SV_UserInit();\n        SV_InitOperatorCommands();\n/'
	'KILL|no user commands|s/\Q        SV_UserInit();\E\n\Q\E//'
	'KILL|developer registered after -developer|s/\Q        Cvar_RegisterVariable(&raw mut host::developer);\E\n\Q\E//; s/\Q            Cvar_LockVar(c"developer".as_ptr());\E\n\Q        }\E\n\Q\E/            Cvar_LockVar(c"developer".as_ptr());\n        }\n        Cvar_RegisterVariable(&raw mut host::developer);\n/'
	'KILL|-developer misspelt|s/\QCOM_CheckParm(c"-developer".as_ptr())\E/COM_CheckParm(c"-devel".as_ptr())/'
	'KILL|-developer sets 2|s/\QCvar_Set(c"developer".as_ptr(), c"1".as_ptr());\E/Cvar_Set(c"developer".as_ptr(), c"2".as_ptr());/'
	'KILL|developer not locked|s/\Q        Cvar_LockVar(c"developer".as_ptr());\E\n//'
	'KILL|developer locked before it is set|s/\Q            Cvar_Set(c"developer".as_ptr(), c"1".as_ptr());\E\n\Q            Cvar_LockVar(c"developer".as_ptr());\E\n\Q\E/            Cvar_LockVar(c"developer".as_ptr());\n            Cvar_Set(c"developer".as_ptr(), c"1".as_ptr());\n/'
	'KILL|-developer ignored|s/\Qif COM_CheckParm(c"-developer".as_ptr()) != 0 {\E/if COM_CheckParm(c"-developer".as_ptr()) == -1 {/'
	# SV_InitLocal: the cvars
	'KILL|sys_nostdout not registered|s/\Q    Cvar_RegisterVariable(&raw mut host::sys_nostdout);\E\n//'
	'KILL|the two passwords swapped|s/\Q        Cvar_RegisterVariable(&raw mut PASSWORD);\E\n\Q        Cvar_RegisterVariable(&raw mut SPECTATOR_PASSWORD);\E\n\Q\E/        Cvar_RegisterVariable(&raw mut SPECTATOR_PASSWORD);\n        Cvar_RegisterVariable(&raw mut PASSWORD);\n/'
	'KILL|sv_maxtic not registered|s/\Q        Cvar_RegisterVariable(&raw mut tick::sv_maxtic);\E\n//'
	'KILL|no serverinfo callback on sv_maxspeed|s/\Q        &raw mut game::noexit,\E\n\Q        &raw mut movement::sv_maxspeed,\E\n\Q\E/        &raw mut game::noexit,\n/'
	'KILL|a serverinfo callback on skill|s/\Q        &raw mut game::noexit,\E\n\Q        &raw mut movement::sv_maxspeed,\E\n\Q\E/        &raw mut game::noexit,\n        &raw mut game::skill,\n        &raw mut movement::sv_maxspeed,\n/'
	'KILL|the callbacks for coop and deathmatch swapped|s/\Q        &raw mut game::deathmatch,\E\n\Q        &raw mut game::coop,\E\n\Q        &raw mut game::fraglimit,\E\n\Q        &raw mut game::timelimit,\E\n\Q        &raw mut game::teamplay,\E\n\Q        &raw mut game::samelevel,\E\n\Q        &raw mut hw_game::maxclients,\E\n\Q        &raw mut hw_game::maxspectators,\E\n\Q        &raw mut game::randomclass,\E/        &raw mut game::coop,\n        &raw mut game::deathmatch,\n        &raw mut game::fraglimit,\n        &raw mut game::timelimit,\n        &raw mut game::teamplay,\n        &raw mut game::samelevel,\n        &raw mut hw_game::maxclients,\n        &raw mut hw_game::maxspectators,\n        &raw mut game::randomclass,/'
	'KILL|the callbacks set after the registrations|s/(\Q    for var in [\E\n\Q        &raw mut game::deathmatch,\E.*?\QCvar_SetCallback(var, serverinfo) };\E\n\Q    }\E\n\n)(\Q    for var in [\E\n\Q        &raw mut game::fraglimit,\E.*?\QCvar_RegisterVariable(var) };\E\n\Q    }\E\n)/$2$1/s'
	'KILL|skill registered before hostname|s/\Q        &raw mut host::hostname,\E\n\Q        &raw mut game::skill,\E\n/        &raw mut game::skill,\n        &raw mut host::hostname,\n/'
	'KILL|timeout and zombietime not registered|s/\Q        &raw mut timeout,\E\n\Q        &raw mut zombietime,\E\n//'
	'KILL|sv_debugmovestep without its callback|s/\QCvar_SetCallback(&raw mut movement::sv_debugmovestep, Some(SV_DebugMoveStep_Changed))\E/Cvar_SetCallback(&raw mut movement::sv_debugmovestep, None)/'
	'KILL|sv_debugmovestep given the serverinfo callback|s/\QCvar_SetCallback(&raw mut movement::sv_debugmovestep, Some(SV_DebugMoveStep_Changed))\E/Cvar_SetCallback(&raw mut movement::sv_debugmovestep, serverinfo)/'
	'KILL|filterban not registered|s/\Q        &raw mut filterban,\E\n//'
	'KILL|sv_ce_max_size not registered|s/\Q        &raw mut game::sv_ce_max_size,\E\n//'
	# SV_InitLocal: the commands
	'KILL|addip misspelt|s/\QCmd_AddCommand(c"addip".as_ptr()\E/Cmd_AddCommand(c"addIP".as_ptr()/'
	'KILL|removeip and listip functions swapped|s/\Q(c"removeip".as_ptr(), Some(SV_RemoveIP_f))\E/(c"removeip".as_ptr(), Some(SV_ListIP_f))/; s/\Q(c"listip".as_ptr(), Some(SV_ListIP_f))\E/(c"listip".as_ptr(), Some(SV_RemoveIP_f))/'
	'KILL|no writeip|s/\Q    Cmd_AddCommand(c"writeip".as_ptr(), Some(SV_WriteIP_f));\E\n//'
	# SV_InitLocal: localmodels, *version, the frag log
	'KILL|localmodels from 1|s/\Q    let mut i: c_int = 0;\E\n(\Q    while i < h.max_models {\E)/    let mut i: c_int = 1;\n$1/'
	'KILL|localmodels one short|s/\Q    while i < h.max_models {\E/    while i < h.max_models - 1 {/'
	'KILL|localmodels without the star|s/\Qc"*%i".as_ptr()\E/c"%i".as_ptr()/'
	'KILL|localmodels at the wrong stride|s/\Qlocalmodels.add(i as usize * h.localmodel_size)\E/localmodels.add(i as usize * (h.localmodel_size - 1))/'
	'KILL|*version without its star|s/\Qc"*version".as_ptr()\E/c"version".as_ptr()/'
	'KILL|*version to one decimal|s/\Qva(c"%4.2f".as_ptr(), h.engine_version)\E/va(c"%4.1f".as_ptr(), h.engine_version)/'
	'KILL|*version with one byte less|s/\Q            va(c"%4.2f".as_ptr(), h.engine_version),\E\n\Q            h.max_serverinfo_string as usize,\E\n\Q\E/            va(c"%4.2f".as_ptr(), h.engine_version),\n            h.max_serverinfo_string as usize - 1,\n/'
	'KILL|*version written before the commands|s/\Q        Info_SetValueForStarKey(\E\n\Q            SvMainHw_Svs().add(h.svs_info).cast::<c_char>(),\E\n\Q            c"*version".as_ptr(),\E\n\Q            va(c"%4.2f".as_ptr(), h.engine_version),\E\n\Q            h.max_serverinfo_string as usize,\E\n\Q        );\E\n\Q\E//; s/\Q        Cmd_AddCommand(c"addip".as_ptr(), Some(SV_AddIP_f));\E\n\Q\E/        Info_SetValueForStarKey(\n            SvMainHw_Svs().add(h.svs_info).cast::<c_char>(),\n            c"*version".as_ptr(),\n            va(c"%4.2f".as_ptr(), h.engine_version),\n            h.max_serverinfo_string as usize,\n        );\n        Cmd_AddCommand(c"addip".as_ptr(), Some(SV_AddIP_f));\n/'
	'KILL|logsequence 0|s/\Q    *logsequence() = 1;\E/    *logsequence() = 0;/'
	'KILL|logtime not set|s/\Q        *logsequence() = 1;\E\n\Q        *logtime() = realtime;\E/        *logsequence() = 1;/'
	'KILL|realtime read before the registrations|s/\Q        *logsequence() = 1;\E\n\Q        *logtime() = realtime;\E\n\Q\E/        *logsequence() = 1;\n        *logtime() = rt0;\n/; s/\Q    \/\/ SAFETY: Command registries are initialized and callbacks have static lifetime.\E\n\Q    unsafe {\E\n\Q\E/    let rt0 = unsafe { realtime };\n    \/\/ SAFETY: Command registries are initialized and callbacks have static lifetime.\n    unsafe {\n/'
	'KILL|logtime from sv.time|s/\Q        *logsequence() = 1;\E\n\Q        *logtime() = realtime;\E\n\Q\E/        *logsequence() = 1;\n        *logtime() = SvMainHw_SvTime();\n/'
	'KILL|log 1 may not overflow|s/\Q    (*log_sizebuf(1)).allowoverflow = 1;\E\n//'
	'KILL|allowoverflow set before SZ_Init|s/\Q        (*log_sizebuf(0)).allowoverflow = 1;\E\n\Q        (*log_sizebuf(1)).allowoverflow = 1;\E\n\Q\E//; s/\Q        SZ_Init(log_sizebuf(0), log_buf(0) as *mut u8, h.log_buf_size as c_int);\E\n\Q\E/        (*log_sizebuf(0)).allowoverflow = 1;\n        (*log_sizebuf(1)).allowoverflow = 1;\n        SZ_Init(log_sizebuf(0), log_buf(0) as *mut u8, h.log_buf_size as c_int);\n/'
	'KILL|log 1 on log 0s buffer|s/\QSZ_Init(log_sizebuf(1), log_buf(1) as *mut u8\E/SZ_Init(log_sizebuf(1), log_buf(0) as *mut u8/'
	'KILL|log 0 a byte short|s/\QSZ_Init(log_sizebuf(0), log_buf(0) as *mut u8, h.log_buf_size as c_int);\E/SZ_Init(log_sizebuf(0), log_buf(0) as *mut u8, h.log_buf_size as c_int - 1);/'
	# SV_Init: -protocol
	'KILL|Host_Init to the console|s/\Q    unsafe { CON_Printf(termonly, c"Host_Init\n".as_ptr()) };\E\n\Q\E/    unsafe { CON_Printf(print_normal(), c"Host_Init\\n".as_ptr()) };\n/'
	'KILL|-protocol taken only before two more words|s/\Q    if i != 0 && i < unsafe { SvMainHw_Argc() }.wrapping_sub(1) {\E\n\Q\E/    if i != 0 && i < unsafe { SvMainHw_Argc() }.wrapping_sub(2) {\n/'
	'KILL|-protocol taken when last|s/\Q    if i != 0 && i < unsafe { SvMainHw_Argc() }.wrapping_sub(1) {\E\n\Q\E/    if i != 0 && i < unsafe { SvMainHw_Argc() } {\n/'
	'KILL|argc read before COM_CheckParm|s/\Q    let i = unsafe { COM_CheckParm(c"-protocol".as_ptr()) };\E\n\Q\E/    let argc0 = unsafe { SvMainHw_Argc() };\n    let i = unsafe { COM_CheckParm(c"-protocol".as_ptr()) };\n/; s/\Q    if i != 0 && i < unsafe { SvMainHw_Argc() }.wrapping_sub(1) {\E\n\Q\E/    if i != 0 && i < argc0.wrapping_sub(1) {\n/'
	'KILL|the protocol read from -protocol itself|s/\Q*protocol = atoi(*SvMainHw_Argv().offset(i as isize + 1));\E/*protocol = atoi(*SvMainHw_Argv().offset(i as isize));/'
	'KILL|the protocol stored only when accepted|s/\Q            let protocol = SvMainHw_ProtocolAddr();\E\n\Q            *protocol = atoi(*SvMainHw_Argv().offset(i as isize + 1));\E\n\Q            *protocol\E\n\Q\E/            atoi(*SvMainHw_Argv().offset(i as isize + 1))\n/; s/\Q        if rules::supported(h, p) {\E\n\Q\E/        if rules::supported(h, p) {\n            unsafe { *SvMainHw_ProtocolAddr() = p };\n/'
	'KILL|100 refused|s/\Qp == h.protocol_version_hexenwail_1 || p == h.protocol_version_ext\E/p == h.protocol_version_ext/'
	'KILL|the accepted values out of order in the error|s/\Q                    p,\E\n\Q                    h.protocol_version,\E\n\Q                    h.protocol_version_ext,\E\n\Q\E/                    p,\n                    h.protocol_version_ext,\n                    h.protocol_version,\n/'
	'KILL|the protocol line to the console|s/\Q            unsafe { CON_Printf(termonly, c"Server using protocol %i\n".as_ptr(), p) };\E\n\Q\E/            unsafe { CON_Printf(print_normal(), c"Server using protocol %i\\n".as_ptr(), p) };\n/'
	# SV_Init: the subsystems
	'KILL|membase read before -protocol|s/\Q        Memory_Init(SvMainHw_MemBase(), SvMainHw_MemSize());\E\n\Q\E/        Memory_Init(mb0, SvMainHw_MemSize());\n/; s/\Q    unsafe { CON_Printf(termonly, c"Host_Init\n".as_ptr()) };\E\n\Q\E/    let mb0 = unsafe { SvMainHw_MemBase() };\n    unsafe { CON_Printf(termonly, c"Host_Init\\n".as_ptr()) };\n/'
	'KILL|Huffman after the command buffer|s/\Q        HuffInit();\E\n\Q        Cbuf_Init();\E\n\Q\E/        Cbuf_Init();\n        HuffInit();\n/'
	'KILL|no COM_Init|s/\Q    COM_Init();\E\n//'
	'KILL|the filesystem before COM_Init|s/\Q        COM_Init();\E\n\Q        FS_Init();\E\n\Q\E/        FS_Init();\n        COM_Init();\n/'
	'KILL|models before progs|s/\Q        PR_Init();\E\n\Q        Mod_Init();\E\n\Q\E/        Mod_Init();\n        PR_Init();\n/'
	'KILL|the network after the locals|s/\Q        SV_InitNet();\E\n\Q\E\n\Q        sv_init_local();\E\n\Q\E/        sv_init_local();\n\n        SV_InitNet();\n/'
	'KILL|pmove before the locals|s/\Q        sv_init_local();\E\n\Q        Pmove_Init();\E\n\Q\E/        Pmove_Init();\n        sv_init_local();\n/'
	'KILL|the hunk mark allocates a byte|s/\QHunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\E/Hunk_AllocName(1, c"-HOST_HUNKLEVEL-".as_ptr());/'
	'KILL|host_hunklevel stored before Hunk_AllocName|s/\Q        Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\E\n\Q        *SvMainHw_HostHunkLevel() = Hunk_LowMark();\E\n\Q\E/        *SvMainHw_HostHunkLevel() = Hunk_LowMark();\n        Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\n/'
	'KILL|host_initialized not set|s/\Q    host_initialized = 1;\E\n//'
	'KILL|host_initialized set before the hunk mark|s/\Q        host_initialized = 1;\E\n\Q\E//; s/\Q        Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\E\n\Q\E/        host_initialized = 1;\n        Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());\n/'
	# SV_Init: the banner and what follows
	'KILL|the Exe line to the terminal only|s/\QCON_Printf(print_normal(), SvMainHw_ExeStamp());\E/CON_Printf(termonly, SvMainHw_ExeStamp());/'
	'KILL|memsize read at the start|s/\Q            SvMainHw_MemSize() as f64 \/ (1024.0 * 1024.0),\E\n\Q\E/            ms0 as f64 \/ (1024.0 * 1024.0),\n/; s/\Q    unsafe { CON_Printf(termonly, c"Host_Init\n".as_ptr()) };\E\n\Q\E/    let ms0 = unsafe { SvMainHw_MemSize() };\n    unsafe { CON_Printf(termonly, c"Host_Init\\n".as_ptr()) };\n/'
	'KILL|the heap in millions|s/\QSvMainHw_MemSize() as f64 \/ (1024.0 * 1024.0)\E/SvMainHw_MemSize() as f64 \/ (1000.0 * 1000.0)/'
	'KILL|no Initialized banner|s/\Q    CON_Printf(print_normal(), c"======== HexenWorld Initialized\E[^\n]*\n//'
	'KILL|the cvars left locked|s/\Q    unsafe { Cvar_UnlockAll() }; \/\/ unlock the early-set cvars after init\E\n\Q\E//'
	'KILL|the cvars unlocked after server.cfg|s/\Q    unsafe { Cvar_UnlockAll() }; \/\/ unlock the early-set cvars after init\E\n\Q\E//; s/\Q        Cmd_StuffCmds_f(); \/\/ process command line arguments\E\n\Q\E/        Cvar_UnlockAll();\n        Cmd_StuffCmds_f(); \/\/ process command line arguments\n/'
	'KILL|server.cfg without its newline|s/\QCbuf_InsertText(c"exec server.cfg\n".as_ptr());\E/Cbuf_InsertText(c"exec server.cfg".as_ptr());/'
	'KILL|server.cfg not run before the command line|s/\Q        Cbuf_InsertText(c"exec server.cfg\n".as_ptr());\E\n\Q        execute_buffer()?;\E\n\Q\E/        Cbuf_InsertText(c"exec server.cfg\\n".as_ptr());\n/'
	'KILL|the command line before server.cfg|s/\Q        Cbuf_InsertText(c"exec server.cfg\n".as_ptr());\E\n\Q\E/        Cmd_StuffCmds_f();\n        Cbuf_InsertText(c"exec server.cfg\\n".as_ptr());\n/; s/\Q        Cmd_StuffCmds_f(); \/\/ process command line arguments\E\n\Q\E//'
	'KILL|the fallback on a live map|s/\Q    if unsafe { SvMainHw_SvState() } == h.ss_dead {\E\n\Q        \/\/ no map specified on the command line: spawn demo1.map\E\n\Q\E/    if unsafe { SvMainHw_SvState() } != h.ss_dead {\n        \/\/ no map specified on the command line: spawn demo1.map\n/'
	'KILL|the map state read once|s/\Q    if unsafe { SvMainHw_SvState() } == h.ss_dead {\E\n\Q        \/\/ no map specified on the command line: spawn demo1.map\E\n/    let st0 = unsafe { SvMainHw_SvState() };\n    if st0 == h.ss_dead {\n        \/\/ no map specified on the command line: spawn demo1.map\n/; s/\Q    if unsafe { SvMainHw_SvState() } == h.ss_dead {\E\n(?=        crate::vm_callback::spawn_error!)/    if st0 == h.ss_dead {\n/'
	'KILL|the fallback from a client|s/\Qexecute_string(c"map demo1".as_ptr(), h.src_command)\E/execute_string(c"map demo1".as_ptr(), 0)/'
	'KILL|the fallback map demo2|s/\Qc"map demo1".as_ptr()\E/c"map demo2".as_ptr()/'
	'KILL|no SV_Error without a map|s/\Q    if unsafe { SvMainHw_SvState() } == h.ss_dead {\E\n        crate::vm_callback::spawn_error!.*\n    }\n//'
)

# shellcheck source=engine/rust/sv_main_hw/master/tests/mutants.sh
source "$(dirname "$0")/../master/tests/mutants.sh"

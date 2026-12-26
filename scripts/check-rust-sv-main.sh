#!/usr/bin/env bash
#
# check-rust-sv-main.sh -- gate for the Rust ports out of the server frame,
# engine/hexen2/sv_main.c (#469, step 6 of #455).  Slice A: the sound and
# particle messages and the per-protocol limits (SV_StartParticle..4,
# SV_StopSound, SV_UpdateSoundPos, SV_StartSound, SV_MaxSounds,
# SV_MaxDatagram, SV_MaxReliableMessage; sv_main_sound.rs).  Slice B: the
# entity updates (the fat PVS, SV_EntityUpdateSize, SV_EntityPriority,
# SV_PrepareClientEntities, SV_CleanupEnts; sv_main_ents.rs).  Slice C: the
# client data and datagrams (SV_ClearDatagram, SV_WriteClientdataToMessage,
# SV_SendClientDatagram, SV_UpdateToReliableMessages, SV_SendNop,
# SV_SendClientMessages; sv_main_datagram.rs).  Slice D: the connect and
# signon functions (SV_ProtocolName, SV_SendServerinfo, SV_ConnectClient,
# SV_CheckForNewClients, SV_ModelIndex, SV_SignonBufferCount/Size,
# SV_ReserveSignonSpace, SV_SendSignonBuffer, SV_CreateBaseline,
# SV_SendReconnect; sv_main_connect.rs).  Slice E, unit E1: the extended
# inventory, worldspawn sky, level name and savegame helpers
# (SV_ParseWorldspawnSky, SV_ClientInventoryPage, INV_UpdateExItem,
# SV_GetLevelname, SV_SaveSpawnparms, INV_WritePage, SV_LoadInventory,
# INV_SavePages; sv_main_inv.rs).  Slice E, unit E2: the map spawn and its
# map_checks readout (SV_SpawnServer, SV_PrintMapChecklist,
# SV_MapCheckThresh, SV_MapCheckTitle; sv_main_spawn.rs), whose harness runs
# once per way the engine compiles sv_main.c.  Slice F: the init and console
# commands (SV_Init, SV_Protocol_f, Max_Edicts_f, SV_Edicts, Sv_Edicts_f;
# sv_main_init.rs).  Those are Hexen II's:
# HexenWorld's server uses sv_multicast_hw.rs for the message functions
# of the same names; it has no SV_Max*.
# Slice G is HexenWorld's server entity updates, its sv_ents.c, hwsv only.
# G1: the fat PVS and the packed missile and raven updates (SV_FatPVS,
# SV_AddMissileUpdate, SV_EmitPackedEntities, SV_ClearPackedEntities;
# sv_ents_hw.rs), part hwents.  G2: the packet entity delta encoding
# (SV_ResolveAlphaField, SV_WriteDelta, SV_EmitPacketEntities; the same
# module and feature, its own harness), part hwdelta.  G3: the inventory
# update (SV_WriteInventory; the same module and feature, its own harness),
# part hwinv.  G4: the player and entity frame (SV_WriteEntitiesToClient,
# SV_WritePlayersToClient; the same module and feature, its own harness),
# part hwplayers, after which hwsv compiles no sv_ents.c at all.
# Slice H is HexenWorld's server main program, its sv_main.c, hwsv only.
# H1: the scoreboard and userinfo functions (SV_CalcPing,
# SV_FullClientUpdate, SV_ExtractFromUserinfo; sv_main_hw.rs), part
# hwuserinfo.  H2: the packet filtering (the addip, removeip, listip and
# writeip commands, SV_SendBan, SV_FilterPacket, the filter list and the
# filterban cvar; the same module and feature, its own harness), part
# hwfilter.  H3: the connectionless packet handlers (SV_ConnectionlessPacket
# and the SVC_Ping, SVC_Status, SVC_Log, Rcon_Validate and SVC_RemoteCommand
# it dispatches to, SV_CheckLog and the rcon_password cvar; the same module
# and feature, its own harness), part hwconnless.  H4a: the client drop and
# the frame helpers around it (SV_DropClient, SV_CheckTimeouts,
# SV_GetConsoleCommands, SV_CheckVars and the timeout, zombietime, password
# and spectator_password cvars; the same module and feature, its own
# harness), part hwdrop.  H4b: the connection request (SVC_DirectConnect;
# the same module and feature, its own harness), part hwconnect.  H4c: the
# packet reader and the server frame (SV_ReadPackets, SV_Frame; the same
# module and feature, its own harness), part hwframe.  I1: the master
# heartbeat, final message, shutdown and network init (Master_Heartbeat,
# Master_Shutdown, SV_FinalMessage, SV_Shutdown, SV_InitNet; the same module
# and feature, its own harness), part hwmaster.  I2: the server init
# (SV_Init, SV_InitLocal, SV_Callback_Serverinfo; the same module and
# feature, its own harness), part hwinit, after which hwsv's sv_main.c keeps
# only its globals, its cvars and SV_Error.
#
# The differential half runs each slice's harness against its C original:
# each compares the datagram the call writes, byte for byte, with its
# cursize and overflow flag, every console line and fatal call, and what
# else the call writes (return values; the client's reference frames, frame
# bytes, ClearCounts, effects and fat PVS); requires its outcome floors; and
# requires every line of the C original to have run under gcov.
#
# The CMake half proves the shared engine build links each exported symbol
# exactly once in hexenwail and h2ded; that hwsv defines the message functions
# once, in its own archive, and the SV_Max* not at all; and that no Hexen
# II sv_main.c object still defines any of them.
#
# USAGE
#
#   ./scripts/check-rust-sv-main.sh
#
# Requires cc, gcov, cargo/rustc, cmake and nm -- run inside `nix develop`.
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

# One part per slice harness.  --list-parts prints them; RUST_GATE_PARTS
# (space-separated) runs a subset, which is how scripts/check-rust.sh
# --shard splits this gate across CI jobs. Only core needs the part-independent
# symbol checks; standalone runs still check both by default.
all_parts=(sound ents datagram connect inv spawn init hwents hwdelta hwinv hwplayers hwuserinfo hwfilter hwconnless hwdrop hwconnect hwframe hwmaster hwinit)

mode=both
for arg in "$@"; do
	case "$arg" in
		-h|--help) sed -n '2,/^# SPDX/p' "$0"; exit 0 ;;
		--harness-only|--symbols-only) mode=$arg ;;
		--list-parts) printf '%s\n' "${all_parts[@]}"; exit 0 ;;
		*) echo "unknown argument: $arg (try --help)" >&2; exit 2 ;;
	esac
done

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"
selected=$(rust_gate_parts_selected "${all_parts[@]}") || exit 2
mapfile -t parts <<<"$selected"
if [ "$mode" = --symbols-only ]; then parts=(); fi
crate="$root/engine/rust"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"

sound_symbols=(SV_StartParticle SV_StartParticle2 SV_StartParticle3 SV_StartParticle4
	SV_StopSound SV_UpdateSoundPos SV_StartSound SV_MaxSounds SV_MaxDatagram
	SV_MaxReliableMessage)
# exported for sv_main.c's SV_SendClientDatagram and SV_SendClientMessages;
# Hexen II's alone, hwsv's entity updates being its sv_ents.c
ents_symbols=(SV_PrepareClientEntities SV_CleanupEnts)
# slice D: the connect and signon functions; SV_ProtocolName, SV_SendServerinfo,
# SV_CreateBaseline and SV_SendReconnect stay C-visible for the still-C callers
connect_symbols=(SV_ProtocolName SV_SendServerinfo SV_CheckForNewClients SV_ModelIndex
	SV_ReserveSignonSpace SV_SendSignonBuffer SV_CreateBaseline SV_SendReconnect)
# E1 / slice E: the inventory and savegame helpers, all exported (the still-C
# host_cmd.c, pr_cmds.c and cl_parse.c call them, and so does sv_main_spawn.rs)
inv_symbols=(SV_ParseWorldspawnSky SV_ClientInventoryPage INV_UpdateExItem SV_GetLevelname
	SV_SaveSpawnparms INV_WritePage SV_TryLoadInventory SV_LoadInventory INV_SavePages)

for tool in cc gcov cargo cmake nm; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

step=1
# E2 / slice E: SV_SpawnServer is the archive's in hexenwail and h2ded and
# hwsv's own (HexenWorld's, sv_spawn_hw.rs since #1136) in hwsv; SV_PrintMapCheck, the
# C-variadic half of the checklist, is sv_main_variadic.c's, Hexen II only.
spawn_symbols=(SV_SpawnServer SV_PrintMapCheck)
# Slice F: SV_Init is the archive's in hexenwail and h2ded; SV_Edicts is
# Hexen II's alone.  hwsv's SV_Init is the archive's too since slice I2
# (sv_main_hw.rs, HexenWorld's), so every binary has one.
# SV_Protocol_f, Max_Edicts_f and Sv_Edicts_f are private to the Rust.
init_symbols=(SV_Init SV_Edicts)
# Slice G1: HexenWorld's alone, called by the Rust SV_WriteEntitiesToClient
# and exported for the slice harnesses.  SV_AddToFatPVS and the two emitters
# it calls are private to sv_ents_hw.rs.
hwents_symbols=(SV_FatPVS SV_AddMissileUpdate SV_EmitPackedEntities SV_ClearPackedEntities)
# Slice G2: HexenWorld's alone.  SV_ResolveAlphaField for sv_init.c's
# SV_SpawnServer, SV_EmitPacketEntities for SV_WriteEntitiesToClient;
# SV_WriteDelta is private to sv_ents_hw.rs.
hwdelta_symbols=(SV_ResolveAlphaField SV_EmitPacketEntities)
# Slice G3: HexenWorld's alone, for sv_send_hw.rs's SV_UpdateToReliableMessages.
hwinv_symbols=(SV_WriteInventory)
# Slice G4: HexenWorld's alone, for sv_send_hw.rs's SV_SendClientDatagram.
# SV_WritePlayersToClient is private to sv_ents_hw.rs, and the MGNET arm's
# cardioid_rating is gone.
hwplayers_symbols=(SV_WriteEntitiesToClient)
# Slice H1: HexenWorld's alone, for its sv_main.c, sv_send.c, sv_user.c and
# sv_ccmds.c.
hwuserinfo_symbols=(SV_CalcPing SV_FullClientUpdate SV_ExtractFromUserinfo)
# Slice H2: HexenWorld's alone, static in its sv_main.c before and exported
# now for SV_InitLocal (the four commands) and SV_ReadPackets.  StringToFilter
# is private to sv_main_hw.rs.  The filterban cvar is data, checked apart.
hwfilter_symbols=(SV_AddIP_f SV_RemoveIP_f SV_ListIP_f SV_WriteIP_f SV_SendBan SV_FilterPacket)
# Slice H3: HexenWorld's alone, static in its sv_main.c before and exported
# now for SV_ReadPackets and SV_Frame.  The five handlers it dispatches to
# are private to sv_main_hw.rs.  The rcon_password cvar is data, checked
# apart.
hwconnless_symbols=(SV_ConnectionlessPacket SV_CheckLog)
hwconnless_private=(SVC_Ping SVC_Status SVC_Log Rcon_Validate SVC_RemoteCommand)
# Their Rust spellings, item for item: private, they are mangled; exported by
# mistake (#[no_mangle]), they would show under exactly these names, which
# the C spellings alone never catch.
hwconnless_private_rs=(svc_ping svc_status svc_log rcon_validate svc_remote_command)
# Slice H4a: HexenWorld's alone, static in its sv_main.c before and exported
# now for SV_Frame.  SV_DropClient is checked apart: Hexen II's host.c has a
# function of that name too, so every binary defines one.  The four cvars
# are data, checked apart.
hwdrop_symbols=(SV_CheckTimeouts SV_GetConsoleCommands SV_CheckVars)
hwdrop_cvars=(timeout zombietime password spectator_password)
# Slice H4b: SVC_DirectConnect, hwsv's sv_main.c's until now (exported since
# slice H3 for SV_ConnectionlessPacket, which calls it), checked with the
# other HexenWorld symbols below.
# Slice H4c: SV_Frame keeps its server.h prototype for sys_unix.c and
# sys_win.c; SV_ReadPackets, static in sv_main.c before, is private to
# sv_main_hw.rs.
hwframe_symbols=(SV_Frame)
hwframe_private=(SV_ReadPackets)
hwframe_private_rs=(sv_read_packets)
# Slice I1: Master_Heartbeat, SV_FinalMessage and SV_Shutdown keep their
# server.h prototypes (SV_Frame, SV_Error, sv_ccmds.c and the platform's
# Sys_Quit and Sys_Error call them); SV_InitNet, static in sv_main.c before,
# is exported for SV_Init; Master_Shutdown, static there too, is private to
# sv_main_hw.rs.
hwmaster_symbols=(Master_Heartbeat SV_FinalMessage SV_Shutdown SV_InitNet)
hwmaster_private=(Master_Shutdown)
hwmaster_private_rs=(master_shutdown)
# Slice I2: SV_Init keeps its host.h prototype (sys_unix.c and sys_win.c
# call it) and is counted with slice F's, once in every binary;
# SV_InitLocal and SV_Callback_Serverinfo, static in sv_main.c before, are
# private to sv_main_hw.rs.
hwinit_private=(SV_InitLocal SV_Callback_Serverinfo)
hwinit_private_rs=(sv_init_local sv_callback_serverinfo)

for port in "${parts[@]}"; do
	tests=sv_main; variant=h2
	case "$port" in
		sound) feature=sv_main_sound; name=sv_main_sound; runner=run_diff_harness.sh; floor_digits=6 ;;
		ents) feature=sv_main_ents; name=sv_main_ents; runner=run_ents_harness.sh; floor_digits=5 ;;
		datagram) feature=sv_main_datagram; name=sv_main_datagram; runner=run_datagram_harness.sh; floor_digits=5 ;;
		connect) feature=sv_main_connect; name=sv_main_connect; runner=run_connect_harness.sh; floor_digits=6 ;;
		inv) feature=sv_main_inv; name=sv_main_inv; runner=run_inv_harness.sh; floor_digits=5 ;;
		spawn) feature=sv_main_spawn; name=sv_main_spawn; runner=run_spawn_harness.sh; floor_digits=6 ;;
		init) feature=sv_main_init; name=sv_main_init; runner=run_init_harness.sh; floor_digits=6 ;;
		# hwsv's archive carries world_trace_hw, which picks SV_Error over
		# Sys_Error in the world.c ports this one reads facts from
		hwents) feature=sv_ents_hw,world_trace_hw; name=sv_ents_hw; runner=run_g1_harness.sh; floor_digits=6
			tests=sv_ents_hw; variant=hw ;;
		hwdelta) feature=sv_ents_hw,world_trace_hw; name=sv_ents_hw; runner=run_g2_harness.sh; floor_digits=6
			tests=sv_ents_hw; variant=hw ;;
		hwinv) feature=sv_ents_hw,world_trace_hw; name=sv_ents_hw; runner=run_g3_harness.sh; floor_digits=6
			tests=sv_ents_hw; variant=hw ;;
		hwplayers) feature=sv_ents_hw,world_trace_hw; name=sv_ents_hw; runner=run_g4_harness.sh; floor_digits=6
			tests=sv_ents_hw; variant=hw ;;
		hwuserinfo) feature=sv_main_hw; name=sv_main_hw; runner=run_h1_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
		hwfilter) feature=sv_main_hw; name=sv_main_hw; runner=run_h2_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
		hwconnless) feature=sv_main_hw; name=sv_main_hw; runner=run_h3_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
		hwdrop) feature=sv_main_hw; name=sv_main_hw; runner=run_h4a_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
		hwconnect) feature=sv_main_hw; name=sv_main_hw; runner=run_h4b_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
		hwframe) feature=sv_main_hw; name=sv_main_hw; runner=run_h4c_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
		hwmaster) feature=sv_main_hw; name=sv_main_hw; runner=run_i1_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
		hwinit) feature=sv_main_hw; name=sv_main_hw; runner=run_i2_harness.sh; floor_digits=6
			tests=sv_main_hw; variant=hw ;;
	esac
	case "$port" in
		spawn|hwconnless|hwconnect|hwframe|hwinit)
			feature+=,vm_callbacks; callbacks=1 ;;
		*) callbacks=0 ;;
	esac
	echo "== $step. build the crate with $feature =="
	step=$((step + 1))
	cargo build --release --offline \
		--manifest-path "$crate/Cargo.toml" \
		--target-dir "$work/target-$port" \
		--features "$feature"
	lib="$work/target-$port/release/libengine_rs.a"

	echo
	echo "== $step. $name differential harness, Rust vs the C original =="
	step=$((step + 1))
	log="$work/diff-$port.log"
	set +e
	VARIANT=$variant RUST_LIB="$lib" OUT="$work/diff-$port" VM_CALLBACKS=$callbacks \
		bash "$crate/$tests/tests/$runner" >"$log" 2>&1
	status=$?
	set -e
	grep -E '^(layouts:|outcomes:|engine flags:|          [0-9A-Za-z-])|^sv_[a-z_]+ differential harness|^coverage:|^RESULT:' "$log" || true
	if [ "$status" -ne 0 ] || ! grep -q '^RESULT: PASS$' "$log"; then
		echo "FAIL: $name differential harness (exit $status)" >&2
		grep -E 'MISMATCH|COVERAGE|FAIL|#####|error|harness bug' "$log" >&2 || tail -40 "$log" >&2
		exit 1
	fi
	# RESULT alone would still pass with the enumeration cut to nothing, so
	# floor the case count.  Observed: 120,000 for the sound messages
	# (six digits); 12,000 for the entity updates, whose cases are whole
	# frames of up to 8300 edicts (five); 36,000 and the directed ones for
	# the inventory and savegame helpers (five); six digits for the map spawn;
	# 100,000 for the init and console commands (six); 200,000 for
	# HexenWorld's fat PVS and packed updates (six), 200,000 for its packet
	# entities (six), 200,000 for its inventory update (six), 200,000 for
	# its player and entity frame (six), 200,000 for its scoreboard and
	# userinfo functions (six), 200,000 for its packet filtering (six),
	# 200,000 for its connectionless packet handlers (six), 200,000 for its
	# client drop and frame helpers (six), 200,000 for its connection
	# request (six), 200,000 for its packet reader and frame (six),
	# 200,000 for its master heartbeat, final message, shutdown and network
	# init (six), and 200,000 for its server init (six).
	count_line=$(grep -E "^$name differential harness \([a-z0-9]+\): PASS \(" "$log" || true)
	count=$(printf '%s\n' "$count_line" | sed -n 's/.*PASS (\([0-9]*\) cases.*/\1/p')
	if [ "${#count}" -lt "$floor_digits" ]; then
		echo "FAIL: $name harness case count is below its $floor_digits-digit floor" >&2
		echo "      observed: ${count_line:-<no PASS line>}" >&2
		exit 1
	fi
	echo
done

if [ "$mode" = --harness-only ]; then
	echo "PASS: selected sv-main harnesses (symbols checked on core)"
	exit 0
fi

echo "== $step. the engine build: hexenwail, h2ded and hwsv =="
step=$((step + 1))
engine_build=$(rust_gate_engine_build "$work")
echo "  $engine_build"

echo
echo "== $step. one definition in each binary, none in sv_main.c =="
for bin in hexenwail h2ded hwsv; do
	path="$engine_build/bin/$bin"
	[ -x "$path" ] || { echo "FAIL: $path was not built" >&2; exit 1; }
	# The tests below read nm's output from here, never through a pipe:
	# grep -q exits at the match, nm dies of SIGPIPE, and pipefail turns the
	# pipeline false, so a definition went unseen.  The counts read it too:
	# piped, `|| true' turned a failing nm into 0 definitions, which passes
	# wherever 0 is the count wanted.
	syms=$(nm "$path")
	for sym in "${sound_symbols[@]}"; do
		want=1
		# hwsv: its own multicast message functions, and no SV_Max*
		[ "$bin" = hwsv ] && case "$sym" in SV_Max*) want=0 ;; esac
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	for sym in "${ents_symbols[@]}"; do
		if [ "$bin" = hwsv ]; then want=0; else want=1; fi
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	for sym in "${connect_symbols[@]}"; do
		if [ "$bin" = hwsv ]; then want=0; else want=1; fi
		# hwsv's own SV_ModelIndex is sv_spawn_hw.rs's (#1136)
		[ "$bin" = hwsv ] && [ "$sym" = SV_ModelIndex ] && want=1
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	for sym in "${inv_symbols[@]}"; do
		if [ "$bin" = hwsv ]; then want=0; else want=1; fi
		# hwsv's own SV_GetLevelname and SV_SaveSpawnparms are sv_spawn_hw.rs's
		[ "$bin" = hwsv ] && case "$sym" in SV_GetLevelname|SV_SaveSpawnparms) want=1 ;; esac
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	# slice F
	for sym in "${init_symbols[@]}"; do
		want=1
		[ "$bin" = hwsv ] && [ "$sym" = SV_Edicts ] && want=0
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	for sym in SV_Protocol_f Max_Edicts_f Sv_Edicts_f; do
		if grep -qE " [Tt] $sym\$" <<<"$syms"; then
			echo "FAIL: $bin still defines $sym, which is private to sv_main_init.rs now" >&2
			exit 1
		fi
	done
	# slices G1 to G4: hwsv's alone
	# and slices H1 to H4c and I1
	for sym in "${hwents_symbols[@]}" "${hwdelta_symbols[@]}" "${hwinv_symbols[@]}" \
		"${hwplayers_symbols[@]}" "${hwuserinfo_symbols[@]}" "${hwfilter_symbols[@]}" \
		"${hwconnless_symbols[@]}" SVC_DirectConnect "${hwdrop_symbols[@]}" \
		"${hwframe_symbols[@]}" "${hwmaster_symbols[@]}"; do
		if [ "$bin" = hwsv ]; then want=1; else want=0; fi
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	# slice H2: the filterban cvar, data defined once in hwsv (the Rust's),
	# and StringToFilter private to the Rust
	if [ "$bin" = hwsv ]; then want=1; else want=0; fi
	n=$(grep -cE " [BbDd] filterban\$" <<<"$syms" || true)
	if [ "$n" -ne "$want" ]; then
		echo "FAIL: $bin: filterban has $n definitions, expected $want" >&2
		exit 1
	fi
	# and its Rust spelling, which only a mistaken #[no_mangle] would export
	for sym in StringToFilter string_to_filter; do
		if grep -qE " [Tt] $sym\$" <<<"$syms"; then
			echo "FAIL: $bin defines $sym, which is private to sv_main_hw.rs" >&2
			exit 1
		fi
	done
	# slice H3: the rcon_password cvar likewise, and the five handlers
	# private to the Rust
	n=$(grep -cE " [BbDd] rcon_password\$" <<<"$syms" || true)
	if [ "$n" -ne "$want" ]; then
		echo "FAIL: $bin: rcon_password has $n definitions, expected $want" >&2
		exit 1
	fi
	for sym in "${hwconnless_private[@]}" "${hwframe_private[@]}" "${hwmaster_private[@]}" \
		"${hwinit_private[@]}" "${hwconnless_private_rs[@]}" "${hwframe_private_rs[@]}" \
		"${hwmaster_private_rs[@]}" "${hwinit_private_rs[@]}"; do
		# grep -c, not -q: -q exits at the match, nm dies of SIGPIPE, and
		# pipefail turns the pipeline false, so a definition went unseen.
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne 0 ]; then
			echo "FAIL: $bin defines $sym, which is private to sv_main_hw.rs" >&2
			exit 1
		fi
	done
	# slice H4a: the four cvars likewise; SV_DropClient once in every binary
	# (hwsv's the Rust, the others Hexen II's host.c)
	for sym in "${hwdrop_cvars[@]}"; do
		n=$(grep -cE " [BbDd] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	n=$(grep -cE " [Tt] SV_DropClient\$" <<<"$syms" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: $bin: SV_DropClient has $n definitions, expected 1" >&2
		exit 1
	fi
	# E2 / slice E
	for sym in "${spawn_symbols[@]}"; do
		want=1
		[ "$bin" = hwsv ] && [ "$sym" = SV_PrintMapCheck ] && want=0
		n=$(grep -cE " [Tt] $sym\$" <<<"$syms" || true)
		if [ "$n" -ne "$want" ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected $want" >&2
			exit 1
		fi
	done
	echo "  $bin: each defined once$([ "$bin" = hwsv ] && echo ' (HexenWorld multicast), SV_Max* and the Hexen II entity updates absent' || echo ', the HexenWorld entity updates absent')"
done
# The binary names overlap. Check that hwsv owns its encoders in Rust
# alongside multicast, never via the Hexen II sound implementation.
syms=$(nm -g --defined-only "$engine_build/rust/hwsv/libengine_rs.a")
for sym in SV_Multicast SV_MulticastSpecific SV_StartRainEffect SvMulticastHw_TryStartSound \
		SvMain_TryStartSound "${sound_symbols[@]}"; do
	case "$sym" in SV_Max*|SV_StartSound|SvMain_TryStartSound) want=0 ;; *) want=1 ;; esac
	n=$(grep -cE " T $sym\$" <<<"$syms" || true)
	[ "$n" -eq "$want" ] || { echo "FAIL: hwsv archive: $sym has $n definitions, expected $want" >&2; exit 1; }
done
# #1135: the frame updates and send loop are hwsv's archive's (sv_send_hw.rs),
# and the HexenWorld sv_send.c object, which keeps the print functions,
# defines none of them.  Its statics are private to the Rust, so the binary
# has no symbol of those names either.
hwsend_symbols=(SV_FindModelNumbers SV_WriteClientdataToMessage SV_SendClientMessages SV_SendMessagesToAll)
hwsend_private=(SV_UpdateClientStats SV_SendClientDatagram ValidToShowName UpdatePIV
	SV_UpdateToReliableMessages SV_CleanupEnts)
for sym in "${hwsend_symbols[@]}"; do
	n=$(grep -cE " T $sym\$" <<<"$syms" || true)
	[ "$n" -eq 1 ] || { echo "FAIL: hwsv archive: $sym has $n definitions, expected 1" >&2; exit 1; }
done
objects=$(find "$engine_build" -path '*.dir/hexenworld/server/*' \( -name 'sv_send.c.o' -o -name 'sv_send.c.obj' \) | sort)
[ -n "$objects" ] || { echo "FAIL: no HexenWorld sv_send.c object in the build" >&2; exit 1; }
while IFS= read -r obj; do
	osyms=$(nm "$obj")
	for sym in "${hwsend_symbols[@]}" "${hwsend_private[@]}"; do
		n=$(grep -cE " [Tt] $sym\$" <<<"$osyms" || true)
		[ "$n" -eq 0 ] || { echo "FAIL: ${obj#"$engine_build"/} still defines $sym" >&2; exit 1; }
	done
done <<<"$objects"
bsyms=$(nm "$engine_build/bin/hwsv")
for sym in "${hwsend_private[@]}"; do
	n=$(grep -cE " [Tt] $sym\$" <<<"$bsyms" || true)
	[ "$n" -eq 0 ] || { echo "FAIL: hwsv defines $sym, which is private to sv_send_hw.rs" >&2; exit 1; }
done
echo "  hwsv: the frame updates and send loop are sv_send_hw.rs's alone"
# #1153/#1674: the Rust operations return a status to the C adapters.
# No sv_effect.c object is built; SV_ClearEffects stays private.
hweffect_symbols=(SvEffect_Send SvEffect_Parse SvEffect_ParseMulti SV_GetMultiEffectId SV_setseed
	SV_seedrand SvEffect_Save SvEffect_Load)
for sym in "${hweffect_symbols[@]}"; do
	n=$(grep -cE " T $sym\$" <<<"$syms" || true)
	[ "$n" -eq 1 ] || { echo "FAIL: hwsv archive: $sym has $n definitions, expected 1" >&2; exit 1; }
	n=$(grep -cE " [Tt] $sym\$" <<<"$bsyms" || true)
	[ "$n" -eq 1 ] || { echo "FAIL: hwsv has $n definitions of $sym, expected 1" >&2; exit 1; }
done
for sym in SV_SendEffect SV_ParseEffect SV_ParseMultiEffect SV_SaveEffects SV_LoadEffects; do
	n=$(grep -cE " T $sym\$" <<<"$syms" || true)
	[ "$n" -eq 0 ] || { echo "FAIL: hwsv archive defines C adapter $sym" >&2; exit 1; }
	n=$(grep -cE " [Tt] $sym\$" <<<"$bsyms" || true)
	[ "$n" -eq 1 ] || { echo "FAIL: hwsv has $n definitions of $sym, expected 1" >&2; exit 1; }
done
n=$(grep -cE " [Tt] SV_ClearEffects\$" <<<"$bsyms" || true)
[ "$n" -eq 0 ] || { echo "FAIL: hwsv defines SV_ClearEffects, which is private to sv_effect_hw.rs" >&2; exit 1; }
stray=$(find "$engine_build" -path '*.dir/hexenworld/server/*' \( -name 'sv_effect.c.o' -o -name 'sv_effect.c.obj' \) -print -quit)
[ -z "$stray" ] || { echo "FAIL: ${stray#"$engine_build"/} is built; sv_effect.c is sv_effect_hw.rs (#1153)" >&2; exit 1; }
echo "  hwsv: the effect slots and encoders are sv_effect_hw.rs's alone"
# #1151: the client commands and message execution are hwsv's archive's
# (sv_ucmd_hw.rs), and the HexenWorld sv_user.c object, which keeps
# sv_player, its cvars and the pmove area walk, defines none of them.  The
# commands were static there and are private to the Rust, so the binary has
# no symbol of those names either, in their C or their Rust spelling.
hwucmd_symbols=(SV_ExecuteUserCommand SV_ExecuteClientMessage SV_UserInit)
hwucmd_private=(SV_New_f SV_SoundlistChunks SV_Soundlist_f SV_ModellistChunks SV_Modellist_f
	SV_PreSpawn_f SV_Spawn_f SV_SpawnSpectator SV_Begin_f SV_NextDownload_f SV_BeginDownload_f
	SV_Say SV_Say_f SV_Say_Team_f SV_Pings_f SV_Kill_f SV_Drop_f SV_PTrack_f SV_Rate_f SV_Msg_f
	SV_SetInfo_f SV_ShowServerinfo_f new_f list_chunks soundlist_f modellist_f prespawn_f
	spawn_f spawn_spectator begin_f next_download_f begin_download_f say say_f say_team_f
	pings_f kill_f drop_f ptrack_f rate_f msg_f setinfo_f show_serverinfo_f)
for sym in "${hwucmd_symbols[@]}"; do
	n=$(grep -cE " T $sym\$" <<<"$syms" || true)
	[ "$n" -eq 1 ] || { echo "FAIL: hwsv archive: $sym has $n definitions, expected 1" >&2; exit 1; }
done
objects=$(find "$engine_build" -path '*.dir/hexenworld/server/*' \( -name 'sv_user.c.o' -o -name 'sv_user.c.obj' \) | sort)
[ -n "$objects" ] || { echo "FAIL: no HexenWorld sv_user.c object in the build" >&2; exit 1; }
while IFS= read -r obj; do
	osyms=$(nm "$obj")
	for sym in "${hwucmd_symbols[@]}" "${hwucmd_private[@]}"; do
		n=$(grep -cE " [Tt] $sym\$" <<<"$osyms" || true)
		[ "$n" -eq 0 ] || { echo "FAIL: ${obj#"$engine_build"/} still defines $sym" >&2; exit 1; }
	done
done <<<"$objects"
for sym in "${hwucmd_private[@]}"; do
	n=$(grep -cE " [Tt] $sym\$" <<<"$bsyms" || true)
	[ "$n" -eq 0 ] || { echo "FAIL: hwsv defines $sym, which is private to sv_ucmd_hw.rs" >&2; exit 1; }
done
echo "  hwsv: the client commands and message execution are sv_ucmd_hw.rs's alone"
# #1171: the operator commands are hwsv's archive's (sv_ccmds_hw.rs), and the
# HexenWorld sv_ccmds.c object, which keeps the cheats flag and the flood
# protection settings, defines none of them.  The commands were static
# there and are private to the Rust, so the binary has no symbol of those
# names either, in their C or their Rust spelling.
hwccmds_symbols=(SV_InitOperatorCommands)
hwccmds_private=(SV_SetMaster_f SV_Quit_f SV_Logfile_f SV_Fraglogfile_f SV_SetPlayer SV_God_f
	SV_Noclip_f SV_Give_f SV_Map_f SV_Kick_f SV_Smite_f SV_Status_f SV_ConSay_f SV_Heartbeat_f
	SV_Serverinfo_f SV_Localinfo_f SV_User_f SV_Gamedir SV_Gamedir_f SV_Floodprot_f
	SV_Floodprotmsg_f SV_Restart_f setmaster_f quit_f logfile_f fraglogfile_f set_player god_f
	noclip_f give_f map_f kick_f smite_f status_f consay_f heartbeat_f serverinfo_f localinfo_f
	user_f sv_gamedir gamedir_f floodprot_f floodprotmsg_f restart_f)
for sym in "${hwccmds_symbols[@]}"; do
	n=$(grep -cE " T $sym\$" <<<"$syms" || true)
	[ "$n" -eq 1 ] || { echo "FAIL: hwsv archive: $sym has $n definitions, expected 1" >&2; exit 1; }
done
objects=$(find "$engine_build" -path '*.dir/hexenworld/server/*' \( -name 'sv_ccmds.c.o' -o -name 'sv_ccmds.c.obj' \) | sort)
[ -n "$objects" ] || { echo "FAIL: no HexenWorld sv_ccmds.c object in the build" >&2; exit 1; }
while IFS= read -r obj; do
	osyms=$(nm "$obj")
	for sym in "${hwccmds_symbols[@]}" "${hwccmds_private[@]}"; do
		n=$(grep -cE " [Tt] $sym\$" <<<"$osyms" || true)
		[ "$n" -eq 0 ] || { echo "FAIL: ${obj#"$engine_build"/} still defines $sym" >&2; exit 1; }
	done
done <<<"$objects"
for sym in "${hwccmds_private[@]}"; do
	n=$(grep -cE " [Tt] $sym\$" <<<"$bsyms" || true)
	[ "$n" -eq 0 ] || { echo "FAIL: hwsv defines $sym, which is private to sv_ccmds_hw.rs" >&2; exit 1; }
done
echo "  hwsv: the operator commands are sv_ccmds_hw.rs's alone"
# Every Hexen II sv_main.c object -- the client's and h2ded's -- must define
# none of them now.  The pattern anchors on the object's own source directory
# (<target>.dir/hexen2/): a bare *hexen2* also matched hwsv's
# hexenworld/server/sv_main.c.o whenever the build tree sat under a path
# naming the repo (uhexen2), and hwsv's object is not a Hexen II one.
objects=$(find "$engine_build" -path '*.dir/hexen2/*' \( -name 'sv_main.c.o' -o -name 'sv_main.c.obj' \) | sort)
nobj=$(printf '%s\n' "$objects" | grep -c . || true)
if [ "$nobj" -lt 2 ]; then
	echo "FAIL: expected a Hexen II sv_main.c object per target (2), found $nobj" >&2
	exit 1
fi
while IFS= read -r obj; do
	syms=$(nm "$obj")
	for sym in "${sound_symbols[@]}" SV_SoundEntityFits "${ents_symbols[@]}" \
		SV_AddToFatPVS SV_FatPVS SV_EntityUpdateSize SV_EntityPriority \
		"${connect_symbols[@]}" "${inv_symbols[@]}" "${spawn_symbols[@]}" \
		SV_PrintMapChecklist SV_MapCheckThresh SV_MapCheckTitle \
		"${init_symbols[@]}" SV_Protocol_f Max_Edicts_f Sv_Edicts_f; do
		if grep -qE " [Tt] $sym\$" <<<"$syms"; then
			echo "FAIL: ${obj#"$engine_build"/} still defines $sym" >&2
			exit 1
		fi
	done
done <<<"$objects"
echo "  $nobj Hexen II sv_main.c object(s): none defines the ported functions"
# Slice G4 took the last of HexenWorld's sv_ents.c, so hwsv compiles none: an
# object of that name in the build means the file came back to the source
# list, with whatever it defines beside the Rust.  (sv_alpha_field_ofs,
# which it once defined, is check-rust-archives.sh's: once, in hwsv.)
objects=$(find "$engine_build" -path '*.dir/hexenworld/server/*' \( -name 'sv_ents.c.o' -o -name 'sv_ents.c.obj' \) | sort)
nobj=$(printf '%s\n' "$objects" | grep -c . || true)
if [ "$nobj" -ne 0 ]; then
	echo "FAIL: expected no HexenWorld sv_ents.c object, found $nobj:" >&2
	printf '  %s\n' "$objects" >&2
	exit 1
fi
[ ! -e "$root/engine/hexenworld/server/sv_ents.c" ] || {
	echo "FAIL: engine/hexenworld/server/sv_ents.c is back; its code is engine/rust/src/sv_ents_hw.rs" >&2
	exit 1
}
# Its formerly static functions are private to the Rust (or, for the MGNET
# arm's cardioid_rating, gone) in every binary.
for bin in hexenwail h2ded hwsv; do
	syms=$(nm "$engine_build/bin/$bin")
	for sym in SV_AddToFatPVS SV_EmitMissileUpdate SV_EmitRavenUpdate SV_WriteDelta \
		SV_WritePlayersToClient cardioid_rating; do
		if grep -qE " [Tt] $sym\$" <<<"$syms"; then
			echo "FAIL: $bin defines $sym, which is private to sv_ents_hw.rs or gone" >&2
			exit 1
		fi
	done
done
echo "  HexenWorld's sv_ents.c: no object in the build, none of its private functions in any binary"
# Slices H1 to I2: hwsv's own sv_main.c object (the one under
# hexenworld/server; it defines SV_Error, which is how it is told apart) must
# define none of the moved functions, nor StringToFilter, the filter list, or
# the filterban, rcon_password and H4a cvars (static there before, so local
# symbols are looked for too); since slice I2 it registers nothing, so it
# must reference none of the four H2 commands, filterban, rcon_password, the
# H4a cvars or SV_InitNet, and nothing SV_Init called; it must still
# reference SV_FinalMessage and SV_Shutdown (SV_Error calls them); must not
# reference what only the moved SV_ReadPackets and SV_Frame called
# (SV_SendBan, SV_FilterPacket, the H3 two, the H4a three, Master_Heartbeat),
# nor SV_DropClient or SVC_DirectConnect; and must define as global data
# sv_protocol (SV_Init sets it, SVC_DirectConnect reads it), master_adr,
# sv_logfile and sv_fraglogfile (the Rust slice I1 reads them), and
# host_hunklevel, host_initialized and the cvars sv_main_hw_target.c's I2
# table hands SV_InitLocal (uninitialised ones are common symbols under
# -fcommon).
objects=$(find "$engine_build" -path '*.dir/hexenworld/server/*' \( -name 'sv_main.c.o' -o -name 'sv_main.c.obj' \) | sort)
nobj=$(printf '%s\n' "$objects" | grep -c . || true)
if [ "$nobj" -ne 1 ]; then
	echo "FAIL: expected one HexenWorld sv_main.c object, found $nobj" >&2
	exit 1
fi
syms=$(nm "$objects")
defined=$(nm --defined-only "$objects")
grep -qE " T SV_Error\$" <<<"$syms" || {
	echo "FAIL: ${objects#"$engine_build"/} does not define SV_Error; is it HexenWorld's sv_main.c?" >&2
	exit 1
}
for sym in "${hwuserinfo_symbols[@]}" "${hwfilter_symbols[@]}" StringToFilter \
	filterban ipfilters numipfilters "${hwconnless_symbols[@]}" "${hwconnless_private[@]}" \
	rcon_password "${hwdrop_symbols[@]}" SV_DropClient "${hwdrop_cvars[@]}" SVC_DirectConnect \
	"${hwframe_symbols[@]}" "${hwframe_private[@]}" "${hwmaster_symbols[@]}" "${hwmaster_private[@]}" \
	SV_Init "${hwinit_private[@]}"; do
	if grep -qE " [A-Za-z] $sym\$" <<<"$defined"; then
		echo "FAIL: ${objects#"$engine_build"/} still defines $sym, which is sv_main_hw.rs's" >&2
		exit 1
	fi
done
for sym in SV_FinalMessage SV_Shutdown; do
	grep -qE " U $sym\$" <<<"$syms" || {
		echo "FAIL: ${objects#"$engine_build"/} does not reference $sym; SV_Error calls it" >&2
		exit 1
	}
done
for sym in SV_SendBan SV_FilterPacket "${hwconnless_symbols[@]}" "${hwdrop_symbols[@]}" \
	SV_DropClient SVC_DirectConnect Master_Heartbeat \
	SV_AddIP_f SV_RemoveIP_f SV_ListIP_f SV_WriteIP_f filterban rcon_password "${hwdrop_cvars[@]}" \
	SV_InitNet SV_BroadcastCommand Cvar_RegisterVariable Cvar_SetCallback Cmd_AddCommand \
	Memory_Init HuffInit Pmove_Init Cbuf_InsertText Cmd_StuffCmds_f Info_SetValueForStarKey; do
	if grep -qE " U $sym\$" <<<"$syms"; then
		echo "FAIL: ${objects#"$engine_build"/} references $sym; nothing left in it should call or register it" >&2
		exit 1
	fi
done
grep -qE " [BD] sv_protocol\$" <<<"$syms" || {
	echo "FAIL: ${objects#"$engine_build"/} does not define sv_protocol as global data, which the Rust SV_Init sets and SVC_DirectConnect reads" >&2
	exit 1
}
for sym in master_adr sv_logfile sv_fraglogfile host_hunklevel host_initialized \
	developer sv_mintic sv_maxtic sv_highchars sv_phs sv_namedistance \
	allow_download allow_download_skins allow_download_models allow_download_sounds \
	allow_download_maps fraglimit timelimit teamplay samelevel maxclients maxspectators \
	skill coop deathmatch randomclass damageScale shyRespawn spartanPrint meleeDamScale \
	manaScale tomeMode tomeRespawn w2Respawn altRespawn fixedLevel autoItems dmMode \
	easyFourth patternRunner spawn hostname sv_ce_scale sv_ce_max_size noexit; do
	grep -qE " [BCD] $sym\$" <<<"$syms" || {
		echo "FAIL: ${objects#"$engine_build"/} does not define $sym as global data, which the Rust slices I1 and I2 read" >&2
		exit 1
	}
done
echo "  HexenWorld's sv_main.c object: none of the slice H1 to I2 functions or storage; it references SV_FinalMessage and SV_Shutdown and nothing the moved init registered or called, nor what only the moved frame called, neither SV_DropClient nor SVC_DirectConnect, and defines sv_protocol, master_adr, sv_logfile, sv_fraglogfile, host_hunklevel, host_initialized and its cvars"
stray=$(find "$engine_build" -name 'sv_main_sound_*.c.o' -o -name 'sv_main_ents_*.c.o' -o -name 'sv_main_datagram_*.c.o' -o -name 'sv_main_connect_*.c.o' -o -name 'sv_main_inv_*.c.o' -o -name 'sv_main_spawn_*.c.o' -o -name 'sv_main_init_*.c.o' -o -name 'c_ref_init.c.o' -o -name 'init_harness.c.o' -o -name 'c_ref_ents.c.o' -o -name 'c_ref_connect.c.o' -o -name 'c_ref_inv.c.o' -o -name 'c_ref_spawn.c.o' -o -name 'inv_harness.c.o' -o -name 'spawn_harness.c.o' -o -name 'sv_ents_hw_g[0-9]*.c.o' -o -name 'c_ref_g[0-9]*.c.o' -o -name 'g[0-9]_harness.c.o' -o -name 'sv_main_hw_h[0-9]*.c.o' -o -name 'c_ref_h[0-9]*.c.o' -o -name 'h[0-9]*_harness.c.o' -o -name 'sv_main_hw_i[0-9]*.c.o' -o -name 'c_ref_i[0-9]*.c.o' -o -name 'i[0-9]*_harness.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray harness fixture object(s) in the engine build" >&2
	exit 1
}

if [ "$mode" = --symbols-only ]; then
	echo "PASS: sv-main engine checks"
	exit 0
fi
echo "PASS: Rust sv_main.c ports (the sound and particle messages and protocol"
echo "      limits, the entity updates, the client data and datagrams, connect and"
echo "      signon, the inventory and savegame helpers, the map spawn and its"
echo "      map_checks readout, the init and console commands) and HexenWorld's"
echo "      sv_ents.c fat PVS, packed updates, packet entities, inventory update and"
echo "      player and entity frame, and its sv_main.c scoreboard and userinfo"
echo "      functions, packet filtering, connectionless packet handlers, client"
echo "      drop and frame helpers, connection request, packet reader and frame,"
echo "      master heartbeat, final message, shutdown and network init, and server"
echo "      init -- each harness agrees with its"
echo "      C original, every line of it ran, each binary links each symbol once"
echo "      where it belongs and not elsewhere, no sv_main.c defines any of them,"
echo "      and hwsv compiles no sv_ents.c."

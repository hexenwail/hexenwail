// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for part of engine/hexenworld/server/sv_main.c, HexenWorld's
// server main program: the per-client scoreboard and userinfo functions
// (SV_CalcPing, SV_FullClientUpdate, SV_ExtractFromUserinfo), #469 slice H1;
// and its packet filtering (the addip, removeip, listip and writeip
// commands, SV_SendBan, SV_FilterPacket, the filter list and the filterban
// cvar), slice H2; and its connectionless packet handlers
// (SV_ConnectionlessPacket and the ping, status, log and rcon replies it
// dispatches to, SV_CheckLog and the rcon_password cvar), slice H3; and its
// client drop and the frame helpers around it (SV_DropClient,
// SV_CheckTimeouts, SV_GetConsoleCommands, SV_CheckVars and the timeout,
// zombietime, password and spectator_password cvars), slice H4a; its
// connection request (SVC_DirectConnect), slice H4b; its packet reader
// and server frame (SV_ReadPackets, SV_Frame), slice H4c; and its master
// heartbeat, final message, shutdown and network init (Master_Heartbeat,
// Master_Shutdown, SV_FinalMessage, SV_Shutdown, SV_InitNet), slice I1; and
// its server init (SV_Init, SV_InitLocal, SV_Callback_Serverinfo), slice
// I2, the last of the file's functions but SV_Error, which is variadic and
// stays C.  Of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_FullClientUpdate writes one client's scoreboard to a sizebuf: its
// frags, class and level (svc_updatedminfo), in siege the time and frag
// limits, its team, the two loss counts and the server time, then its ping
// (SV_CalcPing: the mean of the frames' ping times, in milliseconds), how
// long it has been connected, and its userinfo with the `_' keys (the
// passwords) removed.  sv_main.c's SV_DropClient, sv_send_hw.rs's
// SV_UpdateToReliableMessages and sv_user.c's SV_Spawn_f call it.
// SV_ExtractFromUserinfo pulls the name, rate, player class and message
// level out of a client's userinfo after a connect (SVC_DirectConnect) or a
// setinfo (sv_user.c), trimming the name, renaming "console" and the empty
// name to "unnamed", and prefixing "(1)", "(2)" ... until the name is no
// other spawned client's.  The C originals moved verbatim into
// engine/rust/sv_main_hw/tests/sv_main_hw_h1.c, and the differential harness
// beside it holds this module to them byte for byte.
//
// HexenWorld only: hwsv alone links the sv_main_hw feature.  Hexen II's
// server has none of these functions.
//
// INTERFACE
//
// The three keep their server.h prototypes and are exported under their C
// names: sv_main.c's SV_DropClient and SVC_Status, sv_send.c, sv_user.c and
// sv_ccmds.c call them, and so does the slice harness.
//
// LAYOUTS
//
// The client_t, client_frame_t, edict_t and entvars_t members, the widths of
// name and userinfo, sizeof (client_t), the svc numbers and the other header
// constants come from engine/rust/sv_main_hw_target.c, compiled with hwsv's
// headers; so do svs.clients, realtime, sv.time, dmMode.integer,
// SV_PROGS_HAVE_SIEGE, timelimit.value, fraglimit.value and the two loss
// counts, read at call time.  Info_ValueForKey, Info_SetValueForKey and
// Info_RemovePrefixedKeys are info_str.rs's, the MSG_Write* functions
// msg_io.rs's, and q_strlcpy, q_strcasecmp, q_snprintf, sprintf, atoi, ceil,
// strcmp and strlen the engine's and the C library's, called as the C calls
// them.
//
// C SEMANTICS KEPT
//
//   * SV_CalcPing sums the positive ping times in float, in frame order,
//     divides by the count converted to float, multiplies by 1000 in float
//     and returns that through `(int)', cvttss2si (cvt_c): NaN or past the
//     int range is INT_MIN.  A NaN ping time is not > 0 and is skipped; an
//     infinite one makes the mean infinite (INT_MIN).  No positive frame is
//     9999.
//   * SV_FullClientUpdate: the slot is the client's index in svs.clients.
//     `playerclass << 5' wraps as GCC's int shift does, and `(int)
//     v.level & 31' converts through cvt_c.  In siege (dmMode DM_SIEGE and
//     progs that have the siege globals) the limits go out as `(int)
//     ceil(value)', the float widened to double and ceil'd by the C
//     library, then cvttsd2si (cvt_c_f64); the two loss counts are floats
//     passed to MSG_WriteByte's int, cvttss2si; sv.time is narrowed to float
//     for MSG_WriteFloat.  The ping is SV_CalcPing's int, written as a short
//     (its low 16 bits), and `realtime - connection_started' is a double
//     difference narrowed to float.  The userinfo is copied whole and
//     Info_RemovePrefixedKeys drops every key starting `_' from the copy.
//   * SV_ExtractFromUserinfo makes every Info_ValueForKey call the C makes,
//     in its order: the function rotates four static buffers, so the calls,
//     and what they leave in the buffers, are part of the behaviour.  The
//     name is copied into an 80-byte buffer (longer
//     names truncate there), its leading spaces are dropped only when
//     something follows them, and its trailing spaces are dropped down to
//     the first character, so a name of spaces becomes one space.  A
//     trimmed name that differs is written back (Info_SetValueForKey, which
//     refuses a value of 64 characters or more and leaves the old one); then
//     an empty name or "console" in any case becomes "unnamed".
//   * The name has every `"' dropped before the trim (#679, below).
//   * The duplicate check walks the spawned and connecting clients other
//     than this one (#688: the C walked the spawned ones only, so two
//     clients joining under one name before either spawned both kept it),
//     comparing with q_strcasecmp the name as client_t's name will hold it:
//     the userinfo's, put through Info_SetValueForStarKey's byte filter less
//     every `"', in sizeof (name) - 1 bytes; on a match the name is rewritten
//     as q_snprintf's "(%d)%-.40s" into sizeof (name) bytes, dupc counting
//     from 1, after stripping a "(n)" or "(nn)" prefix, whose bytes are read
//     only while the name has not ended.  The rename goes into the userinfo
//     (Info_SetValueForKey) and the next pass tests the rename itself,
//     stored or not, until no spawned client has it; that name is the
//     client's.
//
// #679, A CHANGE FROM sv_main.c AS IT SHIPPED
//
//   The C retried the userinfo's name, compared it whole, and read val[2]
//   and val[3] past a short name's end.  When Info_SetValueForKey refused
//   the rename (a `"' in the name, or no room left, which also drops the
//   key) the name stayed a duplicate and the loop never ended: two
//   connect packets from any address hung hwsv (tools/hw-dupname-check.py
//   reproduces it against a real server).  The prefix read copied stale
//   bytes of an earlier Info_ValueForKey value into the new name, and two
//   names differing only past byte 31 both passed and were stored the same.
//   Now every rename is a "(n)" no earlier pass tried, at most
//   max_clients - 1 other clients hold a name, and so the loop ends within
//   max_clients renames; the `"' is dropped and the setter's byte filter
//   applied up front, so a rename is never refused for its bytes and, when
//   stored, is byte for byte client_t's name (the harness checks both).  The harness's C fixture,
//   sv_main_hw_h1.c, carries the same change and the Rust is held to it.
//   * rate: atoi, clamped to 500..10000, `1.0 / i' in double.  playerclass:
//     atoi; above CLASS_DEMON outside siege (or without the siege progs)
//     becomes CLASS_PALADIN; below 0, above MAX_PLAYER_CLASS, or
//     CLASS_DEMON without the portals pack becomes 0.  It is stored in
//     v.next_playerclass as a float and in client_t's next_playerclass as
//     that float converted back (cvt_c), the C's chained assignment.  When
//     v.health is above 0 the userinfo's playerclass is rewritten from the
//     client's current playerclass (not the next one), with sprintf's "%d".
//     msg: atoi.
//   * Undefined in the C and unreachable, and the port gives what GCC on x86
//     gives: the float-to-int conversions of NaN or of values past the int
//     range (INT_MIN), fed by the harness; `playerclass << 5' of a negative
//     or large class (wrapping).
//   * The engine compiles the C with -O2 -ffast-math; this port follows the
//     source in IEEE arithmetic, as the earlier slices do.  The two part
//     only where the C is undefined or meets a NaN or an infinity:
//     run_h1_harness.sh counts, over 200,000 cases, a NaN health, which the
//     engine's build of SV_ExtractFromUserinfo takes for alive, and in
//     SV_FullClientUpdate the conversions of NaN, the infinities and finite
//     floats past the int range (a limit of 3e9 goes out as 1 there and as
//     0, INT_MIN's low byte, here).  With every input finite and every
//     conversion in range, none.
//
// DEPARTURES FROM THE C, in undefined behaviour only
//
//   * An empty name: the C's trailing-space loop starts at `newname +
//     strlen(newname) - 1', one byte before the buffer, and reads it.  If
//     that stack byte is not a space the loop stops at once and `p[1] = 0'
//     rewrites the empty string's own terminator: no change.  The port makes
//     no change.  Had the byte been a space, the C would have walked further
//     down the stack and written a 0 there; the port does not.
//   * SV_FullClientUpdate strcpy's the userinfo into a MAX_INFO_STRING buffer.
//     Every Info_* writer keeps it terminated inside its MAX_INFO_STRING
//     bytes; one that was not would have run the strcpy past both arrays.
//     The port copies at most MAX_INFO_STRING - 1 bytes and terminates.
//
// SLICE H2: PACKET FILTERING
//
// The server keeps a list of up to 1024 address filters, each a mask and a
// compare value over the four bytes of an IPv4 address.  The addip console
// command (SV_AddIP_f) adds one, written in dot form, where an unspecified
// or zero byte matches anything: "addip 192.0.2" filters that whole class C
// network.  removeip (SV_RemoveIP_f) removes a filter written the same way,
// listip (SV_ListIP_f) prints the list, and writeip (SV_WriteIP_f) writes it
// as addip commands to listip.cfg in the user directory.  SV_ReadPackets
// asks SV_FilterPacket about each packet's sender: with filterban 1 (the
// default) a sender that matches a filter is refused, with filterban 0 only
// a sender that matches one is let in; a refused sender gets SV_SendBan's
// "banned." print.  The C originals moved verbatim into
// engine/rust/sv_main_hw/tests/sv_main_hw_h2.c, with the comment that
// documents the commands.
//
// INTERFACE (H2)
//
// The six were static in sv_main.c and keep their C names, exported for its
// two callers: SV_InitLocal registers the four commands by pointer and the
// filterban cvar by address, and SV_ReadPackets calls SV_FilterPacket and
// SV_SendBan.  (Both callers are this module's since slices H4c and I2; the
// four commands stay exported for the slice harnesses, and filterban for
// sv_main_hw_target.c's I2 table, which hands SV_InitLocal its address.)
// StringToFilter is private here, as it was static there.  The filter list
// and its count are private statics; the cvar is the exported `filterban',
// a cvar_t as the C's was, which SV_InitLocal registers.  net_from comes
// through engine/rust/sv_main_hw_target.c; Cmd_Argv, FS_MakePath and
// HWNET_SendPacket (net_udp_hw.rs)
// are the engine's, and CON_Printf (Con_Printf's function), Sys_fopen,
// atoi, fprintf and fclose are called as the C calls them: the variadic
// ones stay C.  Three test hooks let the differential harness read and seed
// the list (SvMainHw_TestIpFilters, SvMainHw_TestNumIpFilters,
// SvMainHw_TestMaxIpFilters).
//
// C SEMANTICS KEPT (H2)
//
//   * StringToFilter: each of up to four groups must start with a digit, or
//     the address is refused with "Bad filter address: %s", printing the
//     rest of the string from where it failed, and nothing is stored.  A
//     group is atoi of its digits, kept as its low byte (256 is 0, 257 is
//     1), and a byte that is not 0 gets a 255 mask byte, so "0" in any
//     position matches anything.  atoi of a number past the int range is
//     undefined in C; glibc's is (int) strtol, the long's low 32 bits, and
//     LONG_MAX's (low byte 255) past the long range.  The port calls the
//     same C library atoi, so the two agree there too, and the harness
//     feeds such groups.  After a group, the string may end, or
//     any one character (not only `.') is skipped; whatever follows the
//     fourth group is ignored.  The mask and compare are the bytes in
//     address order, stored as an unsigned int in the machine's order.
//   * addip takes the first filter whose compare is 0xffffffff as a free
//     slot, so a filter for 255.255.255.255 is overwritten by the next
//     addip.  Otherwise it appends, refusing with "IP filter list is full"
//     at 1024.  A refused address still takes the slot: its compare becomes
//     0xffffffff and its mask stays what the slot held (zero at start, or a
//     filter removeip copied down and left behind past the end).
//   * removeip removes the first filter with the same mask and compare,
//     shifting the rest down and leaving the old last entry past the end,
//     and prints "Removed."; otherwise "Didn't find %s.", calling Cmd_Argv
//     again.  A bad address prints only StringToFilter's complaint.
//   * listip prints "Filter list:" and each compare's bytes as "%3i" in
//     address order; writeip prints "Writing %s." with FS_MakePath's name,
//     opens it "wb" with Sys_fopen (printing "Couldn't open %s" when that
//     fails), writes "addip %i.%i.%i.%i" for each, and closes it.  Neither
//     shows a mask: a filter's zero bytes are its wildcards.
//   * SV_FilterPacket reads net_from's four bytes as an unsigned int in
//     machine order and returns filterban.integer (the int as it stands,
//     not 0 or 1) at the first filter the masked address equals, and
//     !filterban.integer when none does.  The free slots stay in the list,
//     so a sender whose masked address is 0xffffffff matches one.
//   * SV_SendBan sends net_from the 15 bytes 0xff 0xff 0xff 0xff A2C_PRINT
//     "\nbanned.\n" and a NUL.  The C sends them from a static array, the
//     port from the stack; NET_SendPacket only reads them.
//   * No float arithmetic: the engine's -ffast-math has nothing to change,
//     and run_h2_harness.sh requires its build of the C to differ from the
//     IEEE build in no case (it differs in none of 200,000).
//
// DEPARTURE FROM THE C, in undefined behaviour only (H2)
//
//   * StringToFilter copies each group of digits into `char num[128]' with
//     no bound and atoi's the copy, so a group of 128 digits or more writes
//     past the array, on the stack, from the console or over rcon.  The port
//     calls atoi on the group where it stands in the string: for a group of
//     127 digits or fewer that reads the same digits and gives the same int
//     (atoi stops at the first character that is not a digit, as the copy's
//     NUL stopped it), and a longer group gets the value of all its digits,
//     with nothing written anywhere.  The harness holds every group of up
//     to 127 digits byte for byte to the C, and a longer one to what the C
//     gives for the same group's low byte written short.
//
// SLICE H3: CONNECTIONLESS PACKETS
//
// A packet whose first four bytes are 0xff is not a game channel's.
// SV_ReadPackets hands it to SV_ConnectionlessPacket, which reads its first
// line, tokenizes it and answers by the first token: "ping", or A2A_PING
// alone, gets an A2A_ACK byte back (SVC_Ping); A2A_ACK alone is printed; a
// first token starting with A2S_ECHO gets the whole packet sent back;
// "status" gets the serverinfo and a line for each connected or spawned
// player who is not a spectator (SVC_Status); "log" gets the last fraglog
// buffer, or an A2A_NACK when the sender names that sequence already or no
// fraglog file is open (SVC_Log); "connect" goes to SVC_DirectConnect
// (slice H4b, below); "rcon" runs the rest of the line as a console command
// when the second token is rcon_password (Rcon_Validate,
// SVC_RemoteCommand); anything else is printed as a bad packet.  The status, log refusal and rcon replies
// go back through the server's packet redirect.  SV_CheckLog, called each
// frame, swaps the two fraglog buffers.  The C originals moved verbatim into
// engine/rust/sv_main_hw/tests/sv_main_hw_h3.c.
//
// INTERFACE (H3)
//
// The seven were static in sv_main.c.  SV_ConnectionlessPacket (called by
// SV_ReadPackets) and SV_CheckLog (by SV_Frame) are exported under their C
// names, and sv_main.c declares them itself; the other five are private
// here.  rcon_password is an exported cvar_t, as the C's was, which
// SV_InitLocal registers.  SVC_DirectConnect, called for "connect", reads the
// tokens SV_ConnectionlessPacket made; it stayed in sv_main.c until slice
// H4b, which moved it here.  net_message, svs (through the facts' offsets)
// and sv_fraglogfile come through engine/rust/sv_main_hw_target.c.
// Transport and channel calls use the Rust entry points directly; the
// variadic CON_Printf and q_snprintf stay C.
//
// None of the seven depends on the tokenizer or the redirect in a way the
// differential harness cannot see: each reads the tokens only through
// Cmd_Argc and Cmd_Argv and touches the redirect only through
// SV_BeginRedirect and SV_EndRedirect, so the harness gives both sides the
// same recording stubs (a copy of the engine's tokenizer, a redirect flag
// that tags every console line) and compares the calls in order.  What it
// cannot test is those callees themselves, which are not moved.
//
// C SEMANTICS KEPT (H3)
//
//   * The first token's bytes are read as the C's signed char.  A2A_PING
//     and A2A_ACK match only as the whole token or followed by a newline,
//     which the engine's tokenizer never leaves in a token (the line ends at
//     the first newline) but which the C tests and so does the port;
//     A2S_ECHO matches any token starting with it ("getinfo" is an echo),
//     and the echo is net_message's own buffer, cursize bytes of it, the
//     header included.  "ping" is tested before A2A_ACK and the echo; the
//     words are compared case-sensitively with strcmp.
//   * SVC_Status tokenizes "status" again before it prints (the C does,
//     clobbering the packet's tokens; nothing reads them after), and opens
//     the RD_PACKET redirect.  A player's line reads topcolor and
//     bottomcolor (atoi) before SV_CalcPing and skin last, and its minutes
//     are `(int)(realtime - connection_started)/60': the conversion first
//     (cvt_c_f64: NaN or past the int range is INT_MIN, and INT_MIN/60 is
//     -35791394), then the int division.
//   * SVC_Log takes a sequence only from exactly two tokens; any other count
//     is -1.  It NACKs when that equals logsequence-1 (wrapping, so INT_MIN's
//     predecessor is INT_MAX) or when sv_fraglogfile is NULL; otherwise it
//     prints "sending log" as a developer line and sends "stdlog %i\n" and
//     log_buf[(logsequence-1)&1], cut to MAX_DATAGRAM+64-1 bytes by
//     q_snprintf and q_strlcat, with its NUL.  q_strlcat reads the buffer to
//     its first NUL: log_buf[0] with none runs on into log_buf[1], as in the
//     C.  In the engine only PF_logfrag (h2shared/pr_cmds.c) writes them,
//     with SZ_Print, which keeps the text NUL-terminated inside the buffer,
//     so the read stops there; the harness feeds the unterminated buffer
//     anyway.
//   * SV_CheckLog swaps when the current buffer's cursize is above 4096 or
//     when `realtime - logtime > 600' (double; false for NaN) and cursize is
//     not 0: logtime takes realtime, logsequence goes up by one (wrapping at
//     INT_MAX, undefined in the C and wrapping as GCC compiles it), the new
//     buffer's cursize becomes 0, and the sequence is printed.  The buffers
//     are MAX_DATAGRAM (1400) bytes, so above 4096 cannot happen in the
//     engine; the harness feeds it anyway.
//   * Rcon_Validate refuses when rcon_password is empty, without reading
//     Cmd_Argv(1), and otherwise compares the whole of Cmd_Argv(1) with
//     strcmp, as the C does (which is not constant-time).  Both rcon replies
//     print the sender and `net_message.data + 4' with %s to the console
//     before the redirect opens; the command is tokens 2 on, each followed
//     by a space, q_strlcat'd into 1024 bytes (so cut at 1023), run as
//     src_command, all of the console's commands open to it, inside the
//     redirect, which SV_EndRedirect closes on both paths.
//   * `net_message.data + 4' is not always a terminated string, here or in
//     the C.  The engine's message buffer (net_udp_hw.rs, MAX_UDP_PACKET
//     bytes) is never NUL-terminated after a packet: the %s prints the
//     packet past its first line and past its end, through whatever bytes
//     earlier, longer packets left, to the first 0.  The buffer starts
//     zeroed, so a 0 is there unless some packet filled all of it with
//     non-zero bytes; an uncompressed packet reaches at most MAX_UDP_PACKET
//     - 2 bytes, but a Huffman-coded one may decode to all MAX_UDP_PACKET,
//     and after such a packet the print reads past the end of the buffer
//     (undefined, in the C and here).  The port passes the same pointer to
//     the same CON_Printf, so the two print the same bytes; the harness
//     ends its buffer with a NUL no packet reaches and feeds stale tails up
//     to it.  The line goes to the server's console and log, not to the
//     sender, and it holds the rcon password as typed.
//   * SVC_Ping's reply byte and SVC_Log's buffer are on the stack, as in
//     the C; NET_SendPacket only reads them.
//   * The engine compiles the C with -O2 -ffast-math; this port follows the
//     source in IEEE arithmetic.  The two could part only at SV_CheckLog's
//     comparison and SVC_Status's conversion of a NaN, an infinity or a
//     difference past the int range; run_h3_harness.sh counts the cases
//     where the engine's build differs from the IEEE one (0 of 200,000,
//     21,559 of them with such times) and fails on any with every time
//     finite and in range.
//
// DEPARTURES FROM THE C (H3): none.
//
// SLICE H4a: THE CLIENT DROP AND THE FRAME HELPERS
//
// SV_DropClient takes a client off the server: it queues svc_disconnect on
// the client's reliable channel, runs the progs' ClientDisconnect for a
// spawned player (SpectatorDisconnect for a spawned spectator, when the
// progs have one; ClientDisconnect for an unspawned client holding a siege
// puzzle piece, so the piece is left behind), prints the removal, closes a
// download, leaves the slot a zombie stamped with realtime, clears its
// frags, name and userinfo, and sends everyone its emptied scoreboard.
// sv_user.c (drop and the flood kicks), sv_ccmds.c (kick), sv_send.c
// (overflowed clients), SVC_DirectConnect (a reconnect) and SV_CheckTimeouts
// call it.  SV_CheckTimeouts, each frame, drops a connected or spawned
// client no packet has come from in `timeout' seconds (65) and frees a
// zombie after `zombietime' seconds (2).  SV_GetConsoleCommands passes each
// line typed at the server's terminal to the command buffer.  SV_CheckVars
// rewrites svs.info's needpass (1 for a game password, 2 for a spectator
// one, both or neither) when either password cvar has changed.  The C
// originals moved verbatim into engine/rust/sv_main_hw/tests/sv_main_hw_h4a.c.
//
// INTERFACE (H4a)
//
// SV_DropClient keeps its server.h prototype and its C name.  The other
// three were static and are exported under their C names for SV_Frame,
// which sv_main.c declares itself.  The four cvars were static and are
// exported cvar_t's, as filterban and rcon_password are: SV_InitLocal
// registers them, and SVC_DirectConnect (slice H4b) reads password and
// spectator_password.  (The Rust names the two PASSWORD and
// SPECTATOR_PASSWORD and exports them under the C names, because
// Rcon_Validate has a local called password.)  sv.edicts, &sv.reliable_datagram,
// sv_globals.self, *sv_globals.ClientDisconnect and SpectatorDisconnect come
// through engine/rust/sv_main_hw_target.c, the last two read at call time.
// msg_io.rs's MSG_WriteByte, info_str.rs's Info_SetValueForKey and
// SV_FullClientUpdate above are this crate's; PR_ExecuteProgram,
// PR_GetString, Sys_ConsoleInput, Cbuf_AddText and fclose are extern "C"
// calls, and the variadic CON_Printf, SV_BroadcastPrintf and va stay C.
//
// SV_DropClient runs QuakeC through PR_ExecuteProgram, and what the progs
// do there is not this code.  Its contract with them is which function it
// runs under which self, and that it reads the client's spectator flag,
// name, download and edict after they return; the differential harness
// records each PR_ExecuteProgram call with self as it stands, and its stub
// then changes those fields (and the timeout and zombietime cvars, as the
// progs' cvar_set can) in some cases, so a port that read them early would
// differ.  The progs themselves are not run, on either side.
//
// C SEMANTICS KEPT (H4a)
//
//   * SV_DropClient writes svc_disconnect first, before any test, so even a
//     zombie or a free slot gets one (and an overflowing channel is cleared
//     and marked overflowed by SZ_GetSpace, as the channel allows).  Only
//     state == cs_spawned runs a disconnect function: spectator 0 runs
//     ClientDisconnect, any other spectator value runs SpectatorDisconnect
//     when it is not 0, and nothing otherwise.  Any other state (zombie,
//     free, connected, or a value outside the enum) runs ClientDisconnect
//     only in siege with the siege progs and a non-empty
//     PR_GetString(v.puzzle_inv1), printing why first.  self is
//     EDICT_TO_PROG(edict): the byte difference from sv.edicts, truncated to
//     int as GCC converts a ptrdiff_t.  The function number is read after
//     self is written; SpectatorDisconnect is read twice, as the C does.
//   * After the progs return, the spectator flag is read again for the
//     "Spectator %s removed" or "Client %s removed" line, and the download,
//     closed with fclose and cleared when not NULL.  Then state becomes
//     cs_zombie, connection_started realtime, old_frags 0, the edict's frags
//     0.0, name[0] 0 (the rest of the name stays) and all of userinfo 0, and
//     SV_FullClientUpdate writes the client to sv.reliable_datagram.
//   * SV_CheckTimeouts computes droptime once, as `float droptime =
//     realtime - timeout.value': timeout.value widened to double, the
//     difference in double, narrowed to float (round to nearest, an
//     infinity past FLT_MAX).  A connected or spawned client whose
//     netchan.last_received, a float, is below it (false for NaN) is
//     announced to everyone at PRINT_HIGH, dropped, and set cs_free at once
//     (no zombie time).  Then, in the same pass and on the state as it now
//     stands, a zombie whose `realtime - connection_started' (double) is
//     above zombietime.value (widened) is freed; zombietime.value is read
//     for each zombie, so a progs cvar_set during an earlier drop counts, as
//     in the C.  Both tests are strict.
//   * SV_GetConsoleCommands passes every non-NULL line, the empty one too,
//     until Sys_ConsoleInput returns NULL.
//   * SV_CheckVars returns at once unless CVAR_CHANGED is set in either
//     password's flags; otherwise it clears that bit in both, counts a
//     password as set when it is not empty and not "none" by strcmp (so
//     "NONE" is a password here, while SVC_DirectConnect's q_strcasecmp
//     takes it for none), prints "Updated needpass.", and sets needpass to
//     va("%i", v) or removes it (the empty value) with Info_SetValueForKey
//     at MAX_SERVERINFO_STRING, which refuses a value that would not fit
//     and says so.
//   * The engine compiles the C with -O2 -ffast-math; this port follows the
//     source in IEEE arithmetic.  The two could part only at
//     SV_CheckTimeouts' two comparisons of a NaN or an infinity (and a
//     droptime narrowed past FLT_MAX); run_h4a_harness.sh counts the cases
//     where the engine's build differs from the IEEE one (0 of 200,000,
//     61,151 of them with such times: GCC compiles both comparisons as
//     comis and jbe, false for NaN either way) and fails on any with every
//     time finite and in range.
//
// DEPARTURES FROM THE C (H4a): none.  Undefined behaviour, none reached by
// the port that the C does not reach the same way: EDICT_TO_PROG of an
// edict outside sv.edicts' allocation (never, in the engine) is a pointer
// subtraction the C leaves undefined; both compute it as the address
// difference.
//
// SLICE H4b: THE CONNECTION REQUEST
//
// A client asks to join with the connectionless "connect <qport> <userinfo>";
// SV_ConnectionlessPacket hands it to SVC_DirectConnect.  It copies the
// userinfo token into a 1024-byte buffer and checks a password: with a
// `spectator' key that is neither empty nor "0" the client wants to watch,
// and the key's value must be spectator_password (then `*spectator' is set
// to 1 and the key removed); otherwise the `password' key's value must be
// password (and the key is removed).  A password cvar that is empty or
// "none" in any case lets anyone in.  A refusal prints to the console and
// sends the client an A2C_PRINT.  Past the password it takes the next user
// id and builds the new client_t: zeroed, with that id, the qport as
// portals, and the userinfo (high and control characters dropped when
// sv_highchars is 0).  A client already on the server from the same address
// and port is dropped (a reconnect).  Then the players and spectators are
// counted against maxclients and maxspectators, which are clamped first, and
// a full server refuses.  Otherwise the first free slot gets the new client:
// its protocol (sv_protocol when -protocol set it, else from the userinfo's
// `*cap': "A" PROTOCOL_VERSION_HEXENWAIL_1, "c" PROTOCOL_VERSION_EXT, else
// PROTOCOL_VERSION), the S2C_CONNECTION reply, its channel, cs_connected,
// its datagram, the spectator flag, a cleared edict, its name, rate and
// classes (SV_ExtractFromUserinfo), the flood counters and the spawn parms
// from the progs' SetNewParms.  The C original moved verbatim into
// engine/rust/sv_main_hw/tests/sv_main_hw_h4b.c.
//
// INTERFACE (H4b)
//
// SVC_DirectConnect keeps its C name, exported as sv_main.c exported it for
// slice H3; SV_ConnectionlessPacket above now calls it in the crate.
// sv_main.c's sv_protocol, which SV_Init sets and which was static there,
// is a plain global now and comes through engine/rust/sv_main_hw_target.c,
// with sv_highchars.integer, the maxclients and maxspectators cvars,
// *sv_globals.SetNewParms and sv_globals.parm, all read at call time.  The
// function-local `static int userid' is the private static USERID, and the
// 314 KB `client_t temp' on the C's stack is CLIENT_TEMP_BUF, a private
// static of 1 MB (a byte buffer client_size of which is used; the harness
// checks sizeof (client_t) fits). Replies are a one-byte opcode followed
// by an optional, unterminated byte string.
//
// The progs run once here, SetNewParms, and once more inside SV_DropClient
// on a reconnect.  The contract with them is which function runs under
// which self, and that the spawn parms, the spectator flag and the name are
// read after SetNewParms returns, and the client count, the limits and the
// free slot after the reconnect's disconnect function returns.  The
// differential harness's PR_ExecuteProgram stub changes each of those in
// some cases (it moves sv_globals.parm, flips the new client's spectator
// flag or renames it; frees a client, takes a free slot, flips a client's
// spectator flag or moves the limits), so a port that read any of them
// early would differ.
//
// C SEMANTICS KEPT (H4b)
//
//   * The userinfo token is cut to 1023 bytes.  The spectator test is the
//     `spectator' value's first byte and strcmp with "0"; the passwords are
//     "none" by q_strcasecmp (so "NONE" is none here, though SV_CheckVars
//     counts it as a password) and compared with the value by strcmp.  The
//     spectator refusal and the password refusal print the sender from
//     net_from itself; everything after them uses the copy of net_from taken
//     past the password test.  `*spectator' is set with MAX_INFO_STRING as
//     the limit though the buffer is 1024 bytes, so a long userinfo refuses
//     it ("Info string length exceeded") and the client still joins as a
//     spectator, the key removed either way.
//   * The id is taken (wrapping past INT_MAX, which the C leaves undefined)
//     before the server-full and slot tests, so a refused client uses one.
//     The qport is atoi of Cmd_Argv(1), read after Cmd_Argv(2).
//   * With sv_highchars 0 the stored userinfo keeps the bytes 32 to 127
//     (DEL among them) of the token, up to 195 of them; otherwise it is the
//     token cut to 195 bytes, possibly inside a key.  The password tests and
//     `*cap' read the whole token, not the stored copy.
//   * The reconnect test skips free slots only, so a zombie from the same
//     address and port is dropped again, and stops at the first match.  It
//     runs before the server-full test, so a reconnect that is then refused
//     has still dropped the old client.
//   * Every client not free counts, zombies and states outside the enum
//     too: as a spectator for any spectator value but 0.  The count is made
//     after the drop and its progs.
//   * The limits: maxclients above MAX_CLIENTS is set to MAX_CLIENTS, then
//     maxspectators likewise, both with Cvar_SetValueQuick; then, when their
//     sum is above MAX_CLIENTS, maxspectators is set to `MAX_CLIENTS -
//     maxspectators + maxclients', which subtracts maxspectators where
//     maxclients was meant: 8 and 30 become 8 and 10, 32 and 32 stay 64,
//     and 20 and 20 raise maxspectators to 32.  The sum and the new value
//     wrap as GCC computes them (undefined in the C past the int range,
//     which only a console-set limit near INT_MIN or INT_MAX reaches; the
//     harness feeds those).  The int is converted to float for
//     Cvar_SetValueQuick.  A spectator is refused when the spectators are
//     at maxspectators or more, a player when the players are at maxclients
//     or more, each limit read as it stands after the clamps.
//   * The new client is the first free slot; none ("WARNING: miscounted
//     available clients", when zombies hold the slots the count left room
//     for) refuses without a reply.  The slot gets every byte of the zeroed
//     temp, then the protocol, the S2C_CONNECTION print to the copy, its
//     edict number (slot + 1), Netchan_Setup with the copy, cs_connected,
//     SZ_Init of its datagram with allowoverflow, the spectator flag (1 or
//     0), EDICT_NUM and ED_ClearEdict, SV_ExtractFromUserinfo, the flood
//     counters (0 again), SetNewParms, NUM_SPAWN_PARMS parms copied as their
//     bit patterns (parm3 is a string_t among the floats; the C's float load
//     and store moves any pattern unchanged), and the announcement, which
//     reads the spectator flag and name after the progs: "Spectator %s
//     connected" to the console, "Client %s connected" as a developer line.
//   * `*cap' matches "A" or "c" anywhere in the value (strstr), "A" first;
//     a nonzero sv_protocol wins over it, whatever its value.
//   * No float arithmetic: run_h4b_harness.sh requires the engine's -O2
//     -ffast-math build of the C to differ from the IEEE build in no case
//     (it differs in none of 200,000).
//
// DEPARTURES FROM THE C (H4b): none.  The temp is a static rather than a
// stack object, which nothing observes (the function is not reentrant).
// Undefined behaviour: the id's increment past INT_MAX and the limits' sum
// and new value past the int range, which both compute wrapping.
//
// A FLAW BELOW THIS SLICE, kept: the userinfo token reaches
// Info_ValueForKey and Info_RemoveKey (info_str.rs, as info_str.c), whose
// key and value buffers are 512 bytes and filled without a bound.  A
// connect packet whose userinfo holds a key or a value of 512 bytes or more
// (the token may be 1023) writes past them: Info_ValueForKey's `pkey' on the
// stack or its static value buffers, Info_RemoveKey's on the stack.  The C did the same; this slice moves
// no info_str code and does not change it.  The harness keeps keys and
// values under 512 bytes.
//
// SLICE H4c: THE PACKET READER AND THE FRAME
//
// SV_Frame is one server frame, which sys_unix.c and sys_win.c run with the
// frame's time.  It takes the time (Sys_DoubleTime) and adds the gap since
// the last frame ended to svs.stats.idle, calls rand once (to keep the
// random sequence dependent on time), advances realtime and sv.time,
// and then runs, in this order: SV_CheckTimeouts, SV_CheckLog, SV_Physics,
// SV_ReadPackets, SV_GetConsoleCommands, Cbuf_Execute, SV_CheckVars,
// SV_SendClientMessages and Master_Heartbeat.  Last it takes the time again,
// adds the frame's length to svs.stats.active and counts the frame; every
// STATFRAMES (100) frames it latches active, idle and the packet count for
// the serverinfo and status commands and starts the three again.
// SV_ReadPackets reads every packet waiting: a filtered sender gets
// SV_SendBan's reply, a connectionless packet (four 0xff bytes first) goes
// to SV_ConnectionlessPacket, and a packet from a connected client's address
// goes through the client's channel (Netchan_Process); a valid one counts in
// svs.stats.packets, marks the client for a reply this frame and, unless the
// client is a zombie, is executed (SV_ExecuteClientMessage).  Anything else
// is dropped without a word.  The C originals moved verbatim into
// engine/rust/sv_main_hw/tests/sv_main_hw_h4c.c.
//
// INTERFACE (H4c)
//
// SV_Frame keeps its server.h prototype and its C name.  SV_ReadPackets was
// static in sv_main.c and is private here.  The C's function-local `static
// double start, end' are the private statics START and END.  SV_FilterPacket,
// SV_SendBan, SV_ConnectionlessPacket, SV_CheckTimeouts, SV_CheckLog,
// SV_GetConsoleCommands and SV_CheckVars, which only the frame called, are
// called in the crate now; they stay exported under their C names (the H2
// to H4a harnesses call them, and sv_main.c registers the H2 commands
// beside them).  &realtime and &sv.time, which the frame advances, come
// through engine/rust/sv_main_hw_target.c, as do svs.stats' members and
// STATFRAMES in the facts table.
//
// What those callees do is not this slice's code: physics and QuakeC,
// the client's messages, the replies, the heartbeat, the console.  The
// contract with them is which runs when and what the frame reads after
// each returns.  The differential harness records every call in order, with
// a snapshot of the state each one sees (realtime, sv.time, all of
// svs.stats, every client's state and send_message, the fraglog sequence,
// the password flags), and its stubs then change, in some cases, what the C
// reads after them (realtime, sv.time, each stats field, a client's state
// after Netchan_Process, the send_message flags), so a port that ran a call
// out of order or read any of them early would differ.  The shared helpers
// (slices H2 to H4a) run for real on both sides.
//
// C SEMANTICS KEPT (H4c)
//
//   * The reading loop runs until NET_GetPacket returns 0.  The engine's
//     (net_udp_hw.rs) returns the decoded length, so a packet that decodes
//     to nothing ends the frame's reading and any packet behind it waits
//     for the next frame.
//   * The filter test comes first, then `*(int *)net_message.data == -1',
//     which reads the buffer's first four bytes whatever cursize is: a
//     packet of 1 to 3 bytes is tested together with the bytes the earlier,
//     longer packets left in the buffer (inside it: the engine's buffer is
//     MAX_UDP_PACKET bytes), and the port reads the same four bytes (as an
//     unaligned int).  The harness feeds such packets over stale bytes that
//     do and do not make -1.
//   * The client search runs over all MAX_CLIENTS slots in order, skips the
//     free ones before the address test (so a free slot that still holds
//     the sender's address is passed over), compares net_from with the
//     client's remote address (NET_CompareAdr, in that argument order), and
//     stops at the first client that matches, whatever Netchan_Process
//     says; a second client on the same address and port never sees the
//     packet.  The state is read again after Netchan_Process for the zombie
//     test.  svs.stats.packets counts up wrapping (past INT_MAX, undefined
//     in the C and wrapping as GCC compiles it), and send_message becomes 1.
//   * SV_Frame: start is taken before anything else and idle grows by
//     `start - end', end being the previous frame's (0 before the first);
//     rand is called once, its value unused; `time' is a float widened to
//     double for both `realtime += time' and `sv.time += time'.  The calls
//     run in the C's order.  end is taken after Master_Heartbeat, active
//     grows by `end - start', and count goes up (wrapping past INT_MAX,
//     undefined in the C); at exactly STATFRAMES the three latch and active,
//     idle, packets and count are cleared.  A count already past STATFRAMES
//     (only a stats field written elsewhere) does not latch until it wraps.
//     Every stats field is read from svs at the point the C reads it.
//   * The engine compiles the C with -O2 -ffast-math; this port follows the
//     source in IEEE arithmetic, as the earlier slices do.  Here the two
//     part with every input finite: GCC reassociates the two timing sums,
//     computing `idle += start - end' as `(idle - end) + start' and `active
//     += end - start' as `(active - start) + end', which round differently.
//     run_h4c_harness.sh counts the cases where the engine's build differs
//     from the IEEE one: 139,720 of 200,000, every one of them only in the
//     timing sums (idle, active and their latched copies), 124,480 of them
//     with every input finite.  The sums are statistics the serverinfo and
//     status commands print; nothing in the frame decides by them.  The run
//     fails on a difference anywhere else with every input finite (there
//     are none).
//
// DEPARTURES FROM THE C (H4c): none.  Undefined behaviour: svs.stats.packets
// and svs.stats.count past INT_MAX, both computed wrapping on both sides;
// the harness feeds both.
//
// SLICE I1: THE MASTERS, THE FINAL MESSAGE, THE SHUTDOWN AND THE NETWORK
//
// A HexenWorld server can report to up to MAX_MASTERS (8) master servers,
// which the setmaster command (sv_ccmds.c) fills in.  Master_Heartbeat, the
// last call of every SV_Frame, does nothing until HEARTBEAT_SECONDS (300)
// have passed since the last heartbeat; then it notes the time, counts the
// connected and spawned clients, and sends each master with a port the
// text "a\n<sequence>\n<count>\n" (S2M_HEARTBEAT, the heartbeat's number,
// the count), printing "Sending heartbeat to <address>".  Master_Shutdown
// sends each such master S2M_SHUTDOWN and a newline.  SV_FinalMessage, which
// SV_Error and the quit command call, writes a high-priority print of its
// message and a disconnect into net_message and sends that, at once, on
// every spawned client's channel.  SV_Shutdown, which SV_Error, the quit
// command and the platform's Sys_Quit and Sys_Error call, tells the
// masters, closes the console log and the frag log, and shuts the socket.
// SV_InitNet, which SV_Init calls, opens the socket on PORT_SERVER (26950)
// or the port after -port on the command line, sets up the channels and
// dates the last heartbeat far enough back that the first frame sends one.
// The C originals moved verbatim into
// engine/rust/sv_main_hw/tests/sv_main_hw_i1.c.
//
// INTERFACE (I1)
//
// Master_Heartbeat, SV_FinalMessage and SV_Shutdown keep their server.h
// prototypes and C names.  SV_InitNet was static in sv_main.c and is
// exported under its C name for SV_Init (still C then, this module's since
// slice I2, and the I2 harness's C original calls it too);
// Master_Shutdown was static there and is private here.  master_adr,
// &sv_logfile, com_argc and com_argv come through
// engine/rust/sv_main_hw_target.c, read at call time, as do svs.last_heartbeat
// and svs.heartbeat_sequence (the facts' offsets), netadr_t's port and the
// header constants (svc_print, MAX_MASTERS, S2M_HEARTBEAT, S2M_SHUTDOWN,
// PORT_SERVER) in the facts table. The variadic CON_Printf and q_snprintf stay C.
// SV_Error, variadic, stays in sv_main.c and calls the two here.
//
// C SEMANTICS KEPT (I1)
//
//   * Master_Heartbeat's test is `realtime - svs.last_heartbeat < 300' in
//     double: false for NaN, so a NaN in either time sends a heartbeat (a
//     NaN realtime is then stored, and sends one every frame after).  Only
//     state == cs_connected or cs_spawned counts.  The sequence goes up
//     before the text is made (wrapping past INT_MAX, undefined in the C
//     and wrapping as GCC compiles it).  The text is q_snprintf's into 32 bytes; its strlen,
//     without the NUL, is sent.  The masters are tried in order and each
//     port is read when its turn comes.
//   * Master_Shutdown sends 3 bytes, prints the same "Sending heartbeat to"
//     line the heartbeat prints, and sends from the stack where the C sends
//     a static array; NET_SendPacket only reads it.
//   * SV_FinalMessage clears net_message (cursize and the overflow flag
//     0), writes svc_print, PRINT_HIGH, the message with its NUL (an
//     empty string for NULL, as MSG_WriteString does) and svc_disconnect.
//     A message too long for net_message is SZ_GetSpace's: fatal when the
//     buffer does not allow overflow, else cleared and flagged.  The test
//     is `cl->state >= cs_spawned', and client_state_t has no negative
//     enumerator, so GCC gives it an unsigned type: a negative state is
//     above cs_spawned and that client is sent to.  cursize and data are
//     read again for each client.
//   * SV_Shutdown tells the masters first, then closes sv_logfile and
//     clears it, then, when sv_fraglogfile is not NULL, closes it and clears
//     sv_logfile again, not sv_fraglogfile: a C bug, kept.  sv_fraglogfile
//     is left pointing at the closed file, so a second SV_Shutdown closes it
//     again.  NET_Shutdown is last.
//   * SV_InitNet: COM_CheckParm's first -port, taken only when a word
//     follows it (`p < com_argc - 1', com_argc read after the search), as
//     atoi of that word, and printed; NET_Init, Netchan_Init, then
//     last_heartbeat -99999.
//   * The engine compiles the C with -O2 -ffast-math; this port follows the
//     source in IEEE arithmetic.  The only float operation is the
//     heartbeat's test; run_i1_harness.sh counts the cases where the
//     engine's build differs from the IEEE one (0 of 200,000, 6,035 of
//     them with a NaN or an infinity among the times) and fails on any with
//     every time finite.
//
// DEPARTURES FROM THE C (I1): none.  Undefined behaviour: the heartbeat
// sequence past INT_MAX, computed wrapping on both sides; the harness feeds
// it.
//
// SLICE I2: THE SERVER INIT
//
// SV_Init is hwsv's start, which sys_unix.c and sys_win.c call once.  It
// prints "Host_Init" to the terminal, takes -protocol from the command line
// when a word follows it (the first one; the value is stored in sv_protocol
// whatever it is, and anything but 25, 26 or 100 stops the server through
// Sys_Error), then brings up the zone and hunk (Memory_Init on host_parms'
// membase and memsize), Huffman, the command buffer and commands, COM and
// the filesystem, progs, models, the network (SV_InitNet, slice I1),
// SV_InitLocal, and the player movement code.  It marks the hunk
// ("-HOST_HUNKLEVEL-", host_hunklevel), sets host_initialized, prints the
// "Exe:" build stamp, the heap size and the banner, unlocks the cvars set
// early, runs server.cfg and then the command line (each through the
// command buffer), and, with no map up after that, runs "map demo1"; with
// still none, SV_Error ("Couldn't spawn a server").  SV_InitLocal registers
// the operator and user commands, the server's cvars (developer, locked at 1
// by -developer), the serverinfo callback on the 27 cvars mirrored in
// svs.info, the four packet-filter commands, names the inline models "*0"
// to "*511", sets the "*version" star key to ENGINE_VERSION as "%4.2f", and
// sets up the two fraglog buffers.  SV_Callback_Serverinfo writes a changed
// cvar into svs.info and sends every client "fullserverinfo".  The C
// originals moved verbatim into engine/rust/sv_main_hw/tests/sv_main_hw_i2.c.
//
// INTERFACE (I2)
//
// SV_Init keeps its host.h prototype and C name.  SV_InitLocal and
// SV_Callback_Serverinfo were static in sv_main.c and are private here: the
// engine reaches the callback only through the pointer SV_InitLocal hands
// Cvar_SetCallback, and the harness calls it the same way.  The cvars stay
// C objects where they were defined (sv_main.c's, sys_unix.c's or
// sys_win.c's sys_nostdout, sv_phys.c's, pr_cmds.c's sv_aim and
// sv_move.c's sv_debugmovestep) or this
// module's statics (timeout, zombietime, password, spectator_password,
// rcon_password, filterban); engine/rust/sv_main_hw_target.c hands their
// addresses over in a table of their own (sv_main_hw_init_facts_t), with
// sizeof (localmodels[0]), ENGINE_VERSION, MAX_MODELS, ss_dead and
// _PRINT_TERMONLY, and accessors for localmodels, &sv_protocol,
// host_parms' membase and memsize, &host_hunklevel, &host_initialized and
// sv.state, read at call time.  The "Exe: " __TIME__ " " __DATE__ "\n"
// line comes from the same file (SvMainHw_ExeStamp), so it is that file's
// build stamp where the C printed sv_main.c's; in a nix build every stamp
// is SOURCE_DATE_EPOCH's, so the bytes are the same. Variadic CON_Printf,
// va, Sys_Error, SV_Error and SV_BroadcastCommand stay C.
//
// sv_main_init.rs exports Hexen II's SV_Init under the same name.  No engine
// archive has both features; the ABI probe's union of every feature does,
// and there this one is left mangled (#[cfg_attr(not(feature =
// "sv_main_init"), no_mangle)]).
//
// C SEMANTICS KEPT (I2)
//
//   * -protocol: COM_CheckParm's first, taken only when `i < com_argc - 1'
//     with com_argc read after the search; sv_protocol is stored with atoi's
//     value before the test, so a refused value is left in it when
//     Sys_Error is reached (it does not return), and the protocol line
//     prints sv_protocol as stored.  Sys_Error names the accepted values 25,
//     26, 100 in that order.
//   * Memory_Init reads host_parms->membase and memsize after the -protocol
//     test; the heap line reads memsize again, after every init, and prints
//     `memsize / (1024 * 1024.0)', the int widened to double, with "%4.1f".
//   * The calls run in the C's order: the harness records every one, and
//     its stubs change, in some cases, what the code reads after them
//     (argc, membase, memsize, realtime, svs.info, sv_protocol, sv.state,
//     host_hunklevel, host_initialized, Hunk_LowMark's value).
//     host_hunklevel is Hunk_LowMark's value after the "-HOST_HUNKLEVEL-"
//     mark; host_initialized is set (1) after it, before the banner.
//   * sv.state is read twice at the end, once before the "map demo1"
//     fallback and again after it, and compared with ss_dead.
//   * SV_InitLocal's cvar registrations and callbacks run in the C's order,
//     the 27 serverinfo callbacks before the registrations, and the
//     sv_debugmovestep callback (sv_move.c's SV_DebugMoveStep_Changed) after
//     its registration.  -developer is COM_CheckParm's, so "-developer"
//     exactly; Cvar_Set ("developer", "1") comes before Cvar_LockVar.
//   * localmodels is written with the C library's sprintf ("*%i"), every
//     one of MAX_MODELS (512) entries, at sizeof (localmodels[0]) apart.
//   * "*version" is va ("%4.2f", ENGINE_VERSION), the double the C passes,
//     through Info_SetValueForStarKey into MAX_SERVERINFO_STRING bytes:
//     refused, with its message, when svs.info has no room.  logsequence
//     is 1, logtime realtime (read there, after every registration), and
//     the two log sizebufs are SZ_Init'd on their own log_buf, then both
//     allowed to overflow.
//   * SV_Callback_Serverinfo passes svs.info, the cvar's name and string,
//     and MAX_SERVERINFO_STRING to Info_SetValueForKey, then
//     SV_BroadcastCommand ("fullserverinfo \"%s\"\n", svs.info), whether or
//     not the value was stored.
//   * The engine compiles the C with -O2 -ffast-math; the only float
//     arithmetic is the heap line's division, by a power of two, and
//     run_i2_harness.sh finds the engine's build and the IEEE one differ in
//     0 of 200,000 cases.
//
// DEPARTURES FROM THE C (I2): one, in what is printed rather than how: the
// "Exe:" stamp is sv_main_hw_target.c's __TIME__ and __DATE__, not
// sv_main.c's (above).  Undefined behaviour: none the engine reaches;
// atoi of a -protocol value past the int range is glibc's, the same call on
// both sides, and the harness feeds it.

use core::ffi::{c_char, c_int, c_uint, c_void};

use crate::c_cast::{cvt_c, cvt_c_f64};
use crate::cvar::CvarC;
use crate::info_str::{
    sv_highchars_integer, Info_RemoveKey, Info_RemovePrefixedKeys, Info_SetValueForKey, Info_SetValueForStarKey,
    Info_ValueForKey,
};
use crate::msg_io::{
    MSG_BeginReading, MSG_ReadLong, MSG_ReadStringLine, MSG_WriteByte, MSG_WriteFloat, MSG_WriteLong,
    MSG_WriteShort, MSG_WriteString,
};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Init};
use crate::vm_callback::{execute, VmResult};

/// sv_main_hw_target.h's `sv_main_hw_facts_t`.
#[repr(C)]
pub struct SvMainHwFacts {
    pub client_state: usize,
    pub client_portals: usize,
    pub client_userid: usize,
    pub client_userinfo: usize,
    pub client_edict: usize,
    pub client_name: usize,
    pub client_playerclass: usize,
    pub client_siege_team: usize,
    pub client_next_playerclass: usize,
    pub client_messagelevel: usize,
    pub client_connection_started: usize,
    pub client_old_frags: usize,
    pub client_frames: usize,
    pub client_netchan_rate: usize,
    pub client_size: usize,
    pub name_size: usize,
    pub userinfo_size: usize,
    pub frame_size: usize,
    pub frame_ping_time: usize,
    pub edict_v: usize,
    pub v_level: usize,
    pub v_health: usize,
    pub v_next_playerclass: usize,
    pub netadr_ip: usize,
    pub client_spectator: usize,
    pub svs_info: usize,
    pub svs_logsequence: usize,
    pub svs_logtime: usize,
    pub svs_log: usize,
    pub svs_log_buf: usize,
    pub sizebuf_size: usize,
    pub log_buf_size: usize,
    pub client_netchan_message: usize,
    pub client_netchan_last_received: usize,
    pub client_download: usize,
    pub v_frags: usize,
    pub v_puzzle_inv1: usize,
    pub client_netchan: usize,
    pub client_netchan_remote_address: usize,
    pub client_protocol: usize,
    pub client_datagram: usize,
    pub client_datagram_buf: usize,
    pub datagram_buf_size: usize,
    pub client_whensaid: usize,
    pub client_whensaidhead: usize,
    pub client_lockedtill: usize,
    pub client_spawn_parms: usize,
    pub netadr_size: usize,
    pub client_send_message: usize,
    pub svs_stats: usize,
    pub stats_active: usize,
    pub stats_idle: usize,
    pub stats_count: usize,
    pub stats_packets: usize,
    pub stats_latched_active: usize,
    pub stats_latched_idle: usize,
    pub stats_latched_packets: usize,
    pub svs_last_heartbeat: usize,
    pub svs_heartbeat_sequence: usize,
    pub netadr_port: usize,
    pub cs_spawned: c_int,
    pub max_clients: c_int,
    pub update_backup: c_int,
    pub max_info_string: c_int,
    pub dm_siege: c_int,
    pub class_paladin: c_int,
    pub class_demon: c_int,
    pub max_player_class: c_int,
    pub msg_updatedminfo: c_int,
    pub msg_updatesiegeinfo: c_int,
    pub msg_updatesiegeteam: c_int,
    pub msg_updatesiegelosses: c_int,
    pub msg_time: c_int,
    pub msg_updateping: c_int,
    pub msg_updateentertime: c_int,
    pub msg_updateuserinfo: c_int,
    pub print_normal: c_int,
    pub fs_userdir: c_int,
    pub a2c_print: c_int,
    pub cs_connected: c_int,
    pub print_devel: c_int,
    pub rd_packet: c_int,
    pub src_command: c_int,
    pub a2a_ping: c_int,
    pub a2a_ack: c_int,
    pub a2a_nack: c_int,
    pub a2s_echo: c_int,
    pub max_datagram: c_int,
    pub cs_free: c_int,
    pub cs_zombie: c_int,
    pub msg_disconnect: c_int,
    pub print_high: c_int,
    pub cvar_changed: c_int,
    pub max_serverinfo_string: c_int,
    pub s2c_connection: c_int,
    pub protocol_version: c_int,
    pub protocol_version_ext: c_int,
    pub protocol_version_hexenwail_1: c_int,
    pub num_spawn_parms: c_int,
    pub whensaid_count: c_int,
    pub statframes: c_int,
    pub msg_print: c_int,
    pub max_masters: c_int,
    pub s2m_heartbeat: c_int,
    pub s2m_shutdown: c_int,
    pub port_server: c_int,
}

// Layout accessors, for engine/rust/tests/abi_layout.c.
macro_rules! accessor {
    ($name:ident, $e:expr) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            $e
        }
    };
}
accessor!(SvMainHwFacts_sizeof, core::mem::size_of::<SvMainHwFacts>());
accessor!(SvMainHwFacts_offsetof_v_next_playerclass, core::mem::offset_of!(SvMainHwFacts, v_next_playerclass));
accessor!(SvMainHwFacts_offsetof_cs_spawned, core::mem::offset_of!(SvMainHwFacts, cs_spawned));
accessor!(SvMainHwFacts_offsetof_msg_updateuserinfo, core::mem::offset_of!(SvMainHwFacts, msg_updateuserinfo));
accessor!(SvMainHwFacts_offsetof_netadr_ip, core::mem::offset_of!(SvMainHwFacts, netadr_ip));
accessor!(SvMainHwFacts_offsetof_a2c_print, core::mem::offset_of!(SvMainHwFacts, a2c_print));
accessor!(SvMainHwFacts_offsetof_log_buf_size, core::mem::offset_of!(SvMainHwFacts, log_buf_size));
accessor!(SvMainHwFacts_offsetof_max_datagram, core::mem::offset_of!(SvMainHwFacts, max_datagram));
accessor!(SvMainHwFacts_offsetof_v_puzzle_inv1, core::mem::offset_of!(SvMainHwFacts, v_puzzle_inv1));
accessor!(SvMainHwFacts_offsetof_max_serverinfo_string, core::mem::offset_of!(SvMainHwFacts, max_serverinfo_string));
accessor!(SvMainHwFacts_offsetof_netadr_size, core::mem::offset_of!(SvMainHwFacts, netadr_size));
accessor!(SvMainHwFacts_offsetof_whensaid_count, core::mem::offset_of!(SvMainHwFacts, whensaid_count));
accessor!(SvMainHwFacts_offsetof_stats_latched_packets, core::mem::offset_of!(SvMainHwFacts, stats_latched_packets));
accessor!(SvMainHwFacts_offsetof_statframes, core::mem::offset_of!(SvMainHwFacts, statframes));
accessor!(SvMainHwFacts_offsetof_netadr_port, core::mem::offset_of!(SvMainHwFacts, netadr_port));
accessor!(SvMainHwFacts_offsetof_port_server, core::mem::offset_of!(SvMainHwFacts, port_server));

/// sv_main_hw_target.h's `sv_main_hw_init_facts_t` (slice I2).
#[repr(C)]
pub struct SvMainHwInitFacts {
    pub localmodel_size: usize,
    pub engine_version: f64,
    pub max_models: c_int,
    pub ss_dead: c_int,
    pub print_termonly: c_int,
    pub developer: *mut CvarC,
    pub sys_nostdout: *mut CvarC,
    pub rcon_password: *mut CvarC,
    pub password: *mut CvarC,
    pub spectator_password: *mut CvarC,
    pub sv_mintic: *mut CvarC,
    pub sv_maxtic: *mut CvarC,
    pub deathmatch: *mut CvarC,
    pub coop: *mut CvarC,
    pub fraglimit: *mut CvarC,
    pub timelimit: *mut CvarC,
    pub teamplay: *mut CvarC,
    pub samelevel: *mut CvarC,
    pub maxclients: *mut CvarC,
    pub maxspectators: *mut CvarC,
    pub randomclass: *mut CvarC,
    pub damagescale: *mut CvarC,
    pub shyrespawn: *mut CvarC,
    pub spartanprint: *mut CvarC,
    pub meleedamscale: *mut CvarC,
    pub manascale: *mut CvarC,
    pub tomemode: *mut CvarC,
    pub tomerespawn: *mut CvarC,
    pub w2respawn: *mut CvarC,
    pub altrespawn: *mut CvarC,
    pub fixedlevel: *mut CvarC,
    pub autoitems: *mut CvarC,
    pub dmmode: *mut CvarC,
    pub easyfourth: *mut CvarC,
    pub patternrunner: *mut CvarC,
    pub spawn: *mut CvarC,
    pub hostname: *mut CvarC,
    pub noexit: *mut CvarC,
    pub sv_maxspeed: *mut CvarC,
    pub skill: *mut CvarC,
    pub timeout: *mut CvarC,
    pub zombietime: *mut CvarC,
    pub sv_maxvelocity: *mut CvarC,
    pub sv_gravity: *mut CvarC,
    pub sv_stopspeed: *mut CvarC,
    pub sv_spectatormaxspeed: *mut CvarC,
    pub sv_accelerate: *mut CvarC,
    pub sv_airaccelerate: *mut CvarC,
    pub sv_wateraccelerate: *mut CvarC,
    pub sv_friction: *mut CvarC,
    pub sv_waterfriction: *mut CvarC,
    pub sv_aim: *mut CvarC,
    pub sv_debugmovestep: *mut CvarC,
    pub filterban: *mut CvarC,
    pub allow_download: *mut CvarC,
    pub allow_download_skins: *mut CvarC,
    pub allow_download_models: *mut CvarC,
    pub allow_download_sounds: *mut CvarC,
    pub allow_download_maps: *mut CvarC,
    pub sv_highchars: *mut CvarC,
    pub sv_phs: *mut CvarC,
    pub sv_namedistance: *mut CvarC,
    pub sv_ce_scale: *mut CvarC,
    pub sv_ce_max_size: *mut CvarC,
}

accessor!(SvMainHwInitFacts_sizeof, core::mem::size_of::<SvMainHwInitFacts>());
accessor!(SvMainHwInitFacts_offsetof_engine_version, core::mem::offset_of!(SvMainHwInitFacts, engine_version));
accessor!(SvMainHwInitFacts_offsetof_print_termonly, core::mem::offset_of!(SvMainHwInitFacts, print_termonly));
accessor!(SvMainHwInitFacts_offsetof_developer, core::mem::offset_of!(SvMainHwInitFacts, developer));
accessor!(SvMainHwInitFacts_offsetof_sv_ce_max_size, core::mem::offset_of!(SvMainHwInitFacts, sv_ce_max_size));

#[cfg(feature = "cmd")]
use crate::cmd::{
    Cbuf_AddText, Cbuf_Init, Cbuf_InsertText, Cmd_AddCommand, Cmd_Argc, Cmd_Argv, Cmd_Init,
    Cmd_StuffCmds_f, Cmd_TokenizeString,
};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cbuf_AddText(text: *const c_char);
    fn Cbuf_Init();
    fn Cbuf_InsertText(text: *const c_char);
    fn Cmd_AddCommand(cmd_name: *const c_char, function: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> c_int;
    fn Cmd_Argv(arg: c_int) -> *const c_char;
    fn Cmd_Init();
    fn Cmd_StuffCmds_f();
    fn Cmd_TokenizeString(text: *const c_char);
}
#[cfg(feature = "cvar")]
use crate::cvar::{
    Cvar_LockVar, Cvar_RegisterVariable, Cvar_Set, Cvar_SetCallback, Cvar_SetValueQuick,
    Cvar_UnlockAll,
};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_LockVar(var_name: *const c_char);
    fn Cvar_RegisterVariable(variable: *mut CvarC);
    fn Cvar_Set(var_name: *const c_char, value: *const c_char);
    fn Cvar_SetCallback(var: *mut CvarC, func: Option<unsafe extern "C" fn(*mut CvarC)>);
    fn Cvar_SetValueQuick(var: *mut CvarC, value: f32);
    fn Cvar_UnlockAll();
}
#[cfg(feature = "huffman")]
use crate::huffman::HuffInit;
#[cfg(not(feature = "huffman"))]
extern "C" {
    fn HuffInit();
}
#[cfg(all(feature = "net_chan", any(unix, windows)))]
use crate::net_chan::imp::{
    HWNetchan_OutOfBand as Netchan_OutOfBand,
    HWNetchan_Setup as Netchan_Setup,
    HWNetchan_Process as Netchan_Process,
    HWNetchan_Transmit as Netchan_Transmit,
    HWNetchan_Init as Netchan_Init,
};
#[cfg(not(all(feature = "net_chan", any(unix, windows))))]
extern "C" {
    fn Netchan_OutOfBand(adr: *const NetAdrC, length: c_int, data: *mut u8);
    fn Netchan_Setup(chan: *mut u8, adr: *const NetAdrC);
    fn Netchan_Process(chan: *mut u8) -> c_int;
    fn Netchan_Transmit(chan: *mut u8, length: c_int, data: *mut u8) -> c_int;
    fn Netchan_Init();
}
#[cfg(all(feature = "net_udp_hw", any(unix, windows)))]
use crate::net_udp_hw::{
    HWNET_Init as NET_Init,
    HWNET_Shutdown as NET_Shutdown,
    HWNET_SendPacket as NET_SendPacket,
    HWNET_AdrToString as NET_AdrToString,
    HWNET_CompareAdr as NET_CompareAdr,
    HWNET_GetPacket as NET_GetPacket,
};
#[cfg(not(all(feature = "net_udp_hw", any(unix, windows))))]
extern "C" {
    fn NET_Init(port: c_int);
    fn NET_Shutdown();
    fn NET_SendPacket(length: c_int, data: *mut c_void, to: *const NetAdrC);
    fn NET_AdrToString(a: *const NetAdrC) -> *const c_char;
    fn NET_CompareAdr(a: *const NetAdrC, b: *const NetAdrC) -> c_int;
    fn NET_GetPacket() -> c_int;
}
#[cfg(feature = "pmove")]
use crate::pmove::Pmove_Init;
#[cfg(not(feature = "pmove"))]
extern "C" {
    fn Pmove_Init();
}
#[cfg(feature = "quakefs")]
use crate::quakefs::{FS_Init, FS_MakePath};
#[cfg(not(feature = "quakefs"))]
extern "C" {
    fn FS_Init();
    fn FS_MakePath(base: c_int, error: *mut c_int, path: *const c_char) -> *mut c_char;
}
use crate::strlcat::q_strlcat;
use crate::strlcpy::q_strlcpy;
#[cfg(feature = "sv_ccmds_hw")]
use crate::sv_ccmds_hw::SV_InitOperatorCommands;
#[cfg(not(feature = "sv_ccmds_hw"))]
extern "C" {
    fn SV_InitOperatorCommands();
}
#[cfg(feature = "sv_redirect_hw")]
use crate::sv_redirect_hw::SV_BeginRedirect;
#[cfg(not(feature = "sv_redirect_hw"))]
extern "C" {
    fn SV_BeginRedirect(rd: c_int);
}
#[cfg(feature = "sv_ucmd_hw")]
use crate::sv_ucmd_hw::SV_UserInit;
#[cfg(not(feature = "sv_ucmd_hw"))]
extern "C" {
    fn SV_UserInit();
}
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
use crate::zone::{Hunk_AllocName, Hunk_LowMark, Memory_Init};
#[cfg(not(any(feature = "zone", feature = "cmd", feature = "quakefs")))]
extern "C" {
    fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut c_void;
    fn Hunk_LowMark() -> c_int;
    fn Memory_Init(buf: *mut c_void, size: c_int);
}

crate::vm_import!(feature = "cmd", cmd::execute_buffer,
    Cbuf_Execute, Cbuf_TryExecute, ());
crate::vm_import!(feature = "cmd", cmd::execute_string,
    Cmd_ExecuteString, Cmd_TryExecuteString, (text: *const c_char, src: c_int));
crate::vm_import!(feature = "sv_ucmd_hw", sv_ucmd_hw::execute_client_message,
    SV_ExecuteClientMessage, SV_TryExecuteClientMessage, (cl: *mut u8));
crate::vm_import!(all(feature = "sv_phys_move", feature = "world_trace_hw"), sv_phys_move::physics_frame_hw,
    SV_Physics, Phys_TryPhysicsHw, ());
crate::vm_import!(feature = "sv_send_hw", sv_send_hw::send_client_messages,
    SV_SendClientMessages, SV_TrySendClientMessages, ());

extern "C" {
    static SvMainHw_TargetFacts: SvMainHwFacts;
    fn SvMainHw_Clients() -> *mut u8;
    fn SvMainHw_Realtime() -> f64;
    fn SvMainHw_SvTime() -> f64;
    fn SvMainHw_DmMode() -> c_int;
    fn SvMainHw_ProgsHaveSiege() -> c_int;
    fn SvMainHw_Timelimit() -> f32;
    fn SvMainHw_Fraglimit() -> f32;
    fn SvMainHw_DefLosses() -> f32;
    fn SvMainHw_AttLosses() -> f32;

    fn q_strcasecmp(s1: *const c_char, s2: *const c_char) -> c_int;
    fn q_snprintf(str: *mut c_char, size: usize, format: *const c_char, ...) -> c_int;
    fn sprintf(str: *mut c_char, format: *const c_char, ...) -> c_int;
    fn atoi(s: *const c_char) -> c_int;
    fn ceil(x: f64) -> f64;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn strlen(s: *const c_char) -> usize;

    // H2
    fn SvMainHw_NetFrom() -> *mut u8;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn Sys_fopen(path: *const c_char, mode: *const c_char) -> *mut CFile;
    fn fprintf(stream: *mut CFile, format: *const c_char, ...) -> c_int;
    fn fclose(stream: *mut c_void) -> c_int;

    // H3
    fn SvMainHw_NetMessage() -> *mut SizeBufC;
    fn SvMainHw_Svs() -> *mut u8;
    fn SvMainHw_FragLogFile() -> *mut CFile;
    fn SV_EndRedirect();

    // H4a
    fn SvMainHw_SvEdicts() -> *mut u8;
    fn SvMainHw_ReliableDatagram() -> *mut SizeBufC;
    fn SvMainHw_GlobalSelf() -> *mut c_int;
    fn SvMainHw_ClientDisconnect() -> c_int;
    fn SvMainHw_SpectatorDisconnect() -> c_int;
    fn PR_GetString(num: c_int) -> *const c_char;
    fn SV_BroadcastPrintf(level: c_int, fmt: *const c_char, ...);
    fn Sys_ConsoleInput() -> *const c_char;
    fn va(format: *const c_char, ...) -> *mut c_char;

    // H4b
    fn SvMainHw_Protocol() -> c_int;
    fn SvMainHw_HighChars() -> c_int;
    fn SvMainHw_MaxClients() -> *mut CvarC;
    fn SvMainHw_MaxSpectators() -> *mut CvarC;
    fn SvMainHw_SetNewParms() -> c_int;
    fn SvMainHw_Parms() -> *mut u32;
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn ED_ClearEdict(e: *mut u8);
    fn strstr(haystack: *const c_char, needle: *const c_char) -> *mut c_char;

    // H4c
    fn SvMainHw_RealtimeAddr() -> *mut f64;
    fn SvMainHw_SvTimeAddr() -> *mut f64;
    fn Sys_DoubleTime() -> f64;
    fn rand() -> c_int;
    fn SV_Error(fmt: *const c_char, ...) -> !;

    // I1
    fn SvMainHw_MasterAdr() -> *mut u8;
    fn SvMainHw_LogFileAddr() -> *mut *mut CFile;
    fn SvMainHw_Argc() -> c_int;
    fn SvMainHw_Argv() -> *const *const c_char;
    fn COM_CheckParm(parm: *const c_char) -> c_int;

    // I2
    static SvMainHw_InitFacts: SvMainHwInitFacts;
    fn SvMainHw_LocalModels() -> *mut c_char;
    fn SvMainHw_ProtocolAddr() -> *mut c_int;
    fn SvMainHw_MemBase() -> *mut c_void;
    fn SvMainHw_MemSize() -> c_int;
    fn SvMainHw_HostHunkLevel() -> *mut c_int;
    fn SvMainHw_HostInitialized() -> *mut c_int;
    fn SvMainHw_SvState() -> c_int;
    fn SvMainHw_ExeStamp() -> *const c_char;
    fn SV_BroadcastCommand(fmt: *const c_char, ...);
    fn SV_DebugMoveStep_Changed(var: *mut CvarC);
    #[cfg(not(feature = "vm_callbacks"))]
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    #[cfg(feature = "vm_callbacks")]
    fn VM_RecordSysError(fmt: *const c_char, ...);
    #[cfg(feature = "vm_callbacks")]
    fn VM_RecordHostError(fmt: *const c_char, ...);
    fn COM_Init();
    fn PR_Init();
    fn Mod_Init();
}

/// The C library's `FILE`, opaque, spelled as cmd.rs and sv_main_init.rs
/// spell it so the crate's declarations of the same functions agree.
type CFile = c_void;

#[cfg(all(feature = "net_udp_hw", any(unix, windows)))]
pub use crate::net_udp_hw::NetAdrC;
#[cfg(all(not(feature = "net_udp_hw"), feature = "net_chan", any(unix, windows)))]
pub use crate::net_chan::imp::NetAdrC;
#[cfg(not(all(any(feature = "net_udp_hw", feature = "net_chan"), any(unix, windows))))]
/// `netadr_t` from hexenworld/shared/net.h, as net_chan.rs spells it, for
/// NET_SendPacket's declaration; the port reads only its ip, through the
/// facts' netadr_ip.
#[repr(C)]
pub struct NetAdrC {
    pub ip: [u8; 4],
    pub port: u16,
    pub pad: u16,
}

/// sv_main.c's `char newname[80]`.
const NEWNAME: usize = 80;

/// The largest MAX_INFO_STRING the userinfo copy has room for; HexenWorld's
/// is 196, which the harness checks.
const INFO_BUF: usize = 512;

#[inline(always)]
fn f() -> &'static SvMainHwFacts {
    // SAFETY: sv_main_hw_target.c defines this ABI-matched table as static-duration const data.
    unsafe { &SvMainHw_TargetFacts }
}

#[cfg(feature = "quakefs")]
pub(crate) unsafe fn serverinfo() -> (*mut c_char, usize) {
    let h = f();
    (SvMainHw_Svs().add(h.svs_info).cast(), h.max_serverinfo_string as usize)
}

#[inline(always)]
unsafe fn int_at(p: *const u8, ofs: usize) -> c_int {
    *p.add(ofs).cast::<c_int>()
}

#[inline(always)]
unsafe fn edict_of(cl: *const u8) -> *mut u8 {
    *cl.add(f().client_edict).cast::<*mut u8>()
}

/// `ent->v.<member>`, a float.
#[inline(always)]
unsafe fn v_float(ent: *mut u8, member: usize) -> *mut f32 {
    ent.add(f().edict_v + member).cast::<f32>()
}

/// SV_CalcPing: the mean ping of the client's frames that have one, in
/// milliseconds, or 9999 when none has.
#[no_mangle]
pub unsafe extern "C" fn SV_CalcPing(cl: *mut u8) -> c_int {
    let h = f();
    let mut ping: f32 = 0.0;
    let mut count: c_int = 0;
    let mut frame = cl.add(h.client_frames);
    let mut i: c_int = 0;
    while i < h.update_backup {
        let t = *frame.add(h.frame_ping_time).cast::<f32>();
        if t > 0.0 {
            ping += t;
            count += 1;
        }
        i += 1;
        frame = frame.add(h.frame_size);
    }
    if count == 0 {
        return 9999;
    }
    ping /= count as f32;

    cvt_c(ping * 1000.0)
}

/// SV_FullClientUpdate: writes all of one client's scoreboard values to a
/// sizebuf.
#[no_mangle]
pub unsafe extern "C" fn SV_FullClientUpdate(client: *mut u8, buf: *mut SizeBufC) {
    let h = f();
    let i = ((client as isize).wrapping_sub(SvMainHw_Clients() as isize) / h.client_size as isize) as c_int;
    let ent = edict_of(client);

    MSG_WriteByte(buf, h.msg_updatedminfo);
    MSG_WriteByte(buf, i);
    MSG_WriteShort(buf, int_at(client, h.client_old_frags));
    MSG_WriteByte(
        buf,
        int_at(client, h.client_playerclass).wrapping_shl(5) | (cvt_c(*v_float(ent, h.v_level)) & 31),
    );

    if SvMainHw_DmMode() == h.dm_siege && SvMainHw_ProgsHaveSiege() != 0 {
        MSG_WriteByte(buf, h.msg_updatesiegeinfo);
        MSG_WriteByte(buf, cvt_c_f64(ceil(SvMainHw_Timelimit() as f64)));
        MSG_WriteByte(buf, cvt_c_f64(ceil(SvMainHw_Fraglimit() as f64)));

        MSG_WriteByte(buf, h.msg_updatesiegeteam);
        MSG_WriteByte(buf, i);
        MSG_WriteByte(buf, int_at(client, h.client_siege_team));

        MSG_WriteByte(buf, h.msg_updatesiegelosses);
        MSG_WriteByte(buf, cvt_c(SvMainHw_DefLosses()));
        MSG_WriteByte(buf, cvt_c(SvMainHw_AttLosses()));

        // send server time upon connection
        MSG_WriteByte(buf, h.msg_time);
        MSG_WriteFloat(buf, SvMainHw_SvTime() as f32);
    }

    MSG_WriteByte(buf, h.msg_updateping);
    MSG_WriteByte(buf, i);
    MSG_WriteShort(buf, SV_CalcPing(client));

    MSG_WriteByte(buf, h.msg_updateentertime);
    MSG_WriteByte(buf, i);
    MSG_WriteFloat(
        buf,
        (SvMainHw_Realtime() - *client.add(h.client_connection_started).cast::<f64>()) as f32,
    );

    // strcpy (info, client->userinfo): see DEPARTURES for the bound.
    let mut info = [0 as c_char; INFO_BUF];
    let src = client.add(h.client_userinfo).cast::<c_char>();
    let room = (h.max_info_string as usize).min(INFO_BUF) - 1;
    let mut n = 0;
    while n < room && *src.add(n) != 0 {
        info[n] = *src.add(n);
        n += 1;
    }
    info[n] = 0;
    // server passwords, etc
    Info_RemovePrefixedKeys(info.as_mut_ptr(), b'_' as c_char);

    MSG_WriteByte(buf, h.msg_updateuserinfo);
    MSG_WriteByte(buf, i);
    MSG_WriteLong(buf, int_at(client, h.client_userid));
    MSG_WriteString(buf, info.as_ptr());
}

/// SV_ExtractFromUserinfo: pulls the name, rate, player class and message
/// level out of a newly changed userinfo string into client_t.
#[no_mangle]
pub unsafe extern "C" fn SV_ExtractFromUserinfo(cl: *mut u8) {
    let h = f();
    let userinfo = cl.add(h.client_userinfo).cast::<c_char>();
    let maxsize = h.max_info_string as usize;
    let mut newname = [0 as c_char; NEWNAME];
    let nn: *mut c_char = newname.as_mut_ptr();
    // the name as client_t's name will hold it (name_size <= NEWNAME)
    let mut name = [0 as c_char; NEWNAME];
    let nm: *mut c_char = name.as_mut_ptr();
    let name_size = (h.name_size as usize).min(NEWNAME);
    let mut dupc: c_int = 1;

    // name for C code
    let mut val = Info_ValueForKey(userinfo, c"name".as_ptr());

    // trim user name (every access to newname goes through nn), and drop
    // every byte that is or filters to a `"': the info string refuses a value
    // with one after its byte filter (#687; with sv_highchars 0 a byte's low
    // seven bits, so 0xa2 is a `"'), and no rename of such a name could ever
    // be stored (#679)
    q_strlcpy(nn, val, NEWNAME);
    {
        let highchars = sv_highchars_integer();
        let mut r = nn;
        let mut w = nn;
        while *r != 0 {
            if *r != b'"' as c_char && (highchars != 0 || (*r as u8 & 127) != b'"') {
                *w = *r;
                w = w.add(1);
            }
            r = r.add(1);
        }
        *w = 0;
    }
    let mut p = nn;
    while *p == b' ' as c_char {
        p = p.add(1);
    }
    if p != nn && *p != 0 {
        let mut q = nn;
        while *p != 0 {
            *q = *p;
            q = q.add(1);
            p = p.add(1);
        }
        *q = 0;
    }

    let len = strlen(nn);
    if len != 0 {
        let mut p = nn.add(len - 1);
        while p != nn && *p == b' ' as c_char {
            p = p.sub(1);
        }
        *p.add(1) = 0;
    }

    if strcmp(val, nn) != 0 {
        Info_SetValueForKey(userinfo, c"name".as_ptr(), nn, maxsize);
        val = Info_ValueForKey(userinfo, c"name".as_ptr());
    }

    if *val == 0 || q_strcasecmp(val, c"console".as_ptr()) == 0 {
        Info_SetValueForKey(userinfo, c"name".as_ptr(), c"unnamed".as_ptr(), maxsize);
        val = Info_ValueForKey(userinfo, c"name".as_ptr());
    }

    // check to see if another user by the same name exists.  The check is on
    // the name as client_t's name will hold it, and each pass tests its own
    // rename whether or not the userinfo could store it: every rename is a
    // "(n)" no earlier pass tried and at most max_clients - 1 other clients
    // hold a name, so this ends within max_clients renames (#679).
    // The name starts as the userinfo's put through Info_SetValueForStarKey's
    // byte filter (the byte read unsigned, as the setter reads it, so with
    // sv_highchars 1 every byte above 13 is kept, 128 and up among them;
    // with sv_highchars 0 its low seven bits, dropped below 32), less every
    // `"', which the filter can make of a high byte and the setter would
    // refuse; so a stored rename is byte for byte this name.  The trim above already
    // dropped the `"' unless the trimmed name was too long to store.
    {
        let highchars = sv_highchars_integer();
        let mut r = val;
        let mut w = nm;
        while *r != 0 && w < nm.add(name_size - 1) {
            let mut c = *r as u8 as c_int;
            r = r.add(1);
            if highchars == 0 {
                c &= 127;
                if c < 32 {
                    continue;
                }
            }
            if c != b'"' as c_int && c > 13 {
                *w = c as c_char;
                w = w.add(1);
            }
        }
        *w = 0;
    }
    let clients = SvMainHw_Clients();
    loop {
        let mut i: c_int = 0;
        let mut client = clients;
        while i < h.max_clients {
            // spawned or still connecting (#688): two clients joining under
            // one name before either spawned both kept it
            let state = int_at(client, h.client_state);
            if (state == h.cs_spawned || state == h.cs_connected)
                && client != cl
                && q_strcasecmp(client.add(h.client_name).cast::<c_char>(), nm) == 0
            {
                break;
            }
            i += 1;
            client = client.add(h.client_size);
        }
        if i == h.max_clients {
            break;
        }
        // dup name: a "(n)" or "(nn)" prefix, read no further than the name
        // goes (#679)
        let mut ptr: *const c_char = nm;
        if *nm == b'(' as c_char && *nm.add(1) != 0 {
            if *nm.add(2) == b')' as c_char {
                ptr = nm.add(3);
            } else if *nm.add(2) != 0 && *nm.add(3) == b')' as c_char {
                ptr = nm.add(4);
            }
        }
        // limit to sizeof(cl->name) here to make it fit
        q_snprintf(nn, h.name_size, c"(%d)%-.40s".as_ptr(), dupc, ptr);
        dupc += 1;
        Info_SetValueForKey(userinfo, c"name".as_ptr(), nn, maxsize);
        q_strlcpy(nm, nn, name_size);
    }

    q_strlcpy(cl.add(h.client_name).cast::<c_char>(), nm, h.name_size);

    // rate command
    val = Info_ValueForKey(userinfo, c"rate".as_ptr());
    if *val != 0 {
        let mut i = atoi(val);
        if i < 500 {
            i = 500;
        }
        if i > 10000 {
            i = 10000;
        }
        *cl.add(h.client_netchan_rate).cast::<f64>() = 1.0 / i as f64;
    }

    // playerclass command
    val = Info_ValueForKey(userinfo, c"playerclass".as_ptr());
    if *val != 0 {
        let mut i = atoi(val);
        if i > h.class_demon && (SvMainHw_DmMode() != h.dm_siege || SvMainHw_ProgsHaveSiege() == 0) {
            i = h.class_paladin;
        }
        if i < 0 || i > h.max_player_class || (int_at(cl, h.client_portals) == 0 && i == h.class_demon) {
            i = 0;
        }
        let ent = edict_of(cl);
        let next = i as f32;
        *v_float(ent, h.v_next_playerclass) = next;
        *cl.add(h.client_next_playerclass).cast::<c_int>() = cvt_c(next);

        if *v_float(ent, h.v_health) > 0.0 {
            // an int is at most 11 characters; newname has 80
            sprintf(nn, c"%d".as_ptr(), int_at(cl, h.client_playerclass));
            Info_SetValueForKey(userinfo, c"playerclass".as_ptr(), nn, maxsize);
        }
    }

    // msg command
    val = Info_ValueForKey(userinfo, c"msg".as_ptr());
    if *val != 0 {
        *cl.add(h.client_messagelevel).cast::<c_int>() = atoi(val);
    }
}

// --- slice H2: packet filtering ----------------------------------------------

/// sv_main.c's `ipfilter_t`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct IpFilter {
    pub mask: c_uint,
    pub compare: c_uint,
}

/// sv_main.c's MAX_IPFILTERS, which no header carries.
const MAX_IPFILTERS: usize = 1024;

/// A free slot, as SV_AddIP_f looks for one and marks a refused address.
const FREE: c_uint = 0xffff_ffff;

static mut IPFILTERS: [IpFilter; MAX_IPFILTERS] = [IpFilter { mask: 0, compare: 0 }; MAX_IPFILTERS];
static mut NUMIPFILTERS: c_int = 0;

/// `cvar_t filterban = {"filterban", "1", CVAR_NONE}`, static in the C;
/// exported because sv_main_hw_target.c's I2 table names it, by which
/// SV_InitLocal registers it.
#[no_mangle]
pub static mut filterban: CvarC = CvarC {
    name: c"filterban".as_ptr(),
    string: c"1".as_ptr() as *mut c_char,
    flags: 0,
    value: 0.0,
    integer: 0,
    callback: None,
    next: core::ptr::null_mut(),
    default_string: core::ptr::null_mut(),
};

#[inline(always)]
fn ipfilters() -> *mut IpFilter {
    (&raw mut IPFILTERS).cast::<IpFilter>()
}

#[inline(always)]
fn print_normal() -> c_uint {
    f().print_normal as c_uint
}

/// StringToFilter: parses a dotted address into a mask and compare pair;
/// false, with a console complaint and `out' untouched, when it is not one.
unsafe fn string_to_filter(s: *const c_char, out: *mut IpFilter) -> bool {
    let mut s = s.cast::<u8>();
    let mut b = [0u8; 4];
    let mut m = [0u8; 4];

    let mut i = 0;
    while i < 4 {
        if !(*s).is_ascii_digit() {
            CON_Printf(print_normal(), c"Bad filter address: %s\n".as_ptr(), s);
            return false;
        }

        // atoi in place, where the C copied into an unbounded num[128]: see
        // DEPARTURE (H2)
        b[i] = atoi(s.cast()) as u8;
        while (*s).is_ascii_digit() {
            s = s.add(1);
        }
        if b[i] != 0 {
            m[i] = 255;
        }

        if *s == 0 {
            break;
        }
        s = s.add(1);
        i += 1;
    }

    (*out).mask = c_uint::from_ne_bytes(m);
    (*out).compare = c_uint::from_ne_bytes(b);

    true
}

/// addip <ip>
#[no_mangle]
pub unsafe extern "C" fn SV_AddIP_f() {
    let list = ipfilters();
    let n = &raw mut NUMIPFILTERS;

    let mut i: c_int = 0;
    while i < *n {
        if (*list.add(i as usize)).compare == FREE {
            break; // free spot
        }
        i += 1;
    }

    if i == *n {
        if *n == MAX_IPFILTERS as c_int {
            CON_Printf(print_normal(), c"IP filter list is full\n".as_ptr());
            return;
        }
        *n += 1;
    }

    let slot = list.add(i as usize);
    if !string_to_filter(Cmd_Argv(1), slot) {
        (*slot).compare = FREE;
    }
}

/// removeip <ip>
#[no_mangle]
pub unsafe extern "C" fn SV_RemoveIP_f() {
    let list = ipfilters();
    let n = &raw mut NUMIPFILTERS;
    let mut flt = IpFilter { mask: 0, compare: 0 };

    if !string_to_filter(Cmd_Argv(1), &mut flt) {
        return;
    }

    let mut i: c_int = 0;
    while i < *n {
        let e = *list.add(i as usize);
        if e.mask == flt.mask && e.compare == flt.compare {
            let mut j = i + 1;
            while j < *n {
                *list.add((j - 1) as usize) = *list.add(j as usize);
                j += 1;
            }
            *n -= 1;
            CON_Printf(print_normal(), c"Removed.\n".as_ptr());
            return;
        }
        i += 1;
    }

    CON_Printf(print_normal(), c"Didn't find %s.\n".as_ptr(), Cmd_Argv(1));
}

/// listip
#[no_mangle]
pub unsafe extern "C" fn SV_ListIP_f() {
    let list = ipfilters();

    CON_Printf(print_normal(), c"Filter list:\n".as_ptr());
    let mut i: c_int = 0;
    while i < NUMIPFILTERS {
        let b = (*list.add(i as usize)).compare.to_ne_bytes();
        CON_Printf(
            print_normal(),
            c"%3i.%3i.%3i.%3i\n".as_ptr(),
            b[0] as c_int,
            b[1] as c_int,
            b[2] as c_int,
            b[3] as c_int,
        );
        i += 1;
    }
}

/// writeip
#[no_mangle]
pub unsafe extern "C" fn SV_WriteIP_f() {
    let list = ipfilters();

    let name = FS_MakePath(f().fs_userdir, core::ptr::null_mut(), c"listip.cfg".as_ptr());
    CON_Printf(print_normal(), c"Writing %s.\n".as_ptr(), name);

    let fp = Sys_fopen(name, c"wb".as_ptr());
    if fp.is_null() {
        CON_Printf(print_normal(), c"Couldn't open %s\n".as_ptr(), name);
        return;
    }

    let mut i: c_int = 0;
    while i < NUMIPFILTERS {
        let b = (*list.add(i as usize)).compare.to_ne_bytes();
        fprintf(
            fp,
            c"addip %i.%i.%i.%i\n".as_ptr(),
            b[0] as c_int,
            b[1] as c_int,
            b[2] as c_int,
            b[3] as c_int,
        );
        i += 1;
    }

    fclose(fp);
}

/// SV_SendBan: tells net_from it is not being listened to.
#[no_mangle]
pub unsafe extern "C" fn SV_SendBan() {
    #[rustfmt::skip]
    let mut data: [u8; 15] = [
        0xff, 0xff, 0xff, 0xff, f().a2c_print as u8,
        b'\n', b'b', b'a', b'n', b'n', b'e', b'd', b'.', b'\n', 0,
    ];

    NET_SendPacket(15, data.as_mut_ptr().cast(), SvMainHw_NetFrom().cast::<NetAdrC>());
}

/// SV_FilterPacket: whether net_from's packet is refused.
#[no_mangle]
pub unsafe extern "C" fn SV_FilterPacket() -> c_int {
    let list = ipfilters();
    let ip = SvMainHw_NetFrom().add(f().netadr_ip);
    let input = c_uint::from_ne_bytes([*ip, *ip.add(1), *ip.add(2), *ip.add(3)]);
    let ban = (*(&raw const filterban)).integer;

    let mut i: c_int = 0;
    while i < NUMIPFILTERS {
        let e = *list.add(i as usize);
        if (input & e.mask) == e.compare {
            return ban;
        }
        i += 1;
    }

    (ban == 0) as c_int
}

// --- slice H3: connectionless packets ----------------------------------------

/// `cvar_t rcon_password = {"rcon_password", "", CVAR_NONE}`, static in the
/// C; exported because sv_main_hw_target.c's I2 table names it, by which
/// SV_InitLocal registers it.
#[no_mangle]
pub static mut rcon_password: CvarC = CvarC {
    name: c"rcon_password".as_ptr(),
    string: c"".as_ptr() as *mut c_char,
    flags: 0,
    value: 0.0,
    integer: 0,
    callback: None,
    next: core::ptr::null_mut(),
    default_string: core::ptr::null_mut(),
};

/// sv_main.c's LOG_HIGHWATER and LOG_FLUSH (`10*60', seconds), which no
/// header carries.
const LOG_HIGHWATER: c_int = 4096;
const LOG_FLUSH: c_int = 10 * 60;

/// The largest `MAX_DATAGRAM+64' SVC_Log's buffer has room for; HexenWorld's
/// is 1464, which the harness checks.
const LOG_DATA: usize = 4096;

/// SVC_RemoteCommand's `char remaining[1024]'.
const REMAINING: usize = 1024;

#[inline(always)]
fn net_from() -> *const NetAdrC {
    // SAFETY: the C shim only takes the address of the global net_from.
    unsafe { SvMainHw_NetFrom() }.cast()
}

#[inline(always)]
fn logsequence() -> *mut c_int {
    // SAFETY: the shim returns &svs and the target supplies offsetof(server_static_t, logsequence).
    unsafe { SvMainHw_Svs().add(f().svs_logsequence) }.cast()
}

#[inline(always)]
fn logtime() -> *mut f64 {
    // SAFETY: the shim returns &svs and the target supplies offsetof(server_static_t, logtime).
    unsafe { SvMainHw_Svs().add(f().svs_logtime) }.cast()
}

/// `&svs.log[n & 1]'.
#[inline(always)]
fn log_sizebuf(n: c_int) -> *mut SizeBufC {
    let h = f();
    // SAFETY: the target gives the offset and stride of svs.log; masking selects slot 0 or 1.
    unsafe { SvMainHw_Svs().add(h.svs_log + (n & 1) as usize * h.sizebuf_size) }.cast()
}

/// `svs.log_buf[n & 1]'.
#[inline(always)]
fn log_buf(n: c_int) -> *const c_char {
    let h = f();
    // SAFETY: the target gives the offset and stride of svs.log_buf; both masked slots exist.
    unsafe { SvMainHw_Svs().add(h.svs_log_buf + (n & 1) as usize * h.log_buf_size) }.cast()
}

/// `c[0] == ch && (c[1] == 0 || c[1] == '\n')', c[0] read as the C's char
/// and c[1] only when c[0] matched.
#[inline(always)]
unsafe fn one_char_token(c: *const c_char, ch: c_int) -> bool {
    *c as c_int == ch && (*c.add(1) == 0 || *c.add(1) == b'\n' as c_char)
}

/// SVC_Status: responds with all the info that qplug or qspy can see.  This
/// message can be up to around 5k with worst case string lengths.
unsafe fn svc_status() {
    let h = f();

    Cmd_TokenizeString(c"status".as_ptr());
    SV_BeginRedirect(h.rd_packet);
    CON_Printf(print_normal(), c"%s\n".as_ptr(), SvMainHw_Svs().add(h.svs_info));
    let clients = SvMainHw_Clients();
    let mut i: c_int = 0;
    while i < h.max_clients {
        let cl = clients.add(i as usize * h.client_size);
        let state = int_at(cl, h.client_state);
        if (state == h.cs_connected || state == h.cs_spawned) && int_at(cl, h.client_spectator) == 0 {
            let userinfo = cl.add(h.client_userinfo).cast::<c_char>();
            let top = atoi(Info_ValueForKey(userinfo, c"topcolor".as_ptr()));
            let bottom = atoi(Info_ValueForKey(userinfo, c"bottomcolor".as_ptr()));
            let ping = SV_CalcPing(cl);
            // `(int)(realtime - cl->connection_started)/60': the cast binds
            // first, so the division is the int's, truncating
            let since = SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>();
            CON_Printf(
                print_normal(),
                c"%i %i %i %i \"%s\" \"%s\" %i %i\n".as_ptr(),
                int_at(cl, h.client_userid),
                int_at(cl, h.client_old_frags),
                cvt_c_f64(since) / 60,
                ping,
                cl.add(h.client_name).cast::<c_char>(),
                Info_ValueForKey(userinfo, c"skin".as_ptr()),
                top,
                bottom,
            );
        }
        i += 1;
    }
    SV_EndRedirect();
}

/// SV_CheckLog: swaps the fraglog buffers when the current one is almost
/// full, or ten minutes have passed and something is still sitting there.
#[no_mangle]
pub unsafe extern "C" fn SV_CheckLog() {
    let seq = logsequence();
    let mut sz = log_sizebuf(*seq);

    // bump sequence if allmost full, or ten minutes have passed and
    // there is something still sitting there
    if (*sz).cursize > LOG_HIGHWATER || (SvMainHw_Realtime() - *logtime() > LOG_FLUSH as f64 && (*sz).cursize != 0) {
        // swap buffers and bump sequence
        *logtime() = SvMainHw_Realtime();
        *seq = (*seq).wrapping_add(1);
        sz = log_sizebuf(*seq);
        (*sz).cursize = 0;
        CON_Printf(print_normal(), c"beginning fraglog sequence %i\n".as_ptr(), *seq);
    }
}

/// SVC_Log: responds with all the logged frags for ranking programs.  If a
/// sequence number is passed as a parameter and it is the same as the
/// current sequence, an A2A_NACK is returned instead of the data.
unsafe fn svc_log() {
    let h = f();
    let mut data = [0 as c_char; LOG_DATA];
    let size = (h.max_datagram as usize + 64).min(LOG_DATA);

    let seq = if Cmd_Argc() == 2 { atoi(Cmd_Argv(1)) } else { -1 };

    if seq == (*logsequence()).wrapping_sub(1) || SvMainHw_FragLogFile().is_null() {
        // they already have this data, or we aren't logging frags
        data[0] = h.a2a_nack as c_char;
        NET_SendPacket(1, data.as_mut_ptr().cast(), net_from());
        return;
    }

    CON_Printf(
        h.print_devel as c_uint,
        c"sending log %i to %s\n".as_ptr(),
        (*logsequence()).wrapping_sub(1),
        NET_AdrToString(net_from()),
    );

    q_snprintf(data.as_mut_ptr(), size, c"stdlog %i\n".as_ptr(), (*logsequence()).wrapping_sub(1));
    q_strlcat(data.as_mut_ptr(), log_buf((*logsequence()).wrapping_sub(1)), size);

    NET_SendPacket((strlen(data.as_ptr()) + 1) as c_int, data.as_mut_ptr().cast(), net_from());
}

/// SVC_Ping: just responds with an acknowledgement.
unsafe fn svc_ping() {
    let mut data = f().a2a_ack as c_char;

    NET_SendPacket(1, (&raw mut data).cast(), net_from());
}

/// Rcon_Validate: 1 when rcon_password is set and Cmd_Argv(1) is it.
unsafe fn rcon_validate() -> c_int {
    let password = (*(&raw const rcon_password)).string;

    if *password == 0 {
        return 0;
    }

    if strcmp(Cmd_Argv(1), password) != 0 {
        return 0;
    }

    1
}

/// SVC_RemoteCommand: a client issued an rcon command.  Shift down the
/// remaining args, redirect all printfs.
unsafe fn svc_remote_command() -> VmResult<()> {
    let h = f();
    let message = SvMainHw_NetMessage();

    if rcon_validate() == 0 {
        CON_Printf(
            print_normal(),
            c"Bad rcon from %s:\n%s\n".as_ptr(),
            NET_AdrToString(net_from()),
            (*message).data.add(4),
        );
        SV_BeginRedirect(h.rd_packet);
        CON_Printf(print_normal(), c"Bad rcon_password.\n".as_ptr());
    } else {
        CON_Printf(
            print_normal(),
            c"Rcon from %s:\n%s\n".as_ptr(),
            NET_AdrToString(net_from()),
            (*message).data.add(4),
        );
        SV_BeginRedirect(h.rd_packet);
        let mut remaining = [0 as c_char; REMAINING];

        let mut i: c_int = 2;
        while i < Cmd_Argc() {
            q_strlcat(remaining.as_mut_ptr(), Cmd_Argv(i), REMAINING);
            q_strlcat(remaining.as_mut_ptr(), c" ".as_ptr(), REMAINING);
            i += 1;
        }

        execute_string(remaining.as_ptr(), h.src_command)?;
    }

    SV_EndRedirect();
    Ok(())
}

// SV_ConnectionlessPacket: a connectionless packet has four leading 0xff
// characters to distinguish it from a game channel.  Clients that are in
// the game can still send connectionless packets.
crate::vm_export!(SV_ConnectionlessPacket, SV_TryConnectionlessPacket, connectionless_packet());

unsafe fn connectionless_packet() -> VmResult<()> {
    let h = f();

    MSG_BeginReading();
    MSG_ReadLong(); // skip the -1 marker

    let s = MSG_ReadStringLine();

    Cmd_TokenizeString(s);

    let c = Cmd_Argv(0);

    if strcmp(c, c"ping".as_ptr()) == 0 || one_char_token(c, h.a2a_ping) {
        svc_ping();
        return Ok(());
    }
    if one_char_token(c, h.a2a_ack) {
        CON_Printf(print_normal(), c"A2A_ACK from %s\n".as_ptr(), NET_AdrToString(net_from()));
    } else if *c as c_int == h.a2s_echo {
        let message = SvMainHw_NetMessage();
        NET_SendPacket((*message).cursize, (*message).data.cast(), net_from());
    } else if strcmp(c, c"status".as_ptr()) == 0 {
        svc_status();
    } else if strcmp(c, c"log".as_ptr()) == 0 {
        svc_log();
    } else if strcmp(c, c"connect".as_ptr()) == 0 {
        direct_connect()?;
    } else if strcmp(c, c"rcon".as_ptr()) == 0 {
        svc_remote_command()?;
    } else {
        CON_Printf(
            print_normal(),
            c"bad connectionless packet from %s:\n%s\n".as_ptr(),
            NET_AdrToString(net_from()),
            s,
        );
    }
    Ok(())
}

// --- slice H4a: the client drop and the frame helpers ------------------------

/// `cvar_t timeout = {"timeout", "65", CVAR_NONE}`, seconds without any
/// message; static in the C, exported because sv_main_hw_target.c's I2
/// table names it, by which SV_InitLocal registers it.
#[no_mangle]
pub static mut timeout: CvarC = CvarC::new(c"timeout", c"65", 0);

/// `cvar_t zombietime = {"zombietime", "2", CVAR_NONE}`, seconds to sink
/// messages after disconnect; likewise.
#[no_mangle]
pub static mut zombietime: CvarC = CvarC::new(c"zombietime", c"2", 0);

/// `cvar_t password = {"password", "", CVAR_NONE}`, the password for
/// entering the game; SV_InitLocal registers it and SVC_DirectConnect reads
/// it.  Exported as `password'; named apart here because
/// Rcon_Validate's local of that name may not shadow a static.
#[export_name = "password"]
pub static mut PASSWORD: CvarC = CvarC::new(c"password", c"", 0);

/// `cvar_t spectator_password = {"spectator_password", "", CVAR_NONE}`, the
/// password for entering as a spectator; likewise.
#[export_name = "spectator_password"]
pub static mut SPECTATOR_PASSWORD: CvarC = CvarC::new(c"spectator_password", c"", 0);

/// `EDICT_TO_PROG(e)`: `(byte *)e - (byte *)sv.edicts`, stored to an int.
#[inline(always)]
unsafe fn edict_to_prog(e: *mut u8) -> c_int {
    (e as isize).wrapping_sub(SvMainHw_SvEdicts() as isize) as c_int
}

// SV_DropClient: called when the player is totally leaving the server,
// either willingly or unwillingly.  This is NOT called if the entire server
// is quitting or crashing.
crate::vm_export!(SV_DropClient, SV_TryDropClient, drop_client(drop: *mut u8));

pub(crate) unsafe fn drop_client(drop: *mut u8) -> VmResult<()> {
    let h = f();

    // add the disconnect
    MSG_WriteByte(drop.add(h.client_netchan_message).cast::<SizeBufC>(), h.msg_disconnect);

    if int_at(drop, h.client_state) == h.cs_spawned {
        if int_at(drop, h.client_spectator) == 0 {
            // call the prog function for removing a client
            // this will set the body to a dead frame, among other things
            *SvMainHw_GlobalSelf() = edict_to_prog(edict_of(drop));
            execute(SvMainHw_ClientDisconnect(), c"ClientDisconnect".as_ptr())?;
        } else if SvMainHw_SpectatorDisconnect() != 0 {
            *SvMainHw_GlobalSelf() = edict_to_prog(edict_of(drop));
            execute(SvMainHw_SpectatorDisconnect(), c"SpectatorDisconnect".as_ptr())?;
        }
    } else if SvMainHw_DmMode() == h.dm_siege && SvMainHw_ProgsHaveSiege() != 0 {
        let ent = edict_of(drop);
        if *PR_GetString(*ent.add(h.edict_v + h.v_puzzle_inv1).cast::<c_int>()) != 0 {
            // this guy has a puzzle piece, call this function anyway
            // to make sure he leaves it behind
            CON_Printf(print_normal(), c"Client in unspawned state had puzzle piece, forcing drop\n".as_ptr());
            *SvMainHw_GlobalSelf() = edict_to_prog(edict_of(drop));
            execute(SvMainHw_ClientDisconnect(), c"ClientDisconnect".as_ptr())?;
        }
    }

    let name = drop.add(h.client_name).cast::<c_char>();
    if int_at(drop, h.client_spectator) != 0 {
        CON_Printf(print_normal(), c"Spectator %s removed\n".as_ptr(), name);
    } else {
        CON_Printf(print_normal(), c"Client %s removed\n".as_ptr(), name);
    }

    let download = drop.add(h.client_download).cast::<*mut CFile>();
    if !(*download).is_null() {
        fclose(*download);
        *download = core::ptr::null_mut();
    }

    *drop.add(h.client_state).cast::<c_int>() = h.cs_zombie; // become free in a few seconds
    *drop.add(h.client_connection_started).cast::<f64>() = SvMainHw_Realtime(); // for zombie timeout

    *drop.add(h.client_old_frags).cast::<c_int>() = 0;
    *v_float(edict_of(drop), h.v_frags) = 0.0;
    *name = 0;
    core::ptr::write_bytes(drop.add(h.client_userinfo), 0, h.userinfo_size);

    // send notification to all remaining clients
    SV_FullClientUpdate(drop, SvMainHw_ReliableDatagram());
    Ok(())
}

// SV_CheckTimeouts: drops a connected or spawned client no packet has come
// from in timeout.value seconds, and frees a zombie (a dropped client
// whose final reliable message may still need resending) after
// zombietime.value seconds.
crate::vm_export!(SV_CheckTimeouts, SV_TryCheckTimeouts, check_timeouts());

unsafe fn check_timeouts() -> VmResult<()> {
    let h = f();

    // `float droptime = realtime - timeout.value': the double difference
    // narrowed to float
    let droptime = (SvMainHw_Realtime() - (*(&raw const timeout)).value as f64) as f32;

    let clients = SvMainHw_Clients();
    let mut i: c_int = 0;
    while i < h.max_clients {
        let cl = clients.add(i as usize * h.client_size);
        let state = int_at(cl, h.client_state);
        if (state == h.cs_connected || state == h.cs_spawned)
            && *cl.add(h.client_netchan_last_received).cast::<f32>() < droptime
        {
            SV_BroadcastPrintf(h.print_high, c"%s timed out\n".as_ptr(), cl.add(h.client_name).cast::<c_char>());
            drop_client(cl)?;
            *cl.add(h.client_state).cast::<c_int>() = h.cs_free; // don't bother with zombie state
        }
        if int_at(cl, h.client_state) == h.cs_zombie
            && SvMainHw_Realtime() - *cl.add(h.client_connection_started).cast::<f64>()
                > (*(&raw const zombietime)).value as f64
        {
            *cl.add(h.client_state).cast::<c_int>() = h.cs_free; // can now be reused
        }
        i += 1;
    }
    Ok(())
}

/// SV_GetConsoleCommands: adds the lines typed at the server's terminal
/// exactly as if they had been typed at the console.
#[no_mangle]
pub unsafe extern "C" fn SV_GetConsoleCommands() {
    loop {
        let cmd = Sys_ConsoleInput();
        if cmd.is_null() {
            break;
        }
        Cbuf_AddText(cmd);
    }
}

/// SV_CheckVars: when password or spectator_password has changed, sets
/// svs.info's needpass to which of the two are set (1 and 2), or removes it.
#[no_mangle]
pub unsafe extern "C" fn SV_CheckVars() {
    let h = f();
    let pw = &raw mut PASSWORD;
    let spw = &raw mut SPECTATOR_PASSWORD;
    let changed = h.cvar_changed as c_uint;

    if ((*pw).flags | (*spw).flags) & changed == 0 {
        return;
    }

    (*pw).flags &= !changed;
    (*spw).flags &= !changed;

    let mut v: c_int = 0;
    if *(*pw).string != 0 && strcmp((*pw).string, c"none".as_ptr()) != 0 {
        v |= 1;
    }
    if *(*spw).string != 0 && strcmp((*spw).string, c"none".as_ptr()) != 0 {
        v |= 2;
    }

    CON_Printf(print_normal(), c"Updated needpass.\n".as_ptr());
    let info = SvMainHw_Svs().add(h.svs_info).cast::<c_char>();
    let size = h.max_serverinfo_string as usize;
    if v == 0 {
        Info_SetValueForKey(info, c"needpass".as_ptr(), c"".as_ptr(), size);
    } else {
        Info_SetValueForKey(info, c"needpass".as_ptr(), va(c"%i".as_ptr(), v), size);
    }
}

// --- slice H4b: the connection request ---------------------------------------

/// SVC_DirectConnect's `char userinfo[1024]`.
const CONNECT_USERINFO: usize = 1024;

/// The largest sizeof (client_t) the stand-in for the C's `client_t temp`
/// has room for.  HexenWorld's is about 314 KB; the harness checks it fits,
/// and client_temp stops the server if a build's does not.
const CLIENT_TEMP: usize = 1 << 20;

/// SVC_DirectConnect's `client_t temp`, built before a slot is chosen and
/// then copied into it.  A static rather than the stack: the C's 314 KB local
/// is more than a Rust frame should take.  The function is not reentrant
/// (SV_ReadPackets reaches it one packet at a time, and nothing it calls
/// reads a packet), so one buffer serves.  Aligned for any client_t member.
#[repr(C, align(16))]
struct ClientTemp([u8; CLIENT_TEMP]);

static mut CLIENT_TEMP_BUF: ClientTemp = ClientTemp([0; CLIENT_TEMP]);

/// CLIENT_TEMP_BUF, for a client_t of `client_size` bytes.  The harness
/// checks sizeof (client_t) fits, but only where the harness runs; a
/// client_t grown past the buffer in a build the harness never saw stops the
/// server here rather than writing past the static.
unsafe fn client_temp(client_size: usize) -> *mut u8 {
    if client_size > CLIENT_TEMP {
        SV_Error(
            c"SVC_DirectConnect: client_t is %lu bytes, its temp buffer holds %lu".as_ptr(),
            client_size as core::ffi::c_ulong,
            CLIENT_TEMP as core::ffi::c_ulong,
        );
    }
    (&raw mut CLIENT_TEMP_BUF).cast::<u8>()
}

// Reserve byte zero for the protocol opcode. No trailing NUL goes on the wire.
unsafe fn connect_reply<const N: usize>(adr: *const NetAdrC, op: c_int, mut packet: [u8; N]) {
    packet[0] = op as u8;
    Netchan_OutOfBand(adr, N as c_int, packet.as_mut_ptr());
}

/// SVC_DirectConnect's `static int userid`, so every client gets a unique
/// id.
static mut USERID: c_int = 0;

// SVC_DirectConnect: a connection request that did not come from the
// master.  Reads the tokens SV_ConnectionlessPacket made: Cmd_Argv(1) is
// the client's qport (stored as portals), Cmd_Argv(2) its userinfo.
crate::vm_export!(SVC_DirectConnect, SVC_TryDirectConnect, direct_connect());

unsafe fn direct_connect() -> VmResult<()> {
    let h = f();
    let mut userinfo = [0 as c_char; CONNECT_USERINFO];
    let ui = userinfo.as_mut_ptr();
    let spectator: c_int;

    q_strlcpy(ui, Cmd_Argv(2), CONNECT_USERINFO);

    // check for password or spectator_password
    let s = Info_ValueForKey(ui, c"spectator".as_ptr());
    if *s != 0 && strcmp(s, c"0".as_ptr()) != 0 {
        let spw = &raw const SPECTATOR_PASSWORD;
        if *(*spw).string != 0
            && q_strcasecmp((*spw).string, c"none".as_ptr()) != 0
            && strcmp((*spw).string, s) != 0
        {
            // failed
            CON_Printf(print_normal(), c"%s:spectator password failed\n".as_ptr(), NET_AdrToString(net_from()));
            connect_reply(net_from(), h.a2c_print, *b"\0\nrequires a spectator password\n\n");
            return Ok(());
        }
        Info_SetValueForStarKey(ui, c"*spectator".as_ptr(), c"1".as_ptr(), h.max_info_string as usize);
        spectator = 1;
        Info_RemoveKey(ui, c"spectator".as_ptr()); // remove passwd
    } else {
        let s = Info_ValueForKey(ui, c"password".as_ptr());
        let pw = &raw const PASSWORD;
        if *(*pw).string != 0 && q_strcasecmp((*pw).string, c"none".as_ptr()) != 0 && strcmp((*pw).string, s) != 0 {
            CON_Printf(print_normal(), c"%s:password failed\n".as_ptr(), NET_AdrToString(net_from()));
            connect_reply(net_from(), h.a2c_print, *b"\0\nserver requires a password\n\n");
            return Ok(());
        }
        spectator = 0;
        Info_RemoveKey(ui, c"password".as_ptr()); // remove passwd
    }

    let adr: NetAdrC = core::ptr::read(net_from());
    let userid = &raw mut USERID;
    *userid = (*userid).wrapping_add(1); // so every client gets a unique id

    let temp = client_temp(h.client_size);
    core::ptr::write_bytes(temp, 0, h.client_size);

    *temp.add(h.client_userid).cast::<c_int>() = *userid;
    *temp.add(h.client_portals).cast::<c_int>() = atoi(Cmd_Argv(1));

    // works properly
    if SvMainHw_HighChars() == 0 {
        let mut p = temp.add(h.client_userinfo);
        let end = temp.add(h.client_userinfo + h.userinfo_size - 1);
        let mut q = ui.cast::<u8>().cast_const();
        while *q != 0 && p < end {
            if *q > 31 && *q <= 127 {
                *p = *q;
                p = p.add(1);
            }
            q = q.add(1);
        }
    } else {
        q_strlcpy(temp.add(h.client_userinfo).cast::<c_char>(), ui, h.userinfo_size);
    }

    // if there is already a slot for this ip, drop it
    let clients = SvMainHw_Clients();
    let mut i: c_int = 0;
    while i < h.max_clients {
        let cl = clients.add(i as usize * h.client_size);
        if int_at(cl, h.client_state) != h.cs_free
            && NET_CompareAdr(&adr, cl.add(h.client_netchan_remote_address).cast::<NetAdrC>()) != 0
        {
            CON_Printf(print_normal(), c"%s:reconnect\n".as_ptr(), NET_AdrToString(&adr));
            drop_client(cl)?;
            break;
        }
        i += 1;
    }

    // count up the clients and spectators
    let mut nclients: c_int = 0;
    let mut spectators: c_int = 0;
    let mut i: c_int = 0;
    while i < h.max_clients {
        let cl = clients.add(i as usize * h.client_size);
        if int_at(cl, h.client_state) != h.cs_free {
            if int_at(cl, h.client_spectator) != 0 {
                spectators += 1;
            } else {
                nclients += 1;
            }
        }
        i += 1;
    }

    // if at server limits, refuse connection.  The third test's new value
    // subtracts maxspectators where maxclients was meant: see C SEMANTICS
    // KEPT (H4b).
    let maxclients = SvMainHw_MaxClients();
    let maxspectators = SvMainHw_MaxSpectators();
    if (*maxclients).integer > h.max_clients {
        Cvar_SetValueQuick(maxclients, h.max_clients as f32);
    }
    if (*maxspectators).integer > h.max_clients {
        Cvar_SetValueQuick(maxspectators, h.max_clients as f32);
    }
    if (*maxspectators).integer.wrapping_add((*maxclients).integer) > h.max_clients {
        Cvar_SetValueQuick(
            maxspectators,
            h.max_clients.wrapping_sub((*maxspectators).integer).wrapping_add((*maxclients).integer) as f32,
        );
    }
    if (spectator != 0 && spectators >= (*maxspectators).integer)
        || (spectator == 0 && nclients >= (*maxclients).integer)
    {
        CON_Printf(print_normal(), c"%s:full connect\n".as_ptr(), NET_AdrToString(&adr));
        connect_reply(&adr, h.a2c_print, *b"\0\nserver is full\n\n");
        return Ok(());
    }

    // find a client slot
    let mut newcl: *mut u8 = core::ptr::null_mut();
    let mut i: c_int = 0;
    while i < h.max_clients {
        let cl = clients.add(i as usize * h.client_size);
        if int_at(cl, h.client_state) == h.cs_free {
            newcl = cl;
            break;
        }
        i += 1;
    }
    if newcl.is_null() {
        CON_Printf(print_normal(), c"WARNING: miscounted available clients\n".as_ptr());
        return Ok(());
    }

    // build a new connection
    // accept the new client
    // this is the only place a client_t is ever initialized
    core::ptr::copy_nonoverlapping(temp.cast_const(), newcl, h.client_size);

    let protocol = SvMainHw_Protocol();
    let newproto = newcl.add(h.client_protocol).cast::<c_int>();
    if protocol != 0 {
        *newproto = protocol;
    } else {
        // "A" (PROTOCOL_VERSION_HEXENWAIL_1) before "c" (PROTOCOL_VERSION_EXT):
        // the reasons are the C's comment, kept in
        // engine/rust/sv_main_hw/tests/sv_main_hw_h4b.c
        let s = Info_ValueForKey(ui, c"*cap".as_ptr());
        *newproto = if !strstr(s, c"A".as_ptr()).is_null() {
            h.protocol_version_hexenwail_1
        } else if !strstr(s, c"c".as_ptr()).is_null() {
            h.protocol_version_ext
        } else {
            h.protocol_version
        };
    }

    connect_reply(&adr, h.s2c_connection, [0]);

    let edictnum = ((newcl as usize - clients as usize) / h.client_size) as c_int + 1;

    Netchan_Setup(newcl.add(h.client_netchan).cast(), &adr);

    *newcl.add(h.client_state).cast::<c_int>() = h.cs_connected;

    let datagram = newcl.add(h.client_datagram).cast::<SizeBufC>();
    SZ_Init(datagram, newcl.add(h.client_datagram_buf), h.datagram_buf_size as c_int);
    (*datagram).allowoverflow = 1;

    // spectator mode can ONLY be set at join time
    *newcl.add(h.client_spectator).cast::<c_int>() = spectator;

    let ent = EDICT_NUM(edictnum);
    *newcl.add(h.client_edict).cast::<*mut u8>() = ent;
    ED_ClearEdict(ent);

    // parse some info from the info strings
    SV_ExtractFromUserinfo(newcl);

    // JACK: Init the floodprot stuff.
    let whensaid = newcl.add(h.client_whensaid).cast::<f64>();
    let mut i: c_int = 0;
    while i < h.whensaid_count {
        *whensaid.add(i as usize) = 0.0;
        i += 1;
    }
    *newcl.add(h.client_whensaidhead).cast::<c_int>() = 0;
    *newcl.add(h.client_lockedtill).cast::<f64>() = 0.0;

    // call the progs to get default spawn parms for the new client
    execute(SvMainHw_SetNewParms(), c"SetNewParms".as_ptr())?;
    // copied as bits: parm3 is a string_t the progs keep among the floats,
    // and the C's float load and store moves any bit pattern unchanged
    let parm = SvMainHw_Parms();
    let spawn_parms = newcl.add(h.client_spawn_parms).cast::<u32>();
    let mut i: c_int = 0;
    while i < h.num_spawn_parms {
        *spawn_parms.add(i as usize) = *parm.add(i as usize);
        i += 1;
    }

    let name = newcl.add(h.client_name).cast::<c_char>();
    if int_at(newcl, h.client_spectator) != 0 {
        CON_Printf(print_normal(), c"Spectator %s connected\n".as_ptr(), name);
    } else {
        CON_Printf(h.print_devel as c_uint, c"Client %s connected\n".as_ptr(), name);
    }
    Ok(())
}

// --- slice H4c: the packet reader and the frame -------------------------------

/// SV_Frame's `static double start, end`: the times its last call began and
/// ended, so the idle time between frames can be counted.
static mut START: f64 = 0.0;
static mut END: f64 = 0.0;

/// `svs.stats.<member>`, at the facts' offset.
#[inline(always)]
unsafe fn stats_at<T>(member: usize) -> *mut T {
    SvMainHw_Svs().add(f().svs_stats + member).cast::<T>()
}

/// SV_ReadPackets: reads every packet waiting, refusing the filtered
/// senders, handing connectionless packets to SV_ConnectionlessPacket and a
/// connected client's to its channel and SV_ExecuteClientMessage.
unsafe fn sv_read_packets() -> VmResult<()> {
    let h = f();

    while NET_GetPacket() != 0 {
        if SV_FilterPacket() != 0 {
            SV_SendBan(); // tell them we aren't listening...
            continue;
        }

        // check for connectionless packet (0xffffffff) first.  The C reads
        // the first four bytes as an int whatever cursize is; so does this.
        let message = SvMainHw_NetMessage();
        if (*message).data.cast::<c_int>().read_unaligned() == -1 {
            connectionless_packet()?;
            continue;
        }

        // check for packets from connected clients
        let clients = SvMainHw_Clients();
        let mut i: c_int = 0;
        while i < h.max_clients {
            let cl = clients.add(i as usize * h.client_size);
            i += 1;
            if int_at(cl, h.client_state) == h.cs_free {
                continue;
            }
            if NET_CompareAdr(net_from(), cl.add(h.client_netchan_remote_address).cast::<NetAdrC>()) == 0 {
                continue;
            }
            if Netchan_Process(cl.add(h.client_netchan).cast()) != 0 {
                // this is a valid, sequenced packet, so process it
                let packets = stats_at::<c_int>(h.stats_packets);
                *packets = (*packets).wrapping_add(1);
                *cl.add(h.client_send_message).cast::<c_int>() = 1; // reply at end of frame
                if int_at(cl, h.client_state) != h.cs_zombie {
                    execute_client_message(cl)?;
                }
            }
            break;
        }

        // a packet not from a known client is dropped without a word
    }
    Ok(())
}

// SV_Frame: one server frame of `time` seconds.
crate::vm_export!(SV_Frame, SV_TryFrame, frame(time: f32));

unsafe fn frame(time: f32) -> VmResult<()> {
    let h = f();

    START = Sys_DoubleTime();
    let idle = stats_at::<f64>(h.stats_idle);
    *idle += START - END;

    // keep the random time dependent
    rand();

    // decide the simulation time
    *SvMainHw_RealtimeAddr() += time as f64;
    *SvMainHw_SvTimeAddr() += time as f64;

    // check timeouts
    check_timeouts()?;

    // toggle the log buffer if full
    SV_CheckLog();

    // move autonomous things around if enough time has passed
    physics_frame_hw()?;

    // get packets
    sv_read_packets()?;

    // check for commands typed to the host
    SV_GetConsoleCommands();

    // process console commands
    execute_buffer()?;

    SV_CheckVars();

    // send messages back to the clients that had packets read this frame
    send_client_messages()?;

    // send a heartbeat to the master if needed
    Master_Heartbeat();

    // collect timing statistics
    END = Sys_DoubleTime();
    let active = stats_at::<f64>(h.stats_active);
    *active += END - START;
    let count = stats_at::<c_int>(h.stats_count);
    *count = (*count).wrapping_add(1);
    if *count == h.statframes {
        *stats_at::<f64>(h.stats_latched_active) = *stats_at::<f64>(h.stats_active);
        *stats_at::<f64>(h.stats_latched_idle) = *stats_at::<f64>(h.stats_idle);
        *stats_at::<c_int>(h.stats_latched_packets) = *stats_at::<c_int>(h.stats_packets);
        *stats_at::<f64>(h.stats_active) = 0.0;
        *stats_at::<f64>(h.stats_idle) = 0.0;
        *stats_at::<c_int>(h.stats_packets) = 0;
        *stats_at::<c_int>(h.stats_count) = 0;
    }
    Ok(())
}

// --- slice I1: the masters, the final message, the shutdown and the network --

/// sv_main.c's HEARTBEAT_SECONDS, which no header carries.
const HEARTBEAT_SECONDS: c_int = 300;

/// `&svs.last_heartbeat`.
#[inline(always)]
fn last_heartbeat() -> *mut f64 {
    // SAFETY: the shim returns &svs and the target supplies the offset of its last_heartbeat field.
    unsafe { SvMainHw_Svs().add(f().svs_last_heartbeat) }.cast()
}

/// `&master_adr[i]`.
#[inline(always)]
unsafe fn master_adr(i: c_int) -> *mut NetAdrC {
    SvMainHw_MasterAdr().add(i as usize * f().netadr_size).cast::<NetAdrC>()
}

/// `master_adr[i].port`, at the facts' offset.
#[inline(always)]
unsafe fn master_port(a: *const NetAdrC) -> u16 {
    a.cast::<u8>().add(f().netadr_port).cast::<u16>().read_unaligned()
}

/// Master_Heartbeat: every HEARTBEAT_SECONDS, tells each master the server
/// is up and how many clients it has.
#[no_mangle]
pub unsafe extern "C" fn Master_Heartbeat() {
    let h = f();
    let mut text = [0 as c_char; 32];

    if SvMainHw_Realtime() - *last_heartbeat() < HEARTBEAT_SECONDS as f64 {
        return; // not time to send yet
    }

    *last_heartbeat() = SvMainHw_Realtime();

    // count active users
    let clients = SvMainHw_Clients();
    let mut active: c_int = 0;
    let mut i: c_int = 0;
    while i < h.max_clients {
        let state = int_at(clients.add(i as usize * h.client_size), h.client_state);
        if state == h.cs_connected || state == h.cs_spawned {
            active += 1;
        }
        i += 1;
    }

    let sequence = SvMainHw_Svs().add(h.svs_heartbeat_sequence).cast::<c_int>();
    *sequence = (*sequence).wrapping_add(1);
    q_snprintf(
        text.as_mut_ptr(),
        text.len(),
        c"%c\n%i\n%i\n".as_ptr(),
        h.s2m_heartbeat,
        *sequence,
        active,
    );

    // send to group master
    let mut i: c_int = 0;
    while i < h.max_masters {
        let adr = master_adr(i);
        if master_port(adr) != 0 {
            CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));
            NET_SendPacket(strlen(text.as_ptr()) as c_int, text.as_mut_ptr().cast(), adr);
        }
        i += 1;
    }
}

/// Master_Shutdown: tells each master the server is going down.
unsafe fn master_shutdown() {
    let h = f();
    // The C sends a static array; NET_SendPacket only reads it.
    let mut text: [c_char; 4] = [h.s2m_shutdown as c_char, b'\n' as c_char, 0, 0];

    // send to group master
    let mut i: c_int = 0;
    while i < h.max_masters {
        let adr = master_adr(i);
        if master_port(adr) != 0 {
            // "heartbeat", as the C prints it
            CON_Printf(print_normal(), c"Sending heartbeat to %s\n".as_ptr(), NET_AdrToString(adr));
            NET_SendPacket(3, text.as_mut_ptr().cast(), adr);
        }
        i += 1;
    }
}

/// SV_FinalMessage: sends `message` and a disconnect to every spawned
/// client at once, through net_message, before the server goes down.
#[no_mangle]
pub unsafe extern "C" fn SV_FinalMessage(message: *const c_char) {
    let h = f();
    let msg = SvMainHw_NetMessage();

    SZ_Clear(msg);
    MSG_WriteByte(msg, h.msg_print);
    MSG_WriteByte(msg, h.print_high);
    MSG_WriteString(msg, message);
    MSG_WriteByte(msg, h.msg_disconnect);

    let clients = SvMainHw_Clients();
    let mut i: c_int = 0;
    while i < h.max_clients {
        let cl = clients.add(i as usize * h.client_size);
        // client_state_t has no negative enumerator, so GCC compares it unsigned
        if int_at(cl, h.client_state) as c_uint >= h.cs_spawned as c_uint {
            Netchan_Transmit(cl.add(h.client_netchan).cast(), (*msg).cursize, (*msg).data);
        }
        i += 1;
    }
}

/// SV_Shutdown: tells the masters, closes the log files and shuts the
/// network down, before Sys_Quit or Sys_Error.
#[no_mangle]
pub unsafe extern "C" fn SV_Shutdown() {
    master_shutdown();
    let logfile = SvMainHw_LogFileAddr();
    if !(*logfile).is_null() {
        fclose(*logfile);
        *logfile = core::ptr::null_mut();
    }
    if !SvMainHw_FragLogFile().is_null() {
        fclose(SvMainHw_FragLogFile());
        // sv_logfile, not sv_fraglogfile: kept as the C does
        *logfile = core::ptr::null_mut();
    }
    NET_Shutdown();
}

/// SV_InitNet: opens the server's port (PORT_SERVER, or -port's) and the
/// channels, and has the first heartbeat go out at once.
#[no_mangle]
pub unsafe extern "C" fn SV_InitNet() {
    let h = f();

    let mut port = h.port_server;
    let p = COM_CheckParm(c"-port".as_ptr());
    if p != 0 && p < SvMainHw_Argc().wrapping_sub(1) {
        port = atoi(*SvMainHw_Argv().offset(p as isize + 1));
        CON_Printf(print_normal(), c"Port: %i\n".as_ptr(), port);
    }
    NET_Init(port);

    Netchan_Init();

    *last_heartbeat() = -99999.0; // send immediately
}

// --- slice I2: the server init -------------------------------------------------

#[inline(always)]
fn fi() -> &'static SvMainHwInitFacts {
    // SAFETY: the C table is const for the program lifetime. Its raw pointees remain mutable.
    unsafe { &SvMainHw_InitFacts }
}

/// SV_Callback_Serverinfo: a serverinfo cvar changed; mirror it in svs.info
/// and send every client the whole string again.
unsafe extern "C" fn sv_callback_serverinfo(var: *mut CvarC) {
    let h = f();
    let info = SvMainHw_Svs().add(h.svs_info).cast::<c_char>();

    Info_SetValueForKey(info, (*var).name, (*var).string, h.max_serverinfo_string as usize);
    SV_BroadcastCommand(c"fullserverinfo \"%s\"\n".as_ptr(), info);
}

/// SV_InitLocal: the server's commands and cvars, the inline model names,
/// the "*version" star key and the frag log buffers.
unsafe fn sv_init_local() {
    let h = f();
    let g = fi();

    SV_InitOperatorCommands();
    SV_UserInit();

    Cvar_RegisterVariable(g.developer);
    if COM_CheckParm(c"-developer".as_ptr()) != 0 {
        Cvar_Set(c"developer".as_ptr(), c"1".as_ptr());
        Cvar_LockVar(c"developer".as_ptr());
    }

    Cvar_RegisterVariable(g.sys_nostdout);

    Cvar_RegisterVariable(g.rcon_password);
    Cvar_RegisterVariable(g.password);
    Cvar_RegisterVariable(g.spectator_password);

    Cvar_RegisterVariable(g.sv_mintic);
    Cvar_RegisterVariable(g.sv_maxtic);

    let serverinfo: Option<unsafe extern "C" fn(*mut CvarC)> = Some(sv_callback_serverinfo);
    for var in [
        g.deathmatch,
        g.coop,
        g.fraglimit,
        g.timelimit,
        g.teamplay,
        g.samelevel,
        g.maxclients,
        g.maxspectators,
        g.randomclass,
        g.damagescale,
        g.shyrespawn,
        g.spartanprint,
        g.meleedamscale,
        g.manascale,
        g.tomemode,
        g.tomerespawn,
        g.w2respawn,
        g.altrespawn,
        g.fixedlevel,
        g.autoitems,
        g.dmmode,
        g.easyfourth,
        g.patternrunner,
        g.spawn,
        g.hostname,
        g.noexit,
        g.sv_maxspeed,
    ] {
        Cvar_SetCallback(var, serverinfo);
    }

    for var in [
        g.fraglimit,
        g.timelimit,
        g.teamplay,
        g.samelevel,
        g.maxclients,
        g.maxspectators,
        g.hostname,
        g.skill,
        g.coop,
        g.deathmatch,
        g.randomclass,
        g.damagescale,
        g.meleedamscale,
        g.shyrespawn,
        g.spartanprint,
        g.manascale,
        g.tomemode,
        g.tomerespawn,
        g.w2respawn,
        g.altrespawn,
        g.fixedlevel,
        g.autoitems,
        g.dmmode,
        g.easyfourth,
        g.patternrunner,
        g.spawn,
        g.noexit,
        g.timeout,
        g.zombietime,
        g.sv_maxvelocity,
        g.sv_gravity,
        g.sv_stopspeed,
        g.sv_maxspeed,
        g.sv_spectatormaxspeed,
        g.sv_accelerate,
        g.sv_airaccelerate,
        g.sv_wateraccelerate,
        g.sv_friction,
        g.sv_waterfriction,
        g.sv_aim,
        g.sv_debugmovestep,
    ] {
        Cvar_RegisterVariable(var);
    }
    Cvar_SetCallback(g.sv_debugmovestep, Some(SV_DebugMoveStep_Changed));

    for var in [
        g.filterban,
        g.allow_download,
        g.allow_download_skins,
        g.allow_download_models,
        g.allow_download_sounds,
        g.allow_download_maps,
        g.sv_highchars,
        g.sv_phs,
        g.sv_namedistance,
        g.sv_ce_scale,
        g.sv_ce_max_size,
    ] {
        Cvar_RegisterVariable(var);
    }

    Cmd_AddCommand(c"addip".as_ptr(), Some(SV_AddIP_f));
    Cmd_AddCommand(c"removeip".as_ptr(), Some(SV_RemoveIP_f));
    Cmd_AddCommand(c"listip".as_ptr(), Some(SV_ListIP_f));
    Cmd_AddCommand(c"writeip".as_ptr(), Some(SV_WriteIP_f));

    // The C library's sprintf, as the C calls it: "*0" to "*511" fit the
    // 8-byte names with room to spare.
    let localmodels = SvMainHw_LocalModels();
    let mut i: c_int = 0;
    while i < g.max_models {
        sprintf(localmodels.add(i as usize * g.localmodel_size), c"*%i".as_ptr(), i);
        i += 1;
    }

    Info_SetValueForStarKey(
        SvMainHw_Svs().add(h.svs_info).cast::<c_char>(),
        c"*version".as_ptr(),
        va(c"%4.2f".as_ptr(), g.engine_version),
        h.max_serverinfo_string as usize,
    );

    // init fraglog stuff
    *logsequence() = 1;
    *logtime() = SvMainHw_Realtime();
    SZ_Init(log_sizebuf(0), log_buf(0) as *mut u8, h.log_buf_size as c_int);
    SZ_Init(log_sizebuf(1), log_buf(1) as *mut u8, h.log_buf_size as c_int);
    (*log_sizebuf(0)).allowoverflow = 1;
    (*log_sizebuf(1)).allowoverflow = 1;
}

/// SV_Init: the server's start, from the command line to the first map.
///
/// Exported as `SV_Init` for hwsv, whose sys_unix.c and sys_win.c call it.
/// sv_main_init.rs exports Hexen II's under the same name; no engine archive
/// has both features, but the ABI probe's union of every feature
/// (scripts/check-rust-abi.sh) does, and there this one stays mangled.
#[cfg_attr(not(feature = "sv_main_init"), no_mangle)]
pub unsafe extern "C" fn SV_Init() {
    if init().is_err() {
        panic!("failed callback reached legacy wrapper");
    }
}

#[cfg(feature = "vm_callbacks")]
#[no_mangle]
pub unsafe extern "C" fn SV_TryInit() -> c_int {
    init().is_err() as c_int
}

unsafe fn init() -> VmResult<()> {
    let h = f();
    let g = fi();
    let termonly = g.print_termonly as c_uint;

    CON_Printf(termonly, c"Host_Init\n".as_ptr());

    let i = COM_CheckParm(c"-protocol".as_ptr());
    if i != 0 && i < SvMainHw_Argc().wrapping_sub(1) {
        let protocol = SvMainHw_ProtocolAddr();
        *protocol = atoi(*SvMainHw_Argv().offset(i as isize + 1));
        let p = *protocol;
        if p == h.protocol_version_hexenwail_1 || p == h.protocol_version_ext || p == h.protocol_version {
            CON_Printf(termonly, c"Server using protocol %i\n".as_ptr(), *protocol);
        } else {
            #[cfg(not(feature = "vm_callbacks"))]
            use self::Sys_Error as protocol_error;
            #[cfg(feature = "vm_callbacks")]
            use self::VM_RecordSysError as protocol_error;
            protocol_error(
                c"Bad protocol version request %i. Accepted values: %i, %i, %i.".as_ptr(),
                *protocol,
                h.protocol_version,
                h.protocol_version_ext,
                h.protocol_version_hexenwail_1,
            );
            #[cfg(feature = "vm_callbacks")]
            return Err(crate::vm_callback::Cancelled);
        }
    }

    Memory_Init(SvMainHw_MemBase(), SvMainHw_MemSize());
    HuffInit();
    Cbuf_Init();
    Cmd_Init();

    COM_Init();
    FS_Init();

    PR_Init();
    Mod_Init();

    SV_InitNet();

    sv_init_local();
    Pmove_Init();

    Hunk_AllocName(0, c"-HOST_HUNKLEVEL-".as_ptr());
    *SvMainHw_HostHunkLevel() = Hunk_LowMark();

    *SvMainHw_HostInitialized() = 1;
    // the C's literal "Exe: " __TIME__ " " __DATE__ "\n", from the target file
    CON_Printf(print_normal(), SvMainHw_ExeStamp());
    CON_Printf(
        print_normal(),
        c"%4.1f megabyte heap\n".as_ptr(),
        SvMainHw_MemSize() as f64 / (1024.0 * 1024.0),
    );
    CON_Printf(print_normal(), c"======== HexenWorld Initialized ========\n".as_ptr());

    Cvar_UnlockAll(); // unlock the early-set cvars after init

    Cbuf_InsertText(c"exec server.cfg\n".as_ptr());
    execute_buffer()?;

    Cmd_StuffCmds_f(); // process command line arguments
    execute_buffer()?;

    if SvMainHw_SvState() == g.ss_dead {
        // no map specified on the command line: spawn demo1.map
        execute_string(c"map demo1".as_ptr(), h.src_command)?;
    }
    if SvMainHw_SvState() == g.ss_dead {
        #[cfg(not(feature = "vm_callbacks"))]
        SV_Error(c"Couldn't spawn a server".as_ptr());
        #[cfg(feature = "vm_callbacks")]
        {
            VM_RecordHostError(c"Couldn't spawn a server".as_ptr());
            return Err(crate::vm_callback::Cancelled);
        }
    }
    Ok(())
}

// --- test hooks for the differential harness ---------------------------------

/// The filter list, all MAX_IPFILTERS slots, for the harness to seed and read.
#[no_mangle]
pub extern "C" fn SvMainHw_TestIpFilters() -> *mut IpFilter {
    ipfilters()
}

/// The filter count, for the harness to seed and read.
#[no_mangle]
pub extern "C" fn SvMainHw_TestNumIpFilters() -> *mut c_int {
    &raw mut NUMIPFILTERS
}

/// MAX_IPFILTERS, for the harness to check against the C's.
#[no_mangle]
pub extern "C" fn SvMainHw_TestMaxIpFilters() -> c_int {
    MAX_IPFILTERS as c_int
}

/// The room SVC_DirectConnect's stand-in for `client_t temp` has, for the
/// harness to check sizeof (client_t) against.
#[no_mangle]
pub extern "C" fn SvMainHw_TestClientTempSize() -> usize {
    CLIENT_TEMP
}

/// SVC_DirectConnect's client_temp, for the harness to show its guard
/// stops at a client_t the buffer has no room for, which no real facts
/// table reaches.
#[no_mangle]
pub unsafe extern "C" fn SvMainHw_TestClientTemp(client_size: usize) -> *mut u8 {
    client_temp(client_size)
}

/// sizeof the `netadr_t` SVC_DirectConnect copies, for the harness to check
/// against the C's.
#[no_mangle]
pub extern "C" fn SvMainHw_TestNetAdrSize() -> usize {
    core::mem::size_of::<NetAdrC>()
}

// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II datagram client control from engine/hexen2/net_dgrm.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;

const HOST_CACHE_SIZE: usize = 8;
const MAX_CLIENTS: c_int = 16;

mod exchange {
    #![forbid(unsafe_code)]

    use super::{c_char, c_int, REP_ACCEPT, REP_REJECT};

    pub(super) enum Poll { Waiting(f64), Packet(c_int), NetworkError }
    pub(super) enum Outcome { Accept, Reject, BadResponse, NetworkError, NoResponse }

    // Only an unanswered poll samples the timeout clock. The UI and clock
    // update after each expired attempt, including the last one.
    pub(super) fn handshake(
        mut start: f64,
        mut transmit: impl FnMut(c_int),
        mut poll: impl FnMut() -> Poll,
        mut expired: impl FnMut() -> f64,
    ) -> Outcome {
        for retry in 0..3 {
            transmit(retry);
            loop {
                match poll() {
                    Poll::NetworkError => return Outcome::NetworkError,
                    Poll::Packet(REP_ACCEPT) => return Outcome::Accept,
                    Poll::Packet(REP_REJECT) => return Outcome::Reject,
                    Poll::Packet(_) => return Outcome::BadResponse,
                    Poll::Waiting(now) if now - start >= 2.5 => break,
                    Poll::Waiting(_) => (),
                }
            }
            start = expired();
        }
        Outcome::NoResponse
    }

    pub(super) fn incompatible(name: &mut [c_char; 16]) {
        name.copy_within(..14, 1);
        name[0] = b'*' as c_char;
        name[15] = 0;
    }

    // An empty name has no final byte to increment. Keep the original
    // signedness and wrap behavior of the target's char.
    pub(super) fn rename(name: &mut [c_char; 16]) {
        let len = name.iter().position(|&ch| ch == 0).unwrap();
        if len == 0 || (len < 15 && name[len - 1] > b'8' as c_char) {
            name[len] = b'0' as c_char;
            name[len + 1] = 0;
        } else {
            name[len - 1] = name[len - 1].wrapping_add(1);
        }
    }
}

use crate::net_loop_h2::PollProcedure;

impl PollProcedure {
    const fn new(procedure: unsafe extern "C" fn(*mut c_void)) -> Self {
        Self { next: ptr::null_mut(), next_time: 0.0, procedure, arg: ptr::null_mut() }
    }
}

#[cfg(feature = "net_main_h2")]
use crate::net_main_h2::{SchedulePollProcedure, SetNetTime};
#[cfg(not(feature = "net_main_h2"))]
extern "C" {
    fn SchedulePollProcedure(proc: *mut PollProcedure, delay: f64);
    fn SetNetTime() -> f64;
}

extern "C" {
    static mut hostCacheCount: c_int;
    static mut hostcache: [HostCache; HOST_CACHE_SIZE];
    static mut net_connect_no_response: c_int;
    fn Key_SetDest(dest: c_int);
    static mut m_state: c_int;
    static mut m_return_state: c_int;
    static mut m_return_onerror: c_int;
    static mut m_return_reason: [c_char; 32];
    fn SCR_UpdateScreen();
    fn SCR_SetLoadingStatus(fmt: *const c_char, ...);
    fn SCR_SetLoadingRetry(fmt: *const c_char, ...);
    fn SCR_LoadingTick();
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

static mut MY_DRIVER: c_int = 0;

/// # Safety
/// Called on the engine thread while net_main selects the datagram driver.
pub(super) unsafe fn init() {
    // SAFETY: capture the selected level before any LAN callbacks run.
    let level = unsafe { net_driverlevel };
    unsafe { MY_DRIVER = level; }
}

/// # Safety
/// Called once on the engine thread with the command registry installed.
pub(super) unsafe fn register_commands() {
    // SAFETY: the registry retains static names and matching command callbacks.
    unsafe { Cmd_AddCommand(c"test".as_ptr(), Some(test_players)); }
    unsafe { Cmd_AddCommand(c"test2".as_ptr(), Some(test_rules)); }
}

#[derive(Clone, Copy)]
struct Query {
    driver: c_int,
    socket: Socket,
}

impl Query {
    const IDLE: Self = Self { driver: 0, socket: INVALID };

    /// # Safety
    /// This query still owns its open socket on the engine thread.
    unsafe fn close(self) {
        // SAFETY: use the driver recorded when this socket was opened.
        let close = unsafe { (*driver(self.driver)).close_socket.unwrap() };
        unsafe { close(self.socket); }
    }
}

static mut PLAYERS: Query = Query::IDLE;
static mut PLAYER_POLLS: c_int = 0;
static mut PLAYER_POLL: PollProcedure = PollProcedure::new(poll_players);
static mut RULES: Query = Query::IDLE;
static mut RULE_POLL: PollProcedure = PollProcedure::new(poll_rules);

// Commands run outside net_main's driver loop. Only use cache entries
// discovered by this driver, not e.g. the loopback server of the same name.
/// # Safety
/// `host` is a live command string, `to` is aligned writable address storage,
/// and the engine thread owns a populated cache prefix and LAN table.
unsafe fn resolve_query(host: *const c_char, to: *mut QSockAddr) -> Option<(c_int, c_int)> {
    // SAFETY: the cache count covers initialized entries with terminated names.
    for n in 0..unsafe { hostCacheCount as usize } {
        let entry = unsafe { &raw const hostcache[n] };
        if unsafe { (*entry).driver == MY_DRIVER && q_strcasecmp(host, (&raw const (*entry).name).cast()) == 0 } {
            // SAFETY: copy the matching endpoint into the caller's address.
            unsafe { *to = (*entry).addr; }
            return Some(unsafe { ((*entry).ldriver, (*entry).maxusers) });
        }
    }
    // SAFETY: give only initialized table entries the live name and output storage.
    for i in unsafe { drivers() } {
        let d = unsafe { driver(i) };
        if unsafe { (*d).initialized != 0 && (*d).get_addr_from_name.unwrap()(host, to) != -1 } {
            return Some((i, MAX_CLIENTS));
        }
    }
    None
}

/// # Safety
/// Called by the command dispatcher with the LAN drivers and cache live
/// and `to` pointing to aligned writable storage.
unsafe fn open_query(to: *mut QSockAddr) -> Option<(Query, c_int)> {
    // SAFETY: the command string lasts through resolution; a match names a live driver.
    let (i, maxusers) = unsafe { resolve_query(Cmd_Argv(1), to) }?;
    let socket = unsafe { (*driver(i)).open_socket.unwrap()(0) };
    if socket == INVALID { return None; }
    Some((Query { driver: i, socket }, maxusers))
}

/// # Safety
/// Invoked on the engine thread with command, message, cache, LAN and poll
/// state installed. A non-idle query owns its poll node.
unsafe extern "C" fn test_players() {
    // SAFETY: only one player query can own the static poll node.
    if unsafe { PLAYERS.socket } != INVALID { return; }
    let mut to = Addr::new();
    // SAFETY: the query fills an aligned local; publish ownership before writes.
    let Some((query, maxusers)) = (unsafe { open_query(&raw mut to.0) }) else { return };
    unsafe {
        PLAYERS = query;
        PLAYER_POLLS = 20;
    }
    for n in 0..maxusers {
        // SAFETY: the command owns net_message and the open query endpoint.
        unsafe { begin(REQ_PLAYER_INFO); }
        unsafe { MSG_WriteByte(msg(), n); }
        unsafe { finish(); }
        unsafe {
            (*driver(query.driver)).write.unwrap()(
                query.socket, net_message.data, net_message.cursize, &raw mut to.0,
            );
        }
    }
    // SAFETY: clear once after the whole batch and enqueue the idle static node.
    unsafe { SZ_Clear(msg()); }
    unsafe { SchedulePollProcedure(&raw mut PLAYER_POLL, 0.1); }
}

/// # Safety
/// The engine poller has unlinked PLAYER_POLL and its query still owns
/// an open endpoint, with the shared message and console available.
unsafe extern "C" fn poll_players(_: *mut c_void) {
    // SAFETY: snapshot the query, not a reference to shared poll state.
    let query = unsafe { PLAYERS };
    let mut from = Addr::new();
    loop {
        // SAFETY: the query reads into the engine message and an aligned local.
        let len = unsafe { read(query.driver, query.socket, &raw mut from.0) };
        if !unsafe { valid(len) } { break; }
        // SAFETY: MSG has consumed the prefix; reads use its checked cursor.
        if unsafe { MSG_ReadByte() } != REP_PLAYER_INFO {
            unsafe { Sys_Error(c"Unexpected response to Player Info request\n".as_ptr()); }
        }
        unsafe { MSG_ReadByte(); } // player number
        // MSG_ReadString reuses its scratch buffer for the address.
        let mut name = [0; 32];
        // SAFETY: consume the terminated scratch string into a bounded local
        // before reading the three scalar fields and the next string.
        unsafe { copy(&raw mut name, MSG_ReadString()); }
        let (colors, frags, seconds) = unsafe { (MSG_ReadLong(), MSG_ReadLong(), MSG_ReadLong()) };
        let mut address = [0; 64];
        unsafe { copy(&raw mut address, MSG_ReadString()); }
        // SAFETY: both strings are terminated locals, numeric varargs are int.
        unsafe {
            CON_Printf(0, c"%s\n  frags:%3i  colors:%d %d  time:%d\n  %s\n".as_ptr(),
                name.as_ptr(), frags, colors >> 4, colors & 15, seconds / 60, address.as_ptr());
        }
    }
    // SAFETY: only this unlinked poll owns the countdown and can reschedule itself.
    unsafe { PLAYER_POLLS -= 1; }
    if unsafe { PLAYER_POLLS } != 0 {
        unsafe { SchedulePollProcedure(&raw mut PLAYER_POLL, 0.1); }
    } else {
        // SAFETY: release the open query before making the node available again.
        unsafe { query.close(); }
        unsafe { PLAYERS = Query::IDLE; }
    }
}

/// # Safety
/// `query` is the active rule query with an unlinked poll node, `to` a live
/// aligned address, and `previous` a terminated string outside net_message.
unsafe fn request_rule(query: Query, to: *mut QSockAddr, previous: *const c_char) {
    // SAFETY: encode the name in the engine buffer before sending to the live peer.
    unsafe { begin(REQ_RULE_INFO); }
    unsafe { MSG_WriteString(msg(), previous); }
    unsafe { send(query.driver, query.socket, to); }
    // SAFETY: the static rule node remains allocated until the next poll.
    unsafe { SchedulePollProcedure(&raw mut RULE_POLL, 0.05); }
}

/// # Safety
/// Invoked on the engine thread with command, message, cache, LAN and poll
/// state installed. A non-idle query owns its poll node.
unsafe extern "C" fn test_rules() {
    // SAFETY: only one rule query can own the static poll node.
    if unsafe { RULES.socket } != INVALID { return; }
    let mut to = Addr::new();
    // SAFETY: publish the open query before the first request can reenter.
    let Some((query, _)) = (unsafe { open_query(&raw mut to.0) }) else { return };
    unsafe { RULES = query; }
    unsafe { request_rule(query, &raw mut to.0, c"".as_ptr()); }
}

/// # Safety
/// The engine poller has unlinked RULE_POLL and its query still owns an
/// open endpoint with the shared message and console available.
unsafe extern "C" fn poll_rules(_: *mut c_void) {
    // SAFETY: snapshot the active query without borrowing shared state.
    let query = unsafe { RULES };
    let mut from = Addr::new();
    // SAFETY: read from this endpoint into the shared message and aligned local.
    let len = unsafe { read(query.driver, query.socket, &raw mut from.0) };
    if len < 4 {
        // SAFETY: on a short read the current unlinked node can be rescheduled.
        unsafe { SchedulePollProcedure(&raw mut RULE_POLL, 0.05); }
        return;
    }
    // SAFETY: only read the command after consuming a valid header.
    if !unsafe { valid(len) } || unsafe { MSG_ReadByte() } != REP_RULE_INFO {
        unsafe { CON_Printf(0, c"Unexpected response to Rule Info request\n".as_ptr()); }
    } else {
        let mut name = [0; 256];
        // SAFETY: preserve the first terminated string before the next MSG read.
        unsafe { copy(&raw mut name, MSG_ReadString()); }
        if name[0] != 0 {
            // SAFETY: the name and peer are stack locals, live through the next send.
            unsafe { CON_Printf(0, c"%-16.16s  %-16.16s\n".as_ptr(), name.as_ptr(), MSG_ReadString()); }
            unsafe { request_rule(query, &raw mut from.0, name.as_ptr()); }
            return;
        }
    }
    // SAFETY: no continuation was queued; release the active query.
    unsafe { query.close(); }
    unsafe { RULES = Query::IDLE; }
}

/// # Safety
/// The engine thread has exclusive use of the live outgoing message.
unsafe fn begin_versioned(command: c_int) {
    // SAFETY: reserve the header before encoding the static game name and version.
    unsafe { begin(command); }
    unsafe {
        MSG_WriteString(msg(), NAME);
        MSG_WriteByte(msg(), VERSION);
    }
}

// Match the original naming scheme: append '0' or increment the final byte,
// starting the conflict scan over each time. Empty names have no last byte.
/// # Safety
/// Cache entries through `n` have initialized, terminated names and are
/// owned by the engine thread.
unsafe fn unique_name(n: usize) {
    // SAFETY: the current field and preceding names are in the populated prefix.
    let name = unsafe { &raw mut hostcache[n].name };
    while (0..n).any(|i| unsafe {
        q_strcasecmp(name.cast(), (&raw const hostcache[i].name).cast()) == 0
    }) {
        // SAFETY: borrow only this field, only for the callback-free edit.
        unsafe { exchange::rename(&mut *name); }
    }
}

/// # Safety
/// `i` is the receiving LAN driver, `from` is aligned writable peer storage,
/// and the engine thread has an open cache slot and a server-info MSG cursor.
unsafe fn cache_server(i: c_int, from: *mut QSockAddr) {
    // SAFETY: use the driver that received this reply.
    let d = unsafe { driver(i) };
    // The advertised endpoint can differ from the broadcast reply's source.
    // SAFETY: use the scratch string immediately; read the cache length after resolution.
    unsafe { (*d).get_addr_from_name.unwrap()(MSG_ReadString(), from); }
    let n = unsafe { hostCacheCount as usize };
    for j in 0..n {
        // SAFETY: each prior entry contains a live address. No cache borrow escapes.
        if unsafe { (*d).addr_compare.unwrap()(from, &raw mut hostcache[j].addr) } == 0 { return; }
    }
    // SAFETY: reserve the free slot, then decode each field in wire order.
    unsafe { hostCacheCount += 1; }
    let entry = unsafe { &raw mut hostcache[n] };
    unsafe {
        copy(&raw mut (*entry).name, MSG_ReadString());
        copy(&raw mut (*entry).map, MSG_ReadString());
        (*entry).users = MSG_ReadByte();
        (*entry).maxusers = MSG_ReadByte();
    }
    if unsafe { MSG_ReadByte() } != VERSION {
        // SAFETY: the fixed name field is initialized and no callback runs during the edit.
        unsafe { exchange::incompatible(&mut (*entry).name); }
    }
    // SAFETY: fill the reserved slot from the resolved endpoint and live driver.
    unsafe {
        (*entry).addr = *from;
        (*entry).driver = net_driverlevel;
        (*entry).ldriver = i;
    }
    let canonical = unsafe { (*d).addr_to_string.unwrap()(from) };
    // SAFETY: consume the driver's C string before another callback can replace it.
    unsafe { copy(&raw mut (*entry).cname, canonical); }
    unsafe { unique_name(n); }
}

/// # Safety
/// `i` is an initialized LAN driver with a control socket. The engine
/// thread owns net_message and the host cache throughout discovery.
unsafe fn search(i: c_int, xmit: c_int) {
    // SAFETY: obtain the initialized entry and its control handle.
    let d = unsafe { driver(i) };
    let socket = unsafe { (*d).control_sock };
    let mut local = Addr::new();
    // SAFETY: supply aligned local storage for this socket's address.
    unsafe { (*d).get_socket_addr.unwrap()(socket, &raw mut local.0); }
    if xmit != 0 {
        // SAFETY: finish the engine-owned request before broadcasting its bytes.
        unsafe { begin_versioned(REQ_SERVER_INFO); }
        unsafe { finish(); }
        unsafe { (*d).broadcast.unwrap()(socket, net_message.data, net_message.cursize); }
        unsafe { SZ_Clear(msg()); }
    }
    let mut from = Addr::new();
    loop {
        // SAFETY: read into the engine buffer and the aligned source address.
        let len = unsafe { read(i, socket, &raw mut from.0) };
        if len <= 0 { break; }
        if len < 4 { continue; }
        // SAFETY: publish the received size even for ignored frames. Both
        // addresses are locals; reload the cache count after comparison.
        unsafe { net_message.cursize = len; }
        if unsafe { (*d).addr_compare.unwrap()(&raw mut from.0, &raw mut local.0) } >= 0
            || unsafe { hostCacheCount as usize } >= HOST_CACHE_SIZE {
            continue;
        }
        // SAFETY: validation consumes the prefix; a free slot remains for this reply.
        if unsafe { valid(len) && MSG_ReadByte() == REP_SERVER_INFO } {
            unsafe { cache_server(i, &raw mut from.0); }
        }
    }
}

/// # Safety
/// Run on the engine thread with the LAN table, host cache and shared
/// message installed. Discovery callbacks must preserve cache reservations.
#[no_mangle]
pub unsafe extern "C" fn Datagram_SearchForHosts(xmit: c_int) {
    // SAFETY: the engine thread owns the cache count and the advertised driver range.
    for i in unsafe { drivers() } {
        if unsafe { hostCacheCount as usize } >= HOST_CACHE_SIZE { break; }
        if unsafe { (*driver(i)).initialized } != 0 { unsafe { search(i, xmit); } }
    }
}

/// # Safety
/// `reason` is a terminated string valid through console output. The engine
/// thread owns the menu's reason buffer.
unsafe fn connect_error(reason: *const c_char) -> bool {
    // SAFETY: print the full string before truncating to fit the menu field.
    unsafe { CON_Printf(0, c"%s\n".as_ptr(), reason); }
    unsafe { copy(&raw mut m_return_reason, reason); }
    false
}

/// # Safety
/// `sock` is the newly allocated engine socket, `to` its aligned control
/// peer, and the MSG cursor points just past the ACCEPT command.
unsafe fn accept(sock: *mut QSocket, to: *mut QSockAddr) -> bool {
    // SAFETY: the live socket identifies its LAN driver. Preserve MSG's -1
    // port on a short read and let the driver perform the native conversion.
    let d = unsafe { driver((*sock).landriver) };
    unsafe { (*sock).addr = *to; }
    unsafe { (*d).set_socket_port.unwrap()(&raw mut (*sock).addr, MSG_ReadLong()); }
    // SAFETY: the driver writes at most 63 bytes; terminate the fixed field.
    unsafe { (*d).get_name_from_addr.unwrap()(to, (&raw mut (*sock).address).cast()); }
    unsafe { (*sock).address[63] = 0; }
    // SAFETY: the pool node stays live across printing and the clock callback.
    unsafe { CON_Printf(0, c"Connection accepted\n".as_ptr()); }
    unsafe { (*sock).last_message_time = SetNetTime(); }
    if unsafe { (*d).connect.unwrap()((*sock).socket, &raw mut (*sock).addr) } == -1 {
        return unsafe { connect_error(c"Connect to Game failed".as_ptr()) };
    }
    // SAFETY: this successful connection owns the menu return state.
    unsafe { m_return_onerror = 0; }
    true
}

/// # Safety
/// The engine thread owns a new pool socket and live LAN endpoint, MSG,
/// UI and clock. `host` is terminated and `to` is an aligned peer address;
/// both stay live across loading and driver callbacks.
unsafe fn handshake(sock: *mut QSocket, host: *const c_char, to: *mut QSockAddr) -> bool {
    use exchange::{Outcome, Poll};
    // SAFETY: snapshot only scalar handles, never references into the pool.
    let (i, socket) = unsafe { ((*sock).landriver, (*sock).socket) };
    let d = unsafe { driver(i) };
    if unsafe { (*d).connect.unwrap()(socket, to) } == -1 { return false; }
    // SAFETY: the engine UI is live. Sample the clock after the screen callback.
    unsafe { CON_Printf(0, c"trying...\n".as_ptr()); }
    unsafe { SCR_UpdateScreen(); }
    let start = unsafe { net_time };
    let mut from = Addr::new();
    let outcome = exchange::handshake(
        start,
        |retry| {
            // SAFETY: the caller keeps host live, and retry has the C int width.
            if retry == 0 {
                unsafe { SCR_SetLoadingStatus(c"Connecting to %s...".as_ptr(), host); }
            } else {
                unsafe { SCR_SetLoadingRetry(c"Connecting to %s... (retry %d)".as_ptr(), host, retry); }
            }
            // SAFETY: reserve and send through the open control endpoint.
            unsafe { begin_versioned(REQ_CONNECT); }
            unsafe { send(i, socket, to); }
        },
        || {
            // SAFETY: the UI may reenter; only after it returns use the shared
            // message and the stack-local aligned source address.
            unsafe { SCR_LoadingTick(); }
            let len = unsafe { read(i, socket, &raw mut from.0) };
            if len < 0 { return Poll::NetworkError; }
            if len > 0 {
                // SAFETY: compare the two live addresses even on short replies.
                if unsafe { (*d).addr_compare.unwrap()(&raw mut from.0, to) } != 0 {
                    unsafe { CON_Printf(0, c"wrong reply address\n".as_ptr()); }
                    unsafe { super::super::report_addresses(to, &raw const from.0); }
                    unsafe { SCR_UpdateScreen(); }
                } else if unsafe { valid(len) } {
                    // SAFETY: consume the command with the cursor after the header.
                    // Even a malformed command counts as a response.
                    unsafe { net_connect_no_response = 0; }
                    return Poll::Packet(unsafe { MSG_ReadByte() });
                }
            }
            // SAFETY: only engine-thread code advances the shared clock.
            Poll::Waiting(unsafe { SetNetTime() })
        },
        || {
            // SAFETY: refresh the UI before sampling the next attempt's clock.
            unsafe { CON_Printf(0, c"still trying...\n".as_ptr()); }
            unsafe { SCR_UpdateScreen(); }
            unsafe { SetNetTime() }
        },
    );
    // SAFETY: no callbacks intervene between the packet command and its
    // payload read. All other diagnostics use static terminated strings.
    match outcome {
        Outcome::Accept => unsafe { accept(sock, to) },
        Outcome::Reject => unsafe { connect_error(MSG_ReadString()) },
        Outcome::BadResponse => unsafe { connect_error(c"Bad Response".as_ptr()) },
        Outcome::NetworkError => unsafe { connect_error(c"Network Error".as_ptr()) },
        Outcome::NoResponse => {
            // SAFETY: only silence permits the caller's HexenWorld fallback.
            unsafe { net_connect_no_response = 1; }
            unsafe { connect_error(c"No Response".as_ptr()) }
        }
    }
}

/// # Safety
/// Run on the engine thread with LAN drivers, socket pools, UI, clock and
/// message installed. `host` must remain a valid C string through all callbacks.
#[no_mangle]
pub unsafe extern "C" fn Datagram_Connect(host: *const c_char) -> *mut QSocket {
    // SAFETY: the installed table covers the advertised driver range.
    for i in unsafe { drivers() } {
        let d = unsafe { driver(i) };
        if unsafe { (*d).initialized } == 0 { continue; }
        let mut to = Addr::new();
        // SAFETY: resolve into aligned local storage before acquiring a handle.
        if unsafe { (*d).get_addr_from_name.unwrap()(host, &raw mut to.0) } == -1 { continue; }
        let socket = unsafe { (*d).open_socket.unwrap()(0) };
        if socket == INVALID { continue; }
        // SAFETY: net_main allocates from the live engine-thread pool.
        let sock = unsafe { NET_NewQSocket() };
        if !sock.is_null() {
            // SAFETY: bind the new node before any handshake callbacks; only
            // the success path transfers ownership of both resources.
            unsafe {
                (*sock).socket = socket;
                (*sock).landriver = i;
            }
            if unsafe { handshake(sock, host, &raw mut to.0) } { return sock; }
            unsafe { NET_FreeQSocket(sock); }
        }
        // SAFETY: release the handle even if allocation failed. Reload menu
        // state after the close callback, and return state after Key_SetDest.
        unsafe { (*d).close_socket.unwrap()(socket); }
        if unsafe { m_return_onerror } != 0 {
            const KEY_MENU: c_int = 1 << 2;
            unsafe { Key_SetDest(KEY_MENU); }
            unsafe {
                m_state = m_return_state;
                m_return_onerror = 0;
            }
        }
    }
    ptr::null_mut()
}

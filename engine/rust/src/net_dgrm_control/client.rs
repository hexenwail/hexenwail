// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II datagram client control from engine/hexen2/net_dgrm.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;

const HOST_CACHE_SIZE: usize = 8;
const MAX_CLIENTS: c_int = 16;

// net_main.c links these nodes directly into its poll list, including when
// a callback reschedules itself. Their addresses must remain stable.
#[repr(C)]
struct PollProcedure {
    next: *mut PollProcedure,
    next_time: f64,
    procedure: unsafe extern "C" fn(*mut c_void),
    arg: *mut c_void,
}

impl PollProcedure {
    const fn new(procedure: unsafe extern "C" fn(*mut c_void)) -> Self {
        Self { next: ptr::null_mut(), next_time: 0.0, procedure, arg: ptr::null_mut() }
    }
}

#[no_mangle]
pub extern "C" fn H2PollProcedure_sizeof() -> usize {
    core::mem::size_of::<PollProcedure>()
}

#[no_mangle]
pub extern "C" fn H2PollProcedure_procedure_offset() -> usize {
    core::mem::offset_of!(PollProcedure, procedure)
}

extern "C" {
    static mut hostCacheCount: c_int;
    static mut hostcache: [HostCache; HOST_CACHE_SIZE];
    static mut net_connect_no_response: c_int;
    static mut m_return_onerror: c_int;
    static mut m_return_reason: [c_char; 32];
    fn SchedulePollProcedure(proc: *mut PollProcedure, delay: f64);
    fn SetNetTime() -> f64;
    fn SCR_UpdateScreen();
    fn SCR_SetLoadingStatus(fmt: *const c_char, ...);
    fn SCR_SetLoadingRetry(fmt: *const c_char, ...);
    fn SCR_LoadingTick();
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

static mut MY_DRIVER: c_int = 0;

pub(super) unsafe fn init() {
    MY_DRIVER = net_driverlevel;
}

pub(super) unsafe fn register_commands() {
    Cmd_AddCommand(c"test".as_ptr(), Some(test_players));
    Cmd_AddCommand(c"test2".as_ptr(), Some(test_rules));
}

#[derive(Clone, Copy)]
struct Query {
    driver: c_int,
    socket: Socket,
}

impl Query {
    const IDLE: Self = Self { driver: 0, socket: INVALID };

    unsafe fn close(self) {
        (*driver(self.driver)).close_socket.unwrap()(self.socket);
    }
}

static mut PLAYERS: Query = Query::IDLE;
static mut PLAYER_POLLS: c_int = 0;
static mut PLAYER_POLL: PollProcedure = PollProcedure::new(poll_players);
static mut RULES: Query = Query::IDLE;
static mut RULE_POLL: PollProcedure = PollProcedure::new(poll_rules);

// Commands run outside net_main's driver loop. Only use cache entries
// discovered by this driver, not e.g. the loopback server of the same name.
unsafe fn resolve_query(host: *const c_char, to: *mut QSockAddr) -> Option<(c_int, c_int)> {
    for n in 0..hostCacheCount as usize {
        let entry = &raw const hostcache[n];
        if (*entry).driver == MY_DRIVER && eq(host, (*entry).name.as_ptr()) {
            *to = (*entry).addr;
            return Some(((*entry).ldriver, (*entry).maxusers));
        }
    }
    for i in 0..net_numlandrivers {
        let d = driver(i);
        if (*d).initialized != 0 && (*d).get_addr_from_name.unwrap()(host, to) != -1 {
            return Some((i, MAX_CLIENTS));
        }
    }
    None
}

unsafe fn open_query(to: *mut QSockAddr) -> Option<(Query, c_int)> {
    let (i, maxusers) = resolve_query(Cmd_Argv(1), to)?;
    let socket = (*driver(i)).open_socket.unwrap()(0);
    if socket == INVALID { return None; }
    Some((Query { driver: i, socket }, maxusers))
}

unsafe extern "C" fn test_players() {
    if PLAYERS.socket != INVALID { return; }
    let mut to = Addr::new();
    let Some((query, maxusers)) = open_query(&raw mut to.0) else { return };
    PLAYERS = query;
    PLAYER_POLLS = 20;
    for n in 0..maxusers {
        begin(REQ_PLAYER_INFO);
        MSG_WriteByte(msg(), n);
        finish();
        (*driver(query.driver)).write.unwrap()(
            query.socket, net_message.data, net_message.cursize, &raw mut to.0,
        );
    }
    SZ_Clear(msg());
    SchedulePollProcedure(&raw mut PLAYER_POLL, 0.1);
}

unsafe extern "C" fn poll_players(_: *mut c_void) {
    let query = PLAYERS;
    let mut from = Addr::new();
    loop {
        let len = read(query.driver, query.socket, &raw mut from.0);
        if len < 4 || !valid(len) { break; }
        if MSG_ReadByte() != REP_PLAYER_INFO {
            Sys_Error(c"Unexpected response to Player Info request\n".as_ptr());
        }
        MSG_ReadByte(); // player number
        // MSG_ReadString reuses its scratch buffer for the address.
        let mut name = [0; 32];
        copy(&raw mut name, MSG_ReadString());
        let colors = MSG_ReadLong();
        let frags = MSG_ReadLong();
        let seconds = MSG_ReadLong();
        let mut address = [0; 64];
        copy(&raw mut address, MSG_ReadString());
        CON_Printf(0, c"%s\n  frags:%3i  colors:%d %d  time:%d\n  %s\n".as_ptr(),
            name.as_ptr(), frags, colors >> 4, colors & 15, seconds / 60, address.as_ptr());
    }
    PLAYER_POLLS -= 1;
    if PLAYER_POLLS != 0 {
        SchedulePollProcedure(&raw mut PLAYER_POLL, 0.1);
    } else {
        query.close();
        PLAYERS = Query::IDLE;
    }
}

unsafe fn request_rule(query: Query, to: *mut QSockAddr, previous: *const c_char) {
    begin(REQ_RULE_INFO);
    MSG_WriteString(msg(), previous);
    send(query.driver, query.socket, to);
    SchedulePollProcedure(&raw mut RULE_POLL, 0.05);
}

unsafe extern "C" fn test_rules() {
    if RULES.socket != INVALID { return; }
    let mut to = Addr::new();
    let Some((query, _)) = open_query(&raw mut to.0) else { return };
    RULES = query;
    request_rule(query, &raw mut to.0, c"".as_ptr());
}

unsafe extern "C" fn poll_rules(_: *mut c_void) {
    let query = RULES;
    let mut from = Addr::new();
    let len = read(query.driver, query.socket, &raw mut from.0);
    if len < 4 {
        SchedulePollProcedure(&raw mut RULE_POLL, 0.05);
        return;
    }
    if !valid(len) || MSG_ReadByte() != REP_RULE_INFO {
        CON_Printf(0, c"Unexpected response to Rule Info request\n".as_ptr());
    } else {
        let mut name = [0; 256];
        copy(&raw mut name, MSG_ReadString());
        if name[0] != 0 {
            CON_Printf(0, c"%-16.16s  %-16.16s\n".as_ptr(), name.as_ptr(), MSG_ReadString());
            request_rule(query, &raw mut from.0, name.as_ptr());
            return;
        }
    }
    query.close();
    RULES = Query::IDLE;
}

unsafe fn begin_versioned(command: c_int) {
    begin(command);
    MSG_WriteString(msg(), NAME);
    MSG_WriteByte(msg(), VERSION);
}

// Match the original naming scheme: append '0' or increment the final byte,
// starting the conflict scan over each time. Empty names have no last byte.
unsafe fn unique_name(n: usize) {
    let name = (&raw mut hostcache[n].name).cast::<c_char>();
    while (0..n).any(|i| eq(name, (&raw const hostcache[i].name).cast())) {
        let len = core::ffi::CStr::from_ptr(name).to_bytes().len();
        if len == 0 || (len < 15 && *name.add(len - 1) > b'8' as c_char) {
            *name.add(len) = b'0' as c_char;
            *name.add(len + 1) = 0;
        } else {
            let last = name.add(len - 1);
            *last = (*last).wrapping_add(1);
        }
    }
}

unsafe fn cache_server(i: c_int, from: *mut QSockAddr) {
    let d = driver(i);
    // The advertised endpoint can differ from the broadcast reply's source.
    (*d).get_addr_from_name.unwrap()(MSG_ReadString(), from);
    let n = hostCacheCount as usize;
    for j in 0..n {
        if (*d).addr_compare.unwrap()(from, &raw mut hostcache[j].addr) == 0 { return; }
    }
    hostCacheCount += 1;
    let entry = &raw mut hostcache[n];
    copy(&raw mut (*entry).name, MSG_ReadString());
    copy(&raw mut (*entry).map, MSG_ReadString());
    (*entry).users = MSG_ReadByte();
    (*entry).maxusers = MSG_ReadByte();
    if MSG_ReadByte() != VERSION {
        // Prefix '*' and retain at most 14 bytes of the server's name.
        let name = (&raw mut (*entry).name).cast::<c_char>();
        ptr::copy(name, name.add(1), 14);
        *name = b'*' as c_char;
        *name.add(15) = 0;
    }
    (*entry).addr = *from;
    (*entry).driver = net_driverlevel;
    (*entry).ldriver = i;
    copy(&raw mut (*entry).cname, (*d).addr_to_string.unwrap()(from));
    unique_name(n);
}

unsafe fn search(i: c_int, xmit: c_int) {
    let d = driver(i);
    let socket = (*d).control_sock;
    let mut local = Addr::new();
    (*d).get_socket_addr.unwrap()(socket, &raw mut local.0);
    if xmit != 0 {
        begin_versioned(REQ_SERVER_INFO);
        finish();
        (*d).broadcast.unwrap()(socket, net_message.data, net_message.cursize);
        SZ_Clear(msg());
    }
    let mut from = Addr::new();
    loop {
        let len = read(i, socket, &raw mut from.0);
        if len <= 0 { break; }
        if len < 4 { continue; }
        net_message.cursize = len;
        if (*d).addr_compare.unwrap()(&raw mut from.0, &raw mut local.0) >= 0
            || hostCacheCount as usize >= HOST_CACHE_SIZE {
            continue;
        }
        if valid(len) && MSG_ReadByte() == REP_SERVER_INFO {
            cache_server(i, &raw mut from.0);
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_SearchForHosts(xmit: c_int) {
    for i in 0..net_numlandrivers {
        if hostCacheCount as usize >= HOST_CACHE_SIZE { break; }
        if (*driver(i)).initialized != 0 { search(i, xmit); }
    }
}

unsafe fn connect_error(reason: *const c_char) -> bool {
    CON_Printf(0, c"%s\n".as_ptr(), reason);
    copy(&raw mut m_return_reason, reason);
    false
}

unsafe fn connect_reply(sock: *mut QSocket, to: *mut QSockAddr) -> bool {
    net_connect_no_response = 0;
    let d = driver((*sock).landriver);
    match MSG_ReadByte() {
        REP_REJECT => return connect_error(MSG_ReadString()),
        REP_ACCEPT => {
            (*sock).addr = *to;
            (*d).set_socket_port.unwrap()(&raw mut (*sock).addr, MSG_ReadLong());
        }
        _ => return connect_error(c"Bad Response".as_ptr()),
    }
    (*d).get_name_from_addr.unwrap()(to, (*sock).address.as_mut_ptr());
    (*sock).address[63] = 0; // the UDP driver's strncpy may fill all 63 bytes
    CON_Printf(0, c"Connection accepted\n".as_ptr());
    (*sock).last_message_time = SetNetTime();
    if (*d).connect.unwrap()((*sock).socket, &raw mut (*sock).addr) == -1 {
        return connect_error(c"Connect to Game failed".as_ptr());
    }
    m_return_onerror = 0;
    true
}

unsafe fn handshake(sock: *mut QSocket, host: *const c_char, to: *mut QSockAddr) -> bool {
    let i = (*sock).landriver;
    let socket = (*sock).socket;
    let d = driver(i);
    if (*d).connect.unwrap()(socket, to) == -1 { return false; }
    CON_Printf(0, c"trying...\n".as_ptr());
    SCR_UpdateScreen();
    let mut start = net_time;
    let mut from = Addr::new();
    for retry in 0..3 {
        if retry == 0 {
            SCR_SetLoadingStatus(c"Connecting to %s...".as_ptr(), host);
        } else {
            SCR_SetLoadingRetry(c"Connecting to %s... (retry %d)".as_ptr(), host, retry);
        }
        begin_versioned(REQ_CONNECT);
        send(i, socket, to);
        loop {
            SCR_LoadingTick();
            let len = read(i, socket, &raw mut from.0);
            if len < 0 { return connect_error(c"Network Error".as_ptr()); }
            if len > 0 {
                if (*d).addr_compare.unwrap()(&raw mut from.0, to) != 0 {
                    CON_Printf(0, c"wrong reply address\n".as_ptr());
                    CON_Printf(0, c"Expected: %s\n".as_ptr(), H2Dgram_StrAddr(to));
                    CON_Printf(0, c"Received: %s\n".as_ptr(), H2Dgram_StrAddr(&raw mut from.0));
                    SCR_UpdateScreen();
                } else if len >= 4 && valid(len) {
                    return connect_reply(sock, to);
                }
            }
            if SetNetTime() - start >= 2.5 { break; }
        }
        CON_Printf(0, c"still trying...\n".as_ptr());
        SCR_UpdateScreen();
        start = SetNetTime();
    }
    // Only silence allows NET_Connect's caller to try HexenWorld instead.
    net_connect_no_response = 1;
    connect_error(c"No Response".as_ptr())
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_Connect(host: *const c_char) -> *mut QSocket {
    for i in 0..net_numlandrivers {
        let d = driver(i);
        if (*d).initialized == 0 { continue; }
        let mut to = Addr::new();
        if (*d).get_addr_from_name.unwrap()(host, &raw mut to.0) == -1 { continue; }
        let socket = (*d).open_socket.unwrap()(0);
        if socket == INVALID { continue; }
        let sock = NET_NewQSocket();
        if !sock.is_null() {
            (*sock).socket = socket;
            (*sock).landriver = i;
            if handshake(sock, host, &raw mut to.0) { return sock; }
            NET_FreeQSocket(sock);
        }
        (*d).close_socket.unwrap()(socket);
        if m_return_onerror != 0 {
            H2Dgram_ReturnMenu();
            m_return_onerror = 0;
        }
    }
    ptr::null_mut()
}

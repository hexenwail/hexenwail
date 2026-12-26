// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld sv_send.c routing and message framing.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use msg_io_rs::{msg_io::*, sizebuf::SizeBufC};
use std::ffi::CStr;
use std::str::SplitAsciiWhitespace;
use std::sync::Mutex;
use sv_redirect_hw_rs::*;

const FIXTURE: &str = include_str!("fixtures/sv_redirect_hw.txt");
const CLIENTS: usize = 32;
const MAX_MSG: usize = 7500;
const POISON: u8 = 0xa5;
static SERVER_THREAD: Mutex<()> = Mutex::new(());

type Fields = SplitAsciiWhitespace<'static>;

fn number(fields: &mut Fields) -> i32 {
    fields.next().unwrap().parse().unwrap()
}

fn decode(fields: &mut Fields) -> Vec<u8> {
    let mut s = fields.next().unwrap();
    let mut out = Vec::new();
    while !s.is_empty() {
        let byte = u8::from_str_radix(&s[..2], 16).unwrap();
        s = &s[2..];
        let count = if let Some(run) = s.strip_prefix('*') {
            let (n, rest) = run.split_once(';').unwrap();
            s = rest;
            n.parse().unwrap()
        } else {
            1
        };
        out.resize(out.len() + count, byte);
    }
    out
}

struct Script(std::iter::Enumerate<std::str::Lines<'static>>);

impl Script {
    fn expect(&mut self, kind: &str) -> Fields {
        let (line, record) = self.0.next().expect("truncated trace");
        let mut fields = record.split_ascii_whitespace();
        assert_eq!(fields.next(), Some(kind), "line {}: {record}", line + 1);
        fields
    }
}

fn mode() -> i32 {
    unsafe { sv_redirected }
}

// Offset all caller storage by one byte. Keep the entire underlying allocation
// when the caller subsequently reduces maxsize, including discarded writes.
struct Channel {
    data: Vec<u8>,
    buf: SizeBufC,
}

impl Channel {
    fn new(size: usize) -> Self {
        let mut data = vec![POISON; size + 2];
        let buf = SizeBufC {
            allowoverflow: 0,
            overflowed: 0,
            data: data[1..].as_mut_ptr(),
            maxsize: size as i32,
            cursize: 0,
            name: c"redirect".as_ptr(),
        };
        Self { data, buf }
    }

    fn contents(&self) -> &[u8] {
        assert_eq!(self.data[0], POISON);
        assert_eq!(self.data[self.data.len() - 1], POISON);
        &self.data[1..self.data.len() - 1]
    }
}

// Read the archived C sender bytes with the production Rust receiver. Read
// through the NUL even when the message exceeds MSG_ReadString's scratch.
fn receive(mut fields: Fields) {
    let sent = decode(&mut fields);
    let cursor = number(&mut fields);
    let bad = number(&mut fields);
    let received = decode(&mut fields);
    assert_eq!(sent, received);
    let mut msg = Channel::new(sent.len());
    msg.data[1..=sent.len()].copy_from_slice(&sent);
    msg.buf.cursize = sent.len() as i32;
    unsafe {
        MSG_BeginReadingFrom(&mut msg.buf);
        for byte in received {
            assert_eq!(MSG_ReadByte(), i32::from(byte));
        }
        assert_eq!((msg_readcount, msg_badread), (cursor, bad));
        MSG_BeginReading();
    }
    assert_eq!(msg.contents(), sent);
}

fn packet() -> Vec<u8> {
    let mut data = [POISON; 8005 + 2];
    let n = unsafe { SvRedirectHw_Packet(data[1..].as_mut_ptr()) } as usize;
    assert!((6..=8005).contains(&n));
    assert_eq!(data[0], POISON);
    assert!(data[n + 1..].iter().all(|&b| b == POISON));
    data[1..=n].to_vec()
}

#[derive(Default)]
struct Server {
    channels: Vec<Channel>,
    host: usize,
    clients: [(i32, i32); CLIENTS],
    log: Option<Vec<u8>>,
    switch_client: bool,
    reenter: bool,
    cancel: bool,
}

impl Server {
    fn reset(&mut self) {
        *self = Self::default();
        self.channels = (0..=CLIENTS)
            .map(|i| Channel::new(if i == 0 { 16384 } else { MAX_MSG }))
            .collect();
    }

    fn state(&self, mut fields: Fields, line: usize) {
        assert_eq!(mode(), number(&mut fields), "mode at line {line}");
        assert_eq!(self.host, number(&mut fields) as usize);
        for (i, channel) in self.channels.iter().enumerate() {
            let contents = channel.contents();
            let buf = &channel.buf;
            if buf.cursize == 0 && buf.overflowed == 0 && contents.iter().all(|&x| x == POISON) {
                continue;
            }
            assert_eq!(i, number(&mut fields) as usize, "channel at line {line}");
            assert_eq!(buf.cursize, number(&mut fields));
            assert_eq!(buf.overflowed, number(&mut fields));
            assert_eq!(contents, decode(&mut fields), "channel {i} at line {line}");
        }
        assert_eq!(fields.next(), None, "missing channel at line {line}");
    }

    // Model non-returning C exits and the recursive print *before* SZ_Clear.
    // The adapter gate exercises actual SZ_GetSpace with C callbacks/longjmp.
    fn reserve(&mut self, script: &mut Script, i: usize, len: i32) -> bool {
        let buf = &self.channels[i].buf;
        let (used, max) = (buf.cursize, buf.maxsize);
        if used + len <= max {
            return true;
        }
        assert_eq!(i, 0);
        let detail = format!("redirect: currently {used} of {max}, requested {len}");
        if buf.allowoverflow == 0 || len > max {
            let error = if buf.allowoverflow == 0 {
                format!("SZ_GetSpace: overflow without allowoverflow set\n{detail}\0")
            } else {
                format!("SZ_GetSpace: {len} is > full buffer size (redirect, {max})\0")
            };
            assert_eq!(decode(&mut script.expect("fatal")), error.as_bytes());
            return false;
        }
        let warning = format!("SZ_GetSpace: overflow\n{detail}\n\0");
        self.console(script, 1, warning.as_bytes());
        let buf = &mut self.channels[i].buf;
        buf.cursize = 0;
        buf.overflowed = 1;
        true
    }

    fn console(&mut self, script: &mut Script, flags: u32, expected: &[u8]) {
        self.run(script, Print::console(flags, 0, false), None, Some(expected));
    }

    // Drive the action boundary as sv_send.c does. Each action must consume
    // the very next callback record. Only Format supplies input to the port.
    fn run(&mut self, script: &mut Script, mut call: Print, mut target: Option<usize>, nested: Option<&[u8]>) {
        let mut storage = [POISON; 4098];
        let mut msg = std::ptr::null();
        let mut input = Vec::new();
        let mut next_client = 0;
        for _ in 0..(CLIENTS * 4 + 8) {
            let action = unsafe { SvRedirectHw_Next(&mut call, msg) };
            if !msg.is_null() {
                assert_eq!(&storage[1..=input.len()], input);
                assert_eq!(storage[0], POISON);
                assert!(storage[input.len() + 1..].iter().all(|&b| b == POISON));
            }
            match action {
                Action::Format => {
                    assert!(msg.is_null());
                    let mut fields = script.expect("format");
                    let capacity = number(&mut fields) as usize;
                    input = decode(&mut fields);
                    assert!(input.len() <= capacity && input.last() == Some(&0));
                    if let Some(expected) = nested {
                        assert_eq!(input, expected);
                    }
                    storage[1..=input.len()].copy_from_slice(&input);
                    msg = storage[1..].as_ptr().cast();
                    call.set_text(msg);
                }
                Action::Echo => {
                    let mut fields = script.expect("term");
                    assert_eq!(mode(), number(&mut fields));
                    assert_eq!(unsafe { CStr::from_ptr(msg) }.to_bytes_with_nul(), decode(&mut fields));
                    if std::mem::take(&mut self.switch_client) {
                        self.host = 1;
                    }
                }
                Action::Log => {
                    if let Some(log) = &mut self.log {
                        log.extend_from_slice(unsafe { CStr::from_ptr(msg) }.to_bytes());
                        assert_eq!(*log, decode(&mut script.expect("log")));
                    }
                }
                Action::BroadcastEcho => {
                    self.console(script, 1, unsafe { CStr::from_ptr(msg) }.to_bytes_with_nul());
                }
                Action::Lookup => {
                    let i = call.lookup(&self.clients);
                    assert_eq!(i, next_client);
                    next_client += 1;
                    target = Some(i);
                }
                Action::Opcode | Action::Level => {
                    let mut fields = script.expect("byte");
                    let i = target.unwrap_or(self.host);
                    assert_eq!(i, number(&mut fields) as usize);
                    assert_eq!(call.byte(), number(&mut fields));
                    if !self.reserve(script, i, 1) {
                        return;
                    }
                    unsafe { MSG_WriteByte(&mut self.channels[i].buf, call.byte()) };
                }
                Action::Text => {
                    let mut fields = script.expect("text");
                    let i = target.unwrap_or(self.host);
                    assert_eq!(i, number(&mut fields) as usize);
                    let text = decode(&mut fields);
                    assert_eq!(unsafe { CStr::from_ptr(call.text()) }.to_bytes_with_nul(), text);
                    if !self.reserve(script, i, text.len() as i32) {
                        return;
                    }
                    unsafe { MSG_WriteString(&mut self.channels[i].buf, call.text()) };
                }
                Action::Packet => {
                    let mut fields = script.expect("send");
                    assert_eq!(mode(), number(&mut fields));
                    assert_eq!(27001, number(&mut fields));
                    let snapshot = packet();
                    assert_eq!(snapshot, decode(&mut fields));
                    if std::mem::take(&mut self.cancel) {
                        return;
                    }
                    if std::mem::take(&mut self.reenter) {
                        self.console(script, 0, b"during send\0");
                    }
                    let frame = script.expect("frame");
                    assert_eq!(snapshot, decode(&mut frame.clone()));
                    receive(frame);
                }
                Action::Done => {
                    assert!(next_client == 0 || next_client == CLIENTS);
                    return;
                }
                Action::Start => panic!("unexpected Start"),
            }
        }
        panic!("action loop did not finish");
    }
}

#[test]
fn replay_c_fixtures() {
    let _lock = SERVER_THREAD.lock().unwrap();
    assert_eq!(mode(), 0);
    let mut script = Script(FIXTURE.lines().enumerate());
    let mut server = Server::default();
    while let Some((index, line)) = script.0.next() {
        let mut fields = line.split_ascii_whitespace();
        let kind = fields.next().unwrap();
        let mut n = || number(&mut fields);
        match kind {
            "reset" => server.reset(),
            "logging" => server.log = Some(Vec::new()),
            "switch" => server.switch_client = true,
            "reenter" => server.reenter = true,
            "cancel" => server.cancel = true,
            "buffer" => {
                let buf = &mut server.channels[0].buf;
                buf.maxsize = n();
                buf.cursize = n();
                buf.allowoverflow = n();
            }
            "state" => server.state(fields, index + 1),
            "frame" => receive(fields),
            "begin" => unsafe { SV_BeginRedirect(n()) },
            "end" => server.run(&mut script, Print::new(Source::End), None, None),
            "console" => {
                let call = Print::console(n() as u32, n(), n() != 0 && server.log.is_some());
                server.run(&mut script, call, None, None);
            }
            "client" => server.run(&mut script, Print::client(n(), n()), Some(server.host), None),
            "command" => server.run(&mut script, Print::command(n()), Some(CLIENTS), None),
            "broadcast" => {
                let call = Print::broadcast(n(), CLIENTS as i32);
                for slot in &mut server.clients {
                    *slot = (n(), n());
                }
                server.run(&mut script, call, None, None);
            }
            _ => panic!("unexpected record at line {}: {line}", index + 1),
        }
    }
    assert_eq!(mode(), 0);
    for (kind, floor) in [
        ("reset", 16), ("logging", 1), ("switch", 1), ("reenter", 1), ("cancel", 1),
        ("buffer", 16), ("state", 89), ("frame", 22), ("begin", 25), ("end", 26),
        ("console", 39), ("client", 2), ("command", 2), ("broadcast", 1), ("format", 50),
        ("term", 10), ("log", 4), ("byte", 44), ("text", 21), ("send", 10), ("fatal", 4),
    ] {
        let count = FIXTURE.lines().filter(|line| line.split_ascii_whitespace().next() == Some(kind)).count();
        assert!(count >= floor, "{kind}: {count} < {floor}");
    }
}

#[test]
fn every_full_packet_split_preserves_whole_prints() {
    let _lock = SERVER_THREAD.lock().unwrap();
    // Every legal two-print split at 7999, and both adjacent totals. Distinct
    // payloads catch both a split suffix and a replay of the previous print.
    for total in 7998..=8000 {
        for left in total - 4095..=4095 {
            unsafe { SV_BeginRedirect(2) };
            let mut expected = b"\xff\xff\xff\xffn".to_vec();
            for (byte, len) in [(b'a', left), (b'b', total - left)] {
                let mut msg = vec![byte; len + 1];
                msg[len] = 0;
                let mut call = Print::console(0, 0, false);
                let mut next = || unsafe { SvRedirectHw_Next(&mut call, msg.as_ptr().cast()) };
                assert!(matches!(next(), Action::Format));
                if expected.len() + len > 8004 {
                    assert!(matches!(next(), Action::Packet));
                    expected.push(0);
                    assert_eq!(packet(), expected);
                    expected.truncate(5);
                }
                assert!(matches!(next(), Action::Done));
                assert!(msg[..len].iter().all(|&b| b == byte) && msg[len] == 0);
                expected.extend_from_slice(&msg[..len]);
            }
            let mut end = Print::new(Source::End);
            let mut next = || unsafe { SvRedirectHw_Next(&mut end, std::ptr::null()) };
            assert!(matches!(next(), Action::Packet));
            expected.push(0);
            assert_eq!(packet(), expected);
            assert!(matches!(next(), Action::Done));
            assert_eq!(mode(), 0);
        }
    }
}

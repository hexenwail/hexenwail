// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 1999,2004 contributors of the QuakeForge project
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// From hw_utils/hwmaster/{master,net,sys_unix,sys_win}.c
#![forbid(unsafe_code)]

#[path = "hwmaster/commands.rs"]
mod commands;
#[cfg(test)]
#[path = "hwmaster/tests.rs"]
mod tests;

use commands::Filter;
use hexen_tools::{
    atoi,
    hw::{resolve, LIST_HEADER, PORT_MASTER},
    os_error,
};
#[cfg(any(not(windows), test))]
use std::fs;
use std::{
    collections::VecDeque,
    env,
    ffi::OsString,
    io::ErrorKind,
    net::{Ipv4Addr, SocketAddr, SocketAddrV4, UdpSocket},
    path::PathBuf,
    time::{Duration, Instant},
};

const VERSION: &str = "1.2.7";
const TIMEOUT: Duration = Duration::from_secs(450);
const MAX_DATAGRAM: usize = 1450;
const MAX_UDP_PACKET: usize = MAX_DATAGRAM + 9;
const MAX_SERVERS: usize = (MAX_DATAGRAM - LIST_HEADER.len()) / 6;

struct Master {
    local: Ipv4Addr,
    filters: Vec<Filter>,
    // New registrations go first. Refreshing a server must not reorder it.
    servers: VecDeque<(SocketAddrV4, Instant)>,
}

impl Master {
    fn new(local: Ipv4Addr) -> Self {
        Self {
            local,
            filters: Vec::new(),
            servers: VecDeque::new(),
        }
    }

    fn expire(&mut self, now: Instant) {
        self.servers.retain(|(addr, last)| {
            if now.duration_since(*last) > TIMEOUT {
                println!("{addr} timed out");
                false
            } else {
                true
            }
        });
    }

    fn send_list(&self, socket: &UdpSocket, to: SocketAddrV4) {
        let mut buf = [0; MAX_DATAGRAM];
        buf[..LIST_HEADER.len()].copy_from_slice(LIST_HEADER);
        let mut end = LIST_HEADER.len();
        for (addr, _) in &self.servers {
            buf[end..end + 4].copy_from_slice(&addr.ip().octets());
            buf[end + 4..end + 6].copy_from_slice(&addr.port().to_be_bytes());
            end += 6;
        }
        if let Err(e) = socket.send_to(&buf[..end], to) {
            if e.kind() != ErrorKind::WouldBlock {
                println!("NET_SendPacket ERROR: {}", os_error(&e));
            }
        }
    }

    fn packet(&mut self, socket: &UdpSocket, from: SocketAddrV4, data: &[u8], now: Instant) {
        match data {
            [] => (),
            _ if data.len() >= MAX_UDP_PACKET => println!("Oversize packet from {from}"),
            [_, op @ (b'k' | b'a' | b'C'), ..] => {
                let addr = self.filtered(from);
                if *op == b'C' {
                    println!("{addr} >> S2M_SHUTDOWN");
                    self.servers.retain(|(a, _)| *a != addr);
                    return;
                }
                let event = if *op == b'k' { "A2A_PING" } else { "S2M_HEARTBEAT" };
                println!("{addr} >> {event}");
                if let Some((_, last)) = self.servers.iter_mut().find(|(a, _)| *a == addr) {
                    *last = now;
                } else {
                    // The protocol has one datagram and no continuation. Keep the
                    // newest complete entries instead of overflowing halfway through one.
                    if self.servers.len() == MAX_SERVERS {
                        self.servers.pop_back();
                        println!("SZ_GetSpace: overflow");
                    }
                    self.servers.push_front((addr, now));
                }
            }
            [_, b'c', ..] | [0, b'y', ..] => {
                let client = if data[1] == b'c' { "Gamespy" } else { "Pingtool" };
                println!("{from} >> {client} server list request");
                self.send_list(socket, from);
            }
            _ => {
                println!("{from} >> unknown packet:");
                for (i, row) in data.chunks(16).enumerate() {
                    print!("{:04X}:", i * 16);
                    for b in row {
                        print!(" {b:02X}");
                    }
                    print!("{:width$}", "", width = 1 + (16 - row.len()) * 3);
                    for &b in row {
                        print!("{}", if (32..=126).contains(&b) { b as char } else { '.' });
                    }
                    println!();
                }
            }
        }
    }
}

#[cfg(windows)]
fn filters_path() -> Result<PathBuf, String> {
    Ok(PathBuf::from("filters.ini"))
}

#[cfg(not(windows))]
fn filters_path() -> Result<PathBuf, String> {
    // On Unix home_dir also consults the account database if HOME is unset.
    #[allow(deprecated)]
    let home = env::home_dir().ok_or("Couldn't determine userspace directory")?;
    let legacy = home.join(".hwmaster");
    let dir = if cfg!(any(target_os = "macos", target_os = "haiku")) || legacy.is_dir() {
        legacy
    } else {
        env::var_os("XDG_CONFIG_HOME")
            .map(PathBuf::from)
            .filter(|p| p.is_absolute())
            .unwrap_or_else(|| home.join(".config"))
            .join("hwmaster")
    };
    println!("Userdir: {}", dir.display());
    fs::create_dir_all(&dir).map_err(|e| {
        format!("Unable to create directory {}: {}", dir.display(), os_error(&e))
    })?;
    Ok(dir.join("filters.ini"))
}

// A heartbeat from 127.0.0.1 advertises the master's hostname address, not
// necessarily the interface selected with -ip. No route probe is needed.
fn local_ip() -> Ipv4Addr {
    #[cfg(target_os = "linux")]
    let hostname = fs::read_to_string("/proc/sys/kernel/hostname").ok();
    #[cfg(not(target_os = "linux"))]
    let hostname: Option<String> = None;
    hostname
        .or_else(|| env::var("COMPUTERNAME").ok())
        .or_else(|| env::var("HOSTNAME").ok())
        .and_then(|host| resolve(host.trim(), 0).ok())
        .map_or(Ipv4Addr::UNSPECIFIED, |addr| *addr.ip())
}

// inet_addr accepts shortened addresses such as 127.1, and components
// written in octal or hexadecimal. Binding must not do a hostname lookup.
fn bind_ip(s: &str) -> Option<Ipv4Addr> {
    let mut parts = s.split('.').peekable();
    let mut bits = 32;
    let mut addr = 0;
    while let Some(part) = parts.next() {
        if !part.as_bytes().first()?.is_ascii_digit() {
            return None;
        }
        let value = if let Some(hex) = part.strip_prefix("0x").or_else(|| part.strip_prefix("0X")) {
            u32::from_str_radix(hex, 16).ok()?
        } else if part.starts_with('0') {
            u32::from_str_radix(part, 8).ok()?
        } else {
            part.parse().ok()?
        };
        if parts.peek().is_none() {
            if value > (u32::MAX >> (32 - bits)) {
                return None;
            }
            addr |= value;
        } else {
            if bits == 8 || value > 255 {
                return None;
            }
            bits -= 8;
            addr |= value << bits;
        }
    }
    (addr != u32::MAX).then(|| Ipv4Addr::from(addr))
}

fn bind(args: &[OsString]) -> Result<UdpSocket, String> {
    let option = |name: &str| args.iter().position(|a| a == name);
    let port = if let Some(s) = option("-port").and_then(|i| args.get(i + 1)) {
        let n = atoi(s.as_encoded_bytes());
        println!("Port: {n}");
        if n == -1 {
            0
        } else {
            n as u16
        }
    } else {
        PORT_MASTER
    };
    let ip = option("-ip").or_else(|| option("-bindip"));
    let ip = if let Some(s) = ip.and_then(|i| args.get(i + 1)) {
        let s = s.to_string_lossy();
        let ip = bind_ip(&s).ok_or_else(|| format!("{s} is not a valid IP address"))?;
        println!("Binding to IP Interface Address of {ip}");
        ip
    } else {
        Ipv4Addr::UNSPECIFIED
    };
    let socket = UdpSocket::bind((ip, port))
        .map_err(|e| format!("UDP_OpenSocket: bind: {}", os_error(&e)))?;
    socket
        .set_read_timeout(Some(Duration::from_millis(10)))
        .map_err(|e| format!("UDP_OpenSocket: {}", os_error(&e)))?;
    Ok(socket)
}

// C's __TIME__ and __DATE__ honor SOURCE_DATE_EPOCH in UTC. Use the Nix
// utilities' reproducible epoch (1980-01-01) for standalone builds too.
fn print_build_stamp() {
    let seconds = option_env!("SOURCE_DATE_EPOCH")
        .and_then(|s| s.parse::<u64>().ok())
        .filter(|&t| t <= 253_402_300_799) // end of year 9999
        .unwrap_or(315_532_800);
    let mut days = seconds / 86400;
    let mut year = 1970;
    let leap = |y| y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
    loop {
        let size = if leap(year) { 366 } else { 365 };
        if days < size {
            break;
        }
        days -= size;
        year += 1;
    }
    let feb = if leap(year) { 29 } else { 28 };
    let months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
    let mut month = 0;
    for size in [31, feb, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31] {
        if days < size {
            break;
        }
        days -= size;
        month += 1;
    }
    println!(
        "Exe: {:02}:{:02}:{:02} {} {:2} {year}",
        seconds / 3600 % 24,
        seconds / 60 % 60,
        seconds % 60,
        months[month],
        days + 1,
    );
}

fn start() -> Result<(), String> {
    let args: Vec<_> = env::args_os().skip(1).collect();
    for arg in &args {
        match arg.to_string_lossy().as_ref() {
            "-h" | "-help" | "--help" | "-?" => {
                println!("HexenWorld master server {VERSION}\n\nUsage:     hwmaster [-port xxxxx]\nSee the documentation for details\n");
                return Ok(());
            }
            "-v" | "-version" | "--version" => {
                println!("hwmaster {VERSION}");
                return Ok(());
            }
            _ => (),
        }
    }
    let path = filters_path()?;
    let socket = bind(&args)?;
    let port = socket
        .local_addr()
        .map_err(|e| format!("NET_GetLocalAddress: getsockname: {}", os_error(&e)))?
        .port();
    let mut master = Master::new(local_ip());
    println!("IP address {}:{port}\nUDP Initialized", master.local);
    print_build_stamp();
    println!("======== HW master {VERSION} initialized ========\n");
    master.load(&path)?;

    let commands = commands::console()?;
    let mut buf = [0; MAX_UDP_PACKET];
    loop {
        for line in commands.try_iter().take(32) {
            if master.execute(&line) {
                println!("Shutting down.");
                drop(socket);
                return master.save(&path);
            }
        }
        master.expire(Instant::now());
        match socket.recv_from(&mut buf) {
            Ok((len, SocketAddr::V4(from))) => {
                master.packet(&socket, from, &buf[..len], Instant::now());
            }
            Ok((_, SocketAddr::V6(_))) => unreachable!("IPv4 socket"),
            Err(e) => match e.kind() {
                ErrorKind::WouldBlock | ErrorKind::TimedOut | ErrorKind::Interrupted => (),
                #[cfg(windows)]
                ErrorKind::ConnectionReset => println!("Connection reset by peer"),
                #[cfg(windows)]
                _ if e.raw_os_error() == Some(10040) => println!("Oversize packet"),
                _ => println!("NET_GetPacket warning: {}", os_error(&e)),
            },
        }
    }
}

fn main() {
    if let Err(message) = start() {
        println!("\nFATAL ERROR: {message}\n");
        std::process::exit(1);
    }
}

// SPDX-License-Identifier: GPL-2.0-or-later
// IPv4 utility protocol from hw_utils/hwmquery and hw_utils/hwrcon.
// Copyright (C) 2006-2011 O. Sezer <sezero@users.sourceforge.net>
use std::net::{SocketAddr, SocketAddrV4, ToSocketAddrs};

pub const PORT_MASTER: u16 = 26900;
pub const PORT_SERVER: u16 = 26950;
pub const LIST_HEADER: &[u8; 7] = b"\xff\xff\xff\xff\xffd\n";

pub fn resolve(address: &str, default: u16) -> Result<SocketAddrV4, String> {
    let (host, port) = address.split_once(':').unwrap_or((address, ""));
    let port = crate::atoi(port) as u16;
    let port = if port == 0 { default } else { port };
    (host, port)
        .to_socket_addrs()
        .ok()
        .and_then(|mut addresses| {
            addresses.find_map(|a| match a {
                SocketAddr::V4(v) => Some(v),
                SocketAddr::V6(_) => None,
            })
        })
        .ok_or_else(|| format!("Unable to resolve address {address}"))
}

pub const RCON_HEADER: &[u8] = b"\xff\xff\xff\xffrcon ";
pub const RCON_LIMIT: usize = 256;

pub fn client(
    version: &str,
    usage: &str,
    run: impl FnOnce(std::net::UdpSocket, SocketAddrV4, &[String]) -> Result<(), String>,
) {
    println!("{version}");
    let args: Vec<_> = std::env::args().collect();
    let master = usage.is_empty();
    if args.len() < if master { 2 } else { 3 } {
        println!("Usage: {} <address>[:port]{usage}", args[0]);
        std::process::exit(1);
    }
    let result =
        resolve(&args[1], if master { PORT_MASTER } else { PORT_SERVER }).and_then(|peer| {
            let socket = std::net::UdpSocket::bind("0.0.0.0:0")
                .map_err(|e| format!("Couldn't open socket: {}", crate::os_error(&e)))?;
            if !master {
                println!("Using address {peer}");
            }
            run(socket, peer, &args[2..])
        });
    if let Err(error) = result {
        println!("\nERROR: {error}\n");
        std::process::exit(1);
    }
}

pub fn receive(
    socket: &std::net::UdpSocket,
    bytes: &mut [u8],
    timeout: std::time::Duration,
) -> Result<Option<usize>, String> {
    use std::io::ErrorKind;
    socket
        .set_read_timeout(Some(timeout))
        .map_err(|e| crate::os_error(&e))?;
    match socket.recv_from(bytes) {
        Ok((n, _)) if n == bytes.len() => Err("Received oversized packet!".into()),
        Ok((n, _)) => Ok(Some(n)),
        Err(e) if matches!(e.kind(), ErrorKind::TimedOut | ErrorKind::WouldBlock) => Ok(None),
        Err(e) => Err(format!("Recv failed: {}", crate::os_error(&e))),
    }
}

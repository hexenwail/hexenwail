// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1998 Michael Dwyer <mdwyer@holly.colostate.edu>
// Copyright (C) 2006-2011 O. Sezer <sezero@users.sourceforge.net>
#![forbid(unsafe_code)]
use hexen_tools::hw::*;
#[path = "hwterm/huffman.rs"]
mod huffman;
use std::io::{self, BufRead, Write};
use std::time::Duration;
fn main() {
    client("HWTERM 1.2.7", " <password>", |socket, peer, args| {
        let mut packet = Vec::with_capacity(RCON_LIMIT);
        packet.extend_from_slice(RCON_HEADER);
        if packet.len() + args[0].len() + 2 >= RCON_LIMIT {
            return Err("Command too long".into());
        }
        packet.extend_from_slice(args[0].as_bytes());
        packet.push(b' ');
        let start = packet.len();
        let codec = huffman::Codec::new();
        let mut response = [0; RCON_LIMIT * 10];
        let mut input = io::stdin().lock();
        use std::io::{IsTerminal, Read};
        let interactive = input.is_terminal();
        let mut output = io::stdout().lock();
        let err = |e: io::Error| hexen_tools::os_error(&e);
        println!("Use CTRL-C to exit");
        loop {
            print!("RCON> ");
            output.flush().map_err(err)?;
            // Ctrl-D repeats the previous command on a tty. Pipe EOF must not replay it.
            if input.fill_buf().map_err(err)?.is_empty() {
                if !interactive || packet.len() == start {
                    return Ok(());
                }
            } else {
                packet.truncate(start);
                input
                    .by_ref()
                    .take((RCON_LIMIT - start + 1) as u64)
                    .read_until(b'\n', &mut packet)
                    .map_err(err)?;
                if packet.last() == Some(&b'\n') {
                    packet.pop();
                    if packet.last() == Some(&b'\r') {
                        packet.pop();
                    }
                }
                if packet.len() == start {
                    continue;
                }
                if packet.len() >= RCON_LIMIT {
                    return Err("Command too long".into());
                }
                packet.push(0);
            }
            socket
                .send_to(&codec.encode(&packet), peer)
                .map_err(|e| format!("Sendto failed: {}", err(e)))?;
            let mut timeout = Duration::from_secs(5);
            loop {
                let Some(n) = receive(&socket, &mut response, timeout)? else {
                    if timeout.as_secs() > 0 {
                        println!("*** timeout waiting for reply");
                    }
                    break;
                };
                let decoded = codec.decode(&response[..n], response.len())?;
                let text = decoded
                    .strip_prefix(b"\xff\xff\xff\xffn")
                    .ok_or("Invalid response received")?;
                output
                    .write_all(text.split(|&b| b == 0).next().unwrap())
                    .map_err(err)?;
                writeln!(output).map_err(err)?;
                timeout = Duration::from_millis(50);
            }
        }
    })
}

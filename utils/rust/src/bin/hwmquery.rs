// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2006-2011 O. Sezer <sezero@users.sourceforge.net>
#![forbid(unsafe_code)]
use hexen_tools::hw::*;
use std::time::Duration;
fn main() {
    client("HWMASTER QUERY 0.2.3", "", |socket, peer, _| {
        println!("Querying master server at {peer}");
        socket
            .send_to(b"\xffc\0", peer)
            .map_err(|e| format!("Sendto failed: {}", hexen_tools::os_error(&e)))?;
        let mut bytes = [0; 2048];
        let n = receive(&socket, &mut bytes, Duration::from_secs(5))?
            .ok_or("*** timeout waiting for reply")?;
        let list = bytes[..n]
            .strip_prefix(LIST_HEADER)
            .ok_or("Invalid response received")?;
        print!("H2W Servers registered at {peer}:");
        if list.is_empty() {
            println!(" NONE");
            return Ok(());
        }
        let entries = list.chunks_exact(6);
        println!(" {} entries", entries.len());
        if !entries.remainder().is_empty() {
            println!("Warning: not counting truncated last entry");
        }
        for e in entries {
            println!(
                "{}.{}.{}.{}:{}",
                e[0],
                e[1],
                e[2],
                e[3],
                u16::from_be_bytes([e[4], e[5]])
            );
        }
        Ok(())
    })
}

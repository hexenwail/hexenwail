// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1998 Michael Dwyer <mdwyer@holly.colostate.edu>
// Copyright (C) 2006-2011 O. Sezer <sezero@users.sourceforge.net>
#![forbid(unsafe_code)]
use hexen_tools::hw::*;
fn main() {
    client(
        "HWRCON 1.2.7",
        " <password> commands ...",
        |socket, peer, args| {
            let mut packet = Vec::with_capacity(RCON_LIMIT);
            packet.push(0xff); // Uncompressed Huffman frame.
            packet.extend_from_slice(RCON_HEADER);
            for arg in args {
                if packet.len() + arg.len() + 1 >= RCON_LIMIT {
                    return Err("Command too long".into());
                }
                packet.extend_from_slice(arg.as_bytes());
                packet.push(b' ');
            }
            *packet.last_mut().unwrap() = 0;
            socket
                .send_to(&packet, peer)
                .map_err(|e| format!("Sendto failed: {}", hexen_tools::os_error(&e)))?;
            Ok(())
        },
    )
}

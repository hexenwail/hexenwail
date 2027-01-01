// SPDX-License-Identifier: GPL-2.0-or-later
// IPv4 comparison and display from engine/hexen2/net_udp.c and
// engine/hexenworld/shared/net_udp.c. Neither host's ABI includes this type.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use crate::libc_ffi::q_snprintf;

/// Both transports store ports in network order. Compare only these fields,
/// never sockaddr padding, netadr_t.pad or a BSD length byte.
pub(crate) struct Endpoint {
    pub ip: [u8; 4],
    pub port: u16,
}

#[forbid(unsafe_code)]
impl Endpoint {
    /// Hexen II distinguishes a port mismatch from a different host.
    /// HexenWorld only needs to know whether the result is zero.
    pub fn compare(&self, other: &Self) -> c_int {
        if self.ip != other.ip {
            -1
        } else {
            (self.port != other.port) as c_int
        }
    }
}

/// Format a bare IP or an endpoint. A network-order port of zero still prints `:0`.
///
/// # Safety
/// `dst` must be exclusively writable for N bytes. Each API supplies its own
/// static buffer; the next call on that buffer overwrites the result.
pub(crate) unsafe fn format<const N: usize>(
    ip: [u8; 4], port: Option<u16>, dst: *mut [c_char; N],
) -> *const c_char {
    const { assert!(N >= 22) }; // 255.255.255.255:65535 and the terminator
    let [a, b, c, d] = ip.map(c_int::from);
    // SAFETY: N covers both forms, each %i receives a promoted C int,
    // and q_snprintf retains neither pointer.
    unsafe {
        match port {
            Some(port) => q_snprintf(dst.cast(), N, c"%i.%i.%i.%i:%i".as_ptr(),
                                     a, b, c, d, c_int::from(u16::from_be(port))),
            None => q_snprintf(dst.cast(), N, c"%i.%i.%i.%i".as_ptr(), a, b, c, d),
        }
    };
    dst.cast()
}

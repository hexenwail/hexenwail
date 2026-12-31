// SPDX-License-Identifier: GPL-2.0-or-later
// Connection selection from hexen2/cl_main.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

use core::ffi::CStr;

fn strip_scheme<'a>(host: &'a CStr, scheme: &[u8]) -> Option<&'a CStr> {
    let prefix = host.to_bytes().get(..scheme.len())?;
    prefix.eq_ignore_ascii_case(scheme).then(|| &host[scheme.len()..])
}

// The recent-server menu strips only HW. Explicit H2 addresses must survive
// the menu so the connection probe cannot fall back to another protocol.
pub(crate) fn world_address(host: &CStr) -> Option<&CStr> {
    strip_scheme(host, b"hw://")
}

pub(crate) enum Target<'a> {
    World(&'a CStr),
    Hexen(&'a CStr, bool),
}

pub(crate) fn target(host: &CStr) -> Target<'_> {
    if let Some(name) = world_address(host) {
        return Target::World(name);
    }
    if let Some(name) = strip_scheme(host, b"h2://") {
        return Target::Hexen(name, false);
    }
    let name = host.to_bytes();
    Target::Hexen(host, !name.is_empty() && !name.eq_ignore_ascii_case(b"local"))
}

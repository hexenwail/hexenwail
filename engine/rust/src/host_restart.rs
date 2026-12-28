// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::host_reentry::{load_level, reenter};
use crate::server_client_h2::{sv, PRINT_NORMAL};
use crate::vm_callback::{host_error, VmResult};
use core::ffi::c_char;

#[cfg(feature = "cmd")]
use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv};
#[cfg(not(feature = "cmd"))]
extern "C" {
    static cmd_source: i32;
    fn Cmd_Argc() -> i32;
    fn Cmd_Argv(index: i32) -> *const c_char;
}
extern "C" {
    fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn va(format: *const c_char, ...) -> *mut c_char;
    #[cfg(not(feature = "engine_storage"))]
    static host_listen: i32;
    #[cfg(not(feature = "engine_storage"))]
    fn SV_TrySpawnServer(name: *const c_char, spot: *const c_char) -> i32;
}

// The fallback when restart restore finds no saved level uses the same
// previous-map time as changelevel2, not the zero delta of a loaded restart.
#[no_mangle]
pub static mut old_svtime: f64 = 0.0;

unsafe fn restart(listen: i32) -> VmResult<()> {
    // Spawning clears sv, including both strings.
    let name = sv.name;
    let spot = sv.map.startspot;
    let restore = Cmd_Argc() == 2 && q_strcasecmp(Cmd_Argv(1), c"restore".as_ptr()) == 0;
    if restore && load_level(name.as_ptr(), spot.as_ptr(), 3)? {
        return Ok(());
    }
    #[cfg(feature = "engine_storage")]
    crate::sv_main_spawn::spawn_server(name.as_ptr(), spot.as_ptr())?;
    #[cfg(not(feature = "engine_storage"))]
    crate::vm_callback::status(SV_TrySpawnServer(name.as_ptr(), spot.as_ptr()))?;
    // A failed settling frame can leave sv.active set. Check cancellation first.
    if sv.active == 0 {
        return host_error(va(
            c"Host_Restart_f: cannot restart map %s".as_ptr(),
            name.as_ptr(),
        ));
    }
    if restore {
        reenter(0, old_svtime, listen)?;
    }
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn Host_Restart_f() {
    if cmd_source != 1 {
        return;
    }
    #[cfg(feature = "engine_storage")]
    let listen = i32::from(!cfg!(feature = "h2ded_target"));
    #[cfg(not(feature = "engine_storage"))]
    let listen = host_listen;
    if sv.active == 0 {
        if listen == 0 {
            CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr());
        }
        return;
    }
    #[cfg(all(feature = "engine_storage", not(feature = "h2ded_target")))]
    if crate::client_static::cls.demoplayback != 0 || crate::host_map::autoload() {
        return;
    }
    let _ = restart(listen);
}

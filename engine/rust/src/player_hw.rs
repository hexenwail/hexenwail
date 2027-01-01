// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld's current client and player, from sv_main.c and sv_user.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The server thread owns both slots. Send and spawn walk host_client alone;
// sv_player can still name the last command's edict. Callbacks may redirect
// either slot, so reload the pointer rather than borrowing across a call.

#[cfg(all(feature = "engine_storage", any(feature = "sys_unix_hw", feature = "hwsv_target")))]
#[no_mangle]
pub static mut host_client: *mut u8 = core::ptr::null_mut();

#[cfg(all(feature = "engine_storage", any(feature = "sys_unix_hw", feature = "hwsv_target")))]
#[no_mangle]
pub static mut sv_player: *mut u8 = core::ptr::null_mut();

// Detached hosts provide the C slots, even when using Rust movement storage.
#[cfg(not(all(feature = "engine_storage", any(feature = "sys_unix_hw", feature = "hwsv_target"))))]
extern "C" {
    pub static mut host_client: *mut u8;
    #[cfg(any(feature = "sv_user_hw", feature = "sv_ucmd_hw", feature = "sv_ccmds_hw"))]
    pub static mut sv_player: *mut u8;
}

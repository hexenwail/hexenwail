// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/cvar.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2008-2010  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Cvars are the engine's name/value store: every setting the player, a config
// file or a mod can name goes through this file.  Three properties of the C
// original shape the port, and the first two are why the ownership model in
// history/rust_phase6_cvar_ownership.md was written before the port started.
//
// 1. `cvar_t` is caller-owned.  It is a public struct in cvar.h and 105
//    translation units under engine/ reference it, nearly all as file-scope
//    globals that Cvar_RegisterVariable links into the list by pointer.  Rust
//    never allocates, copies, moves or frees one; it owns only the list head,
//    the 64-entry alias table and the two strings hanging off each node.
//
// 2. `string` and `default_string` are allocated with the engine's Z_Malloc /
//    Z_Strdup and released with Z_Free, not with a Rust allocator, so the two
//    implementations stay interchangeable if both ever run in one process.
//
// 3. Callbacks re-enter.  Cvar_SetQuick calls `var->callback(var)` as its last
//    act, and SV_Callback_Serverinfo (sv_main_hw.rs, HexenWorld's) reads other
//    cvars from inside that call.  Nothing here holds Rust-owned state across
//    the callback: the list is walked with raw pointers into caller-owned
//    nodes, and cvar_vars is re-read rather than captured.  Cvar_ResetAll_f
//    and Cvar_ResetCfg_f therefore read `next` after the callback returns,
//    exactly as the C's for-loop does.
//
// The C's statement order is part of the contract and is kept literally:
// Cvar_SetQuick's no-change return sits above the CVAR_CHANGED flag and above
// the callback (a redundant set must do nothing at all), and Cvar_Reset's
// "registered before defaults were captured" return sits above the set.
//
// cvar_t is described here rather than in a module of its own because
// standalone info_str.rs reads `sv_highchars.integer` through Cvar_FindVar and needs the
// struct even in a build that links only that port (the info-str-rs test
// crate); lib.rs compiles
// this module for either feature and the `#[cfg(feature = "cvar")]` below
// keeps the functions out of the info_str-only build, as sizebuf.rs does for
// msg_io.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_float, c_int, c_uint};

// Only the cvar functions cast through c_void; the ABI half above does not, so
// the import is gated or an info_str-only build warns it is unused.
#[cfg(feature = "cvar")]
use core::ffi::c_void;
#[cfg(feature = "cvar")]
use core::sync::atomic::{AtomicBool, Ordering};

//============================================================================
// cvar_t
//============================================================================

/// `void (*)(struct cvar_s *)` from cvar.h.  `None` is the C's NULL.
pub type CvarCallback = Option<unsafe extern "C" fn(*mut CvarC)>;

/// `cvar_t` from engine/h2shared/cvar.h.
///
/// `string` is `const char *` in the C, which writes through it with a cast
/// (`memcpy((char *)var->string, ...)`), so the port spells it mutable.
/// `default_string` is last in the C on purpose -- every cvar in the tree is
/// brace-initialised positionally as `{ name, string, flags }` -- and the
/// assertions below pin the offsets so an added field cannot land before it.
#[repr(C)]
pub struct CvarC {
    pub name: *const c_char,
    pub string: *mut c_char,
    pub flags: c_uint,
    pub value: c_float,
    pub integer: c_int,
    pub callback: CvarCallback,
    pub next: *mut CvarC,
    pub default_string: *mut c_char,
}

impl CvarC {
    /// Initial state before registration takes ownership of the string.
    pub const fn new(
        name: &'static core::ffi::CStr,
        string: &'static core::ffi::CStr,
        flags: c_uint,
    ) -> Self {
        Self {
            name: name.as_ptr(),
            string: string.as_ptr() as *mut c_char,
            flags,
            value: 0.0,
            integer: 0,
            callback: None,
            next: core::ptr::null_mut(),
            default_string: core::ptr::null_mut(),
        }
    }
}

use crate::shared_consts::{PTR_ALIGN, PTR_SIZE};

use crate::align_up;

// Derived from the pointer width rather than written down, because the same
// archive is built for wasm32 where a pointer is four bytes; the ABI gate runs
// this check under node for exactly that reason.
const _: () = {
    assert!(core::mem::offset_of!(CvarC, name) == 0);
    assert!(core::mem::offset_of!(CvarC, string) == PTR_SIZE);
    assert!(core::mem::offset_of!(CvarC, flags) == 2 * PTR_SIZE);
    assert!(core::mem::offset_of!(CvarC, value) == 2 * PTR_SIZE + 4);
    assert!(core::mem::offset_of!(CvarC, integer) == 2 * PTR_SIZE + 8);
    assert!(core::mem::offset_of!(CvarC, callback) == align_up(2 * PTR_SIZE + 12, PTR_ALIGN));
    assert!(core::mem::offset_of!(CvarC, next)
        == align_up(2 * PTR_SIZE + 12, PTR_ALIGN) + PTR_SIZE);
    assert!(core::mem::offset_of!(CvarC, default_string)
        == align_up(2 * PTR_SIZE + 12, PTR_ALIGN) + 2 * PTR_SIZE);
    assert!(core::mem::size_of::<CvarC>()
        == align_up(align_up(2 * PTR_SIZE + 12, PTR_ALIGN) + 3 * PTR_SIZE, PTR_ALIGN));
};

// The layout accessors let the fixture replay and engine/rust/tests/
// abi_layout.c check these against the real cvar_t without restating Rust's
// offsets in C.  They are compiled for the info_str build too, which is a
// reader of cvar_t rather than a port of cvar.c.
#[no_mangle]
pub extern "C" fn CvarC_sizeof() -> usize {
    core::mem::size_of::<CvarC>()
}

#[no_mangle]
pub extern "C" fn CvarC_alignof() -> usize {
    core::mem::align_of::<CvarC>()
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_name() -> usize {
    core::mem::offset_of!(CvarC, name)
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_string() -> usize {
    core::mem::offset_of!(CvarC, string)
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_flags() -> usize {
    core::mem::offset_of!(CvarC, flags)
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_value() -> usize {
    core::mem::offset_of!(CvarC, value)
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_integer() -> usize {
    core::mem::offset_of!(CvarC, integer)
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_callback() -> usize {
    core::mem::offset_of!(CvarC, callback)
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_next() -> usize {
    core::mem::offset_of!(CvarC, next)
}

#[no_mangle]
pub extern "C" fn CvarC_offsetof_default_string() -> usize {
    core::mem::offset_of!(CvarC, default_string)
}

// Standalone consumers use their host's registry with the same cvar_t ABI.
#[cfg(not(feature = "cvar"))]
extern "C" {
    pub fn Cvar_FindVar(var_name: *const c_char) -> *mut CvarC;
    pub fn Cvar_FindVarAfter(prev_name: *const c_char, with_flags: c_uint) -> *mut CvarC;
    pub fn Cvar_RegisterVariable(variable: *mut CvarC);
    pub fn Cvar_SetQuick(var: *mut CvarC, value: *const c_char);
    pub fn Cvar_SetValueQuick(var: *mut CvarC, value: c_float);
    pub fn Cvar_SetCallback(var: *mut CvarC, func: CvarCallback);
}

// H2 registers hostname with the network drivers, HW during server init.
// Only HW publishes it in serverinfo. H2 alone saves developer to config.
#[allow(dead_code)]
pub(crate) mod host {
    use super::CvarC;
    const HW: bool = cfg!(feature = "sv_main_hw");

    #[cfg(any(feature = "sys_win", feature = "sys_unix"))]
    pub(crate) use crate::sys_start::sys_nostdout;
    #[cfg(not(any(feature = "sys_win", feature = "sys_unix")))]
    extern "C" {
        pub(crate) static mut sys_nostdout: CvarC;
    }

    #[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
    pub(crate) use crate::host_rules::map_checks;
    #[cfg(not(all(feature = "engine_storage", feature = "sv_main_init")))]
    extern "C" {
        pub(crate) static mut map_checks: CvarC;
    }

    #[cfg(any(feature = "net_dispatch_h2", all(feature = "engine_storage", feature = "sv_main_hw")))]
    #[no_mangle]
    pub static mut hostname: CvarC = CvarC::new(
        c"hostname", if HW { c"unnamed" } else { c"UNNAMED" },
        if HW { crate::shared_consts::CVAR_SERVERINFO } else { 0 },
    );
    #[cfg(all(feature = "engine_storage", any(feature = "sv_main_init", feature = "sv_main_hw")))]
    #[no_mangle]
    pub static mut developer: CvarC = CvarC::new(
        c"developer", c"0", if HW { 0 } else { crate::shared_consts::CVAR_ARCHIVE },
    );

    // Detached hosts supply any nodes they register themselves.
    extern "C" {
        #[cfg(not(any(feature = "net_dispatch_h2", all(feature = "engine_storage", feature = "sv_main_hw"))))]
        pub static mut hostname: CvarC;
        #[cfg(not(all(feature = "engine_storage", any(feature = "sv_main_init", feature = "sv_main_hw"))))]
        pub static mut developer: CvarC;
    }
}

// One registry node per game rule. HW advertises its mode settings and
// starts in deathmatch; H2 selects its mode when allocating client slots.
#[cfg(all(feature = "engine_storage", any(feature = "sv_main_init", feature = "sv_main_hw")))]
pub(crate) mod game {
    use super::CvarC;
    use crate::shared_consts::{CVAR_ADVERTISED as ADVERTISED, CVAR_ARCHIVE, CVAR_SERVERINFO};

    const HW: bool = cfg!(feature = "sv_main_hw");
    const MODE_FLAGS: u32 = if HW { CVAR_SERVERINFO } else { 0 };

    #[no_mangle]
    pub static mut fraglimit: CvarC = CvarC::new(c"fraglimit", c"0", ADVERTISED);
    #[no_mangle]
    pub static mut timelimit: CvarC = CvarC::new(c"timelimit", c"0", ADVERTISED);
    #[no_mangle]
    pub static mut teamplay: CvarC = CvarC::new(c"teamplay", c"0", ADVERTISED);
    #[no_mangle]
    pub static mut samelevel: CvarC = CvarC::new(c"samelevel", c"0", if HW { ADVERTISED } else { 0 });
    #[no_mangle]
    pub static mut noexit: CvarC = CvarC::new(c"noexit", c"0", ADVERTISED);
    #[no_mangle]
    pub static mut skill: CvarC = CvarC::new(c"skill", c"1", 0);
    #[no_mangle]
    pub static mut coop: CvarC = CvarC::new(c"coop", c"0", MODE_FLAGS);
    #[no_mangle]
    pub static mut deathmatch: CvarC = CvarC::new(c"deathmatch", if HW { c"1" } else { c"0" }, MODE_FLAGS);
    #[no_mangle]
    pub static mut randomclass: CvarC = CvarC::new(c"randomclass", c"0", MODE_FLAGS);
    #[no_mangle]
    pub static mut sv_aim: CvarC = CvarC::new(c"sv_aim", c"0.93", 0);
    #[no_mangle]
    pub static mut sv_ce_scale: CvarC = CvarC::new(c"sv_ce_scale", if HW { c"1" } else { c"0" }, CVAR_ARCHIVE);
    #[no_mangle]
    pub static mut sv_ce_max_size: CvarC = CvarC::new(c"sv_ce_max_size", c"0", CVAR_ARCHIVE);
    #[no_mangle]
    pub static mut max_temp_edicts: CvarC = CvarC::new(c"max_temp_edicts", c"30", CVAR_ARCHIVE);

    // HW keeps the legacy roll distribution and silent extension queries
    // unless the operator opts in. Only the random policy goes in the config.
    #[no_mangle]
    pub static mut sv_gameplayfix_random: CvarC =
        CvarC::new(c"sv_gameplayfix_random", if HW { c"0" } else { c"1" }, CVAR_ARCHIVE);
    #[no_mangle]
    pub static mut pr_checkextension: CvarC =
        CvarC::new(c"pr_checkextension", if HW { c"0" } else { c"1" }, 0);
}

// Standalone replays register the host's independent per-case objects.
#[cfg(not(all(feature = "engine_storage", any(feature = "sv_main_init", feature = "sv_main_hw"))))]
#[allow(dead_code)]
pub(crate) mod game {
    use super::CvarC;

    extern "C" {
        pub static mut fraglimit: CvarC;
        pub static mut timelimit: CvarC;
        pub static mut teamplay: CvarC;
        pub static mut samelevel: CvarC;
        pub static mut noexit: CvarC;
        pub static mut skill: CvarC;
        pub static mut coop: CvarC;
        pub static mut deathmatch: CvarC;
        pub static mut randomclass: CvarC;
        pub static mut sv_aim: CvarC;
        pub static mut sv_ce_scale: CvarC;
        pub static mut sv_ce_max_size: CvarC;
        pub static mut max_temp_edicts: CvarC;
        pub static mut sv_gameplayfix_random: CvarC;
        pub static mut pr_checkextension: CvarC;
    }
}

// Keep the C symbols distinct from the case-sensitive serverinfo keys.
#[cfg(all(feature = "engine_storage", feature = "sv_main_hw"))]
pub(crate) mod hw_game {
    use super::CvarC;
    use crate::shared_consts::CVAR_SERVERINFO;

    #[no_mangle]
    pub static mut sv_highchars: CvarC = CvarC::new(c"sv_highchars", c"1", 0);
    #[no_mangle]
    pub static mut maxclients: CvarC = CvarC::new(c"maxclients", c"8", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut maxspectators: CvarC = CvarC::new(c"maxspectators", c"8", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut damageScale: CvarC = CvarC::new(c"damagescale", c"1.0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut shyRespawn: CvarC = CvarC::new(c"shyRespawn", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut spartanPrint: CvarC = CvarC::new(c"spartanPrint", c"1.0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut meleeDamScale: CvarC = CvarC::new(c"meleeDamScale", c"0.66666", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut manaScale: CvarC = CvarC::new(c"manascale", c"1.0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut tomeMode: CvarC = CvarC::new(c"tomemode", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut tomeRespawn: CvarC = CvarC::new(c"tomerespawn", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut w2Respawn: CvarC = CvarC::new(c"w2respawn", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut altRespawn: CvarC = CvarC::new(c"altrespawn", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut fixedLevel: CvarC = CvarC::new(c"fixedlevel", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut autoItems: CvarC = CvarC::new(c"autoitems", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut dmMode: CvarC = CvarC::new(c"dmmode", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut easyFourth: CvarC = CvarC::new(c"easyfourth", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut patternRunner: CvarC = CvarC::new(c"patternrunner", c"0", CVAR_SERVERINFO);
    #[no_mangle]
    pub static mut spawn: CvarC = CvarC::new(c"spawn", c"0", CVAR_SERVERINFO);
}

#[cfg(all(any(feature = "sv_main_hw", feature = "sv_spawn_hw", feature = "sv_send_hw",
              feature = "sv_ents_hw", feature = "sv_ucmd_hw", feature = "sv_ccmds_hw"),
          not(all(feature = "engine_storage", feature = "sv_main_hw"))))]
#[allow(dead_code)]
pub(crate) mod hw_game {
    use super::CvarC;

    extern "C" {
        #[cfg(feature = "sv_main_hw")]
        pub static mut sv_highchars: CvarC;
        pub static mut maxclients: CvarC;
        #[cfg(feature = "sv_main_hw")]
        pub static mut maxspectators: CvarC;
        pub static mut damageScale: CvarC;
        pub static mut shyRespawn: CvarC;
        pub static mut spartanPrint: CvarC;
        pub static mut meleeDamScale: CvarC;
        pub static mut manaScale: CvarC;
        pub static mut tomeMode: CvarC;
        pub static mut tomeRespawn: CvarC;
        pub static mut w2Respawn: CvarC;
        pub static mut altRespawn: CvarC;
        pub static mut fixedLevel: CvarC;
        pub static mut autoItems: CvarC;
        pub static mut dmMode: CvarC;
        pub static mut easyFourth: CvarC;
        pub static mut patternRunner: CvarC;
        pub static mut spawn: CvarC;
    }
}

// HW registers these switches at startup and reads them on each download.
#[cfg(all(feature = "engine_storage", feature = "sv_main_hw"))]
pub(crate) mod download {
    use super::CvarC;

    #[no_mangle]
    pub static mut allow_download: CvarC = CvarC::new(c"allow_download", c"1", 0);
    #[no_mangle]
    pub static mut allow_download_skins: CvarC = CvarC::new(c"allow_download_skins", c"1", 0);
    #[no_mangle]
    pub static mut allow_download_models: CvarC = CvarC::new(c"allow_download_models", c"1", 0);
    #[no_mangle]
    pub static mut allow_download_sounds: CvarC = CvarC::new(c"allow_download_sounds", c"1", 0);
    #[no_mangle]
    pub static mut allow_download_maps: CvarC = CvarC::new(c"allow_download_maps", c"1", 0);
}

// Detached init and command replays supply their own policy nodes.
#[cfg(all(
    any(feature = "sv_main_hw", feature = "sv_ucmd_hw"),
    not(all(feature = "engine_storage", feature = "sv_main_hw")),
))]
pub(crate) mod download {
    use super::CvarC;

    extern "C" {
        pub static mut allow_download: CvarC;
        pub static mut allow_download_skins: CvarC;
        pub static mut allow_download_models: CvarC;
        pub static mut allow_download_sounds: CvarC;
        pub static mut allow_download_maps: CvarC;
    }
}

// HW registers both nodes at startup; sound and player visibility read them live.
#[cfg(all(feature = "engine_storage", feature = "sv_main_hw"))]
pub(crate) mod visibility {
    use super::CvarC;

    #[no_mangle]
    pub static mut sv_phs: CvarC = CvarC::new(c"sv_phs", c"1", 0);
    #[no_mangle]
    pub static mut sv_namedistance: CvarC = CvarC::new(c"sv_namedistance", c"600", 0);
}

// Detached replays supply the nodes exercised by their server slice.
#[cfg(all(
    any(feature = "sv_main_hw", feature = "sv_multicast_hw", feature = "sv_send_hw"),
    not(all(feature = "engine_storage", feature = "sv_main_hw")),
))]
pub(crate) mod visibility {
    use super::CvarC;

    extern "C" {
        #[cfg(any(feature = "sv_main_hw", feature = "sv_multicast_hw"))]
        pub static mut sv_phs: CvarC;
        #[cfg(any(feature = "sv_main_hw", feature = "sv_send_hw"))]
        pub static mut sv_namedistance: CvarC;
    }
}

// The client archives the Game Options roll slider. Both dedicated
// servers register the same defaults without writing them to config.
#[cfg(any(feature = "sv_user_hw", feature = "sv_ucmd_hw", feature = "h2ded_target",
          all(feature = "engine_storage", feature = "sv_main_init")))]
pub(crate) mod roll {
    use super::CvarC;
    use crate::shared_consts::CVAR_ARCHIVE;

    const CLIENT: bool = !cfg!(any(feature = "h2ded_target", feature = "sv_user_hw", feature = "sv_ucmd_hw"));

    #[no_mangle]
    pub static mut cl_rollspeed: CvarC = CvarC::new(c"cl_rollspeed", c"200", 0);
    #[no_mangle]
    pub static mut cl_rollangle: CvarC =
        CvarC::new(c"cl_rollangle", c"2.0", if CLIENT { CVAR_ARCHIVE } else { 0 });
}

// HW reads these bounds on every physics frame, not just at map spawn.
#[cfg(any(feature = "sv_main_hw", all(feature = "sv_phys_move", feature = "world_trace_hw")))]
pub(crate) mod tick {
    use super::CvarC;

    #[cfg(feature = "engine_storage")]
    #[no_mangle]
    pub static mut sv_mintic: CvarC = CvarC::new(c"sv_mintic", c"0.03", 0);
    #[cfg(feature = "engine_storage")]
    #[no_mangle]
    pub static mut sv_maxtic: CvarC = CvarC::new(c"sv_maxtic", c"0.1", 0);

    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        pub static mut sv_mintic: CvarC;
        pub static mut sv_maxtic: CvarC;
    }
}

// Physics reads the velocity cap live on both servers. H2 also reads live
// gravity; HW snapshots gravity at map spawn. Detached hosts supply the nodes.
#[cfg(any(feature = "sv_phys", feature = "sv_main_init", feature = "sv_main_hw",
          feature = "sv_user_h2", feature = "sv_user_hw", feature = "sv_ucmd_hw"))]
pub(crate) mod movement {
    #[cfg(all(feature = "engine_storage", any(feature = "sv_main_init", feature = "sv_main_hw")))]
    #[no_mangle]
    pub static mut sv_debugmovestep: super::CvarC = super::CvarC::new(c"sv_debugmovestep", c"0", 0);
    #[cfg(all(not(feature = "engine_storage"), any(feature = "sv_main_init", feature = "sv_main_hw")))]
    extern "C" {
        pub(crate) static mut sv_debugmovestep: super::CvarC;
    }

    #[cfg(all(feature = "engine_storage", feature = "sv_phys", not(feature = "world_trace_hw")))]
    pub(crate) use crate::sv_phys::settings::h2;
    #[cfg(not(all(feature = "engine_storage", feature = "sv_phys", not(feature = "world_trace_hw"))))]
    pub(crate) mod h2 {
        extern "C" {
            #[cfg(any(feature = "sv_main_init", all(feature = "sv_phys_walk", not(feature = "world_trace_hw"))))]
            pub(crate) static mut sv_nostep: crate::cvar::CvarC;
            #[cfg(any(feature = "sv_main_init", all(feature = "sv_phys_push", not(feature = "world_trace_hw"))))]
            pub(crate) static mut sv_gameplayfix_elevators: crate::cvar::CvarC;
            #[cfg(any(feature = "sv_main_init", all(feature = "sv_phys_move", not(feature = "world_trace_hw"))))]
            pub(crate) static mut sv_freezenonclients: crate::cvar::CvarC;
        }
    }

    #[cfg(all(feature = "engine_storage", feature = "sv_phys"))]
    pub(crate) use crate::sv_phys::settings::{sv_friction, sv_gravity, sv_maxvelocity, sv_stopspeed};
    #[cfg(not(all(feature = "engine_storage", feature = "sv_phys")))]
    extern "C" {
        #[cfg(any(feature = "sv_phys", feature = "sv_main_init", feature = "sv_main_hw"))]
        pub(crate) static mut sv_maxvelocity: super::CvarC;
        #[cfg(any(feature = "sv_main_init", feature = "sv_main_hw", feature = "sv_user_hw",
                  all(feature = "sv_phys", not(feature = "world_trace_hw"))))]
        pub(crate) static mut sv_gravity: super::CvarC;
    }

    #[cfg(any(feature = "sv_main_init", feature = "sv_main_hw", feature = "sv_user_h2", feature = "sv_user_hw"))]
    #[cfg(not(all(feature = "engine_storage", feature = "sv_phys")))]
    extern "C" {
        pub(crate) static mut sv_friction: super::CvarC;
        pub(crate) static mut sv_stopspeed: super::CvarC;
    }

    // H2 owns its speed and acceleration in sv_user_h2, HW in physics.
    #[cfg(all(feature = "sv_user_h2", any(feature = "sv_main_init", feature = "sv_main_hw",
                                         feature = "sv_user_hw", feature = "sv_ucmd_hw")))]
    pub(crate) use crate::sv_user_h2::{sv_accelerate, sv_maxspeed};
    #[cfg(all(feature = "engine_storage", feature = "sv_phys", feature = "world_trace_hw"))]
    pub(crate) use crate::sv_phys::settings::hw::{
        sv_accelerate, sv_airaccelerate, sv_maxspeed, sv_spectatormaxspeed,
        sv_wateraccelerate, sv_waterfriction,
    };
    #[cfg(not(any(
        feature = "sv_user_h2",
        all(feature = "engine_storage", feature = "sv_phys", feature = "world_trace_hw"),
    )))]
    extern "C" {
        #[cfg(any(feature = "sv_main_init", feature = "sv_main_hw", feature = "sv_user_hw"))]
        pub(crate) static mut sv_accelerate: super::CvarC;
        #[cfg(any(feature = "sv_main_init", feature = "sv_main_hw", feature = "sv_user_hw", feature = "sv_ucmd_hw"))]
        pub(crate) static mut sv_maxspeed: super::CvarC;
    }

    #[cfg(all(
        any(feature = "sv_main_hw", feature = "sv_user_hw"),
        not(all(feature = "engine_storage", feature = "sv_phys", feature = "world_trace_hw")),
    ))]
    extern "C" {
        pub(crate) static mut sv_airaccelerate: super::CvarC;
        pub(crate) static mut sv_spectatormaxspeed: super::CvarC;
        pub(crate) static mut sv_wateraccelerate: super::CvarC;
        pub(crate) static mut sv_waterfriction: super::CvarC;
    }
}

//============================================================================
// the port proper
//============================================================================

//============================================================================
// the C ABI the port calls into
//============================================================================

/// `_PRINT_NORMAL` from engine/h2shared/printsys.h -- the first argument the
/// C's `Con_Printf(fmt, ...)` macro passes to CON_Printf.
#[cfg(feature = "cvar")]
use crate::print_flags::PRINT_NORMAL;

#[cfg(feature = "cvar")]
use crate::libc_ffi::{atof, memcpy, q_snprintf, q_strcasecmp, strcmp, strlen};
/// `Z_MAINZONE` from engine/h2shared/zone.h, the zone the C stores cvar
/// strings in.
#[cfg(feature = "cvar")]
use crate::shared_consts::Z_MAINZONE;

/// cvar.h flag bits.  `CVAR_NONE` is not spelled out because it is 0 and is
/// never used as an argument here.
#[cfg(any(feature = "render_frame", feature = "cvar", feature = "engine_storage", feature = "cl_input", all(
    any(feature = "sys_unix", feature = "sys_win"),
    not(any(feature = "sys_unix_server", feature = "h2ded_target", feature = "hwsv_target"))
)))]
pub(crate) use crate::shared_consts::CVAR_ARCHIVE;
#[cfg(any(feature = "cvar", feature = "render_frame", feature = "engine_storage", feature = "sv_main_hw"))]
pub(crate) const CVAR_CHANGED: c_uint = 1 << 4;
#[cfg(any(feature = "cvar", feature = "engine_storage"))]
pub(crate) const CVAR_ROM: c_uint = 1 << 6;
#[cfg(feature = "cvar")]
const CVAR_LOCKED: c_uint = 1 << 8;
#[cfg(feature = "cvar")]
const CVAR_REGISTERED: c_uint = 1 << 10;
#[cfg(feature = "cvar")]
const CVAR_CALLBACK: c_uint = 1 << 16;

/// `MAX_CVAR_ALIASES` from cvar.c.
#[cfg(feature = "cvar")]
const MAX_CVAR_ALIASES: c_int = 64;

/// `sizeof(value)` for the two `char value[512]` locals in the C.
#[cfg(feature = "cvar")]
const VALUE_BUF: usize = 512;

/// `sizeof(val)` for the `char val[32]` locals in Cvar_SetValue and
/// Cvar_SetValueQuick.
#[cfg(feature = "cvar")]
const VAL_BUF: usize = 32;

// Keep value and command policy independent of the registry, allocator and
// libc. In particular, cycle asks for one comparison at a time, not borrowed
// command arguments that could become stale during the eventual setter.
#[cfg(feature = "cvar")]
#[forbid(unsafe_code)]
mod rules {
    use super::{c_char, c_float, c_int, c_uint, CVAR_LOCKED, CVAR_REGISTERED, CVAR_ROM, VAL_BUF};

    pub(super) fn selected(flags: c_uint, with_flags: c_uint) -> bool {
        with_flags == 0 || flags & with_flags != 0
    }

    pub(super) fn writable(flags: c_uint) -> bool {
        flags & (CVAR_ROM | CVAR_LOCKED | CVAR_REGISTERED) == CVAR_REGISTERED
    }

    pub(super) fn trim_fraction(buf: &mut [c_char; VAL_BUF]) {
        let mut end = buf.iter().position(|&ch| ch == 0).unwrap_or(VAL_BUF);
        while end > 1 && buf[end - 1] == b'0' as c_char && buf[end - 2] != b'.' as c_char {
            end -= 1;
            buf[end] = 0;
        }
    }

    pub(super) fn has_value(a: Option<f64>, b: Option<f64>, text_equal: impl FnOnce() -> bool) -> bool {
        match (a, b) {
            (Some(a), Some(b)) => a == b,
            _ => text_equal(),
        }
    }

    // Values occupy argv[2..argc]. The first match in traversal order wins,
    // even for duplicate spellings. A miss wraps just like the last match.
    pub(super) fn cycle(argc: c_int, forward: bool, matches: impl Fn(c_int) -> bool) -> c_int {
        let (first, step) = if forward { (2, 1) } else { (argc - 1, -1) };
        let mut i = first;
        while (2..argc).contains(&i) {
            if matches(i) {
                let next = i + step;
                return if (2..argc).contains(&next) { next } else { first };
            }
            i += step;
        }
        first
    }

    pub(super) fn increment(value: c_float, amount: Option<f64>) -> c_float {
        match amount {
            // The C adds atof's double before narrowing on the call.
            Some(amount) => (value as f64 + amount) as c_float,
            None => value + 1.0,
        }
    }

    pub(super) fn toggle(value: c_float) -> &'static core::ffi::CStr {
        if value != 0.0 { c"0" } else { c"1" }
    }
}

#[cfg(feature = "cvar")]
#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv, Cmd_Exists};
#[cfg(feature = "cvar")]
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_Exists(cmd_name: *const c_char) -> c_int;
}
#[cfg(all(feature = "cvar", not(feature = "cmd")))]
use crate::libc_ffi::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv};
#[cfg(feature = "cvar")]
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(feature = "cvar")]
#[cfg(not(feature = "strlcpy"))]
use crate::libc_ffi::q_strlcpy;
#[cfg(feature = "cvar")]
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
use crate::zone::{Z_Free, Z_Malloc, Z_Strdup};
#[cfg(feature = "cvar")]
#[cfg(not(any(feature = "zone", feature = "cmd", feature = "quakefs")))]
extern "C" {
    fn Z_Free(ptr: *mut c_void);
    fn Z_Malloc(size: c_int, zone_id: c_int) -> *mut c_void;
    fn Z_Strdup(s: *const c_char) -> *mut c_char;
}

#[cfg(feature = "cvar")]
extern "C" {
    /// The real function behind the `Con_Printf(fmt, ...)` macro.  Variadic,
    /// and Rust performs no C default argument promotions: `%f` arguments are
    /// passed as f64 and small integers already widened to c_int, which is
    /// what the C compiler does at each of these call sites.


    fn strtod(s: *const c_char, endptr: *mut *mut c_char) -> f64;

}
#[cfg(feature = "cvar")]
use crate::libc_ffi::{CON_Printf, fprintf};
//============================================================================
// the ported state
//============================================================================

/// `static cvar_t *cvar_vars` -- the list head.  C never names it (it is
/// static in cvar.c), so the port owns it outright; every node in the list is
/// a caller's.
#[cfg(feature = "cvar")]
static mut CVAR_VARS: *mut CvarC = core::ptr::null_mut();

// This flag reports staleness only; it does not synchronize registry access.
#[cfg(feature = "cvar")]
static CVAR_CONFIG_DIRTY: AtomicBool = AtomicBool::new(false);

/// `cvaralias_t` from cvar.c: a second spelling of a registered cvar, plus the
/// target's own callback so installing ours chains instead of replacing it.
#[cfg(feature = "cvar")]
#[derive(Clone, Copy)]
struct CvarAliasC {
    alias: *mut CvarC,
    target: *mut CvarC,
    target_callback: CvarCallback,
}

#[cfg(feature = "cvar")]
const EMPTY_ALIAS: CvarAliasC = CvarAliasC {
    alias: core::ptr::null_mut(),
    target: core::ptr::null_mut(),
    target_callback: None,
};

#[cfg(feature = "cvar")]
static mut CVAR_ALIASES: [CvarAliasC; MAX_CVAR_ALIASES as usize] = [EMPTY_ALIAS; MAX_CVAR_ALIASES as usize];
#[cfg(feature = "cvar")]
static mut NUM_CVAR_ALIASES: c_int = 0;

//============================================================================
// lookup
//============================================================================

/// `Cvar_FindVar`
///
/// # Safety
/// Run on the registry thread with a readable NUL-terminated `var_name`.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_FindVar(var_name: *const c_char) -> *mut CvarC {
    // SAFETY: only the registry thread accesses the list head.
    let mut var = unsafe { CVAR_VARS };

    while !var.is_null() {
        // SAFETY: linked nodes and their names live for the registry's lifetime.
        if unsafe { strcmp(var_name, (*var).name) } == 0 {
            return var;
        }
        // SAFETY: the non-null cursor is still linked.
        var = unsafe { (*var).next };
    }

    core::ptr::null_mut()
}

/// `Cvar_FindVarAfter`
///
/// # Safety
/// As for `Cvar_FindVar`; `prev_name` may be the empty C string.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_FindVarAfter(
    prev_name: *const c_char,
    with_flags: c_uint,
) -> *mut CvarC {
    let mut var;

    // SAFETY: even the empty C string has a readable first byte.
    if unsafe { *prev_name } != 0 {
        // SAFETY: same name and registry contract.
        let prev = unsafe { Cvar_FindVar(prev_name) };
        if prev.is_null() {
            return core::ptr::null_mut();
        }
        // SAFETY: lookup returned a live linked node.
        var = unsafe { (*prev).next };
    } else {
        // SAFETY: the registry thread owns the head.
        var = unsafe { CVAR_VARS };
    }

    while !var.is_null() {
        // SAFETY: the cursor is a live registered node.
        let flags = unsafe { (*var).flags };
        if rules::selected(flags, with_flags) {
            break;
        }
        // SAFETY: no callback can change the node during filtering.
        var = unsafe { (*var).next };
    }

    var
}

//============================================================================
// locking
//============================================================================

/// `Cvar_LockVar`
///
/// # Safety
/// The caller must meet `Cvar_FindVar`'s name and registry requirements.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_LockVar(var_name: *const c_char) {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(var_name) };
    if !var.is_null() {
        // SAFETY: a successful lookup yields a writable registry node.
        unsafe { (*var).flags |= CVAR_LOCKED };
    }
}

/// `Cvar_UnlockVar`
///
/// # Safety
/// The caller must meet `Cvar_FindVar`'s name and registry requirements.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_UnlockVar(var_name: *const c_char) {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(var_name) };
    if !var.is_null() {
        // SAFETY: a successful lookup yields a writable registry node.
        unsafe { (*var).flags &= !CVAR_LOCKED };
    }
}

/// `Cvar_UnlockAll`
///
/// # Safety
/// Run on the registry thread with all linked nodes live and writable.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_UnlockAll() {
    // SAFETY: the registry thread owns the head.
    let mut var = unsafe { CVAR_VARS };

    while !var.is_null() {
        // SAFETY: the non-null cursor is a live, writable list node.
        unsafe {
            (*var).flags &= !CVAR_LOCKED;
            var = (*var).next;
        }
    }
}

//============================================================================
// reads
//============================================================================

/// `Cvar_VariableValue` -- the C returns `atof(...)`, a double, from a
/// function declared `float`, so the narrowing happens on return.
///
/// # Safety
/// Meet `Cvar_FindVar`'s requirements; a matching node must have a C string.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_VariableValue(var_name: *const c_char) -> c_float {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(var_name) };
    if var.is_null() {
        return 0.0;
    }
    // SAFETY: the registered value is a live C string.
    unsafe { atof((*var).string) as c_float }
}

/// `Cvar_VariableString` -- returns the node's own storage, not a copy.
///
/// # Safety
/// Meet `Cvar_FindVar`'s requirements. Do not use the returned storage
/// across a set or callback that can replace it.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_VariableString(var_name: *const c_char) -> *const c_char {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(var_name) };
    if var.is_null() {
        return c"".as_ptr();
    }
    // SAFETY: the successful lookup yields a live node.
    unsafe { (*var).string }
}

/// `Cvar_MarkConfigDirty`
#[cfg(feature = "cvar")]
#[no_mangle]
pub extern "C" fn Cvar_MarkConfigDirty() {
    CVAR_CONFIG_DIRTY.store(true, Ordering::Relaxed);
}

/// `Cvar_ConfigDirty`
#[cfg(feature = "cvar")]
#[no_mangle]
pub extern "C" fn Cvar_ConfigDirty() -> c_int {
    CVAR_CONFIG_DIRTY.load(Ordering::Relaxed) as c_int
}

/// `Cvar_ConfigWritten`
#[cfg(feature = "cvar")]
#[no_mangle]
pub extern "C" fn Cvar_ConfigWritten() {
    CVAR_CONFIG_DIRTY.store(false, Ordering::Relaxed);
}

//============================================================================
// setting
//============================================================================

/// `Cvar_SetQuick`, the function every other setter funnels through.
///
/// # Safety
/// Run on the registry thread with a writable `var` and a C string `value`
/// fitting a zone allocation (including NUL) in `c_int`. Unless identical,
/// `value` must not overlap the old string. Registered nodes must retain
/// their zone storage and callable callbacks, including through nested sets.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_SetQuick(var: *mut CvarC, value: *const c_char) {
    // SAFETY: even an unregistered caller-owned node has initialized flags.
    let flags = unsafe { (*var).flags };
    if !rules::writable(flags) {
        return;
    }

    // SAFETY: registered nodes have a zone string or the initial null slot.
    let old = unsafe { (*var).string };
    if old.is_null() {
        // SAFETY: registration supplies a readable initializer and writable slot.
        unsafe { (*var).string = Z_Strdup(value) };
    } else {
        // A redundant set must do nothing, including on the return hop of
        // an alias mirror. Otherwise the two callbacks would recurse.
        // SAFETY: both inputs remain valid C strings until the change below.
        if unsafe { strcmp(old, value) } == 0 {
            return;
        }
        // SAFETY: the registry thread owns writes to the live node.
        unsafe { (*var).flags |= CVAR_CHANGED };
        // Publish staleness before the callback can set more variables.
        if flags & CVAR_ARCHIVE != 0 {
            Cvar_MarkConfigDirty();
        }
        // SAFETY: both strings are still live and terminated.
        let (len, old_len) = unsafe { (strlen(value), strlen(old)) };
        if len != old_len {
            // SAFETY: old is the node's zone allocation and the distinct
            // source remains valid. Z_Malloc returns storage or aborts.
            unsafe {
                Z_Free(old.cast::<c_void>());
                (*var).string = Z_Malloc((len + 1) as c_int, Z_MAINZONE).cast::<c_char>();
            }
        }
        // SAFETY: either destination has len + 1 bytes; source is disjoint.
        unsafe { memcpy((*var).string.cast(), value.cast(), len + 1) };
    }
    // SAFETY: either path installed a terminated value. Publish both caches
    // and copy out the callback before it can replace this very string.
    let notify = unsafe {
        (*var).value = atof((*var).string) as c_float;
        (*var).integer = (*var).value as c_int;
        (*var).callback
    };
    if let Some(callback) = notify {
        // SAFETY: the installed callback accepts this live node; no borrow
        // of its fields or the registry survives into user code.
        unsafe { callback(var) };
    }
}

/// The shared body of Cvar_SetValue and Cvar_SetValueQuick: `%i` when the
/// float is integral, otherwise `%f` with trailing zeroes trimmed.
///
/// Keep one fractional digit when rounding produces an integer ("1.000" becomes "1.0").
#[cfg(feature = "cvar")]
fn format_value(value: c_float, buf: &mut [c_char; VAL_BUF]) {
    if value == (value as c_int) as c_float {
        // SAFETY: buf has VAL_BUF writable bytes and %i takes a C int.
        unsafe { q_snprintf(buf.as_mut_ptr(), VAL_BUF, c"%i".as_ptr(), value as c_int) };
        return;
    }

    // SAFETY: same buffer bound, with the float promoted to double for %f.
    unsafe { q_snprintf(buf.as_mut_ptr(), VAL_BUF, c"%f".as_ptr(), value as f64) };
    rules::trim_fraction(buf);
}

/// `Cvar_SetValueQuick`
///
/// # Safety
/// `var` and the registry must satisfy `Cvar_SetQuick`'s requirements.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_SetValueQuick(var: *mut CvarC, value: c_float) {
    let mut val = [0 as c_char; VAL_BUF];

    format_value(value, &mut val);
    // SAFETY: the bounded formatter terminated this independent stack buffer.
    unsafe { Cvar_SetQuick(var, val.as_ptr()) };
}

/// `Cvar_Set`
///
/// # Safety
/// Supply a valid lookup name and meet `Cvar_SetQuick`'s registry and
/// source-string requirements for the matching node.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_Set(var_name: *const c_char, value: *const c_char) {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(var_name) };

    if var.is_null() {
        // there is an error in C code if this happens
        // SAFETY: the two %s arguments are terminated and live through print.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: variable %s not found\n".as_ptr(),
                c"Cvar_Set".as_ptr(),
                var_name,
            );
        }
        return;
    }

    // SAFETY: the successful lookup supplies a writable registered node.
    unsafe { Cvar_SetQuick(var, value) };
}

/// `Cvar_SetValue`
///
/// # Safety
/// Supply a valid lookup name on the registry thread with callbacks live.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_SetValue(var_name: *const c_char, value: c_float) {
    let mut val = [0 as c_char; VAL_BUF];

    format_value(value, &mut val);
    // SAFETY: the bounded formatter terminated this independent stack buffer.
    unsafe { Cvar_Set(var_name, val.as_ptr()) };
}

/// `Cvar_SetROM`
///
/// # Safety
/// Meet `Cvar_Set`'s requirements, including when writing a ROM variable.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_SetROM(var_name: *const c_char, value: *const c_char) {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(var_name) };
    if !var.is_null() {
        // SAFETY: the linked node survives the nested set. Modify the live
        // flags afterwards, not a snapshot taken before the callback.
        unsafe {
            (*var).flags &= !CVAR_ROM;
            Cvar_SetQuick(var, value);
            (*var).flags |= CVAR_ROM;
        }
    }
}

/// `Cvar_SetValueROM`
///
/// # Safety
/// Meet `Cvar_SetValue`'s requirements, including for ROM variables.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_SetValueROM(var_name: *const c_char, value: c_float) {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(var_name) };
    if !var.is_null() {
        // SAFETY: the linked node remains writable across nested callbacks.
        unsafe {
            (*var).flags &= !CVAR_ROM;
            Cvar_SetValueQuick(var, value);
            (*var).flags |= CVAR_ROM;
        }
    }
}

/// `Cvar_RegisterVariable` -- links the caller's node in and copies its
/// initial value into storage the port owns.
///
/// # Safety
/// On the registry thread, supply a writable node with initialized flags,
/// C name and initial string, and a callable callback if flagged. On success
/// the node and name must remain at stable addresses for the registry lifetime.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_RegisterVariable(variable: *mut CvarC) {
    let mut value = [0 as c_char; VALUE_BUF];

    // SAFETY: the node and name are initialized and remain live for lookup.
    let name = unsafe { (*variable).name };
    // SAFETY: registration runs on the registry thread with a valid name.
    if !unsafe { Cvar_FindVar(name) }.is_null() {
        // SAFETY: the name supplies the single %s argument.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"Can't register variable %s, already defined\n".as_ptr(),
                name,
            );
        }
        return;
    }

    // check for overlap with a command
    // SAFETY: Cmd_Exists reads the same valid C name on the engine thread.
    if unsafe { Cmd_Exists(name) } != 0 {
        // SAFETY: both %s arguments are live C strings.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: %s is a command\n".as_ptr(),
                c"Cvar_RegisterVariable".as_ptr(),
                name,
            );
        }
        return;
    }

    // SAFETY: the caller provides a stable writable node and serializes
    // insertion. Prepend before invoking the initializer callback.
    unsafe {
        (*variable).next = CVAR_VARS;
        CVAR_VARS = variable;
        (*variable).flags |= CVAR_REGISTERED;
    }

    // copy the value off, because future sets will Z_Free it.  This is also
    // what makes Cvar_RegisterAlias's seeding of alias->string from the
    // target's default_string safe: the seeding is a read, and this copies it
    // before Cvar_SetQuick could ever free anything.
    // SAFETY: the caller's string is readable and the local array has
    // VALUE_BUF bytes. Drop the borrowed pointer without freeing it.
    unsafe {
        q_strlcpy(value.as_mut_ptr(), (*variable).string, VALUE_BUF);
        (*variable).string = core::ptr::null_mut();
    }

    // remember it, so resetcfg/resetall have somewhere to go back to.
    // Z_Strdup rather than keeping the caller's pointer: most are string
    // literals and would be fine, but a few cvars are registered from
    // generated names.
    // SAFETY: the bounded copy is terminated and the node is writable.
    let flags = unsafe {
        (*variable).default_string = Z_Strdup(value.as_ptr());
        (*variable).flags
    };

    if flags & CVAR_CALLBACK == 0 {
        // SAFETY: never read an unflagged callback before initializing it.
        unsafe { (*variable).callback = None };
    }

    // set it through the function to be consistent
    // SAFETY: the new node now owns its default, and the independent local
    // value survives initialization. No node borrow crosses the callback.
    unsafe {
        (*variable).flags &= !CVAR_ROM;
        Cvar_SetQuick(variable, value.as_ptr());
    }
    if flags & CVAR_ROM != 0 {
        // SAFETY: registration keeps the node live; preserve callback edits.
        unsafe { (*variable).flags |= CVAR_ROM };
    }
}

/// `Cvar_Reset`
///
/// # Safety
/// Supply a valid lookup name on the registry thread with callbacks live.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_Reset(name: *const c_char) {
    // SAFETY: caller supplies the lookup contract.
    let var = unsafe { Cvar_FindVar(name) };

    if var.is_null() {
        // SAFETY: name supplies the single %s argument.
        unsafe { CON_Printf(PRINT_NORMAL, c"Cvar_Reset: variable %s not found\n".as_ptr(), name) };
        return;
    }
    // SAFETY: the successful lookup supplies a live node.
    let default = unsafe { (*var).default_string };
    if default.is_null() {
        return; // registered before defaults were captured
    }

    // SAFETY: registration allocated the default separately from the value.
    unsafe { Cvar_SetQuick(var, default) };
}

/// Preserve libc's numeric grammar, including its handling of whitespace.
///
/// # Safety
/// `text` must be a readable C string for the duration of parsing.
#[cfg(feature = "cvar")]
unsafe fn parse_number(text: *const c_char) -> Option<f64> {
    let mut end = core::ptr::null_mut();
    // SAFETY: strtod stores a pointer into text, at latest its NUL byte.
    let number = unsafe { strtod(text, &mut end) };
    // SAFETY: the returned end pointer is still readable.
    let complete = end != text.cast_mut() && unsafe { *end } == 0;
    complete.then_some(number)
}

/// `Cvar_HasValue` -- numeric when both sides parse as numbers, textual
/// otherwise, so `cycle r_scale 1 2` still matches a cvar reading "1.000"
/// while the string cvars treat "1.0" and "1" as different.
///
/// # Safety
/// Unless null, `var` must be a live node with a C string and `value` a
/// readable C string. Neither may be mutated during comparison.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_HasValue(var: *const CvarC, value: *const c_char) -> c_int {
    if var.is_null() || value.is_null() {
        return 0;
    }

    // SAFETY: both pointers passed the null check; neither string changes
    // during parsing or the fallback comparison.
    let current = unsafe { (*var).string };
    // SAFETY: both inputs meet parse_number's C string contract.
    let (a, b) = unsafe { (parse_number(current), parse_number(value)) };
    rules::has_value(a, b, || {
        // SAFETY: the same two C strings are still live.
        unsafe { strcmp(current, value) == 0 }
    }) as c_int
}

//============================================================================
// the console commands
//============================================================================

/// `Cvar_Cycle_f` -- registered for both `cycle` and `cycleback`, and it
/// dispatches on argv[0].
///
/// # Safety
/// Dispatch on the registry thread with live command arguments and cvars.
#[cfg(feature = "cvar")]
#[allow(non_snake_case)]
unsafe extern "C" fn Cvar_Cycle_f() {
    // SAFETY: a command dispatch is active.
    let argc = unsafe { Cmd_Argc() };
    if argc < 3 {
        // SAFETY: argv[0] is the live command name for %s.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s <cvar> <value list>: cycle a cvar through a list of values\n".as_ptr(),
                Cmd_Argv(0),
            );
        }
        return;
    }

    // SAFETY: argc includes a terminated variable name.
    let var = unsafe { Cvar_FindVar(Cmd_Argv(1)) };
    if var.is_null() {
        // SAFETY: the name remains a live C string for %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"Cvar \"%s\" not found\n".as_ptr(), Cmd_Argv(1)) };
        return;
    }

    // SAFETY: both command names are terminated.
    let forward = unsafe { q_strcasecmp(Cmd_Argv(0), c"cycle".as_ptr()) == 0 };
    let i = rules::cycle(argc, forward, |i| {
        // SAFETY: cycle visits only present arguments. Comparisons do not
        // dispatch callbacks, so the command and registered value stay live.
        unsafe { Cvar_HasValue(var, Cmd_Argv(i)) != 0 }
    });
    // SAFETY: the selected argument is copied before callbacks can reenter.
    unsafe { Cvar_SetQuick(var, Cmd_Argv(i)) };
}

/// `Cvar_Inc_f`
///
/// # Safety
/// Dispatch on the registry thread with live command arguments and cvars.
#[cfg(feature = "cvar")]
#[allow(non_snake_case)]
unsafe extern "C" fn Cvar_Inc_f() {
    // SAFETY: a command dispatch is active.
    let argc = unsafe { Cmd_Argc() };
    if argc != 2 && argc != 3 {
        // SAFETY: literal format with no substitutions.
        unsafe { CON_Printf(PRINT_NORMAL, c"inc <cvar> [amount] : increment a cvar\n".as_ptr()) };
        return;
    }
    // SAFETY: the name argument is present and lookup does not dispatch.
    let name = unsafe { Cmd_Argv(1) };
    // SAFETY: the live name is a terminated string.
    let value = unsafe { Cvar_VariableValue(name) };
    let amount = if argc == 3 {
        // SAFETY: the optional amount is present and terminated.
        Some(unsafe { atof(Cmd_Argv(2)) })
    } else {
        None
    };
    let sum = rules::increment(value, amount);
    // SAFETY: the name is consumed before any callback.
    unsafe { Cvar_SetValue(name, sum) };
}

/// `Cvar_Toggle_f` -- zero becomes 1, anything else becomes 0.
///
/// # Safety
/// Dispatch on the registry thread with live command arguments and cvars.
#[cfg(feature = "cvar")]
#[allow(non_snake_case)]
unsafe extern "C" fn Cvar_Toggle_f() {
    // SAFETY: a command dispatch is active.
    if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: literal format with no substitutions.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"toggle <cvar> : toggle a cvar between 0 and 1\n".as_ptr());
        }
        return;
    }
    // SAFETY: argv[1] is a live name; lookup cannot replace arguments.
    let name = unsafe { Cmd_Argv(1) };
    // SAFETY: the name is present and terminated.
    let value = unsafe { Cvar_VariableValue(name) };
    let next = rules::toggle(value);
    // SAFETY: the name is consumed before any callback; next is static.
    unsafe { Cvar_Set(name, next.as_ptr()) };
}

/// `Cvar_Reset_f`
///
/// # Safety
/// Dispatch on the registry thread with live command arguments and cvars.
#[cfg(feature = "cvar")]
#[allow(non_snake_case)]
unsafe extern "C" fn Cvar_Reset_f() {
    // SAFETY: a command dispatch is active.
    if unsafe { Cmd_Argc() } == 2 {
        // SAFETY: argv[1] is a live name, consumed before any callback.
        unsafe { Cvar_Reset(Cmd_Argv(1)) };
    } else {
        // SAFETY: literal format with no substitutions.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"reset <cvar> : reset a cvar to its default value\n".as_ptr());
        }
    }
}

/// `Cvar_ResetAll_f`
///
/// # Safety
/// Dispatch on the registry thread with registered nodes and callbacks live.
#[cfg(feature = "cvar")]
#[allow(non_snake_case)]
unsafe extern "C" fn Cvar_ResetAll_f() {
    // SAFETY: the registry thread owns the list head.
    let mut var = unsafe { CVAR_VARS };
    while !var.is_null() {
        // SAFETY: the linked node's name is a stable C string.
        unsafe { Cvar_Reset((*var).name) };
        // SAFETY: callbacks may relink nodes but cannot free them. Follow
        // the current link only after the callback, like the C for-loop.
        var = unsafe { (*var).next };
    }
}

/// `Cvar_ResetCfg_f`
///
/// # Safety
/// Dispatch on the registry thread with registered nodes and callbacks live.
#[cfg(feature = "cvar")]
#[allow(non_snake_case)]
unsafe extern "C" fn Cvar_ResetCfg_f() {
    // SAFETY: the registry thread owns the list head.
    let mut var = unsafe { CVAR_VARS };
    while !var.is_null() {
        // SAFETY: the cursor points at a live registered node.
        if unsafe { (*var).flags } & CVAR_ARCHIVE != 0 {
            // SAFETY: the linked node's name is a stable C string.
            unsafe { Cvar_Reset((*var).name) };
        }
        // SAFETY: the node survives reset; read the potentially changed link.
        var = unsafe { (*var).next };
    }
}

/// `Cvar_Init`
///
/// # Safety
/// Run during engine-thread initialization when Cmd accepts registrations
/// and dispatches handlers with a live command and registry.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_Init() {
    let add = |name: &'static core::ffi::CStr, handler: unsafe extern "C" fn()| {
        // SAFETY: command names and handlers are static; Cmd invokes each
        // handler under the engine's command dispatch contract.
        unsafe { Cmd_AddCommand(name.as_ptr(), Some(handler)) };
    };
    add(c"cycle", Cvar_Cycle_f);
    add(c"cycleback", Cvar_Cycle_f);
    add(c"inc", Cvar_Inc_f);
    add(c"toggle", Cvar_Toggle_f);
    add(c"reset", Cvar_Reset_f);
    add(c"resetall", Cvar_ResetAll_f);
    add(c"resetcfg", Cvar_ResetCfg_f);
}

/// `Cvar_SetCallback`
///
/// # Safety
/// Supply a writable node with initialized flags on the registry thread.
/// `func`, if present, must accept that node throughout its installation.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_SetCallback(var: *mut CvarC, func: CvarCallback) {
    // SAFETY: the caller owns writes to the node and provides the callback.
    unsafe { (*var).callback = func };
    if func.is_some() {
        // SAFETY: the flags remain writable through installation.
        unsafe { (*var).flags |= CVAR_CALLBACK };
    } else {
        // SAFETY: the flags remain writable through removal.
        unsafe { (*var).flags &= !CVAR_CALLBACK };
    }
}

//============================================================================
// second spellings.  uhexen2-a5nn.32
//============================================================================

/// `Cvar_FindAlias`
///
/// # Safety
/// Access the alias table on the registry thread only.
#[cfg(feature = "cvar")]
unsafe fn cvar_find_alias(var: *const CvarC) -> *mut CvarAliasC {
    // SAFETY: the registry thread exclusively maintains the occupied prefix.
    let count = unsafe { NUM_CVAR_ALIASES };
    for i in 0..count {
        // SAFETY: the prefix contains initialized pairs, and no callback
        // can change it during this search. Do not borrow a slot on return.
        let a = unsafe { &raw mut CVAR_ALIASES[i as usize] };
        // SAFETY: a points into that prefix.
        if unsafe { (*a).alias == var.cast_mut() || (*a).target == var.cast_mut() } {
            return a;
        }
    }

    core::ptr::null_mut()
}

/// `Cvar_AliasCallback`
///
/// # Safety
/// Called on the registry thread with a live registered node and value.
#[cfg(feature = "cvar")]
#[allow(non_snake_case)]
unsafe extern "C" fn Cvar_AliasCallback(var: *mut CvarC) {
    // SAFETY: the setter dispatches callbacks on the registry thread.
    let a = unsafe { cvar_find_alias(var) };

    if a.is_null() {
        return;
    }

    // Not a recursion hazard: Cvar_SetQuick returns without touching the
    // callback when the value is already what it is being set to, so the
    // mirror bottoms out on the first hop back.
    // SAFETY: the non-null slot belongs to the fixed table and its linked
    // nodes have independent zone strings. Retain only raw pointers.
    let alias = unsafe { (*a).alias };
    if var == alias {
        // SAFETY: the setter consumes the input before the mirror reenters.
        unsafe { Cvar_SetQuick((*a).target, (*var).string) };
    } else {
        // SAFETY: the alias owns its own storage, distinct from var's.
        unsafe { Cvar_SetQuick(alias, (*var).string) };
        // Chained rather than replaced.  Aliasing a cvar that already had a
        // callback must not silently stop it firing -- that failure is
        // invisible at the console, where both names would still read back
        // correctly while whatever the callback did stopped happening.
        // SAFETY: alias slots remain live across reentry. Read the chained
        // callback only after the mirror, as in C.
        if let Some(callback) = unsafe { (*a).target_callback } {
            // SAFETY: registration saved this target's own callback.
            unsafe { callback(var) };
        }
    }
}

/// `Cvar_RegisterAlias`
///
/// # Safety
/// On the registry thread provide a fresh alias as for `Cvar_RegisterVariable`
/// (its string is supplied here) and a live target with a C name. Registered
/// targets must own their default and value. Initializer callbacks must leave
/// room for this pair and must not alias either node during registration.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_RegisterAlias(alias: *mut CvarC, target: *mut CvarC) {
    // SAFETY: the target's flags and name are initialized even on rejection.
    let (flags, name) = unsafe { ((*target).flags, (*target).name) };
    if flags & CVAR_REGISTERED == 0 {
        // SAFETY: both %s arguments are live C strings.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: %s is not registered\n".as_ptr(),
                c"Cvar_RegisterAlias".as_ptr(),
                name,
            );
        }
        return;
    }
    // SAFETY: both lookups run on the registry thread without dispatch.
    if unsafe { !cvar_find_alias(target).is_null() || !cvar_find_alias(alias).is_null() } {
        // Reject chains: mirroring requires an unambiguous pair.
        // SAFETY: both %s arguments are live C strings.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: %s is already aliased\n".as_ptr(),
                c"Cvar_RegisterAlias".as_ptr(),
                name,
            );
        }
        return;
    }
    // SAFETY: the registry thread owns the table count.
    if unsafe { NUM_CVAR_ALIASES } == MAX_CVAR_ALIASES {
        // SAFETY: the single %s argument is static.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: too many cvar aliases\n".as_ptr(),
                c"Cvar_RegisterAlias".as_ptr(),
            );
        }
        return;
    }

    // Seeded from the target's DEFAULT, not its current value, so that
    // resetall and resetcfg send both names to the same place.  The set below
    // then brings it to the target's current value.  This is a read of the
    // target's default_string, not a sharing of it: Cvar_RegisterVariable
    // copies the value into storage of the alias's own before anything can
    // free the target's.
    // SAFETY: the fresh node is writable and registration copies the seed
    // before setting the alias or invoking any initializer.
    unsafe {
        (*alias).flags &= !CVAR_ARCHIVE;
        (*alias).string = (*target).default_string;
        Cvar_RegisterVariable(alias);
    }
    // SAFETY: the caller's node remains live even on rejection.
    if unsafe { (*alias).flags } & CVAR_REGISTERED == 0 {
        return; // name clash: Cvar_RegisterVariable already said so
    }

    // SAFETY: append at the live count after any initializer callback; both
    // registered nodes and the previous callback remain valid. Publish the
    // complete pair before installing either mirror.
    unsafe {
        let a = &raw mut CVAR_ALIASES[NUM_CVAR_ALIASES as usize];
        (*a).alias = alias;
        (*a).target = target;
        (*a).target_callback = (*target).callback;
        NUM_CVAR_ALIASES += 1;
    }

    // SAFETY: both nodes now have a stable pair, with distinct strings.
    // Install both callbacks before the first potentially reentrant set.
    unsafe {
        Cvar_SetCallback(alias, Some(Cvar_AliasCallback));
        Cvar_SetCallback(target, Some(Cvar_AliasCallback));
        Cvar_SetQuick(alias, (*target).string);
    }
}

//============================================================================
// console dispatch, ordering and config output
//============================================================================

/// `Cvar_Command` -- what Cmd_ExecuteString calls when argv[0] is not a
/// command.
///
/// # Safety
/// Dispatch a nonempty command on the registry thread with live arguments
/// and registered values and callbacks.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_Command() -> c_int {
    // SAFETY: argv[0] is a terminated command name.
    let v = unsafe { Cvar_FindVar(Cmd_Argv(0)) };
    if v.is_null() {
        return 0;
    }

    // SAFETY: dispatch is still active; lookup does not invoke callbacks.
    if unsafe { Cmd_Argc() } == 1 {
        // SAFETY: the live node supplies two C strings for %s.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"\"%s\" is \"%s\"\n".as_ptr(),
                (*v).name,
                (*v).string,
            );
        }
        return 1;
    }

    // SAFETY: argv[1] is present and consumed before any callback.
    unsafe { Cvar_Set((*v).name, Cmd_Argv(1)) };
    1
}

/// `Cvar_WriteVariables`
///
/// # Safety
/// On the registry thread supply a writable `FILE *` and live C strings
/// for all archived nodes.
#[cfg(feature = "cvar")]
#[no_mangle]
pub unsafe extern "C" fn Cvar_WriteVariables(f: *mut c_void) {
    // SAFETY: the registry thread owns the list head.
    let mut var = unsafe { CVAR_VARS };

    while !var.is_null() {
        // SAFETY: the cursor is a live list node.
        let flags = unsafe { (*var).flags };
        if rules::selected(flags, CVAR_ARCHIVE) {
            // SAFETY: f accepts output and both %s arguments are live C strings.
            unsafe { fprintf(f, c"%s \"%s\"\n".as_ptr(), (*var).name, (*var).string) };
        }
        // SAFETY: registered nodes remain live across output.
        var = unsafe { (*var).next };
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The mounted edition can change while the menu is open. Never cache it.
use core::ffi::{c_char, c_int, c_uint, CStr};

#[cfg(feature = "quakefs")]
use crate::quakefs::{fs_gamedir_nopath, gameflags};
#[cfg(not(feature = "quakefs"))]
extern "C" {
    static gameflags: c_uint;
    static fs_gamedir_nopath: [c_char; 64];
}
const PORTALS: c_uint = 1 << 7;
const OLD_DEMO: c_uint = 1 << 11;
const PALADIN: c_int = 1;
const ASSASSIN: c_int = 4;

#[repr(C)]
pub struct Class {
    pub(crate) name: *const c_char,
    title: *const c_char,
    model: *const c_char,
    difficulty: [*const c_char; 4],
    armor: [c_int; 4],
}
// The exported records contain only immutable, process-lifetime C literals.
unsafe impl Sync for Class {}

#[no_mangle]
pub static color_offsets: [c_int; 5] = [2 * 14 * 256, 0, 14 * 256, 2 * 14 * 256, 2 * 14 * 256];
#[no_mangle]
pub static game_classes: [Class; 5] = [
    Class {
        name: c"Paladin".as_ptr(),
        title: c"PALADIN".as_ptr(),
        model: c"models/paladin.mdl".as_ptr(),
        difficulty: [
            c"APPRENTICE".as_ptr(),
            c"SQUIRE".as_ptr(),
            c"ADEPT".as_ptr(),
            c"LORD".as_ptr(),
        ],
        armor: [8, 6, 2, 4],
    },
    Class {
        name: c"Crusader".as_ptr(),
        title: c"CRUSADER".as_ptr(),
        model: c"models/crusader.mdl".as_ptr(),
        difficulty: [
            c"GALLANT".as_ptr(),
            c"HOLY AVENGER".as_ptr(),
            c"DIVINE HERO".as_ptr(),
            c"LEGEND".as_ptr(),
        ],
        armor: [4, 8, 6, 2],
    },
    Class {
        name: c"Necromancer".as_ptr(),
        title: c"NECROMANCER".as_ptr(),
        model: c"models/necro.mdl".as_ptr(),
        difficulty: [
            c"SORCERER".as_ptr(),
            c"DARK SERVANT".as_ptr(),
            c"WARLOCK".as_ptr(),
            c"LICH KING".as_ptr(),
        ],
        armor: [2, 4, 8, 6],
    },
    Class {
        name: c"Assassin".as_ptr(),
        title: c"ASSASSIN".as_ptr(),
        model: c"models/assassin.mdl".as_ptr(),
        difficulty: [
            c"ROGUE".as_ptr(),
            c"CUTTHROAT".as_ptr(),
            c"EXECUTIONER".as_ptr(),
            c"WIDOW MAKER".as_ptr(),
        ],
        armor: [6, 2, 4, 8],
    },
    Class {
        name: c"Demoness".as_ptr(),
        title: c"DEMONESS".as_ptr(),
        model: c"models/succubus.mdl".as_ptr(),
        difficulty: [
            c"LARVA".as_ptr(),
            c"SPAWN".as_ptr(),
            c"FIEND".as_ptr(),
            c"SHE BITCH".as_ptr(),
        ],
        armor: [6, 2, 4, 8],
    },
];

#[no_mangle]
pub unsafe extern "C" fn Game_HasPortals() -> c_int {
    (gameflags & PORTALS != 0) as c_int
}

#[no_mangle]
pub unsafe extern "C" fn Game_PortalsMod() -> c_int {
    if Game_HasPortals() == 0 {
        return 0;
    }
    let dir = CStr::from_ptr((&raw const fs_gamedir_nopath).cast()).to_bytes();
    (!dir.eq_ignore_ascii_case(b"portals") && !dir.eq_ignore_ascii_case(b"data1")) as c_int
}

#[no_mangle]
pub unsafe extern "C" fn Game_StartMap(
    intro: c_int,
    override_map: *const c_char,
    quake_map: *const c_char,
    mod_map: *const c_char,
) -> *const c_char {
    if !override_map.is_null() {
        override_map
    } else if intro == 0 && !quake_map.is_null() {
        quake_map
    } else if *mod_map != 0 {
        mod_map
    } else if intro != 0 {
        c"keep1".as_ptr()
    } else {
        c"demo1".as_ptr()
    }
}

#[no_mangle]
pub unsafe extern "C" fn Game_ClassLimit(allow: c_int) -> c_int {
    game_classes.len() as c_int - (allow == 0 || Game_HasPortals() == 0) as c_int
}
#[no_mangle]
pub unsafe extern "C" fn Game_ClassAvailable(id: c_int) -> c_int {
    if gameflags & OLD_DEMO != 0 {
        matches!(id, PALADIN | ASSASSIN) as c_int
    } else {
        (1..=Game_ClassLimit(1)).contains(&id) as c_int
    }
}
#[no_mangle]
pub unsafe extern "C" fn Game_SetupClass(id: c_int) -> c_int {
    if Game_ClassAvailable(id) != 0 {
        id
    } else if gameflags & OLD_DEMO != 0 {
        PALADIN
    } else {
        Game_ClassLimit(1)
    }
}
#[no_mangle]
pub unsafe extern "C" fn Game_NextClass(id: c_int, direction: c_int, limit: c_int) -> c_int {
    if gameflags & OLD_DEMO != 0 {
        return if id == PALADIN { ASSASSIN } else { PALADIN };
    }
    if direction < 0 {
        if id <= 1 || id > limit {
            limit
        } else {
            id - 1
        }
    } else if id < 1 || id >= limit {
        1
    } else {
        id + 1
    }
}

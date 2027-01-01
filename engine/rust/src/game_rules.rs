// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// The mounted edition can change while the menu is open. Never cache it.
#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint, CStr};

#[cfg(feature = "quakefs")]
use crate::quakefs::{fs_gamedir_nopath, gameflags};
#[cfg(not(feature = "quakefs"))]
extern "C" {
    static mut gameflags: c_uint;
}
#[cfg(not(feature = "quakefs"))]
use crate::libc_ffi::fs_gamedir_nopath;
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
// SAFETY: Sharing a Class shares only integers and raw pointer values, never
// a way to mutate their targets. The sole table below and its C literals are
// immutable for the process lifetime; game_rules.h exposes both as const.
// Keep the pointers thin: neither Rust slices nor owned strings have this ABI.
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
pub extern "C" fn Game_ArmorClass(
    id: c_int, amulet: f32, bracer: f32, breastplate: f32, helmet: f32,
) -> c_int {
    let class = &game_classes[match id {
        1..=5 => (id - 1) as usize,
        _ => (PALADIN - 1) as usize,
    }];
    let mut total: c_int = 0;
    for (base, amount) in class.armor.into_iter().zip([amulet, bracer, breastplate, helmet]) {
        if amount > 0.0 {
            // The HUD converts back to int after each piece, not after summing.
            total = (total.saturating_add(base) as f32 + amount / 5.0) as c_int;
        }
    }
    total
}

// The bar uses the already clamped mana count and rounds to the nearest pixel.
#[no_mangle]
pub extern "C" fn Game_ManaHeight(mana: c_int, maximum: c_int) -> c_int {
    if maximum == 0 { return 0; }
    (f64::from(mana) * 18.0 / f64::from(maximum as f32) + 0.5) as c_int
}

// Ring visibility precedes truncation to whole percent. Unlike mana, the
// original gauge truncates the scaled width instead of rounding it.
#[no_mangle]
pub extern "C" fn Game_RingWidth(health: f32) -> c_int {
    if health > 0.0 {
        let percent = (health as c_int).min(100);
        (26.0 * (percent as f32 / 100.0)) as c_int
    } else {
        -1
    }
}

// Return the old position inside the dead band so the HUD can stop redrawing.
#[no_mangle]
pub extern "C" fn Game_HealthChain(
    position: f32, health: f32, maximum: f32, frametime: f64, immediate: c_int,
) -> f32 {
    // Before the first health update there is no scale to animate against.
    if !maximum.is_finite() || maximum <= 0.0 || !health.is_finite() { return position; }
    let target = health.clamp(0.0, maximum) * 195.0 / maximum;
    if f64::from((target - position).abs()) < 0.1 { return position; }
    if immediate != 0 { return target; }
    Game_HudSlide(position, target, 5.0, frametime)
}

// The bar must reach its exact height: the compact scoreboard tests equality.
#[no_mangle]
pub extern "C" fn Game_HudSlide(position: f32, target: f32, speed: f32, frametime: f64) -> f32 {
    if position == target { return position; }
    let distance = target - position;

    // Only the frame-time multiply was double precision in the C HUD.
    let step = (f64::from(distance.abs() * speed) * frametime) as f32;
    let next = position + step.max(0.5).copysign(distance);
    if distance > 0.0 { next.min(target) } else { next.max(target) }
}

#[repr(C)]
pub struct AbilityLines {
    index: [c_int; 2],
}

#[no_mangle]
pub extern "C" fn Game_AbilityLines(
    base: c_int, player_class: c_int, flags: c_int, strings: c_int,
) -> AbilityLines {
    let first = base + (player_class - 1) * 2;
    let mut lines = AbilityLines { index: [-1; 2] };
    // A partial strings.txt pair suppresses both lines, even the first.
    if first + 1 < strings {
        for (slot, index) in lines.index.iter_mut().enumerate() {
            if flags & (1 << (22 + slot)) != 0 {
                *index = first + slot as c_int;
            }
        }
    }
    lines
}

#[repr(C)]
pub struct AbilityLabel {
    count: c_int,
    advance: c_int,
}

/// # Safety
/// `text` is a live host string, readable through its NUL or the first 20 bytes.
#[no_mangle]
pub unsafe extern "C" fn Game_AbilityLabel(text: *const c_char) -> AbilityLabel {
    // Both fonts have 120 units before the portrait. A high byte anywhere
    // in the tiny font's window switches the entire line to regular glyphs.
    let mut count = 0;
    let mut limit = 20;
    while count < limit {
        // SAFETY: the loop never passes the terminator or the 20-byte window.
        let glyph = unsafe { *text.add(count) as u8 };
        if glyph == 0 { break; }
        if glyph >= 128 { limit = 15; }
        count += 1;
    }
    AbilityLabel {
        count: count.min(limit) as c_int,
        advance: if limit == 15 { 8 } else { 6 },
    }
}

#[repr(C)]
pub struct HudFrame {
    updates: c_int,
    redraw: c_int,
    mini: c_int,
    expanded: c_int,
}

#[no_mangle]
pub extern "C" fn Game_HudFrame(
    height: f32, top: f32, viewsize: c_int, menu: c_int, updates: c_int, pages: c_int,
) -> HudFrame {
    let expanded = height > top;
    // GL draws every frame and never needs to accumulate a page count.
    let cached = if pages < 0 || expanded || menu != 0 || viewsize > 100 { 0 } else { updates };
    let redraw = pages < 0 || cached < pages;
    HudFrame {
        updates: cached + c_int::from(redraw && pages >= 0),
        redraw: redraw as c_int,
        mini: (height < 0.0 && viewsize <= 120) as c_int,
        expanded: expanded as c_int,
    }
}

#[repr(C)]
pub struct ActiveEffects {
    frame: u8,
    offset: [u8; 6],
}

#[no_mangle]
pub extern "C" fn Game_ActiveEffects(rings: c_int, artifacts: c_int, time: f64) -> ActiveEffects {
    let mut effects = ActiveEffects { frame: 0, offset: [0; 6] };
    // Turning, water, flight. Regeneration has a gauge but no active icon.
    let mut row = 1;
    for (index, mask) in [8, 2, 1].into_iter().enumerate() {
        if rings & mask != 0 {
            effects.offset[index] = row;
            row += 33;
        }
    }
    // Tome, haste, invincibility. All visible rings share one column.
    let mut column = if row == 1 { 50 } else { 100 };
    for (index, mask) in [4, 1, 2].into_iter().enumerate() {
        if artifacts & mask != 0 {
            effects.offset[3 + index] = column;
            column += 50;
        }
    }
    if column > 50 {
        effects.frame = 1 + (((time * 16.0) as c_int & 15) as u8);
    }
    effects
}

#[repr(C)]
pub struct PuzzleLayout {
    x: c_int,
    y: c_int,
    label_x: c_int,
    label_y: c_int,
}

// The lower bar fills rows, the menu fills columns. Both pack occupied
// slots without gaps. The menu font advances eight pixels per byte.
#[no_mangle]
pub extern "C" fn Game_PuzzleLayout(piece: c_int, overlay: c_int, label_bytes: c_int) -> PuzzleLayout {
    let slot = piece % 4;
    if overlay == 0 {
        return PuzzleLayout { x: 194 + slot * 31, y: 51 + (piece / 4) * 31, label_x: 0, label_y: 0 };
    }
    let y = 40 + slot * 32;
    if piece < 4 {
        PuzzleLayout { x: 10, y, label_x: 45, label_y: y }
    } else {
        PuzzleLayout { x: 278, y, label_x: 275 - label_bytes * 8, label_y: y + 18 }
    }
}

#[repr(C)]
pub struct FragLayout {
    x: c_int,
    y: c_int,
    width: c_int,
    rows: c_int,
}

#[no_mangle]
pub extern "C" fn Game_FragLayout(
    mode: c_int, width: c_int, height: c_int, bar_top: c_int, players: c_int,
) -> FragLayout {
    if mode == 0 {
        // The original loop stops before a row whose bottom touches the edge.
        let y = 62;
        let capacity = (height - y - 1).max(0) / 10;
        FragLayout { x: 80 + ((width - 320) >> 1), y, width: 40, rows: players.min(capacity) }
    } else {
        let (y, capacity) = if mode == 1 { (46, 8) } else { (height - bar_top, 4) };
        FragLayout { x: 10, y, width: 28, rows: players.min(capacity) }
    }
}

#[repr(C)]
pub struct InventoryStrip {
    x: c_int,
    y: c_int,
    visible: u8,
    commit: u8,
    slots: [u8; 6],
}

#[no_mangle]
pub extern "C" fn Game_InventoryStrip(
    start: c_int, count: c_int, bar: f32, lift: c_int, now: f64, deadline: f32, alpha: f32,
) -> InventoryStrip {
    // Expiry commits the open selection even when the strip is transparent.
    let commit = count == 0 || f64::from(deadline) < now;
    let mut strip = InventoryStrip { x: 0, y: 0, visible: 0, commit: commit as u8, slots: [0; 6] };
    if commit || alpha <= 0.0 { return strip; }

    // Leave room for the mini HUD's three health digits through x=77.
    strip.x = if bar < 0.0 { 84 } else { 64 };
    strip.y = if bar < 0.0 { (bar - 34.0) as c_int } else { -lift };
    let visible = strip.slots.len().min(count as usize);
    strip.visible = visible as u8;
    let mut slot = start;
    for icon in &mut strip.slots[..visible] {
        *icon = slot as u8;
        slot += 1;
        if slot == count { slot = 0; }
    }
    strip
}

#[repr(C)]
pub struct InventoryCursor {
    selected: c_int,
    start: c_int,
}

// Stock and paged inventories both present a circular list of occupied slots.
#[no_mangle]
pub extern "C" fn Game_InventoryCursor(
    selected: c_int, start: c_int, count: c_int, width: c_int, direction: c_int,
) -> InventoryCursor {
    if count <= 1 {
        return InventoryCursor { selected: count - 1, start: 0 };
    }
    if direction == 0 {
        let selected = selected.clamp(0, count - 1);
        let visible = (0..count).contains(&start) && (selected - start).rem_euclid(count) < width;
        return InventoryCursor { selected, start: if visible { start } else { selected } };
    }

    // Even a short list rotates when the cursor crosses its visible edge.
    let step = direction.signum();
    let edge = if step < 0 { start } else { (start + width.min(count) - 1) % count };
    InventoryCursor {
        selected: (selected + step).rem_euclid(count),
        start: if selected == edge { (start + step).rem_euclid(count) } else { start },
    }
}

#[repr(C)]
pub struct InventoryOrder {
    count: c_int,
    selected: c_int,
}

/// # Safety
/// `order` is the client's exclusively writable, initialized 15-slot stock order.
#[no_mangle]
pub unsafe extern "C" fn Game_RebuildInventory(
    order: *mut [c_int; 15], count: c_int, selected: c_int, sticky: c_int, owned: c_uint,
) -> InventoryOrder {
    // SAFETY: the host lends its fixed array for this call, with no callbacks.
    let order = unsafe { &mut *order };
    // Only classic inventory follows the selected artifact across compaction.
    let previous = if (0..count).contains(&selected) { order[selected as usize] } else { sticky };
    rules::rebuild([order], count, selected, previous, [owned])
}

/// # Safety
/// `orders` references eight disjoint, exclusively writable 32-slot orders.
/// `owned` supplies eight readable masks disjoint from the orders.
#[no_mangle]
pub unsafe extern "C" fn Game_RebuildInventoryPages(
    orders: *const [*mut [c_int; 32]; 8], count: c_int, owned: *const [c_uint; 8],
) -> c_int {
    // SAFETY: the client lends all eight page arrays until this call returns.
    let pages = unsafe { (*orders).map(|page| &mut *page) };
    // SAFETY: the masks are initialized by the client before this call.
    rules::rebuild(pages, count, -1, -1, unsafe { *owned }).count
}

#[forbid(unsafe_code)]
mod rules {
    use super::*;

    pub(super) fn rebuild<const N: usize, const P: usize>(
        order: [&mut [c_int; N]; P], count: c_int, selected: c_int, previous: c_int,
        mut owned: [c_uint; P],
    ) -> InventoryOrder {
        let mut result = InventoryOrder { count: 0, selected };
        // Survivors keep pickup order; remaining bits are new items in ID order.
        for source in 0..count as usize {
            let id = order[source / N][source % N] as usize;
            let mask = &mut owned[id / N];
            let bit = 1 << (id % N);
            if *mask & bit != 0 {
                *mask &= !bit;
                let dest = result.count as usize;
                order[dest / N][dest % N] = id as c_int;
                if id as c_int == previous { result.selected = result.count; }
                result.count += 1;
            }
        }
        for (page, mut mask) in owned.into_iter().enumerate() {
            while mask != 0 {
                let id = (page * N) as c_int + mask.trailing_zeros() as c_int;
                mask &= mask - 1;
                let dest = result.count as usize;
                order[dest / N][dest % N] = id;
                if id == previous { result.selected = result.count; }
                result.count += 1;
            }
        }
        result
    }

    pub(super) fn has_portals(flags: c_uint) -> bool {
        flags & PORTALS != 0
    }

    pub(super) fn portals_mod(dir: &[u8]) -> bool {
        !dir.eq_ignore_ascii_case(b"portals") && !dir.eq_ignore_ascii_case(b"data1")
    }

    pub(super) fn start_map(
        intro: bool,
        override_map: *const c_char,
        quake_map: *const c_char,
        mod_map: *const c_char,
        has_mod_map: impl FnOnce() -> bool,
    ) -> *const c_char {
        if !override_map.is_null() {
            override_map
        } else if !intro && !quake_map.is_null() {
            quake_map
        } else if has_mod_map() {
            mod_map
        } else if intro {
            c"keep1".as_ptr()
        } else {
            c"demo1".as_ptr()
        }
    }

    pub(super) fn limit(flags: c_uint, allow: bool) -> c_int {
        game_classes.len() as c_int - (!allow || !has_portals(flags)) as c_int
    }

    pub(super) fn available(flags: c_uint, id: c_int) -> bool {
        if flags & OLD_DEMO != 0 {
            matches!(id, PALADIN | ASSASSIN)
        } else {
            (1..=limit(flags, true)).contains(&id)
        }
    }

    pub(super) fn setup(flags: c_uint, id: c_int) -> c_int {
        if available(flags, id) {
            id
        } else if flags & OLD_DEMO != 0 {
            PALADIN
        } else {
            limit(flags, true)
        }
    }

    pub(super) fn next(flags: c_uint, id: c_int, direction: c_int, limit: c_int) -> c_int {
        if flags & OLD_DEMO != 0 {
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
}

/// # Safety
/// Call on the engine thread, serialized with filesystem changes.
#[no_mangle]
pub unsafe extern "C" fn Game_HasPortals() -> c_int {
    // SAFETY: the mount flags are stable for this read.
    rules::has_portals(unsafe { gameflags }) as c_int
}

/// # Safety
/// As for Game_HasPortals; the mounted directory must be NUL-terminated.
#[no_mangle]
pub unsafe extern "C" fn Game_PortalsMod() -> c_int {
    // SAFETY: no remount during the flag check or directory comparison.
    if !rules::has_portals(unsafe { gameflags }) {
        return 0;
    }
    // SAFETY: the live directory buffer contains a terminator by contract.
    let dir = unsafe { CStr::from_ptr((&raw const fs_gamedir_nopath).cast()) };
    rules::portals_mod(dir.to_bytes()) as c_int
}

/// # Safety
/// If neither override nor a non-intro Quake map takes priority, `mod_map`
/// must have a readable first byte. Returned input pointers are borrowed.
#[no_mangle]
pub unsafe extern "C" fn Game_StartMap(
    intro: c_int,
    override_map: *const c_char,
    quake_map: *const c_char,
    mod_map: *const c_char,
) -> *const c_char {
    rules::start_map(intro != 0, override_map, quake_map, mod_map, || {
        // SAFETY: evaluated only when neither higher-priority map won.
        unsafe { *mod_map != 0 }
    })
}

/// # Safety
/// Serialize with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn Game_ClassLimit(allow: c_int) -> c_int {
    // SAFETY: no concurrent mount change.
    rules::limit(unsafe { gameflags }, allow != 0)
}

/// # Safety
/// Serialize with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn Game_ClassAvailable(id: c_int) -> c_int {
    // SAFETY: no concurrent mount change.
    rules::available(unsafe { gameflags }, id) as c_int
}

/// # Safety
/// Serialize with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn Game_SetupClass(id: c_int) -> c_int {
    // SAFETY: no concurrent mount change.
    rules::setup(unsafe { gameflags }, id)
}

/// # Safety
/// Serialize with filesystem changes on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn Game_NextClass(id: c_int, direction: c_int, limit: c_int) -> c_int {
    // SAFETY: no concurrent mount change.
    rules::next(unsafe { gameflags }, id, direction, limit)
}

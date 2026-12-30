// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the client data and datagrams of
// engine/hexen2/sv_main.c: SV_ClearDatagram, SV_WriteClientdataToMessage,
// SV_SendClientDatagram, SV_UpdateToReliableMessages, SV_SendNop and
// SV_SendClientMessages.  #469 slice C, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_SendClientMessages runs once per server frame: frags and the reliable
// datagram go out on every client's reliable stream
// (SV_UpdateToReliableMessages), each spawned client gets its datagram --
// the clientdata delta block, the entity updates slice B writes, and the
// two queued datagrams -- built against what its connection can carry
// (SV_SendClientDatagram), and clients still in signon get their signon
// buffers one per reliable message, or a nop keepalive.  The C originals
// moved verbatim into engine/rust/sv_main/tests/sv_main_datagram_h2.c.
//
// Hexen II only. The message numbers and field masks follow protocol.h.
//
// C SEMANTICS KEPT
//
//   * `(int)` of a float -- the dmg bytes, the view/angle/velocity chars,
//     weaponframe, armorvalue, `(int)ent->v.flags & FL_ONGROUND`, the
//     `(int)ent->v.cnt_*` inventory counts, the health short and the
//     experience long -- goes through c_cast.rs's cvt_c, the target's
//     own conversion: on x86 a NaN or out-of-range value is INT_MIN, whose
//     low byte is 0.
//   * `old_frags != ent->v.frags` compares as float: the int side widens,
//     as C's usual arithmetic conversions do it.
//   * The damage origin is `origin + 0.5*(mins+maxs)`: mins+maxs in float,
//     the rest in double, rounded to float for MSG_WriteCoord, as C's usual
//     arithmetic conversions do it (the same dance as slice A's
//     write_sound_origin).
//   * `weaponmodel` and `cameramode` are int fields (string_t, progdefs.h);
//     they are compared and passed as ints, not floats: +0.0 and -0.0 are
//     different ints.
//   * The split brain is the C's: svc_clientdata (damage, setangle, the
//     SU_* delta block) goes to the `msg` parameter, while svc_update_inv
//     (the SC1_*/SC2_* inventory block) and the extended-inventory page
//     loop go to `host_client->message`, the reliable stream.  The function
//     reads `client->send_all_v` and `client->info_mask`/`info_mask2` but
//     clears `host_client->send_all_v` and copies into `client->old_v` --
//     exactly as written, not "fixed" to one side.
//   * `host_client` is the loop variable and the implicit parameter, as in
//     C: SV_SendClientMessages and SV_UpdateToReliableMessages assign it
//     each iteration, and the callees read the global.
//   * `1 << i` for the inventory bit `i` is computed in u32: for i = 31
//     the C's signed shift is undefined, and x86 gives 0x80000000, which
//     the u32 shift reproduces exactly.
//   * A failed ClientDisconnect callback cancels the remainder of the pass.
//
// DEPARTURES FROM THE C
//
//   * `dev_stats.packetsize`, under `#ifndef SERVERONLY`: not written.  The
//     struct lives in client.h, which the dedicated build does not compile,
//     and the field is consumed only by the client overlay's devstats
//     display -- no server logic and no protocol reads it.  This is the
//     SERVERONLY variant, as info_str.rs does for its own split; h2ded's C
//     never writes it either.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::sv_settings_h2::{info_mask, info_mask2, sv_datagram_dropped, sv_maxdatagram};
use crate::server_client_h2::{host_client, sv, sv_protocol, svs, InventoryPage, ServerClient};
use crate::edict_h2::{Edict, EntVars};
use core::ffi::{c_char, c_int, c_uint};

use crate::msg_io::{
    MSG_WriteByte, MSG_WriteChar, MSG_WriteFloat,
    MSG_WriteLong, MSG_WriteShort, MSG_WriteString,
};
use crate::sizebuf::{SZ_Clear, SZ_Init, SizeBufC};
use crate::sv_clientdata;
use crate::sv_main_ents::{SV_CleanupEnts, SV_PrepareClientEntities};
use crate::server_client_h2::{PROTOCOL_RAVEN_111, PROTOCOL_UH2_114};
use crate::net_loop_h2::{MAX_DATAGRAM_OLD, NET_MAXMESSAGE};
use crate::sv_main_sound::{js_protocol19, SV_MaxDatagram, SV_MaxReliableMessage};
use crate::server_client_h2::write_angle;
use crate::c_cast::cvt_c;
use crate::sv_artifacts as inventory;

const SVC_DAMAGE: c_int = 19;
const SVC_SETANGLE: c_int = 10;
const SVC_CLIENTDATA: c_int = 15;
const SVC_UPDATE_INV: c_int = 49;
const SVC_TIME: c_int = 7;
const SVC_NOP: c_int = 1;
const SVC_UPDATEFRAGS: c_int = 14;

const SU_VIEWHEIGHT: c_int = 1 << 0;
const SU_IDEALPITCH: c_int = 1 << 1;
const SU_IDEALROLL: c_int = 1 << 8;
const SU_PUNCH1: c_int = 1 << 2;
const SU_VELOCITY1: c_int = 1 << 5;
const SU_ONGROUND: c_int = 1 << 10;
const SU_WEAPONFRAME: c_int = 1 << 12;
const SU_ARMOR: c_int = 1 << 13;
const SU_WEAPON: c_int = 1 << 14;

const SC1_WEAPON: c_int = 1 << 6;
const SC2_HASTE_T: c_int = 1 << 9;
const SC2_TOME_T: c_int = 1 << 10;
const SC2_OBJ: c_int = 1 << 22;
const SC2_OBJ2: c_int = 1 << 23;

const FL_ONGROUND: c_int = 512;

mod delta {
    #![forbid(unsafe_code)]

    use super::*;

    // Every third call forces one extra bit. As in the C, increment before
    // selecting, and keep counting even on full updates and across maps.
    pub(super) fn refresh(count: &mut c_int, next: &mut c_int) -> c_int {
        *count += 1;
        if *count < 3 {
            return 0;
        }
        *count = 0;
        *next += 1;
        if *next > 11 {
            *next = 0;
        }
        match *next {
            0 => SU_VIEWHEIGHT,
            1 => SU_IDEALPITCH,
            2 => SU_IDEALROLL,
            3 => SU_VELOCITY1,
            4 => SU_VELOCITY1 << 1,
            5 => SU_VELOCITY1 << 2,
            6 => SU_PUNCH1,
            7 => SU_PUNCH1 << 1,
            8 => SU_PUNCH1 << 2,
            9 => SU_WEAPONFRAME,
            10 => SU_ARMOR,
            _ => SU_WEAPON,
        }
    }

    pub(super) fn view(v: &EntVars, old: &EntVars, full: bool) -> c_int {
        let mut bits = 0;
        if full {
            bits = SU_VIEWHEIGHT | SU_IDEALPITCH | SU_IDEALROLL
                | SU_VELOCITY1 | (SU_VELOCITY1 << 1) | (SU_VELOCITY1 << 2)
                | SU_PUNCH1 | (SU_PUNCH1 << 1) | (SU_PUNCH1 << 2)
                | SU_WEAPONFRAME | SU_ARMOR | SU_WEAPON;
        } else {
            inventory::mark(&mut bits, SU_VIEWHEIGHT, v.view_ofs[2], old.view_ofs[2]);
            inventory::mark(&mut bits, SU_IDEALPITCH, v.idealpitch, old.idealpitch);
            inventory::mark(&mut bits, SU_IDEALROLL, v.idealroll, old.idealroll);
            for i in 0..3 {
                inventory::mark(&mut bits, SU_PUNCH1 << i, v.punchangle[i], old.punchangle[i]);
                inventory::mark(&mut bits, SU_VELOCITY1 << i, v.velocity[i], old.velocity[i]);
            }
            inventory::mark(&mut bits, SU_WEAPONFRAME, v.weaponframe, old.weaponframe);
            inventory::mark(&mut bits, SU_ARMOR, v.armorvalue, old.armorvalue);
            inventory::mark(&mut bits, SU_WEAPON, v.weaponmodel, old.weaponmodel);
        }
        if cvt_c(v.flags) & FL_ONGROUND != 0 {
            bits |= SU_ONGROUND;
        }
        bits
    }

    // SC1 bits 10 through 24 correspond to extended inventory IDs 1 through 15.
    pub(super) const fn artifact_bit(id: c_int) -> c_int {
        1 << (9 + id)
    }

    pub(super) fn inventory_masks(
        v: &EntVars, old: &EntVars, objectives: Option<([u32; 2], [u32; 2])>,
    ) -> (c_int, c_int) {
        let (mut sc1, mut sc2) = (0, 0);
        macro_rules! diff {
            ($mask:ident, $field:ident, $bit:expr) => {
                inventory::mark(&mut $mask, $bit, v.$field, old.$field);
            };
            ($hw_bit:ident, $mask:ident, $n:literal, $field:ident, $offset:ident, $ty:ty, $wire:ident) => {
                diff!($mask, $field, 1 << $n);
            };
        }
        macro_rules! diff_count {
            ($hw_bit:ident, $field:ident, $id:literal) => {
                diff!(sc1, $field, artifact_bit($id));
            };
        }
        inventory::stats!(diff, sc1);
        diff!(sc1, weapon, SC1_WEAPON);
        inventory::mana_experience!(diff, sc1);
        inventory::artifact_counts!(diff_count);
        inventory::equipment!(diff, sc1, sc2, float);
        diff!(sc2, haste_time, SC2_HASTE_T);
        diff!(sc2, tome_time, SC2_TOME_T);
        inventory::puzzles_and_limits!(diff, sc2);
        if let Some((current, cached)) = objectives {
            inventory::mark(&mut sc2, SC2_OBJ, current[0], cached[0]);
            inventory::mark(&mut sc2, SC2_OBJ2, current[1], cached[1]);
        }
        (sc1, sc2)
    }

    pub(super) fn page_header(changed: c_int, more: bool) -> c_int {
        inventory::presence(changed) | if more { 16 } else { 0 }
    }

    pub(super) fn items(changed: c_int, new: c_int) -> impl Iterator<Item = (usize, bool)> {
        (0..u32::BITS).filter_map(move |i| {
            let bit = 1u32 << i;
            (changed as u32 & bit != 0).then_some((i as usize, new as u32 & bit != 0))
        })
    }

    // A local connection has no other build's buffer to fit inside.
    pub(super) fn wire_limit(link: c_int, remote_limit: Option<c_int>, cap: c_int) -> c_int {
        let wire = link.min(remote_limit.unwrap_or(link));
        if cap > 0 {
            wire.min(cap.max(MAX_DATAGRAM_OLD as c_int))
        } else {
            wire
        }
    }

    // Temp entities and sounds are sent only once, unlike entity deltas.
    // Reserve their space, but leave at least half for the visible world.
    pub(super) fn entity_budget(wire: c_int, broadcast: c_int, private: c_int) -> c_int {
        wire - (broadcast + private).min(wire / 2)
    }
}

#[cfg(feature = "net_dispatch_h2")]
use crate::net_dispatch_h2::{
    NET_CanSendMessage, NET_IsLocalConnection, NET_MaxUnreliableMessage, NET_SendMessage,
    NET_SendUnreliableMessage,
};
#[cfg(not(feature = "net_dispatch_h2"))]
extern "C" {
    fn NET_CanSendMessage(sock: *mut u8) -> c_int;
    fn NET_IsLocalConnection(sock: *mut u8) -> c_int;
    fn NET_MaxUnreliableMessage(sock: *mut u8) -> c_int;
    fn NET_SendMessage(sock: *mut u8, msg: *mut SizeBufC) -> c_int;
    fn NET_SendUnreliableMessage(sock: *mut u8, msg: *mut SizeBufC) -> c_int;
}
#[cfg(feature = "sv_main_connect")]
use crate::sv_main_connect::{SV_ModelIndex, SV_SendSignonBuffer};
#[cfg(not(feature = "sv_main_connect"))]
extern "C" {
    fn SV_ModelIndex(name: *const c_char) -> c_int;
    fn SV_SendSignonBuffer(client: *mut ServerClient);
}
#[cfg(feature = "sv_main_inv")]
use crate::sv_main_inv::INV_UpdateExItem;
#[cfg(not(feature = "sv_main_inv"))]
extern "C" {
    fn INV_UpdateExItem(page: *mut crate::server_client_h2::InventoryPage, inv_id: c_int, inv_cnt: c_int, inc: c_int) -> c_int;
}
#[cfg(feature = "sv_user_h2")]
use crate::sv_user_h2::SV_SetIdealPitch;
#[cfg(not(feature = "sv_user_h2"))]
extern "C" {
    fn SV_SetIdealPitch();
}

crate::vm_import!(all(feature = "sv_main_init", not(feature = "sv_main_hw")),
    host_shutdown::drop_client, SV_DropClient, SV_TryDropClient, (crash: c_int));

extern "C" {
    static mut realtime: f64;

    fn PR_GetString(num: c_int) -> *const c_char;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

/// sv_main.c's function-local `static int next_update` / `static int
/// next_count`: every third call forces one more SU_* bit, cycling through
/// the twelve.  Unresettable, like the C's; the differential harness runs
/// both sides in lockstep call counts.
static mut NEXT_UPDATE: c_int = 0;
static mut NEXT_COUNT: c_int = 0;

/// SV_ClearDatagram: the broadcast datagram is cleared every frame, and a
/// QuakeC broadcast write abandons it again (pr_cmds.c's WriteDest sets the
/// flag this clears).
///
/// # Safety
/// The server thread must own the initialized map datagram and drop flag.
#[no_mangle]
pub unsafe extern "C" fn SV_ClearDatagram() {
    // SAFETY: both pieces of frame state belong to the server thread.
    unsafe { SZ_Clear(&raw mut sv.map.datagram) };
    // SAFETY: clear the broadcast flag after resetting its buffer.
    unsafe { sv_datagram_dropped = 0 };
}

/// SV_WriteClientdataToMessage: the per-client delta block -- damage,
/// setangle, the SU_* view/weapon deltas -- to `msg`, and the inventory
/// block -- the SC1_*/SC2_* stats and the extended-inventory pages -- to
/// `host_client->message`, the reliable stream.  The split is the C's:
/// `client` is the parameter the damage/clientdata half reads and whose
/// `old_v` the end memcpy refreshes; `host_client` is the global the
/// inventory half reads and writes.  At the only call site they are the
/// same client.
///
/// # Safety
/// On the server thread, `client` and `host_client` must be live slots with
/// initialized caches, messages and inventory pages. `ent` and any damage
/// inflictor must be live edicts in this map. The VM, slots and writable
/// `msg` must remain valid through the pitch, string and inventory callbacks.
#[no_mangle]
pub unsafe extern "C" fn SV_WriteClientdataToMessage(
    client: *mut ServerClient,
    ent: *mut Edict,
    msg: *mut SizeBufC,
) {
    // SAFETY: these slots may be identical. Keep raw pointers, not borrows,
    // while pitch, string and inventory callbacks can reenter the server.
    let (hc, old_v, v) = unsafe { (host_client, &raw mut (*client).old_v, &raw mut (*ent).v) };
    // SAFETY: the global slot owns the reliable stream and page list.
    let (hc_msg, ex) = unsafe { (&raw mut (*hc).message, (*hc).ex_inventory) };

    // SAFETY: the VM inflictor is a byte offset into this map's edict arena.
    // Resolve it only on a hit, before any of the damage writes.
    unsafe {
        sv_clientdata::write_damage(
            msg,
            SVC_DAMAGE,
            &raw mut (*v).dmg_save,
            &raw mut (*v).dmg_take,
            || {
                let other = sv.map.edicts.byte_offset((*v).dmg_inflictor as isize);
                (&raw const (*other).v.origin, &raw const (*other).v.mins, &raw const (*other).v.maxs)
            },
        );
    }

    // SAFETY: the current server player and world are installed.
    unsafe { SV_SetIdealPitch() };
    // SAFETY: re-read the live player's request after the pitch callback.
    if unsafe { (*v).fixangle != 0.0 } {
        // SAFETY: select the active codec once. The request fields and
        // destination stay live through all three angle writes.
        unsafe {
            let js = js_protocol19();
            sv_clientdata::write_setangle(
                msg,
                SVC_SETANGLE,
                &raw mut (*v).fixangle,
                &raw const (*v).angles,
                |angle| write_angle(msg, angle, js),
            );
        }
    }

    // SAFETY: the player and cache are initialized. These shared reads end
    // before the first write; the two counters are server-thread private.
    let bits = unsafe {
        delta::view(&*v, &*old_v, (*client).send_all_v != 0)
            | delta::refresh(&mut *(&raw mut NEXT_COUNT), &mut *(&raw mut NEXT_UPDATE))
    };
    // SAFETY: write_view reads each field on demand from this live player.
    unsafe { write_view(msg, v, bits) };

    // Inventory uses the global slot except for the parameter's objectives.
    // SAFETY: both the slot and its cache are valid for this message.
    let (sc1, sc2, page_dirty) = if unsafe { (*hc).send_all_v != 0 } {
        // SAFETY: consume the global slot's request before emitting any fields.
        unsafe { (*hc).send_all_v = 0 };
        (-1, -1, false)
    } else {
        // SAFETY: snapshot just the protocol, without borrowing server state.
        let protocol = unsafe { sv_protocol };
        // SAFETY: extended-inventory protocols install a first page.
        let dirty = protocol >= PROTOCOL_UH2_114
            && unsafe { (*ex).changed_items != 0 || (*ex).new_items != 0 };
        let objectives = if protocol > PROTOCOL_RAVEN_111 {
            // SAFETY: read the server masks and the parameter's own cache.
            Some(unsafe { ([info_mask, info_mask2], [(*client).info_mask, (*client).info_mask2]) })
        } else {
            None
        };
        // SAFETY: no callbacks while comparing the two live field records.
        let (sc1, sc2) = unsafe { delta::inventory_masks(&*v, &(*hc).old_v, objectives) };
        (sc1, sc2, dirty)
    };
    if sc1 != 0 || sc2 != 0 || page_dirty {
        // SAFETY: this is the host slot's stream and inventory, not necessarily
        // the slot whose objective cache is refreshed.
        unsafe { write_inventory(hc_msg, ex, v, client, sc1, sc2) };
    }
    // SAFETY: the separate client cache and player fields never overlap.
    // Refresh even when no inventory traffic was necessary.
    unsafe { core::ptr::copy_nonoverlapping(v, old_v, 1) };
}

/// # Safety
/// `msg` is a writable datagram; `v` is the live player's field block and
/// the current VM and model table stay installed during string lookup.
unsafe fn write_view(msg: *mut SizeBufC, v: *const EntVars, bits: c_int) {
    // SAFETY: both header writes target the initialized datagram.
    unsafe {
        MSG_WriteByte(msg, SVC_CLIENTDATA);
        MSG_WriteShort(msg, bits);
    }
    macro_rules! field {
        ($bit:expr, $write:ident, $value:expr) => {
            if bits & ($bit) != 0 {
                // SAFETY: read only this selected field from the live player,
                // retaining no borrow across the datagram write.
                unsafe { $write(msg, cvt_c($value)) };
            }
        };
    }
    field!(SU_VIEWHEIGHT, MSG_WriteChar, (*v).view_ofs[2]);
    field!(SU_IDEALPITCH, MSG_WriteChar, (*v).idealpitch);
    field!(SU_IDEALROLL, MSG_WriteChar, (*v).idealroll);
    for i in 0..3 {
        field!(SU_PUNCH1 << i, MSG_WriteChar, (*v).punchangle[i]);
        field!(SU_VELOCITY1 << i, MSG_WriteChar, (*v).velocity[i] / 16.0);
    }
    field!(SU_WEAPONFRAME, MSG_WriteByte, (*v).weaponframe);
    field!(SU_ARMOR, MSG_WriteByte, (*v).armorvalue);
    if bits & SU_WEAPON != 0 {
        // SAFETY: the VM supplies a C string for the live model lookup.
        unsafe { MSG_WriteShort(msg, SV_ModelIndex(PR_GetString((*v).weaponmodel))) };
    }
}

/// # Safety
/// `hc_msg` and `ex` are the host slot's initialized stream and inventory;
/// `client` owns the objective cache. The player fields and VM must stay
/// live through field lookups, writes and inventory updates.
unsafe fn write_inventory(
    hc_msg: *mut SizeBufC, ex: *mut InventoryPage, v: *const EntVars,
    client: *mut ServerClient, sc1: c_int, sc2: c_int,
) {
    // SAFETY: both writes target this slot's live reliable stream.
    unsafe {
        MSG_WriteByte(hc_msg, SVC_UPDATE_INV);
        inventory::write_masks(hc_msg, sc1, sc2);
    }
    macro_rules! put {
        ($mask:ident, $bit:expr, $field:ident, $wire:ident) => {
            if $mask & $bit != 0 {
                // SAFETY: read the selected live field at write time. Puzzle
                // string IDs resolve through the installed VM.
                unsafe { inventory::write_field!($wire, hc_msg, (*v).$field) };
            }
        };
        ($hw_bit:ident, $mask:ident, $n:literal, $field:ident, $offset:ident, $ty:ty, $wire:ident) => {
            put!($mask, 1 << $n, $field, $wire);
        };
    }
    macro_rules! cnt {
        ($bit:ident, $field:ident, $id:expr) => {
            if sc1 & delta::artifact_bit($id) != 0 {
                // SAFETY: each artifact ID names a host inventory item. The
                // count must reach the wire before updating its page.
                unsafe {
                    let n = cvt_c((*v).$field);
                    MSG_WriteByte(hc_msg, n);
                    INV_UpdateExItem(ex, $id, n, 0);
                }
            }
        };
    }
    inventory::stats!(put, sc1);
    put!(sc1, SC1_WEAPON, weapon, byte);
    inventory::mana_experience!(put, sc1);
    inventory::artifact_counts!(cnt);
    inventory::equipment!(put, sc1, sc2, float);
    put!(sc2, SC2_HASTE_T, haste_time, float);
    put!(sc2, SC2_TOME_T, tome_time, float);
    inventory::puzzles_and_limits!(put, sc2);

    // SAFETY: recheck the server protocol after the inventory callbacks.
    if unsafe { sv_protocol > PROTOCOL_RAVEN_111 } {
        if sc2 & SC2_OBJ != 0 {
            // SAFETY: the parameter's cache remains live after the write.
            unsafe {
                MSG_WriteLong(hc_msg, info_mask as c_int);
                (*client).info_mask = info_mask;
            }
        }
        if sc2 & SC2_OBJ2 != 0 {
            // SAFETY: read the second global only after the first write.
            unsafe {
                MSG_WriteLong(hc_msg, info_mask2 as c_int);
                (*client).info_mask2 = info_mask2;
            }
        }
    }
    // SAFETY: the server maintains the protocol and the slot's page chain.
    if unsafe { sv_protocol >= PROTOCOL_UH2_114 } {
        // SAFETY: the host stream and all linked pages remain live.
        unsafe { write_pages(hc_msg, ex) };
    }
}

/// # Safety
/// `page` heads a live, writable inventory list (or is null) and `msg` is
/// a separate initialized reliable stream. Writes must not free the list.
unsafe fn write_pages(msg: *mut SizeBufC, mut page: *mut InventoryPage) {
    while !page.is_null() {
        // SAFETY: each non-null link names an initialized page.
        let (changed, new, more) = unsafe {
            ((*page).changed_items, (*page).new_items, !(*page).next.is_null())
        };
        let test = delta::page_header(changed, more);
        // SAFETY: even an unchanged page sends its test byte.
        unsafe { MSG_WriteByte(msg, test) };
        if test != 0 {
            // SAFETY: mask and item writes all use the same live stream.
            unsafe { inventory::write_mask_bytes(msg, changed) };
            for (i, is_new) in delta::items(changed, new) {
                // SAFETY: the mask has one bit per item slot. Read the ID
                // only after the count write, with no outstanding page borrow.
                unsafe {
                    let count = (*page).item_cnt[i];
                    MSG_WriteByte(msg, count + if is_new { 128 } else { 0 });
                    if is_new {
                        MSG_WriteByte(msg, (*page).item_id[i]);
                    }
                }
            }
            // SAFETY: clear just this completed page, never a later page.
            unsafe {
                (*page).changed_items = 0;
                (*page).new_items = 0;
            }
        }
        // SAFETY: read the live link after the final write.
        page = unsafe { (*page).next };
    }
}

/// SV_SendClientDatagram: one client's unreliable datagram for this frame.
/// Built into a stack buffer but sized to `wire` -- what the connection can
/// actually carry. Datagram_SendUnreliableMessage rejects payloads larger
/// than MAX_DATAGRAM; the entity section sheds worst-priority-first to fit.
///
/// # Safety
/// `client` is the current spawned slot. Its edict, socket, buffers and map
/// remain live until a drop. The link limit fits NET_MAXMESSAGE and network
/// routines consume stack messages synchronously.
unsafe fn send_client_datagram(client: *mut ServerClient) -> crate::vm_callback::VmResult<bool> {
    let mut buf = [0u8; NET_MAXMESSAGE];
    // SAFETY: SZ_Init initializes the entire header. All-zero flags,
    // lengths and null raw pointers are valid before initialization.
    let mut msg: SizeBufC = unsafe { core::mem::zeroed() };
    // SAFETY: the spawned slot owns a connected socket.
    let netconn = unsafe { (*client).netconnection.cast() };
    // SAFETY: query this live connection before considering protocol limits.
    let link = unsafe { NET_MaxUnreliableMessage(netconn) };
    // SAFETY: the socket stays live and the server owns the selector.
    let remote = if unsafe { NET_IsLocalConnection(netconn) } == 0 {
        // SAFETY: read the negotiated protocol only for a remote peer.
        Some(unsafe { SV_MaxDatagram() })
    } else {
        None
    };
    // SAFETY: the registered cap belongs to the server thread.
    let wire = delta::wire_limit(link, remote, unsafe { sv_maxdatagram.integer });
    // SAFETY: wire is at most the link limit; buf lives until send returns.
    unsafe { SZ_Init(&mut msg, buf.as_mut_ptr(), wire) };
    msg.name = c"client datagram".as_ptr();

    // SAFETY: the header now refers to our stack storage; sample server
    // time and the player's edict in order after the preceding writes.
    let edict = unsafe {
        MSG_WriteByte(&mut msg, SVC_TIME);
        MSG_WriteFloat(&mut msg, sv.time as f32);
        (*client).edict
    };
    // SAFETY: the current spawned slot owns this player and its caches.
    unsafe { SV_WriteClientdataToMessage(client, edict, &mut msg) };

    // SAFETY: the two staged messages live separately from the stack buffer.
    let (broadcast, private) = unsafe { (&raw mut sv.map.datagram, &raw mut (*client).datagram) };
    // SAFETY: both initialized message headers are readable before deltas.
    msg.maxsize = unsafe { delta::entity_budget(wire, (*broadcast).cursize, (*private).cursize) };
    // SAFETY: the reduced limit never enlarges the stack allocation.
    unsafe { SV_PrepareClientEntities(client, edict, &mut msg) };
    msg.maxsize = wire;

    // H2 requires a spare byte. The private record can fit even when the
    // broadcast didn't, so consider each against the updated size.
    for source in [broadcast, private] {
        // SAFETY: re-read each live header after the previous append.
        if msg.cursize + unsafe { (*source).cursize } < msg.maxsize {
            // SAFETY: staged bytes cannot overlap the local datagram.
            unsafe { sv_clientdata::append(&mut msg, source) };
        }
    }
    // SAFETY: consume the slot's staging buffer even if its data didn't fit.
    unsafe { SZ_Clear(private) };
    // SAFETY: synchronous send; neither the header nor its bytes escape.
    if unsafe { NET_SendUnreliableMessage(netconn, &mut msg) } == -1 {
        // SAFETY: host_client still identifies this connection.
        unsafe { drop_client(1) }?;
        return Ok(false);
    }
    Ok(true)
}

/// SV_UpdateToReliableMessages: frag changes and the server's reliable
/// datagram, onto every active client's reliable stream.
///
/// # Safety
/// The server thread owns a stable slot array. Every slot has a player
/// edict; active slots have initialized messages separate from staging.
unsafe fn update_to_reliable_messages() {
    // SAFETY: these globals describe the same allocation for the entire pass.
    let (maxclients, clients) = unsafe { (svs.maxclients, svs.clients) };
    let recipients = || {
        (0..maxclients).filter_map(|j| {
            // SAFETY: bounded by the slot count. Recheck activity for each
            // recipient instead of borrowing a slice across message writes.
            unsafe {
                let client = clients.add(j as usize);
                ((*client).active != 0).then_some((client, &raw mut (*client).message))
            }
        })
    };

    for i in 0..maxclients {
        // SAFETY: the server thread selects each live slot in turn.
        let (hc, ent) = unsafe {
            let hc = clients.add(i as usize);
            host_client = hc;
            (hc, (*hc).edict)
        };
        // SAFETY: cache and edict belong to the slot. Only initialized
        // recipient messages are yielded, one at a time.
        unsafe {
            sv_clientdata::update_frags(
                SVC_UPDATEFRAGS, i,
                || &raw mut (*hc).old_frags,
                || (*ent).v.frags,
                recipients().map(|(_, msg)| msg),
                |_| {},
            );
        }
    }
    // SAFETY: the server staging buffer is disjoint from each client stream.
    unsafe { sv_clientdata::distribute(&raw mut sv.map.reliable_datagram, recipients(), |_| {}) };
}

/// SV_SendNop: a nop keepalive that neither trashes nor sends the
/// accumulated client message buffer.
///
/// # Safety
/// `client` is the current connected slot, with storage retained after a
/// successful drop. The socket consumes the stack message synchronously.
unsafe fn send_nop(client: *mut ServerClient) -> crate::vm_callback::VmResult<()> {
    let mut buf = [0u8; 4];
    // SAFETY: zero is a valid empty header, initialized below with buf.
    let mut msg: SizeBufC = unsafe { core::mem::zeroed() };
    // SAFETY: the local storage outlives the header's single byte and send.
    unsafe {
        SZ_Init(&mut msg, buf.as_mut_ptr(), buf.len() as c_int);
        MSG_WriteChar(&mut msg, SVC_NOP);
    }
    // SAFETY: the slot's socket consumes this message before returning.
    if unsafe { NET_SendUnreliableMessage((*client).netconnection.cast(), &mut msg) } == -1 {
        // SAFETY: this slot is still the host's current client.
        unsafe { drop_client(1) }?;
    }
    // SAFETY: the slot survives a successful drop, but not necessarily
    // a failed callback (which returned early above).
    unsafe { (*client).last_message = realtime };
    Ok(())
}

/// # Safety
/// `hc` is the current active slot. The server thread retains slot and
/// message storage even after a successful drop; sends are synchronous.
unsafe fn send_reliable(hc: *mut ServerClient) -> crate::vm_callback::VmResult<()> {
    // SAFETY: the live slot owns this initialized message.
    let msg = unsafe { &raw mut (*hc).message };
    // SAFETY: the header is live before any socket or drop callbacks.
    if unsafe { (*msg).overflowed != 0 } {
        // SAFETY: disconnect the current client before clearing its flag.
        unsafe { drop_client(1) }?;
        // SAFETY: only a successful drop returns to this stable slot.
        unsafe { (*msg).overflowed = 0 };
        return Ok(());
    }
    // SAFETY: both fields are part of the slot's current reliable state.
    if unsafe { (*msg).cursize == 0 && (*hc).dropasap == 0 } {
        return Ok(());
    }
    // SAFETY: the active slot has a connected socket.
    let netconn = unsafe { (*hc).netconnection.cast() };
    // SAFETY: the socket remains live until a disconnect.
    if unsafe { NET_CanSendMessage(netconn) } == 0 {
        return Ok(());
    }
    // SAFETY: recheck the slot after the readiness callback.
    if unsafe { (*hc).dropasap != 0 } {
        // SAFETY: level transition; run disconnect for the current slot.
        return unsafe { drop_client(0) };
    }
    // A remote client may have a smaller receiveMessage[] than the host.
    // SAFETY: query this live socket, then inspect the post-query message.
    if unsafe { NET_IsLocalConnection(netconn) == 0 && (*msg).cursize > SV_MaxReliableMessage() } {
        // SAFETY: the slot's name is terminated; sizes and protocol are
        // C ints matching the diagnostic's variadic format.
        unsafe {
            CON_Printf(
                crate::server_client_h2::PRINT_NORMAL,
                c"%s: %d byte reliable message exceeds the %d byte limit of protocol %i; dropping %s\n".as_ptr(),
                c"SV_SendClientMessages".as_ptr(),
                (*msg).cursize,
                SV_MaxReliableMessage(),
                sv_protocol,
                (&raw const (*hc).name).cast::<c_char>(),
            );
        }
        // SAFETY: drop the current client rather than overrun its receiver.
        return unsafe { drop_client(1) };
    }
    // SAFETY: the slot and its message outlive the synchronous socket call.
    if unsafe { NET_SendMessage(netconn, msg) } == -1 {
        // SAFETY: disconnect the current client before resetting state.
        unsafe { drop_client(1) }?;
    }
    // SAFETY: no failed callback reached here; the slot still exists even
    // if it was disconnected. Match C's reset order.
    unsafe {
        SZ_Clear(msg);
        (*hc).last_message = realtime;
        (*hc).sendsignon = 0;
    }
    Ok(())
}

crate::vm_export!(SV_SendClientMessages, SV_TrySendClientMessages, send_client_messages());
/// SV_SendClientMessages: the per-frame server-to-client pass.  Frags and
/// the reliable datagram first, then each active client: a full datagram
/// for the spawned, a signon buffer or a nop keepalive for the rest, then
/// the reliable stream -- dropped outright when it overflows or outgrows
/// the protocol -- and finally the muzzle-flash clear.
///
/// # Safety
/// Run once per server frame on the owning thread. The slot array remains
/// allocated through successful disconnects. Player edicts, VM state, map
/// buffers and active sockets must be live for the corresponding operations.
unsafe fn send_client_messages() -> crate::vm_callback::VmResult<()> {
    // SAFETY: the server has installed this frame's clients and staging data.
    unsafe { update_to_reliable_messages() };
    // SAFETY: snapshot the live array after the reliable-update pass.
    let (maxclients, clients) = unsafe { (svs.maxclients, svs.clients) };
    for i in 0..maxclients {
        // SAFETY: the array is stable and the server owns the loop cursor.
        let hc = unsafe {
            let hc = clients.add(i as usize);
            host_client = hc;
            hc
        };
        // SAFETY: the cursor points to the current allocated slot.
        if unsafe { (*hc).active == 0 } {
            continue;
        }
        // SAFETY: inspect signon state only on active slots.
        if unsafe { (*hc).spawned != 0 } {
            // SAFETY: the current spawned slot has a live player and socket.
            if !unsafe { send_client_datagram(hc) }? {
                continue;
            }
        } else {
            // One signon buffer per reliable message. Never stack a second
            // on top of a queued buffer, name change or colour update.
            // SAFETY: this signing-on slot has an initialized reliable stream.
            if unsafe { (*hc).signon_buffer >= 0 && (*hc).message.cursize == 0 } {
                // SAFETY: a pending signon page exists for this live slot.
                unsafe { SV_SendSignonBuffer(hc) };
            }
            // SAFETY: the signon writer can change this flag; read it anew.
            if unsafe { (*hc).sendsignon == 0 } {
                // SAFETY: the server thread owns the clock and slot timestamp.
                if unsafe { realtime - (*hc).last_message > 5.0 } {
                    // SAFETY: this connected slot is still host_client.
                    unsafe { send_nop(hc) }?;
                }
                continue;
            }
        }
        // SAFETY: the slot is still connected and selected for this send.
        unsafe { send_reliable(hc) }?;
    }
    // SAFETY: the C loop leaves its cursor one past the stable array.
    unsafe { host_client = svs.clients.add(maxclients as usize) };
    // SAFETY: the map is still installed; failed disconnects returned early.
    unsafe { SV_CleanupEnts() };
    Ok(())
}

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

use crate::sv_settings_h2::{info_mask, info_mask2, sv_datagram_dropped, sv_maxdatagram};
use crate::server_client_h2::{host_client, sv, sv_protocol, svs, ServerClient};
use crate::edict_h2::Edict;
use core::ffi::{c_char, c_int, c_uint, c_void};

use crate::msg_io::{
    MSG_WriteByte, MSG_WriteChar, MSG_WriteCoord, MSG_WriteFloat,
    MSG_WriteLong, MSG_WriteShort, MSG_WriteString,
};
use crate::sizebuf::{SZ_Clear, SZ_Init, SZ_Write, SizeBufC};
use crate::sv_main_ents::{SV_CleanupEnts, SV_PrepareClientEntities};
use crate::server_client_h2::{PROTOCOL_RAVEN_111, PROTOCOL_UH2_114};
use crate::net_loop_h2::{MAX_DATAGRAM_OLD, NET_MAXMESSAGE};
use crate::sv_main_sound::{js_protocol19, SV_MaxDatagram, SV_MaxReliableMessage};
use crate::server_client_h2::write_angle;
use crate::c_cast::cvt_c;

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

const SC1_HEALTH: c_int = 1 << 0;
const SC1_LEVEL: c_int = 1 << 1;
const SC1_INTELLIGENCE: c_int = 1 << 2;
const SC1_WISDOM: c_int = 1 << 3;
const SC1_STRENGTH: c_int = 1 << 4;
const SC1_DEXTERITY: c_int = 1 << 5;
const SC1_WEAPON: c_int = 1 << 6;
const SC1_BLUEMANA: c_int = 1 << 7;
const SC1_GREENMANA: c_int = 1 << 8;
const SC1_EXPERIENCE: c_int = 1 << 9;
const SC1_ARTIFACT_ACTIVE: c_int = 1 << 25;
const SC1_ARTIFACT_LOW: c_int = 1 << 26;
const SC1_MOVETYPE: c_int = 1 << 27;
const SC1_CAMERAMODE: c_int = 1 << 28;
const SC1_HASTED: c_int = 1 << 29;
const SC1_INVENTORY: c_int = 1 << 30;
const SC1_RINGS_ACTIVE: c_int = 1 << 31;

const SC2_RINGS_LOW: c_int = 1 << 0;
const SC2_AMULET: c_int = 1 << 1;
const SC2_BRACER: c_int = 1 << 2;
const SC2_BREASTPLATE: c_int = 1 << 3;
const SC2_HELMET: c_int = 1 << 4;
const SC2_FLIGHT_T: c_int = 1 << 5;
const SC2_WATER_T: c_int = 1 << 6;
const SC2_TURNING_T: c_int = 1 << 7;
const SC2_REGEN_T: c_int = 1 << 8;
const SC2_HASTE_T: c_int = 1 << 9;
const SC2_TOME_T: c_int = 1 << 10;
const SC2_PUZZLE1: c_int = 1 << 11;
const SC2_PUZZLE2: c_int = 1 << 12;
const SC2_PUZZLE3: c_int = 1 << 13;
const SC2_PUZZLE4: c_int = 1 << 14;
const SC2_PUZZLE5: c_int = 1 << 15;
const SC2_PUZZLE6: c_int = 1 << 16;
const SC2_PUZZLE7: c_int = 1 << 17;
const SC2_PUZZLE8: c_int = 1 << 18;
const SC2_MAXHEALTH: c_int = 1 << 19;
const SC2_MAXMANA: c_int = 1 << 20;
const SC2_FLAGS: c_int = 1 << 21;
const SC2_OBJ: c_int = 1 << 22;
const SC2_OBJ2: c_int = 1 << 23;

const FL_ONGROUND: c_int = 512;

// SC1 bits 10 through 24 correspond to extended inventory IDs 1 through 15.
const fn artifact_bit(id: c_int) -> c_int {
    1 << (9 + id)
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
#[no_mangle]
pub unsafe extern "C" fn SV_ClearDatagram() {
    SZ_Clear(&raw mut sv.map.datagram);
    sv_datagram_dropped = 0;
}

/// SV_WriteClientdataToMessage: the per-client delta block -- damage,
/// setangle, the SU_* view/weapon deltas -- to `msg`, and the inventory
/// block -- the SC1_*/SC2_* stats and the extended-inventory pages -- to
/// `host_client->message`, the reliable stream.  The split is the C's:
/// `client` is the parameter the damage/clientdata half reads and whose
/// `old_v` the end memcpy refreshes; `host_client` is the global the
/// inventory half reads and writes.  At the only call site they are the
/// same client.
#[no_mangle]
pub unsafe extern "C" fn SV_WriteClientdataToMessage(
    client: *mut ServerClient,
    ent: *mut Edict,
    msg: *mut SizeBufC,
) {
    let old_v = &raw mut (*client).old_v;
    // host_client, the global this half of the function is written against.
    let hc = host_client;
    let hc_old_v = &raw const (*hc).old_v;
    let hc_msg = &raw mut (*hc).message;
    let ex = (*hc).ex_inventory;

    //
    // send a damage message
    //
    if (*ent).v.dmg_take != 0.0 || (*ent).v.dmg_save != 0.0 {
        // PROG_TO_EDICT: a pure byte offset from sv.edicts (progs.h).
        let other = sv.map.edicts.byte_offset((*ent).v.dmg_inflictor as isize);
        MSG_WriteByte(msg, SVC_DAMAGE);
        MSG_WriteByte(msg, cvt_c((*ent).v.dmg_save));
        MSG_WriteByte(msg, cvt_c((*ent).v.dmg_take));
        for i in 0..3 {
            let o = (*other).v.origin[i];
            let mn = (*other).v.mins[i];
            let mx = (*other).v.maxs[i];
            MSG_WriteCoord(msg, crate::sv_center::center_axis(o, mn, mx));
        }
        (*ent).v.dmg_take = 0.0;
        (*ent).v.dmg_save = 0.0;
    }

    //
    // send the current viewpos offset from the view entity
    //
    SV_SetIdealPitch(); // how much to look up / down ideally

    // a fixangle might get lost in a dropped packet.  Oh well.
    if (*ent).v.fixangle != 0.0 {
        MSG_WriteByte(msg, SVC_SETANGLE);
        let js = js_protocol19();
        for i in 0..3 {
            write_angle(msg, (*ent).v.angles[i as usize], js);
        }
        (*ent).v.fixangle = 0.0;
    }

    let mut bits: c_int = 0;

    if (*client).send_all_v != 0 {
        bits = SU_VIEWHEIGHT
            | SU_IDEALPITCH
            | SU_IDEALROLL
            | SU_VELOCITY1
            | (SU_VELOCITY1 << 1)
            | (SU_VELOCITY1 << 2)
            | SU_PUNCH1
            | (SU_PUNCH1 << 1)
            | (SU_PUNCH1 << 2)
            | SU_WEAPONFRAME
            | SU_ARMOR
            | SU_WEAPON;
    } else {
        if (*ent).v.view_ofs[2] != (*old_v).view_ofs[2] {
            bits |= SU_VIEWHEIGHT;
        }
        if (*ent).v.idealpitch != (*old_v).idealpitch {
            bits |= SU_IDEALPITCH;
        }
        if (*ent).v.idealroll != (*old_v).idealroll {
            bits |= SU_IDEALROLL;
        }
        for i in 0..3 {
            let i = i as usize;
            if (*ent).v.punchangle[i] != (*old_v).punchangle[i] {
                bits |= SU_PUNCH1 << i as c_int;
            }
            if (*ent).v.velocity[i] != (*old_v).velocity[i] {
                bits |= SU_VELOCITY1 << i as c_int;
            }
        }
        if (*ent).v.weaponframe != (*old_v).weaponframe {
            bits |= SU_WEAPONFRAME;
        }
        if (*ent).v.armorvalue != (*old_v).armorvalue {
            bits |= SU_ARMOR;
        }
        // weaponmodel is an int field: compared as ints, not floats.
        if (*ent).v.weaponmodel != (*old_v).weaponmodel {
            bits |= SU_WEAPON;
        }
    }

    // send the data

    //fjm: this wasn't in here b4, and the centerview command requires it.
    if cvt_c((*ent).v.flags) & FL_ONGROUND != 0 {
        bits |= SU_ONGROUND;
    }

    NEXT_COUNT += 1;
    if NEXT_COUNT >= 3 {
        NEXT_COUNT = 0;
        NEXT_UPDATE += 1;
        if NEXT_UPDATE > 11 {
            NEXT_UPDATE = 0;
        }
        match NEXT_UPDATE {
            0 => bits |= SU_VIEWHEIGHT,
            1 => bits |= SU_IDEALPITCH,
            2 => bits |= SU_IDEALROLL,
            3 => bits |= SU_VELOCITY1,
            4 => bits |= SU_VELOCITY1 << 1,
            5 => bits |= SU_VELOCITY1 << 2,
            6 => bits |= SU_PUNCH1,
            7 => bits |= SU_PUNCH1 << 1,
            8 => bits |= SU_PUNCH1 << 2,
            9 => bits |= SU_WEAPONFRAME,
            10 => bits |= SU_ARMOR,
            _ => bits |= SU_WEAPON,
        }
    }

    MSG_WriteByte(msg, SVC_CLIENTDATA);
    MSG_WriteShort(msg, bits);

    if bits & SU_VIEWHEIGHT != 0 {
        MSG_WriteChar(msg, cvt_c((*ent).v.view_ofs[2]));
    }
    if bits & SU_IDEALPITCH != 0 {
        MSG_WriteChar(msg, cvt_c((*ent).v.idealpitch));
    }
    if bits & SU_IDEALROLL != 0 {
        MSG_WriteChar(msg, cvt_c((*ent).v.idealroll));
    }
    for i in 0..3 {
        let i = i as usize;
        if bits & (SU_PUNCH1 << i as c_int) != 0 {
            MSG_WriteChar(msg, cvt_c((*ent).v.punchangle[i]));
        }
        if bits & (SU_VELOCITY1 << i as c_int) != 0 {
            MSG_WriteChar(msg, cvt_c((*ent).v.velocity[i] / 16.0));
        }
    }
    if bits & SU_WEAPONFRAME != 0 {
        MSG_WriteByte(msg, cvt_c((*ent).v.weaponframe));
    }
    if bits & SU_ARMOR != 0 {
        MSG_WriteByte(msg, cvt_c((*ent).v.armorvalue));
    }
    if bits & SU_WEAPON != 0 {
        MSG_WriteShort(msg, SV_ModelIndex(PR_GetString((*ent).v.weaponmodel)));
    }

    // The inventory half: host_client's old_v, host_client's message.
    let (mut sc1, mut sc2, mut sc3, mut sc4): (c_int, c_int, c_int, c_int);
    if (*hc).send_all_v != 0 {
        sc1 = -1;
        sc2 = -1;
        (*hc).send_all_v = 0;
        sc3 = 0;
        sc4 = 0;
    } else {
        sc1 = 0;
        sc2 = 0;
        if sv_protocol >= PROTOCOL_UH2_114 {
            sc3 = (*ex).changed_items;
            sc4 = (*ex).new_items;
        } else {
            sc3 = 0;
            sc4 = 0;
        }

        // One comparison per stat, against host_client's old_v.  The
        // macro keeps the sixty-odd lines from drifting; cameramode is
        // the int field among them.
        macro_rules! sc {
            ($acc:ident, $field:ident, $bit:expr) => {
                if (*ent).v.$field != (*hc_old_v).$field {
                    $acc |= $bit;
                }
            };
        }
        sc!(sc1, health, SC1_HEALTH);
        sc!(sc1, level, SC1_LEVEL);
        sc!(sc1, intelligence, SC1_INTELLIGENCE);
        sc!(sc1, wisdom, SC1_WISDOM);
        sc!(sc1, strength, SC1_STRENGTH);
        sc!(sc1, dexterity, SC1_DEXTERITY);
        sc!(sc1, weapon, SC1_WEAPON);
        sc!(sc1, bluemana, SC1_BLUEMANA);
        sc!(sc1, greenmana, SC1_GREENMANA);
        sc!(sc1, experience, SC1_EXPERIENCE);
        macro_rules! diff_count {
            ($bit:ident, $field:ident, $id:literal) => {
                sc!(sc1, $field, artifact_bit($id));
            };
        }
        crate::sv_artifacts::artifact_counts!(diff_count);
        sc!(sc1, artifact_active, SC1_ARTIFACT_ACTIVE);
        sc!(sc1, artifact_low, SC1_ARTIFACT_LOW);
        sc!(sc1, movetype, SC1_MOVETYPE);
        if (*ent).v.cameramode != (*hc_old_v).cameramode {
            sc1 |= SC1_CAMERAMODE;
        }
        sc!(sc1, hasted, SC1_HASTED);
        sc!(sc1, inventory, SC1_INVENTORY);
        sc!(sc1, rings_active, SC1_RINGS_ACTIVE);
        sc!(sc2, rings_low, SC2_RINGS_LOW);
        sc!(sc2, armor_amulet, SC2_AMULET);
        sc!(sc2, armor_bracer, SC2_BRACER);
        sc!(sc2, armor_breastplate, SC2_BREASTPLATE);
        sc!(sc2, armor_helmet, SC2_HELMET);
        sc!(sc2, ring_flight, SC2_FLIGHT_T);
        sc!(sc2, ring_water, SC2_WATER_T);
        sc!(sc2, ring_turning, SC2_TURNING_T);
        sc!(sc2, ring_regeneration, SC2_REGEN_T);
        sc!(sc2, haste_time, SC2_HASTE_T);
        sc!(sc2, tome_time, SC2_TOME_T);
        // puzzle_inv* are string_t (int): compared as ints, not floats.
        sc!(sc2, puzzle_inv1, SC2_PUZZLE1);
        sc!(sc2, puzzle_inv2, SC2_PUZZLE2);
        sc!(sc2, puzzle_inv3, SC2_PUZZLE3);
        sc!(sc2, puzzle_inv4, SC2_PUZZLE4);
        sc!(sc2, puzzle_inv5, SC2_PUZZLE5);
        sc!(sc2, puzzle_inv6, SC2_PUZZLE6);
        sc!(sc2, puzzle_inv7, SC2_PUZZLE7);
        sc!(sc2, puzzle_inv8, SC2_PUZZLE8);
        sc!(sc2, max_health, SC2_MAXHEALTH);
        sc!(sc2, max_mana, SC2_MAXMANA);
        sc!(sc2, flags, SC2_FLAGS);

        // mission pack, objectives.  info_mask is the file-scope global;
        // client->info_mask is the parameter's.
        if sv_protocol > PROTOCOL_RAVEN_111 {
            if info_mask != (*client).info_mask {
                sc2 |= SC2_OBJ;
            }
            if info_mask2 != (*client).info_mask2 {
                sc2 |= SC2_OBJ2;
            }
        }
    }

    // The C's `goto end': no inventory traffic, but old_v still refreshes.
    if sc1 != 0 || sc2 != 0 || sc3 != 0 || sc4 != 0 {
        MSG_WriteByte(hc_msg, SVC_UPDATE_INV);
        // The C's `byte test': which sc bytes are non-zero, as a mask.
        // sc1/sc2 as u32 so the 0xff000000 test is well-defined.
        let sc1u = sc1 as u32;
        let sc2u = sc2 as u32;
        let mut test: c_int = 0;
        if sc1u & 0x000000ff != 0 {
            test |= 1;
        }
        if sc1u & 0x0000ff00 != 0 {
            test |= 2;
        }
        if sc1u & 0x00ff0000 != 0 {
            test |= 4;
        }
        if sc1u & 0xff000000 != 0 {
            test |= 8;
        }
        if sc2u & 0x000000ff != 0 {
            test |= 16;
        }
        if sc2u & 0x0000ff00 != 0 {
            test |= 32;
        }
        if sc2u & 0x00ff0000 != 0 {
            test |= 64;
        }
        if sc2u & 0xff000000 != 0 {
            test |= 128;
        }

        MSG_WriteByte(hc_msg, test);

        if test & 1 != 0 {
            MSG_WriteByte(hc_msg, sc1 & 0xff);
        }
        if test & 2 != 0 {
            MSG_WriteByte(hc_msg, (sc1 >> 8) & 0xff);
        }
        if test & 4 != 0 {
            MSG_WriteByte(hc_msg, (sc1 >> 16) & 0xff);
        }
        if test & 8 != 0 {
            MSG_WriteByte(hc_msg, (sc1 >> 24) & 0xff);
        }
        if test & 16 != 0 {
            MSG_WriteByte(hc_msg, sc2 & 0xff);
        }
        if test & 32 != 0 {
            MSG_WriteByte(hc_msg, (sc2 >> 8) & 0xff);
        }
        if test & 64 != 0 {
            MSG_WriteByte(hc_msg, (sc2 >> 16) & 0xff);
        }
        if test & 128 != 0 {
            MSG_WriteByte(hc_msg, (sc2 >> 24) & 0xff);
        }

        macro_rules! wbyte {
            ($acc:ident, $bit:ident, $field:ident) => {
                if $acc & $bit != 0 {
                    MSG_WriteByte(hc_msg, cvt_c((*ent).v.$field));
                }
            };
        }
        if sc1 & SC1_HEALTH != 0 {
            MSG_WriteShort(hc_msg, cvt_c((*ent).v.health));
        }
        wbyte!(sc1, SC1_LEVEL, level);
        wbyte!(sc1, SC1_INTELLIGENCE, intelligence);
        wbyte!(sc1, SC1_WISDOM, wisdom);
        wbyte!(sc1, SC1_STRENGTH, strength);
        wbyte!(sc1, SC1_DEXTERITY, dexterity);
        wbyte!(sc1, SC1_WEAPON, weapon);
        wbyte!(sc1, SC1_BLUEMANA, bluemana);
        wbyte!(sc1, SC1_GREENMANA, greenmana);
        if sc1 & SC1_EXPERIENCE != 0 {
            MSG_WriteLong(hc_msg, cvt_c((*ent).v.experience));
        }
        // The fifteen artifact counts, each also refreshing the
        // extended-inventory page the client renders from.
        macro_rules! cnt {
            ($bit:ident, $field:ident, $id:expr) => {
                if sc1 & artifact_bit($id) != 0 {
                    let n = cvt_c((*ent).v.$field);
                    MSG_WriteByte(hc_msg, n);
                    INV_UpdateExItem(ex, $id, n, 0);
                }
            };
        }
        crate::sv_artifacts::artifact_counts!(cnt);
        if sc1 & SC1_ARTIFACT_ACTIVE != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.artifact_active);
        }
        if sc1 & SC1_ARTIFACT_LOW != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.artifact_low);
        }
        wbyte!(sc1, SC1_MOVETYPE, movetype);
        if sc1 & SC1_CAMERAMODE != 0 {
            MSG_WriteByte(hc_msg, (*ent).v.cameramode);
        }
        if sc1 & SC1_HASTED != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.hasted);
        }
        wbyte!(sc1, SC1_INVENTORY, inventory);
        if sc1 & SC1_RINGS_ACTIVE != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.rings_active);
        }

        if sc2 & SC2_RINGS_LOW != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.rings_low);
        }
        wbyte!(sc2, SC2_AMULET, armor_amulet);
        wbyte!(sc2, SC2_BRACER, armor_bracer);
        wbyte!(sc2, SC2_BREASTPLATE, armor_breastplate);
        wbyte!(sc2, SC2_HELMET, armor_helmet);
        wbyte!(sc2, SC2_FLIGHT_T, ring_flight);
        wbyte!(sc2, SC2_WATER_T, ring_water);
        wbyte!(sc2, SC2_TURNING_T, ring_turning);
        wbyte!(sc2, SC2_REGEN_T, ring_regeneration);
        if sc2 & SC2_HASTE_T != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.haste_time);
        }
        if sc2 & SC2_TOME_T != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.tome_time);
        }
        macro_rules! puzzle {
            ($bit:ident, $field:ident) => {
                if sc2 & $bit != 0 {
                    MSG_WriteString(hc_msg, PR_GetString((*ent).v.$field));
                }
            };
        }
        puzzle!(SC2_PUZZLE1, puzzle_inv1);
        puzzle!(SC2_PUZZLE2, puzzle_inv2);
        puzzle!(SC2_PUZZLE3, puzzle_inv3);
        puzzle!(SC2_PUZZLE4, puzzle_inv4);
        puzzle!(SC2_PUZZLE5, puzzle_inv5);
        puzzle!(SC2_PUZZLE6, puzzle_inv6);
        puzzle!(SC2_PUZZLE7, puzzle_inv7);
        puzzle!(SC2_PUZZLE8, puzzle_inv8);
        if sc2 & SC2_MAXHEALTH != 0 {
            MSG_WriteShort(hc_msg, cvt_c((*ent).v.max_health));
        }
        wbyte!(sc2, SC2_MAXMANA, max_mana);
        if sc2 & SC2_FLAGS != 0 {
            MSG_WriteFloat(hc_msg, (*ent).v.flags);
        }

        // mission pack, objectives.  client->info_mask is the parameter's.
        if sv_protocol > PROTOCOL_RAVEN_111 {
            if sc2 & SC2_OBJ != 0 {
                MSG_WriteLong(hc_msg, info_mask as c_int);
                (*client).info_mask = info_mask;
            }
            if sc2 & SC2_OBJ2 != 0 {
                MSG_WriteLong(hc_msg, info_mask2 as c_int);
                (*client).info_mask2 = info_mask2;
            }
        }

        // extended inventory.  The page loop zeroes each page's change
        // flags after writing it; a page with a next page always sends
        // its test byte, even when nothing changed.
        if sv_protocol >= PROTOCOL_UH2_114 {
            let mut page = ex;
            while !page.is_null() {
                sc3 = (*page).changed_items;
                sc4 = (*page).new_items;
                let sc3u = sc3 as u32;

                test = 0;
                if sc3u & 0x000000ff != 0 {
                    test |= 1;
                }
                if sc3u & 0x0000ff00 != 0 {
                    test |= 2;
                }
                if sc3u & 0x00ff0000 != 0 {
                    test |= 4;
                }
                if sc3u & 0xff000000 != 0 {
                    test |= 8;
                }
                if !(*page).next.is_null() {
                    test |= 16;
                }

                MSG_WriteByte(hc_msg, test);

                if test != 0 {
                    if test & 1 != 0 {
                        MSG_WriteByte(hc_msg, sc3 & 0xff);
                    }
                    if test & 2 != 0 {
                        MSG_WriteByte(hc_msg, (sc3 >> 8) & 0xff);
                    }
                    if test & 4 != 0 {
                        MSG_WriteByte(hc_msg, (sc3 >> 16) & 0xff);
                    }
                    if test & 8 != 0 {
                        MSG_WriteByte(hc_msg, (sc3 >> 24) & 0xff);
                    }

                    for i in 0..u32::BITS {
                        if sc3u & (1u32 << i) != 0 {
                            let count = (*page).item_cnt[i as usize];
                            let newbit = if (sc4 as u32) & (1u32 << i) != 0 {
                                128
                            } else {
                                0
                            };
                            MSG_WriteByte(hc_msg, count + newbit);
                            if (sc4 as u32) & (1u32 << i) != 0 {
                                MSG_WriteByte(hc_msg, (*page).item_id[i as usize]);
                            }
                        }
                    }

                    (*page).changed_items = 0;
                    (*page).new_items = 0;
                }

                page = (*page).next;
            }
        }
    }

    // end: old_v is the parameter client's, refreshed every call.
    core::ptr::copy_nonoverlapping(&raw const (*ent).v, old_v, 1);
}

/// SV_SendClientDatagram: one client's unreliable datagram for this frame.
/// Built into a stack buffer but sized to `wire` -- what the connection can
/// actually carry. Datagram_SendUnreliableMessage rejects payloads larger
/// than MAX_DATAGRAM; the entity section sheds worst-priority-first to fit.
unsafe fn send_client_datagram(client: *mut ServerClient) -> crate::vm_callback::VmResult<bool> {
    let mut buf = [0u8; NET_MAXMESSAGE];
    // SZ_Init memsets the header itself.
    let mut msg: SizeBufC = core::mem::zeroed();

    let netconn = (*client).netconnection.cast();
    let mut wire = NET_MaxUnreliableMessage(netconn);

    // ...and no larger than the negotiated protocol lets this client
    // receive.  Skipped for a local connection: both ends are this process,
    // so there is no other build's buffer to fit inside and single player
    // keeps the full entity budget whatever sv_protocol says.
    if NET_IsLocalConnection(netconn) == 0 {
        let max = SV_MaxDatagram();
        if wire > max {
            wire = max;
        }
    }

    // ...and no larger than sv_maxdatagram, when set (GitHub #82).
    let cap0 = sv_maxdatagram.integer;
    if cap0 > 0 {
        let mut cap = cap0;
        if cap < MAX_DATAGRAM_OLD as c_int {
            cap = MAX_DATAGRAM_OLD as c_int;
        }
        if wire > cap {
            wire = cap;
        }
    }

    SZ_Init(&mut msg, buf.as_mut_ptr(), wire);
    msg.name = c"client datagram".as_ptr();

    MSG_WriteByte(&mut msg, SVC_TIME);
    MSG_WriteFloat(&mut msg, sv.time as f32);

    // add the client specific data to the datagram
    let edict = (*client).edict;
    SV_WriteClientdataToMessage(client, edict, &mut msg);

    // Hold room for the two datagrams appended below before handing the
    // rest to the entity deltas.  Entity state is re-sent every frame and
    // survives being shed; a temp entity or a sound is sent once and is
    // simply gone if it does not fit.  Never squeeze the entity section
    // below half, though: QC that keeps sv.datagram permanently full would
    // otherwise freeze the visible world rather than lose an effect.
    let sv_datagram = &raw mut sv.map.datagram;
    let client_datagram = &raw mut (*client).datagram;
    let mut pending = (*sv_datagram).cursize + (*client_datagram).cursize;
    if pending > wire / 2 {
        pending = wire / 2;
    }
    msg.maxsize = wire - pending;

    SV_PrepareClientEntities(client, edict, &mut msg);

    msg.maxsize = wire;

    // copy the server datagram if there is space
    if msg.cursize + (*sv_datagram).cursize < msg.maxsize {
        SZ_Write(
            &mut msg,
            (*sv_datagram).data as *const c_void,
            (*sv_datagram).cursize,
        );
    }
    if msg.cursize + (*client_datagram).cursize < msg.maxsize {
        SZ_Write(
            &mut msg,
            (*client_datagram).data as *const c_void,
            (*client_datagram).cursize,
        );
    }
    SZ_Clear(client_datagram);

    // dev_stats.packetsize: not written; see DEPARTURES above.

    // send the datagram
    if NET_SendUnreliableMessage(netconn, &mut msg) == -1 {
        drop_client(1)?; // if the message couldn't send, kick off
        return Ok(false);
    }
    Ok(true)
}

/// SV_UpdateToReliableMessages: frag changes and the server's reliable
/// datagram, onto every active client's reliable stream.
unsafe fn update_to_reliable_messages() {
    let maxclients = svs.maxclients;
    let clients = svs.clients;

    // check for changes to be sent over the reliable streams
    let mut i: c_int = 0;
    while i < maxclients {
        let hc = clients.add(i as usize);
        host_client = hc;
        let ent = (*hc).edict;
        // int != float: the int widens, as C's usual arithmetic
        // conversions do it.
        if (*hc).old_frags as f32 != (*ent).v.frags {
            let mut j: c_int = 0;
            while j < maxclients {
                let client = clients.add(j as usize);
                if (*client).active != 0 {
                    let cmsg = &raw mut (*client).message;
                    MSG_WriteByte(cmsg, SVC_UPDATEFRAGS);
                    MSG_WriteByte(cmsg, i);
                    MSG_WriteShort(cmsg, cvt_c((*ent).v.frags));
                }
                j += 1;
            }
            (*hc).old_frags = cvt_c((*ent).v.frags);
        }
        i += 1;
    }

    let mut j: c_int = 0;
    while j < maxclients {
        let client = clients.add(j as usize);
        if (*client).active != 0 {
            let rel = &raw mut sv.map.reliable_datagram;
            SZ_Write(
                &raw mut (*client).message,
                (*rel).data as *const c_void,
                (*rel).cursize,
            );
        }
        j += 1;
    }
    SZ_Clear(&raw mut sv.map.reliable_datagram);
}

/// SV_SendNop: a nop keepalive that neither trashes nor sends the
/// accumulated client message buffer.
unsafe fn send_nop(client: *mut ServerClient) -> crate::vm_callback::VmResult<()> {
    let mut buf = [0u8; 4];
    let mut msg: SizeBufC = core::mem::zeroed();

    SZ_Init(&mut msg, buf.as_mut_ptr(), buf.len() as c_int);

    MSG_WriteChar(&mut msg, SVC_NOP);

    if NET_SendUnreliableMessage((*client).netconnection.cast(), &mut msg) == -1 {
        drop_client(1)?; // if the message couldn't send, kick off
    }
    (*client).last_message = realtime;
    Ok(())
}

crate::vm_export!(SV_SendClientMessages, SV_TrySendClientMessages, send_client_messages());
/// SV_SendClientMessages: the per-frame server-to-client pass.  Frags and
/// the reliable datagram first, then each active client: a full datagram
/// for the spawned, a signon buffer or a nop keepalive for the rest, then
/// the reliable stream -- dropped outright when it overflows or outgrows
/// the protocol -- and finally the muzzle-flash clear.
unsafe fn send_client_messages() -> crate::vm_callback::VmResult<()> {

    // update frags, names, etc
    update_to_reliable_messages();

    // build individual updates
    let maxclients = svs.maxclients;
    let clients = svs.clients;
    let mut i: c_int = 0;
    while i < maxclients {
        let hc = clients.add(i as usize);
        host_client = hc;
        if (*hc).active != 0 {
            // Whether the frame reaches the reliable-send half below;
            // the C spells it with `continue`.
            let mut send_reliable = true;
            if (*hc).spawned != 0 {
                if !send_client_datagram(hc)? {
                    send_reliable = false;
                }
            } else {
                // the player isn't totally in the game yet
                // send small keepalive messages if too much time has passed
                // send a full message when the next signon stage has been requested
                // some other message data (name changes, etc) may accumulate
                // between signon stages

                // Feed out the signon list, one buffer per reliable
                // message.  Only once the previous one has actually
                // gone -- a signon buffer is half of client->message,
                // so stacking two, or one on top of queued name/colour
                // updates, would overflow it.  uhexen2-z5wt.
                let hmsg = &raw mut (*hc).message;
                if (*hc).signon_buffer >= 0 && (*hmsg).cursize == 0 {
                    SV_SendSignonBuffer(hc);
                }
                if (*hc).sendsignon == 0 {
                    if realtime - (*hc).last_message > 5.0 {
                        send_nop(hc)?;
                    }
                    // don't send out non-signon messages
                    send_reliable = false;
                }
            }

            if send_reliable {
                let hmsg = &raw mut (*hc).message;
                // check for an overflowed message.  Should only happen
                // on a very fucked up connection that backs up a lot, then
                // changes level
                if (*hmsg).overflowed != 0 {
                    drop_client(1)?;
                    (*hmsg).overflowed = 0;
                } else if (*hmsg).cursize != 0 || (*hc).dropasap != 0 {
                    let netconn = (*hc).netconnection.cast();
                    // The C's I_Printf("can't write") here is commented
                    // out: when the socket can't take a message this frame,
                    // the client is simply skipped.
                    if NET_CanSendMessage(netconn) != 0 {
                        if (*hc).dropasap != 0 {
                            drop_client(0)?; // went to another level
                        } else if NET_IsLocalConnection(netconn) == 0
                            && (*hmsg).cursize > SV_MaxReliableMessage()
                        {
                            // Sending this would overrun the far end's
                            // receiveMessage[] rather than merely fail, so drop
                            // the client instead -- the same outcome the
                            // overflowed check above produces, but named, and
                            // before the damage rather than after.  QC writing
                            // this much reliable data in one frame is the usual
                            // cause; sv_protocol 100 raises the ceiling from
                            // 16 KB to 32 KB for clients that can take it.
                            CON_Printf(
                                crate::server_client_h2::PRINT_NORMAL,
                                c"%s: %d byte reliable message exceeds the %d byte limit of protocol %i; dropping %s\n".as_ptr(),
                                c"SV_SendClientMessages".as_ptr(),
                                (*hmsg).cursize,
                                SV_MaxReliableMessage(),
                                sv_protocol,
                                (&raw const (*hc).name).cast::<c_char>(),
                            );
                            drop_client(1)?;
                        } else {
                            if NET_SendMessage(netconn, hmsg) == -1 {
                                drop_client(1)?; // if the message couldn't send, kick off
                            }
                            SZ_Clear(hmsg);
                            (*hc).last_message = realtime;
                            (*hc).sendsignon = 0;
                        }
                    }
                }
            }
        }
        i += 1;
    }
    // The C's for loop increments host_client past the last client before
    // the condition fails; match it.
    host_client = svs.clients.add(maxclients as usize);

    // clear muzzle flashes
    SV_CleanupEnts();
    Ok(())
}

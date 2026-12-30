// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the whole of what was
// engine/hexenworld/server/sv_ents.c: the fat PVS (SV_AddToFatPVS,
// SV_FatPVS) and the packed missile and raven updates (SV_AddMissileUpdate,
// SV_EmitMissileUpdate, SV_EmitRavenUpdate, SV_EmitPackedEntities), #469
// slice G1; the packet entity delta encoding (SV_ResolveAlphaField,
// SV_WriteDelta, SV_EmitPacketEntities), slice G2; the inventory update
// (SV_WriteInventory), slice G3; the player and entity frame
// (SV_WriteEntitiesToClient, SV_WritePlayersToClient), slice G4, after
// which hwsv compiles no sv_ents.c.  Of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_WriteEntitiesToClient, which sv_send_hw.rs's SV_SendClientDatagram calls
// for each client every frame, writes the players that client can see
// (SV_WritePlayersToClient: svc_playerinfo each, or svc_player_sound for one
// it can only hear), then builds that frame's packet entities from the
// edicts in its fat PVS.  Three kinds of edict skip the
// delta-compressed packet entities: magic missiles (the ice mace's shards
// too), sent as svc_packmissile, five bytes each; and the two raven models,
// sent as svc_nails, which HexenWorld overloads for them, six bytes each.
// SV_AddMissileUpdate files a visible edict on one of three lists of 32;
// SV_EmitPackedEntities writes the lists out after the packet entities.
// The packet entities themselves are SV_EmitPacketEntities's: a delta of the
// frame being built against the one the client last acknowledged (or against
// each edict's baseline when it has none), entity by entity through
// SV_WriteDelta, which sends only the fields that changed.  SV_WriteInventory,
// which sv_send_hw.rs calls for each client every frame, diffs the client's own
// stats and inventory (its edict's entvars) against the copy it last sent,
// client_t's old_v, and sends the changed fields on the reliable stream as
// svc_update_inv.  The C originals moved verbatim into
// engine/rust/sv_ents_hw/tests/sv_ents_hw_g1.c, sv_ents_hw_g2.c,
// sv_ents_hw_g3.c and sv_ents_hw_g4.c, and the differential harnesses beside
// them hold this module to them byte for byte.
//
// sv_ents.c's MGNET arm of SV_WritePlayersToClient, with its cardioid_rating,
// is not ported: h2config.h #undefs MGNET for every build, so no hwsv ever
// compiled it.  Its text is kept in sv_ents_hw_g4.c.
//
// HexenWorld only: hwsv alone links the sv_ents_hw feature.  Hexen II's fat
// PVS is sv_main_ents.rs's, private to that module.
//
// INTERFACE
//
// In C the six functions and their state were sv_ents.c's statics.  Three are
// exported, for SV_WriteEntitiesToClient while it was still C and for the
// slice harnesses now: SV_FatPVS, SV_AddMissileUpdate and
// SV_EmitPackedEntities.  The three counters stay private here, so the three
// assignments that emptied the lists at the start of each client's frame
// became one call, SV_ClearPackedEntities.  Their prototypes are in
// hexenworld/server/server.h.
//
// G2: SV_ResolveAlphaField keeps its server.h prototype (sv_init.c's
// SV_SpawnServer calls it per map); SV_EmitPacketEntities, static in C, is
// exported for SV_WriteEntitiesToClient and declared in server.h;
// SV_WriteDelta stays private. The alpha field offset is reset on every map.
//
// G3: SV_WriteInventory keeps its server.h prototype; sv_send_hw.rs's
// SV_UpdateToReliableMessages calls it.
//
// G4: SV_WriteEntitiesToClient keeps its server.h prototype; sv_send_hw.rs's
// SV_SendClientDatagram calls it.  SV_WritePlayersToClient, static in C,
// stays private.
//
// LAYOUTS
//
// The edict, node and world model members, and the world model itself, come
// from world_target.c (world_hull.rs's facts); the frame and scale members,
// the world model’s leaf count, CONTENTS_SOLID and the two svc numbers
// come from engine/rust/sv_ents_hw_target.c, compiled with hwsv’s
// headers.  sv_magicmissmodel, sv_ravenmodel and sv_raven2model are
// sv_send_hw_target.c's ints, read where SV_AddMissileUpdate read them.
//
// G2: entity_state_t and packet_entities_t hold ints, floats and one byte,
// so they are mirrored below as #[repr(C)]; g2_harness.c checks them against
// HexenWorld's protocol.h.  The client_t, client_frame_t, ddef_t, edict
// baseline and entvars model members, the U_ bits, the svc numbers,
// UPDATE_MASK, FL_CLASS_DEPENDENT, MAX_PLAYER_CLASS, MAX_QPATH and
// PROTOCOL_VERSION_HEXENWAIL_1 come from sv_ents_hw_target.c.  EDICT_NUM,
// SV_ModelIndex, PR_GetString, ED_NumFieldDefs and ED_FieldDefAt are the
// engine's C, called as the C calls them.
//
// G3: client_t's old_v and send_all_v, sizeof (entvars_t), the 50 entvars
// members SV_WriteInventory reads besides movetype and flags (world_hull.rs's
// facts), svc_update_inv and the SC1_ and SC2_ bits come from
// sv_ents_hw_target.c; sv.time from world_target.c's World_SvTime.
// g3_harness.c checks entvars_t's size, old_v's offset and send_all_v's
// width against the headers.
//
// G4: the client_t members the two functions read (state, spectator,
// lastcmd, localtime, edict, spec_track, netchan.incoming_sequence) and its
// size, the entvars members not already listed, cs_spawned, EF_NODRAW,
// DM_SIEGE, CLASS_DWARF, HULL_CROUCH, MAX_CLIENTS, MAX_PACKET_ENTITIES,
// ENTALPHA_DEFAULT, the two svc numbers and the PF_ bits come from
// sv_ents_hw_target.c, and so do svs.clients, sv.num_edicts,
// pr_edict_size, dmMode.integer and SV_PROGS_HAVE_SIEGE, read at call time.
// usercmd_t is msg_io.rs's UsercmdC.  sv_playermodel is sv_send_hw_target.c's array,
// declared here at MAX_PLAYER_CLASS (6), which g4_harness.c checks.
//
// C SEMANTICS KEPT
//
//   * `(int)` of a float is cvt_c, the 32-bit cvttss2si, so an origin past
//     the int range packs INT_MIN's bits as the C does.  `>> 1` and the
//     shifts that pack the bytes are arithmetic shifts of a C int, and each
//     packed byte is the low eight bits of its int expression.
//   * Comparing the float modelindex with an int model index converts the
//     int to float.
//   * The arithmetic is the C source's in IEEE single and double: the origin
//     plus 4096 in float, `16 * angle / 360' as a float multiply then a
//     float divide, the ice mace test `fabs(scale - 0.1) < 0.05' in double,
//     the plane distance in float, left to right.  The engine compiles its C
//     with -ffast-math, and GCC 16 at -O2 reads `16 * a / 360' as one
//     multiply by the float nearest 16/360; the harness builds the C that way
//     too and counts where the two readings part (see run_g1_harness.sh).
//     This module takes the source, as world_trace.rs does.
//   * The lists hold at most 32 each; the 33rd edict of a kind is still
//     "added" (it skips the packet entities) and is never sent, as in C.
//   * SV_WriteDelta: the origin difference is a float, compared with the
//     double 0.1 (so a float 0.1f apart, which is above 0.1, sets the bit);
//     angles compare as floats, so -0.0 equals 0.0 and a NaN never equals
//     anything.  The class digit is `playerclass + 48' stored to a char.  Every
//     bit is decided before the entity number is checked, so SV_ModelIndex's
//     SV_Error for a model not precached comes before "Unset entity number",
//     and both before U_REMOVE's Sys_Error, as in C.
//   * SV_EmitPacketEntities calls EDICT_NUM before SV_WriteDelta reads the
//     old state.  The C passes both as arguments, and only EDICT_NUM has a
//     side effect, so this is the C's behaviour whatever its argument order.
//     It matters at the merge's end marker: with no delta frame, `from' is
//     NULL, and the one way to reach `from->entities[...]' there is a new
//     entity numbered 9999, which EDICT_NUM rejects first (HexenWorld's
//     sv_max_edicts is 768).  `&pack->entities[i]' is formed with wrapping
//     arithmetic so NULL is never dereferenced to form it.
//   * Undefined in the C and unreachable, and the port does the same: a new
//     entity numbered above 9999 never ends the merge (the old side's end
//     marker is smaller, so the loop removes forever until the index
//     overflows), and an old frame of more than 64 entities is read past.
//     Frames are built from edict numbers under 768, at most 64 of them.
//   * The arithmetic is the C source's in IEEE; the engine's -O2 -ffast-math
//     build of SV_WriteDelta agrees with it on every finite input the harness
//     tries and parts from it only on NaN and infinite origins and angles
//     (counted in run_g2_harness.sh, not enforced).
//   * SV_WriteInventory: each float field is compared as a float with
//     old_v's, so -0.0 equals 0.0 and a NaN differs from everything, itself
//     included; cameramode and the eight puzzle_inv string_t fields are ints
//     and compare as ints.  teleport_time is not diffed: its bit is set
//     whenever it is ahead of sv.time, the float widened to double.  Each
//     float the C passes to MSG_WriteByte, MSG_WriteShort or MSG_WriteLong
//     becomes their int through cvt_c, so NaN and anything past the int range
//     is INT_MIN (low byte 0, low short 0), as cvttss2si gives; hasted and
//     flags go out whole through MSG_WriteFloat.
//   * send_all_v (any nonzero int, read whole) sets every bit of both masks,
//     `sc1 = sc2 = 0xffffffff', and clears itself.  The test byte is then
//     0xff and all eight mask bytes go out, including SC1_TELEPORT_TIME,
//     SC2_HASTE_T, SC2_TOME_T and sc2's top ten bits, which carry no field.
//   * old_v is refreshed from the whole of v after the message, and also when
//     there is no message; a message SZ_GetSpace overflowed (allowoverflow)
//     still refreshes it, and SZ_GetSpace's Sys_Error leaves it as it was,
//     as in C.
//   * Undefined or implementation-defined in the C, and the port gives what
//     GCC on x86 gives: SC1_RINGS_ACTIVE is `1<<31', a shift into the sign
//     bit (INT_MIN); `0xffffffff' stored to an int (-1); `sc1 >> 24' of a
//     negative int (arithmetic); and the float-to-int conversion of a NaN or
//     of a value past the int range (INT_MIN, through cvt_c).  The harness
//     feeds every one of them.
//   * The engine compiles the C with -O2 -ffast-math, under which GCC drops
//     the unordered check from `!=' (comiss and setne), so a NaN compares
//     equal to everything and a NaN stat never sets its bit; IEEE, which this
//     port follows as G1, G2 and world_trace.rs do, sends it.  That is the
//     whole of the difference: run_g3_harness.sh counts it on 11,434 of
//     200,000 cases, every one with a NaN in a diffed field, and on none of
//     the 175,093 cases with finite fields or the 10,619 with infinities and
//     no NaN.
//   * SV_WritePlayersToClient compares the float modelindex with all six
//     sv_playermodel entries, as the C does by literal index.
//     SV_FindModelNumbers (sv_send_hw.rs) sets the first five per map, to -1 when
//     the model is not precached, and never touches sv_playermodel[5], the
//     dwarf's, so it stays 0 from program start: a player edict of
//     modelindex 0 (or -0.0) counts as wearing a player model and is sent
//     without PF_MODEL, and the dwarf's own model never matches, so a dwarf
//     is always sent with PF_MODEL and its modelindex (two bytes more).  The
//     port reads entry 5 from memory rather than assuming 0, as the C does.
//   * `playermodel' is set once any client matches a player model and never
//     cleared for the rest of the loop, so in siege a later client with skin
//     1 and no player model also skips PF_SKINNUM, as in C.
//   * `(long)ent->v.effects' converts at the target's long: 64 bits on
//     LP64, where effects from 2^31 to 2^39 in magnitude keep bits in 8..15
//     and set PF_EFFECTS2, and 32 bits on Windows, where they are INT_MIN
//     and do not.  cvt_c_long follows the target's c_long either way.
//   * `1000 * (sv.time - localtime)', `scale * 100.0', `abslight * 100.0'
//     (the player) and `abslight * 255.0' (the entity) are double, then
//     cvttsd2si (cvt_c_f64); ENTALPHA_ENCODE clamps in float and rounds with
//     Q_rint's `+ 0.5' in double.  A msec below 0 is written as its low byte;
//     only above 255 is it clamped.
//   * The corpse's usercmd zeroes angles[0] twice and keeps angles[2], and
//     the whole lastcmd is copied before buttons and impulse are cleared, as
//     the C writes it.  EDICT_NUM (MAX_CLIENTS + 1) is called before the
//     entity loop's test, so a server of 33 edicts or fewer still makes the
//     call (and stops on a bound below 34).
//   * A negative num_leafs counts as touching the PVS: the leaf loop does not
//     run and its counter, 0, is not equal to the count.
//   * Undefined in the C and unreachable, and the port gives what GCC on x86
//     gives: the float-to-int conversions of NaN or of values past the range
//     (INT_MIN, through cvt_c, cvt_c_f64 and cvt_c_long), fed by the harness;
//     `spec_track - 1' at INT_MIN and `sv_alpha_field_ofs * 4' past the int
//     range (wrapping); a negative leafnum indexing before the PVS (read at
//     the same address); and more than MAX_ENT_LEAFS leafs.
//   * The engine's -O2 -ffast-math build of the two functions agrees with
//     the IEEE reading on every case without a NaN in its inputs and parts
//     from it only on NaN (fast-math assumes none, so comparisons drop their
//     unordered check): run_g4_harness.sh counts 22,987 of 200,000 cases,
//     every one with a NaN among the generated inputs, none of the 160,230
//     finite cases and none of the 15,866 with infinities and no NaN.  This
//     port takes the IEEE reading, as G1 to G3 do.
//
// DEPARTURES FROM THE C
//
//   * SV_FatPVS, in undefined behaviour only.  It clears and fills
//     (numleafs + 31) >> 3 bytes of a MAX_MAP_LEAFS/8 (8191-byte) buffer,
//     so a world of 65505 or more visible leafs, which only a BSP2 map can
//     have, wrote past the C's static array into whatever the compiler laid
//     out after it.  The port stops the server with SV_Error there instead.
//     Every world the C handles defined, the port handles the same.
//   * FL_CLASS_DEPENDENT, in undefined behaviour only, as sv_main_ents.rs
//     does for Hexen II.  SV_WriteDelta strcpy's the model name into a
//     MAX_QPATH buffer and writes the class digit at strlen-5, so a name of
//     MAX_QPATH or more characters overflowed the stack and one under five
//     wrote before the buffer.  The port copies at most MAX_QPATH-1
//     characters and skips the digit for a name under five; every name the C
//     handles defined, it handles the same (g2_harness.c's directed cases).

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use crate::msg_io::{
    MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteLong, MSG_WriteShort,
    MSG_WriteString, MSG_WriteUsercmd, UsercmdC,
};
use crate::sizebuf::SizeBufC;
use crate::c_cast::{cvt_c, cvt_c_f64, cvt_c_long};
use crate::sv_appearance::{entalpha_encode, light_byte, percent_byte};
use crate::sv_artifacts as inventory;
use crate::world_hull::facts;

/// sv_ents.c's `MAX_MISSILES`: the length of each of the three lists.
const MAX_MISSILES: usize = 32;

/// sv_ents_hw_target.h's `sv_ents_hw_facts_t`.
#[repr(C)]
pub struct SvEntsHwFacts {
    pub model_numleafs: usize,
    pub v_frame: usize,
    pub v_scale: usize,
    // slice G2
    pub v_model: usize,
    pub edict_baseline: usize,
    pub client_protocol: usize,
    pub client_playerclass: usize,
    pub client_delta_sequence: usize,
    pub client_frames: usize,
    pub client_frame_size: usize,
    pub client_frame_entities: usize,
    pub ddef_ofs: usize,
    pub ddef_s_name: usize,
    // slice G3
    pub client_old_v: usize,
    pub client_send_all_v: usize,
    pub entvars_size: usize,
    pub v_health: usize,
    pub v_level: usize,
    pub v_intelligence: usize,
    pub v_wisdom: usize,
    pub v_strength: usize,
    pub v_dexterity: usize,
    pub v_teleport_time: usize,
    pub v_bluemana: usize,
    pub v_greenmana: usize,
    pub v_experience: usize,
    pub cnt_torch: usize,
    pub cnt_h_boost: usize,
    pub cnt_sh_boost: usize,
    pub cnt_mana_boost: usize,
    pub cnt_teleport: usize,
    pub cnt_tome: usize,
    pub cnt_summon: usize,
    pub cnt_invisibility: usize,
    pub cnt_glyph: usize,
    pub cnt_haste: usize,
    pub cnt_blast: usize,
    pub cnt_polymorph: usize,
    pub cnt_flight: usize,
    pub cnt_cubeofforce: usize,
    pub cnt_invincibility: usize,
    pub v_artifact_active: usize,
    pub v_artifact_low: usize,
    pub v_cameramode: usize,
    pub v_hasted: usize,
    pub v_inventory: usize,
    pub v_rings_active: usize,
    pub v_rings_low: usize,
    pub v_armor_amulet: usize,
    pub v_armor_bracer: usize,
    pub v_armor_breastplate: usize,
    pub v_armor_helmet: usize,
    pub v_ring_flight: usize,
    pub v_ring_water: usize,
    pub v_ring_turning: usize,
    pub v_ring_regeneration: usize,
    pub v_puzzle_inv1: usize,
    pub v_puzzle_inv2: usize,
    pub v_puzzle_inv3: usize,
    pub v_puzzle_inv4: usize,
    pub v_puzzle_inv5: usize,
    pub v_puzzle_inv6: usize,
    pub v_puzzle_inv7: usize,
    pub v_puzzle_inv8: usize,
    pub v_max_health: usize,
    pub v_max_mana: usize,
    // slice G4
    pub client_state: usize,
    pub client_spectator: usize,
    pub client_lastcmd: usize,
    pub client_localtime: usize,
    pub client_edict: usize,
    pub client_spec_track: usize,
    pub client_incoming_sequence: usize,
    pub client_size: usize,
    pub v_velocity: usize,
    pub v_skin: usize,
    pub v_effects: usize,
    pub v_drawflags: usize,
    pub v_abslight: usize,
    pub v_weaponframe: usize,
    pub v_playerclass: usize,
    pub v_colormap: usize,
    pub v_wpn_sound: usize,
    pub contents_solid: c_int,
    pub msg_nails: c_int,
    pub msg_packmissile: c_int,
    // slice G2
    pub msg_packetentities: c_int,
    pub msg_deltapacketentities: c_int,
    pub update_mask: c_int,
    pub fl_class_dependent: c_int,
    pub max_player_class: c_int,
    pub max_qpath: c_int,
    pub protocol_hexenwail_1: c_int,
    pub u_origin1: c_int,
    pub u_origin2: c_int,
    pub u_origin3: c_int,
    pub u_angle1: c_int,
    pub u_angle2: c_int,
    pub u_angle3: c_int,
    pub u_frame: c_int,
    pub u_remove: c_int,
    pub u_morebits: c_int,
    pub u_morebits2: c_int,
    pub u_scale: c_int,
    pub u_colormap: c_int,
    pub u_skin: c_int,
    pub u_effects: c_int,
    pub u_model16: c_int,
    pub u_model: c_int,
    pub u_sound: c_int,
    pub u_drawflags: c_int,
    pub u_abslight: c_int,
    pub u_alpha: c_int,
    // slice G3
    pub msg_update_inv: c_int,
    pub sc1_health: c_int,
    pub sc1_level: c_int,
    pub sc1_intelligence: c_int,
    pub sc1_wisdom: c_int,
    pub sc1_strength: c_int,
    pub sc1_dexterity: c_int,
    pub sc1_teleport_time: c_int,
    pub sc1_bluemana: c_int,
    pub sc1_greenmana: c_int,
    pub sc1_experience: c_int,
    pub sc1_cnt_torch: c_int,
    pub sc1_cnt_h_boost: c_int,
    pub sc1_cnt_sh_boost: c_int,
    pub sc1_cnt_mana_boost: c_int,
    pub sc1_cnt_teleport: c_int,
    pub sc1_cnt_tome: c_int,
    pub sc1_cnt_summon: c_int,
    pub sc1_cnt_invisibility: c_int,
    pub sc1_cnt_glyph: c_int,
    pub sc1_cnt_haste: c_int,
    pub sc1_cnt_blast: c_int,
    pub sc1_cnt_polymorph: c_int,
    pub sc1_cnt_flight: c_int,
    pub sc1_cnt_cubeofforce: c_int,
    pub sc1_cnt_invincibility: c_int,
    pub sc1_artifact_active: c_int,
    pub sc1_artifact_low: c_int,
    pub sc1_movetype: c_int,
    pub sc1_cameramode: c_int,
    pub sc1_hasted: c_int,
    pub sc1_inventory: c_int,
    pub sc1_rings_active: c_int,
    pub sc2_rings_low: c_int,
    pub sc2_amulet: c_int,
    pub sc2_bracer: c_int,
    pub sc2_breastplate: c_int,
    pub sc2_helmet: c_int,
    pub sc2_flight_t: c_int,
    pub sc2_water_t: c_int,
    pub sc2_turning_t: c_int,
    pub sc2_regen_t: c_int,
    pub sc2_puzzle1: c_int,
    pub sc2_puzzle2: c_int,
    pub sc2_puzzle3: c_int,
    pub sc2_puzzle4: c_int,
    pub sc2_puzzle5: c_int,
    pub sc2_puzzle6: c_int,
    pub sc2_puzzle7: c_int,
    pub sc2_puzzle8: c_int,
    pub sc2_maxhealth: c_int,
    pub sc2_maxmana: c_int,
    pub sc2_flags: c_int,
    // slice G4
    pub cs_spawned: c_int,
    pub ef_nodraw: c_int,
    pub dm_siege: c_int,
    pub class_dwarf: c_int,
    pub hull_crouch: c_int,
    pub max_clients: c_int,
    pub max_packet_entities: c_int,
    pub entalpha_default: c_int,
    pub msg_playerinfo: c_int,
    pub msg_player_sound: c_int,
    pub pf_msec: c_int,
    pub pf_command: c_int,
    pub pf_velocity1: c_int,
    pub pf_velocity2: c_int,
    pub pf_velocity3: c_int,
    pub pf_model: c_int,
    pub pf_skinnum: c_int,
    pub pf_effects: c_int,
    pub pf_weaponframe: c_int,
    pub pf_dead: c_int,
    pub pf_crouch: c_int,
    pub pf_effects2: c_int,
    pub pf_drawflags: c_int,
    pub pf_scale: c_int,
    pub pf_abslight: c_int,
    pub pf_sound: c_int,
}

/// HexenWorld's protocol.h `MAX_PACKET_ENTITIES`; the harness checks the
/// mirrored size against the header's.
const MAX_PACKET_ENTITIES: usize = 64;

/// HexenWorld's protocol.h `entity_state_t`: ints, floats and one byte, so
/// one layout on every target.  The harness checks it against the header.
#[repr(C)]
pub struct EntityStateHw {
    pub number: c_int,
    pub flags: c_int,
    pub origin: [f32; 3],
    pub angles: [f32; 3],
    pub modelindex: c_int,
    pub frame: c_int,
    pub colormap: c_int,
    pub skinnum: c_int,
    pub effects: c_int,
    pub scale: c_int,
    pub drawflags: c_int,
    pub abslight: c_int,
    pub wpn_sound: c_int,
    pub alpha: u8,
}

/// HexenWorld's protocol.h `packet_entities_t`.
#[repr(C)]
pub struct PacketEntitiesHw {
    pub num_entities: c_int,
    pub entities: [EntityStateHw; MAX_PACKET_ENTITIES],
}

// Layout accessors, for engine/rust/tests/abi_layout.c.
macro_rules! accessor {
    ($name:ident, $e:expr) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            $e
        }
    };
}
accessor!(SvEntsHwFacts_sizeof, core::mem::size_of::<SvEntsHwFacts>());
accessor!(SvEntsHwFacts_offsetof_v_scale, core::mem::offset_of!(SvEntsHwFacts, v_scale));
accessor!(SvEntsHwFacts_offsetof_ddef_s_name, core::mem::offset_of!(SvEntsHwFacts, ddef_s_name));
accessor!(SvEntsHwFacts_offsetof_contents_solid, core::mem::offset_of!(SvEntsHwFacts, contents_solid));
accessor!(SvEntsHwFacts_offsetof_msg_packmissile, core::mem::offset_of!(SvEntsHwFacts, msg_packmissile));
accessor!(SvEntsHwFacts_offsetof_u_alpha, core::mem::offset_of!(SvEntsHwFacts, u_alpha));
accessor!(SvEntsHwFacts_offsetof_v_max_mana, core::mem::offset_of!(SvEntsHwFacts, v_max_mana));
accessor!(SvEntsHwFacts_offsetof_sc2_flags, core::mem::offset_of!(SvEntsHwFacts, sc2_flags));
accessor!(SvEntsHwFacts_offsetof_v_wpn_sound, core::mem::offset_of!(SvEntsHwFacts, v_wpn_sound));
accessor!(SvEntsHwFacts_offsetof_pf_sound, core::mem::offset_of!(SvEntsHwFacts, pf_sound));
// The mirrored entity_state_t and packet_entities_t, for g2_harness.c.
accessor!(SvEntsHw_EntityState_sizeof, core::mem::size_of::<EntityStateHw>());
accessor!(SvEntsHw_EntityState_offsetof_origin, core::mem::offset_of!(EntityStateHw, origin));
accessor!(SvEntsHw_EntityState_offsetof_modelindex, core::mem::offset_of!(EntityStateHw, modelindex));
accessor!(SvEntsHw_EntityState_offsetof_wpn_sound, core::mem::offset_of!(EntityStateHw, wpn_sound));
accessor!(SvEntsHw_EntityState_offsetof_alpha, core::mem::offset_of!(EntityStateHw, alpha));
accessor!(SvEntsHw_PacketEntities_sizeof, core::mem::size_of::<PacketEntitiesHw>());
accessor!(SvEntsHw_PacketEntities_offsetof_entities, core::mem::offset_of!(PacketEntitiesHw, entities));

#[cfg(all(feature = "sv_spawn_hw", not(all(feature = "pr_exec_live", feature = "vm_callbacks"))))]
use crate::sv_spawn_hw::SV_ModelIndex;
#[cfg(not(all(feature = "sv_spawn_hw", not(all(feature = "pr_exec_live", feature = "vm_callbacks")))))]
extern "C" {
    fn SV_ModelIndex(name: *const c_char) -> c_int;
}

extern "C" {
    static SvEntsHw_TargetFacts: SvEntsHwFacts;
    fn World_SvWorldModel() -> *mut u8;

    /// sv_send_hw_target.c's model indices, set per map by SV_FindModelNumbers.
    static sv_magicmissmodel: c_int;
    static sv_ravenmodel: c_int;
    static sv_raven2model: c_int;

    fn Mod_LeafPVS(leaf: *mut u8, model: *mut u8) -> *mut u8;
    /// engine/hexenworld/server/host.h, FUNC_NORETURN.
    fn SV_Error(fmt: *const c_char, ...) -> !;

    // slice G2
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn ED_NumFieldDefs() -> c_int;
    fn ED_FieldDefAt(i: c_int) -> *mut u8;
    fn PR_GetString(num: c_int) -> *const c_char;
    /// pr_edict.c's: Host_Error (SV_Error in hwsv) outside sv_max_edicts.
    fn EDICT_NUM(n: c_int) -> *mut u8;

    // slice G3
    /// world_target.c: sv.time, a double.
    fn World_SvTime() -> f64;

    // slice G4
    /// sv_send_hw_target.c's `int sv_playermodel[MAX_PLAYER_CLASS]`, of which
    /// SV_FindModelNumbers sets the first five per map; see the header.
    static sv_playermodel: [c_int; PLAYER_MODELS];
    fn SvEntsHw_Clients() -> *mut u8;
    fn SvEntsHw_NumEdicts() -> c_int;
    fn SvEntsHw_EdictSize() -> c_int;
    fn SvEntsHw_DmMode() -> c_int;
    fn SvEntsHw_ProgsHaveSiege() -> c_int;
}

/// MAX_PLAYER_CLASS: the six sv_playermodel entries SV_WritePlayersToClient
/// compares, by literal index in the C.  The harness checks the header.
const PLAYER_MODELS: usize = 6;

#[inline(always)]
fn hf() -> &'static SvEntsHwFacts {
    // SAFETY: The linked target exports this immutable repr(C) table for
    // the entire program; the ABI harness checks its layout.
    unsafe { &*(&raw const SvEntsHw_TargetFacts) }
}

#[path = "sv_edict_fields.rs"]
mod fields;
use fields::{vf, vi, vp};

// --- the fat PVS --------------------------------------------------------------

#[path = "sv_fat_pvs.rs"]
mod visibility;

#[no_mangle]
pub static mut sv_alpha_field_ofs: c_int = -1;

// The frozen replay seeds and compares the untouched tail as well as the row.
#[cfg_attr(not(feature = "engine_storage"), export_name = "hw_replay_pvs")]
static mut FAT_PVS: [u8; visibility::CAPACITY] = [0; visibility::CAPACITY];

/// SV_FatPVS: the inclusive OR of the PVS of every leaf within 8 units of
/// `org`.
///
/// # Safety
/// `org` points to three floats. Run on the server thread with a loaded
/// BSP, valid planes and leaf rows, and exclusive access to the scratch PVS.
/// The returned row is overwritten by the next call.
#[no_mangle]
pub unsafe extern "C" fn SV_FatPVS(org: *const f32) -> *mut u8 {
    // SAFETY: The server has a live world model in this target's layout.
    let world = unsafe { World_SvWorldModel() };
    let h = hf();
    // SAFETY: The target supplies the offset of the model's int leaf count.
    let numleafs = unsafe { *world.add(h.model_numleafs).cast::<c_int>() };
    // SAFETY: This snapshot owns the row and the world outlives the traversal.
    unsafe { visibility::build(org, world, numleafs, h.contents_solid, SV_Error) }
}

// --- the packed missiles and ravens -------------------------------------------

/// sv_ents.c's `static edict_t *missiles[MAX_MISSILES]`, `*ravens[...]`,
/// `*raven2s[...]` and `static int nummissiles, numravens, numraven2s`.
static mut MISSILES: [*mut u8; MAX_MISSILES] = [core::ptr::null_mut(); MAX_MISSILES];
static mut RAVENS: [*mut u8; MAX_MISSILES] = [core::ptr::null_mut(); MAX_MISSILES];
static mut RAVEN2S: [*mut u8; MAX_MISSILES] = [core::ptr::null_mut(); MAX_MISSILES];
static mut NUMMISSILES: c_int = 0;
static mut NUMRAVENS: c_int = 0;
static mut NUMRAVEN2S: c_int = 0;

/// What SV_WriteEntitiesToClient did before its entity loop:
/// `nummissiles = 0; numravens = 0; numraven2s = 0;`.
///
/// # Safety
/// The server thread exclusively owns all three packed lists.
#[no_mangle]
pub unsafe extern "C" fn SV_ClearPackedEntities() {
    // SAFETY: These are the private counters of the server's scratch lists.
    unsafe { NUMMISSILES = 0 };
    // SAFETY: Reset both raven lists before accepting this frame's edicts.
    unsafe {
        NUMRAVENS = 0;
        NUMRAVEN2S = 0;
    }
}

mod packed {
    #![forbid(unsafe_code)]

    use super::{c_int, cvt_c, MAX_MISSILES};

    /// Append `ent` to `list` unless it is full.
    #[inline(always)]
    pub(super) fn add_to(list: &mut [*mut u8; MAX_MISSILES], count: &mut c_int, ent: *mut u8) {
        if *count == MAX_MISSILES as c_int {
            return;
        }
        list[*count as usize] = ent;
        *count += 1;
    }

    pub(super) enum PackedModel {
        Missile,
        Raven,
        Raven2,
    }

    #[inline]
    pub(super) fn model(modelindex: f32, missile: c_int, raven: c_int, raven2: c_int) -> Option<PackedModel> {
        if modelindex == missile as f32 {
            return Some(PackedModel::Missile);
        }
        if modelindex == raven as f32 {
            return Some(PackedModel::Raven);
        }
        if modelindex == raven2 as f32 {
            return Some(PackedModel::Raven2);
        }
        None
    }

    /// Each origin is three 12-bit axes at two-unit resolution. The high
    /// nibble of the fifth byte is a missile kind or a raven pitch.
    #[inline(always)]
    fn pack_xyz(o: &[f32; 3], top: c_int) -> [u8; 5] {
        let x = cvt_c(o[0] + 4096.0) >> 1;
        let y = cvt_c(o[1] + 4096.0) >> 1;
        let z = cvt_c(o[2] + 4096.0) >> 1;
        [
            x as u8,
            ((x >> 8) | (y << 4)) as u8,
            (y >> 4) as u8,
            z as u8,
            ((z >> 8) | (top << 4)) as u8,
        ]
    }

    pub(super) fn missile(origin: &[f32; 3], scale: f32) -> [u8; 5] {
        let kind = if ((scale as f64) - 0.1).abs() < 0.05 {
            1 // assume ice mace
        } else {
            2 // assume magic missile
        };
        pack_xyz(origin, kind)
    }

    pub(super) fn raven(origin: &[f32; 3], angles: &[f32; 3], frame: Option<f32>) -> [u8; 6] {
        let p = cvt_c(16.0 * angles[0] / 360.0) & 15;
        let last = if let Some(frame) = frame {
            let frame = cvt_c(frame) & 7;
            let yaw = cvt_c(32.0 * angles[1] / 360.0) & 31;
            (yaw | (frame << 5)) as u8
        } else {
            let yaw = cvt_c(256.0 * angles[1] / 360.0) & 255;
            yaw as u8
        };
        let b = pack_xyz(origin, p);
        [b[0], b[1], b[2], b[3], b[4], last]
    }
}

use packed::{add_to, PackedModel};

/// # Safety
/// Read the model indices only on the server thread, outside map changes.
#[inline]
unsafe fn packed_model(modelindex: f32) -> Option<PackedModel> {
    // SAFETY: SV_FindModelNumbers initialized these three C ints for this map.
    let (missile, raven, raven2) = unsafe { (sv_magicmissmodel, sv_ravenmodel, sv_raven2model) };
    packed::model(modelindex, missile, raven, raven2)
}

/// # Safety
/// The server exclusively owns the lists. `ent` stays live through emission.
#[inline]
unsafe fn add_packed(model: PackedModel, ent: *mut u8) {
    let (list, count) = match model {
        PackedModel::Missile => (&raw mut MISSILES, &raw mut NUMMISSILES),
        PackedModel::Raven => (&raw mut RAVENS, &raw mut NUMRAVENS),
        PackedModel::Raven2 => (&raw mut RAVEN2S, &raw mut NUMRAVEN2S),
    };
    // SAFETY: Each list and its disjoint count are borrowed only for insertion.
    unsafe { add_to(&mut *list, &mut *count, ent) };
}

/// SV_AddMissileUpdate: true if `ent` is one of the three packed models,
/// whether or not its list had room.
///
/// # Safety
/// On the server thread, supply a live edict that remains readable until
/// the packed records are emitted or cleared. Do not race map changes.
#[no_mangle]
pub unsafe extern "C" fn SV_AddMissileUpdate(ent: *mut u8) -> c_int {
    // SAFETY: Both the edict layout and packed indices belong to this map.
    let modelindex = unsafe { vf(ent, facts().v_modelindex) };
    // SAFETY: The model indices remain stable while assembling this packet.
    if let Some(model) = unsafe { packed_model(modelindex) } {
        // SAFETY: The server owns the lists, and ent outlives emission.
        unsafe { add_packed(model, ent) };
        return 1;
    }
    0
}

/// # Safety
/// `msg` is writable and disjoint from the supplied bytes.
#[inline(always)]
unsafe fn write_bytes(msg: *mut SizeBufC, bytes: &[u8]) {
    for &b in bytes {
        // SAFETY: Emit one byte into the live message, retaining overflow semantics.
        unsafe { MSG_WriteByte(msg, b as c_int) };
    }
}

/// SV_EmitMissileUpdate: svc_packmissile, the count, and five bytes per
/// missile, the high nibble of the last its type.
///
/// # Safety
/// `msg` is writable; the server owns the lists and queued edicts as in
/// `SV_EmitPackedEntities`.
unsafe fn emit_missile_update(msg: *mut SizeBufC) {
    // SAFETY: Only the server changes the bounded missile count.
    let n = unsafe { NUMMISSILES };
    if n == 0 {
        return;
    }

    // SAFETY: msg is the writable output for the packet under construction.
    unsafe {
        MSG_WriteByte(msg, hf().msg_packmissile);
        MSG_WriteByte(msg, n);
    }

    for i in 0..n as usize {
        // SAFETY: Each queued edict is live. End all borrows before writing.
        let bytes = unsafe {
            let ent = MISSILES[i];
            let origin = &*vp(ent, facts().v_origin).cast();
            packed::missile(origin, vf(ent, hf().v_scale))
        };
        // SAFETY: The local record is disjoint from the output buffer.
        unsafe { write_bytes(msg, &bytes) };
    }
}

/// SV_EmitRavenUpdate: svc_nails (overloaded for ravens), then each list as
/// its count and six bytes per raven.  Written when either list has any;
/// an empty first list still writes its zero count.
///
/// # Safety
/// `msg` is writable; the server owns the lists and queued edicts as in
/// `SV_EmitPackedEntities`.
unsafe fn emit_raven_update(msg: *mut SizeBufC) {
    // SAFETY: Both counts are server-owned and bounded by MAX_MISSILES.
    let (nr, nr2) = unsafe { (NUMRAVENS, NUMRAVEN2S) };
    if nr == 0 && nr2 == 0 {
        return;
    }

    // SAFETY: The two lists share this opcode in the live output buffer.
    unsafe { MSG_WriteByte(msg, hf().msg_nails) };
    for (n, first) in [(nr, true), (nr2, false)] {
        // SAFETY: Both counts go out, even when the first list is empty.
        unsafe { MSG_WriteByte(msg, n) };
        for i in 0..n as usize {
            // SAFETY: The selected prefix holds live edicts. Borrow the two
            // vectors only to construct this record, never across a write.
            let bytes = unsafe {
                let ent = if first { RAVENS[i] } else { RAVEN2S[i] };
                let w = facts();
                let origin = &*vp(ent, w.v_origin).cast();
                let angles = &*vp(ent, w.v_angles).cast();
                let frame = if first { Some(vf(ent, hf().v_frame)) } else { None };
                packed::raven(origin, angles, frame)
            };
            // SAFETY: The local record is disjoint from the output buffer.
            unsafe { write_bytes(msg, &bytes) };
        }
    }
}

/// SV_EmitPackedEntities: the missiles, then the ravens.
///
/// # Safety
/// `msg` is a writable packet buffer. The server exclusively owns the packed
/// queues and all queued edicts stay allocated until the writes finish.
#[no_mangle]
pub unsafe extern "C" fn SV_EmitPackedEntities(msg: *mut SizeBufC) {
    // SAFETY: The missile queue is live for this packet.
    unsafe { emit_missile_update(msg) };
    // SAFETY: The same packet and both raven queues are still live.
    unsafe { emit_raven_update(msg) };
}

// --- the packet entities (slice G2) -------------------------------------------

/// SV_ResolveAlphaField: find the gamecode's "alpha" field once per map,
/// after PR_LoadProgs; sv_alpha_field_ofs becomes its ddef_t's ofs, or -1.
///
/// # Safety
/// Call on the server thread after loading this map's progs. The definition
/// table and VM strings must remain valid and contain target-layout records.
#[no_mangle]
pub unsafe extern "C" fn SV_ResolveAlphaField() {
    let h = hf();
    // SAFETY: No other thread observes the map's cached field offset.
    unsafe { sv_alpha_field_ofs = -1 };

    // SAFETY: The VM is loaded; the count bounds the definition walk.
    let n = unsafe { ED_NumFieldDefs() };
    let mut i: c_int = 0;
    while i < n {
        // SAFETY: i is below the VM's definition count.
        let d = unsafe { ED_FieldDefAt(i) };
        // SAFETY: A present definition has a string id; the lookup returns
        // a terminated string or reports a VM error.
        if !d.is_null() && unsafe { c_str_is(PR_GetString(*d.add(h.ddef_s_name).cast::<c_int>()), b"alpha\0") } {
            // SAFETY: The matched definition's word offset belongs to this map.
            unsafe { sv_alpha_field_ofs = *d.add(h.ddef_ofs).cast::<c_int>() };
            return;
        }
        i += 1;
    }
}

/// `!strcmp (s, want)`, `want` NUL-terminated.
///
/// # Safety
/// `s` is a readable C string; `want` has exactly one NUL, at its end.
#[inline(always)]
unsafe fn c_str_is(s: *const c_char, want: &[u8]) -> bool {
    let s = s.cast::<u8>();
    for (k, &w) in want.iter().enumerate() {
        // SAFETY: All previous bytes matched non-NUL bytes of want.
        if unsafe { *s.add(k) } != w {
            return false;
        }
    }
    true
}

/// The model index this client sees for an FL_CLASS_DEPENDENT edict: the
/// model name with its fifth character from the end replaced by the
/// client's class digit ('1' for a class out of range), looked up again.
/// See the header on the names the C overflows with.
///
/// # Safety
/// `model` is a VM string id and `client` a live HW client on this server.
/// The host model table must remain initialized during lookup.
unsafe fn class_dependent_index(model: c_int, client: *mut u8) -> c_int {
    let h = hf();
    let mut new_name = [0u8; 256];
    // strcpy into a MAX_QPATH buffer
    // SAFETY: The active VM returns a terminated name or reports an error.
    let name = unsafe { PR_GetString(model) }.cast::<u8>();
    let cap = (h.max_qpath as usize).clamp(1, new_name.len()) - 1;
    let mut len = 0;
    while len < cap {
        // SAFETY: No earlier byte was NUL, so this byte is readable.
        let byte = unsafe { *name.add(len) };
        if byte == 0 {
            break;
        }
        new_name[len] = byte;
        len += 1;
    }
    new_name[len] = 0;
    if len >= 5 {
        // SAFETY: HW stores the class as an int at this target offset.
        let pc = unsafe { *client.add(h.client_playerclass).cast::<c_int>() };
        new_name[len - 5] = if pc <= 0 || pc > h.max_player_class {
            b'1'
        } else {
            (pc + 48) as u8
        };
    }
    // SAFETY: The bounded name remains terminated and live for the lookup.
    unsafe { SV_ModelIndex(new_name.as_ptr().cast::<c_char>()) }
}

// Split the two halves at the class-dependent model lookup so no borrowed
// frame, baseline or client can span that host call.
mod delta {
    #![forbid(unsafe_code)]

    use super::{c_int, EntityStateHw, SvEntsHwFacts};

    #[inline]
    pub(super) fn changes(h: &SvEntsHwFacts, from: &EntityStateHw, to: &EntityStateHw) -> c_int {
        // send an update
        let mut bits: c_int = 0;

        for i in 0..3 {
            let miss: f32 = to.origin[i] - from.origin[i];
            if (miss as f64) < -0.1 || (miss as f64) > 0.1 {
                bits |= h.u_origin1 << i;
            }
        }

        if to.angles[0] != from.angles[0] {
            bits |= h.u_angle1;
        }
        if to.angles[1] != from.angles[1] {
            bits |= h.u_angle2;
        }
        if to.angles[2] != from.angles[2] {
            bits |= h.u_angle3;
        }
        if to.colormap != from.colormap {
            bits |= h.u_colormap;
        }
        if to.skinnum != from.skinnum {
            bits |= h.u_skin;
        }
        if to.drawflags != from.drawflags {
            bits |= h.u_drawflags;
        }
        if to.frame != from.frame {
            bits |= h.u_frame;
        }
        if to.effects != from.effects {
            bits |= h.u_effects;
        }
        bits
    }

    #[inline]
    pub(super) fn finish(
        h: &SvEntsHwFacts, from: &EntityStateHw, to: &EntityStateHw,
        mut bits: c_int, temp_index: c_int, protocol: c_int,
    ) -> c_int {
        if temp_index != from.modelindex {
            bits |= h.u_model;
            if temp_index > 255 {
                bits |= h.u_model16;
            }
        }
        if to.scale != from.scale {
            bits |= h.u_scale;
        }
        if to.abslight != from.abslight {
            bits |= h.u_abslight;
        }

        // Protocols 24-26 have no U_ALPHA.  The gate is on the bit, so a client
        // on them gets exactly the bits it always did.
        if protocol >= h.protocol_hexenwail_1 && to.alpha != from.alpha {
            bits |= h.u_alpha;
        }

        if to.wpn_sound != 0 {
            // not delta'ed, sound gets cleared after send
            bits |= h.u_sound;
        }

        if bits & 0xff0000 != 0 {
            bits |= h.u_morebits2;
        }
        if bits & 511 != 0 {
            bits |= h.u_morebits;
        }
        bits
    }
}

/// SV_WriteDelta: one entity of a packetentities message, as a delta from
/// `from` (a baseline or the entity in the acknowledged frame).
///
/// # Safety
/// `from` and `to` address live, readable state records for `ent`. `client`
/// and `ent` have the active HW layouts, `msg` is writable and disjoint,
/// and all allocations remain valid across model lookups and message writes.
unsafe fn write_delta(
    from: *const EntityStateHw,
    to: *const EntityStateHw,
    msg: *mut SizeBufC,
    force: bool,
    ent: *mut u8,
    client: *mut u8,
) {
    let h = hf();
    // SAFETY: Only borrow these records for the initial pure comparison.
    let bits = unsafe { delta::changes(h, &*from, &*to) };
    // SAFETY: The live entity and its state use the current target tables.
    let (mut temp_index, model, flags) = unsafe {
        ((*to).modelindex, vi(ent, h.v_model), cvt_c(vf(ent, facts().v_flags)))
    };
    if (flags & h.fl_class_dependent) != 0 && model != 0 {
        // SAFETY: Resolve the nonzero string id for the active client.
        temp_index = unsafe { class_dependent_index(model, client) };
    }
    // SAFETY: Read the protocol and reborrow the records after the lookup.
    let bits = unsafe {
        let protocol = *client.add(h.client_protocol).cast::<c_int>();
        delta::finish(h, &*from, &*to, bits, temp_index, protocol)
    };
    // SAFETY: The output state is live even if the number is invalid.
    let number = unsafe { (*to).number };

    // write the message
    if number == 0 {
        // SAFETY: Literal format with no conversion arguments.
        unsafe { SV_Error(c"Unset entity number".as_ptr()) };
    }
    if number >= 512 {
        // SAFETY: Literal format with no conversion arguments.
        unsafe { SV_Error(c"Entity number >= 512".as_ptr()) };
    }

    if bits == 0 && !force {
        return; // nothing to send!
    }
    let i = number | (bits & !511);
    if i & h.u_remove != 0 {
        // SAFETY: Literal format with no conversion arguments.
        unsafe { Sys_Error(c"U_REMOVE".as_ptr()) };
    }
    // SAFETY: Emit the header and selected model into the live packet.
    unsafe {
        MSG_WriteShort(msg, i & 0xffff);

        if bits & h.u_morebits != 0 {
            MSG_WriteByte(msg, bits & 255);
        }
        if bits & h.u_morebits2 != 0 {
            MSG_WriteByte(msg, (bits >> 16) & 0xff);
        }
        if bits & h.u_model != 0 {
            if bits & h.u_model16 != 0 {
                MSG_WriteShort(msg, temp_index);
            } else {
                MSG_WriteByte(msg, temp_index);
            }
        }
    }
    // SAFETY: Read the live output fields at their corresponding wire positions.
    unsafe {
        if bits & h.u_frame != 0 {
            MSG_WriteByte(msg, (*to).frame);
        }
        if bits & h.u_colormap != 0 {
            MSG_WriteByte(msg, (*to).colormap);
        }
        if bits & h.u_skin != 0 {
            MSG_WriteByte(msg, (*to).skinnum);
        }
        if bits & h.u_drawflags != 0 {
            MSG_WriteByte(msg, (*to).drawflags);
        }
        if bits & h.u_effects != 0 {
            MSG_WriteLong(msg, (*to).effects);
        }
    }
    // SAFETY: Each vector has three components; read them between writes.
    unsafe {
        if bits & h.u_origin1 != 0 {
            MSG_WriteCoord(msg, (*to).origin[0]);
        }
        if bits & h.u_angle1 != 0 {
            MSG_WriteAngle(msg, (*to).angles[0]);
        }
        if bits & h.u_origin2 != 0 {
            MSG_WriteCoord(msg, (*to).origin[1]);
        }
        if bits & h.u_angle2 != 0 {
            MSG_WriteAngle(msg, (*to).angles[1]);
        }
        if bits & h.u_origin3 != 0 {
            MSG_WriteCoord(msg, (*to).origin[2]);
        }
        if bits & h.u_angle3 != 0 {
            MSG_WriteAngle(msg, (*to).angles[2]);
        }
    }
    // SAFETY: The state and disjoint output both remain live for the record tail.
    unsafe {
        if bits & h.u_scale != 0 {
            MSG_WriteByte(msg, (*to).scale);
        }
        if bits & h.u_abslight != 0 {
            MSG_WriteByte(msg, (*to).abslight);
        }
        // Between U_ABSLIGHT and U_SOUND: this order defines the wire format
        // for the alpha byte (sv_ents_hw_g2.c's comment says why).
        if bits & h.u_alpha != 0 {
            MSG_WriteByte(msg, (*to).alpha as c_int);
        }
        if bits & h.u_sound != 0 {
            MSG_WriteShort(msg, (*to).wpn_sound);
        }
    }
}

/// `&pack->entities[i]`, as the C indexes: no bounds check, and formed
/// without reading through `pack`, which is NULL for a frame with no delta
/// (see the header).
#[inline(always)]
fn entity_at(pack: *const PacketEntitiesHw, i: c_int) -> *const EntityStateHw {
    pack.cast::<u8>()
        .wrapping_add(core::mem::offset_of!(PacketEntitiesHw, entities))
        .wrapping_add((i as usize).wrapping_mul(core::mem::size_of::<EntityStateHw>()))
        .cast::<EntityStateHw>()
}

/// SV_EmitPacketEntities: `to` as a delta from the frame the client last
/// acknowledged (svc_deltapacketentities), or from the baselines when there
/// is none (svc_packetentities), ended by a zero short.
///
/// # Safety
/// `client` owns a valid target-layout frame ring. `to` and any acknowledged
/// frame have bounded counts of initialized packet states and map edict
/// numbers (or numbers rejected by EDICT_NUM). `msg` is disjoint and writable.
/// The server must preserve frame and edict storage throughout the merge.
#[no_mangle]
pub unsafe extern "C" fn SV_EmitPacketEntities(client: *mut u8, to: *const PacketEntitiesHw, msg: *mut SizeBufC) {
    let h = hf();
    let from: *const PacketEntitiesHw;
    let oldmax: c_int;

    // this is the frame that we are going to delta update from
    // SAFETY: This HW client has an initialized signed delta sequence.
    let delta_sequence = unsafe { *client.add(h.client_delta_sequence).cast::<c_int>() };
    if delta_sequence != -1 {
        // SAFETY: Mask the sequence to a slot of the active client's frame ring.
        unsafe {
            let fromframe = client.add(h.client_frames + (delta_sequence & h.update_mask) as usize * h.client_frame_size);
            from = fromframe.add(h.client_frame_entities).cast::<PacketEntitiesHw>();
            oldmax = (*from).num_entities;
        }
        // SAFETY: The delta header goes to the live output packet.
        unsafe {
            MSG_WriteByte(msg, h.msg_deltapacketentities);
            MSG_WriteByte(msg, delta_sequence);
        }
    } else {
        oldmax = 0; // no delta update
        from = core::ptr::null();

        // SAFETY: The full-update header uses the same writable buffer.
        unsafe { MSG_WriteByte(msg, h.msg_packetentities) };
    }

    let mut newindex: c_int = 0;
    let mut oldindex: c_int = 0;
    // SAFETY: The new frame is stable and disjoint from the message.
    let newmax = unsafe { (*to).num_entities };
    while newindex < newmax || oldindex < oldmax {
        let newnum = if newindex >= newmax {
            9999
        } else {
            // SAFETY: newindex is below the initialized new count.
            unsafe { (*entity_at(to, newindex)).number }
        };
        let oldnum = if oldindex >= oldmax {
            9999
        } else {
            // SAFETY: A positive old count implies a live delta frame.
            unsafe { (*entity_at(from, oldindex)).number }
        };

        if newnum == oldnum {
            // SAFETY: Resolve before reading either state; the VM rejects a
            // collision with the end marker even when there is no old frame.
            let ent = unsafe { EDICT_NUM(newnum) };
            // SAFETY: Successful resolution here implies both entries exist.
            unsafe { write_delta(entity_at(from, oldindex), entity_at(to, newindex), msg, false, ent, client) };
            oldindex += 1;
            newindex += 1;
            continue;
        }

        if newnum < oldnum {
            // SAFETY: New entries use the resolved edict's target-layout baseline.
            let ent = unsafe { EDICT_NUM(newnum) };
            // SAFETY: The new entry and its baseline remain live throughout the write.
            unsafe {
                write_delta(
                    ent.add(h.edict_baseline).cast::<EntityStateHw>(),
                    entity_at(to, newindex),
                    msg,
                    true,
                    ent,
                    client,
                );
            }
            newindex += 1;
            continue;
        }

        // the old entity isn't present in the new message
        // SAFETY: The old entry needs only a removal short in the live packet.
        unsafe { MSG_WriteShort(msg, oldnum | h.u_remove) };
        oldindex += 1;
    }

    // SAFETY: Terminate the packet entities on the same writable buffer.
    unsafe { MSG_WriteShort(msg, 0) }; // end of packetentities
}

// --- the inventory update (slice G3) ------------------------------------------

/// SV_WriteInventory: svc_update_inv with the SC1 and SC2 masks of every
/// inventory and stat field of `ent->v` that differs from `host_cl->old_v`
/// (every bit when `host_cl->send_all_v` is set, which it clears), then the
/// fields; nothing when no bit is set.  Either way `ent->v` is then copied
/// into `host_cl->old_v`.
///
/// # Safety
/// `host_cl` and `ent` use the active client's and edict's target layouts.
/// Their entvars are initialized and live throughout VM string lookups and
/// writes. The server exclusively owns old_v, send_all_v and the writable
/// message (which may be a separate member of `host_cl`).
#[no_mangle]
pub unsafe extern "C" fn SV_WriteInventory(host_cl: *mut u8, ent: *mut u8, msg: *mut SizeBufC) {
    let h = hf();
    // SAFETY: Immutable world offsets describe this map's entvars prefix.
    let w = unsafe { facts() };
    // SAFETY: The client and edict members are live at these target offsets.
    let (v, old, send_all_v) = unsafe {
        (ent.add(w.edict_v), host_cl.add(h.client_old_v), host_cl.add(h.client_send_all_v).cast::<c_int>())
    };

    // Two offsets come from the world facts rather than the HW target.
    macro_rules! member {
        (v_movetype) => { w.v_movetype };
        (v_flags) => { w.v_flags };
        ($field:ident) => { h.$field };
    }

    let mut sc1: c_int;
    let mut sc2: c_int;
    // SAFETY: send_all_v is a full-width C int, not a byte flag.
    if unsafe { *send_all_v } != 0 {
        // `sc1 = sc2 = 0xffffffff', an unsigned constant stored to an int
        sc1 = -1;
        sc2 = -1;
        // SAFETY: Clear only the active client's resend flag.
        unsafe { *send_all_v = 0 };
    } else {
        sc1 = 0;
        sc2 = 0;

        macro_rules! diff {
            ($mask:ident, $bit:ident, $offset:ident, $ty:ty) => {{
                let offset = member!($offset);
                // SAFETY: The shared inventory row supplies the exact type
                // for the same initialized field in both entvars records.
                let (current, prior) = unsafe { (*v.add(offset).cast::<$ty>(), *old.add(offset).cast::<$ty>()) };
                inventory::mark(&mut $mask, h.$bit, current, prior);
            }};
            ($bit:ident, $mask:ident, $n:literal, $field:ident, $offset:ident, $ty:ty, $wire:ident) => {
                diff!($mask, $bit, $offset, $ty);
            };
            ($bit:ident, $field:ident, $id:literal) => {
                diff!(sc1, $bit, $field, f32);
            };
        }
        inventory::stats!(diff, sc1);
        // the float against the double sv.time, compared in double
        // SAFETY: Read the live float and the server's double time in order.
        if unsafe { *v.add(h.v_teleport_time).cast::<f32>() as f64 > World_SvTime() } {
            sc1 |= h.sc1_teleport_time;
        }
        inventory::mana_experience!(diff, sc1);
        inventory::artifact_counts!(diff);
        inventory::equipment!(diff, sc1, sc2, byte);
        inventory::puzzles_and_limits!(diff, sc2);
    }

    if sc1 != 0 || sc2 != 0 {
        // SAFETY: Write the opcode and both masks to the active reliable buffer.
        unsafe {
            MSG_WriteByte(msg, h.msg_update_inv);
            inventory::write_masks(msg, sc1, sc2);
        }

        macro_rules! put {
            ($mask:ident, $bit:ident, $offset:ident, $ty:ty, $wire:ident) => {
                if $mask & h.$bit != 0 {
                    // SAFETY: This bit selects a typed entvars field. Read
                    // it before the matching write or VM string lookup.
                    unsafe { inventory::write_field!($wire, msg, *v.add(member!($offset)).cast::<$ty>()) };
                }
            };
            ($bit:ident, $mask:ident, $n:literal, $field:ident, $offset:ident, $ty:ty, $wire:ident) => {
                put!($mask, $bit, $offset, $ty, $wire);
            };
            ($bit:ident, $field:ident, $id:literal) => {
                put!(sc1, $bit, $field, f32, byte);
            };
        }
        inventory::stats!(put, sc1);
        // SC1_TELEPORT_TIME and the H2 timer bits carry no payload here.
        inventory::mana_experience!(put, sc1);
        inventory::artifact_counts!(put);
        inventory::equipment!(put, sc1, sc2, byte);
        inventory::puzzles_and_limits!(put, sc2);
    }

    // the C's `end:', reached with or without a message
    // SAFETY: Both records cover entvars_size bytes. Copy after all writes,
    // including the no-change case, but never after a non-returning error.
    unsafe { core::ptr::copy(v, old, h.entvars_size) };
}

// --- the players and the entity frame (slice G4) ------------------------------

/// `ent->v.<member>[i]` for a vec3_t member.
///
/// # Safety
/// `ent` contains the target vec3 at `member` and `i` is below three.
#[inline(always)]
unsafe fn vf3(ent: *mut u8, member: usize, i: usize) -> f32 {
    // SAFETY: The target vec3 has three readable, aligned components.
    unsafe { *vp(ent, member).add(i) }
}

use visibility::touches_pvs;

/// `dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE`.
///
/// # Safety
/// The server's mode and progs globals must be initialized for this map.
#[inline(always)]
unsafe fn siege() -> bool {
    // SAFETY: These accessors read only the current server's mode and progs.
    unsafe { SvEntsHw_DmMode() == hf().dm_siege && SvEntsHw_ProgsHaveSiege() != 0 }
}

mod player {
    #![forbid(unsafe_code)]

    use super::{c_int, SvEntsHwFacts, UsercmdC, PLAYER_MODELS};
    use core::ffi::c_long;

    // Keep the model-match latch across clients, including spectators.
    #[inline]
    pub(super) fn flags(
        h: &SvEntsHwFacts, modelindex: f32, pm: &[c_int; PLAYER_MODELS],
        playermodel: &mut bool, velocity: &[f32; 3], effects: c_long,
        skin: f32, siege: bool, health: f32, hull: f32, spectator: bool,
        personal: bool, weaponframe: f32, drawflags: f32, scale: f32,
        abslight: f32, wpn_sound: f32,
    ) -> c_int {
        let mut pflags = h.pf_msec | h.pf_command;
        if pm.iter().all(|&m| modelindex != m as f32) {
            pflags |= h.pf_model;
        } else {
            *playermodel = true;
        }

        for i in 0..3 {
            if velocity[i] != 0.0 {
                pflags |= h.pf_velocity1 << i;
            }
        }
        if effects & 0xff != 0 {
            pflags |= h.pf_effects;
        }
        if effects & 0xff00 != 0 {
            pflags |= h.pf_effects2;
        }
        if skin != 0.0 {
            // in siege, don't send skin if 2nd skin and using playermodel,
            // it will know on other side
            if !(siege && *playermodel && skin == 1.0) {
                pflags |= h.pf_skinnum;
            }
        }
        if health <= 0.0 {
            pflags |= h.pf_dead;
        }
        if hull == h.hull_crouch as f32 {
            pflags |= h.pf_crouch;
        }

        if spectator {
            // only sent origin and velocity to spectators
            pflags &= h.pf_velocity1 | h.pf_velocity2 | h.pf_velocity3;
        } else if personal {
            // don't send a lot of data on personal entity
            pflags &= !(h.pf_msec | h.pf_command);
            if weaponframe != 0.0 {
                pflags |= h.pf_weaponframe;
            }
        }
        if drawflags != 0.0 {
            pflags |= h.pf_drawflags;
        }
        if scale != 0.0 && scale as f64 != 1.0 {
            pflags |= h.pf_scale;
        }
        if abslight != 0.0 {
            pflags |= h.pf_abslight;
        }
        if wpn_sound != 0.0 {
            pflags |= h.pf_sound;
        }
        pflags
    }

    #[inline]
    pub(super) fn sanitize(cmd: &mut UsercmdC, corpse_yaw: Option<f32>) {
        if let Some(yaw) = corpse_yaw {
            // Keep the corpse's roll, as in the C writer.
            cmd.angles[0] = 0.0;
            cmd.angles[1] = yaw;
        }
        cmd.buttons = 0; // never send buttons
        cmd.impulse = 0; // never send impulses
    }
}

/// SV_WritePlayersToClient (the non-MGNET arm, the only one hwsv ever
/// compiled): svc_playerinfo for each spawned client `client` can see,
/// svc_player_sound for an EF_NODRAW one it can hear.
///
/// # Safety
/// `client` and `clent` form a live client/edict pair. The server's client
/// array, spawned edicts and PVS stay live through output to a disjoint
/// writable `msg`. Model indices and progs must belong to this map.
unsafe fn write_players_to_client(client: *mut u8, clent: *mut u8, pvs: *const u8, msg: *mut SizeBufC) {
    let h = hf();
    // SAFETY: The active server supplies the client array and world offsets.
    let (w, clients) = unsafe { (facts(), SvEntsHw_Clients()) };
    // Declared once for the whole loop in the C and never reset, so once any
    // client matches a player model every later one counts as matching.
    let mut playermodel = false;

    for j in 0..h.max_clients {
        // SAFETY: j is below the linked target's client count.
        let cl = unsafe { clients.add(j as usize * h.client_size) };
        // SAFETY: Every slot has a state; read other fields only if spawned.
        if unsafe { *cl.add(h.client_state).cast::<c_int>() } != h.cs_spawned {
            continue;
        }

        // SAFETY: Both client records are live; only copy scalar fields.
        let (ent, spectator, spec_track) = unsafe {
            (*cl.add(h.client_edict).cast::<*mut u8>(),
             *cl.add(h.client_spectator).cast::<c_int>() != 0,
             *client.add(h.client_spec_track).cast::<c_int>())
        };

        // ZOID visibility tracking
        let mut invis_level: c_int = 0;
        if ent != clent && !(spec_track != 0 && spec_track.wrapping_sub(1) == j) {
            // SAFETY: The spawned player's edict has a readable effects field.
            if cvt_c(unsafe { vf(ent, h.v_effects) }) & h.ef_nodraw != 0 {
                // SAFETY: Only consult the active viewer's class in siege mode.
                if unsafe { siege() && vf(clent, h.v_playerclass) == h.class_dwarf as f32 } {
                    invis_level = 0;
                } else {
                    invis_level = 1; // still can hear
                }
            } else if spectator {
                invis_level = 2; // no vis or weaponsound
            // SAFETY: The spawned edict's leaf list addresses this map's PVS.
            } else if !unsafe { touches_pvs(ent, pvs) } {
                invis_level = 2; // no vis or weaponsound
            }
        }

        if invis_level == 1 {
            // ok to send weaponsound
            // SAFETY: This spawned edict has a weapon sound field.
            let wpn_sound = unsafe { vf(ent, h.v_wpn_sound) };
            if wpn_sound != 0.0 {
                // SAFETY: Read the live origin as each coordinate goes to the writable packet.
                unsafe {
                    MSG_WriteByte(msg, h.msg_player_sound);
                    MSG_WriteByte(msg, j);
                    for i in 0..3 {
                        MSG_WriteCoord(msg, vf3(ent, w.v_origin, i));
                    }
                    MSG_WriteShort(msg, cvt_c(wpn_sound));
                }
            }
        }
        if invis_level > 0 {
            continue;
        }

        // SAFETY: Read scalar edict fields before the optional siege queries.
        let (modelindex, effects, skin) = unsafe {
            (vf(ent, w.v_modelindex), cvt_c_long(vf(ent, h.v_effects)), vf(ent, h.v_skin))
        };
        // SAFETY: Siege globals are live during frame generation. Preserve the
        // original short circuit before accessing them.
        let in_siege = skin != 0.0 && unsafe { siege() };
        // SAFETY: These fields remain live on the spawned player's edict.
        let (health, scale, abslight, wpn_sound) = unsafe {
            (vf(ent, h.v_health), vf(ent, h.v_scale), vf(ent, h.v_abslight), vf(ent, h.v_wpn_sound))
        };
        // SAFETY: The six model indices and the velocity vec3 are borrowed only
        // during pure flag selection. No reference escapes into a message call.
        let pflags = unsafe {
            player::flags(
                h, modelindex, &*(&raw const sv_playermodel), &mut playermodel,
                &*vp(ent, h.v_velocity).cast(), effects, skin, in_siege, health,
                vf(ent, w.v_hull), spectator, ent == clent, vf(ent, h.v_weaponframe),
                vf(ent, h.v_drawflags), scale, abslight, wpn_sound,
            )
        };

        // SAFETY: The output is writable; each field is loaded at its wire position.
        unsafe {
            MSG_WriteByte(msg, h.msg_playerinfo);
            MSG_WriteByte(msg, j);
            MSG_WriteShort(msg, pflags);

            for i in 0..3 {
                MSG_WriteCoord(msg, vf3(ent, w.v_origin, i));
            }

            MSG_WriteByte(msg, cvt_c(vf(ent, h.v_frame)));
        }

        if pflags & h.pf_msec != 0 {
            // SAFETY: The spawned client stores localtime as a double.
            let localtime = unsafe { *cl.add(h.client_localtime).cast::<f64>() };
            // SAFETY: The linked server supplies the active map's time.
            let mut msec = cvt_c_f64(1000.0 * (unsafe { World_SvTime() } - localtime));
            if msec > 255 {
                msec = 255;
            }
            // SAFETY: Append the low byte to the same live message.
            unsafe { MSG_WriteByte(msg, msec) };
        }

        if pflags & h.pf_command != 0 {
            // SAFETY: The target offset selects a full initialized usercmd_t.
            let mut cmd = unsafe { core::ptr::read(cl.add(h.client_lastcmd).cast::<UsercmdC>()) };
            // SAFETY: The corpse's angles vector supplies the second component.
            let yaw = (health <= 0.0).then(|| unsafe { vf3(ent, w.v_angles, 1) });
            player::sanitize(&mut cmd, yaw);
            // SAFETY: The command copy is local and live through this write.
            unsafe { MSG_WriteUsercmd(msg, &cmd, 0) };
        }

        for i in 0..3 {
            if pflags & (h.pf_velocity1 << i) != 0 {
                // SAFETY: i is a velocity component and msg remains live.
                unsafe { MSG_WriteShort(msg, cvt_c(vf3(ent, h.v_velocity, i))) };
            }
        }

        // SAFETY: Write selected scalar fields into the live player record.
        unsafe {
            if pflags & h.pf_model != 0 {
                MSG_WriteShort(msg, cvt_c(modelindex));
            }
            if pflags & h.pf_skinnum != 0 {
                MSG_WriteByte(msg, cvt_c(skin));
            }
            if pflags & h.pf_effects != 0 {
                MSG_WriteByte(msg, (effects & 0xff) as c_int);
            }
            if pflags & h.pf_effects2 != 0 {
                MSG_WriteByte(msg, ((effects & 0xff00) >> 8) as c_int);
            }
        }
        // SAFETY: The edict stays live for weapon and draw fields and the packet tail.
        unsafe {
            if pflags & h.pf_weaponframe != 0 {
                MSG_WriteByte(msg, cvt_c(vf(ent, h.v_weaponframe)));
            }
            if pflags & h.pf_drawflags != 0 {
                MSG_WriteByte(msg, cvt_c(vf(ent, h.v_drawflags)));
            }
            if pflags & h.pf_scale != 0 {
                MSG_WriteByte(msg, percent_byte(scale));
            }
            if pflags & h.pf_abslight != 0 {
                MSG_WriteByte(msg, percent_byte(abslight));
            }
            if pflags & h.pf_sound != 0 {
                MSG_WriteShort(msg, cvt_c(wpn_sound));
            }
        }
    }
}

/// The body of SV_WriteEntitiesToClient's entity loop for edict `e`: skip it
/// unless it has a model, is drawn and touches the PVS; offer it to the
/// packed lists; otherwise append its state to `pack` while there is room.
///
/// # Safety
/// `pack` is the server-owned active frame with a bounded initialized prefix.
/// `ent` is live through emission, with valid VM fields, model id and leaf
/// indices for `pvs`. Packed lists and model indices belong to this map.
#[inline]
unsafe fn add_to_frame(pack: *mut PacketEntitiesHw, e: c_int, ent: *mut u8, pvs: *const u8) {
    let h = hf();
    // SAFETY: The linked world table describes this arena.
    let w = unsafe { facts() };

    // ignore ents without visible models
    // SAFETY: The edict has the target's float model index and string id.
    let modelindex = unsafe { vf(ent, w.v_modelindex) };
    // SAFETY: Resolve the name only if this VM edict has a model.
    if !unsafe { visibility::has_model(modelindex, || vi(ent, h.v_model)) } {
        return;
    }

    // A full frame can still send packed projectiles. Keep the model
    // string lookup above (it can report errors), but skip the effects
    // and leaf walks for everything else.
    // SAFETY: Read the live packet count and this map's model indices.
    let n = unsafe { (*pack).num_entities };
    // SAFETY: The server does not switch maps during packet assembly.
    let packed = unsafe { packed_model(modelindex) };
    if n == h.max_packet_entities && packed.is_none() {
        return;
    }

    // SAFETY: The edict remains live after model lookup.
    if cvt_c(unsafe { vf(ent, h.v_effects) }) & h.ef_nodraw != 0 {
        return;
    }

    // SAFETY: The edict's leaf list addresses the active PVS row.
    if !unsafe { touches_pvs(ent, pvs) } {
        return; // not visible
    }

    if let Some(model) = packed {
        // SAFETY: This edict stays live through the later packed update.
        unsafe { add_packed(model, ent) };
        return; // added to the special update list
    }

    // SAFETY: The full-frame check and packed early return leave a free slot.
    // No callbacks occur while populating it from disjoint edict storage.
    let state = unsafe {
        (*pack).num_entities = n + 1;
        &mut (*pack).entities[n as usize]
    };

    state.number = e;
    state.flags = 0;
    // SAFETY: Both target vectors have three initialized floats.
    unsafe {
        for i in 0..3 {
            state.origin[i] = vf3(ent, w.v_origin, i);
        }
        for i in 0..3 {
            state.angles[i] = vf3(ent, w.v_angles, i);
        }
    }
    state.modelindex = cvt_c(modelindex);
    // SAFETY: These offsets all select float fields in the same entvars.
    unsafe {
        state.frame = cvt_c(vf(ent, h.v_frame));
        state.colormap = cvt_c(vf(ent, h.v_colormap));
        state.skinnum = cvt_c(vf(ent, h.v_skin));
        state.effects = cvt_c(vf(ent, h.v_effects));
        state.scale = percent_byte(vf(ent, h.v_scale));
        state.drawflags = cvt_c(vf(ent, h.v_drawflags));
        state.abslight = light_byte(vf(ent, h.v_abslight));
    }
    // "alpha" is progs-declared, not an entvars_t member: read through the
    // offset in floats SV_ResolveAlphaField found at map load, for every
    // client, since SV_WriteDelta alone decides who is sent it.
    // SAFETY: The map's cached offset is stable during packet construction.
    let ofs = unsafe { sv_alpha_field_ofs };
    state.alpha = if ofs >= 0 {
        // SAFETY: A resolved word offset addresses an initialized VM float.
        let a = unsafe { *ent.add(w.edict_v).wrapping_offset(ofs.wrapping_mul(4) as isize).cast::<f32>() };
        entalpha_encode(h.entalpha_default, a)
    } else {
        h.entalpha_default as u8
    };
    // SAFETY: Copy this frame's sound before the server clears transients.
    state.wpn_sound = cvt_c(unsafe { vf(ent, h.v_wpn_sound) });
}

/// SV_WriteEntitiesToClient: the players `client` can see, then every other
/// visible edict as packet entities (a delta from the frame it last
/// acknowledged) or a packed missile or raven.  Builds the frame for the
/// client's incoming sequence as it goes.
///
/// # Safety
/// Run on the server thread with a live client and writable disjoint packet.
/// The client ring, spawned edicts, map, progs and model tables must have
/// matching target layouts. Keep those allocations, leaf lists and VM field
/// offsets valid through emission. This snapshot owns the scratch PVS and
/// packed lists exclusively and must not be re-entered.
#[no_mangle]
pub unsafe extern "C" fn SV_WriteEntitiesToClient(client: *mut u8, msg: *mut SizeBufC) {
    let h = hf();
    // SAFETY: The target tables, sequence and client edict are live on this map.
    let (w, sequence, clent) = unsafe {
        let sequence = *client.add(h.client_incoming_sequence).cast::<c_int>();
        (facts(), sequence, *client.add(h.client_edict).cast::<*mut u8>())
    };
    // SAFETY: The mask selects the current frame within the client's ring.
    let frame = unsafe { client.add(h.client_frames + (sequence & h.update_mask) as usize * h.client_frame_size) };
    // SAFETY: Both client view vectors are initialized in the active layout.
    let org = unsafe { visibility::eye(vp(clent, w.v_origin), vp(clent, w.v_view_ofs)) };
    // SAFETY: The local eye is a vec3 and this writer owns the scratch row.
    let pvs = unsafe { SV_FatPVS(org.as_ptr()) };

    // SAFETY: The live client pair and current PVS remain valid for the player pass.
    unsafe { write_players_to_client(client, clent, pvs, msg) };

    // SAFETY: The target frame contains this writable packet_entities_t.
    let pack = unsafe { frame.add(h.client_frame_entities).cast::<PacketEntitiesHw>() };
    // SAFETY: Begin an empty frame before processing non-player edicts.
    unsafe { (*pack).num_entities = 0 };
    // SAFETY: This snapshot owns the three packed lists.
    unsafe { SV_ClearPackedEntities() };

    // EDICT_NUM runs (and can stop the server) even when the loop does not
    // SAFETY: The running VM supplies the edict stride for this map.
    let edict_size = unsafe { SvEntsHw_EdictSize() } as isize;
    let mut e = h.max_clients + 1;
    // SAFETY: The checked lookup returns the arena slot or reports an error.
    let mut ent = unsafe { EDICT_NUM(e) };
    // SAFETY: Packet assembly preserves the edict arena and active count.
    let end = unsafe { SvEntsHw_NumEdicts() };
    while e < end {
        // SAFETY: e is within the active arena at the VM stride.
        unsafe { add_to_frame(pack, e, ent, pvs) };
        e += 1;
        ent = ent.wrapping_offset(edict_size);
    }

    // SAFETY: The build pass initialized the packet's counted prefix.
    unsafe { SV_EmitPacketEntities(client, pack, msg) };

    // SAFETY: All queued edicts are still live in the same arena.
    unsafe { SV_EmitPackedEntities(msg) };
}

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
// SV_WriteDelta stays private.  sv_alpha_field_ofs, which
// SV_WriteEntitiesToClient reads per entity, is sv_ents_hw_target.c's storage
// now (extern in server.h), so that caller still reads a global.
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
// the world model's leaf count, CONTENTS_SOLID, the two svc numbers and the
// fat PVS storage from engine/rust/sv_ents_hw_target.c, compiled with hwsv's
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

use core::ffi::{c_char, c_int, c_long};

use crate::msg_io::{
    MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteLong, MSG_WriteShort,
    MSG_WriteString, MSG_WriteUsercmd, UsercmdC,
};
use crate::sizebuf::SizeBufC;
use crate::c_cast::cvt_c;
use crate::world_hull::facts;

/// sv_ents.c's `MAX_MISSILES`: the length of each of the three lists.
const MAX_MISSILES: usize = 32;

/// sv_ents_hw_target.h's `sv_ents_hw_facts_t`.
#[repr(C)]
pub struct SvEntsHwFacts {
    pub model_numleafs: usize,
    pub v_frame: usize,
    pub v_scale: usize,
    pub fatpvs_size: usize,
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
    pub v_cnt_torch: usize,
    pub v_cnt_h_boost: usize,
    pub v_cnt_sh_boost: usize,
    pub v_cnt_mana_boost: usize,
    pub v_cnt_teleport: usize,
    pub v_cnt_tome: usize,
    pub v_cnt_summon: usize,
    pub v_cnt_invisibility: usize,
    pub v_cnt_glyph: usize,
    pub v_cnt_haste: usize,
    pub v_cnt_blast: usize,
    pub v_cnt_polymorph: usize,
    pub v_cnt_flight: usize,
    pub v_cnt_cubeofforce: usize,
    pub v_cnt_invincibility: usize,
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
accessor!(SvEntsHwFacts_offsetof_fatpvs_size, core::mem::offset_of!(SvEntsHwFacts, fatpvs_size));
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

extern "C" {
    static SvEntsHw_TargetFacts: SvEntsHwFacts;
    fn SvEntsHw_FatPvs() -> *mut u8;
    fn World_SvWorldModel() -> *mut u8;

    /// sv_send_hw_target.c's model indices, set per map by SV_FindModelNumbers.
    static sv_magicmissmodel: c_int;
    static sv_ravenmodel: c_int;
    static sv_raven2model: c_int;

    fn Mod_LeafPVS(leaf: *mut u8, model: *mut u8) -> *mut u8;
    /// engine/hexenworld/server/host.h, FUNC_NORETURN.
    fn SV_Error(fmt: *const c_char, ...) -> !;

    // slice G2
    /// sv_ents.c's `sv_alpha_field_ofs`, sv_ents_hw_target.c's storage.
    static mut sv_alpha_field_ofs: c_int;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn ED_NumFieldDefs() -> c_int;
    fn ED_FieldDefAt(i: c_int) -> *mut u8;
    fn PR_GetString(num: c_int) -> *const c_char;
    /// pr_edict.c's: Host_Error (SV_Error in hwsv) outside sv_max_edicts.
    fn EDICT_NUM(n: c_int) -> *mut u8;
    /// HexenWorld's sv_init.c: SV_Error for a model not precached.
    fn SV_ModelIndex(name: *const c_char) -> c_int;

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
unsafe fn hf() -> &'static SvEntsHwFacts {
    &*(&raw const SvEntsHw_TargetFacts)
}

/// `ent->v.<member>` for a float member.
#[inline(always)]
unsafe fn vf(ent: *mut u8, member: usize) -> f32 {
    *ent.add(facts().edict_v + member).cast::<f32>()
}

// --- the fat PVS --------------------------------------------------------------

/// SV_AddToFatPVS: OR in the PVS of every leaf within 8 units of `org`.
unsafe fn add_to_fat_pvs(org: *const f32, mut node: *mut u8, fat: &mut [u8], mut filled: bool) -> bool {
    let f = facts();
    loop {
        // if this is a leaf, accumulate the pvs bits
        let contents = *node.add(f.node_contents).cast::<c_int>();
        if contents < 0 {
            if contents != hf().contents_solid {
                let pvs = Mod_LeafPVS(node, World_SvWorldModel());
                // Mod_LeafPVS returns separate scratch storage. Consume it
                // before the next leaf overwrites it. The first row replaces
                // both the initial clear and an OR into zeroes.
                let row = core::slice::from_raw_parts(pvs, fat.len());
                if !filled {
                    fat.copy_from_slice(row);
                    return true;
                }
                for (dst, src) in fat.iter_mut().zip(row) {
                    *dst |= *src;
                }
            }
            return filled;
        }

        let plane = *node.add(f.node_plane).cast::<*const f32>();
        // mplane_t: normal[3] then dist
        let d = (*org * *plane + *org.add(1) * *plane.add(1) + *org.add(2) * *plane.add(2))
            - *plane.add(3);
        let children = node.add(f.node_children).cast::<*mut u8>();
        if d > 8.0 {
            node = *children;
        } else if d < -8.0 {
            node = *children.add(1);
        } else {
            // go down both
            filled = add_to_fat_pvs(org, *children, fat, filled);
            node = *children.add(1);
        }
    }
}

/// SV_FatPVS: the inclusive OR of the PVS of every leaf within 8 units of
/// `org`.
#[no_mangle]
pub unsafe extern "C" fn SV_FatPVS(org: *const f32) -> *mut u8 {
    let world = World_SvWorldModel();
    let n = (*world.add(hf().model_numleafs).cast::<c_int>()).wrapping_add(31) >> 3;
    // The one departure (see the header): the C wrote past its buffer here.
    // A negative count, which no world has, would have been a memset of
    // ~2^64 bytes; it stops here too.
    if n as u32 as usize > hf().fatpvs_size {
        SV_Error(
            c"SV_FatPVS: %i fat PVS bytes, more than the %i there is room for".as_ptr(),
            n,
            hf().fatpvs_size as c_int,
        );
    }
    let fat = core::slice::from_raw_parts_mut(SvEntsHw_FatPvs(), n as usize);
    let root = *world.add(facts().model_nodes).cast::<*mut u8>();
    if !add_to_fat_pvs(org, root, fat, false) {
        fat.fill(0); // only solid leaves
    }
    fat.as_mut_ptr()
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
#[no_mangle]
pub unsafe extern "C" fn SV_ClearPackedEntities() {
    *(&raw mut NUMMISSILES) = 0;
    *(&raw mut NUMRAVENS) = 0;
    *(&raw mut NUMRAVEN2S) = 0;
}

/// Append `ent` to `list` unless it is full.
#[inline(always)]
unsafe fn add_to(list: *mut [*mut u8; MAX_MISSILES], count: *mut c_int, ent: *mut u8) {
    if *count == MAX_MISSILES as c_int {
        return;
    }
    (*list)[*count as usize] = ent;
    *count += 1;
}

enum PackedModel {
    Missile,
    Raven,
    Raven2,
}

#[inline]
unsafe fn packed_model(modelindex: f32) -> Option<PackedModel> {
    if modelindex == *(&raw const sv_magicmissmodel) as f32 {
        return Some(PackedModel::Missile);
    }
    if modelindex == *(&raw const sv_ravenmodel) as f32 {
        return Some(PackedModel::Raven);
    }
    if modelindex == *(&raw const sv_raven2model) as f32 {
        return Some(PackedModel::Raven2);
    }
    None
}

#[inline]
unsafe fn add_packed(model: PackedModel, ent: *mut u8) {
    match model {
        PackedModel::Missile => add_to(&raw mut MISSILES, &raw mut NUMMISSILES, ent),
        PackedModel::Raven => add_to(&raw mut RAVENS, &raw mut NUMRAVENS, ent),
        PackedModel::Raven2 => add_to(&raw mut RAVEN2S, &raw mut NUMRAVEN2S, ent),
    }
}

/// SV_AddMissileUpdate: true if `ent` is one of the three packed models,
/// whether or not its list had room.
#[no_mangle]
pub unsafe extern "C" fn SV_AddMissileUpdate(ent: *mut u8) -> c_int {
    let modelindex = vf(ent, facts().v_modelindex);
    if let Some(model) = packed_model(modelindex) {
        add_packed(model, ent);
        return 1;
    }
    0
}

/// `(int)(ent->v.origin[i] + 4096) >> 1` for the three axes: 12 bits each
/// on the wire, at two-unit resolution.
#[inline(always)]
unsafe fn packed_origin(ent: *mut u8) -> [c_int; 3] {
    let o = ent.add(facts().edict_v + facts().v_origin).cast::<f32>();
    [
        cvt_c(*o + 4096.0) >> 1,
        cvt_c(*o.add(1) + 4096.0) >> 1,
        cvt_c(*o.add(2) + 4096.0) >> 1,
    ]
}

/// `ent->v.angles[i]`.
#[inline(always)]
unsafe fn angle(ent: *mut u8, i: usize) -> f32 {
    *ent.add(facts().edict_v + facts().v_angles).cast::<f32>().add(i)
}

/// The first five bytes of every packed record: x, y and z in 12 bits each,
/// and `top` in the high nibble of the fifth.
#[inline(always)]
fn pack_xyz(xyz: [c_int; 3], top: c_int) -> [u8; 5] {
    let [x, y, z] = xyz;
    [
        x as u8,
        ((x >> 8) | (y << 4)) as u8,
        (y >> 4) as u8,
        z as u8,
        ((z >> 8) | (top << 4)) as u8,
    ]
}

#[inline(always)]
unsafe fn write_bytes(msg: *mut SizeBufC, bytes: &[u8]) {
    for &b in bytes {
        MSG_WriteByte(msg, b as c_int);
    }
}

/// SV_EmitMissileUpdate: svc_packmissile, the count, and five bytes per
/// missile, the high nibble of the last its type.
unsafe fn emit_missile_update(msg: *mut SizeBufC) {
    let n = *(&raw const NUMMISSILES);
    if n == 0 {
        return;
    }

    MSG_WriteByte(msg, hf().msg_packmissile);
    MSG_WriteByte(msg, n);

    let missiles = &*(&raw const MISSILES);
    for &ent in &missiles[..n as usize] {
        let scale = vf(ent, hf().v_scale);
        let kind = if ((scale as f64) - 0.1).abs() < 0.05 {
            1 // assume ice mace
        } else {
            2 // assume magic missile
        };
        write_bytes(msg, &pack_xyz(packed_origin(ent), kind));
    }
}

/// SV_EmitRavenUpdate: svc_nails (overloaded for ravens), then each list as
/// its count and six bytes per raven.  Written when either list has any;
/// an empty first list still writes its zero count.
unsafe fn emit_raven_update(msg: *mut SizeBufC) {
    let nr = *(&raw const NUMRAVENS);
    let nr2 = *(&raw const NUMRAVEN2S);
    if nr == 0 && nr2 == 0 {
        return;
    }

    MSG_WriteByte(msg, hf().msg_nails); // svc nails overloaded for ravens
    MSG_WriteByte(msg, nr);

    let ravens = &*(&raw const RAVENS);
    for &ent in &ravens[..nr as usize] {
        let p = cvt_c(16.0 * angle(ent, 0) / 360.0) & 15;
        let frame = cvt_c(vf(ent, hf().v_frame)) & 7;
        let yaw = cvt_c(32.0 * angle(ent, 1) / 360.0) & 31;
        let b = pack_xyz(packed_origin(ent), p);
        write_bytes(msg, &[b[0], b[1], b[2], b[3], b[4], (yaw | (frame << 5)) as u8]);
    }
    MSG_WriteByte(msg, nr2);

    let raven2s = &*(&raw const RAVEN2S);
    for &ent in &raven2s[..nr2 as usize] {
        let p = cvt_c(16.0 * angle(ent, 0) / 360.0) & 15;
        let yaw = cvt_c(256.0 * angle(ent, 1) / 360.0) & 255;
        let b = pack_xyz(packed_origin(ent), p);
        write_bytes(msg, &[b[0], b[1], b[2], b[3], b[4], yaw as u8]);
    }
}

/// SV_EmitPackedEntities: the missiles, then the ravens.
#[no_mangle]
pub unsafe extern "C" fn SV_EmitPackedEntities(msg: *mut SizeBufC) {
    emit_missile_update(msg);
    emit_raven_update(msg);
}

// --- the packet entities (slice G2) -------------------------------------------

/// SV_ResolveAlphaField: find the gamecode's "alpha" field once per map,
/// after PR_LoadProgs; sv_alpha_field_ofs becomes its ddef_t's ofs, or -1.
#[no_mangle]
pub unsafe extern "C" fn SV_ResolveAlphaField() {
    let h = hf();
    *(&raw mut sv_alpha_field_ofs) = -1;

    let n = ED_NumFieldDefs();
    let mut i: c_int = 0;
    while i < n {
        let d = ED_FieldDefAt(i);
        if !d.is_null() && c_str_is(PR_GetString(*d.add(h.ddef_s_name).cast::<c_int>()), b"alpha\0") {
            *(&raw mut sv_alpha_field_ofs) = *d.add(h.ddef_ofs).cast::<c_int>();
            return;
        }
        i += 1;
    }
}

/// `!strcmp (s, want)`, `want` NUL-terminated.
#[inline(always)]
unsafe fn c_str_is(s: *const c_char, want: &[u8]) -> bool {
    let s = s.cast::<u8>();
    for (k, &w) in want.iter().enumerate() {
        if *s.add(k) != w {
            return false;
        }
    }
    true
}

/// The model index this client sees for an FL_CLASS_DEPENDENT edict: the
/// model name with its fifth character from the end replaced by the
/// client's class digit ('1' for a class out of range), looked up again.
/// See the header on the names the C overflows with.
unsafe fn class_dependent_index(model: c_int, client: *mut u8) -> c_int {
    let h = hf();
    let mut new_name = [0u8; 256];
    // strcpy into a MAX_QPATH buffer
    let name = PR_GetString(model).cast::<u8>();
    let cap = (h.max_qpath as usize).clamp(1, new_name.len()) - 1;
    let mut len = 0;
    while len < cap && *name.add(len) != 0 {
        new_name[len] = *name.add(len);
        len += 1;
    }
    new_name[len] = 0;
    if len >= 5 {
        let pc = *client.add(h.client_playerclass).cast::<c_int>();
        new_name[len - 5] = if pc <= 0 || pc > h.max_player_class {
            b'1'
        } else {
            (pc + 48) as u8
        };
    }
    SV_ModelIndex(new_name.as_ptr().cast::<c_char>())
}

/// SV_WriteDelta: one entity of a packetentities message, as a delta from
/// `from` (a baseline or the entity in the acknowledged frame).
unsafe fn write_delta(
    from: *const EntityStateHw,
    to: *const EntityStateHw,
    msg: *mut SizeBufC,
    force: bool,
    ent: *mut u8,
    client: *mut u8,
) {
    let h = hf();
    let w = facts();
    let from = &*from;
    let to = &*to;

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

    let mut temp_index = to.modelindex;
    let model = *ent.add(w.edict_v + h.v_model).cast::<c_int>();
    if (cvt_c(vf(ent, w.v_flags)) & h.fl_class_dependent) != 0 && model != 0 {
        temp_index = class_dependent_index(model, client);
    }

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
    if *client.add(h.client_protocol).cast::<c_int>() >= h.protocol_hexenwail_1 && to.alpha != from.alpha {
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

    // write the message
    if to.number == 0 {
        SV_Error(c"Unset entity number".as_ptr());
    }
    if to.number >= 512 {
        SV_Error(c"Entity number >= 512".as_ptr());
    }

    if bits == 0 && !force {
        return; // nothing to send!
    }
    let i = to.number | (bits & !511);
    if i & h.u_remove != 0 {
        Sys_Error(c"U_REMOVE".as_ptr());
    }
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
    if bits & h.u_frame != 0 {
        MSG_WriteByte(msg, to.frame);
    }
    if bits & h.u_colormap != 0 {
        MSG_WriteByte(msg, to.colormap);
    }
    if bits & h.u_skin != 0 {
        MSG_WriteByte(msg, to.skinnum);
    }
    if bits & h.u_drawflags != 0 {
        MSG_WriteByte(msg, to.drawflags);
    }
    if bits & h.u_effects != 0 {
        MSG_WriteLong(msg, to.effects);
    }
    if bits & h.u_origin1 != 0 {
        MSG_WriteCoord(msg, to.origin[0]);
    }
    if bits & h.u_angle1 != 0 {
        MSG_WriteAngle(msg, to.angles[0]);
    }
    if bits & h.u_origin2 != 0 {
        MSG_WriteCoord(msg, to.origin[1]);
    }
    if bits & h.u_angle2 != 0 {
        MSG_WriteAngle(msg, to.angles[1]);
    }
    if bits & h.u_origin3 != 0 {
        MSG_WriteCoord(msg, to.origin[2]);
    }
    if bits & h.u_angle3 != 0 {
        MSG_WriteAngle(msg, to.angles[2]);
    }
    if bits & h.u_scale != 0 {
        MSG_WriteByte(msg, to.scale);
    }
    if bits & h.u_abslight != 0 {
        MSG_WriteByte(msg, to.abslight);
    }
    // Between U_ABSLIGHT and U_SOUND: this order defines the wire format
    // for the alpha byte (sv_ents_hw_g2.c's comment says why).
    if bits & h.u_alpha != 0 {
        MSG_WriteByte(msg, to.alpha as c_int);
    }
    if bits & h.u_sound != 0 {
        MSG_WriteShort(msg, to.wpn_sound);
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
#[no_mangle]
pub unsafe extern "C" fn SV_EmitPacketEntities(client: *mut u8, to: *const PacketEntitiesHw, msg: *mut SizeBufC) {
    let h = hf();
    let from: *const PacketEntitiesHw;
    let oldmax: c_int;

    // this is the frame that we are going to delta update from
    let delta_sequence = *client.add(h.client_delta_sequence).cast::<c_int>();
    if delta_sequence != -1 {
        let fromframe = client.add(h.client_frames + (delta_sequence & h.update_mask) as usize * h.client_frame_size);
        from = fromframe.add(h.client_frame_entities).cast::<PacketEntitiesHw>();
        oldmax = (*from).num_entities;

        MSG_WriteByte(msg, h.msg_deltapacketentities);
        MSG_WriteByte(msg, delta_sequence);
    } else {
        oldmax = 0; // no delta update
        from = core::ptr::null();

        MSG_WriteByte(msg, h.msg_packetentities);
    }

    let mut newindex: c_int = 0;
    let mut oldindex: c_int = 0;
    while newindex < (*to).num_entities || oldindex < oldmax {
        let newnum = if newindex >= (*to).num_entities {
            9999
        } else {
            (*entity_at(to, newindex)).number
        };
        let oldnum = if oldindex >= oldmax {
            9999
        } else {
            (*entity_at(from, oldindex)).number
        };

        if newnum == oldnum {
            // delta update from old position
            let ent = EDICT_NUM(newnum);
            write_delta(entity_at(from, oldindex), entity_at(to, newindex), msg, false, ent, client);
            oldindex += 1;
            newindex += 1;
            continue;
        }

        if newnum < oldnum {
            // this is a new entity, send it from the baseline
            let ent = EDICT_NUM(newnum);
            write_delta(
                ent.add(h.edict_baseline).cast::<EntityStateHw>(),
                entity_at(to, newindex),
                msg,
                true,
                ent,
                client,
            );
            newindex += 1;
            continue;
        }

        // the old entity isn't present in the new message
        MSG_WriteShort(msg, oldnum | h.u_remove);
        oldindex += 1;
    }

    MSG_WriteShort(msg, 0); // end of packetentities
}

// --- the inventory update (slice G3) ------------------------------------------

/// `ent->v.<member> != host_cl->old_v.<member>` for a float member: a float
/// compare, so -0.0 equals 0.0 and a NaN differs from everything.
#[inline(always)]
unsafe fn f_changed(v: *const u8, old: *const u8, member: usize) -> bool {
    *v.add(member).cast::<f32>() != *old.add(member).cast::<f32>()
}

/// The same for an int member (cameramode, the string_t puzzle pieces).
#[inline(always)]
unsafe fn i_changed(v: *const u8, old: *const u8, member: usize) -> bool {
    *v.add(member).cast::<c_int>() != *old.add(member).cast::<c_int>()
}

/// SV_WriteInventory: svc_update_inv with the SC1 and SC2 masks of every
/// inventory and stat field of `ent->v` that differs from `host_cl->old_v`
/// (every bit when `host_cl->send_all_v` is set, which it clears), then the
/// fields; nothing when no bit is set.  Either way `ent->v` is then copied
/// into `host_cl->old_v`.
#[no_mangle]
pub unsafe extern "C" fn SV_WriteInventory(host_cl: *mut u8, ent: *mut u8, msg: *mut SizeBufC) {
    let h = hf();
    let w = facts();
    let v = ent.add(w.edict_v);
    let old = host_cl.add(h.client_old_v);
    let send_all_v = host_cl.add(h.client_send_all_v).cast::<c_int>();

    let mut sc1: c_int;
    let mut sc2: c_int;
    if *send_all_v != 0 {
        // `sc1 = sc2 = 0xffffffff', an unsigned constant stored to an int
        sc1 = -1;
        sc2 = -1;
        *send_all_v = 0;
    } else {
        sc1 = 0;
        sc2 = 0;

        macro_rules! diff {
            ($sc:ident, $changed:ident, $member:expr, $bit:ident) => {
                if $changed(v, old, $member) {
                    $sc |= h.$bit;
                }
            };
        }
        diff!(sc1, f_changed, h.v_health, sc1_health);
        diff!(sc1, f_changed, h.v_level, sc1_level);
        diff!(sc1, f_changed, h.v_intelligence, sc1_intelligence);
        diff!(sc1, f_changed, h.v_wisdom, sc1_wisdom);
        diff!(sc1, f_changed, h.v_strength, sc1_strength);
        diff!(sc1, f_changed, h.v_dexterity, sc1_dexterity);
        // the float against the double sv.time, compared in double
        if *v.add(h.v_teleport_time).cast::<f32>() as f64 > World_SvTime() {
            sc1 |= h.sc1_teleport_time;
        }

        diff!(sc1, f_changed, h.v_bluemana, sc1_bluemana);
        diff!(sc1, f_changed, h.v_greenmana, sc1_greenmana);
        diff!(sc1, f_changed, h.v_experience, sc1_experience);
        diff!(sc1, f_changed, h.v_cnt_torch, sc1_cnt_torch);
        diff!(sc1, f_changed, h.v_cnt_h_boost, sc1_cnt_h_boost);
        diff!(sc1, f_changed, h.v_cnt_sh_boost, sc1_cnt_sh_boost);
        diff!(sc1, f_changed, h.v_cnt_mana_boost, sc1_cnt_mana_boost);
        diff!(sc1, f_changed, h.v_cnt_teleport, sc1_cnt_teleport);
        diff!(sc1, f_changed, h.v_cnt_tome, sc1_cnt_tome);
        diff!(sc1, f_changed, h.v_cnt_summon, sc1_cnt_summon);
        diff!(sc1, f_changed, h.v_cnt_invisibility, sc1_cnt_invisibility);
        diff!(sc1, f_changed, h.v_cnt_glyph, sc1_cnt_glyph);
        diff!(sc1, f_changed, h.v_cnt_haste, sc1_cnt_haste);
        diff!(sc1, f_changed, h.v_cnt_blast, sc1_cnt_blast);
        diff!(sc1, f_changed, h.v_cnt_polymorph, sc1_cnt_polymorph);
        diff!(sc1, f_changed, h.v_cnt_flight, sc1_cnt_flight);
        diff!(sc1, f_changed, h.v_cnt_cubeofforce, sc1_cnt_cubeofforce);
        diff!(sc1, f_changed, h.v_cnt_invincibility, sc1_cnt_invincibility);
        diff!(sc1, f_changed, h.v_artifact_active, sc1_artifact_active);
        diff!(sc1, f_changed, h.v_artifact_low, sc1_artifact_low);
        diff!(sc1, f_changed, w.v_movetype, sc1_movetype);
        diff!(sc1, i_changed, h.v_cameramode, sc1_cameramode);
        diff!(sc1, f_changed, h.v_hasted, sc1_hasted);
        diff!(sc1, f_changed, h.v_inventory, sc1_inventory);
        diff!(sc1, f_changed, h.v_rings_active, sc1_rings_active);

        diff!(sc2, f_changed, h.v_rings_low, sc2_rings_low);
        diff!(sc2, f_changed, h.v_armor_amulet, sc2_amulet);
        diff!(sc2, f_changed, h.v_armor_bracer, sc2_bracer);
        diff!(sc2, f_changed, h.v_armor_breastplate, sc2_breastplate);
        diff!(sc2, f_changed, h.v_armor_helmet, sc2_helmet);
        diff!(sc2, f_changed, h.v_ring_flight, sc2_flight_t);
        diff!(sc2, f_changed, h.v_ring_water, sc2_water_t);
        diff!(sc2, f_changed, h.v_ring_turning, sc2_turning_t);
        diff!(sc2, f_changed, h.v_ring_regeneration, sc2_regen_t);
        diff!(sc2, i_changed, h.v_puzzle_inv1, sc2_puzzle1);
        diff!(sc2, i_changed, h.v_puzzle_inv2, sc2_puzzle2);
        diff!(sc2, i_changed, h.v_puzzle_inv3, sc2_puzzle3);
        diff!(sc2, i_changed, h.v_puzzle_inv4, sc2_puzzle4);
        diff!(sc2, i_changed, h.v_puzzle_inv5, sc2_puzzle5);
        diff!(sc2, i_changed, h.v_puzzle_inv6, sc2_puzzle6);
        diff!(sc2, i_changed, h.v_puzzle_inv7, sc2_puzzle7);
        diff!(sc2, i_changed, h.v_puzzle_inv8, sc2_puzzle8);
        diff!(sc2, f_changed, h.v_max_health, sc2_maxhealth);
        diff!(sc2, f_changed, h.v_max_mana, sc2_maxmana);
        diff!(sc2, f_changed, w.v_flags, sc2_flags);
    }

    if sc1 != 0 || sc2 != 0 {
        MSG_WriteByte(msg, h.msg_update_inv);

        // `byte test': one bit per non-zero byte of sc1, then of sc2
        let mut test: c_int = 0;
        for k in 0..4 {
            if (sc1 as u32 >> (8 * k)) & 0xff != 0 {
                test |= 1 << k;
            }
            if (sc2 as u32 >> (8 * k)) & 0xff != 0 {
                test |= 16 << k;
            }
        }

        MSG_WriteByte(msg, test);

        for k in 0..4 {
            if test & (1 << k) != 0 {
                MSG_WriteByte(msg, (sc1 >> (8 * k)) & 0xff);
            }
        }
        for k in 0..4 {
            if test & (16 << k) != 0 {
                MSG_WriteByte(msg, (sc2 >> (8 * k)) & 0xff);
            }
        }

        let fv = |member: usize| *v.add(member).cast::<f32>();
        let iv = |member: usize| *v.add(member).cast::<c_int>();
        macro_rules! put {
            ($sc:ident, $bit:ident, $write:ident, $value:expr) => {
                if $sc & h.$bit != 0 {
                    $write(msg, $value);
                }
            };
        }
        put!(sc1, sc1_health, MSG_WriteShort, cvt_c(fv(h.v_health)));
        put!(sc1, sc1_level, MSG_WriteByte, cvt_c(fv(h.v_level)));
        put!(sc1, sc1_intelligence, MSG_WriteByte, cvt_c(fv(h.v_intelligence)));
        put!(sc1, sc1_wisdom, MSG_WriteByte, cvt_c(fv(h.v_wisdom)));
        put!(sc1, sc1_strength, MSG_WriteByte, cvt_c(fv(h.v_strength)));
        put!(sc1, sc1_dexterity, MSG_WriteByte, cvt_c(fv(h.v_dexterity)));
        // SC1_TELEPORT_TIME carries no field.
        put!(sc1, sc1_bluemana, MSG_WriteByte, cvt_c(fv(h.v_bluemana)));
        put!(sc1, sc1_greenmana, MSG_WriteByte, cvt_c(fv(h.v_greenmana)));
        put!(sc1, sc1_experience, MSG_WriteLong, cvt_c(fv(h.v_experience)));
        put!(sc1, sc1_cnt_torch, MSG_WriteByte, cvt_c(fv(h.v_cnt_torch)));
        put!(sc1, sc1_cnt_h_boost, MSG_WriteByte, cvt_c(fv(h.v_cnt_h_boost)));
        put!(sc1, sc1_cnt_sh_boost, MSG_WriteByte, cvt_c(fv(h.v_cnt_sh_boost)));
        put!(sc1, sc1_cnt_mana_boost, MSG_WriteByte, cvt_c(fv(h.v_cnt_mana_boost)));
        put!(sc1, sc1_cnt_teleport, MSG_WriteByte, cvt_c(fv(h.v_cnt_teleport)));
        put!(sc1, sc1_cnt_tome, MSG_WriteByte, cvt_c(fv(h.v_cnt_tome)));
        put!(sc1, sc1_cnt_summon, MSG_WriteByte, cvt_c(fv(h.v_cnt_summon)));
        put!(sc1, sc1_cnt_invisibility, MSG_WriteByte, cvt_c(fv(h.v_cnt_invisibility)));
        put!(sc1, sc1_cnt_glyph, MSG_WriteByte, cvt_c(fv(h.v_cnt_glyph)));
        put!(sc1, sc1_cnt_haste, MSG_WriteByte, cvt_c(fv(h.v_cnt_haste)));
        put!(sc1, sc1_cnt_blast, MSG_WriteByte, cvt_c(fv(h.v_cnt_blast)));
        put!(sc1, sc1_cnt_polymorph, MSG_WriteByte, cvt_c(fv(h.v_cnt_polymorph)));
        put!(sc1, sc1_cnt_flight, MSG_WriteByte, cvt_c(fv(h.v_cnt_flight)));
        put!(sc1, sc1_cnt_cubeofforce, MSG_WriteByte, cvt_c(fv(h.v_cnt_cubeofforce)));
        put!(sc1, sc1_cnt_invincibility, MSG_WriteByte, cvt_c(fv(h.v_cnt_invincibility)));
        put!(sc1, sc1_artifact_active, MSG_WriteByte, cvt_c(fv(h.v_artifact_active)));
        put!(sc1, sc1_artifact_low, MSG_WriteByte, cvt_c(fv(h.v_artifact_low)));
        put!(sc1, sc1_movetype, MSG_WriteByte, cvt_c(fv(w.v_movetype)));
        put!(sc1, sc1_cameramode, MSG_WriteByte, iv(h.v_cameramode));
        put!(sc1, sc1_hasted, MSG_WriteFloat, fv(h.v_hasted));
        put!(sc1, sc1_inventory, MSG_WriteByte, cvt_c(fv(h.v_inventory)));
        put!(sc1, sc1_rings_active, MSG_WriteByte, cvt_c(fv(h.v_rings_active)));

        put!(sc2, sc2_rings_low, MSG_WriteByte, cvt_c(fv(h.v_rings_low)));
        put!(sc2, sc2_amulet, MSG_WriteByte, cvt_c(fv(h.v_armor_amulet)));
        put!(sc2, sc2_bracer, MSG_WriteByte, cvt_c(fv(h.v_armor_bracer)));
        put!(sc2, sc2_breastplate, MSG_WriteByte, cvt_c(fv(h.v_armor_breastplate)));
        put!(sc2, sc2_helmet, MSG_WriteByte, cvt_c(fv(h.v_armor_helmet)));
        put!(sc2, sc2_flight_t, MSG_WriteByte, cvt_c(fv(h.v_ring_flight)));
        put!(sc2, sc2_water_t, MSG_WriteByte, cvt_c(fv(h.v_ring_water)));
        put!(sc2, sc2_turning_t, MSG_WriteByte, cvt_c(fv(h.v_ring_turning)));
        put!(sc2, sc2_regen_t, MSG_WriteByte, cvt_c(fv(h.v_ring_regeneration)));
        put!(sc2, sc2_puzzle1, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv1)));
        put!(sc2, sc2_puzzle2, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv2)));
        put!(sc2, sc2_puzzle3, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv3)));
        put!(sc2, sc2_puzzle4, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv4)));
        put!(sc2, sc2_puzzle5, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv5)));
        put!(sc2, sc2_puzzle6, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv6)));
        put!(sc2, sc2_puzzle7, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv7)));
        put!(sc2, sc2_puzzle8, MSG_WriteString, PR_GetString(iv(h.v_puzzle_inv8)));
        put!(sc2, sc2_maxhealth, MSG_WriteShort, cvt_c(fv(h.v_max_health)));
        put!(sc2, sc2_maxmana, MSG_WriteByte, cvt_c(fv(h.v_max_mana)));
        put!(sc2, sc2_flags, MSG_WriteFloat, fv(w.v_flags));
    }

    // the C's `end:', reached with or without a message
    core::ptr::copy(v, old, h.entvars_size);
}

// --- the players and the entity frame (slice G4) ------------------------------

/// C's `(int) d` of a double on this target: as cvt_c, for cvttsd2si.
#[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
#[inline(always)]
fn cvt_c_f64(d: f64) -> c_int {
    if d.is_nan() || d >= 2147483648.0 || d <= -2147483649.0 {
        c_int::MIN
    } else {
        d as c_int
    }
}

#[cfg(not(any(target_arch = "x86", target_arch = "x86_64")))]
#[inline(always)]
fn cvt_c_f64(d: f64) -> c_int {
    d as c_int
}

/// C's `(long) f` of a float on this target: as cvt_c, at the width of the
/// target's `long` (64 bits on LP64, 32 on Windows).
#[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
#[inline(always)]
fn cvt_c_long(f: f32) -> c_long {
    let lim = (c_long::MAX as f64) + 1.0;
    if f.is_nan() || f as f64 >= lim || (f as f64) < -lim {
        c_long::MIN
    } else {
        f as c_long
    }
}

#[cfg(not(any(target_arch = "x86", target_arch = "x86_64")))]
#[inline(always)]
fn cvt_c_long(f: f32) -> c_long {
    f as c_long
}

/// HexenWorld's protocol.h ENTALPHA_ENCODE of a float: 0 (and -0) stays
/// ENTALPHA_DEFAULT; anything else is `Q_rint (CLAMP (1, a * 254.0f + 1,
/// 255))`, the clamp in float (a NaN passes it) and Q_rint's `+ 0.5` in
/// double, then stored to entity_state_t's byte.
fn entalpha_encode(default: c_int, a: f32) -> u8 {
    if a == 0.0 {
        return default as u8;
    }
    let x = a * 254.0 + 1.0;
    let c: f32 = if x < 1.0 {
        1.0
    } else if x > 255.0 {
        255.0
    } else {
        x
    };
    let r = if c > 0.0 {
        cvt_c_f64(c as f64 + 0.5)
    } else {
        cvt_c_f64(c as f64 - 0.5)
    };
    r as u8
}

/// `ent->v.<member>[i]` for a vec3_t member.
#[inline(always)]
unsafe fn vf3(ent: *mut u8, member: usize, i: usize) -> f32 {
    *ent.add(facts().edict_v + member).cast::<f32>().add(i)
}

/// The C's PV leaf test: whether any of the edict's `num_leafs` leafs has
/// its bit set in `pvs`.  A num_leafs of 0 (or below) is not visible only
/// when the loop counter ends equal to it: 0 is invisible, a negative count
/// visible, as in C.
#[inline(always)]
unsafe fn touches_pvs(ent: *mut u8, pvs: *const u8) -> bool {
    let w = facts();
    let n = *ent.add(w.edict_num_leafs).cast::<c_int>();
    let leafnums = ent.add(w.edict_leafnums).cast::<c_int>();
    let mut i: c_int = 0;
    while i < n {
        let l = *leafnums.add(i as usize);
        if *pvs.wrapping_offset((l >> 3) as isize) as c_int & (1 << (l & 7)) != 0 {
            break;
        }
        i += 1;
    }
    i != n
}

/// `dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE`.
#[inline(always)]
unsafe fn siege() -> bool {
    SvEntsHw_DmMode() == hf().dm_siege && SvEntsHw_ProgsHaveSiege() != 0
}

/// SV_WritePlayersToClient (the non-MGNET arm, the only one hwsv ever
/// compiled): svc_playerinfo for each spawned client `client` can see,
/// svc_player_sound for an EF_NODRAW one it can hear.
unsafe fn write_players_to_client(client: *mut u8, clent: *mut u8, pvs: *const u8, msg: *mut SizeBufC) {
    let h = hf();
    let w = facts();
    let clients = SvEntsHw_Clients();
    // Declared once for the whole loop in the C and never reset, so once any
    // client matches a player model every later one counts as matching.
    let mut playermodel = false;

    for j in 0..h.max_clients {
        let cl = clients.add(j as usize * h.client_size);
        if *cl.add(h.client_state).cast::<c_int>() != h.cs_spawned {
            continue;
        }

        let ent = *cl.add(h.client_edict).cast::<*mut u8>();
        let spectator = *cl.add(h.client_spectator).cast::<c_int>() != 0;

        // ZOID visibility tracking
        let mut invis_level: c_int = 0;
        let spec_track = *client.add(h.client_spec_track).cast::<c_int>();
        if ent != clent && !(spec_track != 0 && spec_track.wrapping_sub(1) == j) {
            if cvt_c(vf(ent, h.v_effects)) & h.ef_nodraw != 0 {
                if siege() && vf(clent, h.v_playerclass) == h.class_dwarf as f32 {
                    invis_level = 0;
                } else {
                    invis_level = 1; // still can hear
                }
            } else if spectator {
                invis_level = 2; // no vis or weaponsound
            } else if !touches_pvs(ent, pvs) {
                invis_level = 2; // no vis or weaponsound
            }
        }

        if invis_level == 1 {
            // ok to send weaponsound
            let wpn_sound = vf(ent, h.v_wpn_sound);
            if wpn_sound != 0.0 {
                MSG_WriteByte(msg, h.msg_player_sound);
                MSG_WriteByte(msg, j);
                for i in 0..3 {
                    MSG_WriteCoord(msg, vf3(ent, w.v_origin, i));
                }
                MSG_WriteShort(msg, cvt_c(wpn_sound));
            }
        }
        if invis_level > 0 {
            continue;
        }

        let mut pflags = h.pf_msec | h.pf_command;

        let modelindex = vf(ent, w.v_modelindex);
        let pm = &*(&raw const sv_playermodel);
        if pm.iter().all(|&m| modelindex != m as f32) {
            pflags |= h.pf_model;
        } else {
            playermodel = true;
        }

        for i in 0..3 {
            if vf3(ent, h.v_velocity, i) != 0.0 {
                pflags |= h.pf_velocity1 << i;
            }
        }
        let effects = cvt_c_long(vf(ent, h.v_effects));
        if effects & 0xff != 0 {
            pflags |= h.pf_effects;
        }
        if effects & 0xff00 != 0 {
            pflags |= h.pf_effects2;
        }
        let skin = vf(ent, h.v_skin);
        if skin != 0.0 {
            // in siege, don't send skin if 2nd skin and using playermodel,
            // it will know on other side
            if !(siege() && playermodel && skin == 1.0) {
                pflags |= h.pf_skinnum;
            }
        }
        let health = vf(ent, h.v_health);
        if health <= 0.0 {
            pflags |= h.pf_dead;
        }
        if vf(ent, w.v_hull) == h.hull_crouch as f32 {
            pflags |= h.pf_crouch;
        }

        if spectator {
            // only sent origin and velocity to spectators
            pflags &= h.pf_velocity1 | h.pf_velocity2 | h.pf_velocity3;
        } else if ent == clent {
            // don't send a lot of data on personal entity
            pflags &= !(h.pf_msec | h.pf_command);
            if vf(ent, h.v_weaponframe) != 0.0 {
                pflags |= h.pf_weaponframe;
            }
        }
        if vf(ent, h.v_drawflags) != 0.0 {
            pflags |= h.pf_drawflags;
        }
        let scale = vf(ent, hf().v_scale);
        if scale != 0.0 && scale as f64 != 1.0 {
            pflags |= h.pf_scale;
        }
        let abslight = vf(ent, h.v_abslight);
        if abslight != 0.0 {
            pflags |= h.pf_abslight;
        }
        let wpn_sound = vf(ent, h.v_wpn_sound);
        if wpn_sound != 0.0 {
            pflags |= h.pf_sound;
        }

        MSG_WriteByte(msg, h.msg_playerinfo);
        MSG_WriteByte(msg, j);
        MSG_WriteShort(msg, pflags);

        for i in 0..3 {
            MSG_WriteCoord(msg, vf3(ent, w.v_origin, i));
        }

        MSG_WriteByte(msg, cvt_c(vf(ent, h.v_frame)));

        if pflags & h.pf_msec != 0 {
            let localtime = *cl.add(h.client_localtime).cast::<f64>();
            let mut msec = cvt_c_f64(1000.0 * (World_SvTime() - localtime));
            if msec > 255 {
                msec = 255;
            }
            MSG_WriteByte(msg, msec);
        }

        if pflags & h.pf_command != 0 {
            let mut cmd = core::ptr::read(cl.add(h.client_lastcmd).cast::<UsercmdC>());

            if health <= 0.0 {
                // don't show the corpse looking around...
                cmd.angles[0] = 0.0;
                cmd.angles[1] = vf3(ent, w.v_angles, 1);
            }

            cmd.buttons = 0; // never send buttons
            cmd.impulse = 0; // never send impulses
            MSG_WriteUsercmd(msg, &cmd, 0);
        }

        for i in 0..3 {
            if pflags & (h.pf_velocity1 << i) != 0 {
                MSG_WriteShort(msg, cvt_c(vf3(ent, h.v_velocity, i)));
            }
        }

        // rjr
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
        if pflags & h.pf_weaponframe != 0 {
            MSG_WriteByte(msg, cvt_c(vf(ent, h.v_weaponframe)));
        }
        if pflags & h.pf_drawflags != 0 {
            MSG_WriteByte(msg, cvt_c(vf(ent, h.v_drawflags)));
        }
        if pflags & h.pf_scale != 0 {
            MSG_WriteByte(msg, cvt_c_f64(scale as f64 * 100.0) & 255);
        }
        if pflags & h.pf_abslight != 0 {
            MSG_WriteByte(msg, cvt_c_f64(abslight as f64 * 100.0) & 255);
        }
        if pflags & h.pf_sound != 0 {
            MSG_WriteShort(msg, cvt_c(wpn_sound));
        }
    }
}

/// The body of SV_WriteEntitiesToClient's entity loop for edict `e`: skip it
/// unless it has a model, is drawn and touches the PVS; offer it to the
/// packed lists; otherwise append its state to `pack` while there is room.
#[inline]
unsafe fn add_to_frame(pack: *mut PacketEntitiesHw, e: c_int, ent: *mut u8, pvs: *const u8) {
    let h = hf();
    let w = facts();

    // ignore ents without visible models
    let modelindex = vf(ent, w.v_modelindex);
    if modelindex == 0.0 || *PR_GetString(*ent.add(w.edict_v + h.v_model).cast::<c_int>()) == 0 {
        return;
    }

    // A full frame can still send packed projectiles. Keep the model
    // string lookup above (it can report errors), but skip the effects
    // and leaf walks for everything else.
    let n = (*pack).num_entities;
    let packed = packed_model(modelindex);
    if n == h.max_packet_entities && packed.is_none() {
        return;
    }

    if cvt_c(vf(ent, h.v_effects)) & h.ef_nodraw != 0 {
        return;
    }

    // ignore if not touching a PV leaf
    if !touches_pvs(ent, pvs) {
        return; // not visible
    }

    if let Some(model) = packed {
        add_packed(model, ent);
        return; // added to the special update list
    }

    // add to the packetentities
    let state = &mut (*pack).entities[n as usize];
    (*pack).num_entities = n + 1;

    state.number = e;
    state.flags = 0;
    for i in 0..3 {
        state.origin[i] = vf3(ent, w.v_origin, i);
    }
    for i in 0..3 {
        state.angles[i] = vf3(ent, w.v_angles, i);
    }
    state.modelindex = cvt_c(modelindex);
    state.frame = cvt_c(vf(ent, h.v_frame));
    state.colormap = cvt_c(vf(ent, h.v_colormap));
    state.skinnum = cvt_c(vf(ent, h.v_skin));
    state.effects = cvt_c(vf(ent, h.v_effects));
    state.scale = cvt_c_f64(vf(ent, h.v_scale) as f64 * 100.0) & 255;
    state.drawflags = cvt_c(vf(ent, h.v_drawflags));
    state.abslight = cvt_c_f64(vf(ent, h.v_abslight) as f64 * 255.0) & 255;
    // "alpha" is progs-declared, not an entvars_t member: read through the
    // offset in floats SV_ResolveAlphaField found at map load, for every
    // client, since SV_WriteDelta alone decides who is sent it.
    let ofs = *(&raw const sv_alpha_field_ofs);
    state.alpha = if ofs >= 0 {
        let a = *ent.add(w.edict_v).wrapping_offset(ofs.wrapping_mul(4) as isize).cast::<f32>();
        entalpha_encode(h.entalpha_default, a)
    } else {
        h.entalpha_default as u8
    };
    // clear sound so it doesn't send twice
    state.wpn_sound = cvt_c(vf(ent, h.v_wpn_sound));
}

/// SV_WriteEntitiesToClient: the players `client` can see, then every other
/// visible edict as packet entities (a delta from the frame it last
/// acknowledged) or a packed missile or raven.  Builds the frame for the
/// client's incoming sequence as it goes.
#[no_mangle]
pub unsafe extern "C" fn SV_WriteEntitiesToClient(client: *mut u8, msg: *mut SizeBufC) {
    let h = hf();
    let w = facts();

    // this is the frame we are creating
    let sequence = *client.add(h.client_incoming_sequence).cast::<c_int>();
    let frame = client.add(h.client_frames + (sequence & h.update_mask) as usize * h.client_frame_size);

    // find the client's PVS
    let clent = *client.add(h.client_edict).cast::<*mut u8>();
    let org: [f32; 3] = core::array::from_fn(|i| vf3(clent, w.v_origin, i) + vf3(clent, w.v_view_ofs, i));
    let pvs = SV_FatPVS(org.as_ptr());

    // send over the players in the PVS
    write_players_to_client(client, clent, pvs, msg);

    // put other visible entities into either a packet_entities or a nails message
    let pack = frame.add(h.client_frame_entities).cast::<PacketEntitiesHw>();
    (*pack).num_entities = 0;

    SV_ClearPackedEntities();

    // EDICT_NUM runs (and can stop the server) even when the loop does not
    let edict_size = SvEntsHw_EdictSize() as isize;
    let mut e = h.max_clients + 1;
    let mut ent = EDICT_NUM(e);
    // Packet assembly does not run gamecode or change the edict arena.
    let end = SvEntsHw_NumEdicts();
    while e < end {
        add_to_frame(pack, e, ent, pvs);
        e += 1;
        ent = ent.wrapping_offset(edict_size);
    }

    // encode the packet entities as a delta from the
    // last packetentities acknowledged by the client
    SV_EmitPacketEntities(client, pack, msg);

    // now add the specialized nail update
    SV_EmitPackedEntities(msg);
}

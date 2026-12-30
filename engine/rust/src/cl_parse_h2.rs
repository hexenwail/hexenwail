// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hexen II server messages (original: cl_parse_h2/tests/original.c).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// One Packet per server message. Each action is also the resume point.
// Fallible calls use checked C callbacks so a host abort never jumps over
// Rust. Read live state again after each callback: signon, playback, cvars
// and precaches can all change while an action runs.

use core::ffi::{c_char, CStr};
use core::ptr;
use crate::msg_io::{msg_readcount, msg_badread, MSG_BeginReading, MSG_ReadAngle,
    MSG_ReadByte as byte, MSG_ReadChar as signed, MSG_ReadShort as short,
    MSG_ReadLong as long, MSG_ReadFloat as float, MSG_ReadCoord as coord,
    MSG_ReadString as string};
use crate::sizebuf::SizeBufC;

const MODELS: i32 = 2048;
const SOUNDS: i32 = 1024;
const EDICTS: i32 = 32000;
const STATES: usize = 8192 * 2;
const SIGNONS: i32 = 4;
const QHUD_QUAKE: i32 = 1;
const QUAKEMAPS: i32 = 1;
const STAT_QUAKEHUD: usize = 31;
const RAVEN_111: i32 = 18;
const RAVEN_112: i32 = 19;
const UH2: i32 = 21;
const HEXENWAIL: i32 = 100;

mod svc { pub const NOP: i32 = 1; pub const DISCONNECT: i32 = 2;
    pub const UPDATE_STAT: i32 = 3; pub const VERSION: i32 = 4; pub const SET_VIEW: i32 = 5;
    pub const SOUND: i32 = 6; pub const TIME: i32 = 7; pub const PRINT: i32 = 8;
    pub const STUFF_TEXT: i32 = 9; pub const SET_ANGLE: i32 = 10; pub const SERVER_INFO: i32 = 11;
    pub const LIGHT_STYLE: i32 = 12; pub const UPDATE_NAME: i32 = 13; pub const UPDATE_FRAGS: i32 = 14;
    pub const CLIENT_DATA: i32 = 15; pub const STOP_SOUND: i32 = 16; pub const UPDATE_COLORS: i32 = 17;
    pub const PARTICLE: i32 = 18; pub const DAMAGE: i32 = 19; pub const SPAWN_STATIC: i32 = 20;
    pub const RAIN_EFFECT: i32 = 21; pub const SPAWN_BASELINE: i32 = 22; pub const TEMP_ENTITY: i32 = 23;
    pub const SET_PAUSE: i32 = 24; pub const SIGNON_NUM: i32 = 25; pub const CENTER_PRINT: i32 = 26;
    pub const KILLED_MONSTER: i32 = 27; pub const FOUND_SECRET: i32 = 28; pub const SPAWN_STATIC_SOUND: i32 = 29;
    pub const INTERMISSION: i32 = 30; pub const FINALE: i32 = 31; pub const CD_TRACK: i32 = 32;
    pub const SELL_SCREEN: i32 = 33; pub const PARTICLE2: i32 = 34;
    pub const MIDI_NAME: i32 = 36; pub const UPDATE_CLASS: i32 = 37; pub const PARTICLE3: i32 = 38;
    pub const PARTICLE4: i32 = 39; pub const SET_VIEW_FLAGS: i32 = 40; pub const CLEAR_VIEW_FLAGS: i32 = 41;
    pub const START_EFFECT: i32 = 42; pub const END_EFFECT: i32 = 43; pub const PLAQUE: i32 = 44;
    pub const EXPLOSION: i32 = 45; pub const SET_VIEW_TINT: i32 = 46; pub const REFERENCE: i32 = 47;
    pub const CLEAR_EDICTS: i32 = 48; pub const UPDATE_INV: i32 = 49; pub const INTERPOLATE: i32 = 50;
    pub const KING_OF_HILL: i32 = 51; pub const TOGGLE_STATBAR: i32 = 52; pub const UPDATE_SOUND: i32 = 53;
    pub const MOD_NAME: i32 = 54; pub const SKY_BOX: i32 = 55; pub const FOG: i32 = 56;
    pub const STOP_LARGE: i32 = 57; pub const UPDATE_LARGE: i32 = 58;
}

#[repr(u8)]
#[derive(Clone, Copy, PartialEq)]
enum Action {
    Done, PacketStart, Show, End, BadRead, Unknown,
    Disconnect, Protocol, BadVersion, Signon, BadSignon, BadStat,
    Stat, BadStyle, Pause, Print, Banner,
    Display, Stuff, Latch, ScoreStart, BadSlot, Translate,
    Music, Intermission, QuakeIntermission, Finale, MapsFinale, BadFinale,
    BadSell, Damage, Temp, StartEffect, EndEffect, Fog,
    Sky, ModName, Sound, BadSoundEntity, BadSoundIndex,
    StaticSound, BadStaticSound, UpdateSound, BadUpdateEntity, StopSound, Particles, Static,
    FullStatics, DemoBarrier, BadBaseline, BadEntity, BadModel, Truncated,
    Unsupported, Skin, NewEntity, Removed, BadRemoval, InventoryCount,
    InventoryChanged, BeginInfo, WrongProtocol, BadClients, Scores, Title,
    TouchModel, WorldName, TouchSound, TooMany, Report, FileBase,
    NoWorld, SkipDemo, LoadWorld, ModelStatus, LoadModel, FindModel,
    MissingModel, PlayerModels, AllocateItems, BeginSounds, LoadSound,
    Progress, EndSounds, BuildWorld, FinishInfo, SaveMessage, PollMessage,
    InvalidMessage, ReliableMessage, NotNop, RestoreMessage, SendNop,
}
use Action::*;

type Vec3 = [f32; 3];
type Model = *mut u8;
type Path = [c_char; 64];

#[repr(C)]
pub(crate) struct Score {
    name: [c_char; 32],
    enter_time: f32,
    frags: i32,
    colors: i32,
    translations: [u8; 64 * 256],
    player_class: f32,
}

// Only the engine thread changes the scoreboard allocation. Resolve the
// slot again after a host callback rather than retaining a score borrow.
unsafe fn score_slot(slot: i32) -> Option<*mut Score> {
    let scores = *F.scores;
    if scores.is_null() || !(0..*F.maxclients).contains(&slot) { return None; }
    Some(scores.add(slot as usize))
}

#[repr(C)]
struct Renderer {
    colors: *const *mut u8,
    global: *mut u8,
    name: usize, path: usize, numframes: usize, sync: usize, flags: usize, glow: usize,
    rand_max: i32,
    translation: *const *mut u8,
    offsets: *const [i32; 5],
}

unsafe fn sync_base(model: Model) -> f32 {
    if *model.add(H2_ParseRenderer.sync).cast::<i32>() == 1 {
        // Preserve the C reciprocal and single draw only for random-sync models.
        (f64::from(rand()) * (1.0 / f64::from(H2_ParseRenderer.rand_max))) as f32
    } else { 0.0 }
}

// Both H2 score updates and the HexenWorld presentation path use this.
unsafe fn try_new_translation(slot: i32) -> i32 {
    let Some(score) = score_slot(slot) else {
        return Host_PacketError(Disposition::Fatal, c"CL_NewTranslation: slot > cl.maxclients".as_ptr());
    };
    if (*score).player_class == 0.0 { return 0; }
    if F.gl != 0 { return Host_TryPlayerSkin(slot); }

    let colors = (*score).colors;
    let top = (colors >> 4) & 15;
    let bottom = colors & 15;
    if top > 11 || bottom > 11 {
        let mut text = [0; 48];
        q_snprintf(text.as_mut_ptr(), text.len(), c"Invalid Player Color: %d,%d\n".as_ptr(), top, bottom);
        let status = Host_TryPacketPrint(text.as_ptr());
        if status != 0 { return status; }
    }
    let Some(score) = score_slot(slot) else { return 0; };
    translate_palette((&raw mut (*score).translations).cast(), *H2_ParseRenderer.colors,
        *H2_ParseRenderer.translation, &*H2_ParseRenderer.offsets, (*score).player_class as i32, colors);
    0
}

// Ramp zero means no translation. HW receives untrusted integer userinfo;
// H2 keeps the original nibbles for diagnostics before selecting ramps.
fn color_ramp(color: i32) -> i32 {
    if (1..=10).contains(&color) { color } else { 0 }
}

fn player_class(class: i32) -> i32 {
    if (1..=5).contains(&class) { class } else { 1 }
}

#[repr(C)]
struct Presentation {
    skin: [u8; 64],
    class: i32,
    top: i32,
    bottom: i32,
    dirty: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
use crate::cl_hw_serverdata::{DownloadList, Retirement, Transfer};

// A final block makes the skin retryable even if a local file won the rename.
// Refusal only advances the walk; cancellation drops the walk altogether.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_RetireDownload"]
extern "C" fn retire_download(file: &mut Transfer, why: Retirement, players: &mut [Presentation; 32]) {
    if let Some(slot) = file.retire(why) {
        players[slot].dirty = 1;
    }
}

// Skin slots are zero-based. Return the complete path for the same length
// and component checks as model and sound downloads, never a truncated name.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_NextSkinFile"]
extern "C" fn next_skin_file(
    scores: Option<&[Score; 32]>, players: &[Presentation; 32],
    file: &mut Transfer, path: &mut [u8; 74],
) -> i32 {
    file.list = DownloadList::Skin;
    let cursor = &mut file.cursor;
    let Some(scores) = scores else { return 0 };
    while let Some(score) = scores.get(*cursor as usize) {
        let slot = *cursor as usize;
        *cursor += 1;
        if score.name[0] == 0 { continue; }
        let skin = &players[slot].skin;
        let name = match skin.iter().position(|&b| b == 0) {
            Some(0) => b"base".as_slice(),
            Some(len) => &skin[..len],
            None => continue,
        };
        let end = 6 + name.len();
        path[..6].copy_from_slice(b"skins/");
        path[6..end].copy_from_slice(name);
        path[end..end + 5].copy_from_slice(b".pcx\0");
        return 1;
    }
    0
}

// Userinfo names a skin, not a file. Keep legacy directories and remove
// only the last component's extension. Download validation is separate.
fn skin_name(name: &[u8]) -> &[u8] {
    if name.is_empty() || name.len() >= 64 || name.starts_with(b".") ||
        name.windows(2).any(|w| w == b"..") ||
        name.iter().any(|&c| c < 32 || c == 127 || b"\\:<>\"|?*".contains(&c))
    {
        return b"base";
    }
    let stem = match name.iter().rposition(|&c| c == b'.' || c == b'/') {
        Some(i) if name[i] == b'.' => &name[..i],
        _ => name,
    };
    if stem.ends_with(b"/") { b"base" } else { stem }
}

#[cfg(feature = "cl_hw_serverdata")]
impl Presentation {
    fn set_skin(&mut self, name: &[u8]) {
        let skin = skin_name(name);
        if self.skin[..skin.len()] != *skin || self.skin[skin.len()] != 0 {
            self.skin[..skin.len()].copy_from_slice(skin);
            self.skin[skin.len()] = 0;
            self.dirty = 1;
        }
    }

    fn set_class(&mut self, class: i32) {
        let class = player_class(class);
        if self.class != class {
            self.class = class;
            self.dirty = 1;
        }
    }

    unsafe fn userinfo(&mut self, score: &mut Score, info: *const c_char) {
        extern "C" { fn atoi(text: *const c_char) -> i32; }
        // First occurrence wins, even when empty. Missing fields reset
        // rather than inheriting the previous occupant's appearance.
        let (mut name, mut skin) = (false, false);
        let (mut class, mut top, mut bottom) = (None, None, None);
        crate::cl_hw_serverdata::userinfo(info, |key, value| match key {
            b"name" if !name => {
                score.set_name(value.as_ptr());
                name = true;
            }
            b"skin" if !skin => {
                self.set_skin(value.to_bytes());
                skin = true;
            }
            b"playerclass" if class.is_none() => class = Some(atoi(value.as_ptr())),
            b"topcolor" if top.is_none() => top = Some(atoi(value.as_ptr())),
            b"bottomcolor" if bottom.is_none() => bottom = Some(atoi(value.as_ptr())),
            _ => (),
        });
        if !name { score.name[0] = 0; }
        if !skin { self.set_skin(b""); }
        self.set_class(class.unwrap_or(1));
        let top = color_ramp(top.unwrap_or(0));
        let bottom = color_ramp(bottom.unwrap_or(0));
        if (self.top, self.bottom) != (top, bottom) {
            self.top = top;
            self.bottom = bottom;
            self.dirty = 1;
        }
    }
}

// Signon supplies the requested local class. A remote playerinfo can
// precede userinfo, in which case the caller supplies the paladin fallback.
// Leave dirty set until the renderer has actually rebuilt the translation.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_ProjectPlayer"]
extern "C" fn project_player(player: &mut Presentation, score: &mut Score, fallback: i32) {
    if player.class == 0 {
        player.set_class(fallback);
    }
    score.colors = (player.top << 4) | player.bottom;
    score.player_class = player.class as f32;
}

impl Score {
    unsafe fn set_name(&mut self, name: *const c_char) {
        q_strlcpy(self.name.as_mut_ptr(), name, self.name.len());
    }
}

// Drain even rejected records. Only a valid scoreboard slot can publish
// its palette to the corresponding one-based player entity.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryIdentity"]
unsafe extern "C" fn hw_identity(service: i32, players: *mut [Presentation; 32],
                                levels: *mut [i32; 32]) -> i32 {
    let slot = byte();
    let player = (&mut *players).get_mut(slot as usize);
    let binding = player.zip(score_slot(slot));
    let (player, score) = match service {
        40 => { // HW_SVC_UPDATEUSERINFO
            long(); // userid
            let info = string();
            let Some((p, score)) = binding else { return 0 };
            p.userinfo(&mut *score, info);
            (p, score)
        }
        74 => { // HW_SVC_UPDATEPCLASS
            let packed = byte();
            let Some((p, score)) = binding else { return 0 };
            p.set_class((packed >> 5) & 7);
            (*levels)[slot as usize] = packed & 31;
            (p, score)
        }
        _ => unreachable!(),
    };
    publish_palette(entity(slot + 1), player, score, slot)
}

mod palette {
    #![forbid(unsafe_code)]

    pub(super) type Map = [u8; 64 * 256];
    // Two masks followed by ten selectable rows in gfx/player.lmp.
    pub(super) type Class = [[u8; 256]; 12];

    pub(super) fn apply(dest: &mut Map, source: &Map, rows: &Class, top: usize, bottom: usize) {
        let mut indices = [0u8; 256];
        for (i, index) in indices.iter_mut().enumerate() {
            // The bottom ramp wins where both masks select the same pixel.
            *index = if bottom != 0 && rows[1][i] != 255 {
                rows[bottom + 1][i]
            } else if top != 0 && rows[0][i] != 255 {
                rows[top + 1][i]
            } else { i as u8 };
        }
        for (out, row) in dest.chunks_exact_mut(256).zip(source.chunks_exact(256)) {
            for (pixel, &index) in out.iter_mut().zip(&indices) {
                *pixel = row[index as usize];
            }
        }
    }
}

// SAFETY: source and dest are disjoint, initialized 64-grade maps. For a
// selected class the renderer supplies its 12 rows at the fixed class offset.
// No renderer callback may run while these maps are borrowed.
#[deny(unsafe_op_in_unsafe_fn)]
unsafe fn translate_palette(
    dest: *mut u8, source: *const u8, data: *const u8, offsets: &[i32; 5],
    class: i32, colors: i32,
) {
    let top = color_ramp((colors >> 4) & 15) as usize;
    let bottom = color_ramp(colors & 15) as usize;
    let source = unsafe { &*source.cast::<palette::Map>() };
    let dest = unsafe { &mut *dest.cast::<palette::Map>() };
    if !(1..=5).contains(&class) || (top == 0 && bottom == 0) {
        dest.copy_from_slice(source);
        return;
    }
    let offset = 256 + offsets[class as usize - 1] as usize;
    let rows = unsafe { &*data.add(offset).cast::<palette::Class>() };
    palette::apply(dest, source, rows, top, bottom);
}

struct Packet {
    resume: Action,
    cmd: i32, pos: i32, prev: i32, prev_pos: i32,
    entities: i32, bytes: i32,
    bits: i32, num: i32, oldframe: i32, force: i32, removed: i32,
    oldmodel: Model, state: *mut State, values: Values,
    sc1: i32, sc2: i32, sc3: i32, bit: i32,
    models: i32, sounds: i32, index: i32, loading_sounds: i32,
    x: i32, y: i32, z: i32,
    sound: SoundMessage,
    s: *const c_char, clock: f64,
}

// Standalone protocol replays provide this same layout from their C pools.
#[repr(C)]
struct Fields {
    js: *const i32, shownet: *const i32, lerpmove: *const i32,
    playback: *const i32, seeking: *const i32, signon: *mut i32,
    recording: *const i32, forced: *const i32, music_type: *const *const c_char,
    active: *const i32, precache: *const i32, gl: i32,
    styles: *mut [crate::brush_types::Style; 256],
    stats: *mut [i32; 32], viewangles: *mut Vec3, velocity: *mut [Vec3; 2],
    live_velocity: *mut Vec3,
    punch: *mut Vec3, punchtime: *mut f64, time: *const f64, mtime: *mut [f64; 2],
    viewheight: *mut f32, crouch: *mut f32, pitch: *mut f32, roll: *mut f32,
    ground: *mut i32, water: *mut i32, paused: *mut i32, viewentity: *mut i32,
    view_flags: *mut i32, tint: *mut u8, track: *mut i32, looptrack: *mut i32,
    midi: *mut c_char, mod_name: *mut c_char, level: *mut c_char, map_name: *mut c_char,
    maxclients: *mut i32, gametype: *mut i32, num_entities: *mut i32, num_statics: *mut i32,
    models: *mut Model, world: *mut Model, samples: *mut *mut u8, scores: *mut *mut Score,
    items: *mut *mut Item, num_items: *mut i32,
    pages: *mut Page, next_page: *mut i32, puzzles: *mut [c_char; 10],
    objectives: *mut u32, objectives2: *mut u32, camera: *mut i32,
    vars: [*mut f32; 46],
    current_frame: *mut u8, last_frame: *mut u8, reference: *mut u8,
    sequence: *mut u8, last_sequence: *mut u8, build: *mut u8,
    frames: *mut Frame, removals: *mut i16, num_remove: *mut i16,
    entities: *mut u8, statics: *mut u8, stride: usize,
    baseline: usize, forcelink: usize, msgtime: usize,
    msg_origins: usize, msg_angles: usize, origin: usize,
    angles: usize, model: usize, frame: usize,
    syncbase: usize, colormap: usize, sourcecolormap: usize,
    colorshade: usize, effects: usize, skinnum: usize,
    scale: usize, drawflags: usize, abslight: usize,
    alpha: usize, movelerptime: usize, movethinktime: usize,
    lerpflags: usize, lerpfinish: usize,
}

// protocol.h's entity_state2_t and entity_state3_t differ in the short
// between flags and origin. Never read that padding from a baseline.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Values {
    origin: Vec3, angles: Vec3, model: i16, frame: u8, colormap: u8,
    skin: u8, effects: u8, scale: u8, drawflags: u8, abslight: u8, alpha: u8,
}
#[repr(C)]
pub(crate) struct Base { pub flags: u8, values: Values }
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub(crate) struct State { flags: u8, index: i16, values: Values }
#[repr(C)]
pub(crate) struct Frame { pub states: [State; STATES], pub count: i32 }
#[repr(C)]
struct Item { id: i32, icon: Path }
#[repr(C)]
pub(crate) struct Page {
    id: i32, client: i32, changed: i32, new: i32,
    item: [i32; 32], count: [i32; 32], order: [i32; 32], time: [f32; 32], next: *mut Page,
}

#[cfg(feature = "quakefs")]
use crate::quakefs::FS_QuakeMode;
#[cfg(not(feature = "quakefs"))]
extern "C" {
    fn FS_QuakeMode() -> i32;
}
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}

// As in cl_inlude, project addresses and layout constants without giving
// Fields a Sync implementation. These are not snapshots: only the engine
// thread may dereference them, and callbacks can replace the live values.
#[cfg(feature = "engine_storage")]
const F: Fields = unsafe {
    use core::mem::{offset_of, size_of};
    use crate::{cl_storage::{cl, cl_entities, cl_static_entities, RenderEntity},
        cl_init::{cl_shownet, r_lerpmove}, client_static::cls, server_client_h2::{sv, svs}};
    extern "C" { static mut precache: crate::cvar::CvarC; }
    Fields {
        js: &raw const svs.js_protocol19,
        shownet: &raw const cl_shownet.integer,
        lerpmove: &raw const r_lerpmove.integer,
        playback: &raw const cls.demoplayback,
        seeking: &raw const cls.demoseeking,
        signon: &raw mut cls.signon,
        recording: &raw const cls.demorecording,
        forced: &raw const cls.forcetrack,
        music_type: (&raw const bgmtype.string).cast(),
        active: &raw const sv.active,
        precache: &raw const precache.integer,
        gl: (!cfg!(feature = "platform_web_soft")) as i32,
        styles: &raw mut crate::cl_storage::cl_lightstyle,
        stats: &raw mut cl.stats,
        viewangles: &raw mut cl.view_angles,
        velocity: &raw mut cl.msg_velocity,
        live_velocity: &raw mut cl.velocity,
        punch: &raw mut cl.punch,
        punchtime: &raw mut cl.punch_time,
        time: &raw const cl.time,
        mtime: &raw mut cl.msg_time,
        viewheight: &raw mut cl.view_height,
        crouch: &raw mut cl.crouch,
        pitch: &raw mut cl.ideal_pitch,
        roll: &raw mut cl.ideal_roll,
        ground: &raw mut cl.on_ground,
        water: &raw mut cl.in_water,
        paused: &raw mut cl.paused,
        viewentity: &raw mut cl.view_entity,
        view_flags: &raw mut cl.view_model.drawflags,
        tint: &raw mut cl.view_model.color_shade,
        track: &raw mut cl.cd_track,
        looptrack: &raw mut cl.loop_track,
        midi: (&raw mut cl.midi).cast(),
        mod_name: (&raw mut cl.mod_name).cast(),
        level: (&raw mut cl.level_name).cast(),
        map_name: (&raw mut cl.map_name).cast(),
        maxclients: &raw mut cl.max_clients,
        gametype: &raw mut cl.game_type,
        num_entities: &raw mut cl.num_entities,
        num_statics: &raw mut cl.num_statics,
        models: (&raw mut cl.models).cast(),
        world: &raw mut cl.world,
        samples: (&raw mut cl.sounds).cast(),
        scores: &raw mut cl.scores,
        items: (&raw mut cl.extra_items).cast(),
        num_items: &raw mut cl.extra_count,
        pages: (&raw mut cl.inventory).cast(),
        next_page: &raw mut cl.next_page,
        puzzles: (&raw mut cl.puzzles).cast(),
        objectives: &raw mut cl.objectives[0],
        objectives2: &raw mut cl.objectives[1],
        camera: &raw mut cl.vars.cameramode,
        // SC1/SC2 bit order. Slot 28 is the integer camera field above.
        vars: [
            &raw mut cl.vars.health, &raw mut cl.vars.level,
            &raw mut cl.vars.intelligence, &raw mut cl.vars.wisdom,
            &raw mut cl.vars.strength, &raw mut cl.vars.dexterity,
            &raw mut cl.vars.weapon, &raw mut cl.vars.bluemana,
            &raw mut cl.vars.greenmana, &raw mut cl.vars.experience,
            &raw mut cl.vars.cnt_torch, &raw mut cl.vars.cnt_h_boost,
            &raw mut cl.vars.cnt_sh_boost, &raw mut cl.vars.cnt_mana_boost,
            &raw mut cl.vars.cnt_teleport, &raw mut cl.vars.cnt_tome,
            &raw mut cl.vars.cnt_summon, &raw mut cl.vars.cnt_invisibility,
            &raw mut cl.vars.cnt_glyph, &raw mut cl.vars.cnt_haste,
            &raw mut cl.vars.cnt_blast, &raw mut cl.vars.cnt_polymorph,
            &raw mut cl.vars.cnt_flight, &raw mut cl.vars.cnt_cubeofforce,
            &raw mut cl.vars.cnt_invincibility, &raw mut cl.vars.artifact_active,
            &raw mut cl.vars.artifact_low, &raw mut cl.vars.movetype,
            ptr::null_mut(), &raw mut cl.vars.hasted,
            &raw mut cl.vars.inventory, &raw mut cl.vars.rings_active,
            &raw mut cl.vars.rings_low, &raw mut cl.vars.armor_amulet,
            &raw mut cl.vars.armor_bracer, &raw mut cl.vars.armor_breastplate,
            &raw mut cl.vars.armor_helmet, &raw mut cl.vars.ring_flight,
            &raw mut cl.vars.ring_water, &raw mut cl.vars.ring_turning,
            &raw mut cl.vars.ring_regeneration, &raw mut cl.vars.haste_time,
            &raw mut cl.vars.tome_time, &raw mut cl.vars.max_health,
            &raw mut cl.vars.max_mana, &raw mut cl.vars.flags,
        ],
        current_frame: &raw mut cl.current_frame,
        last_frame: &raw mut cl.last_frame,
        reference: &raw mut cl.reference_frame,
        sequence: &raw mut cl.current_sequence,
        last_sequence: &raw mut cl.last_sequence,
        build: &raw mut cl.need_build,
        frames: (&raw mut cl.frames).cast(),
        removals: (&raw mut cl.removals).cast(),
        num_remove: &raw mut cl.num_removals,
        entities: (&raw mut cl_entities).cast(),
        statics: (&raw mut cl_static_entities).cast(),
        stride: size_of::<RenderEntity>(),
        baseline: offset_of!(RenderEntity, baseline),
        forcelink: offset_of!(RenderEntity, force_link),
        msgtime: offset_of!(RenderEntity, msgtime),
        msg_origins: offset_of!(RenderEntity, msg_origins),
        msg_angles: offset_of!(RenderEntity, msg_angles),
        origin: offset_of!(RenderEntity, origin),
        angles: offset_of!(RenderEntity, angles),
        model: offset_of!(RenderEntity, model),
        frame: offset_of!(RenderEntity, frame),
        syncbase: offset_of!(RenderEntity, syncbase),
        colormap: offset_of!(RenderEntity, colormap),
        sourcecolormap: offset_of!(RenderEntity, source_colormap),
        colorshade: offset_of!(RenderEntity, color_shade),
        effects: offset_of!(RenderEntity, effects),
        skinnum: offset_of!(RenderEntity, skin),
        scale: offset_of!(RenderEntity, scale),
        drawflags: offset_of!(RenderEntity, drawflags),
        abslight: offset_of!(RenderEntity, absolute_light),
        alpha: offset_of!(RenderEntity, alpha),
        movelerptime: offset_of!(RenderEntity, move_duration),
        movethinktime: offset_of!(RenderEntity, think_time),
        lerpflags: offset_of!(RenderEntity, lerp_flags),
        lerpfinish: offset_of!(RenderEntity, lerp_finish),
    }
};

#[no_mangle]
static mut cl_protocol: i32 = 0;
#[no_mangle]
static mut LastServerMessageSize: i32 = 0;
#[no_mangle]
static mut player_models: [Model; 5] = [ptr::null_mut(); 5];

// An explicit precache index wins even if that model failed to load.
// Only players with absent or out-of-range indices use the class model.
#[cfg(feature = "cl_entities_hw")]
unsafe fn render_model(index: i32, player: Option<&Presentation>) -> Model {
    if (1..MODELS).contains(&index) {
        return *F.models.add(index as usize);
    }
    match player {
        Some(p) => player_models[(player_class(p.class) - 1) as usize],
        None => ptr::null_mut(),
    }
}

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    #[link_name = "H2_ParseFields"] static F: Fields;
    static mut net_message: SizeBufC;
    fn Host_PacketError(kind: Disposition, message: *const c_char) -> i32;
    fn Host_TryPlayerSkin(slot: i32) -> i32;
    pub(crate) fn Host_TryPacketPrint(text: *const c_char) -> i32;
    fn Host_TryPacketDebug(text: *const c_char) -> i32;
    #[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities_hw"))]
    fn Host_TryRemoveEfrags(entity: *mut u8) -> i32;
    fn Host_TryAddEfrags(entity: *mut u8) -> i32;
    fn Host_TryPlaque(index: i32) -> i32;
    fn Host_TryText(callback: unsafe extern "C" fn(*const c_char), s: *const c_char) -> i32;
    fn SCR_CenterPrint(text: *const c_char);
    static mut sv_kingofhill: i32;
    static mut v_punchangles: [Vec3; 2];
    static mut intro_playing: i32;
    static mut realtime: f64;
    static mut host_string_count: i32;
    static mut current_loading_size: i32;
    static mut total_loading_size: i32;
    static mut loading_stage: i32;
    static H2_ParseRenderer: Renderer;
    fn rand() -> i32;
    #[cfg(feature = "engine_storage")]
    static mut bgmtype: crate::cvar::CvarC;
    #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_PlayMapMusic")]
    fn BGM_PlayMapMusic(name: *const c_char, track: u8, looping: i32);
    fn CL_Muzzle_TakeRemoved(num: i32) -> i32;
}

// Measure server thinks, including animation-only frames. A duplicate
// timestamp or a PVS gap anchors the next measurement without widening it.
fn think_interval(last: &mut f64, mut window: f32, time: f64) -> f32 {
    let gap = time - *last;
    if *last > 0.0 && gap > 0.0 && gap <= 0.5 {
        window = gap as f32;
    }
    *last = time;
    if window > 0.0 { window } else { 0.1 }
}

unsafe fn forced_track() -> bool {
    (*F.playback != 0 || *F.recording != 0) && *F.forced != -1
}

unsafe fn numbered_music() -> bool {
    if forced_track() { return false; }
    let kind = CStr::from_ptr(*F.music_type).to_bytes();
    kind.eq_ignore_ascii_case(b"cd") || kind.eq_ignore_ascii_case(b"mp3")
}

// Signon and the music-type menu must honor the same demo override.
#[no_mangle]
pub unsafe extern "C" fn CL_PlayMapMusic() {
    let track = if forced_track() { *F.forced } else { *F.track };
    BGM_PlayMapMusic(F.midi, track as u8, 1);
}

// Persist across packets, not across unrelated reader invocations. Inventory
// tails depend on the stream format (including pre-release 21), not playback.
static mut EXTENDED: bool = false;
static mut MAP_MUSIC: bool = false;
static mut LAST_TIME: f64 = 0.0;
static mut LAST_NOP: f32 = 0.0;
static mut MODEL_NAMES: [Path; MODELS as usize] = [[0; 64]; MODELS as usize];
static mut SOUND_NAMES: [Path; SOUNDS as usize] = [[0; 64]; SOUNDS as usize];
static mut CENTER: [c_char; 1024] = [0; 1024];

#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn renderer_colormap() -> *mut u8 { *H2_ParseRenderer.colors }

unsafe fn js() -> bool { cl_protocol == RAVEN_112 && *F.js != 0 }
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn effect_protocol() -> (i32, i32) { (cl_protocol, js() as i32) }

const SERVICES: [&CStr; 59] = [
    c"svc_bad", c"svc_nop", c"svc_disconnect", c"svc_updatestat",
    c"svc_version", c"svc_setview", c"svc_sound", c"svc_time",
    c"svc_print", c"svc_stufftext", c"svc_setangle", c"svc_serverinfo",
    c"svc_lightstyle", c"svc_updatename", c"svc_updatefrags", c"svc_clientdata",
    c"svc_stopsound", c"svc_updatecolors", c"svc_particle", c"svc_damage",
    c"svc_spawnstatic", c"svc_raineffect", c"svc_spawnbaseline", c"svc_temp_entity",
    c"svc_setpause", c"svc_signonnum", c"svc_centerprint", c"svc_killedmonster",
    c"svc_foundsecret", c"svc_spawnstaticsound", c"svc_intermission", c"svc_finale",
    c"svc_cdtrack", c"svc_sellscreen", c"svc_particle2", c"svc_cutscene",
    c"svc_midi_name", c"svc_updateclass", c"svc_particle3", c"svc_particle4",
    c"svc_set_view_flags", c"svc_clear_view_flags", c"svc_start_effect", c"svc_end_effect",
    c"svc_plaque", c"svc_particle_explosion", c"svc_set_view_tint", c"svc_reference",
    c"svc_clear_edicts", c"svc_update_inv", c"svc_setangle_interpolate", c"svc_update_kingofhill",
    c"svc_toggle_statbar", c"svc_sound_update_pos", c"svc_mod_name", c"svc_skybox",
    c"svc_fog", c"svc_stopsound_large", c"svc_sound_update_pos_large",
];

fn service_name(cmd: i32) -> *const c_char {
    SERVICES.get(cmd as usize).copied().unwrap_or(c"<unnamed>").as_ptr()
}

// Both dialects use the same framing. Offer a hint only after a failure;
// never guess from the angle bytes.
unsafe fn protocol_hint() -> *const c_char {
    if cl_protocol != RAVEN_112 { c"" }
    else if js() { c"\njsHexen2 protocol 19 requires float angles. Omit -jsprotocol19 for Raven." }
    else { c"\nRaven protocol 19 requires byte angles. For jsHexen2 float angles, restart with -jsprotocol19." }
    .as_ptr()
}

extern "C" {
    pub(crate) fn q_snprintf(out: *mut c_char, size: usize, format: *const c_char, ...) -> i32;
}

// Console output can refresh the screen during signon. Keep that exit
// inside the checked host callback and preserve each print boundary.
unsafe fn diagnostic(p: &Packet) -> Result<(), ()> {
    macro_rules! emit {
        ($text:expr) => { if Host_TryPacketPrint($text.as_ptr()) != 0 { return Err(()); } };
        ($format:expr, $($arg:expr),+) => {{
            let mut text = core::mem::MaybeUninit::<[c_char; 128]>::uninit();
            let out = text.as_mut_ptr().cast();
            q_snprintf(out, 128, $format.as_ptr(), $($arg),+);
            if Host_TryPacketPrint(out) != 0 { return Err(()); }
        }};
    }
    match (p.resume, *F.shownet) {
        (PacketStart, 1) => emit!(c"Time: %2.2f Pck: %i ", p.clock, net_message.cursize),
        (PacketStart, 2) => emit!(c"------------------\n"),
        (Show, 2) => {
            let label = if p.cmd & 128 != 0 { c"fast update" }
                else if let Some(name) = SERVICES.get(p.cmd as usize) { *name }
                else { return Ok(()); };
            emit!(c"%3i:%s\n", msg_readcount - 1, label.as_ptr());
        }
        (End, 1) => emit!(c"Ent: %i (%i bytes)", p.entities, p.bytes),
        (End, 2) => emit!(c"%3i:END OF MESSAGE\n", msg_readcount - 1),
        (Print, _) => {
            // Do not pass unbounded server text through the formatting buffer.
            if Host_TryPacketPrint(p.s) != 0 { return Err(()); }
        }
        (FullStatics, _) => emit!(c"Too many static entities\n"),
        (WrongProtocol, _) => emit!(c"Server returned version %i, not %i, %i, %i or %i\n",
            cl_protocol, RAVEN_112, 20i32, UH2, HEXENWAIL),
        (BadClients, _) => emit!(c"Bad maxclients (%d) from server\n", *F.maxclients),
        (Title, _) => {
            emit!(c"\n");
            emit!(c"%c%s\n", 2i32, F.level);
        }
        (TooMany, _) => emit!(c"Server sent too many %s\n", p.s),
        (NoWorld, _) => emit!(c"ERROR: World model name is empty! Cannot load map.\n"),
        (SkipDemo, _) => emit!(c"Warning: Demo has corrupt model list, skipping to next demo\n"),
        (Unknown, _) => {
            emit!(c"Illegible server message: %d (0x%02x) at offset %d\n", p.cmd, p.cmd, p.pos);
            if p.prev >= 0 {
                emit!(c"  previous message: %s (%d) at offset %d, %d bytes\n",
                    service_name(p.prev), p.prev, p.prev_pos, p.pos - p.prev_pos);
            } else if p.prev == -2 {
                emit!(c"  previous message: entity fast update at offset %d\n", p.prev_pos);
            }
            // A slipped cursor often lands in a string. Keep the ASCII column
            // beside the marked byte, even at the first or last packet row.
            let start = ((p.pos - 32) & !15).max(0);
            let end = (p.pos + 32).min(net_message.cursize);
            let data = net_message.data;
            emit!(c"  packet is %d bytes; showing %d..%d\n", net_message.cursize, start, end - 1);
            for pos in (start..end).step_by(16) {
                emit!(c"  %5i ", pos);
                for i in pos..pos + 16 {
                    if i >= end { emit!(c"   "); }
                    else {
                        let fmt = if i == p.pos { c">%02x" } else { c" %02x" };
                        emit!(fmt, u32::from(*data.add(i as usize)));
                    }
                }
                emit!(c"  ");
                for i in pos..(pos + 16).min(end) {
                    let ch = *data.add(i as usize);
                    emit!(c"%c", i32::from(if (32..127).contains(&ch) { ch } else { b'.' }));
                }
                emit!(c"\n");
            }
        }
        _ => {}
    }
    Ok(())
}


unsafe fn angle() -> f32 { wire_angle(js()) }
pub(crate) unsafe fn wire_angle(js19: bool) -> f32 {
    if !js19 { return MSG_ReadAngle(); }
    let value = float();
    if !value.is_finite() {
        msg_badread = 1;
        0.0
    } else if value.abs() > 360.0 * 32767.0 {
        value % 360.0
    } else { value }
}
unsafe fn coords() -> Vec3 { [coord(), coord(), coord()] }

// Only HW remaps effect IDs and suppresses the renderer on a short read.
// H2 reports badread on the next packet step, after the renderer call.
type ParticleMap = &'static [i32; 29];

// Return -1 without touching MSG for an unknown HW service. Otherwise
// return the protected callback's status for propagation back in C.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_TryPresentation"]
unsafe extern "C" fn hw_presentation(command: i32, map: ParticleMap) -> i32 {
    let particle = match command {
        svc::DAMAGE => return try_damage(),
        svc::SPAWN_STATIC => return hw_static(),
        svc::PRINT | 68 | 70 => return hw_print(command),
        // HW finale is a centerprint without a print level, not H2's finale.
        svc::CENTER_PRINT | svc::FINALE => return display(svc::CENTER_PRINT, true),
        51 => return display(svc::PLAQUE, true),
        svc::SOUND | svc::STOP_SOUND | svc::SPAWN_STATIC_SOUND | 73 => return hw_sound(command),
        71 => return hw_sound(svc::UPDATE_SOUND),
        svc::PARTICLE => svc::PARTICLE,
        52 => svc::EXPLOSION,
        59 => svc::PARTICLE2,
        60 => svc::PARTICLE3,
        61 => svc::PARTICLE4,
        66 => svc::RAIN_EFFECT,
        _ => return -1,
    };
    particles(particle, Some(map))
}

unsafe fn particles(command: i32, hw: Option<ParticleMap>) -> i32 {
    extern "C" {
        fn Host_TryParticle(org: *mut f32, dir: *mut f32, color: i32, count: i32) -> i32;
        fn Host_TryParticle2(org: *mut f32, min: *mut f32, max: *mut f32, color: i32, effect: i32, count: i32) -> i32;
        fn Host_TryParticle3(org: *mut f32, bounds: *mut f32, color: i32, effect: i32, count: i32) -> i32;
        fn Host_TryParticle4(org: *mut f32, radius: f32, color: i32, effect: i32, count: i32) -> i32;
        fn Host_TryExplosion(org: *mut f32, color: i32, radius: i32, count: i32) -> i32;
        fn Host_TryRain(org: *mut f32, size: *mut f32, x: i32, y: i32, z: i32, color: i32, count: i32) -> i32;
    }
    macro_rules! render {
        ($call:expr) => {
            if hw.is_some() && msg_badread != 0 { 0 } else { $call }
        };
    }
    let mut origin = coords();
    let org = origin.as_mut_ptr();
    match command {
        svc::PARTICLE => {
            let mut dir: Vec3 = core::array::from_fn(|_| signed() as f32 / 16.0);
            let count = match byte() { 255 => 1024, n => n };
            let color = byte();
            render!(Host_TryParticle(org, dir.as_mut_ptr(), color, count))
        }
        svc::PARTICLE2 => {
            let mut min = [float(), float(), float()];
            let mut max = [float(), float(), float()];
            let (color, count, effect) = particle_tail(hw);
            render!(Host_TryParticle2(org, min.as_mut_ptr(), max.as_mut_ptr(), color, effect, count))
        }
        svc::PARTICLE3 => {
            let mut bounds: Vec3 = core::array::from_fn(|_| byte() as f32);
            let (color, count, effect) = particle_tail(hw);
            render!(Host_TryParticle3(org, bounds.as_mut_ptr(), color, effect, count))
        }
        svc::PARTICLE4 => {
            let radius = byte() as f32;
            let (color, count, effect) = particle_tail(hw);
            render!(Host_TryParticle4(org, radius, color, effect, count))
        }
        svc::EXPLOSION => {
            let (color, radius, count) = (short(), short(), short());
            render!(Host_TryExplosion(org, color, radius, count))
        }
        svc::RAIN_EFFECT => {
            let mut size = coords();
            let js19 = hw.is_none() && js();
            let x = wire_angle(js19) as i32;
            let y = wire_angle(js19) as i32;
            let (color, count) = (short(), short());
            // Neither protocol sends Z; zero selects the renderer's random fall speed.
            render!(Host_TryRain(org, size.as_mut_ptr(), x, y, 0, color, count))
        }
        _ => unreachable!(),
    }
}

fn packed_sound_key(word: i32) -> (i32, i32) {
    (word >> 3, word & 7)
}

unsafe fn sound_options(volume: bool, attenuation: bool, units: f32) -> (i32, f32) {
    let volume = if volume { byte() } else { 255 };
    let attenuation = if attenuation { byte() as f32 / units } else { 1.0 };
    (volume, attenuation)
}

#[derive(Default)]
struct SoundMessage {
    entity: i32,
    channel: i32,
    index: i32,
    origin: Vec3,
    volume: f32,
    attenuation: f32,
}

impl SoundMessage {
    unsafe fn read(&mut self, cmd: i32, hw: bool) -> Action {
        if cmd == svc::SPAWN_STATIC_SOUND {
            self.origin = coords();
            self.index = if hw || cl_protocol == RAVEN_111 { byte() } else { short() };
            // Ambient volume and attenuation arrive in mixer units (255 and 64).
            self.volume = byte() as f32;
            self.attenuation = byte() as f32;
            return if (0..SOUNDS).contains(&self.index) { StaticSound } else { BadStaticSound };
        }

        let starting = cmd == svc::SOUND;
        let mut index_base = 0;
        if hw {
            // Only HW starts embed flags. Stops and moves use the signed short.
            let mut word = short();
            if starting {
                let (volume, attenuation) = sound_options(word & 0x8000 != 0, word & 0x4000 != 0, 32.0);
                self.volume = volume as f32 / 255.0;
                self.attenuation = attenuation;
                word &= 0x3fff;
            }
            (self.entity, self.channel) = packed_sound_key(word);
        } else {
            let mask = if starting { byte() } else { 0 };
            if starting {
                let (volume, attenuation) = sound_options(mask & 1 != 0, mask & 2 != 0, 64.0);
                self.volume = (volume as f64 / 255.0) as f32;
                self.attenuation = attenuation;
                index_base = (mask & 12) << 6;
            }
            // H2 packed channels use all 16 bits (edict numbers 4096..8191).
            let word = short() as u16 as i32;
            if mask & 16 != 0 || matches!(cmd, svc::STOP_LARGE | svc::UPDATE_LARGE) {
                self.entity = word;
                self.channel = byte();
            } else {
                (self.entity, self.channel) = packed_sound_key(word);
            }
        }
        if matches!(cmd, svc::STOP_SOUND | svc::STOP_LARGE) {
            self.channel &= 7;
            return StopSound;
        }
        if starting {
            self.index = byte() + index_base;
            if !hw && self.entity >= EDICTS { return BadSoundEntity; }
            self.origin = coords();
            if !hw && !(0..SOUNDS).contains(&self.index) { return BadSoundIndex; }
            Sound
        } else {
            if !hw && self.entity >= EDICTS { return BadUpdateEntity; }
            self.origin = coords();
            UpdateSound
        }
    }

    unsafe fn play(&mut self, action: Action, hw: bool) -> i32 {
        extern "C" {
            fn Host_TrySound(ent: i32, channel: i32, sound: *mut u8, org: *mut f32, volume: f32, attenuation: f32) -> i32;
            fn Host_TryStaticSound(sound: *mut u8, org: *mut f32, volume: f32, attenuation: f32) -> i32;
            fn Host_TryStopSound(ent: i32, channel: i32) -> i32;
            fn Host_TryUpdateSound(ent: i32, channel: i32, org: *mut f32) -> i32;
        }
        // HW stops historically dispatch even after a short key. H2 checks
        // badread in the next packet step and accepts null precache slots.
        if action == StopSound { return Host_TryStopSound(self.entity, self.channel); }
        if hw && msg_badread != 0 { return 0; }
        let org = self.origin.as_mut_ptr();
        if action == UpdateSound { return Host_TryUpdateSound(self.entity, self.channel, org); }
        if hw && !(1..SOUNDS).contains(&self.index) { return 0; }
        let sample = *F.samples.add(self.index as usize);
        if hw && sample.is_null() { return 0; }
        if action == StaticSound {
            Host_TryStaticSound(sample, org, self.volume, self.attenuation)
        } else {
            Host_TrySound(self.entity, self.channel, sample, org, self.volume, self.attenuation)
        }
    }
}

unsafe fn hw_sound(cmd: i32) -> i32 {
    const PLAYER_SOUND: i32 = 73;
    if cmd == PLAYER_SOUND {
        // An unseen player can still be heard. Unlike svc_sound, the slot
        // precedes the origin and a signed sample short ends the record.
        let slot = byte();
        let mut sound = SoundMessage {
            entity: slot + 1,
            channel: 2,
            origin: coords(),
            index: short(),
            volume: 1.0,
            attenuation: 1.0,
        };
        if !(0..*F.maxclients).contains(&slot) { return 0; }
        return sound.play(Sound, true);
    }
    let mut sound = SoundMessage::default();
    let action = sound.read(cmd, true);
    sound.play(action, true)
}

// Both plaques and indexed prints use one-based strings.txt IDs.
unsafe fn string_index() -> i32 {
    let id = short();
    if id > 0 && id <= host_string_count { id - 1 } else { -1 }
}

unsafe fn display(service: i32, hw: bool) -> i32 {
    if service == svc::PLAQUE {
        // Unlike indexed console text, an invalid ID clears the old plaque.
        return Host_TryPlaque(string_index());
    }
    let mut text = string();
    if !hw {
        if *F.seeking != 0 { return 0; }
        if (*F.stats)[STAT_QUAKEHUD] != 0 {
            let buf = &mut *(&raw mut CENTER);
            q_strlcpy(buf.as_mut_ptr(), text, buf.len());
            for ch in buf.iter_mut().take_while(|ch| **ch != 0) {
                if *ch == 10 { *ch = b'@' as c_char; }
            }
            text = buf.as_ptr();
        }
    }
    Host_TryText(SCR_CenterPrint, text)
}

#[cfg(feature = "cl_entities_hw")]
unsafe fn hw_print(service: i32) -> i32 {
    extern "C" {
        fn Host_TryHWPrint(level: i32, text: *const c_char, index: i32) -> i32;
    }
    let level = byte();
    let (text, index) = match service {
        svc::PRINT => (string() as *const c_char, -1),
        68 => { // HW_SVC_INDEXED_PRINT
            let id = string_index();
            if id < 0 { return 0; }
            (ptr::null(), id)
        }
        70 => { // HW_SVC_NAME_PRINT
            let Some(score) = score_slot(byte()) else { return 0; };
            ((&raw const (*score).name).cast(), -1)
        }
        _ => unreachable!(),
    };
    if msg_badread != 0 { return 0; }
    Host_TryHWPrint(level, text, index)
}

// The full byte range names valid styles. H2 treats a missing index as
// fatal before reading the map; HW still attempts the string read.
pub(crate) unsafe fn read_lightstyle(hw: bool) -> bool {
    let index = byte();
    if index < 0 && !hw { return false; }
    let map = string();
    let Some(style) = (&mut *F.styles).get_mut(index as usize) else { return false; };
    crate::brush_types::CL_SetLightstyle(style, map);
    true
}

unsafe fn particle_tail(hw: Option<ParticleMap>) -> (i32, i32, i32) {
    let (color, count, effect) = (short(), byte(), byte());
    // Slot zero is pt_static. Unknown HW IDs must not acquire H2 physics.
    let mapped = hw.map_or(effect, |map| map.get(effect as usize).copied().unwrap_or(map[0]));
    (color, count, mapped)
}

// Retain Raven's two-stage wrapping: adding and subtracting a turn even
// for small positive angles affects rounding in the eight-step interpolation.
fn half_turn(mut a: f32) -> f32 {
    if a > 180.0 { a -= 360.0; } else if a < -180.0 { a += 360.0; }
    a
}
fn normalized(mut a: f32) -> f32 {
    if a >= 360.0 { a -= (360 * (a / 360.0) as i32) as f32; }
    else if a <= 360.0 { a += (360 * (1 + (-a / 360.0) as i32)) as f32; }
    half_turn(a)
}
// H2 rejects a bad index before reading its value. HW discards the
// complete record instead, so the next command stays aligned.
pub(crate) unsafe fn read_stat(stats: &mut [i32; 32], index: i32, compact: bool) -> Option<i32> {
    let value = if compact { byte() } else { long() };
    stats.get_mut(index as usize).map(|slot| core::mem::replace(slot, value))
}

// HW keeps the server camera and additive draw flags separate from the
// rendered view. Both protocols write the live angles and weapon tint.
unsafe fn read_view(cmd: i32, entity: *mut i32, flags: *mut i32, hw: bool) -> Action {
    use svc::*;
    match cmd {
        SET_VIEW => {
            let n = short();
            if hw || (0..EDICTS).contains(&n) { *entity = n; }
        }
        SET_ANGLE | INTERPOLATE => {
            set_angles(&mut *F.viewangles, cmd == INTERPOLATE, !hw && js());
            return Latch;
        }
        SET_VIEW_TINT => *F.tint = byte() as u8,
        SET_VIEW_FLAGS => *flags |= byte(),
        CLEAR_VIEW_FLAGS => *flags &= !byte(),
        _ => unreachable!(),
    }
    Done
}

extern "C" { fn CL_LatchFixAngle(); }

#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn hw_view(service: i32, entity: &mut i32, flags: &mut i32) -> bool {
    let cmd = match service {
        svc::SET_VIEW | svc::SET_ANGLE => service,
        34 | 35 => {
            // HW small/big kicks carry no payload and are not fixangles.
            let next = [if service == 34 { -2.0 } else { -4.0 }, 0.0, 0.0];
            if crate::cl_clock::record_punch(
                &mut *(&raw mut v_punchangles), &mut *F.punchtime, *F.time, next,
            ) {
                *F.punch = next;
            }
            return false;
        }
        53 => svc::SET_VIEW_TINT,
        56 => svc::SET_VIEW_FLAGS,
        57 => svc::CLEAR_VIEW_FLAGS,
        _ => unreachable!(),
    };
    read_view(cmd, entity, flags, true) == Latch
}

unsafe fn set_angles(dest: &mut Vec3, interpolate: bool, js19: bool) {
    for current in dest {
        let new = wire_angle(js19);
        *current = if interpolate {
            let delta = half_turn(normalized(new) - normalized(*current));
            normalized(*current + delta / 8.0)
        } else { new };
    }
}

const STAT_WEAPON: usize = 2;
const STAT_WEAPONFRAME: usize = 5;

unsafe fn client_data() {
    let bits = short();
    if bits & 1 != 0 {
        let old = *F.viewheight;
        *F.viewheight = signed() as f32;
        if old == 0.0 && *F.crouch == 0.0 { *F.crouch = *F.viewheight; }
    }
    if bits & 2 != 0 { *F.pitch = signed() as f32; }
    if bits & 256 != 0 { *F.roll = signed() as f32; }
    let velocity = &mut *F.velocity;
    velocity[1] = velocity[0];
    for i in 0..3 {
        if bits & (4 << i) != 0 { (*F.punch)[i] = signed() as f32; }
        if bits & (32 << i) != 0 { velocity[0][i] = (signed() * 16) as f32; }
    }
    crate::cl_clock::record_punch(
        &mut *(&raw mut v_punchangles), &mut *F.punchtime, *F.time, *F.punch,
    );
    *F.ground = (bits & 1024 != 0) as i32;
    *F.water = (bits & 2048 != 0) as i32;
    if bits & 4096 != 0 { (*F.stats)[STAT_WEAPONFRAME] = byte(); }
    if bits & 8192 != 0 { (*F.stats)[4] = byte(); }
    if bits & 16384 != 0 { (*F.stats)[STAT_WEAPON] = short(); }
}

// Entity updates. Model changes can enter the renderer before the frame
// byte; preserve the half-applied state there and on short reads.
const U_MODEL: i32 = 1 << 10;
const U_CLEAR_ENT: i32 = 1 << 11;
const U_SCALE: i32 = 1 << 18;
const BIT20: i32 = 1 << 20;
const MOVESTEP: i32 = 1;
const RESETMOVE: i32 = 2;
const RESETANIM: i32 = 4;
const FINISH: i32 = 16;

// Alias poses belong to one model. Repeated samples must not restart the blend.
pub(crate) fn set_pose_model(current: &mut Model, flags: &mut i32, next: Model) {
    if *current != next {
        *flags |= RESETANIM;
        *current = next;
    }
}

macro_rules! field {
    ($ent:expr, $name:ident, $ty:ty) => { *($ent).add(F.$name).cast::<$ty>() };
}

// Software reads the palette; GL uses its address to select the player texture.
unsafe fn bind_palette(e: *mut u8, source: *mut u8, visible: *mut u8) {
    field!(e, sourcecolormap, *mut u8) = source;
    field!(e, colormap, *mut u8) = visible;
}

#[cfg(feature = "cl_hw_serverdata")]
unsafe fn publish_palette(ent: *mut u8, player: *mut Presentation, score: *mut Score, slot: i32) -> i32 {
    project_player(&mut *player, &mut *score, 1);
    let colors = (&raw mut (*score).translations).cast();
    bind_palette(ent, colors, colors);
    if (*player).dirty == 0 || field!(ent, model, Model).is_null() { return 0; }

    // End the presentation borrow before the protected renderer callback.
    // A cancelled translation must still be pending for the next update.
    let status = try_new_translation(slot);
    if status == 0 { (*player).dirty = 0; }
    status
}

pub(crate) const MAX_STATICS: i32 = 2048;

#[cfg(feature = "engine_storage")]
#[path = "cl_fixture.rs"]
pub(crate) mod fixture;

unsafe fn entity(n: i32) -> *mut u8 { F.entities.add(n as usize * F.stride) }

// The caller has already restricted the server view to a local player.
pub(crate) unsafe fn prediction_entity(view: i32) -> *mut u8 {
    if (*F.world).is_null() || *F.signon != SIGNONS {
        return core::ptr::null_mut();
    }
    let ent = entity(view);
    if field!(ent, model, Model).is_null() { core::ptr::null_mut() } else { ent }
}

#[cfg(feature = "cl_predict_hw")]
#[export_name = "HWCL_CommitSingle"]
unsafe extern "C" fn commit_single(
    ent: *mut u8, result: &mut crate::cl_predict_hw::Prediction, state: &crate::cl_predict_hw::State,
) {
    result.commit(state, None);
    field!(ent, msgtime, f64) = (*F.mtime)[0];
    publish_prediction(ent, result);
}

#[cfg(all(feature = "cl_predict_hw", feature = "cl_entities_hw"))]
#[export_name = "HWCL_PublishFrame"]
unsafe extern "C" fn publish_frame(local: i32, result: &crate::cl_predict_hw::Prediction) {
    // Planning checks the raw server view. Only the published camera can
    // receive the resulting pose, and never while tracking another player.
    let view = *F.viewentity;
    if result.valid == 0 || local < 0 || crate::cl_entities_hw::view_slot(view) != local {
        return;
    }
    let ent = entity(view);
    // Reapplying even a single step must not interpolate back to the server sample.
    field!(ent, msg_origins, [Vec3; 2])[1] = result.origin;
    publish_prediction(ent, result);
}

#[cfg(feature = "cl_predict_hw")]
unsafe fn publish_prediction(ent: *mut u8, result: &crate::cl_predict_hw::Prediction) {
    field!(ent, msg_origins, [Vec3; 2])[0] = result.origin;
    field!(ent, baseline, Base).values.origin = result.origin;
    *F.live_velocity = result.velocity;
    *F.ground = result.onground;
}

// Apply the authoritative camera before prediction. A world camera only
// changes the view entity; it has no player stance, velocity or weapon.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_ApplyCamera"]
unsafe extern "C" fn apply_camera(
    players: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::PLAYERS],
    view: i32, local: i32, spectator: i32, crouched: i32, dead: i32,
    weapon: *mut u8, viewflags: i32,
) {
    let camera = crate::cl_entities_hw::HWCL_Camera(view, local, spectator, crouched, dead);
    *F.viewentity = camera.entity;
    if let Some(player) = players.get(camera.slot as usize) {
        *F.live_velocity = player.velocity;
        (*F.stats)[STAT_WEAPONFRAME] = player.weaponframe;
        *F.viewheight = camera.height as f32;
        apply_weapon_fields(weapon, player, (*F.stats)[STAT_WEAPON], viewflags);
    }
}

// The renderer may still be displaying a different entity from the
// server's camera until the next frame applies the new view.
pub(crate) unsafe fn publish_view_origin(origin: Vec3) {
    let view = *F.viewentity;
    if !(0..EDICTS).contains(&view) { return; }
    let base = &mut field!(entity(view), baseline, Base);
    base.values.origin = origin;
    base.flags |= 1; // BE_ON
}

unsafe fn ensure(n: i32) -> *mut u8 {
    if *F.num_entities <= n {
        let colors = *H2_ParseRenderer.colors;
        for slot in *F.num_entities..=n {
            field!(entity(slot), colormap, *mut u8) = colors;
        }
        *F.num_entities = n + 1;
    }
    entity(n)
}
// HW packet baselines keep -1 in their int fields on truncation. Narrow
// only at the destination; the two clients also validate model at different
// points, so the shared portion starts just after it.
pub(crate) unsafe fn baseline_fields(origin: &mut [f32; 3], angles: &mut [f32; 3], js19: bool) -> [i32; 6] {
    let fields = core::array::from_fn(|_| byte());
    for i in 0..3 {
        origin[i] = coord();
        angles[i] = wire_angle(js19);
    }
    fields
}

unsafe fn baseline(base: &mut Values) -> Result<(), i32> {
    let index = short();
    base.model = index as i16;
    if !(0..MODELS).contains(&index) { return Err(index); }
    [base.frame, base.colormap, base.skin, base.scale, base.drawflags, base.abslight] =
        baseline_fields(&mut base.origin, &mut base.angles, js()).map(|v| v as u8);
    Ok(())
}

unsafe fn apply_render_fields(
    e: *mut u8, effects: i32, scale: i32, drawflags: i32, abslight: i32,
) {
    field!(e, effects, i32) = effects;
    field!(e, scale, i32) = scale;
    field!(e, drawflags, i32) = drawflags;
    field!(e, abslight, i32) = abslight;
}

// A missing model or unknown frame count gives us no bound yet.
#[cfg(feature = "cl_entities_hw")]
unsafe fn model_frame(model: Model, frame: i32) -> i32 {
    if model.is_null() { return frame; }
    let count = *model.add(H2_ParseRenderer.numframes).cast::<i32>();
    if count > 0 && !(0..count).contains(&frame) { 0 } else { frame }
}

#[cfg(feature = "cl_entities_hw")]
unsafe fn apply_weapon_fields(
    view: *mut u8, player: &crate::cl_entities_hw::Entity, model_index: i32, viewflags: i32,
) {
    let model = render_model(model_index, None);
    set_pose_model(&mut field!(view, model, Model), &mut field!(view, lerpflags, i32), model);
    // Siege may deliver a new weapon before the matching weapon frame.
    // View-only flags survive player updates but never enter the packet state.
    field!(view, frame, i32) = model_frame(model, player.weaponframe);
    apply_render_fields(view, player.effects, player.scale,
                        player.drawflags | viewflags, player.abslight);
}

// The clamped frame is already visible to player translation. Publish the
// remaining fields afterwards, from the full packet rather than its byte baseline.
#[cfg(feature = "cl_entities_hw")]
unsafe fn apply_packet_fields(e: *mut u8, state: &crate::cl_entities_hw::Entity) {
    field!(e, skinnum, i32) = state.skin;
    apply_render_fields(e, state.effects, state.scale, state.drawflags, state.abslight);
    field!(e, alpha, u8) = state.alpha as u8;
}

// Packed flyers reuse temporary slots, not persistent packet baselines.
#[cfg(feature = "cl_entities_hw")]
unsafe fn packed_pose(e: *mut u8, model: Model, colors: *mut u8, origin: Vec3) {
    ptr::write_bytes(e, 0, F.stride);
    field!(e, model, Model) = model;
    field!(e, colormap, *mut u8) = colors;
    field!(e, origin, Vec3) = origin;
}

#[cfg(feature = "cl_entities_hw")]
use crate::cl_packed_hw::{Missile, Raven, CAPACITY as PACKED};

// Draw ravens first, but keep the missile-first tracking indices even
// across missing models. Only initialized slots are handed back to C.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_ProjectFlyers"]
unsafe extern "C" fn project_flyers(
    entities: *mut u8, entries: &mut [core::mem::MaybeUninit<u8>; PACKED * 2], available: i32,
    ravens: &[Raven; PACKED], raven_count: i32, raven_models: &[Model; 2],
    missiles: &[Missile; PACKED], missile_count: i32, missile_models: &[Model; 2],
    colors: *mut u8, spin: &Vec3, drawflags: i32,
) -> i32 {
    let mut n = 0;
    for (i, raven) in ravens[..raven_count as usize].iter().enumerate() {
        if n == available as usize { return n as i32; }
        let model = raven.render_model(raven_models);
        if model.is_null() { continue; }
        let e = entities.add(n * F.stride);
        packed_pose(e, model, colors, raven.origin);
        field!(e, frame, i32) = raven.frame;
        field!(e, angles, Vec3) = raven.angles;
        entries[n].write((missile_count as usize + i) as u8);
        n += 1;
    }
    for (i, missile) in missiles[..missile_count as usize].iter().enumerate() {
        if n == available as usize { break; }
        let model = missile.render_model(missile_models);
        if model.is_null() { continue; }
        let e = entities.add(n * F.stride);
        packed_pose(e, model, colors, missile.origin);
        let star = missile.is_star();
        field!(e, scale, i32) = if star { 50 } else { 10 };
        field!(e, drawflags, i32) = drawflags;
        if star { field!(e, angles, Vec3) = *spin; }
        entries[n].write(i as u8);
        n += 1;
    }
    n as i32
}

// Both clients have consumed the record and accepted the model. H2 keeps
// alpha and effects across reuse; HW has already cleared the whole slot.
unsafe fn activate_static(e: *mut u8, hw: bool) -> i32 {
    let b = &field!(e, baseline, Base).values;
    field!(e, model, Model) = *F.models.add(b.model as usize);
    let colors = *H2_ParseRenderer.colors;
    if hw {
        bind_palette(e, colors, colors);
    } else {
        field!(e, colormap, *mut u8) = colors;
    }
    field!(e, skinnum, i32) = b.skin as i32;
    field!(e, frame, i32) = b.frame as i32;
    apply_render_fields(e, b.effects as i32, b.scale as i32,
                        b.drawflags as i32, b.abslight as i32);
    field!(e, alpha, u8) = b.alpha;
    field!(e, origin, Vec3) = b.origin;
    field!(e, angles, Vec3) = b.angles;
    if hw && (field!(e, model, Model).is_null() || (*F.world).is_null()) { return 0; }
    Host_TryAddEfrags(e)
}

impl Packet {
    unsafe fn spawn(&mut self, numbered: bool) -> Action {
        let e = if numbered {
            self.num = short();
            if !(0..EDICTS).contains(&self.num) { return BadEntity; }
            ensure(self.num)
        } else {
            self.x = *F.num_statics;
            if self.x >= MAX_STATICS {
                // Drain a complete record on overflow, including the model
                // check, without taking an out-of-range entity pointer.
                if self.resume != FullStatics { return FullStatics; }
                if let Err(index) = baseline(&mut self.values) {
                    self.y = index;
                    return BadBaseline;
                }
                return self.barrier();
            }
            *F.num_statics += 1;
            F.statics.add(self.x as usize * F.stride)
        };
        if let Err(index) = baseline(&mut field!(e, baseline, Base).values) {
            self.y = index;
            return BadBaseline;
        }
        if numbered { return Done; }
        Static
    }

    unsafe fn barrier(&self) -> Action {
        if *F.playback != 0 && *F.signon == SIGNONS { DemoBarrier } else { Done }
    }

    unsafe fn fast(&mut self) -> Action {
        self.bits = self.cmd & 127;
        self.cmd = -2;
        for (flag, shift) in [(1, 8), (1 << 15, 16)] {
            if self.bits & flag != 0 {
                let b = byte();
                if b < 0 { return Truncated; }
                self.bits |= b << shift;
            }
        }
        if self.bits & BIT20 != 0 && cl_protocol != HEXENWAIL && !js() { return Unsupported; }
        if *F.signon == SIGNONS - 1 {
            *F.signon = SIGNONS;
            return Signon;
        }
        self.update()
    }

    unsafe fn update(&mut self) -> Action {
        let n = if self.bits & (1 << 14) != 0 { short() } else { byte() };
        self.num = n;
        if !(0..EDICTS).contains(&n) { return BadEntity; }
        let e = ensure(n);
        let base = &mut field!(e, baseline, Base);
        base.flags |= 1;
        let reference = &mut *F.frames;
        let prior = reference.states[..reference.count as usize].iter_mut().find(|s| s.index == n as i16);
        let build = &mut *F.frames.add(1);
        self.state = if *F.build != 0 && build.count < STATES as i32 {
            build.count += 1;
            &mut build.states[build.count as usize - 1]
        } else { ptr::null_mut() };
        self.oldmodel = field!(e, model, Model);
        self.oldframe = field!(e, frame, i32);
        self.removed = CL_Muzzle_TakeRemoved(n);
        let state = if self.bits & U_CLEAR_ENT != 0 {
            ptr::write_bytes(e, 0, F.stride);
            let cleared = State { index: n as i16, ..State::default() };
            if let Some(old) = prior { *old = cleared; }
            cleared
        } else if let Some(old) = prior { *old }
        else { State { index: n as i16, values: base.values, flags: 0 } };
        if !self.state.is_null() { *self.state = state; }
        self.values = state.values;
        self.force = (field!(e, model, Model).is_null() || field!(e, forcelink, i32) != 0) as i32;
        field!(e, msgtime, f64) = (*F.mtime)[0];
        if self.bits & U_MODEL != 0 {
            let index = short();
            if !(0..MODELS).contains(&index) { return BadModel; }
            self.values.model = index as i16;
            if !self.state.is_null() { (*self.state).values.model = index as i16; }
        }
        let model = *F.models.add(self.values.model as usize);
        if field!(e, model, Model) != model {
            field!(e, model, Model) = model;
            if model.is_null() { self.force = 1; }
            else { field!(e, syncbase, f32) = sync_base(model); }
            if F.gl != 0 && n > 0 && n <= *F.maxclients { return Skin; }
            field!(e, lerpflags, i32) |= RESETANIM;
        }
        self.update_pose()
    }

    unsafe fn update_pose(&mut self) -> Action {
        let bits = self.bits;
        let n = self.num;
        let e = entity(n);
        let model = field!(e, model, Model);
        let v = &mut self.values;
        // An entity field is int even when the reference delta is byte:
        // on truncation they must hold -1 and 255 respectively.
        macro_rules! read {
            ($flag:expr, $member:ident) => {
                if bits & $flag != 0 {
                    let value = byte();
                    v.$member = value as u8;
                    value
                } else { v.$member as i32 }
            };
        }
        let frame = read!(64, frame);
        field!(e, frame, i32) = frame;
        let mut shade = read!(1 << 19, colormap);
        let slot = if !model.is_null() && *model.add(H2_ParseRenderer.path).cast::<u32>() == 0 {
            shade = 0; 0
        } else if n <= *F.maxclients { n } else { 0 };
        let colors = if slot == 0 {
            *H2_ParseRenderer.colors
        } else {
            let score = (*F.scores).add((slot - 1) as usize);
            (&raw mut (*score).translations).cast()
        };
        field!(e, colorshade, u8) = shade as u8;
        bind_palette(e, colors, if shade == 0 { colors } else { H2_ParseRenderer.global });
        field!(e, skinnum, i32) = read!(1 << 16, skin);
        field!(e, drawflags, i32) = read!(1 << 16, drawflags);
        field!(e, effects, i32) = read!(1 << 17, effects);
        let origins = &mut field!(e, msg_origins, [Vec3; 2]);
        let angles = &mut field!(e, msg_angles, [Vec3; 2]);
        for (i, mask) in [256, 16, 512].into_iter().enumerate() {
            if bits & (2 << i) != 0 { v.origin[i] = coord(); }
            if bits & mask != 0 { v.angles[i] = angle(); }
        }
        crate::cl_clock::push_pose(origins, angles, v.origin, v.angles, true, self.force != 0);
        let flags = &mut field!(e, lerpflags, i32);
        let time = field!(e, msgtime, f64);
        // jsHexen2's deadline precedes scale. 100's alpha follows it.
        if bits & BIT20 != 0 && js() {
            field!(e, lerpfinish, f64) = time + byte() as f64 / 255.0;
            *flags |= FINISH;
        } else { *flags &= !FINISH; }
        field!(e, scale, i32) = read!(U_SCALE, scale);
        field!(e, abslight, i32) = read!(U_SCALE, abslight);
        if bits & BIT20 != 0 && cl_protocol == HEXENWAIL { v.alpha = byte() as u8; }
        field!(e, alpha, u8) = v.alpha;
        if !self.state.is_null() { (*self.state).values = *v; }
        if bits & 32 != 0 {
            let last = &mut field!(e, movethinktime, f64);
            if *flags & MOVESTEP == 0 { *flags |= RESETMOVE; *last = 0.0; }
            *flags |= MOVESTEP;
            if *F.lerpmove == 0 { field!(e, forcelink, i32) = 1; }
            else if self.force == 0 && (frame != self.oldframe || origins[0] != origins[1] || angles[0] != angles[1]) {
                let window = &mut field!(e, movelerptime, f32);
                *window = think_interval(last, *window, time);
            }
        } else { *flags &= !MOVESTEP; }
        self.entities += 1;
        self.bytes += msg_readcount - self.pos;
        if self.force != 0 {
            field!(e, origin, Vec3) = v.origin;
            field!(e, angles, Vec3) = v.angles;
            field!(e, forcelink, i32) = 1;
            if !model.is_null() && (model != self.oldmodel || self.removed != 0) { return NewEntity; }
        }
        Done
    }

    unsafe fn reference(&mut self) -> Action {
        *F.last_frame = *F.current_frame;
        *F.last_sequence = *F.sequence;
        *F.current_frame = byte() as u8;
        *F.sequence = byte() as u8;
        let base = &mut *F.frames;
        let new = &mut *F.frames.add(1);
        let merged = &mut *F.frames.add(2);
        if *F.build == 2 || *F.last_sequence != *F.sequence {
            if *F.build == 2 { base.count = 0; }
            else if (1..=5).contains(&*F.reference) {
                // Sorted deltas replace held states; removals beat both. Cap
                // the union independently of the (larger) edict number space.
                let (mut a, mut b, mut r, mut out) = (0, 0, 0, 0);
                for n in 0..*F.num_entities as i16 {
                    if out == STATES { break; }
                    let old = a < base.count as usize && base.states[a].index == n;
                    let updated = b < new.count as usize && new.states[b].index == n;
                    if r < *F.num_remove && *F.removals.add(r as usize) == n { r += 1; }
                    else if updated || old {
                        merged.states[out] = if updated { new.states[b] } else { base.states[a] };
                        out += 1;
                    }
                    a += old as usize;
                    b += updated as usize;
                }
                base.states[..out].copy_from_slice(&merged.states[..out]);
                base.count = out as i32;
            }
            new.count = 0;
            merged.count = 0;
            *F.build = 1;
            *F.reference = *F.current_frame;
        } else { *F.build = 0; }
        for n in 1..*F.num_entities { field!(entity(n), baseline, Base).flags &= !1; }
        for state in &base.states[..base.count as usize] {
            self.num = state.index as i32;
            if !(0..EDICTS).contains(&self.num) { return BadEntity; }
            let e = ensure(self.num);
            let model = *F.models.add(state.values.model as usize);
            set_pose_model(&mut field!(e, model, Model), &mut field!(e, lerpflags, i32), model);
            field!(e, baseline, Base).flags |= 1;
        }
        Done
    }

    unsafe fn remove(&mut self) -> Action {
        if self.index >= self.x { return Done; }
        self.num = short();
        if *F.build != 0 { *F.removals.add(self.index as usize) = self.num as i16; }
        if !(0..EDICTS).contains(&self.num) { return BadRemoval; }
        self.index += 1;
        let e = ensure(self.num);
        field!(e, baseline, Base).flags &= !1;
        field!(e, forcelink, i32) = 1;
        Removed
    }
}

// Both clients update the same QC fields before bit 6 diverges: H2 sends
// a weapon byte, HW signals a teleport lock without consuming a byte.
unsafe fn inventory_prefix() -> (i32, i32) {
    let (sc1, sc2) = inventory_masks();
    if sc1 & 1 != 0 { *F.vars[0] = short() as f32; }
    for i in 1..=5 {
        if sc1 & (1 << i) != 0 { *F.vars[i] = byte() as f32; }
    }
    (sc1, sc2)
}

unsafe fn mana_and_artifacts(sc1: i32, bit: &mut i32) -> Option<(i32, i32)> {
    while *bit <= 24 {
        let i = *bit;
        *bit += 1;
        if sc1 & (1 << i) == 0 { continue; }
        let value = if i == 9 { long() } else { byte() };
        *F.vars[i as usize] = value as f32;
        if i >= 10 { return Some((i - 9, value)); }
    }
    None
}

#[export_name = "HWCL_TryInventory"]
unsafe extern "C" fn hw_inventory(
    movetype: *mut i32, hasted: *mut f32, now: f64, teleport_until: *mut f64,
) -> i32 {
    // End the prediction borrows before either protected callback. HW
    // refreshes both displays even for an empty delta; H2 uses field masks.
    read_hw_inventory(&mut *movetype, &mut *hasted, now, &mut *teleport_until);
    inventory_changed(true, true)
}

unsafe fn read_hw_inventory(
    movetype: &mut i32, hasted: &mut f32, now: f64, teleport_until: &mut f64,
) {
    let (sc1, sc2) = inventory_prefix();
    let mut bit = 7;
    while mana_and_artifacts(sc1, &mut bit).is_some() {}
    inventory_tail(sc1, sc2, true);
    // Missing fields must not replace prediction with unrelated view state.
    if sc1 & (1 << 27) != 0 { *movetype = *F.vars[27] as i32; }
    if sc1 & (1 << 29) != 0 { *hasted = *F.vars[29]; }
    // SC1_TELEPORT_TIME carries no duration. Raven's client holds the
    // movement lock for two seconds unless the next reliable update ends it.
    if sc1 & (1 << 6) != 0 { *teleport_until = now + 2.0; }
}

// H2 resumes here after the last item-count callback. HW has no pages.
unsafe fn inventory_tail(sc1: i32, sc2: i32, hw: bool) {
    for i in 25..32 {
        if sc1 & (1 << i) == 0 { continue; }
        if i == 28 { *F.camera = byte(); continue; }
        let value = match i {
            29 => float(),
            25 | 26 | 31 if !hw => float(),
            _ => byte() as f32,
        };
        *F.vars[i] = value;
    }
    if sc2 & 1 != 0 { *F.vars[32] = if hw { byte() as f32 } else { float() }; }
    for i in 1..=8 {
        if sc2 & (1 << i) != 0 { *F.vars[32 + i] = byte() as f32; }
    }
    // HW defines bits 9 and 10 but sends no values for them.
    if !hw {
        for i in 9..=10 {
            if sc2 & (1 << i) != 0 { *F.vars[32 + i] = float(); }
        }
    }
    for i in 11..=18 {
        if sc2 & (1 << i) == 0 { continue; }
        let puzzle = string();
        if !hw { q_strlcpy(F.puzzles.add(i - 11).cast(), puzzle, 10); }
    }
    if sc2 & (1 << 19) != 0 { *F.vars[43] = short() as f32; }
    if sc2 & (1 << 20) != 0 { *F.vars[44] = byte() as f32; }
    if sc2 & (1 << 21) != 0 { *F.vars[45] = float(); }
}

unsafe fn mask(test: i32) -> i32 {
    let mut bits = 0;
    for i in 0..4 {
        if test & (1 << i) != 0 { bits |= byte() << (i * 8); }
    }
    bits
}

unsafe fn inventory_masks() -> (i32, i32) {
    let groups = byte();
    (mask(groups), mask(groups >> 4))
}

impl Packet {
    unsafe fn inventory(&mut self) -> Action {
        // The two runs of QC fields use the wire bit order, not entvars_t
        // order. Each artifact count updates the live page before the next
        // one is read. cameramode alone is an int, not a QC float.
        if self.bit == 0 {
            (self.sc1, self.sc2) = inventory_prefix();
            if self.sc1 & (1 << 6) != 0 { *F.vars[6] = byte() as f32; }
            self.bit = 7;
        }
        if let Some((id, count)) = mana_and_artifacts(self.sc1, &mut self.bit) {
            self.x = id;
            self.y = count;
            return InventoryCount;
        }
        inventory_tail(self.sc1, self.sc2, false);
        if cl_protocol > RAVEN_111 {
            if self.sc2 & (1 << 22) != 0 { *F.objectives = long() as u32; }
            if self.sc2 & (1 << 23) != 0 { *F.objectives2 = long() as u32; }
        }
        if EXTENDED {
            let mut page = F.pages;
            loop {
                let test = byte();
                self.sc3 = mask(test);
                // -1 on an exhausted reader has the continuation bit set.
                if msg_badread != 0 { break; }
                let more = test & 16 != 0;
                // Drain the whole chain even after exhausting local storage.
                for i in 0..32 {
                    if self.sc3 & (1 << i) == 0 { continue; }
                    let count = byte();
                    if count & 128 != 0 {
                        let id = byte();
                        if !page.is_null() { (*page).item[i] = id; }
                    }
                    if !page.is_null() { (*page).count[i] = count & 127; }
                }
                if !page.is_null() {
                    if more && (*page).next.is_null() {
                        let mut next = page.add(1);
                        while next < F.pages.add(8) && (*next).id != 0 { next = next.add(1); }
                        if next < F.pages.add(8) { (*page).next = next; }
                    }
                    if (*page).id == 0 {
                        *F.next_page = (*F.next_page).wrapping_add(1);
                        (*page).id = *F.next_page;
                    }
                    page = (*page).next;
                }
                if !more { break; }
            }
        }
        self.x = (self.sc1 & 0x01ff_ffff != 0 || self.sc2 & 0x1e != 0) as i32;
        self.y = (self.sc1 & 0x01ff_fc00 != 0 || self.sc3 != 0) as i32;
        InventoryChanged
    }
}

unsafe fn packet() -> &'static [u8] {
    core::slice::from_raw_parts(net_message.data, net_message.cursize as usize)
}

unsafe fn level_name() {
    let game = byte();
    let old = !matches!(game, 0 | 1);
    EXTENDED = cl_protocol >= UH2 && !old;
    *F.gametype = if old { 0 } else { game };
    if old {
        // Pre-release 1.14 demos have neither a game byte nor inventory
        // pages. Backtrack from the first map path past the extra NULs.
        msg_readcount -= 1;
        let start = msg_readcount as usize;
        let data = packet();
        if let Some(offset) = data[start..].windows(6).position(|s| s.starts_with(b"maps/")) {
            msg_readcount += offset as i32;
            let mut end = msg_readcount as usize - 2;
            while end > start && data[end] == 0 { end -= 1; }
            let mut name = end;
            while name > start && (32..127).contains(&data[name - 1]) { name -= 1; }
            let len = end - name + 1;
            if len < 40 {
                ptr::copy_nonoverlapping(data.as_ptr().add(name), F.level.cast(), len);
                *F.level.add(len) = 0;
            } else { q_strlcpy(F.level, c"keep_demo".as_ptr(), 40); }
            return;
        }
    } else if game == 1 && cl_protocol > RAVEN_111 {
        sv_kingofhill = short();
    }
    q_strlcpy(F.level, string(), 40);
}

impl Packet {
    unsafe fn version(&self) -> Action {
        cl_protocol = long();
        if matches!(cl_protocol, 18..=21 | HEXENWAIL) { Protocol }
        else if self.cmd == svc::SERVER_INFO { WrongProtocol }
        else { BadVersion }
    }

    unsafe fn model_list(&mut self) -> Action {
        self.s = string();
        if *self.s == 0 {
            self.s = (&raw const MODEL_NAMES[1]).cast();
            return WorldName;
        }
        if self.models == MODELS { self.s = c"model precaches".as_ptr(); return TooMany; }
        q_strlcpy((&raw mut MODEL_NAMES[self.models as usize]).cast(), self.s, 64);
        self.models += 1;
        TouchModel
    }

    unsafe fn sound_list(&mut self) -> Action {
        self.s = string();
        if *self.s == 0 {
            self.x = match cl_protocol { 18 => 256, 19 | 20 => 512, _ => SOUNDS };
            return Report;
        }
        if self.sounds == SOUNDS { self.s = c"sound precaches".as_ptr(); return TooMany; }
        q_strlcpy((&raw mut SOUND_NAMES[self.sounds as usize]).cast(), self.s, 64);
        self.sounds += 1;
        TouchSound
    }

    unsafe fn extensions(&mut self) -> Action {
        if cl_protocol >= UH2 {
            let mut effects = 1;
            loop {
                let name = CStr::from_ptr(string());
                if name.is_empty() { break; }
                if effects == MODELS { self.s = c"model effects".as_ptr(); return TooMany; }
                // The software client never read the GL extension fields.
                if F.gl != 0 {
                    for i in 2..self.models {
                        let model = *F.models.add(i as usize);
                        if name == CStr::from_ptr(model.add(H2_ParseRenderer.name).cast()) {
                            let flags = short();
                            let rgba = [float(), float(), float(), float()];
                            *model.add(H2_ParseRenderer.flags).cast::<i32>() = flags;
                            *model.add(H2_ParseRenderer.glow).cast::<[f32; 4]>() = rgba;
                        }
                    }
                }
                effects += 1;
            }
            let mut items = 0;
            loop {
                let id = byte();
                // A truncated id is -1 forever. Do not create an unbounded
                // sequence of overrides for it; resume at the bad-read check.
                if id < 0 { return FinishInfo; }
                if id == 0 { break; }
                let icon = string();
                let table = core::slice::from_raw_parts_mut(*F.items, 256);
                let Some(item) = table.iter_mut().find(|item| item.id == 0 || item.id == id) else {
                    self.s = c"item defs".as_ptr(); return TooMany;
                };
                item.id = id;
                q_strlcpy(item.icon.as_mut_ptr(), icon, 64);
                *F.num_items += 1;
                items += 1;
            }
            if *F.precache != 0 { total_loading_size = self.models + self.sounds + effects + items; }
        }
        self.index = 0;
        self.loading_sounds = 1;
        BeginSounds
    }

    unsafe fn load_next(&mut self) -> Action {
        self.index += 1;
        if self.loading_sounds != 0 {
            if self.index >= self.sounds { return EndSounds; }
            self.s = (&raw const SOUND_NAMES[self.index as usize]).cast();
            LoadSound
        } else {
            if self.index >= self.models { return PlayerModels; }
            self.s = (&raw const MODEL_NAMES[self.index as usize]).cast();
            ModelStatus
        }
    }

    unsafe fn loaded(&mut self) -> Action {
        if self.loading_sounds == 0 && (*F.models.add(self.index as usize)).is_null() { return MissingModel; }
        if *F.active == 0 && *F.playback == 0 { SaveMessage } else { self.load_next() }
    }

    unsafe fn server_info(&mut self) -> Action {
        match self.resume {
            BeginInfo => self.version(),
            Protocol => {
                *F.maxclients = byte();
                if !(1..=16).contains(&*F.maxclients) { return BadClients; }
                Scores
            }
            Scores => { level_name(); Title }
            Title => {
                ptr::write_bytes(F.models, 0, MODELS as usize);
                self.models = 1;
                MODEL_NAMES[1][0] = 0;
                self.model_list()
            }
            TouchModel => self.model_list(),
            WorldName => {
                ptr::write_bytes(F.samples, 0, SOUNDS as usize);
                self.sounds = 1;
                self.sound_list()
            }
            TouchSound => self.sound_list(),
            Report => {
                if *F.precache != 0 {
                    total_loading_size = self.models + self.sounds;
                    current_loading_size = 1;
                    loading_stage = 2;
                }
                self.s = (&raw const MODEL_NAMES[1]).cast();
                FileBase
            }
            FileBase => {
                if *self.s != 0 { LoadWorld }
                else if *F.playback != 0 { SkipDemo }
                else { NoWorld }
            }
            LoadWorld => { self.index = 1; self.loading_sounds = 0; self.load_next() }
            ModelStatus => if *F.precache != 0 { LoadModel } else { FindModel },
            LoadModel | LoadSound if self.resume == LoadModel || *F.precache != 0 => {
                current_loading_size += 1;
                Progress
            }
            FindModel | LoadSound | Progress => self.loaded(),
            SaveMessage => PollMessage,
            PollMessage => match self.x {
                0 => RestoreMessage,
                1 => ReliableMessage,
                2 if byte() == svc::NOP => PollMessage,
                2 => NotNop,
                _ => InvalidMessage,
            },
            RestoreMessage => {
                let time = self.clock as f32;
                if time - LAST_NOP < 5.0 { return self.load_next(); }
                LAST_NOP = time;
                SendNop
            }
            SendNop | BeginSounds => self.load_next(),
            PlayerModels if (*F.items).is_null() => AllocateItems,
            AllocateItems => {
                *F.num_items = 15;
                for i in 0..15 {
                    let item = &mut *(*F.items).add(i);
                    item.id = i as i32 + 1;
                    q_snprintf(item.icon.as_mut_ptr(), item.icon.len(), c"gfx/arti%02d.lmp".as_ptr(), i as i32);
                }
                self.extensions()
            }
            PlayerModels => self.extensions(),
            EndSounds => {
                total_loading_size = 0;
                loading_stage = 0;
                install_world();
                BuildWorld
            }
            _ => FinishInfo,
        }
    }
}

// H2 rejects a bad slot before consuming its payload. HW drains the
// record even when the scoreboard has not been allocated yet.
unsafe fn read_frags(score: Option<*mut Score>) {
    let frags = short();
    if let Some(score) = score { (*score).frags = frags; }
}

#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn hw_score(service: i32) {
    let slot = byte();
    match service {
        svc::UPDATE_FRAGS => read_frags(score_slot(slot)),
        37 => { // HW_SVC_UPDATEENTERTIME, not H2's updateclass
            let time = float();
            if let Some(score) = score_slot(slot) { (*score).enter_time = time; }
        }
        _ => unreachable!(),
    }
}

// Services without a maintained presentation in the HW client. A failed
// short leaves the cursor in place; a subsequent byte may still consume
// the last octet. Preserve field reads rather than skipping a byte count.
#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn hw_skip_presentation(service: i32) -> bool {
    match service {
        27 | 28 | 33 => {} // killedmonster, foundsecret, sellscreen
        30 => {
            // HW intermission carries a camera pose, not H2's episode
            // number. Angles are always bytes, independent of H2 protocol.
            coords();
            for _ in 0..3 { MSG_ReadAngle(); }
        }
        36 => { byte(); short(); }          // updateping: slot, ping
        69 => { byte(); byte(); byte(); }   // targetupdate: angle, pitch, distance
        75 => { byte(); short(); byte(); }  // updatedminfo
        76..=82 => { byte(); byte(); }      // siege info/team/losses, key and doc flags
        83 => { byte(); }                   // playerskipped
        _ => return false,
    }
    true
}

impl Packet {
    unsafe fn score(&mut self) -> Action {
        self.x = byte();
        let Some(score) = score_slot(self.x) else { return BadSlot; };
        match self.cmd {
            svc::UPDATE_FRAGS => read_frags(Some(score)),
            svc::UPDATE_NAME => (*score).set_name(string()),
            _ => {
                let value = byte();
                if self.cmd == svc::UPDATE_CLASS { (*score).player_class = value as f32; }
                else { (*score).colors = value; }
                return Translate;
            }
        }
        Done
    }

    unsafe fn command(&mut self) -> Action {
        use svc::*;
        match self.cmd {
            128..=255 => return self.fast(),
            NOP | TOGGLE_STATBAR => (),
            TIME => { (*F.mtime)[1] = (*F.mtime)[0]; (*F.mtime)[0] = float() as f64; }
            CLIENT_DATA => client_data(),
            VERSION => return self.version(),
            DISCONNECT => return Disconnect,
            PRINT => {
                self.s = string();
                if intro_playing == 0 && *F.seeking == 0 {
                    if CStr::from_ptr(self.s).to_bytes().starts_with(b"\x02\nVERSION ")
                        && packet().get(msg_readcount as usize) == Some(&(SERVER_INFO as u8)) { return Banner; }
                    return Print;
                }
            }
            CENTER_PRINT | PLAQUE => return Display,
            STUFF_TEXT => { self.s = string(); if *F.seeking == 0 { return Stuff; } }
            DAMAGE => return Damage,
            SERVER_INFO => { MAP_MUSIC = true; return BeginInfo; }
            SET_VIEW | SET_ANGLE | INTERPOLATE | SET_VIEW_TINT | SET_VIEW_FLAGS | CLEAR_VIEW_FLAGS =>
                return read_view(self.cmd, F.viewentity, F.view_flags, false),
            LIGHT_STYLE => if !read_lightstyle(false) { return BadStyle; },
            SOUND | SPAWN_STATIC_SOUND | UPDATE_SOUND | UPDATE_LARGE | STOP_SOUND | STOP_LARGE =>
                return self.sound.read(self.cmd, false),
            UPDATE_NAME | UPDATE_FRAGS | UPDATE_COLORS | UPDATE_CLASS => return ScoreStart,
            KING_OF_HILL => sv_kingofhill = short() - 1,
            PARTICLE | PARTICLE2 | PARTICLE3 | PARTICLE4 | RAIN_EFFECT | EXPLOSION => return Particles,
            SPAWN_BASELINE | SPAWN_STATIC => return self.spawn(self.cmd == SPAWN_BASELINE),
            TEMP_ENTITY => return Temp,
            SET_PAUSE => { *F.paused = byte(); return Pause; }
            SIGNON_NUM => {
                self.x = byte();
                if self.x <= *F.signon { return BadSignon; }
                *F.signon = self.x;
                return Signon;
            }
            KILLED_MONSTER | FOUND_SECRET => {
                let stat = &mut (*F.stats)[if self.cmd == KILLED_MONSTER { 14 } else { 13 }];
                *stat = stat.wrapping_add(1);
            }
            UPDATE_STAT => {
                self.x = byte();
                if !(0..32).contains(&self.x) { return BadStat; }
                self.y = read_stat(&mut *F.stats, self.x, false).unwrap();
                return Stat;
            }
            CD_TRACK => {
                *F.track = byte();
                *F.looptrack = byte();
                // During signon wait for the MIDI name to choose between
                // the two. Mid-level changes don't interrupt a forced track.
                if *F.seeking == 0 && !MAP_MUSIC && numbered_music() { return Music; }
            }
            MIDI_NAME => {
                q_strlcpy(F.midi, string(), 128);
                MAP_MUSIC = false;
                if *F.seeking == 0 { return Music; }
            }
            INTERMISSION => {
                if (*F.stats)[STAT_QUAKEHUD] == QHUD_QUAKE { return QuakeIntermission; }
                self.x = byte();
                return Intermission;
            }
            FINALE => {
                let quake = (*F.stats)[STAT_QUAKEHUD] == QHUD_QUAKE;
                if !quake && FS_QuakeMode() != QUAKEMAPS { return BadFinale; }
                self.s = string();
                return if quake { Finale } else { MapsFinale };
            }
            SELL_SCREEN => { if (*F.stats)[STAT_QUAKEHUD] != QHUD_QUAKE { return BadSell; } }
            START_EFFECT => return StartEffect,
            END_EFFECT => return EndEffect,
            REFERENCE => return self.reference(),
            CLEAR_EDICTS => {
                self.x = byte();
                if *F.build != 0 { *F.num_remove = self.x as i16; }
                self.index = 0;
                return self.remove();
            }
            UPDATE_INV => {
                self.bit = 0;
                return self.inventory();
            }
            MOD_NAME => {
                q_strlcpy(F.mod_name, string(), 128);
                if *F.mod_name != 0 { return ModName; }
            }
            SKY_BOX => { self.s = string(); if *self.s != 0 { return Sky; } }
            FOG => return Fog,
            _ => return Unknown,
        }
        Done
    }

    unsafe fn next(&mut self) -> Action {
        let action = match self.resume {
            Done => {
                LastServerMessageSize = LastServerMessageSize.max(net_message.cursize);
                self.cmd = -1;
                self.clock = realtime - LAST_TIME;
                return PacketStart;
            }
            PacketStart => {
                if *F.shownet == 1 { LAST_TIME = realtime; }
                *F.ground = 0;
                MSG_BeginReading();
                Done
            }
            Show => self.command(),
            Signon if self.cmd == -2 => self.update(),
            Skin => { field!(entity(self.num), lerpflags, i32) |= RESETANIM; self.update_pose() }
            ScoreStart => self.score(),
            FullStatics => self.spawn(false),
            Static | StaticSound | BadStaticSound => self.barrier(),
            Removed => self.remove(),
            InventoryCount => self.inventory(),
            FinishInfo => Done,
            _ if self.cmd == svc::SERVER_INFO => self.server_info(),
            _ => Done,
        };
        if action != Done { return action; }
        loop {
            if msg_badread != 0 { return BadRead; }
            self.prev = self.cmd;
            self.prev_pos = self.pos;
            self.pos = msg_readcount;
            self.cmd = byte();
            if self.cmd < 0 { return End; }
            if *F.shownet == 2 { return Show; }
            let action = self.command();
            if action != Done { return action; }
        }
    }
}

unsafe fn advance(p: &mut Packet) -> Action {
    p.resume = p.next();
    p.resume
}

// Return a disposition to the checked boundary; no nonlocal exits run
// across this frame, including on a malformed keepalive during precache.
#[repr(i32)]
enum Disposition { Drop = 1, Fatal, EndGame }

#[cold]
unsafe fn packet_error(p: &Packet) -> i32 {
    let mut text = core::mem::MaybeUninit::<[c_char; 1024]>::uninit();
    macro_rules! drop_packet {
        ($message:expr) => { Host_PacketError(Disposition::Drop, $message.as_ptr()) };
        ($format:expr, $($arg:expr),+) => {{
            let out = text.as_mut_ptr().cast();
            q_snprintf(out, 1024, $format.as_ptr(), $($arg),+);
            Host_PacketError(Disposition::Drop, out)
        }};
    }
    match p.resume {
        BadRead => drop_packet!(c"CL_ParseServerMessage: Bad server message%s", protocol_hint()),
        Unknown => drop_packet!(c"CL_ParseServerMessage: Illegible server message %d%s", p.cmd, protocol_hint()),
        Disconnect => Host_PacketError(Disposition::EndGame, c"Server disconnected\n".as_ptr()),
        BadVersion => drop_packet!(c"CL_ParseServerMessage: Server is protocol %i instead of %i, %i, %i or %i",
            cl_protocol, RAVEN_112, 20i32, UH2, HEXENWAIL),
        BadSignon => drop_packet!(c"Received signon %i when at %i", p.x, *F.signon),
        BadStat => {
            let out = text.as_mut_ptr().cast();
            q_snprintf(out, 1024, c"svc_updatestat: %i is invalid".as_ptr(), p.x);
            Host_PacketError(Disposition::Fatal, out)
        }
        BadStyle => Host_PacketError(Disposition::Fatal, c"svc_lightstyle > MAX_LIGHTSTYLES".as_ptr()),
        BadSlot => drop_packet!(c"CL_ParseServerMessage: %s > MAX_CLIENTS", service_name(p.cmd)),
        BadFinale => drop_packet!(c"CL_ParseServerMessage: svc_finale from Hexen II gamecode"),
        BadSell => drop_packet!(c"CL_ParseServerMessage: svc_sellscreen from Hexen II gamecode"),
        BadSoundEntity => drop_packet!(c"CL_ParseStartSoundPacket: ent = %i", p.sound.entity),
        BadUpdateEntity => drop_packet!(c"svc_sound_update_pos: ent = %i", p.sound.entity),
        BadBaseline => drop_packet!(c"CL_ParseBaseline: bad modelindex %i%s", p.y, protocol_hint()),
        BadEntity => drop_packet!(c"CL_EntityNum: %i is an invalid number%s", p.num, protocol_hint()),
        BadModel => drop_packet!(c"CL_ParseUpdate: bad modnum%s", protocol_hint()),
        Truncated => drop_packet!(c"Truncated entity update%s", protocol_hint()),
        Unsupported => drop_packet!(c"Unsupported entity update bit 20 on protocol %i%s", cl_protocol, protocol_hint()),
        BadRemoval => drop_packet!(c"CL_ParseServerMessage: Entity %d exceeds MAX_EDICTS (%d)", p.num, EDICTS),
        MissingModel => drop_packet!(c"Model %s not found", p.s),
        InvalidMessage => drop_packet!(c"CL_KeepaliveMessage: CL_GetMessage failed"),
        ReliableMessage => drop_packet!(c"CL_KeepaliveMessage: received a message"),
        NotNop => drop_packet!(c"CL_KeepaliveMessage: datagram wasn't a nop"),
        _ => unreachable!(),
    }
}

extern "C" {
    fn Cmd_TryInvoke(callback: unsafe extern "C" fn()) -> i32;
    fn V_ParseDamage();
    fn Sbar_Changed();
    fn SB_InvChanged();
    fn Host_TryPrecacheSound(name: *const c_char, out: *mut *mut u8) -> i32;
    fn Host_TryLoadModel(name: *const c_char, out: *mut Model) -> i32;
    fn Host_TryLoadingStatus(text: *const c_char) -> i32;
    fn SCR_LoadingTick();
    fn R_NewMap();
    fn CL_PrecacheTEntSounds();
    #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_S_ClearPrecache")]
    fn S_ClearPrecache();
    #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_S_BeginPrecaching")]
    fn S_BeginPrecaching();
    #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_S_EndPrecaching")]
    fn S_EndPrecaching();
}

// Both protocols leave armor, blood and the inflictor origin for the view
// reader. A host cancellation must return before C propagates the failure.
unsafe fn try_damage() -> i32 {
    Cmd_TryInvoke(V_ParseDamage)
}

// Stop at the first cancelled callback. HW propagates the status in C;
// H2 returns it through the packet loop without advancing the next action.
macro_rules! checked {
    ($call:expr) => {{
        let status = $call;
        if status != 0 { return status; }
    }};
}
macro_rules! invoke {
    ($callback:ident) => { checked!(Cmd_TryInvoke($callback)) };
}

unsafe fn inventory_changed(statusbar: bool, inventory: bool) -> i32 {
    if statusbar { invoke!(Sbar_Changed); }
    if inventory { invoke!(SB_InvChanged); }
    0
}

// The longest field is the 127-byte mod name, plus its label.
macro_rules! report {
    ($sink:ident, $format:expr, $($arg:expr),+) => {{
        let mut text = core::mem::MaybeUninit::<[c_char; 160]>::uninit();
        let out = text.as_mut_ptr().cast();
        q_snprintf(out, 160, $format.as_ptr(), $($arg),+);
        checked!($sink(out));
    }};
}

#[cfg(feature = "cl_entities_hw")]
fn hw_baseline_fields(b: &mut Values, state: &crate::cl_entities_hw::Entity) {
    b.model = state.model as i16;
    b.frame = state.frame as u8;
    b.colormap = state.colormap as u8;
    b.skin = state.skin as u8;
    b.scale = state.scale as u8;
    b.drawflags = state.drawflags as u8;
    b.abslight = state.abslight as u8;
}

#[cfg(feature = "cl_entities_hw")]
const BE_ON: u8 = 1;

#[cfg(feature = "cl_entities_hw")]
#[repr(C)]
struct EntityCursor {
    state: *const crate::cl_entities_hw::Entity,
    number: i32,
    highest: i32,
    player: i32,
    announce: i32,
}

// Yield before renderer and console callbacks. C owns the packet tables
// throughout the pass and consumes each selected record before resuming.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_NextEntity"]
unsafe extern "C" fn next_entity(
    players: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::PLAYERS],
    entities: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::ENTITIES],
    cursor: &mut EntityCursor, seen: &mut u32,
) -> i32 {
    const _: () = assert!(crate::cl_entities_hw::PLAYERS == u32::BITS as usize);
    for number in (cursor.number as usize).saturating_add(1)..entities.len() {
        let (state, player) = crate::cl_entities_hw::packet_slot(players, entities, number);
        let active = state.active != 0;
        if !active && field!(entity(number as i32), baseline, Base).flags & BE_ON == 0 {
            continue;
        }
        cursor.number = number as i32;
        cursor.player = player as i32;
        cursor.announce = 0;
        cursor.state = ptr::null();
        if active {
            cursor.highest = cursor.number;
            cursor.state = state;
            if player {
                let bit = 1u32 << (number - 1);
                cursor.announce = (*seen & bit == 0) as i32;
                *seen |= bit;
            }
        }
        return 1;
    }
    0
}

// Dynamic poses belong to the interpolation and prediction paths. Do not
// replace the baseline origin or angles with the incoming packet sample.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities_hw"))]
#[export_name = "HWCL_TryProjectPacket"]
unsafe extern "C" fn try_project_packet(
    ent: *mut u8, msgtime: f64, player: *mut Presentation, slot: i32,
    packet: *const crate::cl_entities_hw::Entity, advance: i32, reset_out: *mut i32,
) -> i32 {
    // A null cursor sample retires the slot. The renderer still needs the
    // old links; only the next active sample should signal a new entity.
    if packet.is_null() {
        checked!(Host_TryRemoveEfrags(ent));
        ptr::write_bytes(ent, 0, F.stride);
        *reset_out = 0;
        return 0;
    }

    let model = render_model((*packet).model, player.as_ref());
    let model_changed = field!(ent, model, Model) != model;
    if model_changed { checked!(Host_TryRemoveEfrags(ent)); }

    let state = &*packet;
    let base = &mut field!(ent, baseline, Base);
    let reset = base.flags & BE_ON == 0 || model_changed;
    base.flags = BE_ON;
    hw_baseline_fields(&mut base.values, state);
    base.values.effects = state.effects as u8;
    base.values.alpha = state.alpha as u8;
    let origins = &mut field!(ent, msg_origins, [Vec3; 2]);
    let angles = &mut field!(ent, msg_angles, [Vec3; 2]);
    crate::cl_clock::push_pose(origins, angles, state.origin, state.angles, advance != 0, reset);
    // Only relinking consumes a pending snap, not a later packet.
    if reset { field!(ent, forcelink, i32) = 1; }
    field!(ent, msgtime, f64) = msgtime;
    field!(ent, model, Model) = model;
    field!(ent, frame, i32) = model_frame(model, state.frame);
    *reset_out = reset as i32;

    // Translation sees the new model and pose, but the previous skin.
    // End packet and pose borrows before entering the renderer.
    if player.is_null() {
        let colors = *H2_ParseRenderer.colors;
        bind_palette(ent, colors, colors);
    } else {
        // Alias skin dimensions can change even with identical userinfo.
        if model_changed { (*player).dirty = 1; }
        if let Some(score) = score_slot(slot) {
            checked!(publish_palette(ent, player, score, slot));
        }
    }
    apply_packet_fields(ent, &*packet);
    if model_changed && !model.is_null() && !(*F.world).is_null() {
        return Host_TryAddEfrags(ent);
    }
    0
}

#[cfg(feature = "cl_entities_hw")]
unsafe fn hw_static() -> i32 {
    // Drain the unnumbered prespawn record even on overflow or a bad model:
    // the reliable stream can carry "cmd spawn" immediately after it.
    let state = crate::cl_entities_hw::read_baseline();
    let slot = *F.num_statics;
    if slot >= MAX_STATICS {
        return Host_TryPacketPrint(c"Too many HexenWorld static entities\n".as_ptr());
    }

    *F.num_statics = slot + 1;
    let e = F.statics.add(slot as usize * F.stride);
    ptr::write_bytes(e, 0, F.stride);
    let b = &mut field!(e, baseline, Base).values;
    hw_baseline_fields(b, &state);
    b.origin = state.origin;
    b.angles = state.angles;
    if msg_badread != 0 { return 0; }
    if !(0..MODELS).contains(&state.model) {
        report!(Host_TryPacketPrint, c"HexenWorld static has bad model index %d\n", state.model);
        return 0;
    }
    report!(Host_TryPacketDebug, c"HexenWorld static %d: model %d frame %d scale %d\n",
            slot + 1, state.model, state.frame, state.scale);
    activate_static(e, true)
}

#[export_name = "CL_TryBeginSounds"]
unsafe extern "C" fn begin_sounds(clear_slots: i32) -> i32 {
    invoke!(S_ClearPrecache);
    // H2 already cleared these slots before reading the server lists.
    if clear_slots != 0 { ptr::write_bytes(F.samples, 0, SOUNDS as usize); }
    Cmd_TryInvoke(S_BeginPrecaching)
}

#[export_name = "CL_TryLoadSound"]
unsafe extern "C" fn load_sound(name: *const c_char, index: i32, total: i32) -> i32 {
    report!(Host_TryLoadingStatus, c"Precaching sounds %d/%d", index, total);
    invoke!(SCR_LoadingTick);
    Host_TryPrecacheSound(name, F.samples.add(index as usize))
}

#[export_name = "CL_TryEndSounds"]
unsafe extern "C" fn end_sounds() -> i32 {
    invoke!(S_EndPrecaching);
    Cmd_TryInvoke(CL_PrecacheTEntSounds)
}

#[export_name = "CL_TryLoadWorld"]
unsafe extern "C" fn load_world(map: *const c_char, name: *const c_char, out: *mut Model) -> i32 {
    report!(Host_TryLoadingStatus, c"Loading map %s", map);
    invoke!(SCR_LoadingTick);
    Host_TryLoadModel(name, out)
}

#[export_name = "CL_TryModelStatus"]
unsafe extern "C" fn model_status(index: i32, total: i32) -> i32 {
    report!(Host_TryLoadingStatus, c"Precaching models %d/%d", index, total);
    Cmd_TryInvoke(SCR_LoadingTick)
}

#[export_name = "CL_InstallWorld"]
unsafe extern "C" fn install_world() {
    *F.world = *F.models.add(1);
    field!(entity(0), model, Model) = *F.world;
}

#[export_name = "CL_TryBuildWorld"]
unsafe extern "C" fn build_world() -> i32 {
    checked!(Host_TryLoadingStatus(c"Building world".as_ptr()));
    invoke!(SCR_LoadingTick);
    Cmd_TryInvoke(R_NewMap)
}

// Loading a model or sound can poll the same network buffer for keepalives.
// Save only the occupied bytes, and do not retain a borrow over the poll.
#[no_mangle]
pub unsafe extern "C" fn CL_TryParseServerMessage() -> i32 {
    extern "C" {
        fn Host_TryPacketMap(text: *const c_char) -> i32;
        fn Host_TryPacketTrace(text: *const c_char) -> i32;
        fn Host_TryResetMapReport() -> i32;
        fn Host_TryServerBanner(text: *const c_char, local: i32) -> i32;
        fn Host_TryStatChanged(stat: i32, old: i32, new: i32) -> i32;
        fn Host_TryInventoryCount(id: i32, count: i32) -> i32;
        fn CL_RecalcView();
        fn CL_PacketPause(paused: i32);
        fn CDAudio_Pause();
        fn CDAudio_Resume();
        #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_MusicPause")]
        fn BGM_Pause();
        #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_MusicResume")]
        fn BGM_Resume();
        fn CL_SetupIntermission(index: i32);
        fn GL_PostProcess_ResetWaterwarpPreview();
        fn Game_ClassAvailable(class: i32) -> i32;
        fn CL_ClassModel(index: i32) -> *const c_char;
        fn Host_TryPollMessage(result: *mut i32) -> i32;
        fn Host_TrySendNop() -> i32;
        fn Sys_DoubleTime() -> f64;
        fn Host_TryIndex(callback: unsafe extern "C" fn(i32), n: i32) -> i32;
        fn Host_TryFindModel(name: *const c_char, out: *mut Model) -> i32;
        fn Cbuf_AddText(text: *const c_char);
        fn SbarQ_Finale(text: *const c_char);
        fn SbarQ_FinaleQuakeMaps(text: *const c_char);
        fn Sky_LoadSkyBox(text: *const c_char);
        fn Mod_TouchModel(text: *const c_char);
        #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_S_TouchSound")]
        fn S_TouchSound(text: *const c_char);
        fn CL_Muzzle_NewEntity(index: i32);
        fn CL_Muzzle_Removed(index: i32);
        fn Host_TryPacketAlloc(bytes: i32, name: *const c_char, out: *mut *mut u8) -> i32;
        fn COM_FileBase(input: *const c_char, out: *mut c_char, size: usize);
        fn Host_LoadStrings();
        fn CL_LoadPuzzleStrings();
        fn CL_LoadInfoStrings();
        fn Game_HasPortals() -> i32;
        #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_HunkCheck")]
        fn Hunk_Check();
        static mut menu_disabled_mouse: i32;
        fn IN_ActivateMouse();
        fn CL_SignonReply();
        fn SbarQ_Intermission();
        fn CL_ParseTEnt();
        fn CL_ParseEffect();
        fn CL_EndEffect();
        fn Fog_ParseServerMessage();
        fn CL_DemoKeys_Clear();
        fn D_ShowLoadingSize();
        fn CL_StopPlayback();
        fn CL_NextDemo();
        fn SCR_BeginLoadingPlaque();
        fn CL_ClearState();
    }
    static mut SAVED_DATA: [u8; 32768] = [0; 32768];
    let mut saved = core::mem::MaybeUninit::<SizeBufC>::uninit();
    let mut packet: Packet = core::mem::zeroed();
    loop {
        let action = advance(&mut packet);
        let print = match action {
            PacketStart | Show | End => *F.shownet != 0,
            Print | FullStatics | WrongProtocol | BadClients | Title | TooMany | NoWorld |
            Unknown | SkipDemo => true,
            _ => false,
        };
        if print && diagnostic(&packet).is_err() { return 1; }
        match action {
            End | Done => return 0,
            PacketStart | Show | Print | FullStatics | WrongProtocol | BadClients |
            Title | TooMany | NoWorld => continue,
            BadRead | Unknown | Disconnect | BadVersion | BadSignon | BadStat | BadStyle |
            BadSlot | BadFinale | BadSell | BadSoundEntity | BadUpdateEntity | BadBaseline |
            BadEntity | BadModel | Truncated | Unsupported | BadRemoval | MissingModel |
            InvalidMessage | ReliableMessage | NotNop => return packet_error(&packet),
            Particles => checked!(particles(packet.cmd, None)),
            Sound | StaticSound | StopSound | UpdateSound => checked!(packet.sound.play(action, false)),
            Scores | AllocateItems => {
                let (bytes, name) = if action == Scores {
                    (*F.maxclients as usize * core::mem::size_of::<Score>(), c"scores")
                } else {
                    (core::mem::size_of::<[Item; 256]>(), c"ex_items_cl")
                };
                let mut allocation = ptr::null_mut();
                checked!(Host_TryPacketAlloc(bytes as i32, name.as_ptr(), &mut allocation));
                if action == Scores { *F.scores = allocation.cast(); }
                else { *F.items = allocation.cast(); }
            }
            FileBase => COM_FileBase(packet.s, F.map_name, 40),
            ModelStatus => checked!(model_status(packet.index, packet.models - 1)),
            BuildWorld => {
                checked!(build_world());
                if *F.active == 0 { invoke!(Host_LoadStrings); }
                invoke!(CL_LoadPuzzleStrings);
                if Game_HasPortals() != 0 { invoke!(CL_LoadInfoStrings); }
                invoke!(Hunk_Check);
                menu_disabled_mouse = 0;
                invoke!(IN_ActivateMouse);
            }
            LoadSound => checked!(load_sound(packet.s, packet.index, packet.sounds - 1)),
            Display => checked!(display(packet.cmd, false)),
            Stuff => checked!(Host_TryText(Cbuf_AddText, packet.s)),
            Finale => checked!(Host_TryText(SbarQ_Finale, packet.s)),
            MapsFinale => checked!(Host_TryText(SbarQ_FinaleQuakeMaps, packet.s)),
            Sky => checked!(Host_TryText(Sky_LoadSkyBox, packet.s)),
            TouchModel => checked!(Host_TryText(Mod_TouchModel, packet.s)),
            TouchSound => checked!(Host_TryText(S_TouchSound, packet.s)),
            Translate => checked!(try_new_translation(packet.x)),
            NewEntity => checked!(Host_TryIndex(CL_Muzzle_NewEntity, packet.num)),
            Removed => checked!(Host_TryIndex(CL_Muzzle_Removed, packet.num)),
            Static => checked!(activate_static(F.statics.add(packet.x as usize * F.stride), false)),
            LoadWorld => checked!(load_world(F.map_name, packet.s, F.models.add(1))),
            LoadModel => checked!(Host_TryLoadModel(packet.s, F.models.add(packet.index as usize))),
            FindModel => checked!(Host_TryFindModel(packet.s, F.models.add(packet.index as usize))),
            Signon => invoke!(CL_SignonReply),
            Latch => invoke!(CL_LatchFixAngle),
            ScoreStart => invoke!(Sbar_Changed),
            Music => invoke!(CL_PlayMapMusic),
            QuakeIntermission => invoke!(SbarQ_Intermission),
            Damage => checked!(try_damage()),
            Temp => invoke!(CL_ParseTEnt),
            StartEffect => invoke!(CL_ParseEffect),
            EndEffect => invoke!(CL_EndEffect),
            Fog => invoke!(Fog_ParseServerMessage),
            DemoBarrier => invoke!(CL_DemoKeys_Clear),
            Progress => invoke!(D_ShowLoadingSize),
            InventoryChanged => checked!(inventory_changed(packet.x != 0, packet.y != 0)),
            SkipDemo => {
                invoke!(CL_StopPlayback);
                invoke!(CL_NextDemo);
            }
            BeginSounds => checked!(begin_sounds(0)),
            EndSounds => checked!(end_sounds()),
            SaveMessage => {
                saved.write((&raw const net_message).read());
                ptr::copy_nonoverlapping(net_message.data, (&raw mut SAVED_DATA).cast(), net_message.cursize as usize);
            }
            RestoreMessage => {
                // Only the zero-result poll after SaveMessage reaches here.
                net_message = saved.assume_init_read();
                ptr::copy_nonoverlapping((&raw const SAVED_DATA).cast(), net_message.data, net_message.cursize as usize);
                packet.clock = Sys_DoubleTime();
            }
            Protocol => {
                let suffix = if js() { c" (jsHexen2)" } else { c"" };
                report!(Host_TryPacketMap, c"Server protocol: %i%s\n", cl_protocol, suffix.as_ptr());
            }
            Stat => checked!(Host_TryStatChanged(packet.x, packet.y, (*F.stats)[packet.x as usize])),
            Pause => {
                let paused = *F.paused != 0;
                if paused {
                    invoke!(CDAudio_Pause);
                    invoke!(BGM_Pause);
                } else {
                    invoke!(CDAudio_Resume);
                    invoke!(BGM_Resume);
                }
                checked!(Host_TryIndex(CL_PacketPause, paused as i32));
            }
            Banner => checked!(Host_TryServerBanner(packet.s, (*F.active != 0 && *F.playback == 0) as i32)),
            Intermission => {
                checked!(Host_TryIndex(CL_SetupIntermission, packet.x));
                CL_RecalcView();
            }
            ModName => report!(Host_TryPacketDebug, c"Server gamedir: %s\n", F.mod_name),
            BadSoundIndex => report!(Host_TryPacketDebug, c"CL_ParseStartSoundPacket: sound_num %i out of range\n", packet.sound.index),
            BadStaticSound => report!(Host_TryPacketDebug, c"CL_ParseStaticSound: sound_num %i out of range\n", packet.sound.index),
            Skin => checked!(Host_TryPlayerSkin(packet.num - 1)),
            InventoryCount => checked!(Host_TryInventoryCount(packet.x, packet.y)),
            BeginInfo => {
                if *F.active == 0 { checked!(Host_TryResetMapReport()); }
                report!(Host_TryPacketTrace, c"Server info: %d bytes, offset %d\n", net_message.cursize, msg_readcount);
                if *F.playback != 0 { invoke!(SCR_BeginLoadingPlaque); }
                invoke!(CL_ClearState);
            }
            WorldName => report!(Host_TryPacketMap, c"World model: %s\n", packet.s),
            Report => report!(Host_TryPacketMap, c"Precache: %d/%d models, %d/%d sounds\n",
                packet.models - 1, MODELS - 1, packet.sounds - 1, packet.x - 1),
            PlayerModels => {
                for i in 0..5 {
                    let slot = &raw mut player_models[i];
                    if Game_ClassAvailable(i as i32 + 1) != 0 {
                        checked!(Host_TryFindModel(CL_ClassModel(i as i32), slot));
                    } else { *slot = ptr::null_mut(); }
                }
            }
            FinishInfo => {
                CL_RecalcView();
                invoke!(GL_PostProcess_ResetWaterwarpPreview);
            }
            PollMessage => checked!(Host_TryPollMessage(&mut packet.x)),
            SendNop => {
                checked!(Host_TryPacketTrace(c"Sending keepalive to server\n".as_ptr()));
                checked!(Host_TrySendNop());
            }
        }
    }
}

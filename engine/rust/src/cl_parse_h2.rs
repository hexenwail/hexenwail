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

use crate::cl_colors::color_components;
use crate::clientdata_bits::*;
use crate::h2_protocol::{
    is_js19, PROTOCOL_HEXENWAIL_1, PROTOCOL_RAVEN_111, PROTOCOL_RAVEN_112, PROTOCOL_UH2_114, PROTOCOL_UQE_113,
};
use crate::inventory_bits::*;
use crate::entity_update::{h2::*, BIT20, U_ALPHA};
use crate::lerp_flags::{FINISH, MOVESTEP, RESETANIM, RESETMOVE};
use core::ffi::{c_char, CStr};
use core::ptr;
use crate::msg_io::{read_precache_path, PrecacheEntry};
use crate::msg_io::{msg_readcount, msg_badread, MSG_BeginReading, MSG_ReadAngle,
    MSG_ReadByte as byte, MSG_ReadChar as signed, MSG_ReadShort as short,
    MSG_ReadLong as long, MSG_ReadFloat as float, MSG_ReadCoord as coord,
    MSG_ReadString as string};
use crate::shared_consts::HW_MAX_CLIENTS;
use crate::sizebuf::SizeBufC;

use crate::shared_consts::{H2_MAX_CLIENT_STATES, H2_MAX_EDICTS as EDICTS, H2_MAX_LIGHTSTYLES,
    H2_MAX_MODELS, H2_MAX_SOUNDS, MAX_QPATH};
const MODELS: i32 = H2_MAX_MODELS as i32;
const SOUNDS: i32 = H2_MAX_SOUNDS as i32;
const STATES: usize = H2_MAX_CLIENT_STATES * 2;
const SIGNONS: i32 = 4;
const QHUD_QUAKE: i32 = 1;
const QUAKEMAPS: i32 = 1;
const STAT_QUAKEHUD: usize = 31;

#[cfg(any(feature = "cl_entities_hw", feature = "cl_hw_serverdata"))]
use crate::svc_ops::*;

mod svc {
    pub(super) use crate::svc_ops::{
        SVC_NOP as NOP, SVC_UPDATESTAT as UPDATE_STAT, SVC_TIME as TIME, SVC_PRINT as PRINT,
        SVC_STUFFTEXT as STUFF_TEXT, SVC_SETANGLE as SET_ANGLE, SVC_LIGHTSTYLE as LIGHT_STYLE,
        SVC_UPDATENAME as UPDATE_NAME, SVC_UPDATEFRAGS as UPDATE_FRAGS, SVC_UPDATECOLORS as UPDATE_COLORS,
        SVC_DAMAGE as DAMAGE, SVC_SIGNONNUM as SIGNON_NUM, SVC_UPDATECLASS as UPDATE_CLASS,
        SVC_SETVIEW as SET_VIEW, SVC_SERVERINFO as SERVER_INFO, SVC_CLIENTDATA as CLIENT_DATA,
        SVC_SPAWNBASELINE as SPAWN_BASELINE, SVC_SETPAUSE as SET_PAUSE, SVC_CDTRACK as CD_TRACK,
        SVC_MIDI_NAME as MIDI_NAME, SVC_REFERENCE as REFERENCE, SVC_CLEAR_EDICTS as CLEAR_EDICTS,
        SVC_UPDATE_INV as UPDATE_INV, SVC_MOD_NAME as MOD_NAME, SVC_SKYBOX as SKY_BOX,
        SVC_DISCONNECT as DISCONNECT, SVC_SOUND as SOUND, SVC_STOPSOUND as STOP_SOUND,
        SVC_PARTICLE as PARTICLE, SVC_PARTICLE2 as PARTICLE2, SVC_PARTICLE3 as PARTICLE3,
        SVC_PARTICLE4 as PARTICLE4, SVC_SOUND_UPDATE_POS as UPDATE_SOUND,
        SVC_STOPSOUND_LARGE as STOP_LARGE, SVC_SOUND_UPDATE_POS_LARGE as UPDATE_LARGE,
        SVC_VERSION as VERSION, SVC_SPAWNSTATIC as SPAWN_STATIC,
        SVC_RAINEFFECT as RAIN_EFFECT, SVC_TEMP_ENTITY as TEMP_ENTITY,
        SVC_CENTERPRINT as CENTER_PRINT, SVC_KILLEDMONSTER as KILLED_MONSTER,
        SVC_FOUNDSECRET as FOUND_SECRET, SVC_SPAWNSTATICSOUND as SPAWN_STATIC_SOUND,
        SVC_INTERMISSION as INTERMISSION, SVC_FINALE as FINALE,
        SVC_SELLSCREEN as SELL_SCREEN, SVC_SET_VIEW_FLAGS as SET_VIEW_FLAGS,
        SVC_CLEAR_VIEW_FLAGS as CLEAR_VIEW_FLAGS, SVC_START_EFFECT as START_EFFECT,
        SVC_END_EFFECT as END_EFFECT, SVC_PLAQUE as PLAQUE,
        SVC_PARTICLE_EXPLOSION as EXPLOSION, SVC_SET_VIEW_TINT as SET_VIEW_TINT,
        SVC_SETANGLE_INTERPOLATE as INTERPOLATE, SVC_UPDATE_KINGOFHILL as KING_OF_HILL,
        SVC_TOGGLE_STATBAR as TOGGLE_STATBAR, SVC_FOG as FOG,
    };
}

#[repr(u8)]
#[derive(Clone, Copy, PartialEq)]
#[derive(Default)]
enum Action {
    #[default]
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

use crate::{ClientStats, Vec3};
use crate::ModelPtr as Model;
use crate::QPath as Path;

#[repr(C)]
pub(crate) struct Score {
    name: [c_char; crate::shared_consts::MAX_SCOREBOARDNAME],
    enter_time: f32,
    frags: i32,
    colors: i32,
    translations: [u8; 64 * 256],
    player_class: f32,
}

/// # Safety
/// `glyphs` must provide three writable bytes. Both HUDs display just the
/// first three characters of a right-aligned %3i, even for wider scores.
#[no_mangle]
pub unsafe extern "C" fn CL_HudNumber3(glyphs: *mut u8, value: i32) {
    let mut text = [b' '; 11];
    let start = crate::packet_error::prepend_decimal(&mut text, value).min(text.len() - 3);
    // SAFETY: three bytes remain in the local buffer, disjoint from the HUD.
    unsafe { ptr::copy_nonoverlapping(text.as_ptr().add(start), glyphs, 3) };
}

/// # Safety
/// Supply three writable frame bytes and a two- or three-cell field.
/// Unlike the small score font, large digits clip from the left.
#[no_mangle]
pub unsafe extern "C" fn CL_HudDigitFrames(frames: *mut u8, value: i32, digits: i32) -> i32 {
    let mut text = [0; 11];
    let start = crate::packet_error::prepend_decimal(&mut text, value).max(text.len() - digits as usize);
    let visible = &text[start..];
    for (i, &glyph) in visible.iter().enumerate() {
        let frame = if glyph == b'-' { 10 } else { glyph - b'0' };
        // SAFETY: the visible suffix fits in the caller's three frame slots.
        unsafe { frames.add(i).write(frame) };
    }
    visible.len() as i32
}

/// # Safety
/// `text` supplies twelve writable bytes for a signed decimal and its NUL.
#[no_mangle]
pub unsafe extern "C" fn CL_HudStat(text: *mut c_char, value: i32, width: i32) {
    // Minimum width includes the sign. Zeroes go after it, never before.
    let mut field = [b'0'; 12];
    field[11] = 0;
    let digits = crate::packet_error::prepend_decimal(&mut field[..11], value.unsigned_abs());
    let start = (digits - usize::from(value < 0)).min(11 - width.clamp(0, 11) as usize);
    if value < 0 { field[start] = b'-'; }
    // SAFETY: the suffix including NUL fits in the disjoint HUD field.
    unsafe { ptr::copy_nonoverlapping(field.as_ptr().add(start).cast(), text, field.len() - start) };
}

/// # Safety
/// `text` supplies the same twelve writable bytes as CL_HudStat.
#[no_mangle]
pub unsafe extern "C" fn CL_HudMana(text: *mut c_char, value: i32, maximum: i32) -> i32 {
    // Both HUD layouts check negative mana before applying the upper limit.
    let mana = if value < 0 { 0 } else { value.min(maximum) };
    // SAFETY: the caller supplies the complete small-font field.
    unsafe { CL_HudStat(text, mana, 3) };
    mana
}

/// # Safety
/// The client thread owns the scoreboard and supplies HW_MAX_CLIENTS
/// writable, disjoint slot indices. Only the returned prefix is initialized.
#[no_mangle]
pub unsafe extern "C" fn CL_SortFrags(order: *mut i32) -> i32 {
    // SAFETY: no callback can replace the allocation during this scan.
    let (scores, count) = unsafe { (*F.scores, *F.maxclients) };
    if scores.is_null() || count <= 0 { return 0; }
    // SAFETY: signon allocated one initialized score per live slot.
    let scores = unsafe { core::slice::from_raw_parts(scores, (count as usize).min(HW_MAX_CLIENTS)) };
    let mut used = 0;
    for (slot, score) in scores.iter().enumerate() {
        if score.name[0] == 0 { continue; }
        // SAFETY: only previous insertions are readable. Insert after tied
        // players so they retain slot order, including at either int limit.
        let ranked = unsafe { core::slice::from_raw_parts(order, used) };
        let pos = ranked.partition_point(|&i| scores[i as usize].frags >= score.frags);
        // SAFETY: used <= slot < HW_MAX_CLIENTS. The suffix shift may overlap.
        unsafe {
            ptr::copy(order.add(pos), order.add(pos + 1), used - pos);
            order.add(pos).write(slot as i32);
        }
        used += 1;
    }
    used as i32
}

// Only the engine thread changes the scoreboard allocation. Resolve the
// slot again after a host callback rather than retaining a score borrow.
/// # Safety
/// Run on the client thread with a null scoreboard or maxclients live records.
/// The returned slot may only be used before the next host callback.
unsafe fn score_slot(slot: i32) -> Option<*mut Score> {
    // SAFETY: Read the allocation and its live bound together, without callbacks.
    let (scores, count) = unsafe { (*F.scores, *F.maxclients) };
    if scores.is_null() || !(0..count).contains(&slot) { return None; }
    // SAFETY: The slot lies inside the non-null client allocation.
    Some(unsafe { scores.add(slot as usize) })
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

/// # Safety
/// Pass a live renderer model on the engine thread.
unsafe fn sync_base(model: Model) -> f32 {
    // SAFETY: The renderer exports the aligned synctype offset for this build.
    if unsafe { *model.add(H2_ParseRenderer.sync).cast::<i32>() } == 1 {
        // Preserve the C reciprocal and single draw only for random-sync models.
        // SAFETY: The renderer and libc use the same engine-thread RNG.
        (f64::from(unsafe { rand() }) * (1.0 / f64::from(unsafe { H2_ParseRenderer.rand_max }))) as f32
    } else { 0.0 }
}

// Both H2 score updates and the HexenWorld presentation path use this.
/// # Safety
/// Run on the client thread with installed score and renderer layouts. Software
/// translation requires disjoint initialized colormaps and renderer class rows;
/// callbacks must return with these invariants restored.
unsafe fn try_new_translation(slot: i32) -> i32 {
    // SAFETY: The caller supplies the live scoreboard and client count.
    let Some(score) = (unsafe { score_slot(slot) }) else {
        // SAFETY: The host consumes a literal diagnostic synchronously.
        return unsafe { Host_PacketError(Disposition::Fatal, c"CL_NewTranslation: slot > cl.maxclients".as_ptr()) };
    };
    // SAFETY: score_slot checked this slot and no callback has run yet.
    let (class, colors, gl) = unsafe { ((*score).player_class, (*score).colors, F.gl) };
    if class == 0.0 { return 0; }
    // SAFETY: Only a live GL slot is submitted; no score borrow crosses dispatch.
    if gl != 0 { return unsafe { Host_TryPlayerSkin(slot) }; }
    let (top, bottom) = color_components(colors);
    if top > 11 || bottom > 11 {
        let mut text = [0; 48];
        let line = numeric_report(&mut text, &[(b"Invalid Player Color: ", top), (b",", bottom)], b"\n", b"");
        // SAFETY: The formatted C string lives through this synchronous print.
        let status = unsafe { Host_TryPacketPrint(line.as_ptr().cast()) };
        if status != 0 { return status; }
    }
    // SAFETY: Re-resolve the allocation after printing.
    let Some(score) = (unsafe { score_slot(slot) }) else { return 0; };
    // SAFETY: Software only: these maps are disjoint and live until the next callback.
    unsafe {
        translate_palette((&raw mut (*score).translations).cast(), *H2_ParseRenderer.colors,
            *H2_ParseRenderer.translation, &*H2_ParseRenderer.offsets, (*score).player_class as i32, (top, bottom));
    }
    0
}

// Check full HW userinfo integers before packing them. Masking first
// could turn an invalid value into one of player.lmp's ten ramps.
fn color_ramp(color: i32) -> i32 {
    if (1..=10).contains(&color) { color } else { 0 }
}

fn player_class(class: i32) -> i32 {
    if (1..=5).contains(&class) { class } else { 1 }
}

#[repr(C)]
pub(crate) struct Presentation {
    skin: [u8; 64],
    class: i32,
    top: i32,
    bottom: i32,
    dirty: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
use crate::cl_hw_serverdata::{next_precache, DownloadList, Transfer};

/// # Safety
/// The client owns the disjoint transfer, player table and reliable queue.
/// After closing the stream, supply stable resolved paths through cleanup
/// or a null target if either path failed to resolve.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryFinishDownload"]
unsafe extern "C" fn finish_download(
    file: *mut Transfer, temp: *const c_char, target: *const c_char,
    players: *mut [Presentation; HW_MAX_CLIENTS], message: *mut crate::sizebuf::SizeBufC,
) -> i32 {
    use crate::cl_hw_serverdata::{install_download, Install};
    use crate::libc_ffi::Sys_unlink;
    // SAFETY: the caller keeps both path buffers live independently of the transfer.
    let outcome = unsafe { install_download(temp, target) };
    // SAFETY: reporting consumes the transfer paths before retirement clears them.
    let result = unsafe { crate::cl_hw_serverdata::report_install(file, outcome, message) };
    if result != 0 { return result; }
    // SAFETY: reporting returned. Only a final block makes the previous
    // skin slot retryable, even if a local file won the rename.
    let file = unsafe { &mut *file };
    file.clear_file();
    if file.list == DownloadList::Skin && (1..=HW_MAX_CLIENTS as i32).contains(&file.cursor) {
        unsafe { (*players)[file.cursor as usize - 1].dirty = 1 };
    }
    if matches!(outcome, Install::Exists | Install::RenameError) {
        // SAFETY: these outcomes require a resolved temporary path.
        unsafe { Sys_unlink(temp) };
    }
    0
}

// Skin slots are zero-based. Return the complete path for the same length
// and component checks as model and sound downloads, never a truncated name.
#[cfg(feature = "cl_hw_serverdata")]
fn next_skin_file(
    scores: Option<&[Score; HW_MAX_CLIENTS]>, players: &[Presentation; HW_MAX_CLIENTS],
    file: &mut Transfer, path: &mut [u8; crate::cl_hw_serverdata::DOWNLOAD_PATH_LEN],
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
        crate::cl_hw_serverdata::download_path(path, b"skins/", name, b".pcx");
        return 1;
    }
    0
}

/// # Safety
/// The client keeps the optional score table and presentation slots live
/// throughout the walk, separate from the transfer and reliable queue.
/// The server count stays live through cleanup. Finish returns checked host status.
/// Supply the partial stream cleanup callback as for HWCL_TryCancelDownload.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TrySkinDownloads"]
unsafe extern "C" fn skin_downloads(
    scores: *const [Score; HW_MAX_CLIENTS], players: *const [Presentation; HW_MAX_CLIENTS],
    file: *mut Transfer, message: *mut crate::sizebuf::SizeBufC, server: *const i32,
    cleanup: Option<unsafe extern "C" fn()>,
    finish: unsafe extern "C" fn(*mut crate::sizebuf::SizeBufC, i32) -> i32,
) -> i32 {
    use crate::cl_hw_serverdata::{announce_skins, HWCL_TryCancelDownload, HWCL_TryCheckDownload};
    // SAFETY: snapshot the cursor before the checked announcement.
    let result = unsafe { announce_skins((*file).cursor) };
    if result != 0 { return result; }
    let mut path = [0; crate::cl_hw_serverdata::DOWNLOAD_PATH_LEN];
    let mut requested = 0;
    // SAFETY: release all table and transfer borrows before each lookup.
    while unsafe { next_skin_file(scores.as_ref(), &*players, &mut *file, &mut path) } != 0 {
        // SAFETY: the terminated stack path stays live through submission.
        let result = unsafe { HWCL_TryCheckDownload(path.as_ptr().cast(), file, message, &mut requested) };
        if result != 0 || requested != 0 { return result; }
    }
    // SAFETY: release all player and transfer borrows before retiring the walk.
    let result = unsafe { HWCL_TryCancelDownload(file, message, cleanup) };
    if result != 0 { return result; }
    // SAFETY: sample the live server only after cleanup, without a queue borrow.
    unsafe { finish(message, *server) }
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

    /// # Safety
    /// Supply the current terminated userinfo string, disjoint from both records.
    unsafe fn userinfo(&mut self, score: &mut Score, info: *const c_char) {
        use crate::libc_ffi::atoi;
        // First occurrence wins, even when empty. Missing fields reset
        // rather than inheriting the previous occupant's appearance.
        let (mut name, mut skin) = (false, false);
        let (mut class, mut top, mut bottom) = (None, None, None);
        // SAFETY: The visitor consumes each terminated field before the next pair; atoi
        // and bounded name copying do not call the host or overwrite MSG storage.
        unsafe {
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
        }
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
fn project_player(player: &mut Presentation, score: &mut Score, fallback: i32) {
    if player.class == 0 {
        player.set_class(fallback);
    }
    score.colors = (player.top << 4) | player.bottom;
    score.player_class = player.class as f32;
}

impl Score {
    /// # Safety
    /// Pass a readable C string disjoint from this score.
    unsafe fn set_name(&mut self, name: *const c_char) {
        // SAFETY: The destination spans the entire fixed-size name field.
        unsafe { q_strlcpy(self.name.as_mut_ptr(), name, self.name.len()); }
    }
}

// Drain even rejected records before attempting a synchronous palette update.
/// # Safety
/// Run on the client thread with the selected MSG reader and live scoreboard.
/// Players and levels must be exclusive and separate from both.
#[cfg(feature = "cl_hw_serverdata")]
pub(crate) unsafe fn hw_identity(
    service: i32, players: *mut [Presentation; HW_MAX_CLIENTS], levels: *mut [i32; HW_MAX_CLIENTS],
) -> i32 {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    let slot = wire.byte();
    // SAFETY: only the packet thread accesses these disjoint player slots.
    let player = unsafe { &mut *players }.get_mut(slot as usize);
    // SAFETY: The caller supplies the live scoreboard.
    let score = unsafe { score_slot(slot) };
    let (player, score) = match service {
        HW_SVC_UPDATEUSERINFO => {
            wire.long(); // userid
            let info = wire.string();
            let (Some(p), Some(score)) = (player, score) else { return 0; };
            // SAFETY: The checked record is exclusive; the fresh MSG string is still live.
            unsafe { p.userinfo(&mut *score, info); }
            (p as *mut Presentation, score)
        }
        HW_SVC_UPDATEPCLASS => {
            let packed = wire.byte();
            let (Some(p), Some(score)) = (player, score) else { return 0; };
            p.set_class((packed >> 5) & 7);
            // SAFETY: the matching player index also bounds the level table.
            unsafe { (*levels)[slot as usize] = packed & 31; }
            (p as *mut Presentation, score)
        }
        _ => unreachable!(),
    };
    // SAFETY: the checked slot maps to a one-based player entity. Neither
    // table remains borrowed when the translation callback runs.
    unsafe { publish_palette(entity(slot + 1), player, score, slot) }
}

mod palette {
    #![forbid(unsafe_code)]

    pub(super) type Map = [u8; 64 * 256];
    // Two masks followed by ten selectable rows in gfx/player.lmp.
    pub(super) type Class = [[u8; 256]; 12];

    // The scoreboard's forward scan kept the last hit of each mask
    // independently. Without a ramp it showed the mask byte itself.
    pub(super) fn swatch(rows: &Class, mask: usize, color: i32) -> Option<u8> {
        let i = rows[mask].iter().rposition(|&pixel| pixel != 255)?;
        let ramp = super::color_ramp(color) as usize;
        Some(rows[if ramp == 0 { mask } else { ramp + 1 }][i])
    }

    pub(super) fn indices(rows: &Class, top: usize, bottom: usize) -> [u8; 256] {
        let mut indices = [0u8; 256];
        for (i, index) in indices.iter_mut().enumerate() {
            // The bottom ramp wins where both masks select the same pixel.
            *index = if bottom != 0 && rows[1][i] != 255 {
                rows[bottom + 1][i]
            } else if top != 0 && rows[0][i] != 255 {
                rows[top + 1][i]
            } else { i as u8 };
        }
        indices
    }

    pub(super) fn apply(dest: &mut Map, source: &Map, rows: &Class, top: usize, bottom: usize) {
        let indices = indices(rows, top, bottom);
        for (out, row) in dest.chunks_exact_mut(256).zip(source.chunks_exact(256)) {
            for (pixel, &index) in out.iter_mut().zip(&indices) {
                *pixel = row[index as usize];
            }
        }
    }
}

/// # Safety
/// `rows` points at the selected class's two masks and ten initialized
/// palette rows. `dest` provides 256 disjoint writable bytes.
#[no_mangle]
pub unsafe extern "C" fn CL_PlayerTranslationIndices(dest: *mut u8, rows: *const u8, colors: i32) {
    let (top, bottom) = color_components(colors);
    // SAFETY: the renderer selected a complete class in player.lmp.
    let rows = unsafe { &*rows.cast::<palette::Class>() };
    let indices = palette::indices(rows, color_ramp(top) as usize, color_ramp(bottom) as usize);
    // SAFETY: initialize the full output without reading the caller's scratch.
    unsafe { dest.cast::<[u8; 256]>().write(indices) };
}

/// # Safety
/// Supply the selected class's twelve initialized player.lmp rows and two
/// disjoint writable scoreboard colors. Empty masks leave the prior color intact.
#[no_mangle]
pub unsafe extern "C" fn CL_ScoreboardColors(rows: *const u8, colors: i32, top: *mut i32, bottom: *mut i32) {
    // SAFETY: the caller selected one complete class, disjoint from the outputs.
    let rows = unsafe { &*rows.cast::<palette::Class>() };
    let (shirt, pants) = color_components(colors);
    for (mask, color, out) in [(0, shirt, top), (1, pants, bottom)] {
        if let Some(pixel) = palette::swatch(rows, mask, color) {
            // SAFETY: each output points to its own writable C int.
            unsafe { out.write(i32::from(pixel)) };
        }
    }
}

/// # Safety
/// Supply disjoint, initialized 64-grade maps. For a selected class the
/// renderer supplies its 12 rows at the fixed nonnegative class offset.
/// No renderer callback may run while these maps are borrowed.
unsafe fn translate_palette(
    dest: *mut u8, source: *const u8, data: *const u8, offsets: &[i32; 5],
    class: i32, (top, bottom): (i32, i32),
) {
    let top = color_ramp(top) as usize;
    let bottom = color_ramp(bottom) as usize;
    // SAFETY: Both pointers span complete byte-aligned maps with exclusive output.
    let source = unsafe { &*source.cast::<palette::Map>() };
    let dest = unsafe { &mut *dest.cast::<palette::Map>() };
    if !(1..=5).contains(&class) || (top == 0 && bottom == 0) {
        dest.copy_from_slice(source);
        return;
    }
    let offset = 256 + offsets[class as usize - 1] as usize;
    // SAFETY: The validated class selects a complete set of 12 renderer rows.
    let rows = unsafe { &*data.add(offset).cast::<palette::Class>() };
    palette::apply(dest, source, rows, top, bottom);
}

#[derive(Default)]
struct Packet {
    resume: Action,
    cmd: i32, pos: i32, prev: i32, prev_pos: i32,
    entities: i32, bytes: i32,
    bits: i32, num: i32, oldframe: i32, force: i32, removed: i32,
    oldmodel: Model, state: Option<usize>, values: Values,
    sc1: i32, sc2: i32, sc3: i32, bit: usize,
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
    styles: *mut [crate::brush_types::Style; H2_MAX_LIGHTSTYLES],
    stats: *mut ClientStats, viewangles: *mut Vec3, velocity: *mut [Vec3; 2],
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

use crate::fs_api::{fs_gamedir_nopath, FS_QuakeMode};
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
use crate::libc_ffi::q_strlcpy;
use crate::libc_ffi::{current_loading_size, loading_stage, total_loading_size};
use crate::libc_ffi::{host_string_count, intro_playing, net_message, realtime, sv_kingofhill};
pub(crate) use crate::libc_ffi::Host_TryPacketPrint;
use crate::libc_ffi::{CL_PrecacheTEntSounds, D_ShowLoadingSize, Sys_DoubleTime};
use crate::libc_ffi::{CL_DemoKeys_Clear, Cmd_TryInvoke, COM_FileBase, Host_LoadStrings, Host_TryLoadingStatus, Host_TryLoadModel, Host_TryPacketDebug, Host_TryPrecacheSound, SCR_BeginLoadingPlaque, SCR_LoadingTick};

// As in cl_inlude, project addresses and layout constants without giving
// Fields a Sync implementation. These are not snapshots: only the engine
// thread may dereference them, and callbacks can replace the live values.
#[cfg(feature = "engine_storage")]
// SAFETY: Only project raw addresses into statically allocated, layout-checked
// client pools. No borrow or access to their mutable contents is made here.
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
pub(crate) static mut cl_protocol: i32 = 0;
#[no_mangle]
static mut LastServerMessageSize: i32 = 0;
#[no_mangle]
static mut player_models: [Model; 5] = [ptr::null_mut(); 5];

// An explicit precache index wins even if that model failed to load.
// Only players with absent or out-of-range indices use the class model.
#[cfg(feature = "cl_entities_hw")]
unsafe fn render_model(index: i32, player: Option<&Presentation>) -> Model {
    if (1..MODELS).contains(&index) {
        // SAFETY: the checked index selects a live precache slot.
        return unsafe { *F.models.add(index as usize) };
    }
    match player {
        // SAFETY: the clamped class is one-based and the model table is live.
        Some(p) => unsafe { player_models[(player_class(p.class) - 1) as usize] },
        None => ptr::null_mut(),
    }
}

use crate::packet_error::{allocate_table, numeric_report, Disposition, Host_PacketError};

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    #[link_name = "H2_ParseFields"] static F: Fields;
    fn Host_TryPlayerSkin(slot: i32) -> i32;
    #[cfg(feature = "cl_hw_serverdata")]
    fn Host_TryHWStrings(loaded: *mut i32) -> i32;
    #[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities_hw"))]
    fn Host_TryRemoveEfrags(entity: *mut u8) -> i32;
    fn Host_TryAddEfrags(entity: *mut u8) -> i32;
    fn Host_TryPlaque(index: i32) -> i32;
    fn Host_TryText(callback: unsafe extern "C" fn(*const c_char), s: *const c_char) -> i32;
    fn SCR_CenterPrint(text: *const c_char);
    static mut v_punchangles: [Vec3; 2];
    static H2_ParseRenderer: Renderer;
    #[cfg(feature = "engine_storage")]
    static mut bgmtype: crate::cvar::CvarC;
    #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_PlayMapMusic")]
    fn BGM_PlayMapMusic(name: *const c_char, track: u8, looping: i32);
    fn CL_Muzzle_TakeRemoved(num: i32) -> i32;
}
use crate::c_rand as rand;

use crate::shared_consts::{MAX_CL_STATS, NET_MAXMESSAGE};
pub(crate) use crate::shared_consts::HW_MAX_EDICTS as HW_MAX_ENTITIES;

// MSG scalar readers already bound each field and preserve sticky badread.
// This zero-sized capability grants only synchronous reads, never a borrow
// into the replaceable network payload or the shared string scratch space.
mod reader {
    use super::*;

    pub(super) struct Wire(core::marker::PhantomData<*mut ()>);

    impl Wire {
        /// # Safety
        /// Until the last use, serialize access to the selected MSG reader,
        /// cursor and string scratch on the client thread. Keep the selected
        /// descriptor live with its occupied bytes initialized and disjoint
        /// from the scratch and any records being filled.
        pub(super) unsafe fn current() -> Self { Self(core::marker::PhantomData) }

        // SAFETY: current() establishes the MSG_ReadChar contract for each
        // scalar. These calls advance only the cursor and sticky failure bit.
        pub(super) fn byte(&self) -> i32 { unsafe { byte() } }
        pub(super) fn signed(&self) -> i32 { unsafe { signed() } }
        pub(super) fn short(&self) -> i32 { unsafe { short() } }
        pub(super) fn long(&self) -> i32 { unsafe { long() } }
        pub(super) fn float(&self) -> f32 { unsafe { float() } }
        pub(super) fn coord(&self) -> f32 { unsafe { coord() } }
        pub(super) fn coords(&self) -> Vec3 { [self.coord(), self.coord(), self.coord()] }
        pub(super) fn angle_byte(&self) -> f32 { unsafe { MSG_ReadAngle() } }
        pub(super) fn angle(&self, js19: bool) -> f32 {
            if !js19 { return self.angle_byte(); }
            let value = self.float();
            if !value.is_finite() {
                // SAFETY: The read and this sticky failure share the same cursor.
                unsafe { msg_badread = 1; }
                0.0
            } else if value.abs() > 360.0 * 32767.0 {
                value % 360.0
            } else { value }
        }
        pub(super) fn string(&self) -> *const c_char {
            // SAFETY: The reader owns the disjoint MSG string scratch; the
            // pointer is only for consumption before the next string read.
            unsafe { string() }
        }
        pub(super) fn failed(&self) -> bool {
            // SAFETY: Only this thread advances the active reader.
            unsafe { msg_badread != 0 }
        }
    }
}

#[forbid(unsafe_code)]
mod bounds {
    use super::{Frame, State, Page, SizeBufC, NET_MAXMESSAGE, STATES, EDICTS};

    pub(super) fn occupied(msg: &SizeBufC) -> Option<usize> {
        let len = usize::try_from(msg.cursize).ok()?;
        (len <= NET_MAXMESSAGE && msg.cursize <= msg.maxsize && (len == 0 || !msg.data.is_null()))
            .then_some(len)
    }

    // Old demos place a variable number of NULs between title and path.
    // Never walk into maxclients/protocol bytes if the title is absent.
    pub(super) fn legacy_level(bytes: &[u8]) -> Option<(usize, &[u8])> {
        let path = bytes.windows(6).position(|s| s.starts_with(b"maps/"))?;
        let Some(mut end) = path.checked_sub(2) else { return Some((path, b"keep_demo")); };
        while end > 0 && bytes[end] == 0 { end -= 1; }
        let mut start = end;
        while start > 0 && (32..127).contains(&bytes[start - 1]) { start -= 1; }
        let name = &bytes[start..=end];
        Some((path, if name.len() < 40 { name } else { b"keep_demo" }))
    }

    pub(super) fn active(frame: &Frame) -> Option<&[State]> {
        frame.states.get(..frame.count as usize)
    }

    pub(super) fn prior_and_slot(frames: &mut [Frame; 3], n: i16, build: bool, clear: bool,
                               baseline: super::Values) -> Option<(State, Option<usize>)> {
        let [reference, new, _] = frames;
        let prior = reference.states.get_mut(..reference.count as usize)?.iter_mut().find(|s| s.index == n);
        let state = if clear {
            let cleared = State { index: n, ..State::default() };
            if let Some(old) = prior { *old = cleared; }
            cleared
        } else if let Some(old) = prior { *old }
        else { State { index: n, values: baseline, flags: 0 } };
        let mut slot = None;
        if build {
            let index = new.count as usize;
            if let Some(dest) = new.states.get_mut(index) {
                *dest = state;
                new.count += 1;
                slot = Some(index);
            }
        }
        Some((state, slot))
    }

    // Sorted deltas replace held states; removals beat both. Bound the
    // union independently of the larger edict number space.
    pub(super) fn merge(frames: &mut [Frame; 3], removed: &[i16], entities: i32) -> Option<()> {
        let [base, new, merged] = frames;
        let (old, delta) = (active(base)?, active(new)?);
        let (mut a, mut b, mut r, mut out) = (0, 0, 0, 0);
        for n in 0..entities.min(EDICTS) as i16 {
            if out == STATES { break; }
            let held = old.get(a).filter(|s| s.index == n);
            let updated = delta.get(b).filter(|s| s.index == n);
            if removed.get(r) == Some(&n) { r += 1; }
            else if let Some(state) = updated.or(held) {
                merged.states[out] = *state;
                out += 1;
            }
            a += held.is_some() as usize;
            b += updated.is_some() as usize;
        }
        base.states[..out].copy_from_slice(&merged.states[..out]);
        base.count = out as i32;
        Some(())
    }

    // Follow links only inside this pool. Never dereference a stored C
    // pointer: re-resolve it to a slot, even after a demo restore.
    pub(super) fn next_page(pool: *mut Page, pages: &mut [Page; 8], index: usize, more: bool,
                            serial: &mut i32) -> Option<usize> {
        if more && pages[index].next.is_null() {
            if let Some(next) = (index + 1..pages.len()).find(|&i| pages[i].id == 0) {
                pages[index].next = pool.wrapping_add(next);
            }
        }
        if pages[index].id == 0 {
            *serial = serial.wrapping_add(1);
            pages[index].id = *serial;
        }
        let link = pages[index].next;
        if !more || link.is_null() { return None; }
        pages.iter().position(|p| core::ptr::eq(p, link))
    }
}

/// # Safety
/// The client thread must own the network descriptor. Its data allocation
/// covers maxsize bytes, initialized through cursize on a valid descriptor.
/// End the returned borrow before any callback or message mutation.
unsafe fn packet_bytes(msg: &SizeBufC) -> Option<&[u8]> {
    let len = bounds::occupied(msg)?;
    if len == 0 { return Some(&[]); }
    // SAFETY: The occupied prefix is non-null, initialized and within capacity.
    Some(unsafe { core::slice::from_raw_parts(msg.data, len) })
}

/// # Safety
/// The active network descriptor must satisfy packet_bytes on this thread.
unsafe fn packet_byte(index: i32) -> Option<u8> {
    let index = usize::try_from(index).ok()?;
    // SAFETY: Copy the selected byte; no borrow survives a console refresh.
    unsafe { packet_bytes(&*(&raw const net_message)) }?.get(index).copied()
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

/// # Safety
/// Run on the client thread with initialized demo controls.
unsafe fn forced_track() -> bool {
    // SAFETY: The demo controls are live engine-thread scalars.
    let (playback, recording, forced) = unsafe { (*F.playback, *F.recording, *F.forced) };
    (playback != 0 || recording != 0) && forced != -1
}

/// # Safety
/// Run on the client thread with demo controls and a registered bgmtype cvar.
unsafe fn numbered_music() -> bool {
    // SAFETY: Read the live demo override before considering the cvar.
    if unsafe { forced_track() } { return false; }
    // SAFETY: The registered cvar is terminated and stable until host dispatch.
    let kind = unsafe { CStr::from_ptr(*F.music_type) }.to_bytes();
    kind.eq_ignore_ascii_case(b"cd") || kind.eq_ignore_ascii_case(b"mp3")
}

// Signon and the music-type menu must honor the same demo override.
/// # Safety
/// Run on the client thread with demo controls, a terminated MIDI field
/// and a synchronous music backend.
#[no_mangle]
pub unsafe extern "C" fn CL_PlayMapMusic() {
    // SAFETY: Client and demo globals are initialized, with no intervening callback.
    let track = unsafe { if forced_track() { *F.forced } else { *F.track } };
    // SAFETY: The backend consumes the client-owned name during the call.
    unsafe { BGM_PlayMapMusic(F.midi, track as u8, 1); }
}

// Persist across packets, not across unrelated reader invocations. Inventory
// tails depend on the stream format (including pre-release 21), not playback.
static mut EXTENDED: bool = false;
static mut MAP_MUSIC: bool = false;
static mut LAST_TIME: f64 = 0.0;
static mut LAST_NOP: f32 = 0.0;
static mut MODEL_NAMES: [Path; H2_MAX_MODELS] = [[0; MAX_QPATH]; H2_MAX_MODELS];
static mut SOUND_NAMES: [Path; H2_MAX_SOUNDS] = [[0; MAX_QPATH]; H2_MAX_SOUNDS];
static mut CENTER: [c_char; 1024] = [0; 1024];

/// # Safety
/// Read only on the renderer thread while the video layout is installed.
#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn renderer_colormap() -> *mut u8 {
    // SAFETY: The installed renderer supplies the address of its current map.
    unsafe { *H2_ParseRenderer.colors }
}

/// # Safety
/// Read protocol state only on the engine thread.
pub(crate) unsafe fn wire_protocol() -> (i32, bool) {
    // SAFETY: The client thread owns both protocol selectors.
    let (protocol, enabled) = unsafe { (cl_protocol, *F.js) };
    (protocol, is_js19(protocol, enabled))
}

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

fn service_name(cmd: i32) -> &'static CStr {
    SERVICES.get(cmd as usize).copied().unwrap_or(c"<unnamed>")
}

// Both dialects use the same framing. Offer a hint only after a failure;
// never guess from the angle bytes.
/// # Safety
/// Read protocol state only on the engine thread.
unsafe fn protocol_hint() -> &'static [u8] {
    // SAFETY: Protocol and angle format belong to the active connection.
    if unsafe { cl_protocol } != PROTOCOL_RAVEN_112 { b"" }
    else if unsafe { wire_protocol().1 } { b"\njsHexen2 protocol 19 requires float angles. Omit -jsprotocol19 for Raven." }
    else { b"\nRaven protocol 19 requires byte angles. For jsHexen2 float angles, restart with -jsprotocol19." }
}

#[forbid(unsafe_code)]
fn hex_byte(byte: u8) -> [u8; 2] {
    const HEX: &[u8] = b"0123456789abcdef";
    [HEX[(byte >> 4) as usize], HEX[(byte & 15) as usize]]
}

// Console output can refresh the screen during signon. Keep that exit
// inside the checked host callback and preserve each print boundary.
/// # Safety
/// Run on the client thread with live parser fields, a bounded network
/// descriptor and terminated text for the current action. The console consumes
/// each output synchronously and may replace the packet before returning.
unsafe fn diagnostic(p: &Packet) -> Result<(), ()> {
    macro_rules! emit {
        ($text:expr) => {{
            // SAFETY: Each literal lives through the checked print.
            if unsafe { Host_TryPacketPrint($text.as_ptr()) } != 0 { return Err(()); }
        }};
    }
    // Each fragment is a separate checked console operation.
    macro_rules! fragment {
        ($bytes:expr) => {{
            let bytes: &[u8] = $bytes;
            // SAFETY: each fragment includes a trailing NUL and the host
            // consumes it before the next scratch-buffer write.
            if unsafe { Host_TryPacketPrint(bytes.as_ptr().cast()) } != 0 { return Err(()); }
        }};
    }
    // SAFETY: Read the current diagnostic level before dispatch.
    match (p.resume, unsafe { *F.shownet }) {
        (PacketStart, 1) => {
            use crate::packet_error::{trace_text, Fixed};
            let mut text = [0; 128];
            // SAFETY: snapshot the live packet size before checked printing.
            let size = unsafe { net_message.cursize };
            trace_text(&mut text, format_args!("Time: {:.2} Pck: {size} ", Fixed(p.clock)));
            fragment!(&text);
        }
        (PacketStart, 2) => emit!(c"------------------\n"),
        (Show | End, 2) => {
            let label = if matches!(p.resume, End) { c"END OF MESSAGE" }
                else if p.cmd & U_SIGNAL != 0 { c"fast update" }
                else if let Some(name) = SERVICES.get(p.cmd as usize) { *name }
                else { return Ok(()); };
            // SAFETY: the packet thread owns the current read cursor.
            let offset = unsafe { msg_readcount } - 1;
            let mut text = [b' '; 128];
            let start = crate::packet_error::prepend_decimal(&mut text[..11], offset);
            text_report(&mut text[11..], b":", label, b"\n");
            fragment!(&text[start.min(11 - 3)..]);
        }
        (End, 1) => {
            let mut text = [0; 64];
            fragment!(numeric_report(&mut text, &[(b"Ent: ", p.entities), (b" (", p.bytes)], b" bytes)", b""));
        }
        (Print, _) => {
            // Do not pass unbounded server text through the formatting buffer.
            // SAFETY: The print action supplies the current terminated MSG string.
            if unsafe { Host_TryPacketPrint(p.s) } != 0 { return Err(()); }
        }
        (FullStatics, _) => emit!(c"Too many static entities\n"),
        (WrongProtocol, _) => {
            // SAFETY: the rejected protocol is still selected.
            let version = unsafe { cl_protocol };
            let mut text = [0; 128];
            fragment!(numeric_report(&mut text, &[(b"Server returned version ", version),
                (b", not ", PROTOCOL_RAVEN_112), (b", ", PROTOCOL_UQE_113),
                (b", ", PROTOCOL_UH2_114), (b" or ", PROTOCOL_HEXENWAIL_1)], b"\n", b""));
        }
        (BadClients, _) => {
            // SAFETY: the rejected count remains live until the print.
            let count = unsafe { *F.maxclients };
            let mut text = [0; 64];
            fragment!(numeric_report(&mut text, &[(b"Bad maxclients (", count)], b") from server\n", b""));
        }
        (Title, _) => {
            emit!(c"\n");
            let mut text = [0; 128];
            // SAFETY: reacquire the level after the first checked print.
            text_report(&mut text, b"\x02", unsafe { CStr::from_ptr(F.level) }, b"\n");
            fragment!(&text);
        }
        (TooMany, _) => {
            let mut text = [0; 128];
            // SAFETY: the overflow action selects a terminated list label.
            text_report(&mut text, b"Server sent too many ", unsafe { CStr::from_ptr(p.s) }, b"\n");
            fragment!(&text);
        }
        (NoWorld, _) => emit!(c"ERROR: World model name is empty! Cannot load map.\n"),
        (SkipDemo, _) => emit!(c"Warning: Demo has corrupt model list, skipping to next demo\n"),
        (Unknown, _) => {
            let mut text = [0; 128];
            let [hi, lo] = hex_byte(p.cmd as u8);
            let mut offset = *b" (0x00) at offset ";
            offset[4..6].copy_from_slice(&[hi, lo]);
            fragment!(numeric_report(&mut text, &[(b"Illegible server message: ", p.cmd),
                (&offset, p.pos)], b"\n", b""));
            if p.prev >= 0 {
                let mut details = [0; 80];
                let suffix = numeric_report(&mut details, &[(b" (", p.prev),
                    (b") at offset ", p.prev_pos), (b", ", p.pos - p.prev_pos)], b" bytes\n", b"");
                text_report(&mut text, b"  previous message: ", service_name(p.prev), suffix);
                fragment!(&text);
            } else if p.prev == -2 {
                fragment!(numeric_report(&mut text,
                    &[(b"  previous message: entity fast update at offset ", p.prev_pos)], b"\n", b""));
            }
            // A slipped cursor often lands in a string. Keep the ASCII column
            // beside the marked byte, even at the first or last packet row.
            let start = ((p.pos - 32) & !15).max(0);
            // SAFETY: Copy only the current size; every byte lookup below
            // checks the live descriptor again after console dispatch.
            let size = unsafe { net_message.cursize };
            let end = (p.pos + 32).min(size);
            fragment!(numeric_report(&mut text, &[(b"  packet is ", size),
                (b" bytes; showing ", start), (b"..", end - 1)], b"\n", b""));
            for pos in (start..end).step_by(16) {
                let mut column = *b"             \0";
                let digits = crate::packet_error::prepend_decimal(&mut column[..12], pos);
                fragment!(&column[digits.min(7) - 2..]);
                for i in pos..pos + 16 {
                    if i >= end { emit!(c"   "); }
                    else {
                        // SAFETY: One bounded byte, not a slice across emit!.
                        let Some(ch) = (unsafe { packet_byte(i) }) else { return Ok(()); };
                        let [hi, lo] = hex_byte(ch);
                        fragment!(&[if i == p.pos { b'>' } else { b' ' }, hi, lo, 0]);
                    }
                }
                emit!(c"  ");
                for i in pos..(pos + 16).min(end) {
                    // SAFETY: Reacquire the live packet for the ASCII column.
                    let Some(ch) = (unsafe { packet_byte(i) }) else { return Ok(()); };
                    fragment!(&[if (32..127).contains(&ch) { ch } else { b'.' }, 0]);
                }
                emit!(c"\n");
            }
        }
        _ => {}
    }
    Ok(())
}


/// # Safety
/// Own the selected MSG reader and sticky bad-read flag on the client thread.
pub(crate) unsafe fn wire_angle(js19: bool) -> f32 {
    // SAFETY: The caller supplies the selected MSG reader for this field.
    let wire = unsafe { reader::Wire::current() };
    wire.angle(js19)
}

// Only HW remaps effect IDs and suppresses the renderer on a short read.
// H2 reports badread on the next packet step, after the renderer call.
pub(crate) type ParticleMap = [u8; 29]; // HW_PARTICLE_TYPES, in wire order

/// # Safety
/// Own MSG and the live effect pool. Only HW rejects an already sticky error.
unsafe fn read_effect_end(hw: bool) -> bool {
    // SAFETY: both reads use the current client packet.
    let (index, bad) = unsafe { (crate::msg_io::MSG_ReadByte(), crate::msg_io::msg_badread) };
    if index < 0 || (hw && bad != 0) { return false; }
    #[cfg(all(feature = "engine_storage", feature = "cl_entities"))]
    // SAFETY: the complete wire byte selects one of the 256 live effects.
    unsafe { crate::cl_effect::end_effect(index, hw); }
    true
}

/// # Safety
/// Own the H2 packet and live effect pool on the client thread.
#[cfg(all(feature = "engine_storage", feature = "cl_entities"))]
#[no_mangle]
pub unsafe extern "C" fn CL_EndEffect() {
    // SAFETY: H2 releases the slot without raven particles.
    unsafe { read_effect_end(false); }
}

/// # Safety
/// Own the HW packet, live effect pool and raven particle renderer.
#[cfg(feature = "cl_entities_hw")]
#[no_mangle]
pub unsafe extern "C" fn CL_EndHWEffect() -> i32 {
    // SAFETY: the client owns the packet and effects through release.
    unsafe { read_effect_end(true) as i32 }
}

/// # Safety
/// Own the HW packet and initialized effect children on the client thread.
#[cfg(feature = "cl_entities_hw")]
#[no_mangle]
pub unsafe extern "C" fn CL_TurnHWEffect() -> i32 {
    use crate::msg_io::{MSG_ReadByte as byte, MSG_ReadCoord as coord};
    // SAFETY: consume every field before publishing a move, even on a short read.
    let (_idx, _origin, _velocity) = unsafe {
        let idx = byte();
        crate::msg_io::MSG_ReadFloat(); // obsolete interpolation timestamp
        let origin = [coord(), coord(), coord()];
        let velocity = [coord(), coord(), coord()];
        if crate::msg_io::msg_badread != 0 { return 0; }
        (idx, origin, velocity)
    };
    #[cfg(all(feature = "engine_storage", feature = "cl_entities"))]
    // SAFETY: only a complete record can move the selected child.
    unsafe { crate::cl_effect::turn_effect(_idx, _origin, _velocity); }
    1
}

// Unknown records report the opcode without touching MSG. Return -1 to stop
// the packet, or propagate the checked diagnostic's failure instead.
/// # Safety
/// On the client thread, own the selected MSG reader and string scratch
/// at the service payload. Keep all 29 particle mappings immutable through
/// dispatch. Supply the service's live view, UI and string tables, scoreboard
/// with terminated names if allocated, precaches and renderer static pool.
/// Checked host calls must consume text and vectors synchronously, preserve
/// the installed pools and return errors rather than jump across Rust.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_TryPresentation"]
pub(crate) unsafe extern "C" fn hw_presentation(command: i32, map: &ParticleMap) -> i32 {
    // SAFETY: Each supported opcode selects its own reader and protected callbacks.
    unsafe {
        let particle = match command {
            svc::DAMAGE => return try_damage(),
            svc::SPAWN_STATIC => return hw_static(),
            svc::PRINT | HW_SVC_INDEXED_PRINT | HW_SVC_NAME_PRINT => return hw_print(command),
            // HW finale is a centerprint without a print level, not H2's finale.
            svc::CENTER_PRINT | svc::FINALE => return display(svc::CENTER_PRINT, true),
            HW_SVC_PLAQUE => return display(svc::PLAQUE, true),
            svc::SOUND | svc::STOP_SOUND | svc::SPAWN_STATIC_SOUND | HW_SVC_PLAYER_SOUND => return hw_sound(command),
            HW_SVC_SOUND_UPDATE_POS => return hw_sound(svc::UPDATE_SOUND),
            svc::PARTICLE => svc::PARTICLE,
            HW_SVC_PARTICLE_EXPLOSION => svc::EXPLOSION,
            HW_SVC_PARTICLE2 => svc::PARTICLE2,
            HW_SVC_PARTICLE3 => svc::PARTICLE3,
            HW_SVC_PARTICLE4 => svc::PARTICLE4,
            HW_SVC_RAINEFFECT => svc::RAIN_EFFECT,
            _ => return unknown_hw_service(command),
        };
        particles(particle, Some(map))
    }
}

/// # Safety
/// Run on the client thread with the selected MSG reader. Supply only
/// particle opcodes and a live effect map for HW.
unsafe fn particles(command: i32, hw: Option<&ParticleMap>) -> i32 {
    extern "C" {
        fn Host_TryParticle(org: *mut f32, dir: *mut f32, color: i32, count: i32) -> i32;
        fn Host_TryParticle2(org: *mut f32, min: *mut f32, max: *mut f32, color: i32, effect: i32, count: i32) -> i32;
        fn Host_TryParticle3(org: *mut f32, bounds: *mut f32, color: i32, effect: i32, count: i32) -> i32;
        fn Host_TryParticle4(org: *mut f32, radius: f32, color: i32, effect: i32, count: i32) -> i32;
        fn Host_TryExplosion(org: *mut f32, color: i32, radius: i32, count: i32) -> i32;
        fn Host_TryRain(org: *mut f32, size: *mut f32, x: i32, y: i32, z: i32, color: i32, count: i32) -> i32;
    }
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    macro_rules! render {
        ($call:expr) => {
            if hw.is_some() && wire.failed() { 0 } else {
                // SAFETY: Each dispatch receives scalars and pointers into
                // live local vectors; no callback may retain them.
                unsafe { $call }
            }
        };
    }
    let mut origin = wire.coords();
    let org = origin.as_mut_ptr();
    match command {
        svc::PARTICLE => {
            let mut dir: Vec3 = core::array::from_fn(|_| wire.signed() as f32 / 16.0);
            let count = match wire.byte() { 255 => 1024, n => n };
            let color = wire.byte();
            render!(Host_TryParticle(org, dir.as_mut_ptr(), color, count))
        }
        svc::PARTICLE2 => {
            let mut min = [wire.float(), wire.float(), wire.float()];
            let mut max = [wire.float(), wire.float(), wire.float()];
            let (color, count, effect) = particle_tail(&wire, hw);
            render!(Host_TryParticle2(org, min.as_mut_ptr(), max.as_mut_ptr(), color, effect, count))
        }
        svc::PARTICLE3 => {
            let mut bounds: Vec3 = core::array::from_fn(|_| wire.byte() as f32);
            let (color, count, effect) = particle_tail(&wire, hw);
            render!(Host_TryParticle3(org, bounds.as_mut_ptr(), color, effect, count))
        }
        svc::PARTICLE4 => {
            let radius = wire.byte() as f32;
            let (color, count, effect) = particle_tail(&wire, hw);
            render!(Host_TryParticle4(org, radius, color, effect, count))
        }
        svc::EXPLOSION => {
            let (color, radius, count) = (wire.short(), wire.short(), wire.short());
            render!(Host_TryExplosion(org, color, radius, count))
        }
        svc::RAIN_EFFECT => {
            let mut size = wire.coords();
            // SAFETY: Only H2 uses the client-thread protocol selector.
            let js19 = hw.is_none() && unsafe { wire_protocol().1 };
            let x = wire.angle(js19) as i32;
            let y = wire.angle(js19) as i32;
            let (color, count) = (wire.short(), wire.short());
            // Neither protocol sends Z; zero selects the renderer's random fall speed.
            render!(Host_TryRain(org, size.as_mut_ptr(), x, y, 0, color, count))
        }
        _ => unreachable!(),
    }
}

use crate::sound_bits::{
    h2_index_base, unpack_channel, OptionBits, CHANNEL_MASK, DEFAULT_ATTENUATION, DEFAULT_VOLUME,
    H2, HW, HW_START_KEY, SND_LARGEENTITY,
};

fn sound_options(wire: &reader::Wire, field: i32, bits: &OptionBits) -> (i32, f32) {
    let volume = if field & bits.volume != 0 { wire.byte() } else { DEFAULT_VOLUME };
    let attenuation = if field & bits.attenuation != 0 {
        wire.byte() as f32 / bits.units
    } else {
        DEFAULT_ATTENUATION
    };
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
    /// # Safety
    /// Own the selected MSG reader and live client protocol on this thread.
    unsafe fn read(&mut self, cmd: i32, hw: bool) -> Action {
        // SAFETY: The caller owns the selected MSG reader on this thread.
        let wire = unsafe { reader::Wire::current() };
        if cmd == svc::SPAWN_STATIC_SOUND {
            self.origin = wire.coords();
            // SAFETY: Only H2 consults the live protocol for this width.
            self.index = if hw || unsafe { cl_protocol } == PROTOCOL_RAVEN_111 { wire.byte() } else { wire.short() };
            // Ambient volume and attenuation arrive in mixer units (255 and 64).
            self.volume = wire.byte() as f32;
            self.attenuation = wire.byte() as f32;
            return if (0..SOUNDS).contains(&self.index) { StaticSound } else { BadStaticSound };
        }

        let starting = cmd == svc::SOUND;
        let mut index_base = 0;
        if hw {
            // Only HW starts embed flags. Stops and moves use the signed short.
            let mut word = wire.short();
            if starting {
                let (volume, attenuation) = sound_options(&wire, word, &HW);
                self.volume = volume as f32 / 255.0;
                self.attenuation = attenuation;
                word &= HW_START_KEY;
            }
            (self.entity, self.channel) = unpack_channel(word);
        } else {
            let mask = if starting { wire.byte() } else { 0 };
            if starting {
                let (volume, attenuation) = sound_options(&wire, mask, &H2);
                self.volume = (volume as f64 / 255.0) as f32;
                self.attenuation = attenuation;
                index_base = h2_index_base(mask);
            }
            // H2 packed channels use all 16 bits (edict numbers 4096..8191).
            let key = wire.short() as u16 as i32;
            if mask & SND_LARGEENTITY != 0 || matches!(cmd, svc::STOP_LARGE | svc::UPDATE_LARGE) {
                self.entity = key;
                self.channel = wire.byte();
            } else {
                (self.entity, self.channel) = unpack_channel(key);
            }
        }
        if matches!(cmd, svc::STOP_SOUND | svc::STOP_LARGE) {
            self.channel &= CHANNEL_MASK;
            return StopSound;
        }
        if starting {
            self.index = wire.byte() + index_base;
            if !hw && self.entity >= EDICTS { return BadSoundEntity; }
            self.origin = wire.coords();
            if !hw && !(0..SOUNDS).contains(&self.index) { return BadSoundIndex; }
            Sound
        } else {
            if !hw && self.entity >= EDICTS { return BadUpdateEntity; }
            self.origin = wire.coords();
            UpdateSound
        }
    }

    /// # Safety
    /// Dispatch a decoded sound action on the client thread with a live sample
    /// table. The mixer must consume origin synchronously and not retain it.
    unsafe fn play(&mut self, action: Action, hw: bool) -> i32 {
        use crate::libc_ffi::Host_TrySound;
        extern "C" {
            fn Host_TryStaticSound(sound: *mut u8, org: *mut f32, volume: f32, attenuation: f32) -> i32;
            fn Host_TryStopSound(ent: i32, channel: i32) -> i32;
            fn Host_TryUpdateSound(ent: i32, channel: i32, org: *mut f32) -> i32;
        }
        // HW stops historically dispatch even after a short key. H2 checks
        // badread in the next packet step and accepts null precache slots.
        // SAFETY: Stop consumes only scalars and is checked before further reads.
        if action == StopSound { return unsafe { Host_TryStopSound(self.entity, self.channel) }; }
        // SAFETY: HW consults the sticky error on its active reader.
        if hw && unsafe { msg_badread } != 0 { return 0; }
        let org = self.origin.as_mut_ptr();
        // SAFETY: The local origin spans three floats through synchronous dispatch.
        if action == UpdateSound { return unsafe { Host_TryUpdateSound(self.entity, self.channel, org) }; }
        if !(0..SOUNDS).contains(&self.index) || (hw && self.index == 0) { return 0; }
        // SAFETY: The checked index names a slot in the live precache.
        let sample = unsafe { *F.samples.add(self.index as usize) };
        if hw && sample.is_null() { return 0; }
        if action == StaticSound {
            // SAFETY: The origin and renderer-owned sample live through the mixer call.
            unsafe { Host_TryStaticSound(sample, org, self.volume, self.attenuation) }
        } else {
            // SAFETY: Same lifetime as the static sound, with a decoded channel key.
            unsafe { Host_TrySound(self.entity, self.channel, sample, org, self.volume, self.attenuation) }
        }
    }
}

/// # Safety
/// Run on the client thread with MSG, sample table, player bound and
/// synchronous mixer callbacks installed.
#[cfg(feature = "cl_entities_hw")]
unsafe fn hw_sound(cmd: i32) -> i32 {
    if cmd == HW_SVC_PLAYER_SOUND {
        // An unseen player can still be heard. Unlike svc_sound, the slot
        // precedes the origin and a signed sample short ends the record.
        // SAFETY: The caller owns the selected MSG reader on this thread.
        let wire = unsafe { reader::Wire::current() };
        let slot = wire.byte();
        let mut sound = SoundMessage {
            entity: slot + 1,
            channel: 2,
            origin: wire.coords(),
            index: wire.short(),
            volume: 1.0,
            attenuation: 1.0,
        };
        // SAFETY: The live player bound is owned by this thread.
        if !(0..unsafe { *F.maxclients }).contains(&slot) { return 0; }
        // SAFETY: The local message is complete; play validates its sample.
        return unsafe { sound.play(Sound, true) };
    }
    let mut sound = SoundMessage::default();
    // SAFETY: Decode from the selected HW message.
    let action = unsafe { sound.read(cmd, true) };
    // SAFETY: Dispatch using the just-decoded action and a stack-owned origin.
    unsafe { sound.play(action, true) }
}

// Both plaques and indexed prints use one-based strings.txt IDs.
fn string_index(wire: &reader::Wire, count: i32) -> i32 {
    let id = wire.short();
    if id > 0 && id <= count { id - 1 } else { -1 }
}

/// # Safety
/// Own the selected reader and live UI fields. Text and plaque callbacks
/// must consume their arguments synchronously on the client thread.
unsafe fn display(service: i32, hw: bool) -> i32 {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    if service == svc::PLAQUE {
        // Unlike indexed console text, an invalid ID clears the old plaque.
        // SAFETY: The installed string count bounds the synchronous plaque lookup.
        let id = string_index(&wire, unsafe { host_string_count });
        return unsafe { Host_TryPlaque(id) };
    }
    let mut text = wire.string();
    if !hw {
        // SAFETY: Only the client thread updates the demo and HUD fields.
        if unsafe { *F.seeking } != 0 { return 0; }
        if unsafe { (*F.stats)[STAT_QUAKEHUD] } != 0 {
            // SAFETY: The client owns this disjoint conversion buffer until dispatch.
            let buf = unsafe { &mut *(&raw mut CENTER) };
            // SAFETY: The fresh MSG string is terminated and disjoint from CENTER.
            unsafe { q_strlcpy(buf.as_mut_ptr(), text, buf.len()); }
            for ch in buf.iter_mut().take_while(|ch| **ch != 0) {
                if *ch == 10 { *ch = b'@' as c_char; }
            }
            text = buf.as_ptr();
        }
    }
    // SAFETY: The terminated scratch pointer remains live for the synchronous call.
    unsafe { Host_TryText(SCR_CenterPrint, text) }
}

/// # Safety
/// Own the selected HW message and live scoreboard/string table. Dispatch
/// only supported print opcodes, with synchronous host text consumption.
#[cfg(feature = "cl_entities_hw")]
unsafe fn hw_print(service: i32) -> i32 {
    use crate::hw_print_levels::PRINT_CHAT;

    extern "C" {
        fn Host_TryHWPrint(chat: i32, text: *const c_char, index: i32) -> i32;
    }
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    let chat = wire.byte() == PRINT_CHAT;
    let (text, index) = match service {
        svc::PRINT => (wire.string() as *const c_char, -1),
        HW_SVC_INDEXED_PRINT => {
            // SAFETY: The active host string count belongs to the client thread.
            let id = string_index(&wire, unsafe { host_string_count });
            if id < 0 { return 0; }
            (ptr::null(), id)
        }
        HW_SVC_NAME_PRINT => {
            // SAFETY: Resolve the live scoreboard before projecting a terminated name.
            let Some(score) = (unsafe { score_slot(wire.byte()) }) else { return 0; };
            (unsafe { (&raw const (*score).name).cast() }, -1)
        }
        _ => unreachable!(),
    };
    if wire.failed() { return 0; }
    // SAFETY: The chosen text or string ID remains valid through synchronous printing.
    unsafe { Host_TryHWPrint(chat as i32, text, index) }
}

// The full byte range names valid styles. H2 treats a missing index as
// fatal before reading the map; HW still attempts the string read.
/// # Safety
/// Own the selected MSG reader and the disjoint H2_MAX_LIGHTSTYLES client table.
pub(crate) unsafe fn read_lightstyle(hw: bool) -> bool {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    let index = wire.byte();
    if index < 0 && !hw { return false; }
    let map = wire.string();
    // SAFETY: The exclusive style table is indexed with a checked byte.
    let Some(style) = (unsafe { &mut *F.styles }).get_mut(index as usize) else { return false; };
    // SAFETY: MSG terminated the map and no string read has intervened.
    unsafe { crate::brush_types::CL_SetLightstyle(style, map); }
    true
}

fn particle_tail(wire: &reader::Wire, hw: Option<&ParticleMap>) -> (i32, i32, i32) {
    let (color, count, effect) = (wire.short(), wire.byte(), wire.byte());
    // Unknown HW IDs fall back to pt_static, not unrelated H2 physics.
    (color, count, hw.map_or(effect, |map| i32::from(*map.get(effect as usize).unwrap_or(&map[0]))))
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
fn read_stat(wire: &reader::Wire, stats: &mut ClientStats, index: i32, compact: bool) -> Option<i32> {
    let value = if compact { wire.byte() } else { wire.long() };
    stats.get_mut(index as usize).map(|slot| core::mem::replace(slot, value))
}

// HW keeps the server camera and additive draw flags separate from the
// rendered view. Both protocols write the live angles and weapon tint.
/// # Safety
/// Own the selected MSG reader and live view state. Supply a supported view
/// command with the corresponding entity or flags output writable.
unsafe fn read_view(cmd: i32, entity: *mut i32, flags: *mut i32, hw: bool) -> Action {
    use svc::*;
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    match cmd {
        SET_VIEW => {
            let n = wire.short();
            // SAFETY: SET_VIEW supplies a writable client entity field.
            if hw || (0..EDICTS).contains(&n) { unsafe { *entity = n; } }
        }
        SET_ANGLE | INTERPOLATE => {
            // SAFETY: The angles are disjoint from protocol state and the MSG reader.
            let (angles, js19) = unsafe { (&mut *F.viewangles, !hw && wire_protocol().1) };
            set_angles(&wire, angles, cmd == INTERPOLATE, js19);
            return Latch;
        }
        // SAFETY: Each opcode selects its own live writable view field.
        SET_VIEW_TINT => unsafe { *F.tint = wire.byte() as u8 },
        SET_VIEW_FLAGS => unsafe { *flags |= wire.byte() },
        CLEAR_VIEW_FLAGS => unsafe { *flags &= !wire.byte() },
        _ => unreachable!(),
    }
    Done
}

extern "C" { fn CL_LatchFixAngle(); }

/// # Safety
/// The client thread has finished writing the angles, including any partial
/// record. No view borrow may span the checked callback.
pub(crate) unsafe fn latch_fixangle() -> i32 {
    // SAFETY: synchronous no-argument callback under host recovery.
    unsafe { Cmd_TryInvoke(CL_LatchFixAngle) }
}

/// # Safety
/// Uphold read_view for an HW view service, with disjoint punch history,
/// client clock and view fields. Return whether to latch before the next read.
#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn hw_view(service: i32, entity: &mut i32, flags: &mut i32) -> bool {
    let cmd = match service {
        svc::SET_VIEW | svc::SET_ANGLE => service,
        HW_SVC_SMALLKICK | HW_SVC_BIGKICK => {
            // HW small/big kicks carry no payload and are not fixangles.
            // SAFETY: the client owns disjoint fields and history; no callbacks run here.
            let (history, punch, changed, now) = unsafe {
                (&mut *(&raw mut v_punchangles), &mut *F.punch, &mut *F.punchtime, *F.time)
            };
            crate::cl_clock::set_pitch(history, punch, changed, now, if service == HW_SVC_SMALLKICK { -2.0 } else { -4.0 });
            return false;
        }
        HW_SVC_SET_VIEW_TINT => svc::SET_VIEW_TINT,
        HW_SVC_SET_VIEW_FLAGS => svc::SET_VIEW_FLAGS,
        HW_SVC_CLEAR_VIEW_FLAGS => svc::CLEAR_VIEW_FLAGS,
        _ => unreachable!(),
    };
    // SAFETY: Forward the validated opcode and its corresponding output.
    unsafe { read_view(cmd, entity, flags, true) == Latch }
}

fn set_angles(wire: &reader::Wire, dest: &mut Vec3, interpolate: bool, js19: bool) {
    for current in dest {
        let new = wire.angle(js19);
        *current = if interpolate {
            let delta = half_turn(normalized(new) - normalized(*current));
            normalized(*current + delta / 8.0)
        } else { new };
    }
}

use crate::shared_consts::STAT_WEAPON;
const STAT_ARMOR: usize = 4;
const STAT_WEAPONFRAME: usize = 5;

/// # Safety
/// Own the selected MSG reader and disjoint client view, motion, punch and stat fields.
unsafe fn client_data() {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    let bits = wire.short();
    if bits & SU_VIEWHEIGHT != 0 {
        // SAFETY: Height and crouch are live scalar fields; signed reads cannot reenter.
        unsafe {
            let old = *F.viewheight;
            *F.viewheight = wire.signed() as f32;
            if old == 0.0 && *F.crouch == 0.0 { *F.crouch = *F.viewheight; }
        }
    }
    // SAFETY: Each bit selects one disjoint pitch or roll output.
    unsafe {
        if bits & SU_IDEALPITCH != 0 { *F.pitch = wire.signed() as f32; }
        if bits & SU_IDEALROLL != 0 { *F.roll = wire.signed() as f32; }
    }
    // SAFETY: The velocity history is separate from punch and reader storage.
    let velocity = unsafe { &mut *F.velocity };
    velocity[1] = velocity[0];
    for (i, (punch, speed)) in MOTION_BITS.into_iter().enumerate() {
        // SAFETY: The three-axis loop stays inside the current punch vector.
        if bits & punch != 0 { unsafe { (*F.punch)[i] = wire.signed() as f32; } }
        if bits & speed != 0 { velocity[0][i] = (wire.signed() * VELOCITY_SCALE) as f32; }
    }
    // SAFETY: Separate history and timestamp outputs, with clock and punch by value.
    unsafe {
        crate::cl_clock::record_punch(
            &mut *(&raw mut v_punchangles), &mut *F.punchtime, *F.time, *F.punch,
        );
    }
    // SAFETY: The motion bits update only the corresponding client scalars.
    unsafe {
        *F.ground = (bits & SU_ONGROUND != 0) as i32;
        *F.water = (bits & SU_INWATER != 0) as i32;
    }
    // SAFETY: The fixed stats array is exclusive during these scalar reads.
    let stats = unsafe { &mut *F.stats };
    if bits & SU_WEAPONFRAME != 0 { stats[STAT_WEAPONFRAME] = wire.byte(); }
    if bits & SU_ARMOR != 0 { stats[STAT_ARMOR] = wire.byte(); }
    if bits & SU_WEAPON != 0 { stats[STAT_WEAPON] = wire.short(); }
}

// Entity updates. Model changes can enter the renderer before the frame
// byte; preserve the half-applied state there and on short reads.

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
    // SAFETY: The layout supplies two distinct writable palette fields.
    unsafe {
        field!(e, sourcecolormap, *mut u8) = source;
        field!(e, colormap, *mut u8) = visible;
    }
}

#[cfg(feature = "cl_hw_serverdata")]
unsafe fn publish_palette(ent: *mut u8, player: *mut Presentation, score: *mut Score, slot: i32) -> i32 {
    // SAFETY: Player, score and entity are live and disjoint until translation.
    unsafe {
        project_player(&mut *player, &mut *score, 1);
        let colors = (&raw mut (*score).translations).cast();
        bind_palette(ent, colors, colors);
        if (*player).dirty == 0 || field!(ent, model, Model).is_null() { return 0; }
    }

    // End the presentation borrow before the protected renderer callback.
    // A cancelled translation must still be pending for the next update.
    // SAFETY: submit the checked slot and retain only its stable player pointer.
    let status = unsafe { try_new_translation(slot) };
    if status == 0 { unsafe { (*player).dirty = 0; } }
    status
}

pub(crate) use crate::shared_consts::MAX_STATICS;

#[cfg(feature = "engine_storage")]
#[path = "cl_fixture.rs"]
pub(crate) mod fixture;

/// # Safety
/// n must be in 0..EDICTS in the active client renderer layout.
unsafe fn entity(n: i32) -> *mut u8 {
    // SAFETY: The pool has EDICTS elements with the target renderer stride.
    unsafe { F.entities.add(n as usize * F.stride) }
}

/// # Safety
/// On the client thread, pass the active local player's one-based server
/// view (1..=HW_MAX_CLIENTS) with signon, world and renderer bindings installed.
/// Use a non-null result only while that map and entity slot remain live.
pub(crate) unsafe fn prediction_entity(view: i32) -> *mut u8 {
    // SAFETY: The local player index is bounded and renderer bindings are installed.
    unsafe {
        if (*F.world).is_null() || *F.signon != SIGNONS {
            return core::ptr::null_mut();
        }
        let ent = entity(view);
        if field!(ent, model, Model).is_null() { core::ptr::null_mut() } else { ent }
    }
}

/// # Safety
/// After PlayerMove returns, `ent` must still be the exclusive, non-null
/// renderer entity from `HWCL_PrepareSingle` on this map. The client thread
/// owns the message clock and motion fields. Keep the completed step state
/// read-only and the initialized result exclusive, separate from each other
/// and from those client and entity fields for the call.
#[cfg(feature = "cl_predict_hw")]
#[export_name = "HWCL_CommitSingle"]
unsafe extern "C" fn commit_single(
    ent: *mut u8, result: &mut crate::cl_predict_hw::Prediction, state: &crate::cl_predict_hw::State,
) {
    result.commit(state, None);
    // SAFETY: The target is exclusive and separate from the clock and prediction.
    unsafe {
        field!(ent, msgtime, f64) = (*F.mtime)[0];
        publish_prediction(ent, result);
    }
}

/// # Safety
/// Run on the client thread with the camera installed and exclusive access
/// to the renderer player slots and client motion fields. Keep one initialized
/// prediction readable and disjoint from these outputs throughout publication.
#[cfg(all(feature = "cl_predict_hw", feature = "cl_entities_hw"))]
#[export_name = "HWCL_PublishFrame"]
unsafe extern "C" fn publish_frame(local: i32, result: &crate::cl_predict_hw::Prediction) {
    // Planning checks the raw server view. Only the published camera can
    // receive the resulting pose, and never while tracking another player.
    // SAFETY: the client thread owns the initialized camera binding.
    let view = unsafe { *F.viewentity };
    if result.valid == 0 || local < 0 || crate::cl_entities_hw::view_slot(view) != local {
        return;
    }
    // SAFETY: view_slot maps this local player to one live player entity.
    // Reapply both samples so the renderer cannot interpolate back to the server pose.
    unsafe {
        let ent = entity(view);
        field!(ent, msg_origins, [Vec3; 2])[1] = result.origin;
        publish_prediction(ent, result);
    }
}

#[cfg(feature = "cl_predict_hw")]
unsafe fn publish_prediction(ent: *mut u8, result: &crate::cl_predict_hw::Prediction) {
    // SAFETY: Both pose fields and client motion are distinct writable slots.
    unsafe {
        field!(ent, msg_origins, [Vec3; 2])[0] = result.origin;
        field!(ent, baseline, Base).values.origin = result.origin;
        *F.live_velocity = result.velocity;
        *F.ground = result.onground;
    }
}

// Apply the authoritative camera before prediction. A world camera only
// changes the view entity; it has no player stance, velocity or weapon.
/// # Safety
/// On the client thread, keep the full player table immutable and separate
/// from the writable view, velocity and stats. Pass the zero-based local
/// number from serverdata. For a player camera, `weapon` must be one exclusive,
/// initialized view entity in the installed renderer layout, with the model
/// precache and any selected model live throughout the call.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_ApplyCamera"]
unsafe extern "C" fn apply_camera(
    players: &crate::cl_entities_hw::Players,
    view: i32, local: i32, spectator: i32, crouched: i32, dead: i32,
    weapon: *mut u8, viewflags: i32,
) {
    let camera = crate::cl_entities_hw::HWCL_Camera(view, local, spectator, crouched, dead);
    // SAFETY: Client motion, stats and weapon are disjoint from the packet table.
    unsafe {
        *F.viewentity = camera.entity;
        if let Some(player) = players.get(camera.slot as usize) {
            *F.live_velocity = player.velocity;
            (*F.stats)[STAT_WEAPONFRAME] = player.weaponframe;
            *F.viewheight = camera.height as f32;
            apply_weapon_fields(weapon, player, (*F.stats)[STAT_WEAPON], viewflags);
        }
    }
}

/// # Safety
/// The client thread must own the active view and renderer entity pool.
pub(crate) unsafe fn publish_view_origin(origin: Vec3) {
    // SAFETY: the displayed view can lag the server camera by one frame.
    let view = unsafe { *F.viewentity };
    if !(0..EDICTS).contains(&view) { return; }
    // SAFETY: the checked entity owns this aligned baseline in the live layout.
    let base = unsafe { &mut field!(entity(view), baseline, Base) };
    base.values.origin = origin;
    base.flags |= 1; // BE_ON
}

/// # Safety
/// Run on the client thread with a live entity pool and n in 0..EDICTS.
unsafe fn ensure(n: i32) -> *mut u8 {
    // SAFETY: Read the client-owned high-water mark before filling new slots.
    let count = unsafe { *F.num_entities };
    if count <= n {
        // SAFETY: The installed renderer provides a stable colormap slot.
        let colors = unsafe { *H2_ParseRenderer.colors };
        for slot in count.max(0)..=n {
            // SAFETY: Each slot lies between zero and the checked entity index.
            unsafe { field!(entity(slot), colormap, *mut u8) = colors; }
        }
        // SAFETY: Publish the new high-water mark only after filling the gap.
        unsafe { *F.num_entities = n + 1; }
    }
    // SAFETY: The caller checked n before growing the pool.
    unsafe { entity(n) }
}
// Keep MSG_ReadByte's -1 until the destination is known: HW packet
// baselines store ints, renderer baselines store bytes.
pub(crate) struct Baseline {
    pub model: i32,
    pub fields: [i32; 6],
    pub origin: Vec3, pub angles: Vec3,
}

impl reader::Wire {
    // H2 can reject the model before consuming any of the remaining fields.
    // HW always drains the record, even for an invalid slot or model.
    #[forbid(unsafe_code)]
    fn baseline<E>(&self, js19: bool, check: impl FnOnce(i32) -> Result<(), E>) -> Result<Baseline, E> {
        let model = self.short();
        check(model)?;
        let mut b = Baseline {
            model, fields: core::array::from_fn(|_| self.byte()),
            origin: [0.0; 3], angles: [0.0; 3],
        };
        for i in 0..3 {
            b.origin[i] = self.coord();
            b.angles[i] = self.angle(js19);
        }
        Ok(b)
    }
}

impl Values {
    fn set_baseline_fields(&mut self, model: i32, fields: [i32; 6]) {
        self.model = model as i16;
        [self.frame, self.colormap, self.skin, self.scale, self.drawflags, self.abslight] =
            fields.map(|v| v as u8);
    }

    fn set_baseline(&mut self, b: &Baseline) {
        self.set_baseline_fields(b.model, b.fields);
        self.origin = b.origin;
        self.angles = b.angles;
    }
}

/// # Safety
/// Own the selected HW message for the entire record.
pub(crate) unsafe fn hw_baseline() -> Baseline {
    // SAFETY: The packet thread owns this reader; HW always uses byte angles.
    let wire = unsafe { reader::Wire::current() };
    let Ok(b) = wire.baseline(false, |_| Ok::<_, core::convert::Infallible>(()));
    b
}

/// # Safety
/// Own the active MSG reader and protocol fields, disjoint from the baseline.
unsafe fn baseline(base: &mut Values) -> Result<(), i32> {
    // SAFETY: The client owns the reader and protocol selectors without reentry.
    let (wire, js19) = unsafe { (reader::Wire::current(), wire_protocol().1) };
    let b = wire.baseline(js19, |model| {
        if (0..MODELS).contains(&model) { return Ok(()); }
        // Keep the rejected model, but leave the rest of the old baseline alone.
        base.model = model as i16;
        Err(model)
    })?;
    base.set_baseline(&b);
    Ok(())
}

unsafe fn apply_render_fields(
    e: *mut u8, effects: i32, scale: i32, drawflags: i32, abslight: i32,
) {
    // SAFETY: The selected entity has these disjoint aligned render fields.
    unsafe {
        field!(e, effects, i32) = effects;
        field!(e, scale, i32) = scale;
        field!(e, drawflags, i32) = drawflags;
        field!(e, abslight, i32) = abslight;
    }
}

/// # Safety
/// The non-null model must be live in the installed renderer layout.
#[cfg(any(feature = "cl_entities_hw", feature = "cl_hw_serverdata"))]
pub(crate) unsafe fn model_frame_count(model: Model) -> i32 {
    // SAFETY: the host exports the aligned numframes offset for this build.
    unsafe { *model.add(H2_ParseRenderer.numframes).cast::<i32>() }
}

// A missing model or unknown frame count gives us no bound yet.
#[cfg(feature = "cl_entities_hw")]
unsafe fn model_frame(model: Model, frame: i32) -> i32 {
    if model.is_null() { return frame; }
    // SAFETY: the selected model is live with the installed renderer layout.
    let count = unsafe { model_frame_count(model) };
    if count > 0 && !(0..count).contains(&frame) { 0 } else { frame }
}

#[cfg(feature = "cl_entities_hw")]
unsafe fn apply_weapon_fields(
    view: *mut u8, player: &crate::cl_entities_hw::Entity, model_index: i32, viewflags: i32,
) {
    // SAFETY: The view model is exclusive and the precache is live during projection.
    unsafe {
        let model = render_model(model_index, None);
        set_pose_model(&mut field!(view, model, Model), &mut field!(view, lerpflags, i32), model);
        // Siege may deliver a new weapon before the matching weapon frame.
        // View-only flags survive player updates but never enter the packet state.
        field!(view, frame, i32) = model_frame(model, player.weaponframe);
        apply_render_fields(view, player.effects, player.scale,
                            player.drawflags | viewflags, player.abslight);
    }
}

// The clamped frame is already visible to player translation. Publish the
// remaining fields afterwards, from the full packet rather than its byte baseline.
#[cfg(feature = "cl_entities_hw")]
unsafe fn apply_packet_fields(e: *mut u8, state: &crate::cl_entities_hw::Entity) {
    // SAFETY: The packet and render fields are disjoint.
    unsafe {
        field!(e, skinnum, i32) = state.skin;
        apply_render_fields(e, state.effects, state.scale, state.drawflags, state.abslight);
        field!(e, alpha, u8) = state.alpha as u8;
    }
}

// Packed flyers reuse temporary slots, not persistent packet baselines.
#[cfg(feature = "cl_entities_hw")]
unsafe fn packed_pose(e: *mut u8, model: Model, colors: *mut u8, origin: Vec3) {
    // SAFETY: One whole unused temporary slot is writable; zero is its reset state.
    unsafe {
        ptr::write_bytes(e, 0, F.stride);
        field!(e, model, Model) = model;
        field!(e, colormap, *mut u8) = colors;
        field!(e, origin, Vec3) = origin;
    }
}

#[cfg(feature = "cl_entities_hw")]
use crate::cl_packed_hw::{flyers, Flyer, Missile, Raven};
#[cfg(feature = "cl_entities_hw")]
use crate::entity_update::hw::MAX_PACKED_PROJECTILES as PACKED;

/// # Safety
/// On the client thread, supply two initialized 32-slot pools with counts
/// in 0..=32, raven model indices in 0..=1, two model pointers per pool and
/// three spin floats. The 64 renderer records, initialized visible list and
/// count must be disjoint and exclusive. The synchronous slide/particle hook
/// may update the supplied pose but must not reenter submission, change the
/// inputs or unwind. Models, colors and published entities outlive the frame.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_ProjectFlyers"]
unsafe extern "C" fn project_flyers(
    entities: *mut u8, visible: *mut *mut u8, count: &mut i32, capacity: usize,
    prepare: extern "C" fn(i32, *mut u8),
    ravens: &[Raven; PACKED], raven_count: i32, raven_models: &[Model; 2],
    missiles: &[Missile; PACKED], missile_count: i32, missile_models: &[Model; 2],
    colors: *mut u8, spin: &Vec3, drawflags: i32,
) -> i32 {
    // SAFETY: the caller provides the renderer's complete pointer array.
    let list = unsafe { core::slice::from_raw_parts_mut(visible, capacity) };
    let mut n = 0;
    for (slot, flyer, model) in flyers(
        &missiles[..missile_count as usize], missile_models,
        &ravens[..raven_count as usize], raven_models,
    ) {
        if model.is_null() { continue; }
        // SAFETY: the two bounded pools together fit the output array.
        if crate::cl_visible::append(list, count, || unsafe {
            let e = entities.add(n * F.stride);
            match flyer {
                Flyer::Raven(r) => {
                    packed_pose(e, model, colors, r.origin);
                    field!(e, frame, i32) = r.frame;
                    field!(e, angles, Vec3) = r.angles;
                }
                Flyer::Missile(m) => {
                    packed_pose(e, model, colors, m.origin);
                    let star = m.is_star();
                    field!(e, scale, i32) = if star { 50 } else { 10 };
                    field!(e, drawflags, i32) = drawflags;
                    if star { field!(e, angles, Vec3) = *spin; }
                }
            }
            prepare(slot as i32, e);
            e
        }).is_none() { break; }
        n += 1;
    }
    n as i32
}

// Both clients have consumed the record and accepted the model. H2 keeps
// alpha and effects across reuse; HW has already cleared the whole slot.
/// # Safety
/// Pass an exclusive static entity record from the current renderer layout.
/// Model and world tables must remain live until synchronous linking.
unsafe fn activate_static(e: *mut u8, hw: bool) -> i32 {
    // SAFETY: The baseline is disjoint from all active renderer fields.
    let b = unsafe { &field!(e, baseline, Base).values };
    if !(0..MODELS).contains(&i32::from(b.model)) { return 0; }
    // SAFETY: The baseline now selects an in-range model. These aligned
    // offsets are supplied by the same layout as the static entity pool.
    unsafe {
        field!(e, model, Model) = *F.models.add(b.model as usize);
        let colors = *H2_ParseRenderer.colors;
        if hw { bind_palette(e, colors, colors); }
        else { field!(e, colormap, *mut u8) = colors; }
        field!(e, skinnum, i32) = b.skin as i32;
        field!(e, frame, i32) = b.frame as i32;
        apply_render_fields(e, b.effects as i32, b.scale as i32,
                            b.drawflags as i32, b.abslight as i32);
        field!(e, alpha, u8) = b.alpha;
        field!(e, origin, Vec3) = b.origin;
        field!(e, angles, Vec3) = b.angles;
    }
    // SAFETY: HW also requires a live model and world for efrag linking.
    if hw && unsafe { field!(e, model, Model).is_null() || (*F.world).is_null() } { return 0; }
    // SAFETY: All record borrows ended before this checked renderer callback.
    unsafe { Host_TryAddEfrags(e) }
}

/// # Safety
/// The client thread owns the current renderer's static pool and count.
/// H2 claims before reading the baseline; HW drains the record first.
unsafe fn reserve_static() -> Option<(i32, *mut u8)> {
    // SAFETY: no callback can replace the pool between the check and claim.
    unsafe {
        let slot = *F.num_statics;
        if !(0..MAX_STATICS).contains(&slot) { return None; }
        *F.num_statics = slot + 1;
        Some((slot, F.statics.add(slot as usize * F.stride)))
    }
}

impl Packet {
    /// # Safety
    /// Own the client pools and selected H2 reader, with a live renderer layout.
    unsafe fn spawn(&mut self, numbered: bool) -> Action {
        let e = if numbered {
            // SAFETY: Read the signed entity from the current message.
            self.num = unsafe { short() };
            if !(0..EDICTS).contains(&self.num) { return BadEntity; }
            // SAFETY: The entity number passed the pool bound.
            unsafe { ensure(self.num) }
        } else {
            // SAFETY: the packet thread owns the live static pool.
            let Some((slot, entity)) = (unsafe { reserve_static() }) else {
                // Drain a complete record on overflow, including the model
                // check, without taking an out-of-range entity pointer.
                if self.resume != FullStatics { return FullStatics; }
                // SAFETY: Drain into packet-local scratch, not a full pool.
                if let Err(index) = unsafe { baseline(&mut self.values) } {
                    self.y = index;
                    return BadBaseline;
                }
                // SAFETY: Playback state is still live after the drain.
                return unsafe { self.barrier() };
            };
            self.x = slot;
            entity
        };
        // SAFETY: Both paths selected an exclusive record with the current renderer layout.
        if let Err(index) = unsafe { baseline(&mut field!(e, baseline, Base).values) } {
            self.y = index;
            return BadBaseline;
        }
        if numbered { return Done; }
        Static
    }

    /// # Safety
    /// Read signon and playback only on the client thread.
    unsafe fn barrier(&self) -> Action {
        // SAFETY: These two client scalars are read without host dispatch.
        if unsafe { *F.playback != 0 && *F.signon == SIGNONS } { DemoBarrier } else { Done }
    }

    /// # Safety
    /// Own the H2 message, client pools and protocol state for this command.
    unsafe fn fast(&mut self) -> Action {
        self.bits = self.cmd & !U_SIGNAL;
        self.cmd = -2;
        for (flag, shift) in [(U_MOREBITS, 8), (U_MOREBITS2, 16)] {
            if self.bits & flag != 0 {
                // SAFETY: Each extension consumes at most one more byte of this reader.
                let b = unsafe { byte() };
                if b < 0 { return Truncated; }
                self.bits |= b << shift;
            }
        }
        // SAFETY: The client owns both dialect selectors.
        let (protocol, js19) = unsafe { wire_protocol() };
        if self.bits & BIT20 != 0 && protocol != PROTOCOL_HEXENWAIL_1 && !js19 { return Unsupported; }
        // SAFETY: Signon is exclusively accessible until the next action.
        let signon = unsafe { &mut *F.signon };
        if *signon == SIGNONS - 1 {
            *signon = SIGNONS;
            return Signon;
        }
        // SAFETY: This command has decoded the fast-update flags.
        unsafe { self.update() }
    }

    /// # Safety
    /// Resume a decoded fast update on the client thread, with the selected reader,
    /// three disjoint frames, live entity pool and installed renderer layout.
    unsafe fn update(&mut self) -> Action {
        // SAFETY: The caller owns the selected MSG reader on this thread.
        let wire = unsafe { reader::Wire::current() };
        let n = if self.bits & U_LONGENTITY != 0 { wire.short() } else { wire.byte() };
        self.num = n;
        if !(0..EDICTS).contains(&n) { return BadEntity; }
        // SAFETY: n is in the live client pool. Save fields by value; the
        // muzzle tracker must not receive a borrow of an entity or frame.
        let e = unsafe { ensure(n) };
        unsafe {
            field!(e, baseline, Base).flags |= 1;
            self.oldmodel = field!(e, model, Model);
            self.oldframe = field!(e, frame, i32);
        }
        // SAFETY: The tracker receives a checked index, not a client borrow.
        self.removed = unsafe { CL_Muzzle_TakeRemoved(n) };
        let clear = self.bits & U_CLEAR_ENT != 0;
        // SAFETY: These frames, the build selector and entity baseline are
        // disjoint. The safe merge uses only checked frame prefixes.
        let (frames, build, baseline) = unsafe {
            (&mut *F.frames.cast::<[Frame; 3]>(), *F.build != 0, field!(e, baseline, Base).values)
        };
        let Some((state, slot)) = bounds::prior_and_slot(frames, n as i16, build, clear, baseline) else {
            return BadRead;
        };
        self.state = slot;
        self.values = state.values;
        if clear {
            // SAFETY: e is a complete record; the renderer uses all-zero reset.
            unsafe { ptr::write_bytes(e, 0, F.stride); }
        }
        // SAFETY: Read reset-sensitive fields after clearing, and publish
        // the current clock sample through the matching entity layout.
        unsafe {
            self.force = (field!(e, model, Model).is_null() || field!(e, forcelink, i32) != 0) as i32;
            field!(e, msgtime, f64) = (*F.mtime)[0];
        }
        if self.bits & U_MODEL != 0 {
            let index = wire.short();
            if !(0..MODELS).contains(&index) { return BadModel; }
            self.values.model = index as i16;
            if let Some(slot) = slot { frames[1].states[slot].values.model = index as i16; }
        }
        // A previously rejected baseline can still be present in the pool.
        let index = i32::from(self.values.model);
        if !(0..MODELS).contains(&index) { return BadModel; }
        // SAFETY: Both the inherited and the explicit index are now checked.
        let model = unsafe { *F.models.add(index as usize) };
        // SAFETY: The selected entity record is exclusive until skin dispatch.
        let current = unsafe { &mut field!(e, model, Model) };
        if *current != model {
            *current = model;
            if model.is_null() { self.force = 1; }
            else {
                // SAFETY: A populated precache slot names a live renderer model.
                unsafe { field!(e, syncbase, f32) = sync_base(model); }
            }
            // SAFETY: Only the active GL player range can trigger a skin change.
            if unsafe { F.gl != 0 && n > 0 && n <= *F.maxclients } { return Skin; }
            // SAFETY: A model change invalidates this entity's animation history.
            unsafe { field!(e, lerpflags, i32) |= RESETANIM; }
        }
        // SAFETY: The packet retains a checked entity number and no pool borrows.
        unsafe { self.update_pose() }
    }

    /// # Safety
    /// Resume the checked entity update with a live client pool and reader.
    /// Renderer callbacks may have reset state; resolve the current records again.
    unsafe fn update_pose(&mut self) -> Action {
        // SAFETY: The caller owns the selected MSG reader on this thread.
        let wire = unsafe { reader::Wire::current() };
        let bits = self.bits;
        let n = self.num;
        // SAFETY: The checked packet number still addresses the fixed client pool.
        let e = unsafe { entity(n) };
        // SAFETY: Re-read the live renderer model after any skin callback.
        let model = unsafe { field!(e, model, Model) };
        let v = &mut self.values;
        // An entity field is int even when the reference delta is byte:
        // on truncation they must hold -1 and 255 respectively.
        macro_rules! read {
            ($flag:expr, $member:ident) => {
                if bits & $flag != 0 {
                    let value = wire.byte();
                    v.$member = value as u8;
                    value
                } else { v.$member as i32 }
            };
        }
        let frame = read!(U_FRAME, frame);
        // SAFETY: The renderer frame is the int field of this checked record.
        unsafe { field!(e, frame, i32) = frame; }
        let mut shade = read!(U_COLORMAP, colormap);
        // SAFETY: Non-null model slots use the renderer's path_id offset.
        let world = !model.is_null() && unsafe { *model.add(H2_ParseRenderer.path).cast::<u32>() == 0 };
        if world { shade = 0; }
        // SAFETY: Resolve the current player allocation after any callback.
        let score = if world || n == 0 { None } else { unsafe { score_slot(n - 1) } };
        // SAFETY: A checked player slot supplies its own translation map;
        // all other entities use the installed video map.
        let colors = unsafe {
            match score {
                Some(score) => (&raw mut (*score).translations).cast(),
                None => *H2_ParseRenderer.colors,
            }
        };
        // SAFETY: These are independent fields at the renderer-provided offsets.
        // The read macro only consumes scalar MSG bytes, never calling out.
        unsafe {
            field!(e, colorshade, u8) = shade as u8;
            bind_palette(e, colors, if shade == 0 { colors } else { H2_ParseRenderer.global });
            field!(e, skinnum, i32) = read!(U_SKIN, skin);
            field!(e, drawflags, i32) = read!(U_SKIN, drawflags);
            field!(e, effects, i32) = read!(U_EFFECTS, effects);
        }
        // SAFETY: The two pose histories are distinct pairs in this entity.
        let (origins, angles) = unsafe {
            (&mut field!(e, msg_origins, [Vec3; 2]), &mut field!(e, msg_angles, [Vec3; 2]))
        };
        // SAFETY: No host call can change the dialect within this pose.
        let (protocol, js19) = unsafe { wire_protocol() };
        for (i, (origin, angle)) in POSE_BITS.into_iter().enumerate() {
            if bits & origin != 0 { v.origin[i] = wire.coord(); }
            if bits & angle != 0 { v.angles[i] = wire.angle(js19); }
        }
        crate::cl_clock::push_pose(origins, angles, v.origin, v.angles, true, self.force != 0);
        // SAFETY: Lerp flags and message time do not overlap the histories.
        let (flags, time) = unsafe { (&mut field!(e, lerpflags, i32), field!(e, msgtime, f64)) };
        // jsHexen2's deadline precedes scale. 100's alpha follows it.
        if bits & U_LERPFINISH != 0 && js19 {
            // SAFETY: Only the separate deadline field is updated here.
            unsafe { field!(e, lerpfinish, f64) = time + wire.byte() as f64 / 255.0; }
            *flags |= FINISH;
        } else { *flags &= !FINISH; }
        // SAFETY: Both fields belong to the checked renderer record.
        unsafe {
            field!(e, scale, i32) = read!(U_SCALE, scale);
            field!(e, abslight, i32) = read!(U_SCALE, abslight);
        }
        if bits & U_ALPHA != 0 && protocol == PROTOCOL_HEXENWAIL_1 { v.alpha = wire.byte() as u8; }
        // SAFETY: The renderer stores alpha as a byte.
        unsafe { field!(e, alpha, u8) = v.alpha; }
        if let Some(slot) = self.state {
            // SAFETY: The second frame is the live build frame. Never retain
            // a state pointer across skin callbacks, which can reset it.
            let frame = unsafe { &mut *F.frames.add(1) };
            if let Some(state) = frame.states.get_mut(..frame.count as usize)
                .and_then(|active| active.get_mut(slot)).filter(|s| s.index == n as i16)
            {
                state.values = *v;
            }
        }
        if bits & U_NOLERP != 0 {
            // SAFETY: The step clock is separate from flags and pose history.
            let last = unsafe { &mut field!(e, movethinktime, f64) };
            if *flags & MOVESTEP == 0 { *flags |= RESETMOVE; *last = 0.0; }
            *flags |= MOVESTEP;
            // SAFETY: The current lerp policy selects an independent force-link field.
            if unsafe { *F.lerpmove } == 0 { unsafe { field!(e, forcelink, i32) = 1; } }
            else if self.force == 0 && (frame != self.oldframe || origins[0] != origins[1] || angles[0] != angles[1]) {
                // SAFETY: Move duration does not overlap the step timestamp.
                let window = unsafe { &mut field!(e, movelerptime, f32) };
                *window = think_interval(last, *window, time);
            }
        } else { *flags &= !MOVESTEP; }
        self.entities += 1;
        // SAFETY: The engine thread still owns the same reader.
        self.bytes += unsafe { msg_readcount } - self.pos;
        if self.force != 0 {
            // SAFETY: The current transform is separate from the message history.
            unsafe {
                field!(e, origin, Vec3) = v.origin;
                field!(e, angles, Vec3) = v.angles;
                field!(e, forcelink, i32) = 1;
            }
            if !model.is_null() && (model != self.oldmodel || self.removed != 0) { return NewEntity; }
        }
        Done
    }

    /// # Safety
    /// Own the H2 reader, three reference frames, removal list and live client
    /// entity and model pools on this thread.
    unsafe fn reference(&mut self) -> Action {
        // SAFETY: The two frame and sequence pairs are distinct scalars;
        // the MSG byte reads cannot call the host or alter renderer state.
        let (reset, changed, merge, count, current) = unsafe {
            *F.last_frame = *F.current_frame;
            *F.last_sequence = *F.sequence;
            *F.current_frame = byte() as u8;
            *F.sequence = byte() as u8;
            (*F.build == 2, *F.last_sequence != *F.sequence, (1..=5).contains(&*F.reference),
             *F.num_entities, *F.current_frame)
        };
        if !(0..=EDICTS).contains(&count) { return BadRead; }
        // SAFETY: Reference, delta and scratch are the three contiguous
        // frames in client state, separate from the renderer entity pool.
        let frames = unsafe { &mut *F.frames.cast::<[Frame; 3]>() };
        if reset || changed {
            if reset { frames[0].count = 0; }
            else if merge {
                // SAFETY: The removal count is a single wire byte. Bound
                // the slice by that limit even for a restored frame.
                let removed = unsafe {
                    let len = (*F.num_remove).clamp(0, 255) as usize;
                    core::slice::from_raw_parts(F.removals, len)
                };
                if bounds::merge(frames, removed, count).is_none() { return BadRead; }
            }
            frames[1].count = 0;
            frames[2].count = 0;
            // SAFETY: The client owns the two frame control bytes.
            unsafe { *F.build = 1; *F.reference = current; }
        } else {
            // SAFETY: No replacement reference is needed for this sequence.
            unsafe { *F.build = 0; }
        }
        for n in 1..count {
            // SAFETY: The live entity count was checked against the pool.
            unsafe { field!(entity(n), baseline, Base).flags &= !1; }
        }
        let Some(states) = bounds::active(&frames[0]) else { return BadRead; };
        for state in states {
            self.num = state.index as i32;
            if !(0..EDICTS).contains(&self.num) { return BadEntity; }
            if !(0..MODELS).contains(&i32::from(state.values.model)) { return BadModel; }
            // SAFETY: Both indices are bounded; entity growth cannot touch
            // the reference frame or reenter the client.
            let (e, model) = unsafe { (ensure(self.num), *F.models.add(state.values.model as usize)) };
            // SAFETY: The checked entity uses these renderer offsets, with no intervening callback.
            unsafe {
                set_pose_model(&mut field!(e, model, Model), &mut field!(e, lerpflags, i32), model);
                field!(e, baseline, Base).flags |= 1;
            }
        }
        Done
    }

    /// # Safety
    /// Resume a clear-edicts command on the client thread. The removal index
    /// starts at zero and the command count was read as a single byte.
    unsafe fn remove(&mut self) -> Action {
        if self.index >= self.x { return Done; }
        // SAFETY: The active reader supplies the next removal.
        self.num = unsafe { short() };
        // SAFETY: index is below the one-byte count, hence inside the removal array.
        unsafe { if *F.build != 0 { *F.removals.add(self.index as usize) = self.num as i16; } }
        if !(0..EDICTS).contains(&self.num) { return BadRemoval; }
        self.index += 1;
        // SAFETY: The removed entity passed the pool bound.
        let e = unsafe { ensure(self.num) };
        // SAFETY: These fields belong to that exclusive checked renderer slot.
        unsafe {
            field!(e, baseline, Base).flags &= !1;
            field!(e, forcelink, i32) = 1;
        }
        Removed
    }
}

// Both clients update the same QC fields before bit 6 diverges: H2 sends
// a weapon byte, HW signals a teleport lock without consuming a byte.
/// # Safety
/// Own the selected MSG reader and writable QC inventory fields.
unsafe fn inventory_prefix() -> (i32, i32) {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    // SAFETY: Decode both masks before consuming scalar fields.
    let (sc1, sc2) = unsafe { inventory_masks() };
    // SAFETY: The health slot and five attributes are live float fields.
    if sc1 & SC1_HEALTH != 0 { unsafe { *F.vars[0] = wire.short() as f32; } }
    for i in sc_index(SC1_LEVEL)..=sc_index(SC1_DEXTERITY) {
        if sc1 & (1 << i) != 0 { unsafe { *F.vars[i] = wire.byte() as f32; } }
    }
    (sc1, sc2)
}

/// # Safety
/// Own the MSG reader and QC fields. Start bit at 7 and resume it only
/// from the previous return value for this inventory.
unsafe fn mana_and_artifacts(sc1: i32, bit: &mut usize) -> Option<(i32, i32)> {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    while *bit <= sc_index(SC1_CNT_INVINCIBILITY) {
        let i = *bit;
        *bit += 1;
        if sc1 & (1 << i) == 0 { continue; }
        let value = if i == sc_index(SC1_EXPERIENCE) { wire.long() } else { wire.byte() };
        // SAFETY: Bits 7 through 24 all map to writable QC floats.
        unsafe { *F.vars[i] = value as f32; }
        if i >= sc_index(SC1_CNT_TORCH) { return Some((artifact_id(i), value)); }
    }
    None
}

/// # Safety
/// Own the HW reader and QC inventory fields; prediction outputs must be
/// exclusive and separate from those fields.
#[cfg(feature = "cl_hw_serverdata")]
pub(crate) unsafe fn hw_inventory(
    movetype: *mut i32, hasted: *mut f32, teleport_until: *mut f64,
) -> i32 {
    // End the prediction borrows before either protected callback. HW
    // refreshes both displays even for an empty delta; H2 uses field masks.
    // SAFETY: the selected cursor and three exclusive outputs are disjoint.
    unsafe { read_hw_inventory(&mut *movetype, &mut *hasted, realtime, &mut *teleport_until); }
    // SAFETY: no client field remains borrowed through the callbacks.
    unsafe { inventory_changed(true, true) }
}

#[cfg(feature = "cl_hw_serverdata")]
unsafe fn read_hw_inventory(
    movetype: &mut i32, hasted: &mut f32, now: f64, teleport_until: &mut f64,
) {
    // SAFETY: Read the shared inventory prefix on this thread.
    let (sc1, sc2) = unsafe { inventory_prefix() };
    let mut bit = sc_index(SC1_BLUEMANA);
    // SAFETY: The local bit index only advances from seven through 24.
    while unsafe { mana_and_artifacts(sc1, &mut bit) }.is_some() {}
    // SAFETY: HW sends no page chain or puzzle storage.
    unsafe { inventory_tail(sc1, sc2, true); }
    // Missing fields must not replace prediction with unrelated view state.
    // SAFETY: The selected QC float slots are live and separate from prediction.
    if sc1 & SC1_MOVETYPE != 0 { *movetype = (unsafe { *F.vars[sc_index(SC1_MOVETYPE)] }) as i32; }
    if sc1 & SC1_HASTED != 0 { *hasted = unsafe { *F.vars[sc_index(SC1_HASTED)] }; }
    // SC1_TELEPORT_TIME carries no duration. Raven's client holds the
    // movement lock for two seconds unless the next reliable update ends it.
    if sc1 & SC1_TELEPORT_TIME != 0 { *teleport_until = now + 2.0; }
}

// H2 resumes here after the last item-count callback. HW has no pages.
/// # Safety
/// Own the selected MSG reader, writable QC fields, and for H2 the eight
/// disjoint 10-byte puzzle names.
unsafe fn inventory_tail(sc1: i32, sc2: i32, hw: bool) {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    for i in sc_index(SC1_ARTIFACT_ACTIVE)..=sc_index(SC1_RINGS_ACTIVE) {
        let bit = 1 << i;
        if sc1 & bit == 0 { continue; }
        // SAFETY: The camera is the only integer field; slot 28 is never dereferenced.
        if bit == SC1_CAMERAMODE { unsafe { *F.camera = wire.byte(); } continue; }
        let value = match bit {
            SC1_HASTED => wire.float(),
            SC1_ARTIFACT_ACTIVE | SC1_ARTIFACT_LOW | SC1_RINGS_ACTIVE if !hw => wire.float(),
            _ => wire.byte() as f32,
        };
        // SAFETY: All remaining slots in 25..32 point to float fields.
        unsafe { *F.vars[i] = value; }
    }
    // SAFETY: The rings and eight armor/ring fields occupy QC slots 32..=40.
    if sc2 & SC2_RINGS_LOW != 0 { unsafe { *F.vars[32] = if hw { wire.byte() as f32 } else { wire.float() }; } }
    for i in sc_index(SC2_AMULET)..=sc_index(SC2_REGEN_T) {
        if sc2 & (1 << i) != 0 { unsafe { *F.vars[32 + i] = wire.byte() as f32; } }
    }
    // HW defines bits 9 and 10 but sends no values for them.
    if !hw {
        for i in sc_index(SC2_HASTE_T)..=sc_index(SC2_TOME_T) {
            // SAFETY: H2 stores these two time fields in slots 41 and 42.
            if sc2 & (1 << i) != 0 { unsafe { *F.vars[32 + i] = wire.float(); } }
        }
    }
    for i in sc_index(SC2_PUZZLE1)..=sc_index(SC2_PUZZLE8) {
        if sc2 & (1 << i) == 0 { continue; }
        let puzzle = wire.string();
        // SAFETY: Bits 11..=18 select eight fixed puzzle names; MSG supplies a disjoint C string.
        if !hw { unsafe { q_strlcpy(F.puzzles.add(i - sc_index(SC2_PUZZLE1)).cast(), puzzle, 10); } }
    }
    // SAFETY: The last three bits name the final three writable QC slots.
    unsafe {
        if sc2 & SC2_MAXHEALTH != 0 { *F.vars[43] = wire.short() as f32; }
        if sc2 & SC2_MAXMANA != 0 { *F.vars[44] = wire.byte() as f32; }
        if sc2 & SC2_FLAGS != 0 { *F.vars[45] = wire.float(); }
    }
}

fn mask(wire: &reader::Wire, test: i32) -> i32 {
    let mut bits = 0;
    for i in 0..4 {
        if test & (1 << i) != 0 { bits |= wire.byte() << (i * 8); }
    }
    bits
}

/// # Safety
/// Own the selected MSG reader on this thread.
unsafe fn inventory_masks() -> (i32, i32) {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    let groups = wire.byte();
    (mask(&wire, groups), mask(&wire, groups >> 4))
}

impl Packet {
    /// # Safety
    /// Resume the current H2 inventory on the client thread. The selected MSG
    /// reader is disjoint from the live QC fields, objectives and eight-page pool.
    unsafe fn inventory(&mut self) -> Action {
        // The two runs of QC fields use the wire bit order, not entvars_t
        // order. Each artifact count updates the live page before the next
        // one is read. cameramode alone is an int, not a QC float.
        if self.bit == 0 {
            // SAFETY: The caller supplies a fresh inventory reader and live QC fields.
            (self.sc1, self.sc2) = unsafe { inventory_prefix() };
            // SAFETY: Slot six points to the H2 weapon float.
            if self.sc1 & SC1_WEAPON != 0 { unsafe { *F.vars[sc_index(SC1_WEAPON)] = byte() as f32; } }
            self.bit = sc_index(SC1_BLUEMANA);
        }
        // SAFETY: bit is initialized above and advanced only by this decoder.
        if let Some((id, count)) = unsafe { mana_and_artifacts(self.sc1, &mut self.bit) } {
            self.x = id;
            self.y = count;
            return InventoryCount;
        }
        // SAFETY: Every artifact callback has returned before the tail is read.
        unsafe { inventory_tail(self.sc1, self.sc2, false); }
        // SAFETY: The current protocol determines whether objectives follow.
        if unsafe { cl_protocol } > PROTOCOL_RAVEN_111 {
            // SAFETY: The two objective outputs are distinct client-owned words.
            unsafe {
                if self.sc2 & SC2_OBJ != 0 { *F.objectives = long() as u32; }
                if self.sc2 & SC2_OBJ2 != 0 { *F.objectives2 = long() as u32; }
            }
        }
        // SAFETY: Only server info updates the inventory stream format.
        if unsafe { EXTENDED } {
            // SAFETY: The page array and serial are disjoint and exclusive
            // until this callback-free decode completes. MSG reads only
            // touch the selected reader and never retain page references.
            let (wire, pool, pages, serial) = unsafe {
                (reader::Wire::current(), F.pages, &mut *F.pages.cast::<[Page; 8]>(), &mut *F.next_page)
            };
            let mut page = Some(0usize);
            loop {
                let test = wire.byte();
                self.sc3 = mask(&wire, test);
                // -1 on an exhausted reader has the continuation bit set.
                if wire.failed() { break; }
                let more = test & 16 != 0;
                // Drain the whole chain even after exhausting local storage.
                for i in 0..32 {
                    if self.sc3 & (1 << i) == 0 { continue; }
                    let count = wire.byte();
                    if count & 128 != 0 {
                        let id = wire.byte();
                        if let Some(p) = page { pages[p].item[i] = id; }
                    }
                    if let Some(p) = page { pages[p].count[i] = count & 127; }
                }
                page = page.and_then(|p| bounds::next_page(pool, pages, p, more, serial));
                if !more { break; }
            }
        }
        self.x = (self.sc1 & SC1_STAT_BAR != 0 || self.sc2 & SC2_STAT_BAR != 0) as i32;
        self.y = (self.sc1 & SC1_INV != 0 || self.sc3 != 0) as i32;
        InventoryChanged
    }
}

/// # Safety
/// Own the active net_message reader and the disjoint 40-byte client level
/// field. Keep the current descriptor and its occupied prefix stable here.
unsafe fn level_name() {
    // SAFETY: Reading a byte advances only the active cursor, not the packet.
    let (game, protocol) = unsafe { (byte(), cl_protocol) };
    let old = !matches!(game, 0 | 1);
    // SAFETY: Only the client thread writes these protocol fields.
    unsafe {
        EXTENDED = protocol >= PROTOCOL_UH2_114 && !old;
        *F.gametype = if old { 0 } else { game };
    }
    if old && game >= 0 {
        // Pre-release 1.14 demos have neither a game byte nor inventory
        // pages. Rewind only a successful peek; a short read did not move.
        // SAFETY: A successful byte advanced the exclusive cursor by one.
        let start = unsafe { msg_readcount - 1 };
        // SAFETY: No host call occurs during this bounded packet inspection.
        let data = unsafe { packet_bytes(&*(&raw const net_message)) };
        if let Some((offset, name)) = data.and_then(|p| p.get(start as usize..)).and_then(bounds::legacy_level) {
            // SAFETY: The title is shorter than 40 bytes and disjoint from
            // the output, and the path offset lies inside the inspected suffix.
            unsafe {
                ptr::copy_nonoverlapping(name.as_ptr(), F.level.cast(), name.len());
                *F.level.add(name.len()) = 0;
                msg_readcount = start + offset as i32;
            }
            return;
        }
        // SAFETY: Without a path, replay the peek as the start of a string.
        unsafe { msg_readcount = start; }
    } else if game == 1 && protocol > PROTOCOL_RAVEN_111 {
        // SAFETY: Only this reader updates the active king-of-hill index.
        unsafe { sv_kingofhill = short(); }
    }
    // SAFETY: The terminated MSG string and 40-byte level field are disjoint.
    unsafe { q_strlcpy(F.level, string(), 40); }
}

impl Packet {
    /// # Safety
    /// Own the selected H2 reader and protocol field.
    unsafe fn version(&self) -> Action {
        // SAFETY: Decode once and publish on the packet thread.
        let version = unsafe { long() };
        unsafe { cl_protocol = version; }
        if matches!(version, PROTOCOL_RAVEN_111..=PROTOCOL_UH2_114 | PROTOCOL_HEXENWAIL_1) { Protocol }
        else if self.cmd == svc::SERVER_INFO { WrongProtocol }
        else { BadVersion }
    }

    /// # Safety
    /// Own the MSG string reader and the model name scratch table on this thread.
    unsafe fn model_list(&mut self) -> Action {
        // SAFETY: the reader and the full model table are exclusive until touch.
        match unsafe { read_precache_path((&raw mut MODEL_NAMES).cast(), MODELS, &mut self.models, false) } {
            PrecacheEntry::Stored(name) => { self.s = name; TouchModel }
            PrecacheEntry::Full => { self.s = c"model precaches".as_ptr(); TooMany }
            PrecacheEntry::End => {
                // SAFETY: the first path is reserved for the world model.
                self.s = unsafe { (&raw const MODEL_NAMES[1]).cast() };
                WorldName
            }
        }
    }

    /// # Safety
    /// Own the MSG string reader and the sound name scratch table on this thread.
    unsafe fn sound_list(&mut self) -> Action {
        // SAFETY: the reader and the full sound table are exclusive until touch.
        match unsafe { read_precache_path((&raw mut SOUND_NAMES).cast(), SOUNDS, &mut self.sounds, false) } {
            PrecacheEntry::Stored(name) => { self.s = name; TouchSound }
            PrecacheEntry::Full => { self.s = c"sound precaches".as_ptr(); TooMany }
            PrecacheEntry::End => {
                // SAFETY: the packet thread owns the protocol used for reporting.
                self.x = crate::h2_protocol::max_sounds(unsafe { cl_protocol });
                Report
            }
        }
    }

    /// # Safety
    /// Own the reader, model table and initialized 256-item allocation after
    /// model loading. Non-null renderer models must have terminated names and
    /// writable flags/glow fields in the installed layout.
    unsafe fn extensions(&mut self) -> Action {
        // SAFETY: The caller owns the selected MSG reader on this thread.
        let wire = unsafe { reader::Wire::current() };
        // SAFETY: The live protocol determines the extension format.
        if unsafe { cl_protocol } >= PROTOCOL_UH2_114 {
            let mut effects = 1;
            loop {
                // SAFETY: The current string remains terminated until the next outer iteration.
                let name = unsafe { CStr::from_ptr(wire.string()) };
                if name.is_empty() { break; }
                if effects == MODELS { self.s = c"model effects".as_ptr(); return TooMany; }
                // The software client never read the GL extension fields.
                // SAFETY: Only GL renderers install these extension fields.
                if unsafe { F.gl } != 0 {
                    for i in 2..self.models.min(MODELS) {
                        // SAFETY: The loop is bounded by the installed model table.
                        let model = unsafe { *F.models.add(i as usize) };
                        if model.is_null() { continue; }
                        // SAFETY: A live renderer model supplies this terminated name.
                        if name == unsafe { CStr::from_ptr(model.add(H2_ParseRenderer.name).cast()) } {
                            let flags = wire.short();
                            let rgba = [wire.float(), wire.float(), wire.float(), wire.float()];
                            // SAFETY: These GL layout offsets identify writable flags and RGBA fields.
                            unsafe {
                                *model.add(H2_ParseRenderer.flags).cast::<i32>() = flags;
                                *model.add(H2_ParseRenderer.glow).cast::<[f32; 4]>() = rgba;
                            }
                        }
                    }
                }
                effects += 1;
            }
            let mut items = 0;
            loop {
                let id = wire.byte();
                // A truncated id is -1 forever. Do not create an unbounded
                // sequence of overrides for it; resume at the bad-read check.
                if id < 0 { return FinishInfo; }
                if id == 0 { break; }
                let icon = wire.string();
                // SAFETY: The client allocated and cleared exactly 256 item slots.
                let table = unsafe { core::slice::from_raw_parts_mut(*F.items, 256) };
                let Some(item) = table.iter_mut().find(|item| item.id == 0 || item.id == id) else {
                    self.s = c"item defs".as_ptr(); return TooMany;
                };
                item.id = id;
                // SAFETY: The icon is a fresh MSG string, disjoint from the selected path.
                unsafe { q_strlcpy(item.icon.as_mut_ptr(), icon, 64); }
                // SAFETY: The count field is separate from the item allocation.
                unsafe { *F.num_items += 1; }
                items += 1;
            }
            // SAFETY: Only the client thread updates the live loading counter.
            if unsafe { *F.precache } != 0 {
                unsafe { total_loading_size = self.models + self.sounds + effects + items; }
            }
        }
        self.index = 0;
        self.loading_sounds = 1;
        BeginSounds
    }

    /// # Safety
    /// Advance an active precache list whose count was bounded while decoding.
    /// The engine thread owns the model and sound name scratch tables.
    unsafe fn load_next(&mut self) -> Action {
        self.index += 1;
        if self.loading_sounds != 0 {
            if self.index >= self.sounds { return EndSounds; }
            // SAFETY: The decoded sound count bounds the next one-based index.
            self.s = unsafe { (&raw const SOUND_NAMES[self.index as usize]).cast() };
            LoadSound
        } else {
            if self.index >= self.models { return PlayerModels; }
            // SAFETY: The decoded model count bounds the next one-based index.
            self.s = unsafe { (&raw const MODEL_NAMES[self.index as usize]).cast() };
            ModelStatus
        }
    }

    /// # Safety
    /// Resume the current bounded precache entry on the client thread.
    unsafe fn loaded(&mut self) -> Action {
        // SAFETY: load_next selected this model slot before dispatch.
        if self.loading_sounds == 0 && unsafe { (*F.models.add(self.index as usize)).is_null() } { return MissingModel; }
        // SAFETY: Re-read playback and server status after loading.
        if unsafe { *F.active == 0 && *F.playback == 0 } { SaveMessage } else { unsafe { self.load_next() } }
    }

    /// # Safety
    /// Resume the current H2 server-info action on the client thread. Checked
    /// callbacks must have restored the live reader and client pools, including
    /// the allocated items table after AllocateItems.
    unsafe fn server_info(&mut self) -> Action {
        match self.resume {
            // SAFETY: BeginInfo left the reader at the version field.
            BeginInfo => unsafe { self.version() },
            Protocol => {
                // SAFETY: The client thread owns the live player count.
                let count = unsafe { byte() };
                unsafe { *F.maxclients = count; }
                if !(1..=16).contains(&count) { return BadClients; }
                Scores
            }
            // SAFETY: Allocation is complete; the reader is at the game/level fields.
            Scores => { unsafe { level_name() }; Title }
            Title => {
                // SAFETY: The model precache contains MODELS writable pointer slots.
                unsafe { ptr::write_bytes(F.models, 0, MODELS as usize); }
                self.models = 1;
                // SAFETY: Reset the reserved world path before reading the list.
                unsafe { MODEL_NAMES[1][0] = 0; }
                // SAFETY: The list starts with slot one and the reader owns MSG scratch.
                unsafe { self.model_list() }
            }
            // SAFETY: The previous bounded model was consumed synchronously.
            TouchModel => unsafe { self.model_list() },
            WorldName => {
                // SAFETY: The sound precache contains SOUNDS writable pointer slots.
                unsafe { ptr::write_bytes(F.samples, 0, SOUNDS as usize); }
                self.sounds = 1;
                // SAFETY: The sound list starts at one after the model terminator.
                unsafe { self.sound_list() }
            }
            // SAFETY: The previous bounded sound was consumed synchronously.
            TouchSound => unsafe { self.sound_list() },
            Report => {
                // SAFETY: The callback may have changed the live precache setting.
                if unsafe { *F.precache } != 0 {
                    // SAFETY: These are separate loading-screen counters on the client thread.
                    unsafe {
                        total_loading_size = self.models + self.sounds;
                        current_loading_size = 1;
                        loading_stage = 2;
                    }
                }
                // SAFETY: The reserved world name has been initialized and terminated.
                self.s = unsafe { (&raw const MODEL_NAMES[1]).cast() };
                FileBase
            }
            FileBase => {
                // SAFETY: FileBase consumes but does not replace the persistent world path.
                if unsafe { *self.s } != 0 { LoadWorld }
                else if unsafe { *F.playback } != 0 { SkipDemo }
                else { NoWorld }
            }
            // SAFETY: The world occupied slot one of the bounded model list.
            LoadWorld => { self.index = 1; self.loading_sounds = 0; unsafe { self.load_next() } }
            // SAFETY: Re-read the loading policy after the status callback.
            ModelStatus => if unsafe { *F.precache } != 0 { LoadModel } else { FindModel },
            LoadModel | LoadSound if self.resume == LoadModel || unsafe { *F.precache } != 0 => {
                // SAFETY: Only the client thread advances the active loading counter.
                unsafe { current_loading_size += 1; }
                Progress
            }
            // SAFETY: The active list and its current slot survived the load callback.
            FindModel | LoadSound | Progress => unsafe { self.loaded() },
            SaveMessage => PollMessage,
            PollMessage => match self.x {
                0 => RestoreMessage,
                1 => ReliableMessage,
                // SAFETY: Poll returned a live datagram; read only its first command.
                2 if unsafe { byte() } == svc::NOP => PollMessage,
                2 => NotNop,
                _ => InvalidMessage,
            },
            RestoreMessage => {
                let time = self.clock as f32;
                // SAFETY: The engine thread owns the keepalive timestamp and current list.
                if time - (unsafe { LAST_NOP }) < 5.0 { return unsafe { self.load_next() }; }
                unsafe { LAST_NOP = time; }
                SendNop
            }
            // SAFETY: The active list was bounded before loading.
            SendNop | BeginSounds => unsafe { self.load_next() },
            // SAFETY: Inspect the live allocation only after player model callbacks.
            PlayerModels if unsafe { (*F.items).is_null() } => AllocateItems,
            AllocateItems => {
                // SAFETY: AllocateItems installed a 256-record table for the client.
                unsafe { *F.num_items = 15; }
                for i in 0..15 {
                    // SAFETY: The fixed prefix of fifteen lies within that allocation.
                    let item = unsafe { &mut *(*F.items).add(i) };
                    item.id = i as i32 + 1;
                    let mut icon = *b"gfx/arti00.lmp\0";
                    icon[8] += (i / 10) as u8;
                    icon[9] += (i % 10) as u8;
                    item.icon[..icon.len()].copy_from_slice(&icon.map(|b| b as c_char));
                }
                // SAFETY: The item prefix and all model slots are now installed.
                unsafe { self.extensions() }
            }
            // SAFETY: This arm reuses an already allocated item table.
            PlayerModels => unsafe { self.extensions() },
            EndSounds => {
                // SAFETY: The client thread owns the loading display counters.
                unsafe {
                    total_loading_size = 0;
                    loading_stage = 0;
                }
                // SAFETY: All precache callbacks completed before world publication.
                unsafe { install_world(); }
                BuildWorld
            }
            _ => FinishInfo,
        }
    }
}

// H2 rejects a bad slot before consuming its payload. HW drains the
// record even when the scoreboard has not been allocated yet.
/// # Safety
/// Own the MSG reader. Any non-null score must be an exclusive live slot.
unsafe fn read_frags(score: Option<*mut Score>) {
    // SAFETY: HW drains the field even when there is no valid score.
    let frags = unsafe { short() };
    // SAFETY: No callback can have replaced the resolved score slot.
    if let Some(score) = score { unsafe { (*score).frags = frags; } }
}

/// # Safety
/// Own the HW message, disjoint HUD stats and any live scoreboard.
/// Only scoreboard records depend on the allocated player slots.
#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn hw_hud(service: i32, stats: &mut ClientStats) {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    let slot = wire.byte();
    match service {
        svc::UPDATE_STAT | HW_SVC_UPDATESTATLONG => {
            read_stat(&wire, stats, slot, service == svc::UPDATE_STAT);
        }
        // SAFETY: Resolve the checked slot immediately before the non-reentrant read.
        svc::UPDATE_FRAGS => unsafe { read_frags(score_slot(slot)) },
        HW_SVC_UPDATEENTERTIME => {
            let time = wire.float();
            // SAFETY: Only a checked live score is updated; no callback intervenes.
            unsafe { if let Some(score) = score_slot(slot) { (*score).enter_time = time; } }
        }
        _ => unreachable!(),
    }
}

// Services without a maintained presentation in the HW client. A failed
// short leaves the cursor in place; a subsequent byte may still consume
// the last octet. Preserve field reads rather than skipping a byte count.
/// # Safety
/// Own the selected HW reader on the client thread.
#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn hw_skip_presentation(service: i32) -> bool {
    // SAFETY: The caller owns the selected MSG reader on this thread.
    let wire = unsafe { reader::Wire::current() };
    match service {
        svc::KILLED_MONSTER | svc::FOUND_SECRET | svc::SELL_SCREEN => {}
        svc::INTERMISSION => {
            // HW intermission carries a camera pose, not H2's episode
            // number. Angles are always bytes, independent of H2 protocol.
            wire.coords();
            for _ in 0..3 { wire.angle_byte(); }
        }
        HW_SVC_UPDATEPING => { wire.byte(); wire.short(); }
        HW_SVC_TARGETUPDATE => { wire.byte(); wire.byte(); wire.byte(); }
        HW_SVC_UPDATEDMINFO => { wire.byte(); wire.short(); wire.byte(); }
        HW_SVC_UPDATESIEGEINFO..=HW_SVC_NODOC => { wire.byte(); wire.byte(); }
        HW_SVC_PLAYERSKIPPED => { wire.byte(); }
        _ => return false,
    }
    true
}

impl Packet {
    /// # Safety
    /// Own the H2 message and scoreboard after the status bar callback.
    unsafe fn score(&mut self) -> Action {
        // SAFETY: Read the score index from the selected MSG reader.
        self.x = unsafe { byte() };
        // SAFETY: Resolve the live allocation after the status bar callback.
        let Some(score) = (unsafe { score_slot(self.x) }) else { return BadSlot; };
        match self.cmd {
            // SAFETY: The checked slot is exclusive during synchronous scalar reads.
            svc::UPDATE_FRAGS => unsafe { read_frags(Some(score)) },
            // SAFETY: The fresh MSG string is disjoint from the checked name output.
            svc::UPDATE_NAME => unsafe { (*score).set_name(string()) },
            _ => {
                // SAFETY: The reader and score allocation are separate.
                let value = unsafe { byte() };
                // SAFETY: The checked score remains live without intervening callbacks.
                unsafe {
                    if self.cmd == svc::UPDATE_CLASS { (*score).player_class = value as f32; }
                    else { (*score).colors = value; }
                }
                return Translate;
            }
        }
        Done
    }

    /// # Safety
    /// Decode the current command with exclusive engine-thread access to MSG
    /// and client globals. Each continuation must end client borrows before
    /// returning control to a host or renderer action.
    unsafe fn command(&mut self) -> Action {
        use svc::*;
        // SAFETY: The caller owns the selected MSG reader on this thread.
        let wire = unsafe { reader::Wire::current() };
        match self.cmd {
            // SAFETY: The command byte contained a fast-update header.
            U_SIGNAL..=255 => return unsafe { self.fast() },
            NOP | TOGGLE_STATBAR => (),
            TIME => {
                // SAFETY: The two-sample history is independent of MSG.
                let times = unsafe { &mut *F.mtime };
                times[1] = times[0];
                times[0] = wire.float() as f64;
            }
            // SAFETY: The reader is at the client-data mask.
            CLIENT_DATA => unsafe { client_data() },
            // SAFETY: The version field follows this command.
            VERSION => return unsafe { self.version() },
            DISCONNECT => return Disconnect,
            PRINT => {
                self.s = wire.string();
                // SAFETY: Both playback controls belong to the active client.
                if unsafe { intro_playing == 0 && *F.seeking == 0 } {
                    // SAFETY: The current MSG string is still terminated and
                    // the peek copies a byte only inside the live packet.
                    let banner = unsafe { CStr::from_ptr(self.s) }.to_bytes().starts_with(b"\x02\nVERSION ");
                    if banner && unsafe { packet_byte(msg_readcount) } == Some(SERVER_INFO as u8) { return Banner; }
                    return Print;
                }
            }
            CENTER_PRINT | PLAQUE => return Display,
            STUFF_TEXT => {
                self.s = wire.string();
                // SAFETY: The demo seek control is a client-thread scalar.
                if unsafe { *F.seeking } == 0 { return Stuff; }
            }
            DAMAGE => return Damage,
            // SAFETY: Server info starts a new client music selection.
            SERVER_INFO => { unsafe { MAP_MUSIC = true; } return BeginInfo; }
            SET_VIEW | SET_ANGLE | INTERPOLATE | SET_VIEW_TINT | SET_VIEW_FLAGS | CLEAR_VIEW_FLAGS =>
                // SAFETY: The selected opcode and H2 view fields match the shared decoder.
                return unsafe { read_view(self.cmd, F.viewentity, F.view_flags, false) },
            // SAFETY: The style array is independent of the selected reader.
            LIGHT_STYLE => if !unsafe { read_lightstyle(false) } { return BadStyle; },
            SOUND | SPAWN_STATIC_SOUND | UPDATE_SOUND | UPDATE_LARGE | STOP_SOUND | STOP_LARGE =>
                // SAFETY: The opcode selects one H2 sound record.
                return unsafe { self.sound.read(self.cmd, false) },
            UPDATE_NAME | UPDATE_FRAGS | UPDATE_COLORS | UPDATE_CLASS => return ScoreStart,
            // SAFETY: Only the client thread updates the active player index.
            KING_OF_HILL => unsafe { sv_kingofhill = wire.short() - 1 },
            PARTICLE | PARTICLE2 | PARTICLE3 | PARTICLE4 | RAIN_EFFECT | EXPLOSION => return Particles,
            // SAFETY: The command determines which live entity pool receives this record.
            SPAWN_BASELINE | SPAWN_STATIC => return unsafe { self.spawn(self.cmd == SPAWN_BASELINE) },
            TEMP_ENTITY => return Temp,
            // SAFETY: Publish the wire pause value before returning its callback action.
            SET_PAUSE => { unsafe { *F.paused = wire.byte(); } return Pause; }
            SIGNON_NUM => {
                self.x = wire.byte();
                // SAFETY: Only this thread changes signon, with no host call until publication.
                if self.x <= unsafe { *F.signon } { return BadSignon; }
                unsafe { *F.signon = self.x; }
                return Signon;
            }
            KILLED_MONSTER | FOUND_SECRET => {
                // SAFETY: Both counters are in the fixed client stat array.
                let stat = unsafe { &mut (*F.stats)[if self.cmd == KILLED_MONSTER { 14 } else { 13 }] };
                *stat = stat.wrapping_add(1);
            }
            UPDATE_STAT => {
                self.x = wire.byte();
                if self.x as usize >= MAX_CL_STATS { return BadStat; }
                // SAFETY: The checked index is in the exclusive stat array.
                self.y = read_stat(&wire, unsafe { &mut *F.stats }, self.x, false).unwrap();
                return Stat;
            }
            CD_TRACK => {
                // SAFETY: The two track outputs are independent of MSG.
                unsafe {
                    *F.track = wire.byte();
                    *F.looptrack = wire.byte();
                }
                // During signon wait for the MIDI name to choose between
                // the two. Mid-level changes don't interrupt a forced track.
                // SAFETY: The seek flag and music settings are live until dispatch.
                if unsafe { *F.seeking == 0 && !MAP_MUSIC && numbered_music() } { return Music; }
            }
            MIDI_NAME => {
                // SAFETY: The 128-byte MIDI output is disjoint from terminated MSG text.
                unsafe {
                    q_strlcpy(F.midi, wire.string(), 128);
                    MAP_MUSIC = false;
                }
                // SAFETY: Re-read the client seek flag before music dispatch.
                if unsafe { *F.seeking } == 0 { return Music; }
            }
            INTERMISSION => {
                // SAFETY: The HUD selector is in the client stat array.
                if unsafe { (*F.stats)[STAT_QUAKEHUD] } == QHUD_QUAKE { return QuakeIntermission; }
                self.x = wire.byte();
                return Intermission;
            }
            FINALE => {
                // SAFETY: The HUD selector is in the client stat array.
                let quake = unsafe { (*F.stats)[STAT_QUAKEHUD] } == QHUD_QUAKE;
                // SAFETY: The engine thread owns the active filesystem mode.
                if !quake && unsafe { FS_QuakeMode() } != QUAKEMAPS { return BadFinale; }
                self.s = wire.string();
                return if quake { Finale } else { MapsFinale };
            }
            // SAFETY: The HUD selector is in the client stat array.
            SELL_SCREEN => { if unsafe { (*F.stats)[STAT_QUAKEHUD] } != QHUD_QUAKE { return BadSell; } }
            START_EFFECT => return StartEffect,
            END_EFFECT => return EndEffect,
            // SAFETY: The reference header selects the active client frames.
            REFERENCE => return unsafe { self.reference() },
            CLEAR_EDICTS => {
                self.x = wire.byte();
                // SAFETY: The one-byte count bounds all removals published for this build.
                unsafe { if *F.build != 0 { *F.num_remove = self.x as i16; } }
                self.index = 0;
                // SAFETY: Removal starts at zero with the just-decoded count.
                return unsafe { self.remove() };
            }
            UPDATE_INV => {
                self.bit = 0;
                // SAFETY: A zero bit cursor starts the inventory at the shared prefix.
                return unsafe { self.inventory() };
            }
            MOD_NAME => {
                // SAFETY: The 128-byte mod field is separate from the fresh MSG string.
                unsafe { q_strlcpy(F.mod_name, wire.string(), 128); }
                // SAFETY: The copy above initialized at least the terminator.
                if unsafe { *F.mod_name } != 0 { return ModName; }
            }
            // SAFETY: MSG returns terminated text even on a short read.
            SKY_BOX => { self.s = wire.string(); if unsafe { *self.s } != 0 { return Sky; } }
            FOG => return Fog,
            _ => return Unknown,
        }
        Done
    }

    /// # Safety
    /// Resume only the last action of this packet on the client thread with a
    /// live message descriptor, client pools and renderer layout. Callbacks may
    /// replace the live packet and globals but must restore their contracts.
    unsafe fn next(&mut self) -> Action {
        // Polls can briefly replace the message. A zero result restores the
        // saved descriptor without inspecting the transient packet; only a
        // datagram is read here. Validate again after each other host exit.
        if self.resume != PollMessage || self.x == 2 {
            // SAFETY: Inspect just the engine-thread descriptor, not its payload.
            let occupied = unsafe { bounds::occupied(&*(&raw const net_message)) };
            if occupied.is_none() { return BadRead; }
        }
        let action = match self.resume {
            Done => {
                // SAFETY: The packet thread owns the descriptor, peak and clock.
                let size = unsafe { net_message.cursize };
                unsafe { LastServerMessageSize = LastServerMessageSize.max(size); }
                self.cmd = -1;
                // SAFETY: Snapshot the live diagnostic clock before host printing.
                self.clock = unsafe { realtime - LAST_TIME };
                return PacketStart;
            }
            PacketStart => {
                // SAFETY: Re-read the live display mode after printing and reset the ground flag.
                unsafe {
                    if *F.shownet == 1 { LAST_TIME = realtime; }
                    *F.ground = 0;
                }
                // SAFETY: The validated net_message becomes the active MSG reader.
                unsafe { MSG_BeginReading(); }
                Done
            }
            // SAFETY: The continuation determines which decoded indices, bits and fields
            // are initialized. Only packet-local values survive the previous callback.
            Show => unsafe { self.command() },
            Signon if self.cmd == -2 => unsafe { self.update() },
            Skin => {
                // SAFETY: The fixed entity pool remains live. Re-resolve the
                // checked index after the renderer call, not an old borrow.
                unsafe { field!(entity(self.num), lerpflags, i32) |= RESETANIM; }
                // SAFETY: Continue at the frame byte of the same update.
                unsafe { self.update_pose() }
            }
            ScoreStart => unsafe { self.score() },
            FullStatics => unsafe { self.spawn(false) },
            Static | StaticSound | BadStaticSound => unsafe { self.barrier() },
            Removed => unsafe { self.remove() },
            InventoryCount => unsafe { self.inventory() },
            FinishInfo => Done,
            _ if self.cmd == svc::SERVER_INFO => unsafe { self.server_info() },
            _ => Done,
        };
        if action != Done { return action; }
        // SAFETY: The caller owns the selected MSG reader on this thread.
        let wire = unsafe { reader::Wire::current() };
        loop {
            if wire.failed() { return BadRead; }
            self.prev = self.cmd;
            self.prev_pos = self.pos;
            // SAFETY: No callback separates the cursor snapshot and bounded byte read.
            self.pos = unsafe { msg_readcount };
            self.cmd = wire.byte();
            if self.cmd < 0 { return End; }
            // SAFETY: The packet thread owns this live diagnostic setting.
            if unsafe { *F.shownet } == 2 { return Show; }
            // SAFETY: A successful command-byte read guarantees forward progress.
            let action = unsafe { self.command() };
            if action != Done { return action; }
        }
    }
}

/// # Safety
/// Uphold Packet::next for a new or just-resumed packet.
unsafe fn advance(p: &mut Packet) -> Action {
    // SAFETY: Resume exactly the action recorded on this packet.
    p.resume = unsafe { p.next() };
    p.resume
}

/// # Safety
/// Dispatch only a terminal error action on the client thread. The protocol,
/// signon and error-specific text must remain live until the checked host call.
#[cold]
unsafe fn packet_error(p: &Packet) -> i32 {
    let mut text = [0; 1024];
    let mut kind = Disposition::Drop;
    // SAFETY: only dialect-dependent failures need the active protocol.
    let hint = match p.resume {
        BadRead | Unknown | BadBaseline | BadEntity | BadModel | Truncated | Unsupported =>
            unsafe { protocol_hint() },
        _ => b"".as_slice(),
    };
    let line: &[u8] = match p.resume {
        BadRead => numeric_report(&mut text, &[], b"CL_ParseServerMessage: Bad server message", hint),
        Unknown => numeric_report(&mut text, &[(b"CL_ParseServerMessage: Illegible server message ", p.cmd)], b"", hint),
        Disconnect => {
            kind = Disposition::EndGame;
            b"Server disconnected\n\0"
        }
        // SAFETY: protocol and signon are live on the packet thread.
        BadVersion => numeric_report(&mut text, &[
            (b"CL_ParseServerMessage: Server is protocol ", unsafe { cl_protocol }),
            (b" instead of ", PROTOCOL_RAVEN_112), (b", ", PROTOCOL_UQE_113),
            (b", ", PROTOCOL_UH2_114), (b" or ", PROTOCOL_HEXENWAIL_1),
        ], b"", hint),
        BadSignon => numeric_report(&mut text, &[
            (b"Received signon ", p.x), (b" when at ", unsafe { *F.signon }),
        ], b"", hint),
        BadStat => {
            kind = Disposition::Fatal;
            numeric_report(&mut text, &[(b"svc_updatestat: ", p.x)], b" is invalid", hint)
        }
        BadStyle => {
            kind = Disposition::Fatal;
            b"svc_lightstyle > MAX_LIGHTSTYLES\0"
        }
        BadSlot => {
            text_report(&mut text, b"CL_ParseServerMessage: ", service_name(p.cmd), b" > MAX_CLIENTS");
            &text
        }
        BadFinale => b"CL_ParseServerMessage: svc_finale from Hexen II gamecode\0",
        BadSell => b"CL_ParseServerMessage: svc_sellscreen from Hexen II gamecode\0",
        BadSoundEntity => numeric_report(&mut text, &[(b"CL_ParseStartSoundPacket: ent = ", p.sound.entity)], b"", hint),
        BadUpdateEntity => numeric_report(&mut text, &[(b"svc_sound_update_pos: ent = ", p.sound.entity)], b"", hint),
        BadBaseline => numeric_report(&mut text, &[(b"CL_ParseBaseline: bad modelindex ", p.y)], b"", hint),
        BadEntity => numeric_report(&mut text, &[(b"CL_EntityNum: ", p.num)], b" is an invalid number", hint),
        BadModel => numeric_report(&mut text, &[], b"CL_ParseUpdate: bad modnum", hint),
        Truncated => numeric_report(&mut text, &[], b"Truncated entity update", hint),
        // SAFETY: the active dialect is stable until dispatch below.
        Unsupported => numeric_report(&mut text,
            &[(b"Unsupported entity update bit 20 on protocol ", unsafe { cl_protocol })], b"", hint),
        BadRemoval => numeric_report(&mut text, &[
            (b"CL_ParseServerMessage: Entity ", p.num), (b" exceeds MAX_EDICTS (", EDICTS),
        ], b")", hint),
        MissingModel => {
            // SAFETY: the failed precache action retains its terminated model name.
            text_report(&mut text, b"Model ", unsafe { CStr::from_ptr(p.s) }, b" not found");
            &text
        }
        InvalidMessage => b"CL_KeepaliveMessage: CL_GetMessage failed\0",
        ReliableMessage => b"CL_KeepaliveMessage: received a message\0",
        NotNop => b"CL_KeepaliveMessage: datagram wasn't a nop\0",
        _ => unreachable!(),
    };
    // SAFETY: literals and both report builders supply a terminated message
    // that the checked host copies before returning.
    unsafe { Host_PacketError(kind, line.as_ptr().cast()) }
}

extern "C" {
    fn V_ParseDamage();
    fn Sbar_Changed();
    fn SB_InvChanged();
    fn Game_ClassAvailable(class: i32) -> i32;
    fn CL_ClassModel(index: i32) -> *const c_char;
    fn Host_TryFindModel(name: *const c_char, out: *mut Model) -> i32;
    fn R_NewMap();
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
    // SAFETY: the view reads the selected damage payload under host protection.
    unsafe { Cmd_TryInvoke(V_ParseDamage) }
}

// Stop at the first cancelled callback. HW propagates the status in C;
// H2 returns it through the packet loop without advancing the next action.
macro_rules! checked {
    ($call:expr) => {{
        let status = $call;
        if status != 0 { return status; }
    }};
}

/// # Safety
/// Run on the client thread with the selected MSG cursor, a checked mount,
/// and distinct writable protocol, count and view outputs. The player
/// table and reliable queue must survive the level reset and announcements.
#[cfg(feature = "cl_hw_serverdata")]
pub(crate) unsafe fn try_server_signon(
    protocol_out: *mut i32, count_out: *mut i32,
    players: *mut [Presentation; HW_MAX_CLIENTS], server_view: *mut i32, message: *mut SizeBufC,
) -> i32 {
    use crate::cl_hw_serverdata::{ServerData, HWCL_TryReadServerData};
    use crate::libc_ffi::{Host_TryHWCancelDownload, Host_TryHWDisconnect};
    extern "C" {
        fn Host_TryHWLevel(data: *const ServerData, requested_class: *mut i32) -> i32;
    }
    // A new level invalidates the previous download walk, even if the
    // header is rejected. No packet or client borrow spans cancellation.
    checked!(unsafe { Host_TryHWCancelDownload() });
    let mut accepted = 0;
    let mut record = core::mem::MaybeUninit::<ServerData>::uninit();
    let data = record.as_mut_ptr();
    let mut requested_class = 0;
    // SAFETY: the selected reader owns this stack record. Only a complete
    // player read initializes both slot fields. The checked reset consumes
    // them synchronously, before we use any client hunk storage.
    let (protocol, server) = unsafe {
        checked!(HWCL_TryReadServerData(data, protocol_out, count_out, &mut accepted));
        if accepted == 0 { return Host_TryHWDisconnect(); }
        if msg_badread != 0 { return 0; }
        checked!(Host_TryHWLevel(data, &mut requested_class));
        (*protocol_out, *count_out)
    };
    // SAFETY: only the terminated prefixes of the stack strings are initialized.
    // No presentation or scoreboard borrow spans the checked hunk allocation.
    unsafe {
        q_strlcpy(F.level, (&raw const (*data).levelname).cast(), 40);
        q_strlcpy(F.mod_name, (&raw const (*data).gamedir).cast(), 128);
        *F.maxclients = HW_MAX_CLIENTS as i32;
        checked!(allocate_table(F.scores, HW_MAX_CLIENTS, c"hw_scores"));
    }
    // SAFETY: the decoded slot is seven bits. Only real player slots index
    // the two tables; the initial view still follows the wire slot plus one.
    unsafe {
        let slot = (*data).player;
        *F.gametype = 1; // GAME_DEATHMATCH
        *F.viewheight = 50.0;
        *F.crouch = 50.0;
        *F.viewentity = slot + 1;
        *server_view = slot + 1;
        if let Some(player) = (&mut *players).get_mut(slot as usize) {
            project_player(player, &mut *(*F.scores).add(slot as usize), requested_class);
        }
    }
    let mut text = [0; 64 + 1024 + 128];
    // SAFETY: a complete header initialized the slot and both string prefixes,
    // not their unused tails. The checked print consumes only the local copy.
    unsafe {
        use core::ffi::CStr;
        use crate::cl_hw_serverdata::{level_notice, try_send_signon, SignonStep};
        level_notice(&mut text, protocol,
            CStr::from_ptr((&raw const (*data).gamedir).cast()),
            CStr::from_ptr((&raw const (*data).levelname).cast()),
            (*data).player, (*data).spectator != 0);
        checked!(Host_TryPacketPrint(text.as_ptr().cast()));
        try_send_signon(message, SignonStep::SoundList, server)
    }
}

macro_rules! invoke {
    ($callback:ident) => {{
        // SAFETY: Only synchronous no-argument engine callbacks are passed.
        // Cmd_TryInvoke catches host exits; no client borrow spans dispatch.
        checked!(unsafe { Cmd_TryInvoke($callback) })
    }};
}

/// # Safety
/// Dispatch on the client thread with both status-bar callbacks installed.
unsafe fn inventory_changed(statusbar: bool, inventory: bool) -> i32 {
    if statusbar { invoke!(Sbar_Changed); }
    if inventory { invoke!(SB_InvChanged); }
    0
}

macro_rules! numbers {
    ($sink:ident, $(($label:expr, $value:expr)),+; $tail:expr) => {{
        let mut text = [0; 160];
        let line = numeric_report(&mut text, &[$(($label, $value)),+], $tail, b"");
        // SAFETY: the checked sink consumes this terminated stack slice synchronously.
        checked!(unsafe { $sink(line.as_ptr().cast()) });
    }};
}

// Preserve legacy filename bytes and reserve the last byte for the terminator.
#[forbid(unsafe_code)]
fn text_report(text: &mut [u8], prefix: &[u8], field: &CStr, suffix: &[u8]) {
    let mut used = 0;
    for part in [prefix, field.to_bytes(), suffix] {
        let n = part.len().min(text.len() - 1 - used);
        text[used..used + n].copy_from_slice(&part[..n]);
        used += n;
    }
    text[used] = 0;
}

macro_rules! label {
    ($sink:ident, $prefix:expr, $field:expr, $suffix:expr) => {{
        let mut text = [0; 160];
        // SAFETY: each action supplies a live terminated field. End its
        // borrow before the checked sink can change client state.
        text_report(&mut text, $prefix, unsafe { CStr::from_ptr($field) }, $suffix);
        checked!(unsafe { $sink(text.as_ptr().cast()) });
    }};
}

#[cfg(feature = "cl_hw_serverdata")]
pub(crate) fn unknown_tent(wire: i32) -> i32 {
    numbers!(Host_TryPacketDebug, (b"HexenWorld temp entity ", wire); b" is not a HexenWorld type\n");
    -1 // Unknown payload width: stop without consuming the next byte.
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
pub(crate) fn tent_size_warning(wire: i32, consumed: i32, size: i32) -> i32 {
    numbers!(Host_TryPacketDebug, (b"HexenWorld temp entity ", wire), (b" read ", consumed),
        (b" bytes, expected ", size); b"\n");
    0
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
pub(crate) fn tent_trace(wire: i32, allocs: i32, streams: i32) -> i32 {
    numbers!(Host_TryPacketDebug, (b"HW tent ", wire), (b": alloc'd ", allocs), (b", streams ", streams); b"\n");
    0
}

#[cfg(feature = "cl_entities_hw")]
unsafe fn unknown_hw_service(command: i32) -> i32 {
    numbers!(Host_TryPacketDebug, (b"HexenWorld server message ", command); b" awaits state adapter.\n");
    -1
}

/// # Safety
/// Own the active MSG cursor and live effect and renderer pools on the
/// client thread. Consume the entire wire update before borrowing a slot.
#[cfg(feature = "cl_entities_hw")]
#[no_mangle]
pub unsafe extern "C" fn CL_UpdateHWEffect() -> i32 {
    use crate::msg_io::{MSG_ReadAngle as angle, MSG_ReadByte as byte, MSG_ReadCoord as coord};
    // SAFETY: MSG bounds both header bytes on the active packet.
    let read_byte = || unsafe { byte() };
    let idx = read_byte();
    let wire = read_byte();
    // The wire type determines the tail even for a stale slot or an
    // unavailable renderer. Do not borrow the pool until it is complete.
    let mut command = 0;
    let mut extra = 0;
    let mut value = 0.0;
    let mut angles = [0.0; 3];
    let mut origin = [0.0; 3];
    // SAFETY: the selected MSG readers bound each scalar and set the
    // sticky error on truncation. No other reader runs during decoding.
    let read_coord = || unsafe { coord() };
    let read_origin = || [read_coord(), read_coord(), read_coord()];
    match wire {
        // SAFETY: the scarab payload is a single MSG short.
        49 => extra = unsafe { crate::msg_io::MSG_ReadShort() },
        44 | 52 | 54 => {
            command = read_byte();
            if wire == 54 && command == 0 {
                origin = read_origin();
                extra = read_byte();
            } else if wire != 54 && command & 1 != 0 {
                value = read_coord();
            } else {
                // SAFETY: pitch and yaw use the same bounded cursor.
                angles = unsafe { [-angle(), angle(), 0.0] };
                if wire == 54 || command & 128 != 0 {
                    origin = read_origin();
                }
            }
        }
        // PF_updateeffect sends just the header for all other types.
        // Return the ID for the client's once-per-type diagnostic.
        _ => return wire,
    }
    // SAFETY: no intervening packet or callback can reset the error.
    if unsafe { crate::msg_io::msg_badread } != 0 {
        return -1;
    }
    #[cfg(all(feature = "engine_storage", feature = "cl_entities"))]
    {
        let kind = crate::cl_effect::HWCL_TranslateEffectType(wire);
        // SAFETY: both vectors are local and the live slot is checked before use.
        unsafe { crate::cl_effect::apply_update(idx, kind, command, value, &angles, &origin, extra); }
    }
    -1
}

/// # Safety
/// Own MSG and the live effect pools. The result must be writable and
/// disjoint from those pools; publish it only after checked loads succeed.
#[cfg(feature = "cl_entities_hw")]
#[no_mangle]
pub unsafe extern "C" fn CL_TryMultiHWEffect(unknown: *mut i32) -> i32 {
    use crate::msg_io::{MSG_ReadByte as byte, MSG_ReadCoord as coord};
    // SAFETY: SV_ParseMultiEffect writes only raven power. Any other type
    // has unknown width, so leave its payload untouched.
    let wire = unsafe { byte() };
    if wire == 53 {
        // SAFETY: finish all nine checked reads before replacing any slot.
        let (_origin, _velocity, _slots, bad) = unsafe {
            let origin = [coord(), coord(), coord()];
            let velocity = [coord(), coord(), coord()];
            let slots = [byte(), byte(), byte()];
            (origin, velocity, slots, crate::msg_io::msg_badread)
        };
        #[cfg(all(feature = "engine_storage", feature = "cl_entities"))]
        // SAFETY: only complete slot bytes reach the exclusive live pool.
        if bad == 0 && unsafe { crate::cl_effect::raven_volley(_origin, _velocity, _slots) }.is_err() {
            return 1;
        }
    }
    // SAFETY: the caller owns this output; msg_badread distinguishes truncation.
    unsafe { *unknown = if wire == 53 { -1 } else { wire }; }
    0
}

#[cfg(all(feature = "cl_entities_hw", feature = "cl_hw_serverdata"))]
pub(crate) enum EffectReport { Start { known: bool }, Volley, Update }

/// # Safety
/// The packet thread exclusively owns the diagnostic bits. Both start
/// outcomes share a history, independent of volley and update reports.
#[cfg(all(feature = "cl_entities_hw", feature = "cl_hw_serverdata"))]
pub(crate) unsafe fn report_effect(report: EffectReport, wire: u8) -> i32 {
    use EffectReport::*;
    static mut REPORTED: [[u32; 8]; 3] = [[0; 8]; 3];
    let channel = match report { Start { .. } => 0, Volley => 1, Update => 2 };
    // SAFETY: mark before printing; no borrow survives a reentrant callback.
    unsafe {
        let word = &mut REPORTED[channel][(wire >> 5) as usize];
        let mask = 1u32 << (wire & 31);
        if *word & mask != 0 { return 0; }
        *word |= mask;
    }
    let wire = i32::from(wire);
    match report {
        Start { known: true } => numbers!(Host_TryPacketDebug,
            (b"HexenWorld: start_effect type ", wire); b" consumed but not drawn\n"),
        Start { known: false } => numbers!(Host_TryPacketPrint,
            (b"HexenWorld: no payload layout for start_effect type ", wire);
            b", dropping the rest of the packet\n"),
        Volley => numbers!(Host_TryPacketPrint, (b"HexenWorld: multieffect type ", wire);
            b" is not a HexenWorld type, dropping the rest of the packet\n"),
        Update => numbers!(Host_TryPacketDebug,
            (b"HexenWorld: update_effect type ", wire); b" carries no payload, ignored\n"),
    }
    0
}

/// # Safety
/// The client thread owns the reliable queue and the live client fields.
/// The map name is terminated and checked host recovery is installed.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryFinishSignon"]
unsafe extern "C" fn finish_signon(message: *mut crate::sizebuf::SizeBufC, server: i32) -> i32 {
    use crate::cl_hw_serverdata::{try_send_signon, SignonStep};
    use crate::libc_ffi::SCR_EndLoadingPlaque;

    // HW sends begin before checking the world. Like H2 signon 4, publish
    // the final stage before dismissing the plaque, but do not load H2 CSQC.
    // SAFETY: no client or queue borrow survives a checked callback.
    unsafe {
        checked!(try_send_signon(message, SignonStep::Begin, server));
        if (*F.world).is_null() {
            return Host_PacketError(Disposition::Drop, c"HexenWorld signon without a world map".as_ptr());
        }
        *F.signon = SIGNONS;
    }
    invoke!(SCR_EndLoadingPlaque);
    label!(Host_TryPacketPrint, b"HexenWorld signon complete: ", F.map_name, b".\n");
    0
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
/// # Safety
/// On the client thread, supply initialized player and packet entity tables
/// and the corresponding live renderer baselines. Keep the exclusive cursor
/// and seen mask separate from each other and those tables. Start with a zeroed
/// cursor; keep the tables stable through any callbacks that precede use of
/// a returned non-null `state`, which points into one of them.
#[cfg(feature = "cl_entities_hw")]
#[export_name = "HWCL_NextEntity"]
unsafe extern "C" fn next_entity(
    players: &crate::cl_entities_hw::Players,
    entities: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::ENTITIES],
    cursor: &mut EntityCursor, seen: &mut u32,
) -> i32 {
    const _: () = assert!(HW_MAX_CLIENTS == u32::BITS as usize);
    for number in (cursor.number as usize).saturating_add(1)..entities.len() {
        let (state, player) = crate::cl_entities_hw::packet_slot(players, entities, number);
        let active = state.active != 0;
        // SAFETY: every packet slot maps to an allocated renderer baseline.
        if !active && unsafe { field!(entity(number as i32), baseline, Base).flags } & BE_ON == 0 {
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
/// # Safety
/// On the client thread, supply one exclusive, initialized renderer entity
/// and a separate writable reset integer. `packet` is null for retirement or
/// points to one readable packet state. A non-null `player` is the disjoint,
/// writable presentation for `slot` in 0..HW_MAX_CLIENTS. Keep it live across
/// checked unlink, translation and link calls. Supply the current world and
/// model bindings, a null or `maxclients`-sized scoreboard and disjoint software
/// palette tables when used. Callbacks must return without jumping over Rust
/// or invalidating the selected model. Consume `reset_out` only on success.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities_hw"))]
#[export_name = "HWCL_TryProjectPacket"]
unsafe extern "C" fn try_project_packet(
    ent: *mut u8, msgtime: f64, player: *mut Presentation, slot: i32,
    packet: *const crate::cl_entities_hw::Entity, advance: i32, reset_out: *mut i32,
) -> i32 {
    // A null cursor sample retires the slot. The renderer still needs the
    // old links; only the next active sample should signal a new entity.
    if packet.is_null() {
        // SAFETY: the exclusive slot stays live through the checked unlink.
        checked!(unsafe { Host_TryRemoveEfrags(ent) });
        // SAFETY: reset a whole record and the disjoint output only on success.
        unsafe {
            ptr::write_bytes(ent, 0, F.stride);
            *reset_out = 0;
        }
        return 0;
    }

    // SAFETY: the packet and optional player are live through selection;
    // only the model pointer survives the synchronous unlink.
    let model = unsafe { render_model((*packet).model, player.as_ref()) };
    // SAFETY: The current renderer layout places an initialized model field here.
    let model_changed = unsafe { field!(ent, model, Model) != model };
    // SAFETY: Unlink the live old pose before replacing it; no borrow spans the call.
    if model_changed { checked!(unsafe { Host_TryRemoveEfrags(ent) }); }

    // SAFETY: The packet survived unlink; the entity fields and reset output are disjoint.
    unsafe {
        let state = &*packet;
        let base = &mut field!(ent, baseline, Base);
        let reset = base.flags & BE_ON == 0 || model_changed;
        base.flags = BE_ON;
        base.values.set_baseline_fields(state.model, [
            state.frame, state.colormap, state.skin, state.scale, state.drawflags, state.abslight,
        ]);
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
    }

    // Translation sees the new model and pose, but the previous skin.
    // End packet and pose borrows before entering the renderer.
    // SAFETY: The player slot and entity are stable through the checked translation.
    unsafe {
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
    }
    // SAFETY: Reborrow the packet only to apply fields, then link the live model.
    unsafe {
        apply_packet_fields(ent, &*packet);
        if model_changed && !model.is_null() && !(*F.world).is_null() {
            return Host_TryAddEfrags(ent);
        }
    }
    0
}

/// # Safety
/// Own the selected HW reader, static pool and renderer layout on the client
/// thread. Host diagnostics must leave the pools installed when they return.
#[cfg(feature = "cl_entities_hw")]
unsafe fn hw_static() -> i32 {
    // Drain the unnumbered prespawn record even on overflow or a bad model:
    // the reliable stream can carry "cmd spawn" immediately after it.
    // SAFETY: the packet thread owns the selected HW cursor.
    let state = unsafe { hw_baseline() };
    // SAFETY: the packet thread owns the live static pool.
    let Some((slot, e)) = (unsafe { reserve_static() }) else {
        // SAFETY: The host consumes a terminated literal.
        return unsafe { Host_TryPacketPrint(c"Too many HexenWorld static entities\n".as_ptr()) };
    };
    // SAFETY: Zero is the renderer reset representation for a complete record.
    unsafe { ptr::write_bytes(e, 0, F.stride); }
    // SAFETY: The baseline offset selects a writable field of this reset record.
    unsafe { field!(e, baseline, Base).values.set_baseline(&state); }
    // SAFETY: Only this reader can have raised the sticky error.
    if unsafe { msg_badread } != 0 { return 0; }
    if !(0..MODELS).contains(&state.model) {
        numbers!(Host_TryPacketPrint, (b"HexenWorld static has bad model index ", state.model); b"\n");
        return 0;
    }
    let [frame, _, _, scale, _, _] = state.fields;
    numbers!(Host_TryPacketDebug, (b"HexenWorld static ", slot + 1), (b": model ", state.model),
        (b" frame ", frame), (b" scale ", scale); b"\n");
    // SAFETY: The fixed pool survives the diagnostic. Activation rechecks the
    // model index in the live record before dispatching to the renderer.
    unsafe { activate_static(e, true) }
}

/// # Safety
/// Run on the client thread with the sound precache and its callbacks installed.
unsafe fn begin_sounds(clear_slots: bool) -> i32 {
    invoke!(S_ClearPrecache);
    // H2 already cleared these slots before reading the server lists.
    // SAFETY: The live sample table has SOUNDS writable pointer slots.
    if clear_slots { unsafe { ptr::write_bytes(F.samples, 0, SOUNDS as usize); } }
    // SAFETY: No sample-table borrow spans checked sound initialization.
    unsafe { Cmd_TryInvoke(S_BeginPrecaching) }
}

/// # Safety
/// Run on the client thread with a terminated sound name stable across
/// loading callbacks and a writable sample table.
unsafe fn load_sound(name: *const c_char, index: i32, total: i32) -> i32 {
    if !(0..SOUNDS).contains(&index) {
        // SAFETY: A checked host error consumes the literal synchronously.
        return unsafe { Host_PacketError(Disposition::Drop, c"Invalid sound precache index".as_ptr()) };
    }
    numbers!(Host_TryLoadingStatus, (b"Precaching sounds ", index), (b"/", total); b"");
    invoke!(SCR_LoadingTick);
    // SAFETY: Resolve the bounded output after loading callbacks. The host
    // consumes the name and writes only this slot during the call.
    unsafe { Host_TryPrecacheSound(name, F.samples.add(index as usize)) }
}

/// # Safety
/// Run on the client thread with the sound and temporary-entity backends ready.
unsafe fn end_sounds() -> i32 {
    invoke!(S_EndPrecaching);
    // SAFETY: The sound backend was finalized by the preceding checked callback.
    unsafe { Cmd_TryInvoke(CL_PrecacheTEntSounds) }
}

/// # Safety
/// Run on the client thread. The finalized HW list contains count terminated
/// rows of MAX_QPATH bytes and stays allocated through loading callbacks.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryLoadSounds"]
unsafe extern "C" fn hw_load_sounds(names: *const Path, count: i32) -> i32 {
    // SAFETY: HW installs the same backends as H2 but reuses the old slots.
    checked!(unsafe { begin_sounds(true) });
    let mut cursor = 1;
    // SAFETY: the finalized sound rows remain live across mixer callbacks.
    while let Some((index, name)) = unsafe { next_precache(names, count, &mut cursor) } {
        // SAFETY: The row is terminated and independent of the sample table.
        checked!(unsafe { load_sound(name, index, count - 1) });
    }
    // SAFETY: finish the common bank before loading HW impacts and effects,
    // even when the server supplied no sounds. Both stages can cancel signon.
    checked!(unsafe { end_sounds() });
    unsafe { crate::cl_tent::hw_precache() }
}

/// # Safety
/// Supply two terminated paths and a disjoint writable model output, all
/// stable through the synchronous engine-thread loading callbacks.
unsafe fn load_world(map: *const c_char, name: *const c_char, out: *mut Model) -> i32 {
    label!(Host_TryLoadingStatus, b"Loading map ", map, b"");
    invoke!(SCR_LoadingTick);
    // SAFETY: The host consumes the supplied name and publishes to the live output.
    unsafe { Host_TryLoadModel(name, out) }
}

/// # Safety
/// Run on the client thread with synchronous loading-status callbacks.
unsafe fn model_status(index: i32, total: i32) -> i32 {
    numbers!(Host_TryLoadingStatus, (b"Precaching models ", index), (b"/", total); b"");
    // SAFETY: The status call returned before the synchronous loading tick.
    unsafe { Cmd_TryInvoke(SCR_LoadingTick) }
}

/// # Safety
/// The client owns the MODELS slots and has live filesystem roots.
/// The finalized list has count <= MODELS stable, terminated MAX_QPATH rows.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryLoadModels"]
unsafe extern "C" fn hw_load_models(names: *const Path, count: i32) -> i32 {
    // SAFETY: Clear stale map handles, including slots beyond the new list.
    unsafe { ptr::write_bytes(F.models, 0, MODELS as usize) };
    let mut cursor = 1;
    // SAFETY: the finalized model rows remain live across renderer callbacks.
    while let Some((index, name)) = unsafe { next_precache(names, count, &mut cursor) } {
        let mut model = ptr::null_mut();
        if index == 1 {
            let mut map = [0; 64];
            // SAFETY: The basename and model outputs are disjoint stack locals.
            unsafe { COM_FileBase(name, map.as_mut_ptr(), map.len()) };
            checked!(unsafe { load_world(map.as_ptr(), name, &mut model) });
        } else {
            // SAFETY: No client borrow spans either synchronous callback.
            checked!(unsafe { model_status(index, count - 1) });
            checked!(unsafe { Host_TryLoadModel(name, &mut model) });
        }
        if model.is_null() {
            // Stop before a missing BSP's inline models obscure the map error.
            if index == 1 { return 0; }
            // SAFETY: the terminated row and filesystem roots are still live.
            return unsafe { crate::cl_hw_serverdata::missing_asset::<false>(name) };
        }
        // SAFETY: Resolve the bounded destination after loading succeeded.
        unsafe { *F.models.add(index as usize) = model };
    }
    // SAFETY: The model list is complete and the host owns the class paths.
    checked!(unsafe { refresh_player_models(true) });
    // An empty or sparse list may have skipped slot one altogether. Report
    // the same map download failure as a BSP that could not be opened.
    // SAFETY: The fixed precache has a world slot even for an empty list.
    if unsafe { *F.models.add(1) }.is_null() {
        return 0;
    }
    // SAFETY: Only a loaded row one reaches here. Publish both world pointers
    // and the final map name before the renderer can observe the new map.
    unsafe {
        install_world();
        set_map_name(names.add(1).cast());
        build_world(true)
    }
}

/// # Safety
/// Run on the client thread with the class table and model cache installed.
unsafe fn refresh_player_models(hw: bool) -> i32 {
    for i in 0..5 {
        // SAFETY: Five fixed slots match the zero-based class paths. No
        // reference to the bank survives a checked host callback.
        let slot = unsafe { &raw mut player_models[i] };
        if hw {
            // Mod_ClearAll can invalidate even non-null H2 reservations (#689).
            // Reload every class, allowing a missing mission-pack model to clear it.
            // SAFETY: The class path is static; the host writes only this slot.
            checked!(unsafe { Host_TryLoadModel(CL_ClassModel(i as i32), slot) });
        } else if unsafe { Game_ClassAvailable(i as i32 + 1) } != 0 {
            // SAFETY: H2 reserves only locally available classes (one-based IDs).
            checked!(unsafe { Host_TryFindModel(CL_ClassModel(i as i32), slot) });
        } else {
            // SAFETY: The unavailable class has no model for this map.
            unsafe { *slot = ptr::null_mut() };
        }
    }
    0
}

/// # Safety
/// Own the model precache, world pointer and entity pool on the client thread.
unsafe fn install_world() {
    // SAFETY: Slot one is the world; entity zero is the fixed world entity.
    let world = unsafe { *F.models.add(1) };
    // SAFETY: Both outputs are independent fields of the active client layout.
    unsafe {
        *F.world = world;
        field!(entity(0), model, Model) = world;
    }
}

/// # Safety
/// Supply a terminated world path separate from the live client map name.
unsafe fn set_map_name(path: *const c_char) {
    // SAFETY: Both client layouts expose the 40-byte cl.mapname field.
    unsafe { COM_FileBase(path, F.map_name, 40) };
}

/// # Safety
/// Run on the client thread after installing the world and renderer callbacks.
unsafe fn build_world(hw: bool) -> i32 {
    // SAFETY: The host consumes a static status string.
    checked!(unsafe { Host_TryLoadingStatus(c"Building world".as_ptr()) });
    invoke!(SCR_LoadingTick);
    invoke!(R_NewMap);
    // The map hunk owns indexed strings. HW and Siege must never fall back
    // to a local H2 table, even when a listen server is active.
    if hw {
        #[cfg(feature = "cl_hw_serverdata")]
        {
            let mut loaded = 0;
            // SAFETY: the host writes a stack result and retains no pointer.
            checked!(unsafe { Host_TryHWStrings(&mut loaded) });
            if loaded == 0 {
                label!(Host_TryPacketPrint, b"HexenWorld: no strings.txt for ",
                    (&raw const fs_gamedir_nopath).cast::<c_char>(),
                    b"; game messages (obituaries, pickups) will not be shown\n");
            }
        }
    } else if unsafe { *F.active } == 0 {
        // A local H2 server already loaded its table. Check after R_NewMap.
        invoke!(Host_LoadStrings);
    }
    0
}

// Loading a model or sound can poll the same network buffer for keepalives.
// Save only the occupied bytes, and do not retain a borrow over the poll.
/// # Safety
/// Run on the engine thread with exclusive access to the MSG reader, client
/// pools and parser scratch. The network descriptor must describe a live
/// allocation of maxsize bytes initialized through cursize; the polled backing
/// store must survive until restoration. The client and renderer must supply
/// the layouts and capacities asserted by cl_packet_boundary.inc, valid cvar
/// strings, live precached models and disjoint palette storage. Checked host
/// callbacks consume arguments synchronously, never jump over Rust, and must
/// restore these invariants before returning. No host may retain local outputs.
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
        fn Host_TryPollMessage(result: *mut i32) -> i32;
        fn Host_TrySendNop() -> i32;
        fn Host_TryIndex(callback: unsafe extern "C" fn(i32), n: i32) -> i32;
        fn Cbuf_AddText(text: *const c_char);
        fn SbarQ_Finale(text: *const c_char);
        fn SbarQ_FinaleQuakeMaps(text: *const c_char);
        fn Sky_LoadSkyBox(text: *const c_char);
        fn Mod_TouchModel(text: *const c_char);
        #[cfg_attr(not(feature = "engine_storage"), link_name = "Replay_S_TouchSound")]
        fn S_TouchSound(text: *const c_char);
        fn CL_Muzzle_NewEntity(index: i32);
        fn CL_Muzzle_Removed(index: i32);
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
        fn CL_StopPlayback();
        fn CL_NextDemo();
        fn CL_ClearState();
    }
    // The backup is private to this invocation, including when polling or
    // loading reenters the host. Leave unused storage uninitialized.
    let mut saved_data = core::mem::MaybeUninit::<[u8; NET_MAXMESSAGE]>::uninit();
    let mut saved = None;
    let mut packet = Packet::default();
    loop {
        // SAFETY: Only the preceding action may resume this stack-owned packet.
        let action = unsafe { advance(&mut packet) };
        let print = match action {
            // SAFETY: Consult the current client diagnostic mode after each action.
            PacketStart | Show | End => (unsafe { *F.shownet }) != 0,
            Print | FullStatics | WrongProtocol | BadClients | Title | TooMany | NoWorld |
            Unknown | SkipDemo => true,
            _ => false,
        };
        // SAFETY: All text belongs to the current action. No network borrow crosses output.
        if print && unsafe { diagnostic(&packet).is_err() } { return 1; }
        match action {
            End | Done => return 0,
            PacketStart | Show | Print | FullStatics | WrongProtocol | BadClients |
            Title | TooMany | NoWorld => continue,
            BadRead | Unknown | Disconnect | BadVersion | BadSignon | BadStat | BadStyle |
            BadSlot | BadFinale | BadSell | BadSoundEntity | BadUpdateEntity | BadBaseline |
            BadEntity | BadModel | Truncated | Unsupported | BadRemoval | MissingModel |
            // SAFETY: Terminal actions carry the matching error fields and live text.
            InvalidMessage | ReliableMessage | NotNop => return unsafe { packet_error(&packet) },
            // SAFETY: This opcode selects H2 particle data in the current MSG reader.
            Particles => checked!(unsafe { particles(packet.cmd, None) }),
            // SAFETY: The decoder selected this sound action and validated the sample.
            Sound | StaticSound | StopSound | UpdateSound => checked!(unsafe { packet.sound.play(action, false) }),
            // SAFETY: the decoder accepted 1..=16 clients and owns the map hunk.
            Scores => checked!(unsafe { allocate_table(F.scores, *F.maxclients as usize, c"scores") }),
            // SAFETY: extended inventory uses the fixed 256-item table.
            AllocateItems => checked!(unsafe { allocate_table(F.items, 256, c"ex_items_cl") }),
            // SAFETY: The terminated world path and 40-byte map name are disjoint.
            FileBase => unsafe { set_map_name(packet.s) },
            // SAFETY: Status consumes two scalar counts on the loading thread.
            ModelStatus => checked!(unsafe { model_status(packet.index, packet.models - 1) }),
            BuildWorld => {
                // SAFETY: Installation completed before entering the renderer.
                checked!(unsafe { build_world(false) });
                invoke!(CL_LoadPuzzleStrings);
                // SAFETY: Query the installed game only after loading puzzle strings.
                if unsafe { Game_HasPortals() } != 0 { invoke!(CL_LoadInfoStrings); }
                invoke!(Hunk_Check);
                // SAFETY: Only the engine thread updates the mouse control.
                unsafe { menu_disabled_mouse = 0; }
                invoke!(IN_ActivateMouse);
            }
            // SAFETY: load_next supplied a bounded slot and persistent sound path.
            LoadSound => checked!(unsafe { load_sound(packet.s, packet.index, packet.sounds - 1) }),
            // SAFETY: Only display opcodes enter this reader action.
            Display => checked!(unsafe { display(packet.cmd, false) }),
            // SAFETY: These actions provide fresh terminated MSG text. Each host
            // sink consumes it synchronously before another string is read.
            Stuff => checked!(unsafe { Host_TryText(Cbuf_AddText, packet.s) }),
            Finale => checked!(unsafe { Host_TryText(SbarQ_Finale, packet.s) }),
            MapsFinale => checked!(unsafe { Host_TryText(SbarQ_FinaleQuakeMaps, packet.s) }),
            Sky => checked!(unsafe { Host_TryText(Sky_LoadSkyBox, packet.s) }),
            TouchModel => checked!(unsafe { Host_TryText(Mod_TouchModel, packet.s) }),
            TouchSound => checked!(unsafe { Host_TryText(S_TouchSound, packet.s) }),
            // SAFETY: Re-resolve the live score after status-bar dispatch.
            Translate => checked!(unsafe { try_new_translation(packet.x) }),
            // SAFETY: The decoder bounded both muzzle indices by the entity pool.
            NewEntity => checked!(unsafe { Host_TryIndex(CL_Muzzle_NewEntity, packet.num) }),
            Removed => checked!(unsafe { Host_TryIndex(CL_Muzzle_Removed, packet.num) }),
            // SAFETY: spawn reserved a checked static slot in the fixed pool.
            Static => checked!(unsafe { activate_static(F.statics.add(packet.x as usize * F.stride), false) }),
            // SAFETY: Slot one is reserved for the world. Both paths survive loading.
            LoadWorld => checked!(unsafe { load_world(F.map_name, packet.s, F.models.add(1)) }),
            // SAFETY: load_next bounded these indices and selected persistent model
            // paths. The checked callbacks receive only the output slot address.
            LoadModel => checked!(unsafe { Host_TryLoadModel(packet.s, F.models.add(packet.index as usize)) }),
            FindModel => checked!(unsafe { Host_TryFindModel(packet.s, F.models.add(packet.index as usize)) }),
            Signon => invoke!(CL_SignonReply),
            Latch => checked!(unsafe { latch_fixangle() }),
            ScoreStart => invoke!(Sbar_Changed),
            Music => invoke!(CL_PlayMapMusic),
            QuakeIntermission => invoke!(SbarQ_Intermission),
            // SAFETY: this opcode selects the damage payload for the view reader.
            Damage => checked!(unsafe { try_damage() }),
            Temp => invoke!(CL_ParseTEnt),
            StartEffect => invoke!(CL_ParseEffect),
            EndEffect => invoke!(CL_EndEffect),
            Fog => invoke!(Fog_ParseServerMessage),
            DemoBarrier => invoke!(CL_DemoKeys_Clear),
            Progress => invoke!(D_ShowLoadingSize),
            // SAFETY: The count notifications completed; only change flags remain.
            InventoryChanged => checked!(unsafe { inventory_changed(packet.x != 0, packet.y != 0) }),
            SkipDemo => {
                invoke!(CL_StopPlayback);
                invoke!(CL_NextDemo);
            }
            // SAFETY: The H2 sound slots were cleared during list decoding.
            BeginSounds => checked!(unsafe { begin_sounds(false) }),
            // SAFETY: All pending sound loads have returned successfully.
            EndSounds => checked!(unsafe { end_sounds() }),
            SaveMessage => {
                // SAFETY: Snapshot the descriptor by value before polling;
                // the original allocation stays live until restoration.
                let message = unsafe { (&raw const net_message).read() };
                let Some(len) = bounds::occupied(&message) else {
                    packet.resume = BadRead;
                    // SAFETY: Report through the ordinary terminal action.
                    return unsafe { packet_error(&packet) };
                };
                if len != 0 {
                    // SAFETY: Both disjoint spans cover the checked length.
                    unsafe { ptr::copy_nonoverlapping(message.data, saved_data.as_mut_ptr().cast(), len); }
                }
                saved = Some((message, len));
            }
            RestoreMessage => {
                // Only a zero-result poll following SaveMessage reaches here.
                let (message, len) = saved.take().unwrap();
                if len != 0 {
                    // SAFETY: SaveMessage initialized this exact prefix. The
                    // original storage remains writable through the poll.
                    unsafe { ptr::copy_nonoverlapping(saved_data.as_ptr().cast(), message.data, len); }
                }
                // SAFETY: Publish the restored descriptor before querying time.
                unsafe { net_message = message; }
                // SAFETY: No storage borrow survives this synchronous clock call.
                packet.clock = unsafe { Sys_DoubleTime() };
            }
            Protocol => {
                // SAFETY: The protocol action selects the live client dialect.
                let (protocol, is_js) = unsafe { wire_protocol() };
                let tail: &[u8] = if is_js { b" (jsHexen2)\n" } else { b"\n" };
                numbers!(Host_TryPacketMap, (b"Server protocol: ", protocol); tail);
            }
            // SAFETY: The stat index was checked before decoding its new value.
            Stat => checked!(unsafe { Host_TryStatChanged(packet.x, packet.y, (*F.stats)[packet.x as usize]) }),
            Pause => {
                // SAFETY: Snapshot the pause choice before audio callbacks.
                let paused = unsafe { *F.paused } != 0;
                if paused {
                    invoke!(CDAudio_Pause);
                    invoke!(BGM_Pause);
                } else {
                    invoke!(CDAudio_Resume);
                    invoke!(BGM_Resume);
                }
                // SAFETY: The checked video handler takes only a scalar pause flag.
                checked!(unsafe { Host_TryIndex(CL_PacketPause, paused as i32) });
            }
            // SAFETY: The banner text is fresh MSG storage. Snapshot connection
            // state before the synchronous host report.
            Banner => checked!(unsafe { Host_TryServerBanner(packet.s, (*F.active != 0 && *F.playback == 0) as i32) }),
            Intermission => {
                // SAFETY: The intermission action supplies the decoded episode byte.
                checked!(unsafe { Host_TryIndex(CL_SetupIntermission, packet.x) });
                // SAFETY: The client view is live after the intermission callback.
                unsafe { CL_RecalcView(); }
            }
            ModName => label!(Host_TryPacketDebug, b"Server gamedir: ", F.mod_name, b"\n"),
            BadSoundIndex => numbers!(Host_TryPacketDebug,
                (b"CL_ParseStartSoundPacket: sound_num ", packet.sound.index); b" out of range\n"),
            BadStaticSound => numbers!(Host_TryPacketDebug,
                (b"CL_ParseStaticSound: sound_num ", packet.sound.index); b" out of range\n"),
            // SAFETY: The validated player entity maps to its zero-based GL slot.
            Skin => checked!(unsafe { Host_TryPlayerSkin(packet.num - 1) }),
            // SAFETY: Artifact IDs are bounded by the shared inventory decoder.
            InventoryCount => checked!(unsafe { Host_TryInventoryCount(packet.x, packet.y) }),
            BeginInfo => {
                // SAFETY: The live server controls are read before each callback.
                if unsafe { *F.active } == 0 { checked!(unsafe { Host_TryResetMapReport() }); }
                // SAFETY: snapshot both live reader counters before the checked trace.
                let (size, offset) = unsafe { (net_message.cursize, msg_readcount) };
                numbers!(Host_TryPacketTrace, (b"Server info: ", size), (b" bytes, offset ", offset); b"\n");
                // SAFETY: The host report may have changed playback.
                if unsafe { *F.playback } != 0 { invoke!(SCR_BeginLoadingPlaque); }
                invoke!(CL_ClearState);
            }
            WorldName => label!(Host_TryPacketMap, b"World model: ", packet.s, b"\n"),
            Report => numbers!(Host_TryPacketMap, (b"Precache: ", packet.models - 1),
                (b"/", MODELS - 1), (b" models, ", packet.sounds - 1), (b"/", packet.x - 1); b" sounds\n"),
            // SAFETY: H2 signon owns the class slots and the active model cache.
            PlayerModels => checked!(unsafe { refresh_player_models(false) }),
            FinishInfo => {
                // SAFETY: All server-info actions have released their client borrows.
                unsafe { CL_RecalcView(); }
                invoke!(GL_PostProcess_ResetWaterwarpPreview);
            }
            // SAFETY: Poll receives a stack output only, never a payload borrow.
            PollMessage => checked!(unsafe { Host_TryPollMessage(&mut packet.x) }),
            SendNop => {
                // SAFETY: The trace consumes a static string before the send.
                checked!(unsafe { Host_TryPacketTrace(c"Sending keepalive to server\n".as_ptr()) });
                // SAFETY: The packet has been restored before sending the keepalive.
                checked!(unsafe { Host_TrySendNop() });
            }
        }
    }
}

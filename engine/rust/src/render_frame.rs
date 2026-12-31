// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

// Render drivers return to C before every engine call: a draw, cvar
// callback or diagnostic may abort the frame or recursively repaint. Each
// invocation owns its cursor; inputs that a call changes are sampled on
// return, not speculatively at the top of the frame.

use core::ffi::c_int;

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum GLFrame {
    Start, Warmup, Relink, WaterAlpha, NullWorld, TimeLast, TimeNow, SaveCounters,
    ResetCounters, ProfileBegin, Finish, ClearColor, Clear, ClearStencil, ProfileWorld, Scene,
    ProfileWorldEnd, WaterFrame, ChooseWater, Stash, BeginWater, ReflectWater, AddWaterViewer,
    ReflectScene, WaterNoDepth, WaterTrans, WaterAll, WaterTransEnd, WantRefract, Refract,
    RefractScene, EndWater, RestoreWater, RestoreFrustum, RestoreWorld, RestoreGrid, RestoreFog,
    Unstash, ProfileParticles, Opaque, Capture, NoDepth, ProfileWater, BeginOit, Particles,
    TransFirst, WaterTranslucent, ProfileTrans, TransLast, NextPass, EndOit, Glows, Coronas,
    ProfileVm, ViewModel, ProfileMirror, Boxes, Lights, Skeletons, Tris, Points, ReflectMirror,
    AddMirrorViewer, MirrorDepth, MirrorScene, MirrorCapture, MirrorNoDepth, MirrorParticles,
    MirrorFirst, MirrorAll, MirrorLast, RestoreMirror, MirrorFog, RestoreTint, ViewDepth,
    RestoreMatrices, MirrorFrustum, MirrorWorld, MirrorGrid, MirrorTexture, ProfileEnd,
    ShadowDebug, Blend, Times, Done,
}

#[repr(C)]
pub struct View {
    no_refresh: c_int,
    world: c_int,
    speeds: c_int,
    whole_frame: c_int,
    finish: c_int,
    stencil: c_int,
    reversed: c_int,
    clear_color: c_int,
    mirror: c_int,
    result: c_int,
    entities: c_int,
    refracting: c_int,
    empty: c_int,
    trans_water: c_int,
    alpha: f32,
    mirror_alpha: f32,
    depth_min: f32,
    depth_max: f32,
}

#[forbid(unsafe_code)]
impl View {
    fn depth(&mut self, reflection: bool) {
        // Reversed Z trades the near and far halves of the depth buffer.
        self.depth_min = if reflection == (self.reversed != 0) { 0.0 } else { 0.5 };
        self.depth_max = self.depth_min + 0.5;
    }
}

#[repr(C)]
pub struct Projection {
    x: c_int,
    y: c_int,
    width: c_int,
    height: c_int,
    far_clip: f32,
    deform: f32,
}

// The viewport includes a one-pixel allowance for fractional display
// scaling. Convert the two edges independently: rounding the scaled size
// instead shifts the right and bottom edges on reduced views.
/// # Safety
/// `projection` must be an initialized, exclusively writable viewport.
/// Supply nonzero display dimensions and representable scaled edges.
#[no_mangle]
pub unsafe extern "C" fn R_FrameProjection(
    projection: *mut Projection,
    width: c_int,
    height: c_int,
    target_w: c_int,
    target_h: c_int,
    js_display: c_int,
    submerged: c_int,
) {
    // SAFETY: only this transition borrows the caller's viewport.
    project(unsafe { &mut *projection }, width, height, target_w, target_h, js_display, submerged);
}

#[forbid(unsafe_code)]
fn project(
    p: &mut Projection, width: c_int, height: c_int, target_w: c_int, target_h: c_int,
    js_display: c_int, submerged: c_int,
) {
    let mut left = p.x * target_w / width;
    let mut right = (p.x + p.width) * target_w / width;
    let mut top = (height - p.y) * target_h / height;
    let mut bottom = (height - (p.y + p.height)) * target_h / height;
    left -= (left > 0) as c_int;
    right += (right < target_w) as c_int;
    bottom -= (bottom < 0) as c_int;
    top += (top < target_h) as c_int;
    p.x = left;
    p.y = bottom;
    p.width = right - left;
    p.height = top - bottom;
    p.far_clip = p.far_clip.clamp(4096.0, 262144.0);
    if js_display == 0 || submerged == 0 || !(p.deform > 0.0) {
        p.deform = 0.0;
    }
}

// A floor mirror and water reflection flip Y. A refraction is unflipped.
#[no_mangle]
pub extern "C" fn R_ProjectionFlip(mirror: c_int, horizontal: c_int, water: c_int, refract: c_int) -> c_int {
    if mirror != 0 {
        if horizontal != 0 { 2 } else { 1 }
    } else if water != 0 && refract == 0 {
        2
    } else {
        0
    }
}

/// # Safety
/// The reflection pass exclusively owns the initialized pointer list and
/// separate count. The viewer remains live through the reflected scene.
#[no_mangle]
pub unsafe extern "C" fn R_ReflectViewer(
    chase: c_int, model: c_int, nodraw: c_int, viewer: *mut u8,
    visible: *mut *mut u8, count: &mut c_int, capacity: c_int,
) {
    // Chase already includes the viewer in the ordinary relink pass.
    if chase == 0 && model != 0 && nodraw == 0 && capacity > 0 {
        // SAFETY: the renderer supplies the complete list for this pass.
        let list = unsafe { core::slice::from_raw_parts_mut(visible, capacity as usize) };
        crate::cl_visible::append(list, count, || viewer);
    }
}

/// # Safety
/// `previous` must be a valid GL frame operation and `view` must point to
/// the initialized, exclusive cursor of this invocation until return.
#[no_mangle]
pub unsafe extern "C" fn R_GLFrameNext(previous: GLFrame, view: *mut View) -> GLFrame {
    // SAFETY: return the borrow before C executes the selected operation.
    gl_frame(previous, unsafe { &mut *view })
}

#[forbid(unsafe_code)]
fn gl_frame(previous: GLFrame, v: &mut View) -> GLFrame {
    use GLFrame::*;
    let profile = v.speeds >= 2;
    match previous {
        Start if v.no_refresh != 0 => Done,
        Start => Warmup,
        Warmup => Relink,
        Relink => {
            v.alpha = v.alpha.clamp(0.1, 1.0);
            WaterAlpha
        }
        WaterAlpha if v.world == 0 => NullWorld,
        WaterAlpha if v.speeds == 0 => ResetCounters,
        WaterAlpha if v.whole_frame != 0 => TimeLast,
        WaterAlpha => TimeNow,
        TimeLast | TimeNow => SaveCounters,
        SaveCounters => ResetCounters,
        // Reset once, not in the scene driver: reflections count too.
        ResetCounters if profile => ProfileBegin,
        ResetCounters | ProfileBegin if v.finish != 0 => Finish,
        ResetCounters | ProfileBegin | Finish => {
            if v.mirror_alpha != 1.0 {
                v.depth(false);
            } else {
                v.depth_min = 0.0;
                v.depth_max = 1.0;
            }
            if v.clear_color != 0 { ClearColor } else { Clear }
        }
        ClearColor | Clear if v.stencil != 0 => ClearStencil,
        ClearColor | Clear | ClearStencil if profile => ProfileWorld,
        ClearColor | Clear | ClearStencil | ProfileWorld => Scene,
        Scene if profile => ProfileWorldEnd,
        Scene | ProfileWorldEnd => WaterFrame,

        // Water uses the original leaf and frame stamps, never a recursive
        // mirror. Stashed chains must come back even on target failure.
        WaterFrame if v.mirror == 0 => ChooseWater,
        ChooseWater if v.result != 0 => Stash,
        Stash => BeginWater,
        BeginWater if v.result == 0 => Unstash,
        BeginWater => ReflectWater,
        ReflectWater if v.entities != 0 => AddWaterViewer,
        ReflectWater | AddWaterViewer => ReflectScene,
        ReflectScene | RefractScene => WaterNoDepth,
        WaterNoDepth => WaterTrans,
        WaterTrans => WaterAll,
        WaterAll => WaterTransEnd,
        WaterTransEnd if v.refracting == 0 => WantRefract,
        WantRefract if v.result != 0 => {
            v.refracting = 1;
            Refract
        }
        Refract => RefractScene,
        WaterTransEnd | WantRefract => EndWater,
        EndWater => RestoreWater,
        RestoreWater => RestoreFrustum,
        RestoreFrustum => RestoreWorld,
        RestoreWorld => RestoreGrid,
        RestoreGrid => RestoreFog,
        RestoreFog => Unstash,
        WaterFrame | ChooseWater | Unstash if profile => ProfileParticles,
        WaterFrame | ChooseWater | Unstash | ProfileParticles => Opaque,
        Opaque => Capture,
        Capture => NoDepth,
        NoDepth if profile => ProfileWater,
        NoDepth | ProfileWater => BeginOit,
        // Moment OIT replays the entire translucent pass. Draw the far
        // side of the liquid first, with the side chosen from the live leaf.
        BeginOit => Particles,
        Particles => {
            v.trans_water = v.empty;
            TransFirst
        }
        TransFirst => WaterTranslucent,
        WaterTranslucent if profile => ProfileTrans,
        WaterTranslucent | ProfileTrans => {
            v.trans_water = (v.empty == 0) as c_int;
            TransLast
        }
        TransLast => NextPass,
        NextPass if v.result != 0 => Particles,
        NextPass => EndOit,
        EndOit => Glows,
        Glows => Coronas,
        Coronas if profile => ProfileVm,
        Coronas | ProfileVm => ViewModel,
        ViewModel if profile => ProfileMirror,
        ViewModel | ProfileMirror => Boxes,
        Boxes => Lights,
        Lights => Skeletons,
        Skeletons => Tris,
        Tris => Points,

        // A mirror has its own opaque depth, leaf, particles and tint. Put
        // the primary view and derived state back before blending the glass.
        Points if v.mirror != 0 => ReflectMirror,
        ReflectMirror => AddMirrorViewer,
        AddMirrorViewer => {
            v.depth(true);
            MirrorDepth
        }
        MirrorDepth => MirrorScene,
        MirrorScene => MirrorCapture,
        MirrorCapture => MirrorNoDepth,
        MirrorNoDepth => MirrorParticles,
        MirrorParticles => MirrorFirst,
        MirrorFirst => MirrorAll,
        MirrorAll => MirrorLast,
        MirrorLast => RestoreMirror,
        RestoreMirror => MirrorFog,
        MirrorFog => RestoreTint,
        RestoreTint => {
            v.depth(false);
            ViewDepth
        }
        ViewDepth => RestoreMatrices,
        RestoreMatrices => MirrorFrustum,
        MirrorFrustum => MirrorWorld,
        MirrorWorld => MirrorGrid,
        MirrorGrid => MirrorTexture,
        Points | MirrorTexture if profile => ProfileEnd,
        Points | MirrorTexture | ProfileEnd => ShadowDebug,
        ShadowDebug => Blend,
        Blend if v.speeds == 1 => Times,
        Blend | Times | NullWorld | Done => Done,
    }
}

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum GLScene {
    Start, Clamp, Animate, Camera, Leaf, Tint, Blend, WorldFrame, Frustum, SetupGL, Grid,
    Oblique, ShadowPrepare, ShadowDraw, Styles, Fog, MarkLeaves, EnableFog, World, Decals,
    Capture, Sky, Sound, Entities, SSAO, DisableFog, Dlights, Done,
}

#[no_mangle]
pub extern "C" fn R_GLSceneNext(previous: GLScene, clients: c_int, reflected: c_int, water: c_int) -> GLScene {
    use GLScene::*;
    match previous {
        Start if clients > 1 => Clamp,
        Start | Clamp => Animate,
        Animate => Camera,
        Camera if water == 0 => Leaf,
        Leaf => Tint,
        Tint => Blend,
        Camera | Blend => WorldFrame,
        WorldFrame => Frustum,
        Frustum => SetupGL,
        SetupGL => Grid,
        // Both secondary views reuse the main shadow budget and light list.
        Grid if water != 0 => Oblique,
        Grid if reflected == 0 => ShadowPrepare,
        ShadowPrepare => ShadowDraw,
        Grid | ShadowDraw | Oblique => Styles,
        Styles => Fog,
        Fog => MarkLeaves,
        MarkLeaves => EnableFog,
        EnableFog => World,
        World => Decals,
        Decals if water == 0 => Capture,
        Decals | Capture => Sky,
        Sky => Sound,
        Sound => Entities,
        Entities if water == 0 => SSAO,
        Entities | SSAO => DisableFog,
        DisableFog => Dlights,
        Dlights | Done => Done,
    }
}

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum SoftFrame {
    Start, HunkError, GlobalsError, Relink, TimeLast, TimeNow, Setup, Pick, Mark, LowPrecision,
    NullWorld, SoundBefore, Opaque, SoundAfter, TimeEntities, Entities, Translucent,
    TimeViewModel, ViewModel, TimeParticles, Particles, EndParticles, Warp, Color, Graph,
    AliasStats, Times, DSpeeds, SurfOut, EdgeOut, HighPrecision, Done,
}

#[repr(C)]
pub struct Software {
    hunk: c_int,
    globals: c_int,
    world: c_int,
    speeds: c_int,
    dspeeds: c_int,
    graph: c_int,
    whole_frame: c_int,
    pick: c_int,
    translucent: c_int,
    allow: c_int,
    warp: c_int,
    stats: c_int,
    report_surfaces: c_int,
    surfaces: c_int,
    report_edges: c_int,
    edges: c_int,
}

/// # Safety
/// `previous` must be a valid software operation. `frame` must remain
/// initialized and readable, without concurrent mutation, for this step.
#[no_mangle]
pub unsafe extern "C" fn R_SoftFrameNext(previous: SoftFrame, frame: *const Software) -> SoftFrame {
    // SAFETY: the caller freezes this invocation's inputs for one step.
    soft_frame(previous, unsafe { &*frame })
}

#[forbid(unsafe_code)]
fn soft_frame(previous: SoftFrame, f: &Software) -> SoftFrame {
    use SoftFrame::*;
    let timing = f.dspeeds != 0;
    match previous {
        Start if f.hunk & 3 != 0 => HunkError,
        Start if f.globals & 3 != 0 => GlobalsError,
        Start => Relink,
        Relink if f.graph != 0 || f.speeds != 0 || timing => {
            if f.whole_frame != 0 { TimeLast } else { TimeNow }
        }
        Relink | TimeNow | TimeLast => Setup,
        Setup if f.pick != 0 => Pick,
        Setup | Pick => Mark,
        Mark => LowPrecision,
        LowPrecision if f.world == 0 => NullWorld,
        LowPrecision if !timing => SoundBefore,
        LowPrecision | SoundBefore => Opaque,
        Opaque if !timing => SoundAfter,
        Opaque | SoundAfter if timing => TimeEntities,
        Opaque | SoundAfter | TimeEntities => Entities,
        Entities if f.translucent != 0 && f.allow != 0 => Translucent,
        Entities | Translucent if timing => TimeViewModel,
        Entities | Translucent | TimeViewModel => ViewModel,
        ViewModel if timing => TimeParticles,
        ViewModel | TimeParticles => Particles,
        Particles if timing => EndParticles,
        Particles | EndParticles if f.warp != 0 => Warp,
        Particles | EndParticles | Warp => Color,
        Color if f.graph != 0 => Graph,
        Color | Graph if f.stats != 0 => AliasStats,
        Color | Graph | AliasStats if f.speeds != 0 => Times,
        Color | Graph | AliasStats | Times if timing => DSpeeds,
        Color | Graph | AliasStats | Times | DSpeeds if f.report_surfaces != 0 && f.surfaces != 0 => SurfOut,
        Color | Graph | AliasStats | Times | DSpeeds | SurfOut if f.report_edges != 0 && f.edges != 0 => EdgeOut,
        Color | Graph | AliasStats | Times | DSpeeds | SurfOut | EdgeOut => HighPrecision,
        HighPrecision | HunkError | GlobalsError | NullWorld | Done => Done,
    }
}

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum SoftSetup {
    Start, Cheats, Surfaces, Edges, Ambient, Remote, Check, Animate, Camera, Leaf, Warp, Resize,
    RestoreView, Transform, SaveBase, Sky, Indexes, Reset, Setup, Done,
}

#[repr(C)]
pub struct Setup {
    clients: c_int,
    surfaces: c_int,
    edges: c_int,
    ambient: c_int,
    local: c_int,
    water_warp: c_int,
    underwater: c_int,
    warp: c_int,
    changed: c_int,
    width: c_int,
    height: c_int,
    max_width: c_int,
    max_height: c_int,
    lines: c_int,
    aspect: f32,
}

#[forbid(unsafe_code)]
impl Setup {
    fn warp_rect(&mut self) {
        if self.width <= self.max_width && self.height <= self.max_height {
            return;
        }
        let mut w = self.width as f32;
        let mut h = self.height as f32;
        if w > self.max_width as f32 {
            h *= self.max_width as f32 / w;
            w = self.max_width as f32;
        }
        // In the original height clamp the width multiplier is computed
        // *after* assigning h = max_height, so the width does not shrink.
        if h > self.max_height as f32 {
            h = self.max_height as f32;
        }
        self.lines = (self.lines as f32 * (h / self.height as f32)) as c_int;
        self.aspect = self.aspect * (h / w) * (self.width as f32 / self.height as f32);
        self.width = w as c_int;
        self.height = h as c_int;
    }
}

/// # Safety
/// `previous` must be a valid setup operation. `setup` must point to this
/// invocation's initialized, exclusively writable setup state.
#[no_mangle]
pub unsafe extern "C" fn R_SoftSetupNext(previous: SoftSetup, setup: *mut Setup) -> SoftSetup {
    // SAFETY: the exclusive borrow ends before the engine's next action.
    setup_step(previous, unsafe { &mut *setup })
}

#[forbid(unsafe_code)]
fn setup_step(previous: SoftSetup, s: &mut Setup) -> SoftSetup {
    use SoftSetup::*;
    match previous {
        Start if s.clients > 1 => Cheats,
        Start | Cheats if s.surfaces != 0 => Surfaces,
        Start | Cheats | Surfaces if s.edges != 0 => Edges,
        Start | Cheats | Surfaces | Edges => {
            s.ambient = s.ambient.max(0);
            Ambient
        }
        Ambient if s.local == 0 => Remote,
        Ambient | Remote => Check,
        Check => Animate,
        Animate => Camera,
        Camera => Leaf,
        Leaf => {
            let warp = (s.water_warp != 0 && s.underwater != 0) as c_int;
            s.changed |= (s.warp != warp) as c_int;
            s.warp = warp;
            Warp
        }
        Warp if s.changed != 0 && s.warp != 0 => {
            s.warp_rect();
            Resize
        }
        Warp if s.changed != 0 => RestoreView,
        Warp | Resize | RestoreView => Transform,
        Transform => SaveBase,
        SaveBase => Sky,
        Sky => Indexes,
        Indexes => Reset,
        Reset => Setup,
        Setup | Done => Done,
    }
}

// Time out stalled connections on the host clock, never while precaching.
// The live plaque itself needs wall time: the host clock can be stationary
// for the entire duration of a blocking load.
#[no_mangle]
pub extern "C" fn SCR_FrameTimeout(disabled: c_int, in_tick: c_int, realtime: f64, since: f64) -> c_int {
    (disabled != 0 && in_tick == 0 && realtime - since > 25.0) as c_int
}

/// # Safety
/// If painting is due, `draw_start` must be writable for one double.
#[no_mangle]
pub unsafe extern "C" fn SCR_FrameDue(
    active: c_int, now: f64, start: f64, next: f64, draw_start: *mut f64,
) -> c_int {
    if active == 0 || now - start < 0.5 || now < next {
        return 0;
    }
    // SAFETY: only a due frame requires a destination.
    unsafe { draw_start.write(now) };
    1
}

/// # Safety
/// Provide disjoint writable counters. `drawn` and `frames` are initialized;
/// `cost` must also be initialized after the first completed frame.
#[no_mangle]
pub unsafe extern "C" fn SCR_FrameCompleted(
    now: f64, draw_start: f64, drawn: *mut f64, cost: *mut f64, frames: *mut c_int, next: *mut f64,
) {
    let elapsed = now - draw_start;
    // SAFETY: the counters belong to this load. Don't read an unseeded cost.
    let previous = unsafe { (*frames != 0).then(|| *cost) };
    let (average, deadline) = paint_budget(draw_start, elapsed, previous);
    // SAFETY: independent outputs, with only the running totals read back.
    unsafe {
        *drawn += elapsed;
        *frames = (*frames).wrapping_add(1);
        cost.write(average);
        next.write(deadline);
    }
}

#[forbid(unsafe_code)]
fn paint_budget(draw_start: f64, elapsed: f64, previous: Option<f64>) -> (f64, f64) {
    let cost = previous.map_or(elapsed, |old| 0.5 * (old + elapsed));
    // Budget 5% of the load for painting, at most ten times a second,
    // with a two-second ceiling so one stalled swap cannot freeze the clock.
    (cost, draw_start + (cost / 0.05).clamp(0.1, 2.0))
}

#[repr(i32)]
#[derive(Clone, Copy, PartialEq)]
pub enum Screen {
    Start, Minimized, Reset, Due, EndBatch, Ready, Live, BeginTime, Begin, BeginPost, Zoom,
    Refdef, BackBuffer, CheckCenter, Pages, ClearAll, ClearTop, SetupConsole, Unmap, ResetPick,
    Quake, Lock, View, Unlock, End3D, HiZ, Set2D, TileClear, MapOverlay, Overlay, DialogBar,
    DialogCanvas, DialogFade, Notify, Intermission, Backdrop, Fade, Loading, Blood, Crosshair,
    Ram, Net, Turtle, Pause, PointLabel, Center, Hud, Status, Demo, Canvas, SoftCenter, Info,
    Readouts, Fields, Stats, Default, Plaque, Console, Menu, Objectives, UnmapOverlay, Palette,
    EndPost, Screenshot, PresentTime, Present, Startup, Warmup, FrameDone, Restore, LiveMap,
    LiveLoading, LiveUnmap, LiveUpdate, UpdateAll, UpdateTop, UpdateView, Done,
}

#[repr(C)]
pub struct Display {
    gl: c_int,
    gles: c_int,
    fullscreen: c_int,
    blocked: c_int,
    skip: c_int,
    result: c_int,
    active: c_int,
    dedicated: c_int,
    initialized: c_int,
    console: c_int,
    live: c_int,
    startup: c_int,
    recalc: c_int,
    need_full: c_int,
    plaque: c_int,
    full: c_int,
    top: c_int,
    pages: c_int,
    intermission: c_int,
    dialog: c_int,
    loading: c_int,
    world: c_int,
    signed_on: c_int,
    crosshair: c_int,
    demo: c_int,
    fps: c_int,
    clock: c_int,
    speed: c_int,
    fields: c_int,
    shot: c_int,
    copy_all: c_int,
    copy_top: c_int,
}

#[forbid(unsafe_code)]
impl Display {
    fn ready(&self) -> bool {
        self.dedicated == 0 && self.initialized != 0 && self.console != 0
    }

    fn overlay(&self) -> Screen {
        use Screen::*;
        if self.dialog != 0 {
            DialogBar
        } else if self.intermission != 0 && self.live == 0 {
            Intermission
        } else if self.loading != 0 {
            if self.gl != 0 && (self.live != 0 || self.world == 0 || self.signed_on == 0) {
                Backdrop
            } else {
                Fade
            }
        } else if self.gl != 0 {
            // Never paint the HUD over the pre-game menu backdrop.
            if self.world != 0 && self.signed_on != 0 { Blood } else { Canvas }
        } else {
            self.hud()
        }
    }

    fn hud(&self) -> Screen {
        if self.crosshair != 0 && self.demo == 0 {
            Screen::Crosshair
        } else if self.gl == 0 && self.demo != 0 {
            Screen::Demo
        } else {
            Screen::Ram
        }
    }
}

/// # Safety
/// `previous` must be a valid screen operation. `screen` must point to the
/// current invocation's initialized, exclusive display cursor.
#[no_mangle]
pub unsafe extern "C" fn SCR_FrameNext(previous: Screen, screen: *mut Display) -> Screen {
    // SAFETY: never retain the cursor across a possible recursive repaint.
    screen_frame(previous, unsafe { &mut *screen })
}

#[forbid(unsafe_code)]
fn screen_frame(previous: Screen, s: &mut Display) -> Screen {
    use Screen::*;
    let gl = s.gl != 0;
    match previous {
        Start if s.blocked != 0 || (!gl && s.skip != 0) => Done,
        Start if !gl => Minimized,
        Minimized if s.result != 0 => Done,
        Start | Minimized => Reset,
        Reset if s.result != 0 => Due,
        Reset if !gl && s.active == 0 => EndBatch,
        Due if s.result == 0 => Done,
        Due => {
            s.live = 1;
            Ready
        }
        Reset | EndBatch => Ready,
        Ready if !s.ready() => Done,
        Ready if gl => Live,
        Ready if s.live != 0 => LiveMap,
        Ready => Zoom,
        Live if s.startup != 0 => BeginTime,
        Live | BeginTime => Begin,
        Begin => BeginPost,
        BeginPost => Zoom,
        Zoom if s.recalc != 0 => Refdef,
        Zoom | Refdef if !gl => BackBuffer,
        BackBuffer if s.need_full != 0 && s.plaque != 0 => CheckCenter,
        BackBuffer | CheckCenter => {
            if s.need_full != 0 && (s.plaque == 0 || s.result == 0) {
                s.full = 0;
            }
            let full = s.full;
            s.full = s.full.wrapping_add(1);
            if full >= s.pages {
                s.top = s.top.wrapping_add(1);
            }
            Pages
        }
        Pages if s.full <= s.pages => ClearAll,
        Pages if s.top <= s.pages => ClearTop,
        Pages => SetupConsole,
        Zoom | Refdef | ClearAll | ClearTop => SetupConsole,
        SetupConsole if !gl => Unmap,
        SetupConsole | Unmap => ResetPick,
        // A live loading frame can interrupt precaching. Only Quake's
        // fullscreen intermission has a 3D view beneath its overlay.
        ResetPick if s.live != 0 => End3D,
        ResetPick if s.fullscreen != 0 && s.intermission != 0 => Quake,
        Quake if s.result == 0 => if gl { End3D } else { MapOverlay },
        ResetPick | Quake => if gl { View } else { Lock },
        Lock => View,
        View if !gl => Unlock,
        Unlock => MapOverlay,
        View => End3D,
        End3D if s.gles == 0 && s.result == 0 => HiZ,
        End3D | HiZ => Set2D,
        Set2D => TileClear,
        TileClear | MapOverlay => Overlay,
        Overlay => s.overlay(),
        DialogBar => DialogCanvas,
        DialogCanvas => DialogFade,
        DialogFade => Notify,
        Backdrop | Fade => Loading,
        Blood => s.hud(),
        Crosshair => Ram,
        Ram => Net,
        Net => Turtle,
        Turtle => Pause,
        Pause if gl => PointLabel,
        Pause => Status,
        PointLabel => Center,
        Center => Hud,
        Hud if s.result == 0 => Status,
        Hud | Status => Demo,
        Demo => Canvas,
        Canvas if !gl => SoftCenter,
        Canvas | SoftCenter => Info,
        Info if s.fps != 0 || s.clock != 0 || s.speed != 0 || s.fields != 0 => Readouts,
        Readouts if s.fields != 0 => Fields,
        Info | Readouts | Fields => Stats,
        Stats if gl => Default,
        Stats | Default => Plaque,
        Plaque => Console,
        Console => Menu,
        Menu => Objectives,
        Notify | Intermission | Loading | Objectives if !gl => UnmapOverlay,
        Notify | Intermission | Loading | Objectives | UnmapOverlay => Palette,
        Palette if gl => EndPost,
        EndPost if s.shot != 0 => Screenshot,
        EndPost | Screenshot if s.startup != 0 => PresentTime,
        EndPost | Screenshot | PresentTime => Present,
        Present if s.startup != 0 && s.skip == 0 => Startup,
        Present | Startup if s.startup == 0 && s.skip == 0 => Warmup,
        Present | Startup | Warmup if s.live != 0 => FrameDone,
        Present | Startup | Warmup => Restore,
        FrameDone if gl => Restore,
        // The software loading plaque redraws only the retained buffer.
        LiveMap => LiveLoading,
        LiveLoading => LiveUnmap,
        LiveUnmap => LiveUpdate,
        LiveUpdate => FrameDone,
        Palette if s.copy_all != 0 => UpdateAll,
        Palette if s.copy_top != 0 => UpdateTop,
        Palette => UpdateView,
        Restore | FrameDone | UpdateAll | UpdateTop | UpdateView | Done => Done,
    }
}

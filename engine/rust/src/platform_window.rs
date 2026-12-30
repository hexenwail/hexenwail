// SPDX-License-Identifier: GPL-2.0-or-later
// SDL window policy from engine/h2shared/gl_vidsdl.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2004-2005 Steven Atkinson <stevenaaus@yahoo.com>
// Copyright (C) 2005-2016 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

//! SDL owns the handles. These transitions only inspect values and return
//! actions: in particular renderer recovery, cvar callbacks and errors run
//! after Rust returns. The two read-only queries (argv and SDL mode fields)
//! cannot enter engine callbacks. All objects are main-thread owned.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, CStr};

#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq, Eq, PartialOrd, Ord)]
pub struct Size {
    width: i32,
    height: i32,
}

const fn size(width: i32, height: i32) -> Size {
    Size { width, height }
}

#[forbid(unsafe_code)]
impl Size {
    fn valid(self) -> bool {
        self.width > 0 && self.height > 0
    }

    fn fits(self, bounds: Size) -> bool {
        self.width <= bounds.width && self.height <= bounds.height
    }

    fn scaled(self, width: i32) -> Size {
        size(width, (width as i64 * self.height as i64 / self.width as i64) as i32)
    }
}

const MIN: Size = size(320, 200); // genuine 320x200 is valid, even with a 240px drag floor
const VGA: Size = size(640, 480);
static STANDARD: [Size; 8] = [
    size(320, 240), size(400, 300), size(512, 384), VGA,
    size(800, 600), size(1024, 768), size(1280, 1024), size(1600, 1200),
];
const MAX: usize = 128;

#[repr(C)]
pub struct Window {
    modes: [Size; MAX + 1],
    maximum: Size,
    drawable: Size,
    adopted: Size,
    count: i32,
    num_standard: i32,
    enumerated: i32,
    user: i32,
    fallback: i32,
    current: i32,
    scaled: i32,
    browser: i32,
    offscreen: i32,
    force: i32,
}

#[forbid(unsafe_code)]
impl Window {
    fn list(&self) -> &[Size] {
        &self.modes[..self.count as usize]
    }

    fn running(&self) -> Size {
        self.modes[self.current as usize]
    }

    fn resolve(&mut self, requested: Size) -> i32 {
        if let Some(index) = self.list().iter().position(|&s| s == requested) {
            return index as i32;
        }
        if !MIN.fits(requested) || (self.force == 0 && !requested.fits(self.maximum)) {
            return -1;
        }
        // Reuse the same extra slot, even across successive vid_test calls.
        if self.user < 0 {
            self.user = self.count;
            self.count += 1;
            if self.enumerated == 0 {
                self.num_standard = self.count;
            }
        }
        self.modes[self.user as usize] = requested;
        self.user
    }

    fn request(&self, fullscreen: i32) -> Size {
        // Never archive the desktop in place of the windowed request (#645),
        // nor a subsequent unsaved drag in place of the adopted size (#1270).
        if fullscreen != 0 { self.running() } else { self.adopted }
    }
}

type ReadDisplay = unsafe extern "C" fn(i32, *mut Size, *mut f32);

/// # Safety
/// `read` must accept this display's index and only fill the two outputs,
/// without retaining their addresses or calling back into the engine.
unsafe fn display(read: ReadDisplay, i: i32) -> (Size, f32) {
    let (mut s, mut rate) = (Size::default(), 0.0);
    // SAFETY: both locals remain writable for the entire synchronous query.
    unsafe { read(i, &mut s, &mut rate) };
    (s, rate)
}

/// Append one SDL display, before sorting the union. No allocation or copy of
/// the SDL display table, which may contain many rates for the same size.
///
/// # Safety
/// `w` must be exclusive and still collecting modes. `read` must satisfy
/// `display` for indices in `0..count`, without accessing `w`.
#[no_mangle]
pub unsafe extern "C" fn hw_window_collect(w: &mut Window, count: i32, read: ReadDisplay) {
    // SAFETY: collect only queries this display's advertised indices.
    collect(w, count, |i| unsafe { display(read, i) });
}

#[forbid(unsafe_code)]
fn collect(w: &mut Window, count: i32, read: impl Fn(i32) -> (Size, f32)) {
    for i in 0..count {
        if w.count as usize == MAX { break; }
        let (s, _) = read(i);
        if MIN.fits(s) && !w.list().contains(&s) {
            w.modes[w.count as usize] = s;
            w.count += 1;
        }
    }
}

/// # Safety
/// `w` must be exclusive and `driver` null or a separate, live SDL C string.
#[no_mangle]
pub unsafe extern "C" fn hw_window_prepare(w: &mut Window, browser: i32, driver: *const c_char, force: i32) {
    // SAFETY: a non-null driver is readable through its terminator.
    let driver = if driver.is_null() { None } else { Some(unsafe { CStr::from_ptr(driver) }) };
    prepare_modes(w, browser, driver, force);
}

#[forbid(unsafe_code)]
fn prepare_modes(w: &mut Window, browser: i32, driver: Option<&CStr>, force: i32) {
    w.browser = browser;
    w.offscreen = (driver == Some(c"offscreen")) as i32;
    w.force = force;
    w.user = -1;
    w.enumerated = (w.count != 0) as i32;
    if w.enumerated == 0 {
        w.maximum = if w.offscreen != 0 { size(8192, 8192) } else { VGA };
        w.num_standard = if w.offscreen != 0 { STANDARD.len() as i32 } else { 4 };
        w.count = w.num_standard;
        w.modes[..w.count as usize].copy_from_slice(&STANDARD[..w.count as usize]);
    } else {
        // Historical limit is the last width/height pair, not per-axis maxima.
        w.modes[..w.count as usize].sort_unstable();
        w.maximum = w.modes[w.count as usize - 1];
        w.num_standard = STANDARD.iter().take_while(|s| s.fits(w.maximum)).count() as i32;
    }
    w.fallback = w.list().iter().position(|&s| s == VGA).map_or(w.count - 1, |i| i as i32);
}

#[no_mangle]
pub extern "C" fn hw_window_standard(w: &Window) -> *const Size {
    if w.enumerated == 0 { w.modes.as_ptr() } else { STANDARD.as_ptr() }
}

#[repr(C)]
pub struct Options {
    fs: i32,
    width: i32,
    height: i32,
    conwidth: i32,
    samples: i32,
    sync: i32,
    library: i32,
}

extern "C" { fn COM_CheckParm(name: *const c_char) -> i32; }

/// # Safety
/// Call on the main thread with the engine's immutable argv initialized.
#[no_mangle]
pub unsafe extern "C" fn hw_window_options(argc: i32) -> Options {
    // SAFETY: flag names are NUL-terminated and COM_CheckParm only reads argv.
    options(argc, |s| unsafe { COM_CheckParm(s.as_ptr()) })
}

#[forbid(unsafe_code)]
fn options(argc: i32, flag: impl Fn(&CStr) -> i32 + Copy) -> Options {
    let value = |i: i32| if i > 0 && i + 1 < argc { i + 1 } else { 0 };
    let library = [c"--gllibrary", c"-gllibrary", c"-g"].into_iter().map(flag).find(|&i| i != 0).unwrap_or(0);
    let fs = if flag(c"-fullscreen") != 0 || flag(c"-f") != 0 { 2 }
        else if flag(c"-borderless") != 0 { 1 }
        else if flag(c"-window") != 0 || flag(c"-w") != 0 { 0 }
        else { -1 };
    Options {
        fs,
        width: value(flag(c"-width")),
        height: value(flag(c"-height")),
        conwidth: value(flag(c"-conwidth")),
        samples: value(flag(c"-fsaa")),
        sync: (flag(c"-sync") != 0 || flag(c"-vsync") != 0) as i32,
        library: value(library),
    }
}

#[no_mangle]
pub extern "C" fn hw_window_desktop(w: &Window, fs: i32, configured: Size) -> i32 {
    if fs == 2 && w.enumerated == 0 { return -1; }
    (fs > 0 && configured == VGA) as i32
}

#[repr(C)]
pub struct Initial {
    requested: Size,
    mode: i32,
    unavailable: i32,
    track_width: i32,
}

#[no_mangle]
pub extern "C" fn hw_window_initial(w: &mut Window, args: &Options, configured: Size,
    width: i32, height: i32, conwidth: i32, default_mode: i32) -> Initial {
    if conwidth != configured.width { w.scaled = 1; }
    let requested = if args.width == 0 { configured } else {
        size(width, if args.height != 0 { height } else { width.wrapping_mul(3) / 4 })
    };
    let index = w.resolve(requested);
    let mode = if index < 0 { default_mode } else { index };
    Initial { requested, mode, unavailable: (index < 0) as i32,
        track_width: if w.scaled == 0 { w.modes[mode as usize].width } else { 0 } }
}

#[no_mangle]
pub extern "C" fn hw_window_width(w: &mut Window, width: i32, absolute: i32, ratio: f32) -> i32 {
    let resolved = if absolute > 0 { absolute } else if ratio > 0.0 { (width as f32 / ratio) as i32 } else { width };
    let value = resolved.clamp(MIN.width, width);
    if value != width { w.scaled = 1; }
    if absolute > 0 { value } else { 0 }
}

#[repr(C)]
#[derive(Default)]
pub struct Console {
    dimensions: Size,
    store_width: i32,
}

#[no_mangle]
pub extern "C" fn hw_window_console(w: &mut Window, mode: i32, logical: Size,
    fullscreen: i32, absolute: i32, ratio: f32) -> Console {
    let native = w.modes[mode as usize];
    let base = if w.browser == 0 && fullscreen == 0 && logical.valid() { logical } else { native };
    let mut plan = Console::default();
    let width = if absolute > 0 {
        if w.scaled == 0 {
            plan.store_width = native.width;
            return plan;
        }
        absolute
    } else if ratio > 0.0 {
        (base.width as f32 / ratio) as i32
    } else {
        w.scaled = 0;
        return plan;
    } & !7;
    let width = if width < MIN.width { MIN.width } else { width.min(base.width) };
    let canvas = base.scaled(width);
    if canvas.height < MIN.height || canvas.height > base.height {
        w.scaled = 0;
        if absolute > 0 { plan.store_width = native.width; }
    } else {
        plan.dimensions = canvas;
        w.scaled = (width != native.width) as i32;
    }
    plan
}

#[no_mangle]
pub extern "C" fn hw_window_step_width(w: &mut Window, dir: i32, con: i32, width: i32) -> Size {
    let mode = w.running();
    let next = (((con as f32 / width as f32 - dir as f32 * 0.05) * width as f32) as i32) & !7;
    let target = match dir {
        -1 => next.min(mode.width),
        1 => next.max(MIN.width),
        _ => return Size::default(),
    };
    let dimensions = mode.scaled(target);
    if dimensions.height < MIN.height { return Size::default(); }
    w.scaled = (target != mode.width) as i32;
    dimensions
}

#[no_mangle]
pub extern "C" fn hw_window_autoscale(w: &Window, initialized: i32) -> f32 {
    if initialized == 0 || w.current < 0 { return 0.0; }
    (w.drawable.width as f32 / 640.0).min(w.drawable.height as f32 / 480.0).max(1.0)
}

#[repr(C)]
pub struct Canvas {
    dimensions: Size,
    aspect: f32,
}

#[no_mangle]
pub extern "C" fn hw_window_canvas(con: Size, num: f32, den: f32) -> Canvas {
    let aspect = if num != 0.0 && den != 0.0 { (num / den).min(2.0).max(0.5) } else { 1.0 };
    let dimensions = if con.valid() {
        size(((con.width as f32 / aspect.max(1.0)) as i32).max(1),
            ((con.height as f32 * aspect.min(1.0)) as i32).max(1))
    } else { Size::default() };
    Canvas { dimensions, aspect }
}

#[no_mangle]
pub extern "C" fn hw_window_aspect(w: &Window, value: f32, desktop: Size) -> f32 {
    if value > 0.0 { return value; }
    if desktop.valid() && w.drawable.valid() {
        let par = (desktop.width as f32 / desktop.height as f32)
            / (w.drawable.width as f32 / w.drawable.height as f32);
        if (0.25..=4.0).contains(&par) { return par; }
    }
    1.0
}

#[no_mangle]
pub extern "C" fn hw_window_changed(internal: i32, setting: i32, initialized: i32, locked: i32) -> i32 {
    if internal != 0 || setting != 0 { 0 } else if initialized != 0 && locked == 0 { 2 } else { 1 }
}

#[repr(C)]
pub struct Mirror {
    fullscreen: i32,
    desktop: i32,
    config: i32,
}

fn config(fs: i32, desktop: i32) -> i32 {
    if fs == 0 { 0 } else if desktop != 0 { 1 } else { 2 }
}

#[no_mangle]
pub extern "C" fn hw_window_mirror(legacy: i32, value: i32, fs: i32, desktop: i32) -> Mirror {
    if legacy != 0 {
        Mirror { fullscreen: (value != 0) as i32, desktop: if value == 0 { -1 } else { (value == 1) as i32 }, config: -1 }
    } else {
        Mirror { fullscreen: -1, desktop: -1, config: config(fs, desktop) }
    }
}

#[no_mangle]
pub extern "C" fn hw_window_mode_valid(w: &Window, index: i32) -> i32 {
    (0..w.count).contains(&index) as i32
}

#[repr(C)]
pub struct Update {
    request: Size,
    mode: i32,
    fullscreen: i32,
    refresh: i32,
    changed: i32,
    warn: i32,
}

impl Update {
    fn none() -> Self {
        Self { request: Size::default(), mode: -1, fullscreen: -1, refresh: -1, changed: 0, warn: 0 }
    }
}

#[no_mangle]
pub extern "C" fn hw_window_sync(w: &Window, present: i32, fullscreen: i32, refresh: f32) -> Update {
    if present == 0 || w.current < 0 { return Update::none(); }
    Update { request: w.request(fullscreen), fullscreen, changed: 1,
        refresh: if refresh > 0.0 { (refresh + 0.5) as i32 } else { -1 }, ..Update::none() }
}

#[no_mangle]
pub extern "C" fn hw_window_adopt(w: &mut Window, mode: i32, fullscreen: i32, fs: i32,
    drawable: Size, logical: Size, refresh: f32) -> Update {
    w.current = mode;
    w.drawable = drawable;
    w.adopted = drawable;
    let mut update = hw_window_sync(w, 1, fullscreen, refresh);
    update.warn = (fullscreen == 0 && fs == 0 && logical != Size::default() && logical != w.running()) as i32;
    update.fullscreen = if fullscreen == 0 && fs != 0 { 0 } else { -1 };
    update
}

#[no_mangle]
pub extern "C" fn hw_window_reconcile(fs: i32, fullscreen: i32) -> i32 {
    if (fs != 0) != (fullscreen != 0) { fullscreen } else { -1 }
}

/// The compositor can deliver fullscreen before, after, or *without* a size
/// change. Reconcile its flag even if minimised or the two drawables match.
#[no_mangle]
pub extern "C" fn hw_window_resize(w: &mut Window, present: i32, setting: i32,
    fullscreen: i32, fs: i32, save: i32, drawable: Size, canvas: i32) -> Update {
    let mut update = Update::none();
    if present == 0 || (canvas == 0 && (w.current < 0 || setting != 0)) {
        update.changed = -1;
        return update;
    }
    if canvas == 0 { update.fullscreen = hw_window_reconcile(fs, fullscreen); }
    if !drawable.valid() || drawable == w.drawable { return update; }
    w.drawable = drawable;
    update.changed = 1;
    if canvas != 0 || (save != 0 && fullscreen == 0) {
        w.adopted = drawable;
        update.request = drawable;
        if canvas == 0 {
            update.mode = w.resolve(drawable);
            if update.mode >= 0 { w.current = update.mode; }
        }
    }
    update
}

#[no_mangle]
pub extern "C" fn hw_window_vsync(interval: i32, gpu: i32, success: i32) -> i32 {
    (interval == -1 && gpu == 0 && success == 0) as i32
}

/// # Safety
/// `driver` must be null or a live C string. The returned name may borrow it.
#[no_mangle]
pub unsafe extern "C" fn hw_window_driver(driver: *const c_char) -> *const c_char {
    if driver.is_null() { return c"(unknown)".as_ptr(); }
    // SAFETY: the non-null SDL name remains valid for this lookup.
    driver_name(unsafe { CStr::from_ptr(driver) }).as_ptr()
}

#[forbid(unsafe_code)]
fn driver_name(driver: &CStr) -> &CStr {
    match driver.to_bytes() {
        b"wayland" => c"Wayland", b"x11" => c"X11", b"windows" => c"Windows",
        b"cocoa" => c"Cocoa", b"kmsdrm" => c"KMSDRM", _ => driver,
    }
}

#[repr(C)]
pub enum Fullscreen { Ignore, Browser, Offscreen, Leave, Desktop, Exclusive }

#[no_mangle]
pub extern "C" fn hw_window_fullscreen(w: &Window, fs: i32, fullscreen: i32) -> Fullscreen {
    match fs {
        0 if fullscreen != 0 => Fullscreen::Leave,
        0 => Fullscreen::Ignore,
        _ if w.browser != 0 => Fullscreen::Browser,
        _ if w.offscreen != 0 => Fullscreen::Offscreen,
        1 => Fullscreen::Desktop,
        2 => Fullscreen::Exclusive,
        _ => Fullscreen::Ignore,
    }
}

/// # Safety
/// `read` must satisfy `display` for all indices in `0..count`.
#[no_mangle]
pub unsafe extern "C" fn hw_window_best(mode: Size, want: f32, count: i32, read: ReadDisplay) -> i32 {
    // SAFETY: best only queries this display's advertised indices.
    best(mode, want, count, |i| unsafe { display(read, i) })
}

#[forbid(unsafe_code)]
fn best(mode: Size, want: f32, count: i32, read: impl Fn(i32) -> (Size, f32)) -> i32 {
    let (mut best, mut delta) = (-1, 0.0);
    for i in 0..count {
        let (s, rate) = read(i);
        if s != mode { continue; }
        // SDL's first match is highest-refresh. Preserve ties and fractional rates.
        if want <= 0.0 { return i; }
        let distance = (rate - want).abs();
        if best < 0 || distance < delta { best = i; delta = distance; }
    }
    best
}

#[repr(C)]
pub struct Backend {
    gpu_available: i32,
    gpu_only: i32,
    gpu_requested: i32,
    gpu_tried: i32,
    named_library: i32,
    initialized: i32,
    gles: i32,
    borderless: i32,
    fullscreen: i32,
    x: i32,
    y: i32,
}

#[repr(C)]
pub struct Create {
    opengl: i32,
    borderless: i32,
    resizable: i32,
    center: i32,
    probe: i32,
    major: i32,
    minor: i32,
    minimum: Size,
}

#[no_mangle]
pub extern "C" fn hw_window_create(w: &Window, b: &Backend) -> Create {
    Create {
        opengl: (b.gpu_requested == 0) as i32,
        borderless: (b.borderless != 0 && b.fullscreen == 0) as i32,
        resizable: (w.browser == 0) as i32,
        center: (b.fullscreen != 0 || b.x < 0 || b.y < 0) as i32,
        probe: (b.gpu_available != 0 && b.initialized == 0 && b.gpu_tried == 0 && b.named_library == 0) as i32,
        major: if b.gles != 0 { 3 } else { 4 },
        minor: if b.gles != 0 { 0 } else { 3 },
        minimum: size(320, 240),
    }
}

#[repr(C)]
pub enum BackendResult { Ready, TryGl, TryGpu, NoGl, NoGpu, Neither }

/// A fallback destroys and recreates the window: GL and SDL_GPU must never
/// own the same window. Remember both failures to avoid a fallback cycle.
#[no_mangle]
pub extern "C" fn hw_window_backend(b: &mut Backend, success: i32, refused: i32) -> BackendResult {
    use BackendResult::*;
    if b.gpu_requested != 0 {
        b.gpu_requested = 0;
        b.gpu_tried = 1;
        if success != 0 { Ready } else if b.gpu_only != 0 { NoGpu }
        else if refused != 0 { Neither } else { TryGl }
    } else if refused != 0 {
        b.gpu_requested = 1;
        TryGpu
    } else if success == 0 { NoGl } else { Ready }
}

#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Stage {
    Start, Restart, Exit, Suspend, FreeGl, SavePosition, DropContext, DropDevice,
    DropCursors, DropWindow, StopVideo, InitVideo, OpenGl, Configure, Create,
    InitializeRenderer, RestoreRenderer, RestoreWorld, Resume, Done,
}

#[repr(C)]
pub struct Resources {
    window: i32,
    windowed: i32,
    context: i32,
    gpu: i32,
    video: i32,
    dynamic: i32,
    world: i32,
}

/// Advance one phase only after the preceding external operation completed.
/// The GL restart drops caches while the old context is current. A GPU
/// restart never enters this sequence; the device keeps its claimed window.
#[no_mangle]
pub extern "C" fn hw_window_stage(operation: Stage, previous: Stage, r: &Resources) -> Stage {
    use Stage::*;
    let mut step = previous;
    loop {
        step = match step {
            Start if r.video != 0 => InitVideo,
            Start => return InitVideo,
            Restart => return Suspend,
            Exit if r.window != 0 && r.windowed != 0 => return SavePosition,
            Exit => SavePosition,
            Suspend => return FreeGl,
            FreeGl | SavePosition if r.context != 0 => return DropContext,
            FreeGl | SavePosition => DropContext,
            DropContext if operation == Exit && r.gpu != 0 => return DropDevice,
            DropContext => DropDevice,
            DropDevice if operation == Exit => return DropCursors,
            DropDevice => DropCursors,
            DropCursors if r.window != 0 => return DropWindow,
            DropCursors => DropWindow,
            DropWindow => return StopVideo,
            StopVideo if operation == Exit => return Done,
            StopVideo => return InitVideo,
            InitVideo if r.dynamic != 0 && r.gpu == 0 => return OpenGl,
            InitVideo => OpenGl,
            OpenGl if operation == Start => return Configure,
            OpenGl | Configure => return Create,
            Create if operation == Start => return InitializeRenderer,
            Create => return RestoreRenderer,
            RestoreRenderer if r.world != 0 => return RestoreWorld,
            RestoreRenderer | RestoreWorld => return Resume,
            InitializeRenderer | Resume | Done => return Done,
        };
    }
}

#[repr(C)]
pub enum Restart { Locked, NoChange, Invalid, Sync, Recreate, InPlace, LeaveFirst }

#[repr(C)]
pub struct RestartPlan {
    mode: i32,
    set_mode: i32,
    action: Restart,
}

#[no_mangle]
pub extern "C" fn hw_window_restart(w: &mut Window, locked: i32, index: i32, requested: Size,
    present: i32, gpu: i32, fullscreen: i32) -> RestartPlan {
    use Restart::*;
    if locked != 0 { return RestartPlan { mode: -1, set_mode: 0, action: Locked }; }
    let same = w.list().get(index as usize) == Some(&requested);
    let mode = if same { index } else { w.resolve(requested) };
    let action = if mode < 0 { Invalid } else if present == 0 { Sync }
        else if gpu == 0 { Recreate } else if fullscreen != 0 { LeaveFirst } else { InPlace };
    RestartPlan { mode: if mode < 0 { w.current } else { mode }, set_mode: (!same) as i32, action }
}

#[repr(C)]
pub struct Snapshot {
    size: Size,
    mode: i32,
    fs: i32,
}

#[no_mangle]
pub extern "C" fn hw_window_test(w: &Window, locked: i32, changed: i32, fs: i32, old: &mut Snapshot) -> Restart {
    if locked != 0 { return Restart::Locked; }
    if changed == 0 { return Restart::NoChange; }
    // Save dimensions as well as index; the user slot may be replaced.
    *old = Snapshot { size: w.running(), mode: w.current, fs };
    Restart::Recreate
}

#[no_mangle]
pub extern "C" fn hw_window_confirm(w: &Window, fs: i32, old: &Snapshot) -> i32 {
    (fs != old.fs || old.size != w.running()) as i32
}

#[repr(C)]
pub struct Selection {
    mode: i32,
    fs: i32,
    samples: i32,
    aspect: i32,
}

#[repr(C)]
pub enum Toggle { None, Page, Adopt, Enter, Exit }

fn cycle(value: i32, count: i32) -> i32 {
    if value < 0 { count - 1 } else if value >= count { 0 } else { value }
}

#[no_mangle]
pub extern "C" fn hw_window_toggle(w: &Window, selection: &mut Selection, dir: i32,
    present: i32, fullscreen: i32, fs: i32, desktop: i32) -> Toggle {
    if w.browser != 0 { return if present != 0 { Toggle::Page } else { Toggle::None }; }
    if dir == 0 {
        // Alt+Enter ignores stale staged choices.
        if present == 0 { return Toggle::None; }
        selection.fs = (fullscreen == 0) as i32;
    } else {
        let direct = selection.fs == fs && fs != 2;
        selection.fs = cycle(selection.fs + dir, 3);
        if !direct || selection.fs == 2 || present == 0 { return Toggle::None; }
        let live = if hw_window_reconcile(fs, fullscreen) < 0 { fs } else { config(fullscreen, desktop) };
        if live == 2 || selection.fs == live { return Toggle::Adopt; }
    }
    if selection.fs != 0 { Toggle::Enter } else { Toggle::Exit }
}

#[no_mangle]
pub extern "C" fn hw_window_pending(w: &Window, s: &Selection, fs: i32, samples: i32) -> i32 {
    (s.fs != fs) as i32 | (((s.mode != w.current || s.samples != samples) as i32) << 1)
}

const ASPECTS: [(&CStr, i64, i64); 7] = [
    (c"All", 0, 0), (c"4:3", 4, 3), (c"5:4", 5, 4), (c"16:9", 16, 9),
    (c"16:10", 16, 10), (c"21:9", 21, 9), (c"32:9", 32, 9),
];

#[no_mangle]
pub extern "C" fn hw_window_aspect_name(index: i32) -> *const c_char {
    ASPECTS[index as usize].0.as_ptr()
}

#[no_mangle]
pub extern "C" fn hw_window_filter(w: &Window, s: &mut Selection, dir: i32, aspect: i32) {
    if aspect != 0 { s.aspect = cycle(s.aspect + dir, ASPECTS.len() as i32); }
    let (_, num, den) = ASPECTS[s.aspect as usize];
    let matches = |i: i32| {
        let m = w.modes[i as usize];
        num == 0 || (m.width as i64 * den - m.height as i64 * num).abs() <= m.height as i64
    };
    let up = || (s.mode + 1..w.count).find(|&i| matches(i));
    let down = || (0..s.mode).rev().find(|&i| matches(i));
    let next = if aspect != 0 {
        if matches(s.mode) { return; }
        up().or_else(down)
    } else if dir < 0 { down() } else { up() };
    if let Some(index) = next { s.mode = index; }
}

#[no_mangle]
pub extern "C" fn hw_window_samples(current: i32, maximum: i32, dir: i32) -> i32 {
    const STEPS: [i32; 6] = [0, 2, 4, 8, 16, 32];
    let index = |n| STEPS.iter().rposition(|&v| v <= n).unwrap_or(0) as i32;
    let max = index(maximum);
    STEPS[(index(current).min(max) + dir).clamp(0, max) as usize]
}

#[no_mangle]
pub extern "C" fn hw_window_step_sync(interval: i32, dir: i32) -> i32 {
    match (dir < 0, interval) {
        (true, 1) | (false, -1) => 0,
        (true, 0) | (false, 1) => -1,
        (true, _) | (false, 0) => 1,
        _ => 0,
    }
}

#[no_mangle]
pub extern "C" fn hw_window_cursor(current: i32, step: i32, enumerated: i32, apply: i32) -> i32 {
    let first = if enumerated != 0 { 0 } else { 2 };
    let next = current + step;
    match step {
        -1 if next < 0 => if apply != 0 { 9 } else { 6 },
        -1 if next == 7 => 6,
        -1 => next,
        1 if next >= 10 || (next >= 7 && apply == 0) => first,
        1 if next == 7 => 8,
        1 => next,
        _ => first,
    }
}

#[no_mangle]
pub extern "C" fn hw_window_mouse(enabled: i32, previous: i32, paused: i32) -> i32 {
    if paused >= 0 {
        if enabled == 0 { 0 } else if paused != 0 { -1 } else { 1 }
    } else if enabled == previous { 0 } else if enabled != 0 { 1 } else { -1 }
}

#[cfg(test)]
#[path = "../platform_window/tests/replay.rs"]
mod replay;

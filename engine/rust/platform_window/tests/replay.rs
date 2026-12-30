// SPDX-License-Identifier: GPL-2.0-or-later
// Modes and recovery cases from tools/platform_window/window.c.
// Copyright (C) 2026 Hexenwail contributors.
use super::*;
use std::fmt::Write;

fn advertised(i: i32) -> (Size, f32) {
    let (x, y, hz) = match i {
        0 => (1920, 1080, 60.),
        1 => (320, 199, 60.),
        2 => (640, 480, 60.),
        3 => (800, 600, 120.),
        4 => (800, 600, 90.),
        5 => (800, 600, 59.94),
        6 => (320, 200, 60.),
        7 => (1024, 768, 75.),
        8 => (1024, 768, 60.),
        9 => (1280, 1024, 90.),
        _ => (1920 + i, 1080, 60.),
    };
    (size(x, y), hz)
}
/// # Safety
/// Both outputs must be writable for the duration of this query.
unsafe extern "C" fn read(i: i32, s: *mut Size, r: *mut f32) {
    let (size, rate) = advertised(i);
    // SAFETY: the adapter supplies separate writable locals.
    unsafe { (*s, *r) = (size, rate) };
}
/// # Safety
/// Same outputs as `read`; the second display advertises three modes.
unsafe extern "C" fn second(i: i32, s: *mut Size, r: *mut f32) {
    let index = [3, 8, 9][i as usize];
    // SAFETY: forward the same two outputs to the first display's query.
    unsafe { read(index, s, r) };
}
fn prepare(driver: Option<&CStr>, n: i32, web: i32, force: i32) -> Window {
    let mut w: Window = unsafe { std::mem::zeroed() };
    unsafe {
        hw_window_collect(&mut w, n, read);
        if n > 3 {
            hw_window_collect(&mut w, 3, second);
        }
        hw_window_prepare(
            &mut w,
            web,
            driver.map_or(std::ptr::null(), CStr::as_ptr),
            force,
        );
    }
    w.current = w.fallback;
    w
}
#[test]
fn display_tables() {
    for web in [0, 1] {
        let mut got = String::new();
        for (d, n) in [
            (Some(c"offscreen"), 0),
            (Some(c"x11"), 0),
            (None, 2),
            (Some(c"wayland"), 150),
            (Some(c"windows"), 8),
        ] {
            let w = prepare(d, n, web, 0);
            write!(
                got,
                "default={} max={}x{}",
                w.fallback, w.maximum.width, w.maximum.height
            )
            .unwrap();
            for m in w.list() {
                write!(got, " {}x{}", m.width, m.height).unwrap();
            }
            got.push('\n');
        }
        assert_eq!(got, include_str!("fixtures/desktop.txt"));
    }
    for (hz, index) in [
        (0., 3),
        (60., 5),
        (75., 4),
        (90., 4),
        (105., 3),
        (144., 3),
        (59.94, 5),
    ] {
        assert_eq!(
            unsafe { hw_window_best(size(800, 600), hz, 10, read) },
            index
        );
    }
}
// Command-line data is immutable; COM_CheckParm returns the first matching
// argument, and the window code owns option precedence and missing values.
mod args {
    use super::*;
    /// # Safety
    /// `name` must point to a live C string.
    #[no_mangle]
    unsafe extern "C" fn COM_CheckParm(name: *const c_char) -> i32 {
        // SAFETY: the adapter passes a static option name.
        let key = unsafe { CStr::from_ptr(name) };
        [
            c"client",
            c"-window",
            c"-borderless",
            c"-f",
            c"-width",
            c"800",
            c"-g",
            c"short",
            c"-gllibrary",
            c"long",
            c"--gllibrary",
            c"override",
        ]
        .iter()
        .position(|&x| x == key)
        .unwrap_or(0) as i32
    }
}
#[test]
fn user_modes() {
    let args = unsafe { hw_window_options(12) };
    assert_eq!((args.fs, args.width, args.library), (2, 5, 11));
    let mut w = prepare(Some(c"x11"), 0, 0, 1);
    let fallback = w.fallback;
    let initial = hw_window_initial(&mut w, &args, VGA, 800, 0, 640, fallback);
    assert_eq!(initial.unavailable, 0);
    assert!(initial.requested == size(800, 600));
    w.current = initial.mode;
    let mut old = Snapshot {
        size: VGA,
        mode: 0,
        fs: 0,
    };
    assert!(matches!(
        hw_window_test(&w, 0, 1, 0, &mut old),
        Restart::Recreate
    ));
    assert_eq!(hw_window_confirm(&w, 0, &old), 0);
    let count = w.count;
    for width in 801..=910 {
        let plan = hw_window_restart(&mut w, 0, initial.mode, size(width, 600), 1, 1, 0);
        assert_eq!(plan.mode, initial.mode);
        assert_eq!(w.count, count);
        assert_eq!(hw_window_confirm(&w, 0, &old), 1);
    }
}
#[test]
fn sizing() {
    for web in [0, 1] {
        for fs in [0, 1] {
            let mut w = prepare(None, 8, web, 0);
            let mode = w.resolve(size(1920, 1080));
            w.current = mode;
            let logical = size(960, 540);
            let plan = hw_window_console(&mut w, mode, logical, fs, 0, 2.);
            assert!(
                plan.dimensions
                    == if web == 0 && fs == 0 {
                        size(480, 270)
                    } else {
                        logical
                    }
            );
            for (num, den, aspect) in [(5., 6., 5. / 6.), (9., 0., 1.), (1., 8., 0.5), (4., 1., 2.)]
            {
                assert_eq!(hw_window_canvas(logical, num, den).aspect, aspect);
            }
            for save in [0, 1] {
                for canvas in [0, 1] {
                    w.drawable = logical;
                    w.adopted = logical;
                    let resized = size(800, 600);
                    let unchanged = hw_window_resize(&mut w, 1, 0, fs, fs, save, logical, canvas);
                    assert_eq!((unchanged.fullscreen, unchanged.changed), (-1, 0));
                    let changed = hw_window_resize(&mut w, 1, 0, fs, 1 - fs, save, resized, canvas);
                    assert_eq!(changed.changed, 1);
                    assert_eq!(changed.fullscreen, if canvas == 0 { fs } else { -1 });
                    let adopted = canvas != 0 || save != 0 && fs == 0;
                    assert_eq!(w.adopted == resized, adopted);
                    assert_eq!(changed.request == resized, adopted);
                }
            }
        }
    }
}
#[test]
fn recovery() {
    use BackendResult::*;
    let w = prepare(None, 8, 0, 0);
    for named in [0, 1] {
        for only in [0, 1] {
            let mut b: Backend = unsafe { std::mem::zeroed() };
            b.named_library = named;
            b.gpu_only = only;
            b.gpu_available = 1;
            b.borderless = 1;
            let plan = hw_window_create(&w, &b);
            assert_eq!((plan.borderless, plan.probe), (1, 1 - named));
            assert!(matches!(hw_window_backend(&mut b, 0, 1), TryGpu));
            let failure = hw_window_backend(&mut b, 0, 0);
            assert!(matches!((failure, only), (NoGpu, 1) | (TryGl, 0)));
            assert_eq!(hw_window_create(&w, &b).probe, 0);
        }
    }
    for (v, next) in [(-1, 0), (0, 1), (1, -1)] {
        assert_eq!(hw_window_step_sync(v, 1), next);
        assert_eq!(hw_window_step_sync(next, -1), v);
    }
    for pair in [0, 2, 4, 8, 16, 32].windows(2) {
        assert_eq!(hw_window_samples(pair[0], 32, 1), pair[1]);
        assert_eq!(hw_window_samples(pair[1], 32, -1), pair[0]);
    }
    use Stage::*;
    let r = Resources {
        window: 1,
        windowed: 1,
        context: 1,
        gpu: 0,
        video: 1,
        dynamic: 1,
        world: 1,
    };
    let mut prev = Restart;
    for want in [
        Suspend,
        FreeGl,
        DropContext,
        DropWindow,
        StopVideo,
        InitVideo,
        OpenGl,
        Create,
        RestoreRenderer,
        RestoreWorld,
        Resume,
        Done,
    ] {
        prev = hw_window_stage(Restart, prev, &r);
        assert!(prev == want);
    }
}

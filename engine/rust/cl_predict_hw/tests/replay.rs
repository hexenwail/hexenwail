// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use super::ffi::*;
use super::*;
use std::mem::{size_of, zeroed};
use std::ptr;

const RECORDS: &str = include_str!("fixtures/prediction.txt");
const FNV: u64 = 14695981039346656037;
const WALK: Flags = Flags {
    dead: 0, crouched: 0, spectator: 0, movetype: 3, hasted: 1., teleported: 0,
};
const ZERO: Vec3 = [0.; 3];

// The native fixtures cover the complete command and predictor representations.
// Neither has padding: 128 entries of 21 words plus 30 words and one double.
const _: () = {
    assert!(size_of::<Command>() == 40);
    assert!(size_of::<State>() == 36);
    assert!(size_of::<Flags>() == 24);
    assert!(size_of::<Entry>() == 84);
    assert!(size_of::<Predictor>() == 128 * 84 + 120 + 8);
    assert!(size_of::<Replay>() == 84);
};

// Safety: call only for fully initialized objects with no padding or pointers.
unsafe fn digest<T>(h: u64, value: &T) -> u64 {
    std::slice::from_raw_parts(ptr::from_ref(value).cast::<u8>(), size_of::<T>())
        .iter().fold(h, |h, &b| (h ^ u64::from(b)).wrapping_mul(1099511628211))
}

fn hex(s: &str) -> u64 {
    u64::from_str_radix(s, 16).unwrap()
}

fn wire(cmd: Command) -> Command {
    let mut out = MaybeUninit::uninit();
    unsafe {
        let before = digest(FNV, &cmd);
        HWCL_PredWireCmd(&cmd, out.as_mut_ptr());
        assert_eq!(digest(FNV, &cmd), before);
        out.assume_init()
    }
}

#[test]
fn wire_grid() {
    let mut h = FNV;
    for i in -1024..=1024 {
        let angle = i as f32 * (360.0 / 65536.0) * 0.5;
        let cmd = wire(Command {
            angles: [angle, 360. + angle, -179.995], forward: i, side: -i, up: i / 2,
            buttons: i, impulse: i * 2, msec: i + 1, light: i & 255,
        });
        let msec = HWCL_FrameMsec(i as f64 * 0.0005);
        assert_eq!(cmd.forward, (i / 4).clamp(-128, 127) * 4);
        assert_eq!(msec, ((i + 1) / 2).clamp(1, 255));
        unsafe { h = digest(digest(h, &cmd), &msec) };
    }
    assert_eq!(RECORDS.lines().next().unwrap(), format!("wire 2049 {h:016x}"));
}

#[test]
fn selection_grid() {
    let center = [20., -5., 30.];
    let mut input: [Solid; 320] = unsafe { zeroed() };
    for (i, solid) in input.iter_mut().enumerate() {
        solid.absmin = std::array::from_fn(|k| ((319 - i) % (117 + k)) as f32 - 8.);
        solid.absmax = solid.absmin.map(|x| x + 16.);
    }
    let mut lines = RECORDS.lines().skip(1);
    for limit in [-1, 0, 1, 8, 63, 256, 320] {
        for radius in (0..=160).step_by(16) {
            let mut picks = [0xa5a5a5a5_u32 as i32; 320];
            let count = unsafe {
                HWCL_PredSelectSolids(input.as_ptr(), 320, &center, radius as f32, limit, picks.as_mut_ptr())
            };
            let h = unsafe { digest(FNV, &picks) };
            assert_eq!(lines.next().unwrap(), format!("select {limit} {radius} {count} {h:016x}"));
        }
    }
    for (i, solid) in input.iter().enumerate() {
        let min = std::array::from_fn(|k| ((319 - i) % (117 + k)) as f32 - 8.);
        assert_eq!(solid.absmin, min);
        assert_eq!(solid.absmax, min.map(|x| x + 16.));
    }
    unsafe {
        assert_eq!(HWCL_PredSelectSolids(ptr::null(), 0, &center, 1., 1, ptr::null_mut()), 0);
    }
}

#[test]
fn player_and_brush_bounds() {
    let mut s: Solid = unsafe { zeroed() };
    let origin = [1., 2., 3.];
    let mins = [-16., -16., -24.];
    let maxs = [16., 16., 32.];
    let crouch = [16.; 3];
    let model = ptr::from_ref(&origin).cast();
    for angles in [ZERO, [0., 35., 0.]] {
        s.set_brush(10, model, &origin, &angles, 40., mins, maxs);
        assert_eq!((s.info, s.model, s.origin, s.angles), (10, model, origin, angles));
        if angles == ZERO {
            assert_eq!((s.absmin, s.absmax), ([-15., -14., -21.], [17., 18., 35.]));
        } else {
            assert_eq!((s.absmin, s.absmax), ([-39., -38., -37.], [41., 42., 43.]));
        }
    }
    for (slot, flags, expected) in [(1, 0, 0), (2, 512, 0), (2, 1024, 1), (2, 0, 1)] {
        assert_eq!(s.set_player(slot, 1, flags, &origin, &mins, &maxs, &crouch), expected != 0);
        if expected != 0 {
            assert_eq!((s.info, s.model, s.angles), (3, ptr::null(), ZERO));
            assert_eq!(s.maxs, if flags == 0 { maxs } else { crouch });
            assert_eq!(s.absmax[2], if flags == 0 { 35. } else { 19. });
        }
    }
}

fn record_frame(p: &mut Predictor, frame: i32, now: f64) {
    let seq = frame * 3 + 2;
    if frame == 0 || frame == 280 {
        unsafe { HWCL_PredReset(p) };
    }
    if matches!(frame % 12, 6 | 7) {
        HWCL_PredChoke(p);
    } else {
        let cmd = wire(Command {
            angles: [-12.5, 179.99, 22.], forward: 7, side: -3,
            up: if frame % 4 == 0 { 5 } else { 0 }, buttons: frame % 8, impulse: frame,
            msec: [0, 1, 14, 49, 50, 51, 100, 101, 120, 255][frame as usize % 10], light: 200,
        });
        HWCL_PredRecord(p, seq, &cmd);
    }
    if frame < 2 || (100..=260).contains(&frame) {
        return;
    }
    let flags = Flags {
        dead: (frame % 79 == 0) as i32, crouched: frame & 1, spectator: (frame % 4 == 1) as i32,
        hasted: 1.25, teleported: (frame % 9 == 0) as i32, ..WALK
    };
    let origin = [if frame % 79 == 6 { 500. } else { (frame % 17) as f32 }, 0., 0.];
    let velocity = [0., frame as f32, 0.];
    let ack = seq - 15;
    if frame % 5 == 0 {
        HWCL_PredAck(p, ack - 3, &origin, &velocity, &flags, 2, now, 64.);
    }
    HWCL_PredAck(p, ack, &origin, &velocity, &flags, 2, now, 64.);
    if frame % 7 == 0 {
        assert_eq!(HWCL_PredAck(p, ack - 1, &velocity, &origin, &flags, 0, now, 64.), 0);
    }
}

// The same deterministic PlayerMove responses as session.h. An interrupted
// callback drops the cursor before its result can be committed to the ring.
fn run_frame(p: &mut Predictor, frame: i32, now: f64) -> i32 {
    let visible = frame % 43 != 4 && !matches!(frame % 41, 25 | 26);
    let mut result = Prediction { valid: 1, replayed: 1, ..Prediction::default() };
    let mut plan = start_frame(p, visible, frame % 39 != 5, &mut result);
    if plan.reach == 0. {
        assert_eq!((result.valid, result.replayed), (visible as i32, 0));
        return visible as i32; // Only the visible client takes the single-step fallback.
    }
    let mut calls = 0;
    let dt = match frame % 16 { 0 => 0., 1 => 0.30, _ => 0.014 };
    let tau = if frame % 11 == 0 { 0. } else { f64::from(0.1_f32) };
    let remainder = if frame % 23 == 0 { 0.115 } else { (frame % 15) as f64 * 0.001 };
    loop {
        if HWCL_PredAdvanceFrame(p, &mut plan, &mut result, now, remainder, dt, tau) == 0 {
            return calls + (result.replayed == 0) as i32;
        }
        assert_eq!(result.replayed, 0);
        calls += 1;
        if matches!(frame, 18 | 123) && calls == 3 {
            return calls;
        }
        let cmd = plan.replay.cmd;
        let s = &mut plan.replay.state;
        let forward = if p.ack_flags.dead != 0 { 0. } else { cmd.forward as f32 * p.ack_flags.hasted };
        s.velocity = [forward, cmd.side as f32, cmd.up as f32];
        for k in 0..3 {
            s.origin[k] += s.velocity[k] * cmd.msec as f32 * 0.001;
        }
        s.oldbuttons = cmd.buttons & 2;
        s.waterjumptime = s.waterjumptime * 0.75 + s.oldbuttons as f32;
        s.onground = (cmd.up == 0) as i32;
    }
}

#[test]
fn frame_history() {
    let mut p: Predictor = unsafe { zeroed() };
    let mut lines = RECORDS.lines().skip(1 + 77);
    let mut total = 0;
    for frame in 0..430 {
        let now = frame as f64 * 0.014;
        record_frame(&mut p, frame, now);
        let reach = HWCL_PredReach(&p);
        let calls = run_frame(&mut p, frame, now);
        let mut fields = lines.next().unwrap().split_whitespace();
        assert_eq!(fields.next(), Some("frame"));
        assert_eq!(fields.next().unwrap().parse::<i32>().unwrap(), frame);
        assert_eq!(fields.next().unwrap().parse::<f32>().unwrap(), reach, "frame {frame}");
        assert_eq!(fields.next().unwrap().parse::<i32>().unwrap(), calls, "frame {frame}");
        assert_eq!(hex(fields.next().unwrap()), unsafe { digest(FNV, &p) }, "frame {frame}");
        hex(fields.next().unwrap()); // Full callback and client snapshot checked by native.c.
        assert!(fields.next().is_none());
        total += calls;
    }
    assert!(lines.next().is_none());
    assert_eq!(total, 23483);
}

#[test]
fn split_and_hold() {
    let mut p: Predictor = unsafe { zeroed() };
    let mut r: Replay = unsafe { zeroed() };
    assert_eq!(unsafe { HWCL_PredBegin(&p, &mut r) }, -1);
    HWCL_PredAck(&mut p, 0, &ZERO, &ZERO, &WALK, 2, 0., 64.);
    for msec in 0..=255 {
        let cmd = Command { msec, impulse: 19, ..Command::default() };
        HWCL_PredRecord(&mut p, msec + 1, &cmd);
        assert_eq!(unsafe { HWCL_PredBegin(&p, &mut r) }, 1);
        let pieces = match msec { 0..=50 => 1, 51..=101 => 2, 102..=203 => 4, _ => 8 };
        for piece in 0..pieces {
            assert_eq!(HWCL_PredResume(&mut p, &mut r), 1);
            assert_eq!(r.cmd.msec, msec / pieces);
            assert_eq!(r.cmd.impulse, if piece == 0 { 19 } else { 0 });
        }
        assert_eq!(HWCL_PredResume(&mut p, &mut r), 0);
        HWCL_PredAck(&mut p, msec + 1, &ZERO, &ZERO, &WALK, 2, 0., 64.);
    }
    for remainder in [0.013, 0.001] {
        assert_eq!(unsafe { HWCL_PredBegin(&p, &mut r) }, 0);
        assert_eq!(HWCL_PredDrawStep(&mut p, &mut r, 0., remainder, 0., 0.), 1);
        assert_eq!((r.cmd.msec, r.cmd.impulse), (13, 0));
        r.state.origin[0] = 10.;
        assert_eq!(HWCL_PredDrawStep(&mut p, &mut r, 0., remainder, 0., 0.), 0);
        assert_eq!(p.ring[p.index(0)].after.origin, ZERO);
        HWCL_PredChoke(&mut p);
    }
}

#[test]
fn correction_and_clamp() {
    let mut p: Predictor = unsafe { zeroed() };
    let mut r: Replay = unsafe { zeroed() };
    HWCL_PredAck(&mut p, 0, &ZERO, &ZERO, &WALK, 2, 0., 64.);
    HWCL_PredRecord(&mut p, 1, &Command::default());
    assert_eq!(unsafe { HWCL_PredBegin(&p, &mut r) }, 1);
    assert_eq!(HWCL_PredResume(&mut p, &mut r), 1);
    assert_eq!(HWCL_PredResume(&mut p, &mut r), 0);
    // Repeated acks settle exactly once. A 2-unit miss is not a bad one.
    for (x, streak) in [(2., 0), (5., 1), (8., 2), (11., 0)] {
        assert_eq!(HWCL_PredAck(&mut p, 1, &[x, 0., 0.], &ZERO, &WALK, 0, 1., 64.), 1);
        assert_eq!((p.offset[0], p.bad_streak), (-x, streak));
    }
    assert_eq!(HWCL_PredDrawStep(&mut p, &mut r, 1.499, 0., 0., 0.1), -1);
    assert_eq!(p.offset, ZERO);
    assert_eq!(unsafe { HWCL_PredBegin(&p, &mut r) }, 0);
    assert_eq!(HWCL_PredDrawStep(&mut p, &mut r, 1.5, 0., 0., 0.1), 0);
    HWCL_PredAck(&mut p, 1, &[75., 0., 0.], &ZERO, &WALK, 0, 2., 64.);
    assert_eq!(p.offset[0], -64.);
    assert_eq!(unsafe { HWCL_PredBegin(&p, &mut r) }, 0);
    assert_eq!(HWCL_PredDrawStep(&mut p, &mut r, 2., 0., 0., 0.1), 0);
    assert_eq!(r.state.origin[0], 11.);
    HWCL_PredAck(&mut p, 1, &[76., 0., 0.], &ZERO, &WALK, 0, 2., 64.);
    assert_eq!(p.offset, ZERO);
}

#[test]
fn fallback_uses_current_flags_and_unquantized_input() {
    let step = prepare_single(
        &[4., 5., 6.], &ZERO, 2, &WALK, 10., 10., &ZERO,
        513.75, -7.875, 0., 3, 17, 231, 0.014,
    );
    assert_eq!(step.flags.teleported, 0);
    assert_eq!((step.cmd.forward, step.cmd.side, step.cmd.msec), (513, -7, 14));
    assert_eq!((step.cmd.buttons, step.cmd.impulse, step.cmd.light), (3, 17, 231));
    let seed = step.state;
    assert_eq!(seed.origin, [4., 5., 6.]);
    assert_eq!((seed.velocity, seed.oldbuttons, seed.onground, seed.waterjumptime), (ZERO, 2, 0, 0.));
}

#[test]
fn replay_keeps_single_step_buttons() {
    let mut result = Prediction::default();
    let mut state = State { oldbuttons: 2, ..State::default() };
    result.commit(&state, None);
    state.oldbuttons = 0;
    state.origin[0] = 42.;
    result.commit(&state, Some((0, 7)));
    assert_eq!((result.valid, result.replayed, result.oldbuttons), (1, 1, 2));
    assert_eq!(result.origin[0], 42.);
    let mut p: Predictor = unsafe { zeroed() };
    let plan = start_frame(&mut p, true, true, &mut result);
    assert_eq!((plan.replay.remaining, plan.reach), (-1, 256.));
    // An interrupted replay must not discard the last committed position.
    assert_eq!((result.valid, result.replayed, result.origin[0]), (1, 0, 42.));
    result.commit(&state, None);
    assert_eq!((result.oldbuttons, result.ran, result.part), (0, 0, 7));
}

#[test]
fn replay_window_after_wrap() {
    let mut p: Predictor = unsafe { zeroed() };
    let mut result = Prediction::default();
    HWCL_PredAck(&mut p, 0, &ZERO, &ZERO, &WALK, 0, 0., 64.);
    let end = RING as i32 + 1;
    for sequence in 1..=end {
        // Hold attack and crouch throughout; release jump on the last move.
        let buttons = if sequence == end { 5 } else { 7 };
        p.record(sequence, Command { msec: 10, buttons, ..Command::default() });
    }
    let lost = start_frame(&mut p, true, true, &mut result);
    assert_eq!((lost.replay.remaining, lost.reach), (-1, 256. + RING as f32 * 10.));
    for (ack, remaining, jump) in [(end - 2, 2, 2), (end, 0, 0)] {
        HWCL_PredAck(&mut p, ack, &ZERO, &ZERO, &WALK, 0, 1., 64.);
        let plan = start_frame(&mut p, true, true, &mut result);
        assert_eq!(plan.replay.remaining, remaining);
        assert_eq!(plan.replay.state.oldbuttons, jump);
        assert_eq!(plan.reach, 256. + remaining as f32 * 10.);
    }
}

#[test]
fn publish_only_after_partial_step_returns() {
    let mut p: Predictor = unsafe { zeroed() };
    let mut result = Prediction { valid: 1, origin: [42.; 3], ..Prediction::default() };
    HWCL_PredAck(&mut p, 0, &ZERO, &ZERO, &WALK, 0, 0., 64.);
    p.record(1, Command { msec: 14, ..Command::default() });
    let mut plan = start_frame(&mut p, true, true, &mut result);
    for x in [1., 2.] {
        assert_eq!(HWCL_PredAdvanceFrame(&mut p, &mut plan, &mut result, 1., 0.007, 0., 0.), 1);
        assert_eq!((result.replayed, result.origin[0]), (0, 42.));
        plan.replay.state.origin[0] = x;
    }
    assert_eq!(HWCL_PredAdvanceFrame(&mut p, &mut plan, &mut result, 1., 0.007, 0., 0.), 0);
    assert_eq!((result.replayed, result.origin[0], result.ran, result.part), (1, 2., 1, 7));

    p.clamp_until = 2.;
    let mut plan = start_frame(&mut p, true, true, &mut result);
    assert_eq!(HWCL_PredAdvanceFrame(&mut p, &mut plan, &mut result, 1., 0., 0., 0.), 1);
    plan.replay.state.origin[0] = 99.;
    assert_eq!(HWCL_PredAdvanceFrame(&mut p, &mut plan, &mut result, 1., 0., 0., 0.), 0);
    assert_eq!((result.replayed, result.origin[0]), (0, 2.));
}

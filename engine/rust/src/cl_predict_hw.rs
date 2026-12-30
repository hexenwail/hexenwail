// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// HexenWorld integrated client only. The connection owns storage for one
// predictor. Rust owns all transitions; C reads the trace fields and supplies
// the target's world, player hulls and PlayerMove. A replay cursor lives on the
// C stack for just one frame. Each step returns to C before entering pmove:
// an engine error can abandon the cursor without unwinding through Rust.

use core::ffi::{c_int, c_void};
use core::mem::MaybeUninit;

type Vec3 = [f32; 3];
const RING: usize = 128;
const MAX_SOLIDS: usize = 256;
// HWCL_PredBuildSolids uses one candidate array for players and brushes.
const MAX_CANDIDATES: c_int = 768;

extern "C" {
    fn sqrt(x: f64) -> f64;
    #[link_name = "exp"]
    fn c_exp(x: f64) -> f64;
}

fn exp(x: f64) -> f64 {
    // SAFETY: libm's scalar exponential accepts every double.
    unsafe { c_exp(x) }
}

fn length([x, y, z]: Vec3) -> f64 {
    // VectorLength adds the products in float before promoting to double.
    // SAFETY: libm takes and returns only scalar values.
    unsafe { sqrt(f64::from(x * x + y * y + z * z)) }
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Command {
    angles: Vec3,
    forward: c_int,
    side: c_int,
    up: c_int,
    buttons: c_int,
    impulse: c_int,
    msec: c_int,
    light: c_int,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Backups {
    oldest: Command,
    previous: Command,
}

#[repr(C)]
pub struct MoveHistory {
    backups: Backups,
    ready: c_int,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct State {
    origin: Vec3,
    velocity: Vec3,
    onground: c_int,
    oldbuttons: c_int,
    waterjumptime: f32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Flags {
    dead: c_int,
    crouched: c_int,
    spectator: c_int,
    movetype: c_int,
    hasted: f32,
    teleported: c_int,
}

#[repr(C)]
struct Entry {
    sequence: c_int,
    cmd: Command,
    predicted: c_int,
    after: State,
}

#[repr(C)]
pub struct Predictor {
    ring: [Entry; RING],
    head: c_int,
    count: c_int,
    overflowed: c_int,
    have_ack: c_int,
    ack: c_int,
    ack_state: State,
    ack_flags: Flags,
    offset: Vec3,
    error_valid: c_int,
    error: Vec3,
    choked: c_int,
    held_partial_msec: c_int,
    bad_streak: c_int,
    clamp_until: f64,
}

#[forbid(unsafe_code)]
impl Predictor {
    // Only sent moves enter the ring. A packet can spend a sequence without
    // carrying a move, so index by age in send order, not sequence % RING.
    fn index(&self, age: c_int) -> usize {
        (self.head as usize + RING - 1 - age as usize) % RING
    }

    fn unacked(&self, ack: c_int) -> c_int {
        (0..self.count)
            .find(|&age| self.ring[self.index(age)].sequence <= ack)
            .unwrap_or(self.count)
    }

    fn record(&mut self, sequence: c_int, cmd: Command) {
        let slot = &mut self.ring[self.head as usize];
        slot.sequence = sequence;
        slot.cmd = cmd;
        slot.predicted = 0;
        self.choked = 0;
        self.head = (self.head + 1) % RING as c_int;
        if self.count == RING as c_int {
            self.overflowed = 1;
        } else {
            self.count += 1;
        }
    }

    fn reconcile(&mut self, age: c_int, origin: Vec3, velocity: Vec3, oldbuttons: c_int) {
        self.error_valid = 0;
        self.ack_state.waterjumptime = 0.0;
        if age == self.count {
            self.ack_state.oldbuttons = oldbuttons;
            return;
        }
        let index = self.index(age);
        let last = &mut self.ring[index];
        if last.predicted == 0 {
            self.ack_state.oldbuttons = last.cmd.buttons & 2;
            return;
        }

        // The server never transmits the jump latch or water-jump timer.
        self.ack_state = last.after;
        self.error_valid = 1;
        self.error = core::array::from_fn(|k| last.after.origin[k] - origin[k]);
        last.after.origin = origin;
        last.after.velocity = velocity;
        // Another ack can arrive before a replay. Settle both this command
        // and all later predictions, or the same error is measured twice.
        for newer in 0..age {
            let index = self.index(newer);
            let entry = &mut self.ring[index];
            if entry.predicted != 0 {
                for k in 0..3 {
                    entry.after.origin[k] -= self.error[k];
                }
            }
        }
    }

    fn correction(&mut self, respawned: bool, now: f64, snap: f64) {
        if self.error_valid == 0 {
            self.offset = [0.0; 3];
            return;
        }
        let error = length(self.error);
        // Repeated misses beyond wire rounding indicate a solid the client
        // doesn't know about. Continue measuring, but stand down for 500 ms.
        self.bad_streak = if error > 2.0 { self.bad_streak + 1 } else { 0 };
        if self.bad_streak >= 3 {
            self.bad_streak = 0;
            self.clamp_until = now + 0.5;
        }
        if respawned || error > snap {
            self.offset = [0.0; 3];
            return;
        }
        for k in 0..3 {
            self.offset[k] += self.error[k];
        }
        if length(self.offset) > snap {
            self.offset = [0.0; 3];
        }
    }

    fn decay(&mut self, dt: f64, tau: f64) {
        if tau <= 0.0 {
            self.offset = [0.0; 3];
            return;
        }
        if dt <= 0.0 {
            return;
        }
        let k = exp(-dt / tau) as f32;
        for value in &mut self.offset {
            *value *= k;
        }
        if length(self.offset) < f64::from(0.01_f32) {
            self.offset = [0.0; 3];
        }
    }
}

#[repr(C)]
pub struct Replay {
    state: State,
    cmd: Command,
    remaining: c_int,
    pieces: c_int,
}

#[forbid(unsafe_code)]
impl Replay {
    fn command(&mut self, mut cmd: Command) {
        // SV_RunCmd splits both halves identically, losing odd milliseconds
        // on each split. Only the first leaf may carry the impulse.
        self.pieces = 1;
        while cmd.msec > 50 {
            cmd.msec /= 2;
            self.pieces *= 2;
        }
        self.cmd = cmd;
    }

    fn next(&mut self, p: &mut Predictor) -> bool {
        if self.pieces > 0 {
            self.pieces -= 1;
            if self.pieces > 0 {
                self.cmd.impulse = 0;
                return true;
            }
            if self.remaining >= 0 {
                let index = p.index(self.remaining);
                p.ring[index].after = self.state;
                p.ring[index].predicted = 1;
            }
        } else if self.remaining < 0 && p.count != 0 && p.held_partial_msec > 0 {
            let mut cmd = p.ring[p.index(0)].cmd;
            cmd.msec = p.held_partial_msec;
            cmd.impulse = 0;
            self.command(cmd);
            return true;
        }
        if self.remaining <= 0 {
            return false;
        }
        self.remaining -= 1;
        self.command(p.ring[p.index(self.remaining)].cmd);
        true
    }

    fn partial(&mut self, p: &mut Predictor, remainder: f64) {
        // After a choked tick the replay base hasn't advanced: don't step
        // backwards to the new tick boundary. Never commit a partial step.
        if p.choked == 0 {
            p.held_partial_msec = milliseconds(remainder);
        }
        self.remaining = -1;
    }
}

fn milliseconds(seconds: f64) -> c_int {
    (seconds * 1000.0 + 0.5) as c_int
}

#[no_mangle]
pub extern "C" fn HWCL_FrameMsec(seconds: f64) -> c_int {
    milliseconds(seconds).clamp(1, 255)
}

fn move_byte(value: c_int) -> c_int {
    value.clamp(-512, 508) / 4
}

#[forbid(unsafe_code)]
impl Command {
    // Keep the *decoded* command in the ring. MSG_ReadAngle16 sign extends
    // its short; moves are signed chars in units of four.
    fn wire(self) -> Self {
        Command {
            angles: self.angles.map(|a| crate::msg_io::angle16(a) as i16 as f32 * (360.0 / 65536.0)),
            forward: move_byte(self.forward) * 4,
            side: move_byte(self.side) * 4,
            up: move_byte(self.up) * 4,
            buttons: self.buttons & 255,
            impulse: self.impulse & 255,
            msec: self.msec & 255,
            light: self.light,
        }
    }
}

#[repr(C)]
pub struct Solid {
    info: c_int,
    model: *const c_void,
    origin: Vec3,
    angles: Vec3,
    mins: Vec3,
    maxs: Vec3,
    absmin: Vec3,
    absmax: Vec3,
}

#[forbid(unsafe_code)]
impl Solid {
    fn bounds(&mut self, mins: Vec3, maxs: Vec3) {
        for k in 0..3 {
            self.absmin[k] = self.origin[k] + mins[k];
            self.absmax[k] = self.origin[k] + maxs[k];
        }
    }

    fn distance(&self, center: Vec3, reach: f32) -> Option<f32> {
        let mut distance = 0.0;
        for (k, c) in center.into_iter().enumerate() {
            let (min, max) = (self.absmin[k], self.absmax[k]);
            if min > c + reach || max < c - reach {
                return None;
            }
            let gap = if min > c { min - c } else if max < c { c - max } else { 0.0 };
            distance += gap * gap;
        }
        Some(distance)
    }
}

#[forbid(unsafe_code)]
fn select(solids: &[Solid], center: Vec3, reach: f32, out: &mut [MaybeUninit<c_int>]) -> usize {
    let mut dist = [0.0; MAX_SOLIDS];
    let mut count = 0;
    for (i, solid) in solids.iter().enumerate() {
        let Some(d) = solid.distance(center, reach) else { continue };
        // Stable nearest-first order, including ties at the capacity limit.
        let mut j = count;
        while j > 0 && dist[j - 1] > d {
            if j < out.len() {
                dist[j] = dist[j - 1];
                out[j] = out[j - 1];
            }
            j -= 1;
        }
        if j < out.len() {
            dist[j] = d;
            out[j].write(i as c_int);
            count = (count + 1).min(out.len());
        }
    }
    count
}

// Only fixed-layout POD crosses the boundary. There are no borrowed pointers
// in a predictor or replay. The opaque model pointers in C's candidate list
// are only passed back; Rust never accesses the engine's qmodel_t.
mod ffi {
    use super::*;

    // Single-step prediction uses the unquantized move. Only the wire
    // writer and the replay ring reduce it to signed four-unit steps.
    #[no_mangle]
    pub extern "C" fn HWCL_BuildMove(
        angles: &Vec3, forward: f32, side: f32, up: f32,
        buttons: c_int, impulse: c_int, light: c_int, seconds: f64,
    ) -> Command {
        Command {
            angles: *angles,
            forward: forward as c_int,
            side: side as c_int,
            up: up as c_int,
            buttons,
            impulse,
            light,
            msec: HWCL_FrameMsec(seconds),
        }
    }

    // Normalize only the snapshot. The inventory retains the wire value,
    // and a later prediction step may be past the teleport deadline.
    #[no_mangle]
    pub extern "C" fn HWCL_PredFlags(local: &Flags, now: f64, teleport_until: f64) -> Flags {
        Flags {
            hasted: if local.hasted > 0.0 { local.hasted } else { 1.0 },
            teleported: (now < teleport_until) as c_int,
            ..*local
        }
    }

    // The server replays n-2 then n-1 on loss. Seed both from the first
    // move and never repeat a one-shot impulse in either backup.
    #[no_mangle]
    pub extern "C" fn HWCL_MoveBackups(history: &mut MoveHistory, current: &Command) -> Backups {
        let next = Command { impulse: 0, ..*current };
        let backups = if history.ready != 0 {
            history.backups
        } else {
            history.ready = 1;
            Backups { oldest: next, previous: next }
        };
        history.backups = Backups { oldest: backups.previous, previous: next };
        backups
    }

    /// # Safety
    /// `p` must be aligned and exclusively writable for one predictor.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredReset(p: *mut Predictor) {
        // SAFETY: zero initializes every numeric field, including unused ring slots.
        unsafe { p.write_bytes(0, 1) };
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredChoke(p: &mut Predictor) {
        p.choked = 1;
    }

    /// # Safety
    /// Supply a live, exclusive MSG output buffer disjoint from `cmd`, valid
    /// for successive byte/short reservations per `MSG_WriteChar`.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_WriteUsercmd(
        buf: *mut crate::sizebuf::SizeBufC, cmd: &Command, long_msg: c_int,
    ) {
        let movement = [cmd.forward, cmd.side, cmd.up];
        let controls = [cmd.buttons, cmd.impulse, cmd.msec];
        let light = (long_msg != 0).then_some(cmd.light);
        // SAFETY: the caller owns the output; move_byte is pure and no
        // command field aliases the descriptor or its backing store.
        unsafe { crate::msg_io::write_hw_usercmd(buf, &cmd.angles, movement, controls, light, move_byte) };
    }

    /// # Safety
    /// `cmd` must be readable and `out` writable for one aligned command.
    /// In-place conversion is allowed.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredWireCmd(cmd: *const Command, out: *mut Command) {
        // SAFETY: copy the input before writing even when both pointers coincide.
        let wire = unsafe { cmd.read() }.wire();
        // SAFETY: the output is exclusive and need not be initialized.
        unsafe { out.write(wire) };
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredRecord(p: &mut Predictor, sequence: c_int, cmd: &Command) {
        p.record(sequence, *cmd);
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredAck(
        p: &mut Predictor, ack: c_int, origin: &Vec3, velocity: &Vec3, flags: &Flags,
        oldbuttons: c_int, now: f64, snap: f32,
    ) -> c_int {
        if p.have_ack != 0 && ack < p.ack {
            return 0;
        }
        let respawned = p.have_ack != 0 && p.ack_flags.dead != flags.dead;
        p.reconcile(p.unacked(ack), *origin, *velocity, oldbuttons);
        p.correction(respawned, now, f64::from(snap));
        p.have_ack = 1;
        p.ack = ack;
        p.ack_state.origin = *origin;
        p.ack_state.velocity = *velocity;
        p.ack_flags = *flags;
        p.error_valid
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredFrameReady(
        p: &mut Predictor, visible: c_int, enabled: c_int, valid: &mut c_int,
    ) -> c_int {
        if visible == 0 {
            *valid = 0;
        }
        if visible == 0 || enabled == 0 {
            p.offset = [0.0; 3];
            return 0;
        }
        1
    }

    /// # Safety
    /// On success `replay` must be aligned, writable for one cursor and
    /// disjoint from `p`. Resume it only against this predictor.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredBegin(p: &Predictor, replay: *mut Replay) -> c_int {
        if p.have_ack == 0 {
            return -1;
        }
        let remaining = p.unacked(p.ack);
        if remaining == p.count && p.overflowed != 0 {
            return -1;
        }
        let cursor = Replay {
            state: p.ack_state,
            cmd: Command::default(),
            remaining,
            pieces: 0,
        };
        // SAFETY: initialize the caller's entire cursor only on success.
        unsafe { replay.write(cursor) };
        remaining
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredResume(p: &mut Predictor, replay: &mut Replay) -> c_int {
        replay.next(p) as c_int
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredStartDraw(
        p: &mut Predictor, replay: &mut Replay, now: f64, remainder: f64,
    ) -> c_int {
        // The replay must have run even during stand-down: each subsequent
        // ack needs its prediction in order to decide whether to extend it.
        if now < p.clamp_until {
            p.offset = [0.0; 3];
            return 0;
        }
        replay.partial(p, remainder);
        1
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredFinishDraw(p: &mut Predictor, replay: &mut Replay, dt: f64, tau: f64) {
        p.decay(dt, tau);
        for k in 0..3 {
            replay.state.origin[k] += p.offset[k];
        }
    }

    /// # Safety
    /// `out` must be aligned and exclusively writable for one State,
    /// disjoint from the input vectors.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredSingleSeed(
        origin: &Vec3, velocity: &Vec3, oldbuttons: c_int, out: *mut State,
    ) {
        let seed = State { origin: *origin, velocity: *velocity, oldbuttons, ..State::default() };
        // SAFETY: the caller provides unaliased storage for the whole seed.
        unsafe { out.write(seed) };
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredReach(p: &Predictor) -> f32 {
        // AddLinksToPmove's 256-unit box plus 1000 units/s of unacked input.
        let mut msec = 0;
        for age in 0..p.count {
            let entry = &p.ring[p.index(age)];
            if p.have_ack != 0 && entry.sequence <= p.ack {
                break;
            }
            msec += entry.cmd.msec;
        }
        256.0 + msec as f32
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredBrush(
        out: &mut Solid, info: c_int, model: *const c_void, origin: &Vec3, angles: &Vec3,
        radius: f32, mins: &Vec3, maxs: &Vec3,
    ) {
        out.info = info;
        out.model = model;
        out.origin = *origin;
        out.angles = *angles;
        out.mins = [0.0; 3];
        out.maxs = [0.0; 3];
        if *angles != [0.0; 3] {
            out.bounds([-radius; 3], [radius; 3]);
        } else {
            out.bounds(*mins, *maxs);
        }
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredPlayer(
        out: &mut Solid, slot: c_int, local: c_int, flags: c_int, origin: &Vec3,
        mins: &Vec3, maxs: &Vec3, crouch: &Vec3,
    ) -> c_int {
        if slot == local || flags & (1 << 9) != 0 {
            return 0;
        }
        out.info = slot + 1;
        out.model = core::ptr::null();
        out.origin = *origin;
        out.angles = [0.0; 3];
        out.mins = *mins;
        out.maxs = if flags & (1 << 10) != 0 { *crouch } else { *maxs };
        out.bounds(out.mins, out.maxs);
        1
    }

    /// # Safety
    /// For positive counts, `solids` covers `n` initialized candidates
    /// (at most HWCL_MAX_ENTITIES). `out` must be aligned, exclusive and
    /// disjoint from the inputs for min(n, max, MAX_SOLIDS) indices.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredSelectSolids(
        solids: *const Solid, n: c_int, center: &Vec3, reach: f32, max: c_int, out: *mut c_int,
    ) -> c_int {
        if !(1..=MAX_CANDIDATES).contains(&n) || max <= 0 {
            return 0;
        }
        // SAFETY: the checked candidate prefix is initialized and read-only.
        let solids = unsafe { core::slice::from_raw_parts(solids, n as usize) };
        let cap = (max as usize).min(MAX_SOLIDS).min(solids.len());
        // SAFETY: cap fits both the caller's scratch storage and our distance
        // array. The indices can be uninitialized until selected.
        let out = unsafe { core::slice::from_raw_parts_mut(out.cast::<MaybeUninit<c_int>>(), cap) };
        select(solids, *center, reach, out) as c_int
    }
}

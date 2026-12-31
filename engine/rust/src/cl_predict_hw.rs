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
const MOVETYPE_WALK: c_int = 3;
// Candidate input cannot exceed the HW packet table.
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
    presses: c_int,
    impulse: c_int,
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
#[derive(Default)]
pub struct Prediction {
    pub(crate) origin: Vec3,
    pub(crate) velocity: Vec3,
    pub(crate) onground: c_int,
    oldbuttons: c_int,
    pub(crate) valid: c_int,
    replayed: c_int,
    ran: c_int,
    part: c_int,
}

impl Prediction {
    // A replay with zero unacknowledged commands is still a replay.
    // Only single steps update buttons; replay owns its command ring.
    pub(crate) fn commit(&mut self, state: &State, replay: Option<(c_int, c_int)>) {
        self.origin = state.origin;
        self.velocity = state.velocity;
        self.onground = state.onground;
        self.valid = 1;
        self.replayed = replay.is_some() as c_int;
        if let Some((ran, part)) = replay {
            self.ran = ran;
            self.part = part;
        } else {
            self.oldbuttons = state.oldbuttons;
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Flags {
    pub(crate) dead: c_int,
    pub(crate) crouched: c_int,
    spectator: c_int,
    pub(crate) movetype: c_int,
    pub(crate) hasted: f32,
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

#[repr(C)]
pub struct FramePlan {
    replay: Replay,
    reach: f32,
    commands: c_int,
}

#[forbid(unsafe_code)]
impl Predictor {
    fn replay_cursor(&self, count: c_int) -> Replay {
        let incomplete = self.have_ack == 0 || (count == self.count && self.overflowed != 0);
        Replay {
            state: self.ack_state,
            cmd: Command::default(),
            remaining: if incomplete { -1 } else { count },
            pieces: 0,
        }
    }

    // AddLinksToPmove's 256-unit box plus 1000 units/s of unacked input.
    // The same ring boundary determines where replay starts.
    fn replay_window(&self) -> (c_int, f32) {
        let mut msec = 0;
        for age in 0..self.count {
            let entry = &self.ring[self.index(age)];
            if self.have_ack != 0 && entry.sequence <= self.ack {
                return (age, 256.0 + msec as f32);
            }
            msec += entry.cmd.msec;
        }
        (self.count, 256.0 + msec as f32)
    }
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
#[derive(Default, Clone, Copy)]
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
    pub(crate) fn set_brush(
        &mut self, info: c_int, model: *const c_void, origin: &Vec3, angles: &Vec3,
        radius: f32, mins: Vec3, maxs: Vec3,
    ) {
        self.info = info;
        self.model = model;
        self.origin = *origin;
        self.angles = *angles;
        self.mins = [0.0; 3];
        self.maxs = [0.0; 3];
        if *angles != [0.0; 3] {
            self.bounds([-radius; 3], [radius; 3]);
        } else {
            self.bounds(mins, maxs);
        }
    }

    pub(crate) fn set_player(
        &mut self, slot: c_int, local: c_int, flags: c_int, origin: &Vec3,
        mins: &Vec3, maxs: &Vec3, crouch: &Vec3,
    ) -> bool {
        if slot == local || flags & (1 << 9) != 0 {
            return false;
        }
        self.info = slot + 1;
        self.model = core::ptr::null();
        self.origin = *origin;
        self.angles = [0.0; 3];
        self.mins = *mins;
        self.maxs = if flags & (1 << 10) != 0 { *crouch } else { *maxs };
        self.bounds(self.mins, self.maxs);
        true
    }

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
// Shift only ranks, never the collision boxes. Equal distances keep their
// input order, including when a later candidate would tie the last slot.
fn insert_rank(
    ranks: &mut [(f32, c_int)], count: &mut usize, distance: f32, index: c_int,
) -> bool {
    let mut pos = *count;
    while pos > 0 && ranks[pos - 1].0 > distance {
        if pos < ranks.len() {
            ranks[pos] = ranks[pos - 1];
        }
        pos -= 1;
    }
    if pos == ranks.len() {
        return false;
    }
    ranks[pos] = (distance, index);
    *count = (*count + 1).min(ranks.len());
    true
}

#[repr(C)]
pub struct SingleStep {
    state: State,
    flags: Flags,
    cmd: Command,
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

    // Replay commands are already decoded. Single steps need raw input,
    // narrowed to the native HW fields without wire quantization.
    fn pmove_cmd(cmd: &Command, out: &mut crate::msg_io::UsercmdC) {
        // Preserve the zeroed padding in PlayerMove's input buffer.
        out.msec = cmd.msec as u8;
        out.angles = cmd.angles;
        out.forwardmove = cmd.forward as i16;
        out.sidemove = cmd.side as i16;
        out.upmove = cmd.up as i16;
        out.buttons = cmd.buttons as u8;
        out.impulse = cmd.impulse as u8;
        out.light_level = cmd.light as u8;
    }

    // C calls PlayerMove between transfers. Host_Error may abandon the step,
    // so initialize the entire buffer here rather than cleaning up on return.
    #[no_mangle]
    pub(crate) extern "C" fn HWCL_PredPrepareMove(
        pm: &mut crate::physent::PlayerMoveState, state: &State, flags: &Flags,
        cmd: &Command, now: f64, world: *const c_void,
        colliders: Option<&[crate::physent::Physent; crate::physent::MAX_PHYSENTS - 1]>,
        count: c_int,
    ) {
        // SAFETY: pm is exclusive and contains only numbers and nullable raw
        // pointers. Clear in place to include native padding in the input.
        unsafe { core::ptr::write_bytes(pm, 0, 1) };
        pm.origin = state.origin;
        pm.velocity = state.velocity;
        pm.angles = cmd.angles;
        pmove_cmd(cmd, &mut pm.cmd);
        pm.oldbuttons = state.oldbuttons;
        pm.dead = flags.dead;
        pm.crouched = flags.crouched;
        pm.movetype = flags.movetype;
        pm.hasted = flags.hasted;
        pm.spectator = flags.spectator;
        pm.waterjumptime = state.waterjumptime;
        // PM_AirMove compares with realtime; leave room for float rounding.
        pm.teleport_time = if flags.teleported != 0 { (now + 10.0) as f32 } else { 0.0 };
        // The cleared first slot needs only its model. A fallback tick
        // has no collider list, even if the last replay filled every slot.
        pm.physents[0].model = world.cast();
        pm.numphysent = 1;
        if let Some(solids) = colliders {
            pm.physents[1..][..count as usize].copy_from_slice(&solids[..count as usize]);
            pm.numphysent += count;
        }
    }

    #[no_mangle]
    pub(crate) extern "C" fn HWCL_PredFinishMove(
        state: &mut State, pm: &crate::physent::PlayerMoveState, ground: c_int,
    ) {
        state.origin = pm.origin;
        state.velocity = pm.velocity;
        state.oldbuttons = pm.oldbuttons;
        state.waterjumptime = pm.waterjumptime;
        state.onground = (ground != -1) as c_int;
    }

    // hwsv repeats SC1_TELEPORT_TIME in each reliable update while locked.
    // Clear before parsing: inventory may renew it before playerinfo acks.
    #[no_mangle]
    pub extern "C" fn HWCL_PredPacket(until: &mut f64, reliable: c_int) {
        if reliable != 0 {
            *until = 0.0;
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
    pub extern "C" fn HWCL_MovePacket(
        history: &mut MoveHistory, current: &Command, data: &mut [u8; 41],
    ) -> c_int {
        let next = Command { impulse: 0, ..*current };
        if history.ready == 0 {
            history.backups = Backups { oldest: next, previous: next };
            history.ready = 1;
        }
        // clc_move, two short commands (13 bytes max), one with light (14).
        data[0] = 3;
        let mut len = 1;
        let backups = &mut history.backups;
        for (cmd, light) in [
            (&backups.oldest, None), (&backups.previous, None), (current, Some(current.light)),
        ] {
            crate::msg_io::wire::command(
                cmd.angles,
                [cmd.forward, cmd.side, cmd.up],
                [cmd.buttons, cmd.impulse, cmd.msec],
                light,
                move_byte,
                |field| {
                    data[len..len + field.len()].copy_from_slice(field);
                    len += field.len();
                },
            );
        }
        backups.oldest = backups.previous;
        backups.previous = next;
        len as c_int
    }

    /// # Safety
    /// `p` must be aligned and exclusively writable for one predictor.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredReset(p: *mut Predictor) {
        // SAFETY: zero initializes every numeric field, including unused ring slots.
        unsafe { p.write_bytes(0, 1) };
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredResetLevel(
        p: &mut Predictor, result: &mut Prediction, history: &mut MoveHistory,
        teleport_until: &mut f64, local: &mut Flags, spectator: c_int,
    ) {
        // SAFETY: exclusive predictor storage; all fields admit zero.
        unsafe { HWCL_PredReset(p) };
        *result = Prediction::default();
        // The first packet seeds both backups before reading either one.
        history.ready = 0;
        history.presses = 0;
        history.impulse = 0;
        *teleport_until = 0.0;
        // Inventory and playerinfo belong to the old map. Only the caller's
        // spectator selection carries over until fresh records arrive.
        *local = Flags {
            dead: 0, crouched: 0, spectator,
            movetype: MOVETYPE_WALK, hasted: 1.0, teleported: 0,
        };
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredChoke(p: &mut Predictor) {
        p.choked = 1;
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

    // Sampling consumes presses and impulses even on a choked tick. Retain
    // every press edge (not button levels) and the latest nonzero impulse.
    #[no_mangle]
    pub extern "C" fn HWCL_PrepareMovePacket(
        p: &mut Predictor, history: &mut MoveHistory, edges: c_int,
        impulse: c_int, can_packet: c_int, angles: &Vec3,
        forward: f32, side: f32, up: f32, buttons: c_int, light: c_int, seconds: f64,
        current: &mut Command, data: &mut [u8; 41],
    ) -> c_int {
        history.presses |= edges;
        if impulse != 0 {
            history.impulse = impulse;
        }
        if can_packet == 0 {
            HWCL_PredChoke(p);
            return 0;
        }
        *current = HWCL_BuildMove(
            angles, forward, side, up, buttons | history.presses, history.impulse, light, seconds,
        );
        // Backups count attempts even if reliable traffic crowds this move
        // out. Only the prediction ring waits for confirmed transmission.
        HWCL_MovePacket(history, current, data)
    }

    // A reliable payload can spend the sequence without carrying the move.
    // Release held input only when the move goes on the wire, and record
    // the values the server will decode rather than the raw input.
    #[no_mangle]
    pub extern "C" fn HWCL_PredDelivery(
        p: &mut Predictor, sequence: c_int, cmd: &Command, delivered: c_int,
        history: &mut MoveHistory,
    ) {
        if delivered == 0 {
            HWCL_PredChoke(p);
            return;
        }
        p.record(sequence, cmd.wire());
        history.impulse = 0;
        history.presses = 0;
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

    // Both trace records use the console's fixed-point formatting. Reserve
    // room for up to 315 bytes per double and 45 per float, even at extremes.
    #[cfg(feature = "cl_entities_hw")]
    type TraceLine = core::mem::MaybeUninit<[core::ffi::c_char; 1024]>;

    /// # Safety
    /// On the client thread, `predictor` must point to one aligned, initialized
    /// predictor readable until formatting ends. The protected console may
    /// reenter the client; it must consume the stack string synchronously and
    /// return any error without jumping across Rust.
    #[cfg(feature = "cl_entities_hw")]
    pub(crate) unsafe fn trace_ack(
        predictor: *const Predictor, now: f64, ack: c_int, outgoing: c_int,
    ) -> c_int {
        use crate::cl_parse_h2::{Host_TryPacketPrint, q_snprintf};
        let mut text = TraceLine::uninit();
        let out = text.as_mut_ptr().cast();
        // Report the packet's acknowledgement, not the last accepted one.
        // SAFETY: read only the live snapshot. q_snprintf receives promoted
        // arguments and terminates this stack buffer before synchronous output.
        unsafe {
            if (*predictor).error_valid != 0 {
                let [x, y, z] = (*predictor).error;
                q_snprintf(out, core::mem::size_of::<TraceLine>(),
                    c"hwpredack %.4f ack %d out %d err %.3f %.3f %.3f\n".as_ptr(),
                    now, ack, outgoing, x as f64, y as f64, z as f64);
            } else {
                q_snprintf(out, core::mem::size_of::<TraceLine>(),
                    c"hwpredack %.4f ack %d out %d err none\n".as_ptr(), now, ack, outgoing);
            }
            Host_TryPacketPrint(out)
        }
    }

    // tools/hw_predict_trace.py compares the drawn pose to the raw server
    // view, not the presentation camera's local-player fallback.
    /// # Safety
    /// The client owns the initialized predictor, result and 32 player slots.
    /// No borrows of those buffers may survive the protected console callback.
    #[cfg(feature = "cl_entities_hw")]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_TryPredictionTrace(
        predictor: *const Predictor, result: *const Prediction,
        players: *const crate::cl_entities_hw::Entity, view: c_int,
        now: f64, outgoing: c_int, solids: c_int,
    ) -> c_int {
        let slot = crate::cl_entities_hw::view_slot(view);
        // SAFETY: the current result is readable before console output.
        if slot < 0 || unsafe { (*result).valid } == 0 { return 0; }

        // Finish formatting before the console can reenter the client.
        let mut text = TraceLine::uninit();
        let out = text.as_mut_ptr().cast();
        // SAFETY: view_slot bounded the index to 0..32. The formatter writes
        // only to the disjoint stack buffer, with C-promoted numeric arguments.
        unsafe {
            let p = &*predictor;
            let r = &*result;
            let srv = &(*players.add(slot as usize)).origin;
            let (path, ran, part, count) = if r.replayed != 0 {
                (c"replay", r.ran, r.part, solids)
            } else {
                (c"single", -1, -1, -1)
            };
            crate::cl_parse_h2::q_snprintf(out, core::mem::size_of::<TraceLine>(),
                c"hwpred %.4f %s ran %d part %d ack %d out %d org %.3f %.3f %.3f off %.3f %.3f %.3f srv %.3f %.3f %.3f solids %d\n".as_ptr(),
                now, path.as_ptr(), ran, part, p.ack, outgoing,
                r.origin[0] as f64, r.origin[1] as f64, r.origin[2] as f64,
                p.offset[0] as f64, p.offset[1] as f64, p.offset[2] as f64,
                srv[0] as f64, srv[1] as f64, srv[2] as f64, count);
        }
        // SAFETY: the terminated trace lives through the synchronous callback.
        unsafe { crate::cl_parse_h2::Host_TryPacketPrint(out) }
    }

    /// # Safety
    /// On the client thread, supply the connection's initialized predictor
    /// and result as separate exclusive records, disjoint from all 32 immutable
    /// player slots and the live signon, world and renderer bindings. Run
    /// PlayerMove only after this call returns, using the same predictor for replay.
    #[cfg(feature = "cl_entities_hw")]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredStartFrame(
        p: &mut Predictor, players: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::PLAYERS],
        view: c_int, local: c_int, enabled: c_int, result: &mut Prediction,
    ) -> FramePlan {
        // Use the raw server view, never the presentation camera fallback.
        // Even with replay disabled, a visible single step remains valid.
        // SAFETY: prediction_target checks the active local slot against the
        // live player table. We test the renderer pointer without retaining it.
        let target = unsafe { crate::cl_entities_hw::prediction_target(players, view, local) };
        start_frame(p, !target.is_null(), enabled != 0, result)
    }

    pub(super) fn start_frame(
        p: &mut Predictor, visible: bool, enabled: bool, result: &mut Prediction,
    ) -> FramePlan {
        result.replayed = 0;
        if !visible {
            result.valid = 0;
        }
        if !visible || !enabled {
            p.offset = [0.0; 3];
            return FramePlan { replay: p.replay_cursor(0), reach: 0.0, commands: -1 };
        }
        let (count, reach) = p.replay_window();
        let replay = p.replay_cursor(count);
        FramePlan { commands: replay.remaining, replay, reach }
    }

    /// # Safety
    /// On success `replay` must be aligned, writable for one cursor and
    /// disjoint from `p`. Resume it only against this predictor.
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PredBegin(p: &Predictor, replay: *mut Replay) -> c_int {
        let cursor = p.replay_cursor(p.unacked(p.ack));
        let remaining = cursor.remaining;
        if remaining >= 0 {
            // SAFETY: initialize the caller's entire cursor only on success.
            unsafe { replay.write(cursor) };
        }
        remaining
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredResume(p: &mut Predictor, replay: &mut Replay) -> c_int {
        replay.next(p) as c_int
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredDrawStep(
        p: &mut Predictor, replay: &mut Replay, now: f64, remainder: f64,
        dt: f64, tau: f64,
    ) -> c_int {
        // Yield one movement call at a time. PlayerMove can abandon this
        // frame via Host_Error, so Rust must return before C runs it.
        if replay.next(p) {
            return 1;
        }
        if replay.remaining >= 0 {
            // Even during stand-down, complete the ring predictions first:
            // the next ack needs them to decide whether to extend the clamp.
            if now < p.clamp_until {
                p.offset = [0.0; 3];
                return -1;
            }
            replay.partial(p, remainder);
            if replay.next(p) {
                return 1;
            }
        }
        p.decay(dt, tau);
        for k in 0..3 {
            replay.state.origin[k] += p.offset[k];
        }
        0
    }

    // Only a movement callback returns control to the caller mid-frame.
    // The cursor counts down (and goes negative for partial movement), so
    // retain the original command count until the last callback completes.
    #[no_mangle]
    pub extern "C" fn HWCL_PredAdvanceFrame(
        p: &mut Predictor, plan: &mut FramePlan, result: &mut Prediction,
        now: f64, remainder: f64, dt: f64, tau: f64,
    ) -> c_int {
        if plan.commands < 0 {
            return 0;
        }
        match HWCL_PredDrawStep(p, &mut plan.replay, now, remainder, dt, tau) {
            1 => return 1,
            0 => result.commit(&plan.replay.state, Some((plan.commands, p.held_partial_msec))),
            _ => {} // Clamped: leave the last committed pose intact.
        }
        0
    }

    /// # Safety
    /// The client owns the current render bindings. Use a returned entity
    /// only on this map; the disjoint step is initialized only on success.
    #[cfg(feature = "cl_entities_hw")]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_PrepareSingle(
        players: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::PLAYERS],
        view: c_int, slot: c_int, result: &Prediction, local: &Flags, now: f64, teleport_until: f64,
        angles: &Vec3, forward: f32, side: f32, up: f32,
        buttons: c_int, impulse: c_int, light: c_int, seconds: f64,
        step: &mut core::mem::MaybeUninit<SingleStep>,
    ) -> *mut u8 {
        if result.replayed != 0 { return core::ptr::null_mut(); }
        // SAFETY: consult the live camera and model before selecting a player.
        let target = unsafe { crate::cl_entities_hw::prediction_target(players, view, slot) };
        if target.is_null() { return target; }
        let player = &players[slot as usize];
        step.write(prepare_single(&player.origin, &player.velocity, result.oldbuttons,
            local, now, teleport_until, angles, forward, side, up, buttons, impulse, light, seconds));
        target
    }

    pub(super) fn prepare_single(
        origin: &Vec3, velocity: &Vec3, oldbuttons: c_int,
        local: &Flags, now: f64, teleport_until: f64,
        angles: &Vec3, forward: f32, side: f32, up: f32,
        buttons: c_int, impulse: c_int, light: c_int, seconds: f64,
    ) -> SingleStep {
        // The fallback runs against the world alone, using this tick's raw
        // input, not the pending presses or quantized move used for replay.
        SingleStep {
            state: State { origin: *origin, velocity: *velocity, oldbuttons, ..State::default() },
            flags: HWCL_PredFlags(local, now, teleport_until),
            cmd: HWCL_BuildMove(angles, forward, side, up, buttons, impulse, light, seconds),
        }
    }

    #[no_mangle]
    pub extern "C" fn HWCL_PredReach(p: &Predictor) -> f32 {
        p.replay_window().1
    }

    #[cfg(feature = "cl_entities_hw")]
    #[no_mangle]
    pub(crate) extern "C" fn HWCL_PredBuildPhysents(
        scratch: &mut [Solid; crate::physent::MAX_PHYSENTS - 1],
        entities: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::ENTITIES],
        lookup: crate::cl_entities_hw::BrushLookup,
        players: &[crate::cl_entities_hw::Entity; crate::cl_entities_hw::PLAYERS], local: c_int,
        mins: &Vec3, maxs: &Vec3, crouch: &Vec3,
        center: &Vec3, reach: f32,
        out: &mut [crate::physent::Physent; crate::physent::MAX_PHYSENTS - 1],
    ) -> c_int {
        const CAP: usize = crate::physent::MAX_PHYSENTS - 1;
        let mut ranks = [(0.0, 0); CAP];
        let mut count = 0;
        crate::cl_entities_hw::prediction_candidates(
            entities, lookup, players, local, mins, maxs, crouch, |solid| {
                let Some(d) = solid.distance(*center, reach) else { return };
                // Once full, reuse the evicted box's slot only if this
                // candidate actually beats the farthest retained one.
                let slot = if count == CAP { ranks[CAP - 1].1 } else { count as c_int };
                if insert_rank(&mut ranks, &mut count, d, slot) {
                    scratch[slot as usize] = *solid;
                }
            },
        );
        for (dst, &(_, slot)) in out.iter_mut().zip(&ranks[..count]) {
            let src = &scratch[slot as usize];
            // The static output starts zeroed. Field writes preserve padding.
            dst.origin = src.origin;
            dst.model = src.model.cast();
            dst.mins = src.mins;
            dst.maxs = src.maxs;
            dst.angles = src.angles;
            dst.info = src.info;
        }
        count as c_int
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
        // C supplies scratch space, not necessarily initialized indices.
        // SAFETY: cap fits both the caller's scratch storage and our rank
        // array. The indices can be uninitialized until selected.
        let out = unsafe { core::slice::from_raw_parts_mut(out.cast::<MaybeUninit<c_int>>(), cap) };
        let mut ranks = [(0.0, 0); MAX_SOLIDS];
        let mut count = 0;
        for (i, solid) in solids.iter().enumerate() {
            if let Some(d) = solid.distance(*center, reach) {
                insert_rank(&mut ranks[..cap], &mut count, d, i as c_int);
            }
        }
        for (dst, &(_, index)) in out.iter_mut().zip(&ranks[..count]) {
            dst.write(index);
        }
        count as c_int
    }
}

#[cfg(feature = "cl_entities_hw")]
pub(crate) use ffi::{trace_ack, HWCL_PredAck, HWCL_PredFlags};

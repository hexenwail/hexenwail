// SPDX-License-Identifier: GPL-2.0-or-later
// Client updates from Hexen II sv_main.c and HexenWorld sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::msg_io::{MSG_WriteByte, MSG_WriteShort};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Write};
use crate::sv_center::center_axis;
use crate::svc_ops::{SVC_DAMAGE, SVC_SETANGLE};

mod delta {
    #![forbid(unsafe_code)]

    // Compare before integer conversion: fractional and NaN scores stay dirty.
    pub(super) fn frags_changed(cached: i32, current: f32) -> bool {
        cached as f32 != current
    }

    pub(super) fn damaged(take: f32, save: f32) -> bool {
        take != 0.0 || save != 0.0
    }
}

/// Append as one write so the destination's overflow policy applies to the
/// whole record. The source remains staged for subsequent recipients.
///
/// # Safety
/// `src` must describe readable bytes disjoint from the initialized,
/// exclusively writable `dst` buffer and its backing storage.
pub(crate) unsafe fn append(dst: *mut SizeBufC, src: *const SizeBufC) {
    // SAFETY: the source remains live and separate through the copy.
    unsafe { SZ_Write(dst, (*src).data.cast(), (*src).cursize) };
}

/// HW stages each spawned client's datagram immediately after its reliable
/// bytes. Do not split these into two passes: overflow order is observable.
///
/// # Safety
/// `reliable` must remain initialized and writable through the pass.
/// Each recipient must meet `append`'s destination contract when yielded.
pub(crate) unsafe fn distribute<T>(
    reliable: *mut SizeBufC,
    recipients: impl Iterator<Item = (T, *mut SizeBufC)>,
    after_reliable: impl Fn(T),
) {
    for (client, msg) in recipients {
        // SAFETY: the staged record and this recipient are disjoint.
        unsafe { append(msg, reliable) };
        after_reliable(client);
    }
    // SAFETY: the host retains the staging buffer across callbacks.
    unsafe { SZ_Clear(reliable) };
}

/// HW can change host_client during a write, so resolve its fields afresh
/// and commit the cache only after the last recipient's complete record.
///
/// # Safety
/// `cached` must resolve live writable score storage and each yielded
/// message must be initialized and writable through its record.
pub(crate) unsafe fn update_frags(
    opcode: i32,
    slot: i32,
    cached: impl Fn() -> *mut i32,
    frags: impl Fn() -> f32,
    recipients: impl Iterator<Item = *mut SizeBufC>,
    write_extra: impl Fn(*mut SizeBufC),
) {
    use crate::c_cast::cvt_c;

    // SAFETY: read only the current slot's cache before any callback.
    let old = unsafe { *cached() };
    if !delta::frags_changed(old, frags()) {
        return;
    }
    for msg in recipients {
        // SAFETY: this recipient owns a live message through the record.
        unsafe {
            MSG_WriteByte(msg, opcode);
            MSG_WriteByte(msg, slot);
            MSG_WriteShort(msg, cvt_c(frags()));
        }
        write_extra(msg);
    }
    let score = cvt_c(frags());
    // SAFETY: resolve the writable slot again after the final callback.
    unsafe { *cached() = score };
}

/// Consume the request after all three writes, even if the datagram is lost.
/// The host selects its angle codec only when it has a pending request.
///
/// # Safety
/// `msg` must be writable. The request flag and angle vector must remain
/// writable and readable respectively across all the angle writes.
pub(crate) unsafe fn write_setangle<F: Fn(f32)>(
    msg: *mut SizeBufC,
    fixangle: *mut f32,
    angles: *const [f32; 3],
    select_writer: impl FnOnce() -> F,
) {
    // SAFETY: the request is live after the host's pitch calculation.
    if unsafe { *fixangle } == 0.0 {
        return;
    }
    let write_angle = select_writer();
    // SAFETY: the host supplies the initialized message for this record.
    unsafe { MSG_WriteByte(msg, SVC_SETANGLE) };
    for i in 0..3 {
        // SAFETY: read one of the three live components, retaining no borrow.
        write_angle(unsafe { (*angles)[i] });
    }
    // SAFETY: the request belongs to the still-live player edict.
    unsafe { *fixangle = 0.0 };
}

/// Resolve the host-specific inflictor only on a hit. Keep each write
/// separate: an allowed overflow can restart the buffer mid-record.
///
/// # Safety
/// `msg` must be initialized and writable. Both damage fields must stay
/// writable and the returned inflictor vectors readable through the record.
pub(crate) unsafe fn write_damage(
    msg: *mut SizeBufC,
    save: *mut f32,
    take: *mut f32,
    inflictor: impl FnOnce() -> (*const [f32; 3], *const [f32; 3], *const [f32; 3]),
) {
    use crate::c_cast::cvt_c;
    use crate::msg_io::MSG_WriteCoord;

    // SAFETY: both damage fields belong to the live player.
    let hit = unsafe { delta::damaged(*take, *save) };
    if !hit {
        return;
    }
    let (origin, mins, maxs) = inflictor();
    // SAFETY: the player's fields stay live across the individual writes.
    unsafe {
        MSG_WriteByte(msg, SVC_DAMAGE);
        MSG_WriteByte(msg, cvt_c(*save));
        MSG_WriteByte(msg, cvt_c(*take));
    }
    for i in 0..3 {
        // SAFETY: all three vectors contain this axis and outlive the write.
        let coord = unsafe { center_axis((*origin)[i], (*mins)[i], (*maxs)[i]) };
        // SAFETY: the message remains writable for each coordinate.
        unsafe { MSG_WriteCoord(msg, coord) };
    }
    // SAFETY: consume the live player's fields only after all writes.
    unsafe {
        *take = 0.0;
        *save = 0.0;
    }
}

// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

// Synchronous engine-thread loads trust a listing, including a miss, only
// within one generation. Nested model and texture loads share the plaque's
// generation. Zero means the caller must validate against the disk.
mod batch {
    #![forbid(unsafe_code)]

    pub(super) struct Batch {
        depth: u32,
        generation: u32,
        pub resets: u32,
    }

    impl Batch {
        pub const EMPTY: Self = Self { depth: 0, generation: 0, resets: 0 };

        fn advance(&mut self) {
            self.generation = self.generation.wrapping_add(1).max(1);
        }

        pub fn begin(&mut self) {
            if self.depth == 0 {
                self.advance();
            }
            self.depth += 1;
        }

        pub fn end(&mut self) {
            self.depth = self.depth.saturating_sub(1);
        }

        pub fn reset(&mut self) {
            self.depth = 0;
            self.resets = self.resets.wrapping_add(1);
        }

        pub fn generation(&self) -> u32 {
            if self.depth == 0 { 0 } else { self.generation }
        }

        pub fn invalidate(&mut self) {
            if self.depth != 0 {
                self.advance();
            }
        }
    }
}

static mut BATCH: batch::Batch = batch::Batch::EMPTY;

/// # Safety
/// Only the engine thread may access the batch.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchBegin() {
    // SAFETY: exclusive engine-thread access; begin cannot call out.
    let batch = unsafe { &mut *(&raw mut BATCH) };
    batch.begin();
}

/// # Safety
/// Only the engine thread may access the batch.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchEnd() {
    // SAFETY: the engine thread holds the only borrow until end returns.
    let batch = unsafe { &mut *(&raw mut BATCH) };
    batch.end();
}

// Error recovery can bypass a matching end. A stale plaque must not close
// a newer batch when its own end finally arrives.
/// # Safety
/// Only the engine thread may access the batch.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchReset() {
    // SAFETY: reset cannot reenter the engine while borrowing the batch.
    let batch = unsafe { &mut *(&raw mut BATCH) };
    batch.reset();
}

/// # Safety
/// Only the engine thread may access the batch.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchResets() -> u32 {
    // SAFETY: no concurrent writers on the engine thread.
    unsafe { BATCH.resets }
}

/// # Safety
/// Only the engine thread may access the batch.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchGeneration() -> u32 {
    // SAFETY: no concurrent writers; the borrow ends before returning to C.
    let batch = unsafe { &*(&raw const BATCH) };
    batch.generation()
}

// Writes, finished downloads and searchpath changes invalidate even an
// open batch; outside one, the next begin already advances the generation.
/// # Safety
/// Only the engine thread may access the batch.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchInvalidate() {
    // SAFETY: invalidation cannot call out while borrowing engine state.
    let batch = unsafe { &mut *(&raw mut BATCH) };
    batch.invalidate();
}

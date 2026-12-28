// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

// Synchronous engine-thread loads trust a listing, including a miss, only
// within one generation. Nested model and texture loads share the plaque's
// generation. Zero means the caller must validate against the disk.
static mut DEPTH: u32 = 0;
static mut GENERATION: u32 = 0;
static mut RESETS: u32 = 0;

unsafe fn advance() {
    GENERATION = GENERATION.wrapping_add(1).max(1);
}

#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchBegin() {
    if DEPTH == 0 {
        advance();
    }
    DEPTH += 1;
}

#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchEnd() {
    DEPTH = DEPTH.saturating_sub(1);
}

// Error recovery can bypass a matching end. A stale plaque must not close
// a newer batch when its own end finally arrives.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchReset() {
    DEPTH = 0;
    RESETS = RESETS.wrapping_add(1);
}

#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchResets() -> u32 {
    RESETS
}

#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchGeneration() -> u32 {
    if DEPTH == 0 { 0 } else { GENERATION }
}

// Writes, finished downloads and searchpath changes invalidate even an
// open batch; outside one, the next begin already advances the generation.
#[no_mangle]
pub unsafe extern "C" fn FS_LookupBatchInvalidate() {
    if DEPTH != 0 {
        advance();
    }
}

// SPDX-License-Identifier: GPL-2.0-or-later
// Compile the same module (including its inner lint) as the engine.
#[path = "../../src/zone.rs"]
mod allocator;
pub use allocator::*;

pub fn static_addresses() -> [usize; 3] {
    [allocator::MAINZONE.as_ptr() as usize, allocator::SEC_ZONE.as_ptr() as usize,
        (&raw mut allocator::CACHE_HEAD) as usize]
}

/// # Safety
/// Read only on the replay's allocator thread, without releasing a live temp.
pub unsafe fn high_usage() -> i32 {
    // SAFETY: the replay serializes allocator calls and snapshots.
    unsafe { allocator::MARKS.high }
}

/// # Safety
/// Read the client mode only on the replay's engine thread.
pub unsafe fn target() -> [i32; 4] {
    // SAFETY: the replay owns the dedicated flag for the duration of the read.
    [MAIN_BYTES, SECONDARY_BYTES, crate::CLIENT as i32, unsafe { dedicated() } as i32]
}

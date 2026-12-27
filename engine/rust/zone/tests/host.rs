// SPDX-License-Identifier: GPL-2.0-or-later
// Include at module scope so the host can identify the three static pointers
// in a snapshot and read high usage without freeing a live temp allocation.
include!("../../src/zone.rs");

pub fn static_addresses() -> [usize; 3] {
    [MAINZONE.as_ptr() as usize, SEC_ZONE.as_ptr() as usize, (&raw mut CACHE_HEAD) as usize]
}

pub unsafe fn high_usage() -> i32 {
    HUNK_HIGH_USED
}

pub unsafe fn target() -> [i32; 4] {
    [MAIN_BYTES, SECONDARY_BYTES, crate::CLIENT as i32, dedicated() as i32]
}

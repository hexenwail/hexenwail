// SPDX-License-Identifier: GPL-2.0-or-later
#[path = "../../src/strlcpy.rs"]
mod strlcpy;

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
    [Zone_TargetDefSize(), Zone_TargetSecSize(), Zone_TargetHasCache(), Zone_TargetDedicated()]
}

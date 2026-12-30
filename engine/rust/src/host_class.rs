// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::CStr;

const PORTALS: u32 = 1 << 7;
const OLD_DEMO: u32 = 1 << 11;
const PROGS_V112_CRC: i32 = 26905;

// The console accepts zero and checks the float before conversion to a class
// ID. The August demo flag is only mounted with old-demo support enabled.
pub fn error(requested: f32, flags: u32, crc: Option<i32>) -> Option<&'static CStr> {
    if requested < 0.0 || requested > 5.0 {
        return Some(c"Invalid player class.");
    }
    if flags & OLD_DEMO != 0 && requested != 1.0 && requested != 4.0 {
        return Some(c"That class is not available in this demo version.");
    }
    if requested == 5.0 {
        if flags & PORTALS == 0 {
            return Some(c"That class is only available in the mission pack.");
        }
        // Historical fallback, not a capability check for custom mods.
        if crc.is_some_and(|active| active != PROGS_V112_CRC) {
            return Some(c"progs.dat in use doesn't support that class.");
        }
    }
    None
}

pub fn resolve(requested: f32, loading: bool, assigned: f32, edict: f32) -> f32 {
    if (loading || assigned != 0.0) && edict != 0.0 {
        edict
    } else if assigned != 0.0 {
        assigned
    } else {
        requested
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn request_policy() {
        let invalid = Some(c"Invalid player class.");
        let demo = Some(c"That class is not available in this demo version.");
        for crc in [None, Some(38488), Some(26905)] {
            assert_eq!(error(-1.0, OLD_DEMO, crc), invalid);
            assert_eq!(error(6.0, PORTALS, crc), invalid);
            assert_eq!(error(0.0, 16, crc), None);
            assert_eq!(error(1.5, 16, crc), None);
            for id in 1..=4 {
                assert_eq!(error(id as f32, 1, crc), None);
            }
            for id in 0..=5 {
                let expected = if matches!(id, 1 | 4) { None } else { demo };
                assert_eq!(error(id as f32, OLD_DEMO, crc), expected);
            }
            assert_eq!(
                error(5.0, 16, crc),
                Some(c"That class is only available in the mission pack.")
            );
            let expected =
                (crc == Some(38488)).then_some(c"progs.dat in use doesn't support that class.");
            assert_eq!(error(5.0, PORTALS, crc), expected);
        }
    }

    #[test]
    fn signon_and_restore_precedence() {
        assert_eq!(resolve(2.0, false, 0.0, 4.0), 2.0);
        assert_eq!(resolve(2.0, true, 0.0, 4.0), 4.0);
        assert_eq!(resolve(2.0, false, 3.0, 4.0), 4.0);
        assert_eq!(resolve(2.0, false, 3.0, 0.0), 3.0);
        assert_eq!(resolve(2.0, true, 0.0, 0.0), 2.0);
    }
}

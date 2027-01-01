// SPDX-License-Identifier: GPL-2.0-or-later
// Inline model names from Hexen II and HexenWorld's sv_main.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_char;

pub type LocalModel = [c_char; 8];

/// Match sprintf("*%i"): leave bytes beyond the terminator untouched.
#[cfg(any(feature = "sv_main_init", feature = "sv_main_hw"))]
#[forbid(unsafe_code)]
pub(crate) fn init<const N: usize>(names: &mut [LocalModel; N]) {
    const {
        let digits = (N - 1).ilog10() as usize + 1;
        assert!(digits + 2 <= core::mem::size_of::<LocalModel>());
    }
    for i in 0..N {
        let dst = &mut names[i];
        let mut n = i;
        let len = n.checked_ilog10().unwrap_or(0) as usize + 1;
        dst[0] = b'*' as c_char;
        for digit in dst[1..=len].iter_mut().rev() {
            *digit = (b'0' + (n % 10) as u8) as c_char;
            n /= 10;
        }
        dst[1 + len] = 0;
    }
}

#[cfg(any(feature = "sv_main_hw", feature = "sv_spawn_hw"))]
pub(crate) mod hw {
    use super::LocalModel;

    use crate::shared_consts::HW_MAX_MODELS as MAX_MODELS;
    type LocalModels = [LocalModel; MAX_MODELS];

    // SV_Init fills these once; each map publishes the same stable addresses.
    // Detached hosts supply their own rows, including spawn-only replays.
    #[cfg(all(feature = "engine_storage", feature = "sv_main_hw"))]
    pub(crate) static mut LOCALMODELS: LocalModels = [[0; 8]; MAX_MODELS];
    #[cfg(not(all(feature = "engine_storage", feature = "sv_main_hw")))]
    extern "C" {
        #[link_name = "localmodels"]
        pub(crate) static mut LOCALMODELS: LocalModels;
    }
}

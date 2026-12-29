// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Retail weapon tips from hexen2/cl_muzzle.c (#567).

use core::ffi::{c_char, CStr};

// Forward, right, up in the firing frame (+Y in the model is left). The
// spellbook uses the casting hand, not the book corner (#583). Portals
// replacements share the same tips. Keep fire-frame comments for muzzle_sheet.py.
fn tips(model: &[u8]) -> &'static [[f32; 3]] {
    match model {
        b"models/v_assgr.mdl" => &[
            [11.0, 19.0, -3.0], // assgren.hc throw5
        ],
        b"models/axe.mdl" => &[
            [43.0, -4.0, -15.0], // axe.hc 1stAxe15, tomed blade
        ],
        b"models/spllbook.mdl" => &[
            [23.0, 7.0, -4.0],  // magicmis.hc mfire5, casting hand
            [23.0, 11.0, -4.0], // boner.hc fire3, casting hand
        ],
        b"models/crossbow.mdl" => &[
            [34.0, 0.0, -11.0], // crossbow.hc shoot2..shoot4
        ],
        b"models/icestaff.mdl" => &[
            [27.0, 0.0, -9.0],  // icemace.hc fire1a..fire5a
            [20.0, 0.0, -10.0], // icemace.hc power1
        ],
        b"models/meteor.mdl" => &[
            [18.0, 0.0, -8.0], // meteor.hc Shoot1
        ],
        b"models/purifier.mdl" => &[
            [27.0, 0.0, -11.0],  // purifier.hc power2
            [38.0, 8.0, -10.0],  // purifier.hc 1Rshot1
            [38.0, -8.0, -10.0], // purifier.hc 1Lshot1
        ],
        b"models/ravenstf.mdl" => &[
            [18.0, 0.0, -7.0], // ravenstf.hc fire1, fire3
        ],
        b"models/scarabst.mdl" => &[
            [33.0, 0.0, -12.0], // setstaff.hc scarab2
            [30.0, 0.0, -12.0], // setstaff.hc build15
        ],
        b"models/vorpal.mdl" => &[
            [14.0, 10.0, -1.0], // vorpal.hc 3rdSwd9
        ],
        b"models/warhamer.mdl" => &[
            [22.0, 2.0, -6.0], // warhamer.hc Throw7
        ],
        b"models/sucwp1.mdl" => &[
            [33.0, -14.0, -15.0], // portals bldrain.hc fire7, left hand
        ],
        b"models/sucwp2.mdl" => &[
            [33.0, -15.0, -15.0], // portals acidorb.hc acidon141, left hand
        ],
        b"models/sucwp3.mdl" => &[
            [33.0, -18.0, -10.0], // portals flameorb.hc fireon52, left hand
        ],
        b"models/sucwp4.mdl" => &[
            [25.0, 0.0, -10.0], // portals lightwp.hc fidle1, between the hands
        ],
        _ => &[],
    }
}

// Passing no output only asks whether a mod replaced a known weapon.
#[no_mangle]
pub unsafe extern "C" fn CL_Muzzle_Tips(name: *const c_char, out: *mut *const [f32; 3]) -> i32 {
    let points = tips(CStr::from_ptr(name).to_bytes());
    if !out.is_null() {
        *out = points.as_ptr();
    }
    points.len() as i32
}

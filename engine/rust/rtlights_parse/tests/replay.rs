// SPDX-License-Identifier: GPL-2.0-or-later
// Unit and FFI replay tests for rtlights_parse.rs.
// Copyright (C) 2026 Hexenwail contributors.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/rtlights_parse.rs"]
mod rtlights_parse;

use std::ffi::{c_char, CStr, CString};

use rtlights_parse::core_parse::{
    brush_casts, contribution, import_lights, parse_c_f32, parse_c_f64, parse_entities,
    rtl_integer, rtl_submodel, ParseScratch, RTL_COLORED, RTL_CORONA_SIZE, RTL_DARK,
    RTL_FORMULA_INVERSE, RTL_FORMULA_INVERSE2, RTL_FORMULA_INVERSE2B, RTL_FORMULA_LINEAR,
    RTL_FORMULA_NONE, RTL_MAX_ENTITIES, RTL_NOSHADOW, RTL_SPOT, RTL_TORCHCOLOR,
    RTW_EXTRAS, RTW_MINLIGHT, RTW_MODERN, RTW_STYLE_OVERFLOW, RTW_SUN, RTW_TRUNCATED,
};
use rtlights_parse::{
    RTL_BrushCasts, RTL_Contribution, RTL_ImportLights, RTL_ParseEntities, RtLight, RtWorld,
};

fn new_scratch() -> Box<ParseScratch> {
    Box::new(ParseScratch::ZERO)
}

fn cstr(buf: &[c_char]) -> String {
    let bytes: Vec<u8> = buf
        .iter()
        .take_while(|&&c| c != 0)
        .map(|&c| c as u8)
        .collect();
    String::from_utf8_lossy(&bytes).into_owned()
}

fn approx(a: f32, b: f32, tol: f32) -> bool {
    (a - b).abs() <= tol * b.abs().max(1.0)
}

#[test]
fn numeric_and_submodel_parsing() {
    assert_eq!(rtl_integer(b"42"), 42);
    assert_eq!(rtl_integer(b"  \t\x0b-123xyz"), -123);
    assert_eq!(rtl_integer(b"+2147483647"), i32::MAX);
    assert_eq!(rtl_integer(b"-2147483648"), i32::MIN);
    assert_eq!(rtl_integer(b"2147483648"), 0);
    assert_eq!(rtl_integer(b"-2147483649"), 0);
    assert_eq!(rtl_integer(b"4294967297"), 0);
    assert_eq!(rtl_integer(b"99999999999999999999999"), 0);
    assert_eq!(rtl_integer(b"abc"), 0);

    assert_eq!(rtl_submodel(b"*1"), 1);
    assert_eq!(rtl_submodel(b"*4095"), 4095);
    assert_eq!(rtl_submodel(b"*4096"), 0);
    assert_eq!(rtl_submodel(b"*0"), 0);
    assert_eq!(rtl_submodel(b"*01"), 0);
    assert_eq!(rtl_submodel(b"*"), 0);
    assert_eq!(rtl_submodel(b"1"), 0);
    assert_eq!(rtl_submodel(b"*1a"), 0);

    assert_eq!(parse_c_f64(c"  12.5xyz"), (12.5, 6));
    assert_eq!(parse_c_f64(c"1e+"), (1.0, 1));
    assert_eq!(parse_c_f64(c"0x1.8p+2!"), (6.0, 8));
    assert_eq!(parse_c_f64(c"0xZ"), (0.0, 1));
    assert_eq!(parse_c_f64(c"   abc"), (0.0, 0));
    assert!(parse_c_f64(c"inf").0.is_infinite());
    assert!(parse_c_f64(c"-Infinity").0.is_infinite());
    assert_eq!(parse_c_f64(c"-Infinity").1, 9);
    assert!(parse_c_f64(c"nan(abc_1)").0.is_nan());
    assert_eq!(parse_c_f64(c"nan(abc_1)").1, 10);
    assert_eq!(parse_c_f64(c"nan(bad!)").1, 3);
    assert_eq!(parse_c_f32(c"0x1.8p+2"), (6.0f32, 8));
    assert_eq!(parse_c_f32(c"-0.0").0.to_bits(), (-0.0f32).to_bits());
}

#[test]
fn entity_dialects_intensity_and_targets() {
    let mut scratch = new_scratch();
    let mut world = RtWorld::ZERO;
    let mut lights = vec![RtLight::ZERO; 64];

    // Legacy light.exe dialect: light beats first light*, wait/delay ignored.
    let legacy = concat!(
        "\u{FEFF}// header comment\n",
        "{ \"classname\" \"worldspawn\" \"light\" \"15\" }\n",
        "{ \"classname\" \"light_thunderstorm\" \"lightvalue1\" \"12\" \"light\" \"500\" \"wait\" \"100\" }\n",
        "{ \"classname\" \"light\" \"lightvalue1\" \"7\" \"lightvalue2\" \"11\" }\n",
        "{ \"classname\" \"light\" \"light\" \"0\" \"delay\" \"1\" }\n",
        "{ \"classname\" \"light_torch_castle\" \"origin\" \"10 20 30\" }\n",
        "{ \"classname\" \"info_null\" \"targetname\" \"src\" \"style\" \"9\" \"origin\" \"100 0 0\" }\n",
        "{ \"classname\" \"info_null\" \"targetname\" \"relay\" \"target\" \"src\" \"origin\" \"0 100 0\" }\n",
        "{ \"classname\" \"light\" \"target\" \"relay\" \"angle\" \"60\" \"origin\" \"0 0 0\" }\n",
        "{ \"classname\" \"light\" \"targetname\" \"sw_a\" }\n",
        "{ \"classname\" \"light\" \"targetname\" \"sw_b\" }\n",
        "{ \"classname\" \"light\" \"targetname\" \"sw_a\" }\n",
        "{ \"classname\" \"light\" \"style\" \"300\" }\n",
    );
    let n = parse_entities(Some(legacy.as_bytes()), true, &mut lights, &mut world, &mut scratch);
    assert_eq!(n, 9);
    assert_eq!(world.flags, RTW_MINLIGHT);
    assert_eq!(world.minlight, 15.0);
    assert_eq!(lights[0].light, 500.0);
    assert_eq!(lights[0].atten, 1.0);
    assert_eq!(lights[0].radius, 500.0);
    assert_eq!(lights[1].light, 7.0);
    assert_eq!(lights[2].light, 300.0);
    assert_eq!(lights[2].formula, RTL_FORMULA_LINEAR);
    // Torch color with litcolors=true and default corona
    assert_eq!(lights[3].flags, RTL_TORCHCOLOR);
    assert_eq!(lights[3].color, [1.0, 128.0 / 255.0, 64.0 / 255.0]);
    assert_eq!(lights[3].corona, 1.0);
    assert_eq!(lights[3].coronasize, RTL_CORONA_SIZE);
    // Relay target inherits style 9 and aims toward relay origin (0, 100, 0)
    assert_eq!(lights[4].style, 9);
    assert_eq!(lights[4].flags, RTL_SPOT);
    assert_eq!(lights[4].spotdir, [0.0, 1.0, 0.0]);
    assert!(approx(lights[4].spotcos, (30.0f64.to_radians().cos()) as f32, 1e-6));
    // Switch styles 32, 33, 32 and out-of-range style clamped to 0
    assert_eq!(lights[5].style, 32);
    assert_eq!(lights[6].style, 33);
    assert_eq!(lights[7].style, 32);
    assert_eq!(lights[8].style, 0);

    // Modern dialect: '_' key activates modern rules, _light, wait, delay, _falloff, _sun, _color, _shadow
    let modern = concat!(
        "{ \"classname\" \"worldspawn\" \"_anglescale\" \"0.2\" \"_bounce\" \"1\" \"_minlight_color\" \"255 128 0\" }\n",
        "{ \"classname\" \"func_wall\" \"model\" \"*7\" \"_shadow\" \"1\" }\n",
        "{ \"classname\" \"light\" \"_sun\" \"1\" \"light\" \"150\" \"mangle\" \"90 -30 0\" \"_color\" \"0 255 0\" \"_anglescale\" \"0.8\" }\n",
        "{ \"classname\" \"light\" \"lightvalue1\" \"9\" \"_light\" \"250\" \"delay\" \"1\" \"wait\" \"2\" }\n",
        "{ \"classname\" \"light\" \"light\" \"200\" \"_falloff\" \"400\" }\n",
        "{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"2\" \"wait\" \"0.5\" }\n",
        "{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"3\" }\n",
        "{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"5\" }\n",
        "{ \"classname\" \"light\" \"light\" \"-200\" \"pflags\" \"3\" \"_anglesense\" \"5\" }\n",
        "{ \"classname\" \"light\" \"_surface\" \"*lava\" }\n",
        "{ \"classname\" \"light\" \"_color\" \"1 0.5 0.25\" \"_corona\" \"0.6\" \"_coronasize\" \"0.4\" }\n",
        "{ \"classname\" \"light\" \"lightvalue2\" \"11\" }\n",
        "{ \"classname\" \"light_torch_castle\" \"light\" \"10\" \"delay\" \"1\" }\n",
    );
    let n = parse_entities(Some(modern.as_bytes()), false, &mut lights, &mut world, &mut scratch);
    assert_eq!(n, 9);
    assert_eq!(world.flags, RTW_MODERN | RTW_SUN | RTW_EXTRAS);
    assert_eq!(world.numsuns, 1);
    assert_eq!(world.sunlight, 150.0);
    assert_eq!(world.sun_color, [0.0, 1.0, 0.0]);
    assert_eq!(world.sun_anglescale, 0.8);
    assert_eq!(world.numcasters, 1);
    assert_eq!(brush_casts(&world, Some(b"*7")), 1);
    assert_eq!(brush_casts(&world, Some(b"*8")), 0);
    assert_eq!(brush_casts(&world, Some(b"*07")), 0);
    assert_eq!(brush_casts(&world, None), 0);
    // Light 0: _light=250, delay=1, wait=2 -> 64*250/2 = 8000 capped at 4096
    assert_eq!(lights[0].light, 250.0);
    assert_eq!(lights[0].formula, RTL_FORMULA_INVERSE);
    assert_eq!(lights[0].atten, 2.0);
    assert_eq!(lights[0].radius, 4096.0);
    // Light 1: linear _falloff=400 -> atten=0.5, radius=400
    assert_eq!(lights[1].atten, 0.5);
    assert_eq!(lights[1].radius, 400.0);
    // Light 2: delay=2, wait=0.5
    assert_eq!(lights[2].formula, RTL_FORMULA_INVERSE2);
    assert!(approx(lights[2].radius, ((8192.0f32 * 300.0).sqrt() / 0.5).min(4096.0), 1e-5));
    // Light 3: delay=3 -> 4096.0
    assert_eq!(lights[3].formula, RTL_FORMULA_NONE);
    assert_eq!(lights[3].radius, 4096.0);
    // Light 4: delay=5
    assert_eq!(lights[4].formula, RTL_FORMULA_INVERSE2B);
    assert!(approx(lights[4].radius, (8192.0f32 * 300.0).sqrt() - 128.0, 1e-5));
    // Light 5: dark, pflags=3 (NOSHADOW + CORONA), clamped anglescale=1
    assert_eq!(lights[5].flags, RTL_DARK | RTL_NOSHADOW);
    assert_eq!(lights[5].corona, 1.0);
    assert_eq!(lights[5].anglescale, 1.0);
    assert_eq!(lights[5].radius, 200.0);
    // Light 6: 0..1 _color not divided by 255
    assert_eq!(lights[6].flags, RTL_COLORED);
    assert_eq!(lights[6].color, [1.0, 0.5, 0.25]);
    assert_eq!(lights[6].corona, 0.6);
    assert_eq!(lights[6].coronasize, 0.4);
    // Light 7: modern ignores lightvalue2 -> default 300
    assert_eq!(lights[7].light, 300.0);
    // Light 8: torch without .lit stays white; uncapped inverse reach 64*10 = 640
    assert_eq!(lights[8].flags, 0);
    assert_eq!(lights[8].color, [1.0, 1.0, 1.0]);
    assert_eq!(lights[8].radius, 640.0);
}

#[test]
fn overflow_truncation_and_switch_limit() {
    let mut scratch = new_scratch();
    let mut world = RtWorld::ZERO;
    let mut lights = vec![RtLight::ZERO; 2];

    // Cap & overflow
    let lump = "{ \"classname\" \"worldspawn\" }\n\
                { \"classname\" \"light\" }\n\
                { \"classname\" \"light\" }\n\
                { \"classname\" \"light\" }\n";
    let n = parse_entities(Some(lump.as_bytes()), false, &mut lights, &mut world, &mut scratch);
    assert_eq!(n, 2);
    assert_eq!(world.overflow, 1);

    // Switch style exhaustion (> 224 distinct targetnames)
    let mut sw = String::from("{ \"classname\" \"worldspawn\" }\n");
    for i in 0..225 {
        sw.push_str(&format!("{{ \"classname\" \"light\" \"targetname\" \"s{i}\" }}\n"));
    }
    let mut many = vec![RtLight::ZERO; 256];
    let n = parse_entities(Some(sw.as_bytes()), false, &mut many, &mut world, &mut scratch);
    assert_eq!(n, 225);
    assert_eq!(many[0].style, 32);
    assert_eq!(many[223].style, 255);
    assert_eq!(many[224].style, 0);
    assert_ne!(world.flags & RTW_STYLE_OVERFLOW, 0);

    // 8192 entities + 1 extra sets RTW_TRUNCATED
    let mut big = String::with_capacity(RTL_MAX_ENTITIES * 4 + 32);
    for _ in 0..=RTL_MAX_ENTITIES {
        big.push_str("{ }\n");
    }
    parse_entities(Some(big.as_bytes()), false, &mut lights, &mut world, &mut scratch);
    assert_eq!(world.numentities, RTL_MAX_ENTITIES as i32);
    assert_ne!(world.flags & RTW_TRUNCATED, 0);
}

#[test]
fn sidecar_import_and_contribution() {
    let mut scratch = new_scratch();
    let mut world = RtWorld::ZERO;
    let mut lights = vec![RtLight::ZERO; 16];

    // Seed worldspawn minlight, then import sidecar: minlight must survive.
    let base = "{ \"classname\" \"worldspawn\" \"light\" \"42\" }\n{ \"classname\" \"light\" \"light\" \"99\" }\n";
    parse_entities(Some(base.as_bytes()), false, &mut lights, &mut world, &mut scratch);
    assert_eq!(world.minlight, 42.0);

    let mut sidecar = concat!(
        "\u{FEFF}# comment\r\n",
        "1 2\n",
        " !1 2 3 420 .2 .4 .8 7 \"cube\" .6 30 90 0 .3 0 1 1 2 fov=60 fademin=50 fademax=200\r\n",
        "/* block\n",
        "4 5 6 90\n",
        "*/ 7 8 9 60\n",
        "1 2 3 42 1 1 1 0 \"\" 0 0 0 0 1 0 1 1 1\n",
        "1 2 3 \"unterminated\n",
    )
    .as_bytes()
    .to_vec();
    let valid = import_lights(&mut sidecar, &mut lights, &mut world, &mut scratch.tok);
    assert_eq!(valid, 1);
    assert_eq!(world.minlight, 42.0);
    assert_eq!(world.numlights, 2);
    assert_eq!(world.badrows, 2);
    assert_eq!(world.firstbad, 2);
    assert_eq!(cstr(&lights[0].classname), ".rtlights");
    assert_eq!(lights[0].entnum, 3);
    assert_eq!(lights[0].flags, RTL_COLORED | RTL_NOSHADOW | RTL_SPOT);
    assert_eq!(lights[0].fademin, 50.0);
    assert_eq!(lights[0].fademax, 200.0);
    assert_eq!(lights[1].entnum, 6);
    assert_eq!(lights[1].radius, 60.0);

    // Contribution checks across all 5 formulas + spot + dark + back-face
    let mut l = RtLight::ZERO;
    l.origin = [0.0, 0.0, 100.0];
    l.light = 300.0;
    l.radius = 300.0;
    l.anglescale = 0.5;
    l.atten = 1.0;
    l.formula = RTL_FORMULA_LINEAR;
    assert_eq!(contribution(&l, [0.0, 0.0, 0.0], [0.0, 0.0, 1.0]), 200.0);
    assert_eq!(contribution(&l, [100.0, 0.0, 0.0], [0.0, 0.0, -1.0]), 0.0);
    assert_eq!(contribution(&l, [0.0, 0.0, -300.0], [0.0, 0.0, 1.0]), 0.0);

    l.light = -300.0;
    l.flags = RTL_DARK;
    assert_eq!(contribution(&l, [0.0, 0.0, 0.0], [0.0, 0.0, 1.0]), -200.0);

    l.light = 300.0;
    l.flags = RTL_SPOT;
    l.spotdir = [0.0, 0.0, -1.0];
    l.spotcos = 0.9;
    assert_eq!(contribution(&l, [0.0, 0.0, 0.0], [0.0, 0.0, 1.0]), 200.0);
    assert_eq!(contribution(&l, [200.0, 0.0, 0.0], [0.0, 0.0, 1.0]), 0.0);

    l.flags = 0;
    l.formula = RTL_FORMULA_INVERSE;
    l.radius = 4096.0;
    assert_eq!(contribution(&l, [0.0, 0.0, 0.0], [0.0, 0.0, 1.0]), 384.0);
    l.formula = RTL_FORMULA_INVERSE2;
    assert_eq!(contribution(&l, [0.0, 0.0, 0.0], [0.0, 0.0, 1.0]), 300.0 * 16384.0 / 10000.0);
    l.formula = RTL_FORMULA_INVERSE2B;
    assert!(approx(
        contribution(&l, [0.0, 0.0, 0.0], [0.0, 0.0, 1.0]),
        300.0 * 16384.0 / (228.0 * 228.0),
        1e-6
    ));
    l.formula = RTL_FORMULA_NONE;
    assert_eq!(contribution(&l, [0.0, 0.0, 0.0], [0.0, 0.0, 1.0]), 300.0);
}

#[test]
fn ffi_exports_roundtrip() {
    let ents = CString::new(
        "{ \"classname\" \"worldspawn\" \"_minlight\" \"10\" }\n\
         { \"classname\" \"func_door\" \"model\" \"*3\" \"_shadow\" \"1\" }\n\
         { \"classname\" \"light\" \"origin\" \"0 0 100\" \"light\" \"300\" }\n",
    )
    .unwrap();
    let mut world = RtWorld::ZERO;
    let mut lights = [RtLight::ZERO; 4];

    let n = unsafe { RTL_ParseEntities(ents.as_ptr(), 0, lights.as_mut_ptr(), 4, &mut world) };
    assert_eq!(n, 1);
    assert_eq!(world.minlight, 10.0);

    let m3 = CString::new("*3").unwrap();
    let m4 = CString::new("*4").unwrap();
    assert_eq!(unsafe { RTL_BrushCasts(&world, m3.as_ptr()) }, 1);
    assert_eq!(unsafe { RTL_BrushCasts(&world, m4.as_ptr()) }, 0);
    assert_eq!(unsafe { RTL_BrushCasts(&world, std::ptr::null()) }, 0);

    let p = [0.0f32, 0.0, 0.0];
    let norm = [0.0f32, 0.0, 1.0];
    let c = unsafe { RTL_Contribution(&lights[0], p.as_ptr(), norm.as_ptr()) };
    assert_eq!(c, 200.0);

    let mut sidecar = b"1 2 3 250 1 0.5 0.25 0\n\0".map(|b| b as c_char);
    let ok = unsafe { RTL_ImportLights(sidecar.as_mut_ptr(), lights.as_mut_ptr(), 4, &mut world) };
    assert_eq!(ok, 1);
    assert_eq!(world.numlights, 1);
    assert_eq!(lights[0].radius, 250.0);
    assert_eq!(
        unsafe { CStr::from_ptr(lights[0].classname.as_ptr()) }.to_bytes(),
        b".rtlights"
    );

    // NULL ents resets world cleanly
    let n0 = unsafe { RTL_ParseEntities(std::ptr::null(), 0, std::ptr::null_mut(), 0, &mut world) };
    assert_eq!(n0, 0);
    assert_eq!(world.numentities, 0);
    assert_eq!(world.sun_dir, [0.0, 0.0, -1.0]);
}

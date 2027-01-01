// SPDX-License-Identifier: GPL-2.0-or-later
// Renderer matrices from tools/render_state; check native and web decisions.
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
include!("../../src/render_state.rs");
use std::ffi::CStr;
use std::mem::MaybeUninit;

const BASIS: u64 = 14695981039346656037;
struct Trace {
    hash: u64,
    expected: std::str::Lines<'static>,
    record: usize,
}
impl Trace {
    fn word(&mut self, x: i32) {
        self.hash = (self.hash ^ x as u32 as u64).wrapping_mul(1099511628211);
    }
    fn float(&mut self, v: f32) {
        self.word(v.to_bits() as i32);
    }
    fn brush(&mut self, s: &Brush) {
        for x in [s.explicit, s.visible, s.translucent, s.cutout] {
            self.word(x);
        }
        self.float(s.alpha);
    }
    fn check(&mut self, name: &str) {
        self.record += 1;
        assert_eq!(
            self.expected.next().unwrap(),
            format!("{name} {:016x}", self.hash),
            "record {}",
            self.record
        );
        self.hash = BASIS;
    }
}
fn order(t: &mut Trace) {
    let mut seed = 1u32;
    for n in (0..65).chain((65..=511).step_by(17)) {
        for shape in 0..5 {
            let points: Vec<_> = (0..n)
                .map(|j| {
                    seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
                    let x = match shape {
                        0 => (n - j) as f32,
                        1 => j as f32,
                        2 => (seed % 7) as f32,
                        3 => 1.,
                        _ => seed as i32 as f32 / 85.,
                    };
                    [x, 0., if shape == 4 { (j % 23) as f32 } else { 0. }]
                })
                .collect();
            let mut entries: Vec<_> = points
                .iter()
                .map(|v| Entry {
                    entity: v.as_ptr().cast(),
                    distance: MaybeUninit::new(-1.),
                })
                .collect();
            let mut scratch = entries.clone();
            unsafe {
                h2_rs_sort(
                    entries.as_mut_ptr(),
                    scratch.as_mut_ptr(),
                    n,
                    0,
                    &[0., -17.25, 0.],
                );
            }
            for e in entries {
                let idx = points.as_ptr_range();
                assert!((idx.start as usize..idx.end as usize).contains(&(e.entity as usize)));
                t.word(((e.entity as usize - idx.start as usize) / size_of::<[f32; 3]>()) as i32);
                t.float(unsafe { e.distance.assume_init() });
            }
        }
    }
    t.check("order");
    for mask in 0..256 {
        for oit in [0, 1] {
            let mut actual = 0;
            let mut expected = 0;
            for j in 0..=8 {
                let sprite = (mask >> j) & 1;
                let toggle = oit == 0 && sprite == expected;
                assert_eq!(h2_rs_trans_depth(&mut actual, sprite, oit), toggle as i32);
                if toggle {
                    expected = 1 - sprite;
                }
                assert_eq!(actual, expected);
            }
            assert_eq!(
                h2_rs_sort_enabled(mask, mask & 4, mask & 8),
                (mask > 1 && mask & 4 != 0 && mask & 8 == 0) as i32
            );
        }
    }
}
fn opt(i: usize) -> f32 {
    [-1., 0., 0.001, 0.03125, 0.33, 0.5, 0.99, 1., 3., 90.9, 256.][i % 11]
}
fn brushes(t: &mut Trace, web: i32) {
    for text in [
        "*water",
        "*lowlight",
        "*rtex346",
        "*LaVa",
        "*sliMe",
        "*tele",
        "*ice",
        "*glass",
        "*unclassifiedabc",
        "{fence",
        "stone",
    ] {
        let mut name = [0; 16];
        name[..text.len()].copy_from_slice(text.as_bytes());
        let fence = text.starts_with('{') as i32;
        let pool = matches!(text, "*water" | "*ice" | "*glass");
        let authored = pool || text == "*lowlight";
        for contents in [0, -3, -5, -4] {
            for i in 0..11 {
                let mut a = Liquid {
                    water: opt(i),
                    lava: opt(i + 2),
                    slime: opt(i + 4),
                    tele: opt(i + 5),
                    turb: opt(i + 6),
                };
                let material = h2_rs_liquid(
                    &name,
                    contents,
                    (!text.starts_with('*') || authored) as i32,
                    pool as i32,
                    &a,
                );
                t.float(material);
                let brush = opt(i + 1);
                for k in 0..4 {
                    t.float(h2_rs_forced_liquid(
                        contents,
                        authored as i32,
                        k & 2,
                        k & 1,
                        a.water,
                        a.lava,
                        a.slime,
                        brush,
                    ));
                }
                for flags in [0, 16, 128, 144, 4, 256, 64, 32] {
                    for (j, alpha) in [0, 1, 2, 9, 128, 254, 255].into_iter().enumerate() {
                        for draw in [0, 128] {
                            let oit = (j & 1) as i32;
                            let marked = (flags & 128 != 0) as i32;
                            let turb = flags & 16;
                            a.water = if oit != 0 { opt(i) } else { 1. };
                            let liquid = h2_rs_liquid(&name, contents, marked, marked, &a);
                            let mut cov = -99;
                            t.brush(&h2_rs_soft_brush(
                                alpha, draw, flags, fence, web, liquid, brush, &mut cov,
                            ));
                            t.word(cov);
                            let d = h2_rs_brush_draw(
                                alpha,
                                draw,
                                turb,
                                fence,
                                material,
                                brush,
                                opt(i),
                                oit,
                                1,
                            );
                            let s = &d.state;
                            t.brush(s);
                            t.float(d.threshold);
                            assert_eq!(
                                h2_rs_batch_brush(
                                    s,
                                    i as i32,
                                    if j & 2 != 0 { 4096 } else { 0 },
                                    oit
                                ),
                                (s.visible != 0 && s.translucent == 0 && i & 7 == 0 && j & 3 == 0)
                                    as i32
                            );
                            assert_eq!(h2_rs_surface_flags(flags, draw, -1), flags | draw);
                            assert_eq!(
                                h2_rs_surface_flags(flags, draw, s.translucent),
                                flags & !128 | s.translucent * 128
                            );
                            assert_eq!(d.blend_func, s.translucent & (1 - oit));
                            assert_eq!(
                                d.opaque,
                                (s.translucent == 0 && (turb != 0 || fence != 0) && oit == 0)
                                    as i32
                            );
                            assert_eq!(
                                d.restore,
                                ((s.translucent != 0 || turb != 0) && oit == 0) as i32
                            );
                            assert_eq!(d.coverage, 1 - s.explicit);
                        }
                    }
                }
                t.check("brush");
            }
        }
    }
}
fn models(t: &mut Trace) {
    for a in 0u8..=255 {
        for bits in 0..256i32 {
            let special = bits & 1 != 0;
            let transparent = bits & 2 != 0;
            let holey = bits & 4 != 0;
            let skin = bits & 8;
            let index = bits & 16;
            let oit = (bits >> 5) & 1;
            let a2c = bits & 64;
            let draw = bits & 128;
            let flags = (special as i32) << 15 | (transparent as i32) << 12 | (holey as i32) << 14;
            let b = bits as usize;
            let m = opt(b + a as usize);
            let w = opt(b);
            let fx = opt(b + 2 * a as usize);
            let gl = opt(b + 3 * a as usize);
            let alias_cov = h2_rs_alias_coverage(a, draw, flags, m);
            let sprite = h2_rs_sprite_alpha(a, draw, flags, index, fx, gl, w, 0);
            let soft = h2_rs_sprite_alpha(a, draw, flags, 1, fx, gl, w, 1);
            t.word(h2_rs_water_byte(m, w) as i32);
            t.word(alias_cov);
            t.float(sprite);
            t.float(soft);
            t.word(h2_rs_sprite_coverage(soft));
            let translucent = draw != 0 || transparent;
            let fade = translucent || special || !matches!(a, 0 | 255);
            assert_eq!(
                h2_rs_alias_translucent(a, draw, flags),
                (fade || holey) as i32
            );
            for web in [0, 1] {
                let mode = if special {
                    5
                } else if draw != 0 {
                    1
                } else if transparent {
                    2
                } else if holey {
                    3
                } else {
                    0
                };
                let alias = h2_rs_soft_alias(a, draw, flags, m, web, skin);
                let cov = if web == 1 {
                    alias_cov
                } else if mode != 0 {
                    -1
                } else {
                    16
                };
                assert_eq!(
                    (alias.mode, alias.coverage, alias.stipple),
                    (mode, cov, (0..16).contains(&cov) as i32)
                );
                assert_eq!(alias.pass, if cov == 0 { -1 } else { (cov < 16) as i32 });
                assert_eq!(
                    alias.spans,
                    (web == 1 && (special || if draw != 0 { cov < 0 } else { transparent })) as i32
                );
                assert_eq!(alias.depth, (cov == 16 || skin != 0) as i32);
                let on = web == 1 && index != 0;
                let sp = h2_rs_soft_sprite(a, draw, flags, fx, gl, on as i32, 32., web);
                let cov = if web == 1 {
                    h2_rs_sprite_coverage(soft)
                } else if translucent {
                    -1
                } else {
                    16
                };
                assert_eq!(sp.coverage, cov);
                assert_eq!(sp.scale, if on { 1024. } else { 0. });
                assert_eq!(
                    sp.mode,
                    if cov >= 0 {
                        0
                    } else if draw != 0 {
                        1
                    } else {
                        2
                    }
                );
                assert_eq!(
                    sp.pass,
                    if cov == 0 {
                        -1
                    } else {
                        (cov < 16 || on) as i32
                    }
                );
            }
            let indexed = index != 0 && gl >= 0.;
            let active = translucent || sprite < 1. || skin != 0 || indexed;
            let p = h2_rs_sprite_draw(sprite, draw, flags, index, gl, skin, oit);
            assert_eq!(p.blend, if active { 1 } else { -oit });
            assert_eq!(p.blend_func, (active && oit == 0) as i32);
            assert_eq!(p.restore, 1 - oit);
            assert_eq!(p.threshold, if indexed { 0.01 * sprite } else { -1. });
            assert_eq!(
                h2_rs_skip_sprite(a, draw, flags, fx),
                (a == 1 || a == 0 && fx == 0. && translucent) as i32
            );
            assert_eq!(
                h2_rs_skip_alias(a, draw, flags, m),
                (m == 0. && draw != 0 && a == 0 && !special) as i32
            );
            let d = h2_rs_alias_draw(a, draw, flags, skin, m, w, oit, a2c);
            for &x in unsafe { CStr::from_ptr(d.branch) }.to_bytes() {
                t.word(x as i32);
            }
            t.float(d.alpha);
            t.word(d.blend);
            t.word(d.blend_func);
            t.word(d.no_cull);
            t.float(d.threshold);
            t.word(d.coverage);
            t.float(d.force_opaque);
            assert_eq!(d.no_depth, (holey && skin != 0 && oit == 0) as i32);
            assert_eq!(d.fullbright, (oit == 0 && !fade) as i32);
            assert_eq!(d.restore_blend, (oit == 0 && fade) as i32);
            assert_eq!(d.restore_func, (oit == 0 && special) as i32);
            assert_eq!(d.restore_coverage, (holey && skin == 0 && a2c != 0) as i32);
        }
        t.check("models");
    }
    t.float(h2_rs_sprite_alpha(0, 0, 4096, 1, -1., 1., 1., 0));
    t.check("indexed");
}
#[test]
fn material_matrix() {
    for (web, file) in [
        (0, include_str!("fixtures/native.txt")),
        (1, include_str!("fixtures/websoft.txt")),
    ] {
        let mut t = Trace {
            hash: BASIS,
            expected: file.lines(),
            record: 0,
        };
        order(&mut t);
        brushes(&mut t, web);
        models(&mut t);
        for i in -1..=1025 {
            let a = i as f32 / 1024.;
            t.word(h2_rs_stipple(a));
            t.word(h2_rs_water_coverage(a));
            for phase in 0..3 {
                for forced in [0, 1] {
                    let p = h2_rs_water_pass(a, forced, phase, (phase == 2) as i32);
                    assert_eq!(p.blocked, (forced == 1 && a < 1. && phase != 2) as i32);
                    assert_eq!(p.refract, (a < 1. && phase != 2) as i32);
                    assert_eq!(
                        p.draw,
                        (!(phase == 1 && a < 1. || phase == 2 && a >= 1.)) as i32
                    );
                    assert_eq!(p.opaque, (a >= 1.) as i32);
                    assert_eq!(p.blend_func, (a < 1. && phase != 2) as i32);
                }
            }
        }
        for distance in [-1., 0., 0.99, 1., 10., f32::NAN, f32::INFINITY] {
            t.word(h2_rs_soft_sprites(1, distance));
        }
        t.check("coverage");
        assert_eq!(t.record, 743);
        assert!(t.expected.next().is_none());
    }
}
#[test]
fn pipeline_transitions() {
    for (desktop, file) in [
        (1, include_str!("fixtures/gl.txt")),
        (0, include_str!("fixtures/gles.txt")),
    ] {
        let mut s = INITIAL;
        assert_eq!(h2_rs_blend_index(&mut s, 1, 1, 0, 769), 1);
        h2_rs_blend(&mut s, 1);
        assert_eq!(s.src, [u32::MAX; 2]);
        assert_eq!(s.effective_src, [1, 0]);
        assert_eq!(h2_rs_blend_index(&mut s, 1, 1, 0, 769), 1);
        assert_eq!(h2_rs_blend_index(&mut s, 1, 1, 0, 769), 0);
        assert_eq!(h2_rs_blend_index(&mut s, 0, 0, 0, 1), 0);
        assert_eq!(h2_rs_range(&mut s, 1., 0.), 1);
        assert_eq!(h2_rs_range(&mut s, 1., -0.), 0);
        for _ in 0..2 {
            assert_eq!(h2_rs_range(&mut s, f64::NAN, 1.), 1);
        }
        assert_eq!(h2_rs_offset(&mut s, 0, 1, -1.25, 3.), 3);
        assert_eq!(h2_rs_offset(&mut s, 1, 1, -1.25, 3.), 1);
        h2_rs_program(&mut s, 8);
        h2_rs_forget_program(&mut s);
        assert_eq!(h2_rs_program(&mut s, 8), 1);
        if desktop != 0 {
            h2_rs_polygon(&mut s, 0x1b01);
        }
        assert_eq!(file.lines().count(), 256);
        for (i, line) in file.lines().enumerate() {
            let i = i as i32;
            let bit = |b: i32| (i >> b) & 1;
            let p = Pipeline {
                program: i as u32 / 32,
                blend: bit(0),
                src: bit(0) as u32,
                dst: 0,
                depth_test: bit(1),
                depth_write: bit(2),
                depth_func: bit(3) as u32 * 0x206,
                cull: bit(4),
                face: bit(5) as u32 * 0x404,
                polygon: bit(6) as u32 * 0x1b02,
                coverage: bit(7),
            };
            h2_rs_bind_pipeline(&mut s, &p, desktop);
            assert_eq!(h2_rs_bind_pipeline(&mut s, &p, desktop), 0);
            assert_eq!(
                line,
                format!(
                    "{} {} {} {} {} {} {} {} {}",
                    s.blend,
                    s.depth_test,
                    s.depth_mask,
                    s.depth_func,
                    s.cull,
                    s.face,
                    s.polygon,
                    s.coverage,
                    s.program
                )
            );
            h2_rs_face(&mut s, 0x405);
            h2_rs_depth_test(&mut s, 1 - p.depth_test);
            h2_rs_depth_func(&mut s, 0x201);
            h2_rs_coverage(&mut s, 1 - p.coverage);
        }
    }
}
#[test]
fn binding_cache() {
    let mut t = Textures {
        slots: [[0; 4]; 21],
        active: 0,
    };
    h2_rs_reset_textures(&mut t);
    for slot in 0..=21 {
        for target in [0xde1, 0x806f, 0x9100, 0x8513] {
            assert_eq!(h2_rs_texture(&mut t, slot, target, 7), 1);
            assert_eq!(h2_rs_texture(&mut t, slot, target, 7), (slot == 21) as i32);
        }
    }
    for face in 0x8515..=0x851a {
        assert_eq!(h2_rs_edit_texture(&t, face), 7);
    }
    let mut ranges = Ranges::default();
    for target in [0x90d2, 0x8a11] {
        for idx in 0..=8 {
            assert_eq!(h2_rs_buffer(&mut ranges, target, idx, 7, 128, 64), 1);
            assert_eq!(
                h2_rs_buffer(&mut ranges, target, idx, 7, 128, 64),
                (idx == 8) as i32
            );
        }
    }
    h2_rs_forget_buffer(&mut ranges, 7);
    assert!(ranges.iter().flatten().all(|x| x.buffer == 0));
}

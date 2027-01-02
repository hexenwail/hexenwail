// SPDX-License-Identifier: GPL-2.0-or-later
// Unit and FFI replay tests for md5mesh.rs.
// Copyright (C) 2026 Hexenwail contributors.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/md5mesh.rs"]
mod md5mesh;

use std::cell::RefCell;
use std::ffi::{c_char, c_int, c_void, CStr, CString, VaList};
use std::mem::{offset_of, size_of};
use std::ptr;

use md5mesh::core_md5::{
    bake_rest_vertices, build_rest_poses, compute_hunk_layout, compute_normals, emit_mesh_bytes,
    find_char, find_keyword, identity_mat3x4, invert_rigid_mat3x4, make_anim_path, mul_mat3x4,
    pack_top_four_weights, parse_anim_body, parse_anim_header, parse_mesh_geom, parse_mesh_weights,
    quat_trans_to_mat3x4, quat_w, skip_line, transform_point, AliasHdr, BoneInfo, BonePose,
    IqmVert, MAliasFrameDesc, Md5Channel, Md5Tok, Md5Weight, MAX_QPATH, MD5_MAX_BONES,
    MD5_MAX_FRAMES, MD5_MAX_TRIANGLES, MD5_MAX_VERTS, MD5_MAX_WEIGHTS, PV_IQM,
};

// Pin expected format constants independently of core_md5 so mutations to
// production constants cannot silently move the test assertions with them.
const WANT_MD5_MAX_BONES: i32 = 128;
const WANT_MD5_MAX_VERTS: i32 = 4096;
const WANT_MD5_MAX_TRIANGLES: i32 = 8192;
const WANT_MD5_MAX_FRAMES: i32 = 1024;
const WANT_MD5_MAX_WEIGHTS: i32 = 65536;
const WANT_ALIAS_IDENT: i32 = 0x3253_4C41; // "ALS2"
const WANT_ALIAS_VERSION_H2: i32 = 8;
const WANT_PV_IQM: i32 = 2;
const WANT_ST_SYNC: i32 = 0;

const TEST_MESH: &str = include_str!("../../../tests/md5/test.md5mesh");
const TEST_ANIM: &str = include_str!("../../../tests/md5/test.md5anim");
const CHAIN_MESH: &str = include_str!("../../../tests/md5/chain.md5mesh");
const CHAIN_ANIM: &str = include_str!("../../../tests/md5/chain.md5anim");

extern "C" {
    fn vsnprintf(out: *mut c_char, n: usize, fmt: *const c_char, args: VaList) -> c_int;
}

#[derive(Default)]
struct FfiRecorder {
    prints: Vec<(u32, String)>,
    fs_requests: Vec<String>,
    anim_text: Option<String>,
    hunk_requests: Vec<i32>,
    fail_hunk: bool,
    poison_byte: u8,
    allocs: Vec<Vec<u8>>,
    skin_calls: Vec<(usize, String, String)>,
}

thread_local! {
    static REC: RefCell<FfiRecorder> = RefCell::new(FfiRecorder::default());
}

fn reset_rec(anim_text: Option<&str>, fail_hunk: bool, poison_byte: u8) {
    REC.with(|r| {
        let mut rec = r.borrow_mut();
        rec.prints.clear();
        rec.fs_requests.clear();
        rec.anim_text = anim_text.map(str::to_owned);
        rec.hunk_requests.clear();
        rec.fail_hunk = fail_hunk;
        rec.poison_byte = poison_byte;
        rec.allocs.clear();
        rec.skin_calls.clear();
    });
}

#[no_mangle]
unsafe extern "C" fn CON_Printf(flags: u32, fmt: *const c_char, args: ...) {
    let mut buf = [0u8; 1024];
    let n = vsnprintf(buf.as_mut_ptr().cast(), buf.len(), fmt, args);
    assert!(n >= 0 && (n as usize) < buf.len());
    let text = String::from_utf8_lossy(&buf[..n as usize]).into_owned();
    REC.with(|r| r.borrow_mut().prints.push((flags, text)));
}

#[no_mangle]
unsafe extern "C" fn FS_LoadMallocFile(path: *const c_char, _path_id: *mut u32) -> *mut u8 {
    let p = if path.is_null() {
        String::new()
    } else {
        CStr::from_ptr(path).to_string_lossy().into_owned()
    };
    REC.with(|r| {
        let mut rec = r.borrow_mut();
        rec.fs_requests.push(p);
        let Some(ref text) = rec.anim_text else {
            return ptr::null_mut();
        };
        let bytes = text.as_bytes();
        let raw = crate::libc_ffi::malloc(bytes.len() + 1).cast::<u8>();
        assert!(!raw.is_null());
        ptr::copy_nonoverlapping(bytes.as_ptr(), raw, bytes.len());
        *raw.add(bytes.len()) = 0;
        raw
    })
}

#[no_mangle]
unsafe extern "C" fn Hunk_Alloc(size: c_int) -> *mut c_void {
    REC.with(|r| {
        let mut rec = r.borrow_mut();
        rec.hunk_requests.push(size);
        if rec.fail_hunk || size <= 0 {
            return ptr::null_mut();
        }
        let byte = rec.poison_byte;
        let mut block = vec![byte; size as usize + 16];
        let base = block.as_mut_ptr() as usize;
        let aligned = (base + 15) & !15;
        let ptr = aligned as *mut c_void;
        rec.allocs.push(block);
        ptr
    })
}

#[no_mangle]
unsafe extern "C" fn Mod_LoadMeshSkin(
    hdr: *mut AliasHdr,
    modelname: *const c_char,
    shader: *const c_char,
) {
    let m = if modelname.is_null() {
        String::new()
    } else {
        CStr::from_ptr(modelname).to_string_lossy().into_owned()
    };
    let s = if shader.is_null() {
        String::new()
    } else {
        CStr::from_ptr(shader).to_string_lossy().into_owned()
    };
    REC.with(|r| r.borrow_mut().skin_calls.push((hdr as usize, m, s)));
}

fn read_i32_ne(buf: &[u8], off: usize) -> i32 {
    i32::from_ne_bytes(buf[off..off + 4].try_into().unwrap())
}

fn read_u16_ne(buf: &[u8], off: usize) -> u16 {
    u16::from_ne_bytes(buf[off..off + 2].try_into().unwrap())
}

fn read_f32_ne(buf: &[u8], off: usize) -> f32 {
    f32::from_ne_bytes(buf[off..off + 4].try_into().unwrap())
}

fn approx(a: f32, b: f32, eps: f32) -> bool {
    (a - b).abs() <= eps
}

#[test]
fn math_and_tokenizer_invariants() {
    // Format constants pinned independently of core_md5.
    assert_eq!(MD5_MAX_BONES, WANT_MD5_MAX_BONES);
    assert_eq!(MD5_MAX_VERTS, WANT_MD5_MAX_VERTS);
    assert_eq!(MD5_MAX_TRIANGLES, WANT_MD5_MAX_TRIANGLES);
    assert_eq!(MD5_MAX_FRAMES, WANT_MD5_MAX_FRAMES);
    assert_eq!(MD5_MAX_WEIGHTS, WANT_MD5_MAX_WEIGHTS);
    assert_eq!(PV_IQM, WANT_PV_IQM);

    // Implicit negative W convention (id Software MD5).
    assert_eq!(quat_w(0.0, 0.0, 0.0), -1.0);
    assert!(approx(quat_w(0.5, 0.5, 0.5), -0.5, 1e-6));
    assert_eq!(quat_w(1.0, 0.0, 0.0), 0.0);
    assert_eq!(quat_w(1.0, 1.0, 1.0), 0.0);

    // 90 deg rotation around X with negative W: q = (-sin45, 0, 0, -cos45) -> rotates +Z to -Y.
    let s = core::f32::consts::FRAC_1_SQRT_2;
    let q = [-s, 0.0, 0.0, quat_w(-s, 0.0, 0.0)];
    let m = quat_trans_to_mat3x4(q, [1.0, 2.0, 10.0]);
    let p = transform_point(&m, [0.0, 0.0, 10.0]);
    assert!(approx(p[0], 1.0, 1e-4));
    assert!(approx(p[1], -8.0, 1e-4));
    assert!(approx(p[2], 10.0, 1e-4));

    // Rigid inverse cancels transform.
    let inv = invert_rigid_mat3x4(&m);
    let prod = mul_mat3x4(&m, &inv);
    let id = identity_mat3x4();
    for i in 0..12 {
        assert!(approx(prod[i], id[i], 1e-5), "prod[{i}] = {}", prod[i]);
    }
    let back = transform_point(&inv, p);
    assert!(approx(back[0], 0.0, 1e-4));
    assert!(approx(back[1], 0.0, 1e-4));
    assert!(approx(back[2], 10.0, 1e-4));

    // General rotation around non-axis vector to verify all off-diagonal terms.
    let q2 = [0.2, -0.3, 0.4, quat_w(0.2, -0.3, 0.4)];
    let m2 = quat_trans_to_mat3x4(q2, [-3.0, 5.0, 7.0]);
    let inv2 = invert_rigid_mat3x4(&m2);
    let prod2 = mul_mat3x4(&inv2, &m2);
    for i in 0..12 {
        assert!(approx(prod2[i], id[i], 1e-5));
    }

    // Tokenizer: skip_line, find_char, find_keyword boundary checks, fluff/comments/parens.
    let buf = b"baseframe frameRate 24 numFrames 2 frame 0 // frame\nnext";
    assert_eq!(find_keyword(buf, 0, b"frame"), Some(35));
    assert_eq!(find_keyword(buf, 0, b"numFrames"), Some(23));
    assert_eq!(find_keyword(buf, 0, b"missing"), None);
    assert_eq!(find_char(buf, 0, b'/'), Some(43));
    assert_eq!(skip_line(buf, 0), 52);

    let tok_src = CString::new("  // comment\n ( \"bone_a\" ) 42 -3.5 { } ").unwrap();
    let mut tok = Md5Tok::new(&tok_src, 0);
    let mut name = [0u8; 16];
    assert!(tok.read_name_bytes(&mut name));
    assert_eq!(&name[..7], b"bone_a\0");
    assert_eq!(tok.read_int(), Some(42));
    assert_eq!(tok.read_float(), Some(-3.5));
    assert!(tok.expect(b'{'));
    assert!(tok.expect(b'}'));
    assert!(!tok.expect(b'}'));

    // Anim path swapping.
    let mut out = [0u8; MAX_QPATH];
    assert!(make_anim_path(b"models/test/chain.md5mesh", &mut out));
    assert_eq!(&out[..25], b"models/test/chain.md5anim");
    assert_eq!(out[25], 0);
    assert!(!make_anim_path(b"models/test/noext", &mut out));
    assert!(!make_anim_path(b"models/dir.1/noext", &mut out));
    assert!(!make_anim_path(b"models/dir.1\\noext", &mut out));
    assert!(!make_anim_path(&[b'a'; MAX_QPATH], &mut out));
    // Dot at index 56 -> 56 + 8 + 1 = 65 > 64 -> must reject.
    let mut near = [b'a'; 58];
    near[56] = b'.';
    near[57] = b'm';
    assert!(!make_anim_path(&near, &mut out));
    // Dot at index 55 -> 55 + 8 + 1 = 64 <= 64 -> must accept.
    let mut exact = [b'a'; 57];
    exact[55] = b'.';
    exact[56] = b'm';
    assert!(make_anim_path(&exact, &mut out));
}

#[test]
fn weights_normals_and_rest_pose_invariants() {
    // 6 influences: top 4 selected by magnitude, renormalized to sum 255, rounding absorbed in weight[0].
    let weights = [
        Md5Weight { bone: 0, factor: 0.05, pos: [0.0; 3] },
        Md5Weight { bone: 1, factor: 0.30, pos: [0.0; 3] },
        Md5Weight { bone: 2, factor: 0.25, pos: [0.0; 3] },
        Md5Weight { bone: 3, factor: 0.20, pos: [0.0; 3] },
        Md5Weight { bone: 4, factor: 0.15, pos: [0.0; 3] },
        Md5Weight { bone: 5, factor: 0.05, pos: [0.0; 3] },
    ];
    let mut v = IqmVert {
        xyz: [0.0; 3],
        norm: [0; 4],
        st: [0.0; 2],
        weight: [0; 4],
        idx: [0; 4],
    };
    assert!(pack_top_four_weights(&weights, &mut v));
    assert_eq!(v.idx, [1, 2, 3, 4]);
    let sum: u32 = v.weight.iter().map(|&w| u32::from(w)).sum();
    assert_eq!(sum, 255);
    assert!(v.weight[0] > v.weight[1] && v.weight[1] > v.weight[2] && v.weight[2] > v.weight[3]);

    // Equal 3 weights -> rounding error absorbed so sum is exact 255.
    let eq3 = [
        Md5Weight { bone: 2, factor: 1.0, pos: [0.0; 3] },
        Md5Weight { bone: 5, factor: 1.0, pos: [0.0; 3] },
        Md5Weight { bone: 7, factor: 1.0, pos: [0.0; 3] },
    ];
    assert!(pack_top_four_weights(&eq3, &mut v));
    assert_eq!(v.idx, [2, 5, 7, 0]);
    assert_eq!(v.weight[3], 0);
    assert_eq!(v.weight.iter().map(|&w| u32::from(w)).sum::<u32>(), 255);

    // Zero or negative weights fail.
    let bad_w = [Md5Weight { bone: 0, factor: 0.0, pos: [0.0; 3] }];
    assert!(!pack_top_four_weights(&bad_w, &mut v));
    let neg_w = [Md5Weight { bone: 0, factor: -1.0, pos: [0.0; 3] }];
    assert!(!pack_top_four_weights(&neg_w, &mut v));

    // Normal direction: triangle in YZ plane clockwise from -X -> outward normal points -X (-127, 0, 0).
    let mut verts = [
        IqmVert { xyz: [0.0, 0.0, 0.0], norm: [1, 2, 3, 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] },
        IqmVert { xyz: [0.0, 1.0, 0.0], norm: [0; 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] },
        IqmVert { xyz: [0.0, 0.0, 1.0], norm: [0; 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] },
    ];
    let tris = [0, 1, 2];
    let mut acc = [0.0f32; 9];
    compute_normals(&mut verts, &tris, Some(&mut acc));
    for vert in &verts {
        assert_eq!(vert.norm, [-127, 0, 0, 0]);
    }

    // Tiny degenerate triangle (area <= 0.001) leaves normal at zero.
    let mut tiny = [
        IqmVert { xyz: [0.0, 0.0, 0.0], norm: [9; 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] },
        IqmVert { xyz: [0.0, 0.01, 0.0], norm: [9; 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] },
        IqmVert { xyz: [0.0, 0.0, 0.01], norm: [9; 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] },
    ];
    let mut acc2 = [0.0f32; 9];
    compute_normals(&mut tiny, &tris, Some(&mut acc2));
    for vert in &tiny {
        assert_eq!(vert.norm, [0, 0, 0, 0]);
    }

    // Alloc failure (`None`) clears normals without panicking.
    compute_normals(&mut verts, &tris, None);
    for vert in &verts {
        assert_eq!(vert.norm, [0, 0, 0, 0]);
    }

    // Bad parent index rejected.
    let bad_bones = [
        BoneInfo { name: [0; 32], parent: -1, translate: [0.0; 3], rotate: [0.0, 0.0, 0.0, -1.0], scale: [1.0; 3] },
        BoneInfo { name: [0; 32], parent: 1, translate: [0.0; 3], rotate: [0.0, 0.0, 0.0, -1.0], scale: [1.0; 3] },
    ];
    let mut rw = [[0.0f32; 12]; 2];
    let mut ir = [[0.0f32; 12]; 2];
    assert_eq!(build_rest_poses(&bad_bones, &mut rw, &mut ir), Err((1, 1)));
}

#[test]
fn fixtures_chain_and_test_end_to_end() {
    // Parse chain.md5mesh + chain.md5anim through core_md5 directly and verify exact geometry & joint positions.
    let mesh_c = CString::new(CHAIN_MESH).unwrap();
    let anim_c = CString::new(CHAIN_ANIM).unwrap();

    let mut bones = vec![
        BoneInfo { name: [0; 32], parent: 0, translate: [0.0; 3], rotate: [0.0; 4], scale: [0.0; 3] };
        MD5_MAX_BONES as usize
    ];
    let mut verts = vec![
        IqmVert { xyz: [0.0; 3], norm: [0; 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] };
        MD5_MAX_VERTS as usize
    ];
    let mut wfirst = vec![0i32; MD5_MAX_VERTS as usize];
    let mut wcount = vec![0i32; MD5_MAX_VERTS as usize];
    let mut tris = vec![0i32; (MD5_MAX_TRIANGLES * 3) as usize];
    let mut shader = [0u8; MAX_QPATH];

    let geom = parse_mesh_geom(
        &mesh_c, &mut bones, &mut verts, &mut wfirst, &mut wcount, &mut tris, &mut shader,
    ).expect("chain.md5mesh must parse");
    assert_eq!(geom.numbones, 3);
    assert_eq!(geom.numverts, 3);
    assert_eq!(geom.numtris, 1);
    assert_eq!(geom.file_numweights, 3);
    assert_eq!(&shader[..17], b"models/test/chain");

    let mut wpool = vec![Md5Weight::UNINIT; geom.file_numweights as usize];
    assert!(parse_mesh_weights(&mesh_c, geom.weights_cursor, geom.numbones, &mut wpool));

    let nb = geom.numbones as usize;
    let nv = geom.numverts as usize;
    let nt = geom.numtris as usize;
    let mut rw = vec![[0.0f32; 12]; nb];
    let mut ir = vec![[0.0f32; 12]; nb];
    assert!(build_rest_poses(&bones[..nb], &mut rw, &mut ir).is_ok());
    assert!(bake_rest_vertices(&mut verts[..nv], &wpool, &wfirst[..nv], &wcount[..nv], &rw));

    let mut acc = vec![0.0f32; nv * 3];
    compute_normals(&mut verts[..nv], &tris[..nt * 3], Some(&mut acc));

    let ahdr = parse_anim_header(&anim_c, geom.numbones).expect("chain.md5anim header");
    assert_eq!(ahdr.numframes, 2);
    assert_eq!(ahdr.framerate, 20);
    assert_eq!(ahdr.numcomps, 6);

    let mut chan = vec![Md5Channel { parent: 0, flags: 0, start: 0 }; nb];
    let mut basepos = vec![0.0f32; nb * 3];
    let mut baserot = vec![0.0f32; nb * 4];
    let mut world = vec![[0.0f32; 12]; nb];
    let mut comps = vec![0.0f32; ahdr.numcomps as usize];
    let mut poses = vec![BonePose { mat: [0.0; 12] }; ahdr.numframes as usize * nb];

    let bounds = parse_anim_body(
        &anim_c, &ahdr, &bones[..nb], &ir, &mut chan, &mut basepos, &mut baserot,
        &mut world, &mut comps, &mut poses,
    ).expect("chain.md5anim body");
    assert!(bounds.have_bounds);
    assert_eq!(bounds.mins, [-30.0, -30.0, -30.0]);
    assert_eq!(bounds.maxs, [30.0, 30.0, 30.0]);

    // Frame 0 is exact identity; frame 1 rotates mid 90 deg about X -> tip moves to (0, -10, 10).
    let id = identity_mat3x4();
    for b in 0..nb {
        for k in 0..12 {
            assert!(approx(poses[b].mat[k], id[k], 1e-5));
        }
    }
    let tip_world = mul_mat3x4(&poses[nb + 2].mat, &rw[2]);
    assert!(approx(tip_world[3], 0.0, 1e-4));
    assert!(approx(tip_world[7], -10.0, 1e-4));
    assert!(approx(tip_world[11], 10.0, 1e-4));

    // Hunk emission layout & header fields.
    let layout = compute_hunk_layout(geom.numbones, geom.numverts, geom.numtris, ahdr.numframes, ahdr.numframes);
    let mut hunk = vec![0xA5u8; layout.hunksize as usize];
    emit_mesh_bytes(
        &layout, nb, nv, nt, ahdr.numframes as usize, ahdr.numframes as usize,
        1.0 / ahdr.framerate as f32, &bones, &rw, &verts, &tris, Some(&poses), &mut hunk,
    );
    assert_eq!(read_i32_ne(&hunk, offset_of!(AliasHdr, ident)), WANT_ALIAS_IDENT);
    assert_eq!(read_i32_ne(&hunk, offset_of!(AliasHdr, version)), WANT_ALIAS_VERSION_H2);
    assert_eq!(read_i32_ne(&hunk, offset_of!(AliasHdr, poseverttype)), WANT_PV_IQM);
    assert_eq!(read_i32_ne(&hunk, offset_of!(AliasHdr, synctype)), WANT_ST_SYNC);
    assert_eq!(read_f32_ne(&hunk, offset_of!(AliasHdr, scale)), 1.0);
    assert_eq!(read_f32_ne(&hunk, offset_of!(AliasHdr, scale) + 4), 1.0);
    assert_eq!(read_f32_ne(&hunk, offset_of!(AliasHdr, scale) + 8), 1.0);
    assert_eq!(read_i32_ne(&hunk, offset_of!(AliasHdr, numbones)), 3);
    assert_eq!(read_i32_ne(&hunk, offset_of!(AliasHdr, numframes)), 2);
    assert_eq!(read_u16_ne(&hunk, layout.tridata_off as usize), 0);
    assert_eq!(read_u16_ne(&hunk, layout.tridata_off as usize + 2), 1);
    assert_eq!(read_u16_ne(&hunk, layout.tridata_off as usize + 4), 2);
    let f1_off = offset_of!(AliasHdr, frames) + size_of::<MAliasFrameDesc>();
    assert_eq!(read_i32_ne(&hunk, f1_off + offset_of!(MAliasFrameDesc, firstpose)), 1);
    assert_eq!(read_i32_ne(&hunk, f1_off + offset_of!(MAliasFrameDesc, numposes)), 1);
    assert!(approx(read_f32_ne(&hunk, f1_off + offset_of!(MAliasFrameDesc, interval)), 0.05, 1e-6));
    assert_eq!(&hunk[f1_off + offset_of!(MAliasFrameDesc, name)..f1_off + offset_of!(MAliasFrameDesc, name) + 7], b"frame1\0");
}

#[test]
fn validation_limits_and_anim_channel_cases() {
    let mut bones = vec![
        BoneInfo { name: [0; 32], parent: 0, translate: [0.0; 3], rotate: [0.0; 4], scale: [0.0; 3] };
        MD5_MAX_BONES as usize
    ];
    let mut verts = vec![
        IqmVert { xyz: [0.0; 3], norm: [0; 4], st: [0.0; 2], weight: [0; 4], idx: [0; 4] };
        MD5_MAX_VERTS as usize
    ];
    let mut wfirst = vec![0i32; MD5_MAX_VERTS as usize];
    let mut wcount = vec![0i32; MD5_MAX_VERTS as usize];
    let mut tris = vec![0i32; (MD5_MAX_TRIANGLES * 3) as usize];
    let mut shader = [0u8; MAX_QPATH];

    let bad_meshes = [
        "numJoints 0\n",
        "numJoints 129\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 0\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 4097\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 0\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 8193\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 1\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 0\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 65537\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 129\nnumtris 1\ntri 0 0 0 0\nnumweights 200\n}\n",
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 1 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\n}\n",
    ];
    for case in bad_meshes {
        let c = CString::new(case).unwrap();
        assert!(
            parse_mesh_geom(&c, &mut bones, &mut verts, &mut wfirst, &mut wcount, &mut tris, &mut shader).is_none(),
            "expected failure for: {case}"
        );
    }

    // Shader after numverts (in second mesh block) must not be picked up.
    let second_shader = CString::new(
        "numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\n\
         numverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\n\
         weight 0 0 1 ( 0 0 0 )\n}\nmesh {\nshader \"late/skin\"\n}\n",
    ).unwrap();
    let g = parse_mesh_geom(&second_shader, &mut bones, &mut verts, &mut wfirst, &mut wcount, &mut tris, &mut shader).unwrap();
    assert_eq!(shader[0], 0);
    let mut wp = vec![Md5Weight::UNINIT; g.file_numweights as usize];
    assert!(parse_mesh_weights(&second_shader, g.weights_cursor, g.numbones, &mut wp));

    // Duplicate weight index and OOB bone index rejected.
    let dup_w = CString::new("weight 0 0 1 ( 0 0 0 )\nweight 0 0 1 ( 0 0 0 )\n").unwrap();
    let mut wp2 = [Md5Weight::UNINIT; 2];
    assert!(!parse_mesh_weights(&dup_w, 0, 1, &mut wp2));

    let bad_bone = CString::new("weight 0 1 1 ( 0 0 0 )\n").unwrap();
    let mut wp1 = [Md5Weight::UNINIT; 1];
    assert!(!parse_mesh_weights(&bad_bone, 0, 1, &mut wp1));

    // Anim header limits + default frameRate=24 when missing or <=0.
    assert!(parse_anim_header(&CString::new("numFrames 0\nnumJoints 1\nnumAnimatedComponents 0\n").unwrap(), 1).is_none());
    assert!(parse_anim_header(&CString::new("numFrames 1025\nnumJoints 1\nnumAnimatedComponents 0\n").unwrap(), 1).is_none());
    assert!(parse_anim_header(&CString::new("numFrames 1\nnumJoints 2\nnumAnimatedComponents 0\n").unwrap(), 1).is_none());
    assert!(parse_anim_header(&CString::new("numFrames 1\nnumJoints 1\nnumAnimatedComponents 7\n").unwrap(), 1).is_none());
    assert!(parse_anim_header(&CString::new("numFrames 1\nnumJoints 1\nnumAnimatedComponents -1\n").unwrap(), 1).is_none());
    let h_def = parse_anim_header(&CString::new("numFrames 1\nnumJoints 1\nframeRate 0\nnumAnimatedComponents 6\n").unwrap(), 1).unwrap();
    assert_eq!(h_def.framerate, 24);

    // Exercise all 6 animation channel bits (1,2,4,8,16,32) and multi-frame bounds union.
    let one_bone = [BoneInfo {
        name: [0; 32],
        parent: -1,
        translate: [0.0; 3],
        rotate: [0.0, 0.0, 0.0, -1.0],
        scale: [1.0; 3],
    }];
    let inv_id = [identity_mat3x4()];
    let anim_all_bits = CString::new(
        "numFrames 2\nnumJoints 1\nframeRate 10\nnumAnimatedComponents 6\n\
         hierarchy {\n\"root\" -1 63 0\n}\n\
         bounds {\n( -1 -5 -2 ) ( 3 4 9 )\n( -8 0 -1 ) ( 7 2 12 )\n}\n\
         baseframe {\n( 0 0 0 ) ( 0 0 0 )\n}\n\
         frame 0 { 1 2 3 0.1 0.2 0.3 }\n\
         frame 1 { -4 5 -6 -0.2 0.1 -0.3 }\n",
    ).unwrap();
    let ah = parse_anim_header(&anim_all_bits, 1).unwrap();
    let mut ch = [Md5Channel { parent: 0, flags: 0, start: 0 }];
    let mut bp = [0.0f32; 3];
    let mut br = [0.0f32; 4];
    let mut wr = [[0.0f32; 12]];
    let mut cp = [0.0f32; 6];
    let mut po = [BonePose { mat: [0.0; 12] }; 2];
    let bnd = parse_anim_body(&anim_all_bits, &ah, &one_bone, &inv_id, &mut ch, &mut bp, &mut br, &mut wr, &mut cp, &mut po).unwrap();
    assert!(bnd.have_bounds);
    assert_eq!(bnd.mins, [-8.0, -5.0, -2.0]);
    assert_eq!(bnd.maxs, [7.0, 4.0, 12.0]);
    // Verify tx/ty/tz animated in frame 0 and frame 1.
    assert_eq!([po[0].mat[3], po[0].mat[7], po[0].mat[11]], [1.0, 2.0, 3.0]);
    assert_eq!([po[1].mat[3], po[1].mat[7], po[1].mat[11]], [-4.0, 5.0, -6.0]);
    // Verify rotation animated (off-diagonal non-zero).
    assert!(po[0].mat[1].abs() > 0.1 && po[0].mat[2].abs() > 0.1 && po[0].mat[6].abs() > 0.1);
}

#[test]
fn ffi_exports_callbacks_and_messages() {
    let name = CString::new("models/test/test.md5mesh").unwrap();
    let mesh_c = CString::new(TEST_MESH).unwrap();

    // 1. Valid load with anim: checks FS path, Hunk_Alloc, Mod_LoadMeshSkin, bounds, PRINT_DEVEL.
    reset_rec(Some(TEST_ANIM), false, 0xCC);
    let mut mins = [99.0f32; 3];
    let mut maxs = [-99.0f32; 3];
    let hdr = unsafe {
        md5mesh::MD5_LoadMesh(
            name.as_ptr(),
            mesh_c.as_ptr().cast::<u8>(),
            1024 * 1024,
            &mut mins,
            &mut maxs,
        )
    };
    assert!(!hdr.is_null());
    assert_eq!(mins, [-20.0, -20.0, -4.0]);
    assert_eq!(maxs, [20.0, 20.0, 24.0]);
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.fs_requests, vec!["models/test/test.md5anim"]);
        assert_eq!(rec.skin_calls.len(), 1);
        assert_eq!(rec.skin_calls[0].0, hdr as usize);
        assert_eq!(rec.skin_calls[0].1, "models/test/test.md5mesh");
        assert_eq!(rec.skin_calls[0].2, "models/test/testskin");
        assert_eq!(rec.prints.len(), 1);
        assert_eq!(rec.prints[0].0, crate::print_flags::PRINT_DEVEL);
        assert_eq!(
            rec.prints[0].1,
            "MD5_LoadMesh: loaded models/test/test.md5mesh (2 bones, 5 verts, 3 tris, 3 frames)\n"
        );
    });

    // 2. Missing anim: clears bounds to zero, rest pose identity, interval 0.1, 1 frame.
    reset_rec(None, false, 0x5A);
    let mut mins2 = [5.0f32; 3];
    let mut maxs2 = [6.0f32; 3];
    let hdr2 = unsafe {
        md5mesh::MD5_LoadMesh(
            name.as_ptr(),
            mesh_c.as_ptr().cast::<u8>(),
            0,
            &mut mins2,
            &mut maxs2,
        )
    };
    assert!(!hdr2.is_null());
    assert_eq!(mins2, [0.0; 3]);
    assert_eq!(maxs2, [0.0; 3]);
    unsafe {
        assert_eq!((*hdr2).numframes, 1);
        assert_eq!((*hdr2).frames[0].interval, 0.1f32);
    }

    // 3. Partial null bounds: if out_maxs is null, out_mins must remain untouched.
    reset_rec(Some(TEST_ANIM), false, 0x00);
    let mut untouched = [42.0f32, -7.0, 3.0];
    let hdr3 = unsafe {
        md5mesh::MD5_LoadMesh(
            name.as_ptr(),
            mesh_c.as_ptr().cast::<u8>(),
            0,
            &mut untouched,
            ptr::null_mut(),
        )
    };
    assert!(!hdr3.is_null());
    assert_eq!(untouched, [42.0f32, -7.0, 3.0]);

    // 4. Malformed anim prints PRINT_NORMAL fallback message and loads 1-frame rest pose.
    reset_rec(Some("numFrames 1\nnumJoints 99\n"), false, 0x00);
    let hdr4 = unsafe {
        md5mesh::MD5_LoadMesh(
            name.as_ptr(),
            mesh_c.as_ptr().cast::<u8>(),
            0,
            ptr::null_mut(),
            ptr::null_mut(),
        )
    };
    assert!(!hdr4.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.prints.len(), 2);
        assert_eq!(rec.prints[0].0, crate::print_flags::PRINT_NORMAL);
        assert_eq!(
            rec.prints[0].1,
            "MD5: models/test/test.md5anim failed to parse; using rest pose\n"
        );
        assert_eq!(rec.prints[1].0, crate::print_flags::PRINT_DEVEL);
    });

    // 5. Bad parent index prints PRINT_DEVEL diagnostic and returns null.
    reset_rec(None, false, 0x00);
    let bad_parent = CString::new(
        "numJoints 1\njoints {\n\"root\" 0 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\n\
         numverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 0 1 ( 0 0 0 )\n}\n",
    ).unwrap();
    let hdr5 = unsafe {
        md5mesh::MD5_LoadMesh(
            name.as_ptr(),
            bad_parent.as_ptr().cast::<u8>(),
            0,
            ptr::null_mut(),
            ptr::null_mut(),
        )
    };
    assert!(hdr5.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.prints.len(), 1);
        assert_eq!(rec.prints[0].0, crate::print_flags::PRINT_DEVEL);
        assert!(rec.prints[0].1.contains("bad parent index"));
    });

    // 6. Hunk_Alloc failure returns null with no skin call and no loaded message.
    reset_rec(Some(TEST_ANIM), true, 0x00);
    let hdr6 = unsafe {
        md5mesh::MD5_LoadMesh(
            name.as_ptr(),
            mesh_c.as_ptr().cast::<u8>(),
            0,
            ptr::null_mut(),
            ptr::null_mut(),
        )
    };
    assert!(hdr6.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert!(rec.skin_calls.is_empty());
        assert!(rec.prints.is_empty());
    });

    // 7. Null buffer safely prints parse failed and returns null.
    reset_rec(None, false, 0x00);
    let hdr7 = unsafe {
        md5mesh::MD5_LoadMesh(ptr::null(), ptr::null(), 0, ptr::null_mut(), ptr::null_mut())
    };
    assert!(hdr7.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.prints.len(), 1);
        assert_eq!(rec.prints[0].0, crate::print_flags::PRINT_DEVEL);
        assert_eq!(rec.prints[0].1, "MD5_LoadMesh: parse failed for \n");
    });
}

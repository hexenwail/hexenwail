// SPDX-License-Identifier: GPL-2.0-or-later
// Unit and FFI replay tests for md3mesh.rs.
// Copyright (C) 2026 Hexenwail contributors.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/md3mesh.rs"]
mod md3mesh;

use std::cell::RefCell;
use std::ffi::{c_char, c_int, c_void, CStr, CString, VaList};
use std::mem::{offset_of, size_of};
use std::ptr;

use md3mesh::core_md3::{
    compute_bounds, decode_normal, emit_mesh_bytes, range_fits, read_vertex, validate_mesh,
    AliasHdr, LoadError, MAliasFrameDesc, Md3Vertex, MD3_FRAME_SIZE, MD3_HEADER_SIZE, MD3_IDENT,
    MD3_SHADER_NAME_LEN, MD3_SHADER_SIZE, MD3_ST_SIZE, MD3_SURFACE_SIZE, MD3_TRIANGLE_SIZE,
    MD3_VERTEX_SIZE,
};

// Pin expected format constants independently of core_md3 so mutations to
// production constants cannot silently move the test assertions with them.
const WANT_MD3_VERSION: i32 = 15;
const WANT_MD3_MAX_FRAMES: i32 = 1024;
const WANT_MD3_MAX_SURFACES: i32 = 32;
const WANT_MD3_MAX_VERTS: i32 = 4096;
const WANT_MD3_MAX_TRIANGLES: i32 = 8192;
const WANT_MD3_MAX_POSEVERTS: i32 = 65535;
const WANT_ALIAS_IDENT: i32 = 0x3253_4C41; // "ALS2"
const WANT_ALIAS_VERSION_H2: i32 = 8;
const WANT_PV_MD3: i32 = 1;
const WANT_ST_SYNC: i32 = 0;

const QUAD_MD3: &[u8] = include_bytes!("../../../tests/md3/quad.md3");

extern "C" {
    fn vsnprintf(out: *mut c_char, n: usize, fmt: *const c_char, args: VaList) -> c_int;
}

#[derive(Default)]
struct FfiRecorder {
    prints: Vec<(u32, String)>,
    hunk_requests: Vec<i32>,
    fail_hunk: bool,
    poison_byte: u8,
    allocs: Vec<Vec<u8>>,
    skin_calls: Vec<(usize, String, String)>,
}

thread_local! {
    static REC: RefCell<FfiRecorder> = RefCell::new(FfiRecorder::default());
}

fn reset_rec(fail_hunk: bool, poison_byte: u8) {
    REC.with(|r| {
        let mut rec = r.borrow_mut();
        rec.prints.clear();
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
unsafe extern "C" fn Hunk_Alloc(size: c_int) -> *mut c_void {
    REC.with(|r| {
        let mut rec = r.borrow_mut();
        rec.hunk_requests.push(size);
        if rec.fail_hunk || size <= 0 {
            return ptr::null_mut();
        }
        let byte = rec.poison_byte;
        let mut block = vec![byte; size as usize + 16];
        // Ensure 16-byte alignment for aliashdr_t.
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

fn push_i32(buf: &mut Vec<u8>, v: i32) {
    buf.extend_from_slice(&v.to_le_bytes());
}

fn push_f32(buf: &mut Vec<u8>, v: f32) {
    buf.extend_from_slice(&v.to_le_bytes());
}

fn write_i32_le(buf: &mut [u8], off: usize, v: i32) {
    buf[off..off + 4].copy_from_slice(&v.to_le_bytes());
}

fn read_i32_ne(buf: &[u8], off: usize) -> i32 {
    i32::from_ne_bytes(buf[off..off + 4].try_into().unwrap())
}

fn read_f32_ne(buf: &[u8], off: usize) -> f32 {
    f32::from_ne_bytes(buf[off..off + 4].try_into().unwrap())
}

fn read_i16_ne(buf: &[u8], off: usize) -> i16 {
    i16::from_ne_bytes(buf[off..off + 2].try_into().unwrap())
}

struct FrameSpec<'a> {
    mins: [f32; 3],
    maxs: [f32; 3],
    name: &'a [u8],
}

struct SurfaceSpec<'a> {
    shader: Option<&'a [u8]>,
    tris: Vec<[i32; 3]>,
    sts: Vec<[f32; 2]>,
    frames_verts: Vec<Vec<Md3Vertex>>,
}

fn build_md3(frames: &[FrameSpec<'_>], surfaces: &[SurfaceSpec<'_>]) -> Vec<u8> {
    let mut frame_bytes = Vec::new();
    for fr in frames {
        for &c in &fr.mins {
            push_f32(&mut frame_bytes, c);
        }
        for &c in &fr.maxs {
            push_f32(&mut frame_bytes, c);
        }
        for _ in 0..4 {
            push_f32(&mut frame_bytes, 0.0);
        }
        let mut name_buf = [0u8; 16];
        let n = fr.name.len().min(16);
        name_buf[..n].copy_from_slice(&fr.name[..n]);
        frame_bytes.extend_from_slice(&name_buf);
    }

    let mut surf_bytes = Vec::new();
    for s in surfaces {
        let nframes = s.frames_verts.len() as i32;
        let nshaders = if s.shader.is_some() { 1 } else { 0 };
        let nverts = s.sts.len() as i32;
        let ntris = s.tris.len() as i32;

        let mut shaders = Vec::new();
        if let Some(sh) = s.shader {
            let mut sh_name = [0u8; 64];
            let n = sh.len().min(64);
            sh_name[..n].copy_from_slice(&sh[..n]);
            shaders.extend_from_slice(&sh_name);
            push_i32(&mut shaders, 0);
        }

        let mut tridata = Vec::new();
        for t in &s.tris {
            for &idx in t {
                push_i32(&mut tridata, idx);
            }
        }

        let mut stdata = Vec::new();
        for st in &s.sts {
            push_f32(&mut stdata, st[0]);
            push_f32(&mut stdata, st[1]);
        }

        let mut vdata = Vec::new();
        for fv in &s.frames_verts {
            for v in fv {
                for &coord in &v.xyz {
                    vdata.extend_from_slice(&coord.to_le_bytes());
                }
                vdata.push(v.normal[0]);
                vdata.push(v.normal[1]);
            }
        }

        let ofs_shaders = MD3_SURFACE_SIZE;
        let ofs_tris = ofs_shaders + shaders.len() as i32;
        let ofs_st = ofs_tris + tridata.len() as i32;
        let ofs_verts = ofs_st + stdata.len() as i32;
        let ofs_end = ofs_verts + vdata.len() as i32;

        push_i32(&mut surf_bytes, MD3_IDENT);
        surf_bytes.extend_from_slice(&[0u8; 64]); // surface name
        push_i32(&mut surf_bytes, 0); // flags
        push_i32(&mut surf_bytes, nframes);
        push_i32(&mut surf_bytes, nshaders);
        push_i32(&mut surf_bytes, nverts);
        push_i32(&mut surf_bytes, ntris);
        push_i32(&mut surf_bytes, ofs_tris);
        push_i32(&mut surf_bytes, ofs_shaders);
        push_i32(&mut surf_bytes, ofs_st);
        push_i32(&mut surf_bytes, ofs_verts);
        push_i32(&mut surf_bytes, ofs_end);
        surf_bytes.extend_from_slice(&shaders);
        surf_bytes.extend_from_slice(&tridata);
        surf_bytes.extend_from_slice(&stdata);
        surf_bytes.extend_from_slice(&vdata);
    }

    let ofs_frames = MD3_HEADER_SIZE;
    let ofs_tags = ofs_frames + frame_bytes.len() as i32;
    let ofs_surfaces = ofs_tags;
    let ofs_end = ofs_surfaces + surf_bytes.len() as i32;

    let mut out = Vec::new();
    push_i32(&mut out, MD3_IDENT);
    push_i32(&mut out, WANT_MD3_VERSION);
    out.extend_from_slice(&[0u8; 64]); // model name
    push_i32(&mut out, 0); // flags
    push_i32(&mut out, frames.len() as i32);
    push_i32(&mut out, 0); // num_tags
    push_i32(&mut out, surfaces.len() as i32);
    push_i32(&mut out, 0); // num_skins
    push_i32(&mut out, ofs_frames);
    push_i32(&mut out, ofs_tags);
    push_i32(&mut out, ofs_surfaces);
    push_i32(&mut out, ofs_end);
    out.extend_from_slice(&frame_bytes);
    out.extend_from_slice(&surf_bytes);
    out
}

/// Build a compact synthetic MD3 with `nsurfaces` identical surfaces sharing one
/// trailing payload block so large triangle counts can be tested cheaply.
fn build_compact_many_tris_md3(nsurfaces: i32, tris_per_surf: i32) -> Vec<u8> {
    let nverts = 3i32;
    let nframes = 1i32;
    let ofs_frames = MD3_HEADER_SIZE;
    let ofs_surfaces = ofs_frames + MD3_FRAME_SIZE;
    let payload_off = ofs_surfaces + nsurfaces * MD3_SURFACE_SIZE;

    let tri_bytes = tris_per_surf * MD3_TRIANGLE_SIZE;
    let st_bytes = nverts * MD3_ST_SIZE;
    let vtx_bytes = nframes * nverts * MD3_VERTEX_SIZE;
    let total_size = payload_off + tri_bytes + st_bytes + vtx_bytes;

    let mut buf = vec![0u8; total_size as usize];
    write_i32_le(&mut buf, 0, MD3_IDENT);
    write_i32_le(&mut buf, 4, WANT_MD3_VERSION);
    write_i32_le(&mut buf, 76, nframes);
    write_i32_le(&mut buf, 84, nsurfaces);
    write_i32_le(&mut buf, 92, ofs_frames);
    write_i32_le(&mut buf, 100, ofs_surfaces);
    write_i32_le(&mut buf, 104, total_size);

    for s in 0..nsurfaces {
        let sofs = ofs_surfaces + s * MD3_SURFACE_SIZE;
        let rel_payload = payload_off - sofs;
        let sb = sofs as usize;
        write_i32_le(&mut buf, sb, MD3_IDENT);
        write_i32_le(&mut buf, sb + 72, nframes);
        write_i32_le(&mut buf, sb + 76, 0);
        write_i32_le(&mut buf, sb + 80, nverts);
        write_i32_le(&mut buf, sb + 84, tris_per_surf);
        write_i32_le(&mut buf, sb + 88, rel_payload);
        write_i32_le(&mut buf, sb + 92, 0);
        write_i32_le(&mut buf, sb + 96, rel_payload + tri_bytes);
        write_i32_le(&mut buf, sb + 100, rel_payload + tri_bytes + st_bytes);
        write_i32_le(&mut buf, sb + 104, MD3_SURFACE_SIZE);
    }

    buf
}

#[test]
fn range_fits_and_vertex_decoding() {
    assert!(range_fits(0, 0, 0));
    assert!(range_fits(0, 10, 10));
    assert!(range_fits(10, 0, 10));
    assert!(range_fits(4, 6, 10));
    assert!(!range_fits(4, 7, 10));
    assert!(!range_fits(-1, 5, 10));
    assert!(!range_fits(0, -1, 10));
    assert!(!range_fits(0, 0, -1));
    assert!(!range_fits(11, 0, 10));
    // Overflow hostile offsets near INT_MAX must fail, not wrap negative.
    assert!(!range_fits(i32::MAX, 1, 1000));
    assert!(!range_fits(i32::MAX - 4, 16, i32::MAX));
    assert!(range_fits(i32::MAX - 16, 16, i32::MAX));
    assert!(!range_fits(i32::MIN, 1, 1000));

    // Little-endian signed xyz + (lng, lat) normal bytes.
    let raw = [0x00, 0x10, 0xC0, 0xFF, 0xFF, 0x7F, 64, 128];
    let v = read_vertex(&raw);
    assert_eq!(v.xyz, [4096, -64, 32767]);
    assert_eq!(v.normal, [64, 128]);

    // Cardinal spherical normals.
    let n_pos_z = decode_normal(&Md3Vertex {
        xyz: [0; 3],
        normal: [0, 0],
    });
    assert!((n_pos_z[0]).abs() < 1e-6);
    assert!((n_pos_z[1]).abs() < 1e-6);
    assert!((n_pos_z[2] - 1.0).abs() < 1e-6);

    let n_pos_x = decode_normal(&Md3Vertex {
        xyz: [0; 3],
        normal: [64, 0],
    });
    assert!((n_pos_x[0] - 1.0).abs() < 1e-6);
    assert!((n_pos_x[1]).abs() < 1e-6);
    assert!((n_pos_x[2]).abs() < 1e-6);

    let n_pos_y = decode_normal(&Md3Vertex {
        xyz: [0; 3],
        normal: [64, 64],
    });
    assert!((n_pos_y[0]).abs() < 1e-6);
    assert!((n_pos_y[1] - 1.0).abs() < 1e-6);
    assert!((n_pos_y[2]).abs() < 1e-6);

    let n_neg_z = decode_normal(&Md3Vertex {
        xyz: [0; 3],
        normal: [128, 0],
    });
    assert!((n_neg_z[0]).abs() < 1e-6);
    assert!((n_neg_z[1]).abs() < 1e-6);
    assert!((n_neg_z[2] + 1.0).abs() < 1e-6);

    // Non-cardinal angle verifies longitude/latitude order is not swapped.
    let n_diag = decode_normal(&Md3Vertex {
        xyz: [0; 3],
        normal: [32, 64],
    });
    let s45 = core::f64::consts::FRAC_1_SQRT_2 as f32;
    assert!((n_diag[0]).abs() < 1e-6);
    assert!((n_diag[1] - s45).abs() < 1e-6);
    assert!((n_diag[2] - s45).abs() < 1e-6);
}

#[test]
fn quad_md3_fixture_layout_and_bounds() {
    let plan = validate_mesh(QUAD_MD3, QUAD_MD3.len() as i32).expect("quad.md3 must validate");
    assert_eq!(plan.numframes, 2);
    assert_eq!(plan.numsurfaces, 2);
    assert_eq!(plan.totalverts, 6);
    assert_eq!(plan.totaltris, 2);
    assert_eq!(plan.poseverts, 6);
    assert_eq!(plan.numcommands, 15);
    assert_eq!(plan.header_size, 3312 + 40);
    assert_eq!(plan.commands_off, 3352);
    assert_eq!(plan.posedata_off, 3352 + 15 * 4);
    assert_eq!(plan.hunksize, 3352 + 60 + 2 * 6 * 8);
    assert_eq!(plan.pose_kb(), 0);
    assert_eq!(
        CStr::from_bytes_until_nul(&plan.shadername).unwrap().to_str().unwrap(),
        "models/test/quad_front"
    );

    let mut out = vec![0xCCu8; plan.hunksize as usize];
    let (mins, maxs) = emit_mesh_bytes(QUAD_MD3, &plan, &mut out);
    assert_eq!(mins, [-1.0, -1.0, 0.0]);
    assert_eq!(maxs, [1.0, 1.0, 2.0]);
    assert_eq!(compute_bounds(QUAD_MD3, &plan), (mins, maxs));

    // Verify aliashdr_t fields.
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, ident)), WANT_ALIAS_IDENT);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, version)), WANT_ALIAS_VERSION_H2);
    assert_eq!(read_f32_ne(&out, offset_of!(AliasHdr, scale)), 1.0);
    assert_eq!(read_f32_ne(&out, offset_of!(AliasHdr, scale) + 4), 1.0);
    assert_eq!(read_f32_ne(&out, offset_of!(AliasHdr, scale) + 8), 1.0);
    assert_eq!(read_f32_ne(&out, offset_of!(AliasHdr, scale_origin)), 0.0);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, numverts)), 6);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, numtris)), 2);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, numframes)), 2);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, synctype)), WANT_ST_SYNC);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, numposes)), 2);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, poseverts)), 6);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, posedata)), plan.posedata_off);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, commands)), plan.commands_off);
    assert_eq!(read_i32_ne(&out, offset_of!(AliasHdr, poseverttype)), WANT_PV_MD3);
    // Padding/zeroed fields must not retain poison bytes.
    assert_eq!(out[190], 0);
    assert_eq!(out[191], 0);

    // Frame descriptors.
    for (f, want_name) in [(0usize, "rest"), (1usize, "lifted")] {
        let foff = offset_of!(AliasHdr, frames) + f * size_of::<MAliasFrameDesc>();
        assert_eq!(read_i32_ne(&out, foff + offset_of!(MAliasFrameDesc, firstpose)), f as i32);
        assert_eq!(read_i32_ne(&out, foff + offset_of!(MAliasFrameDesc, numposes)), 1);
        assert_eq!(
            read_f32_ne(&out, foff + offset_of!(MAliasFrameDesc, interval)).to_bits(),
            0.1f32.to_bits()
        );
        assert_eq!(read_i32_ne(&out, foff + offset_of!(MAliasFrameDesc, frame)), f as i32);
        let name_off = foff + offset_of!(MAliasFrameDesc, name);
        let got = CStr::from_bytes_until_nul(&out[name_off..name_off + 16])
            .unwrap()
            .to_str()
            .unwrap();
        assert_eq!(got, want_name);
    }

    // Command list: two 3-vert runs and terminator 0.
    let cbase = plan.commands_off as usize;
    assert_eq!(read_i32_ne(&out, cbase), 3);
    assert_eq!(read_f32_ne(&out, cbase + 4), 0.0);
    assert_eq!(read_f32_ne(&out, cbase + 8), 0.0);
    assert_eq!(read_f32_ne(&out, cbase + 12), 1.0);
    assert_eq!(read_f32_ne(&out, cbase + 16), 0.0);
    assert_eq!(read_f32_ne(&out, cbase + 20), 0.0);
    assert_eq!(read_f32_ne(&out, cbase + 24), 1.0);
    assert_eq!(read_i32_ne(&out, cbase + 28), 3);
    assert_eq!(read_f32_ne(&out, cbase + 32), 1.0);
    assert_eq!(read_f32_ne(&out, cbase + 36), 1.0);
    assert_eq!(read_f32_ne(&out, cbase + 40), 0.0);
    assert_eq!(read_f32_ne(&out, cbase + 44), 1.0);
    assert_eq!(read_f32_ne(&out, cbase + 48), 1.0);
    assert_eq!(read_f32_ne(&out, cbase + 52), 0.0);
    assert_eq!(read_i32_ne(&out, cbase + 56), 0);

    // Pose data: frame 0 vert 3 (surface 1 v0) = (0, 0, 64), normal (64, 0);
    // frame 1 vert 5 (surface 1 v2) = (0, -64, 128), normal (64, 0).
    let pbase = plan.posedata_off as usize;
    let p0v3 = pbase + 3 * MD3_VERTEX_SIZE as usize;
    assert_eq!(read_i16_ne(&out, p0v3), 0);
    assert_eq!(read_i16_ne(&out, p0v3 + 2), 0);
    assert_eq!(read_i16_ne(&out, p0v3 + 4), 64);
    assert_eq!(out[p0v3 + 6], 64);
    assert_eq!(out[p0v3 + 7], 0);

    let p1v5 = pbase + (6 + 5) * MD3_VERTEX_SIZE as usize;
    assert_eq!(read_i16_ne(&out, p1v5), 0);
    assert_eq!(read_i16_ne(&out, p1v5 + 2), -64);
    assert_eq!(read_i16_ne(&out, p1v5 + 4), 128);
    assert_eq!(out[p1v5 + 6], 64);
    assert_eq!(out[p1v5 + 7], 0);
}

#[test]
fn validation_errors_and_limits() {
    // Too small
    assert_eq!(validate_mesh(&[], 0), Err(LoadError::TooSmall));
    assert_eq!(validate_mesh(&[], -5), Err(LoadError::TooSmall));
    assert_eq!(
        validate_mesh(&QUAD_MD3[..MD3_HEADER_SIZE as usize - 1], MD3_HEADER_SIZE - 1),
        Err(LoadError::TooSmall)
    );

    // Bad header ident
    let mut bad = QUAD_MD3.to_vec();
    write_i32_le(&mut bad, 0, 0x3344_4D4D); // "MMD3"
    assert_eq!(validate_mesh(&bad, bad.len() as i32), Err(LoadError::BadIdent));

    // Bad header version
    let mut bad = QUAD_MD3.to_vec();
    write_i32_le(&mut bad, 4, 14);
    assert_eq!(
        validate_mesh(&bad, bad.len() as i32),
        Err(LoadError::BadVersion { version: 14 })
    );

    // Header counts out of range
    for (nf, ns) in [
        (0, 1),
        (WANT_MD3_MAX_FRAMES + 1, 1),
        (1, 0),
        (1, WANT_MD3_MAX_SURFACES + 1),
    ] {
        let mut bad = QUAD_MD3.to_vec();
        write_i32_le(&mut bad, 76, nf);
        write_i32_le(&mut bad, 84, ns);
        assert_eq!(
            validate_mesh(&bad, bad.len() as i32),
            Err(LoadError::HeaderCountsOutOfRange {
                numframes: nf,
                numsurfaces: ns
            })
        );
    }

    // Header offsets outside file
    for (off_idx, val) in [
        (92usize, -1),
        (92, QUAD_MD3.len() as i32),
        (92, i32::MAX - 8),
        (100, -1),
        (100, QUAD_MD3.len() as i32),
    ] {
        let mut bad = QUAD_MD3.to_vec();
        write_i32_le(&mut bad, off_idx, val);
        assert_eq!(
            validate_mesh(&bad, bad.len() as i32),
            Err(LoadError::HeaderOffsetsOutsideFile)
        );
    }

    // Surface 0 runs past end
    let mut bad = QUAD_MD3.to_vec();
    write_i32_le(&mut bad, 100, QUAD_MD3.len() as i32 - 4);
    assert_eq!(
        validate_mesh(&bad, bad.len() as i32),
        Err(LoadError::SurfacePastEnd { surface: 0 })
    );

    // Surface 0 bad ident
    let ofs_surf0 = i32::from_le_bytes(QUAD_MD3[100..104].try_into().unwrap()) as usize;
    let mut bad = QUAD_MD3.to_vec();
    write_i32_le(&mut bad, ofs_surf0, 0x1234_5678);
    assert_eq!(
        validate_mesh(&bad, bad.len() as i32),
        Err(LoadError::SurfaceBadIdent { surface: 0 })
    );

    // Surface frame count mismatch
    let mut bad = QUAD_MD3.to_vec();
    write_i32_le(&mut bad, ofs_surf0 + 72, 1);
    assert_eq!(
        validate_mesh(&bad, bad.len() as i32),
        Err(LoadError::SurfaceFrameMismatch {
            surface: 0,
            sframes: 1,
            header_frames: 2
        })
    );

    // Surface vert/tri count limits
    for (sv, st) in [
        (0, 1),
        (WANT_MD3_MAX_VERTS + 1, 1),
        (3, 0),
        (3, WANT_MD3_MAX_TRIANGLES + 1),
    ] {
        let mut bad = QUAD_MD3.to_vec();
        write_i32_le(&mut bad, ofs_surf0 + 80, sv);
        write_i32_le(&mut bad, ofs_surf0 + 84, st);
        assert_eq!(
            validate_mesh(&bad, bad.len() as i32),
            Err(LoadError::SurfaceCountsOutOfRange {
                surface: 0,
                sverts: sv,
                stris: st
            })
        );
    }

    // Surface sub-offsets outside file / overflow
    for (field_off, val) in [
        (104usize, MD3_SURFACE_SIZE - 1),
        (104, QUAD_MD3.len() as i32),
        (104, i32::MAX - 4),
        (88, -4),
        (88, i32::MAX - 4),
        (96, -4),
        (96, i32::MAX - 4),
        (100, -4),
        (100, i32::MAX - 4),
    ] {
        let mut bad = QUAD_MD3.to_vec();
        write_i32_le(&mut bad, ofs_surf0 + field_off, val);
        assert_eq!(
            validate_mesh(&bad, bad.len() as i32),
            Err(LoadError::SurfaceOffsetsOutsideFile { surface: 0 })
        );
    }

    // Too many triangles (> MD3_LOAD_MAX_TRIS = 32768)
    let many_tris = build_compact_many_tris_md3(5, 7000);
    assert_eq!(
        validate_mesh(&many_tris, many_tris.len() as i32),
        Err(LoadError::TooManyTris { totaltris: 35000 })
    );

    // Too many pose vertices (21846 tris * 3 = 65538 > 65535, still <= 32768 tris)
    let many_poseverts = build_compact_many_tris_md3(3, 7282);
    assert_eq!(
        validate_mesh(&many_poseverts, many_poseverts.len() as i32),
        Err(LoadError::TooManyPoseVerts {
            poseverts: 3 * 7282 * 3
        })
    );

    // Exact ceiling: 21845 tris * 3 = 65535 poseverts must succeed!
    let at_ceiling = build_compact_many_tris_md3(5, 4369);
    let plan = validate_mesh(&at_ceiling, at_ceiling.len() as i32)
        .expect("65535 poseverts is the exact inclusive ceiling");
    assert_eq!(plan.poseverts, WANT_MD3_MAX_POSEVERTS);
    assert_eq!(plan.totaltris, 21845);
    assert_eq!(plan.pose_kb(), (1 * 65535 * 8) >> 10);

    // Exact inclusive limits for max surfaces (32) and max tris per surface (8192).
    let max_surfs = build_compact_many_tris_md3(WANT_MD3_MAX_SURFACES, 1);
    assert_eq!(
        validate_mesh(&max_surfs, max_surfs.len() as i32).unwrap().numsurfaces,
        WANT_MD3_MAX_SURFACES
    );
    let max_tris_per_surf = build_compact_many_tris_md3(1, WANT_MD3_MAX_TRIANGLES);
    assert_eq!(
        validate_mesh(&max_tris_per_surf, max_tris_per_surf.len() as i32)
            .unwrap()
            .totaltris,
        WANT_MD3_MAX_TRIANGLES
    );

    // Exact inclusive limits for max frames (1024) and max verts per surface (4096).
    {
        let nf = WANT_MD3_MAX_FRAMES;
        let sv = WANT_MD3_MAX_VERTS;
        let ofs_frames = MD3_HEADER_SIZE;
        let ofs_surfaces = ofs_frames + nf * MD3_FRAME_SIZE;
        let ofs_tris = MD3_SURFACE_SIZE;
        let ofs_st = ofs_tris + MD3_TRIANGLE_SIZE;
        let ofs_verts = ofs_st + sv * MD3_ST_SIZE;
        let snext = ofs_verts + nf * sv * MD3_VERTEX_SIZE;
        let total = ofs_surfaces + snext;
        let mut buf = vec![0u8; total as usize];
        write_i32_le(&mut buf, 0, MD3_IDENT);
        write_i32_le(&mut buf, 4, WANT_MD3_VERSION);
        write_i32_le(&mut buf, 76, nf);
        write_i32_le(&mut buf, 84, 1);
        write_i32_le(&mut buf, 92, ofs_frames);
        write_i32_le(&mut buf, 100, ofs_surfaces);
        write_i32_le(&mut buf, 104, total);
        let sb = ofs_surfaces as usize;
        write_i32_le(&mut buf, sb, MD3_IDENT);
        write_i32_le(&mut buf, sb + 72, nf);
        write_i32_le(&mut buf, sb + 80, sv);
        write_i32_le(&mut buf, sb + 84, 1);
        write_i32_le(&mut buf, sb + 88, ofs_tris);
        write_i32_le(&mut buf, sb + 96, ofs_st);
        write_i32_le(&mut buf, sb + 100, ofs_verts);
        write_i32_le(&mut buf, sb + 104, snext);
        let plan = validate_mesh(&buf, total).expect("exact MD3_MAX_FRAMES/MD3_MAX_VERTS must pass");
        assert_eq!(plan.numframes, WANT_MD3_MAX_FRAMES);
        assert_eq!(plan.totalverts, WANT_MD3_MAX_VERTS);
    }

    // Truncated quad.md3
    assert!(validate_mesh(QUAD_MD3, (QUAD_MD3.len() / 2) as i32).is_err());
    assert!(validate_mesh(QUAD_MD3, (QUAD_MD3.len() - 1) as i32).is_err());
}

#[test]
fn edge_cases_clamping_names_shaders_and_bounds() {
    // Frame 0: empty name with non-zero tail bytes; Frame 1: full 16 non-NUL bytes; Frame 2: empty.
    let f0_raw = b"\0TAIL_BYTES_1234";
    let f1_raw = b"0123456789ABCDEF";
    let f2_raw = b"";
    let frames = [
        FrameSpec {
            mins: [-2.0, 5.0, 1.0],
            maxs: [3.0, 8.0, 4.0],
            name: f0_raw,
        },
        FrameSpec {
            mins: [0.0, -9.0, 2.0],
            maxs: [10.0, 2.0, 3.0],
            name: f1_raw,
        },
        FrameSpec {
            mins: [1.0, 0.0, -7.0],
            maxs: [1.0, 1.0, 12.5],
            name: f2_raw,
        },
    ];

    // Surface 0 has empty shader name -> Surface 1's 64-byte non-NUL shader must be chosen.
    let full_64_shader = [b'S'; MD3_SHADER_NAME_LEN];
    let v0 = Md3Vertex {
        xyz: [64, 128, 192],
        normal: [10, 20],
    };
    let v1 = Md3Vertex {
        xyz: [-64, 0, 320],
        normal: [30, 40],
    };
    let v2 = Md3Vertex {
        xyz: [0, 256, -128],
        normal: [50, 60],
    };
    let surfaces = [
        SurfaceSpec {
            shader: Some(b""),
            // Out-of-range indices (-1 and 3 and INT_MAX) must clamp to 0.
            tris: vec![[-1, 1, 3], [i32::MAX, 2, i32::MIN]],
            sts: vec![[0.25, 0.75], [0.5, 0.5], [1.0, 0.0]],
            frames_verts: vec![vec![v0, v1, v2]; 3],
        },
        SurfaceSpec {
            shader: Some(&full_64_shader),
            tris: vec![[0, 1, 2]],
            sts: vec![[0.1, 0.2], [0.3, 0.4], [0.5, 0.6]],
            frames_verts: vec![vec![v2, v1, v0]; 3],
        },
        SurfaceSpec {
            shader: Some(b"ignored_later_shader"),
            tris: vec![[2, 1, 0]],
            sts: vec![[0.9, 0.8], [0.7, 0.6], [0.5, 0.4]],
            frames_verts: vec![vec![v1, v0, v2]; 3],
        },
    ];

    let data = build_md3(&frames, &surfaces);
    let plan = validate_mesh(&data, data.len() as i32).expect("synthetic model must validate");
    assert_eq!(&plan.shadername[..MD3_SHADER_NAME_LEN], &full_64_shader);
    assert_eq!(plan.shadername[MD3_SHADER_NAME_LEN], 0);
    assert_eq!(plan.totaltris, 4);
    assert_eq!(plan.poseverts, 12);

    let mut out = vec![0xEEu8; plan.hunksize as usize];
    let (mins, maxs) = emit_mesh_bytes(&data, &plan, &mut out);
    assert_eq!(mins, [-2.0, -9.0, -7.0]);
    assert_eq!(maxs, [10.0, 8.0, 12.5]);

    // Check frame 0 synthesized name + preserved post-NUL tail bytes.
    let f0_name_off = offset_of!(AliasHdr, frames) + offset_of!(MAliasFrameDesc, name);
    assert_eq!(&out[f0_name_off..f0_name_off + 7], b"frame0\0");
    assert_eq!(&out[f0_name_off + 7..f0_name_off + 15], b"YTES_123");
    assert_eq!(out[f0_name_off + 15], 0);

    // Check frame 1 truncated to 15 chars + NUL.
    let f1_name_off =
        offset_of!(AliasHdr, frames) + size_of::<MAliasFrameDesc>() + offset_of!(MAliasFrameDesc, name);
    assert_eq!(&out[f1_name_off..f1_name_off + 16], b"0123456789ABCDE\0");

    // Check frame 2 synthesized "frame2\0".
    let f2_name_off = offset_of!(AliasHdr, frames)
        + 2 * size_of::<MAliasFrameDesc>()
        + offset_of!(MAliasFrameDesc, name);
    assert_eq!(&out[f2_name_off..f2_name_off + 7], b"frame2\0");

    // Check clamped triangle indices in surface 0 tri 0: [-1, 1, 3] -> [0, 1, 0].
    let cbase = plan.commands_off as usize;
    assert_eq!(read_i32_ne(&out, cbase), 3);
    assert_eq!(read_f32_ne(&out, cbase + 4), 0.25); // v0.s
    assert_eq!(read_f32_ne(&out, cbase + 8), 0.75); // v0.t
    assert_eq!(read_f32_ne(&out, cbase + 12), 0.5); // v1.s
    assert_eq!(read_f32_ne(&out, cbase + 16), 0.5); // v1.t
    assert_eq!(read_f32_ne(&out, cbase + 20), 0.25); // clamped 3 -> v0.s
    assert_eq!(read_f32_ne(&out, cbase + 24), 0.75); // clamped 3 -> v0.t

    // Surface with out-of-range ofs_shaders is tolerated (shader ignored, model still loads).
    let mut bad_shader = build_md3(
        &[FrameSpec {
            mins: [0.0; 3],
            maxs: [1.0; 3],
            name: b"idle",
        }],
        &[SurfaceSpec {
            shader: Some(b"models/valid"),
            tris: vec![[0, 1, 2]],
            sts: vec![[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]],
            frames_verts: vec![vec![v0, v1, v2]],
        }],
    );
    let ofs_s0 = i32::from_le_bytes(bad_shader[100..104].try_into().unwrap()) as usize;
    let bad_shader_len = bad_shader.len() as i32;
    write_i32_le(&mut bad_shader, ofs_s0 + 92, bad_shader_len - MD3_SHADER_SIZE + 4);
    let plan2 = validate_mesh(&bad_shader, bad_shader.len() as i32)
        .expect("out-of-range ofs_shaders should simply skip shader name");
    assert_eq!(plan2.shadername[0], 0);
}

#[test]
fn ffi_exports_callbacks_and_messages() {
    let name = CString::new("models/test/quad.md3").unwrap();

    // 1. MD3_DecodeNormal including aliased input/output memory.
    let mut buf = [0u32; 3];
    let v = Md3Vertex {
        xyz: [100, -200, 300],
        normal: [64, 0],
    };
    unsafe {
        ptr::copy_nonoverlapping((&v as *const Md3Vertex).cast::<u8>(), buf.as_mut_ptr().cast(), 8);
        md3mesh::MD3_DecodeNormal(buf.as_ptr().cast::<Md3Vertex>(), buf.as_mut_ptr().cast::<[f32; 3]>());
    }
    let out_v: [f32; 3] = unsafe { *(buf.as_ptr().cast::<[f32; 3]>()) };
    assert!((out_v[0] - 1.0).abs() < 1e-6);
    assert!(out_v[1].abs() < 1e-6);
    assert!(out_v[2].abs() < 1e-6);

    // 2. Successful load via FFI with poisoned hunk memory.
    reset_rec(false, 0xA5);
    let mut mins = [99.0f32; 3];
    let mut maxs = [-99.0f32; 3];
    let ahdr = unsafe {
        md3mesh::MD3_LoadMesh(
            name.as_ptr(),
            QUAD_MD3.as_ptr(),
            QUAD_MD3.len() as c_int,
            &mut mins,
            &mut maxs,
        )
    };
    assert!(!ahdr.is_null());
    assert_eq!(mins, [-1.0, -1.0, 0.0]);
    assert_eq!(maxs, [1.0, 1.0, 2.0]);
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.hunk_requests.len(), 1);
        assert_eq!(rec.skin_calls.len(), 1);
        assert_eq!(rec.skin_calls[0].0, ahdr as usize);
        assert_eq!(rec.skin_calls[0].1, "models/test/quad.md3");
        assert_eq!(rec.skin_calls[0].2, "models/test/quad_front");
        assert_eq!(rec.prints.len(), 1);
        assert_eq!(rec.prints[0].0, print_flags::PRINT_DEVEL);
        assert_eq!(
            rec.prints[0].1,
            "MD3_LoadMesh: loaded models/test/quad.md3 (2 surfaces, 6 verts, 2 tris, 2 frames, 0 KB of poses)\n"
        );
    });

    // 3. Partial NULL out_mins / out_maxs must not write either vector.
    reset_rec(false, 0);
    let mut untouched_mins = [7.0f32; 3];
    let mut untouched_maxs = [8.0f32; 3];
    let p1 = unsafe {
        md3mesh::MD3_LoadMesh(
            name.as_ptr(),
            QUAD_MD3.as_ptr(),
            QUAD_MD3.len() as c_int,
            &mut untouched_mins,
            ptr::null_mut(),
        )
    };
    assert!(!p1.is_null());
    assert_eq!(untouched_mins, [7.0; 3]);
    let p2 = unsafe {
        md3mesh::MD3_LoadMesh(
            name.as_ptr(),
            QUAD_MD3.as_ptr(),
            QUAD_MD3.len() as c_int,
            ptr::null_mut(),
            &mut untouched_maxs,
        )
    };
    assert!(!p2.is_null());
    assert_eq!(untouched_maxs, [8.0; 3]);

    // 4. Hunk_Alloc failure returns NULL silently with no skin call or log.
    reset_rec(true, 0);
    let p_fail = unsafe {
        md3mesh::MD3_LoadMesh(
            name.as_ptr(),
            QUAD_MD3.as_ptr(),
            QUAD_MD3.len() as c_int,
            ptr::null_mut(),
            ptr::null_mut(),
        )
    };
    assert!(p_fail.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.hunk_requests.len(), 1);
        assert!(rec.skin_calls.is_empty());
        assert!(rec.prints.is_empty());
    });

    // 5. Error routing flags & messages (PRINT_DEVEL vs PRINT_NORMAL).
    reset_rec(false, 0);
    let p_small = unsafe {
        md3mesh::MD3_LoadMesh(name.as_ptr(), ptr::null(), 0, ptr::null_mut(), ptr::null_mut())
    };
    assert!(p_small.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.prints.len(), 1);
        assert_eq!(rec.prints[0].0, print_flags::PRINT_DEVEL);
        assert_eq!(
            rec.prints[0].1,
            "MD3_LoadMesh: models/test/quad.md3 is too small to be an .md3\n"
        );
    });

    reset_rec(false, 0);
    let mut bad_ident = QUAD_MD3.to_vec();
    write_i32_le(&mut bad_ident, 0, 0x1122_3344);
    let p_ident = unsafe {
        md3mesh::MD3_LoadMesh(
            name.as_ptr(),
            bad_ident.as_ptr(),
            bad_ident.len() as c_int,
            ptr::null_mut(),
            ptr::null_mut(),
        )
    };
    assert!(p_ident.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.prints.len(), 1);
        assert_eq!(rec.prints[0].0, print_flags::PRINT_DEVEL);
        assert_eq!(
            rec.prints[0].1,
            "MD3_LoadMesh: models/test/quad.md3 is not an .md3\n"
        );
    });

    reset_rec(false, 0);
    let mut bad_ver = QUAD_MD3.to_vec();
    write_i32_le(&mut bad_ver, 4, 99);
    let p_ver = unsafe {
        md3mesh::MD3_LoadMesh(
            name.as_ptr(),
            bad_ver.as_ptr(),
            bad_ver.len() as c_int,
            ptr::null_mut(),
            ptr::null_mut(),
        )
    };
    assert!(p_ver.is_null());
    REC.with(|r| {
        let rec = r.borrow();
        assert_eq!(rec.prints.len(), 1);
        assert_eq!(rec.prints[0].0, print_flags::PRINT_NORMAL);
        assert_eq!(
            rec.prints[0].1,
            "MD3_LoadMesh: models/test/quad.md3 is version 99, expected 15\n"
        );
    });
}

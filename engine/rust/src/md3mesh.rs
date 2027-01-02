// SPDX-License-Identifier: GPL-2.0-or-later
//
// md3mesh.rs -- Quake III .md3 loader, translated from
// engine/h2shared/md3mesh.c.
//
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_void};
use core::ptr;
use core::slice;

use crate::libc_ffi::CON_Printf;
use crate::print_flags::{PRINT_DEVEL, PRINT_NORMAL};

pub use core_md3::{AliasHdr, Md3Vertex};

extern "C" {
    fn Hunk_Alloc(size: c_int) -> *mut c_void;
    fn Mod_LoadMeshSkin(hdr: *mut AliasHdr, modelname: *const c_char, shader: *const c_char);
}

#[forbid(unsafe_code)]
pub(crate) mod core_md3 {
    use core::ffi::{c_char, c_int};
    use core::mem::{offset_of, size_of};

    use crate::libm_math::{cos, sin};

    // On-disk MD3 format constants from engine/h2shared/gl_model.h.
    pub const MD3_IDENT: i32 =
        ((b'3' as i32) << 24) + ((b'P' as i32) << 16) + ((b'D' as i32) << 8) + (b'I' as i32);
    pub const MD3_VERSION: i32 = 15;
    pub const MD3_MAX_FRAMES: i32 = 1024;
    pub const MD3_MAX_SURFACES: i32 = 32;
    pub const MD3_MAX_VERTS: i32 = 4096;
    pub const MD3_MAX_TRIANGLES: i32 = 8192;
    pub const MD3_LOAD_MAX_TRIS: i32 = MD3_MAX_TRIANGLES * 4;
    pub const MD3_MAX_POSEVERTS: i32 = 65535;

    // On-disk MD3 binary structure sizes (little-endian, packed naturally).
    pub const MD3_HEADER_SIZE: i32 = 108;
    pub const MD3_FRAME_SIZE: i32 = 56;
    pub const MD3_SURFACE_SIZE: i32 = 108;
    pub const MD3_SHADER_SIZE: i32 = 68;
    pub const MD3_SHADER_NAME_LEN: usize = 64;
    pub const MD3_TRIANGLE_SIZE: i32 = 12;
    pub const MD3_ST_SIZE: i32 = 8;
    pub const MD3_VERTEX_SIZE: i32 = 8;

    // Alias header constants from engine/h2shared/gl_model.h and common/genmodel.h.
    pub const ALIAS_IDENT: i32 =
        (b'A' as i32) | ((b'L' as i32) << 8) | ((b'S' as i32) << 16) | ((b'2' as i32) << 24);
    pub const ALIAS_VERSION_H2: i32 = 8;
    pub const PV_MD3: i32 = 1;
    pub const ST_SYNC: i32 = 0;
    pub const MAX_QPATH: usize = 64;
    pub const MAX_SKINS: usize = 32;
    pub const FRAME_NAME_LEN: usize = 16;

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct Md3Vertex {
        pub xyz: [i16; 3],
        pub normal: [u8; 2],
    }

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct Trivertx {
        pub v: [u8; 3],
        pub lightnormalindex: u8,
    }

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq)]
    pub struct MAliasFrameDesc {
        pub firstpose: c_int,
        pub numposes: c_int,
        pub interval: f32,
        pub bboxmin: Trivertx,
        pub bboxmax: Trivertx,
        pub frame: c_int,
        pub name: [c_char; FRAME_NAME_LEN],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct AliasHdr {
        pub ident: c_int,
        pub version: c_int,
        pub scale: [f32; 3],
        pub scale_origin: [f32; 3],
        pub boundingradius: f32,
        pub eyeposition: [f32; 3],
        pub numskins: c_int,
        pub skinwidth: c_int,
        pub skinheight: c_int,
        pub numverts: c_int,
        pub numtris: c_int,
        pub numframes: c_int,
        pub synctype: c_int,
        pub flags: c_int,
        pub size: f32,

        pub numposes: c_int,
        pub poseverts: c_int,
        pub posedata: c_int,
        pub commands: c_int,
        pub poseverttype: c_int,

        pub numbones: c_int,
        pub boneinfo: c_int,
        pub bindpose: c_int,
        pub boneposedata: c_int,
        pub triangledata: c_int,

        pub mesh_skin: [c_char; MAX_QPATH],
        pub mesh_skin_pending: u8,
        pub skin_wateralpha: u8,
        pub gl_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_fb_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_norm_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_gloss_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_orm: [[c_int; 4]; MAX_SKINS],
        pub gl_reflect_texturenum: [[u32; 4]; MAX_SKINS],
        pub gpu_mesh: c_int,
        pub gpu_mesh_gen: c_int,
        pub frames: [MAliasFrameDesc; 1],
    }

    const _: () = {
        assert!(size_of::<Md3Vertex>() == MD3_VERTEX_SIZE as usize);
        assert!(size_of::<Trivertx>() == 4);
        assert!(size_of::<MAliasFrameDesc>() == 40);
        assert!(size_of::<AliasHdr>() == 3312);
        assert!(offset_of!(AliasHdr, mesh_skin) == 124);
        assert!(offset_of!(AliasHdr, gl_texturenum) == 192);
        assert!(offset_of!(AliasHdr, gpu_mesh) == 3264);
        assert!(offset_of!(AliasHdr, frames) == 3272);
    };

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub enum LoadError {
        TooSmall,
        BadIdent,
        BadVersion { version: i32 },
        HeaderCountsOutOfRange { numframes: i32, numsurfaces: i32 },
        HeaderOffsetsOutsideFile,
        SurfacePastEnd { surface: i32 },
        SurfaceBadIdent { surface: i32 },
        SurfaceFrameMismatch {
            surface: i32,
            sframes: i32,
            header_frames: i32,
        },
        SurfaceCountsOutOfRange {
            surface: i32,
            sverts: i32,
            stris: i32,
        },
        SurfaceOffsetsOutsideFile { surface: i32 },
        TooManyTris { totaltris: i32 },
        TooManyPoseVerts { poseverts: i32 },
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct ValidatedMesh {
        pub numframes: i32,
        pub numsurfaces: i32,
        pub ofs_frames: i32,
        pub ofs_surfaces: i32,
        pub totalverts: i32,
        pub totaltris: i32,
        pub poseverts: i32,
        pub numcommands: i32,
        pub header_size: i32,
        pub commands_off: i32,
        pub posedata_off: i32,
        pub hunksize: i32,
        pub shadername: [u8; MD3_SHADER_NAME_LEN + 1],
    }

    impl ValidatedMesh {
        pub const fn pose_kb(&self) -> i32 {
            (self.numframes * self.poseverts * MD3_VERTEX_SIZE) >> 10
        }
    }

    /// Overflow-safe bounds test matching C `MD3_RangeFits`:
    /// checks `[ofs, ofs + bytes)` lies inside `[0, size]`.
    #[inline]
    pub fn range_fits(ofs: i32, bytes: i32, size: i32) -> bool {
        ofs >= 0 && bytes >= 0 && ofs <= size && bytes <= size - ofs
    }

    #[inline]
    fn read_i32_le(buf: &[u8], off: usize) -> i32 {
        i32::from_le_bytes([buf[off], buf[off + 1], buf[off + 2], buf[off + 3]])
    }

    #[inline]
    fn read_f32_le(buf: &[u8], off: usize) -> f32 {
        f32::from_le_bytes([buf[off], buf[off + 1], buf[off + 2], buf[off + 3]])
    }

    #[inline]
    fn write_i32_ne(buf: &mut [u8], off: usize, val: i32) {
        buf[off..off + 4].copy_from_slice(&val.to_ne_bytes());
    }

    #[inline]
    fn write_f32_ne(buf: &mut [u8], off: usize, val: f32) {
        buf[off..off + 4].copy_from_slice(&val.to_ne_bytes());
    }

    #[inline]
    fn write_vec3_ne(buf: &mut [u8], off: usize, v: [f32; 3]) {
        write_f32_ne(buf, off, v[0]);
        write_f32_ne(buf, off + 4, v[1]);
        write_f32_ne(buf, off + 8, v[2]);
    }

    /// Decode one little-endian on-disk `md3Vertex_t` (8 bytes) into host order.
    /// `normal[0]` is longitude, `normal[1]` is latitude.
    #[inline]
    pub fn read_vertex(bytes: &[u8]) -> Md3Vertex {
        let x = i16::from_le_bytes([bytes[0], bytes[1]]);
        let y = i16::from_le_bytes([bytes[2], bytes[3]]);
        let z = i16::from_le_bytes([bytes[4], bytes[5]]);
        let packed = u16::from(bytes[6]) | (u16::from(bytes[7]) << 8);
        Md3Vertex {
            xyz: [x, y, z],
            normal: [(packed & 0xff) as u8, ((packed >> 8) & 0xff) as u8],
        }
    }

    /// CPU twin of `MD3_DecodeNormal` in `salias_inst_vert.glsl`.
    /// Preserves C's exact float/double promotions (`sin`/`cos` return `double`).
    pub fn decode_normal(v: &Md3Vertex) -> [f32; 3] {
        const SCALE: f32 = (core::f64::consts::PI / 128.0) as f32;
        let lng = (v.normal[0] as f32) * SCALE;
        let lat = (v.normal[1] as f32) * SCALE;
        let sinlng = sin(f64::from(lng)) as f32;
        [
            (f64::from(sinlng) * cos(f64::from(lat))) as f32,
            (f64::from(sinlng) * sin(f64::from(lat))) as f32,
            cos(f64::from(lng)) as f32,
        ]
    }

    /// Pass one: validate the header and every surface, extract the first
    /// non-empty shader name, and compute output layout offsets.
    pub fn validate_mesh(buffer: &[u8], size: i32) -> Result<ValidatedMesh, LoadError> {
        if size < MD3_HEADER_SIZE || (buffer.len() as u64) < (size as u64) {
            return Err(LoadError::TooSmall);
        }

        let ident = read_i32_le(buffer, 0);
        if ident != MD3_IDENT {
            return Err(LoadError::BadIdent);
        }

        let version = read_i32_le(buffer, 4);
        if version != MD3_VERSION {
            return Err(LoadError::BadVersion { version });
        }

        let numframes = read_i32_le(buffer, 76);
        let numsurfaces = read_i32_le(buffer, 84);
        let ofs_frames = read_i32_le(buffer, 92);
        let ofs_surfaces = read_i32_le(buffer, 100);

        if !(1..=MD3_MAX_FRAMES).contains(&numframes)
            || !(1..=MD3_MAX_SURFACES).contains(&numsurfaces)
        {
            return Err(LoadError::HeaderCountsOutOfRange {
                numframes,
                numsurfaces,
            });
        }

        if !range_fits(ofs_frames, numframes * MD3_FRAME_SIZE, size)
            || ofs_surfaces < 0
            || ofs_surfaces >= size
        {
            return Err(LoadError::HeaderOffsetsOutsideFile);
        }

        let mut shadername = [0u8; MD3_SHADER_NAME_LEN + 1];
        let mut totalverts: i32 = 0;
        let mut totaltris: i32 = 0;
        let mut sofs: i32 = ofs_surfaces;

        for s in 0..numsurfaces {
            if !range_fits(sofs, MD3_SURFACE_SIZE, size) {
                return Err(LoadError::SurfacePastEnd { surface: s });
            }
            let sbase = sofs as usize;
            if read_i32_le(buffer, sbase) != MD3_IDENT {
                return Err(LoadError::SurfaceBadIdent { surface: s });
            }

            let sframes = read_i32_le(buffer, sbase + 72);
            let nshaders = read_i32_le(buffer, sbase + 76);
            let sverts = read_i32_le(buffer, sbase + 80);
            let stris = read_i32_le(buffer, sbase + 84);
            let ofs_tris = read_i32_le(buffer, sbase + 88);
            let ofs_shaders = read_i32_le(buffer, sbase + 92);
            let ofs_st = read_i32_le(buffer, sbase + 96);
            let ofs_verts = read_i32_le(buffer, sbase + 100);
            let snext = read_i32_le(buffer, sbase + 104);

            if sframes != numframes {
                return Err(LoadError::SurfaceFrameMismatch {
                    surface: s,
                    sframes,
                    header_frames: numframes,
                });
            }
            if !(1..=MD3_MAX_VERTS).contains(&sverts) || !(1..=MD3_MAX_TRIANGLES).contains(&stris) {
                return Err(LoadError::SurfaceCountsOutOfRange {
                    surface: s,
                    sverts,
                    stris,
                });
            }

            let remain = size - sofs;
            if snext < MD3_SURFACE_SIZE
                || !range_fits(sofs, snext, size)
                || ofs_tris < 0
                || ofs_st < 0
                || ofs_verts < 0
                || !range_fits(ofs_tris, stris * MD3_TRIANGLE_SIZE, remain)
                || !range_fits(ofs_st, sverts * MD3_ST_SIZE, remain)
                || !range_fits(ofs_verts, numframes * sverts * MD3_VERTEX_SIZE, remain)
            {
                return Err(LoadError::SurfaceOffsetsOutsideFile { surface: s });
            }

            if shadername[0] == 0
                && nshaders > 0
                && ofs_shaders >= 0
                && range_fits(ofs_shaders, MD3_SHADER_SIZE, remain)
            {
                let sh_off = sbase + ofs_shaders as usize;
                shadername[..MD3_SHADER_NAME_LEN]
                    .copy_from_slice(&buffer[sh_off..sh_off + MD3_SHADER_NAME_LEN]);
                shadername[MD3_SHADER_NAME_LEN] = 0;
            }

            totalverts += sverts;
            totaltris += stris;
            sofs += snext;
        }

        if totaltris > MD3_LOAD_MAX_TRIS {
            return Err(LoadError::TooManyTris { totaltris });
        }

        let poseverts = totaltris * 3;
        let numcommands = totaltris * 7 + 1;

        if poseverts > MD3_MAX_POSEVERTS {
            return Err(LoadError::TooManyPoseVerts { poseverts });
        }

        let header_size =
            size_of::<AliasHdr>() as i32 + (numframes - 1) * size_of::<MAliasFrameDesc>() as i32;
        let commands_off = header_size;
        let posedata_off = commands_off + numcommands * size_of::<c_int>() as i32;
        let hunksize = posedata_off + numframes * poseverts * MD3_VERTEX_SIZE;

        Ok(ValidatedMesh {
            numframes,
            numsurfaces,
            ofs_frames,
            ofs_surfaces,
            totalverts,
            totaltris,
            poseverts,
            numcommands,
            header_size,
            commands_off,
            posedata_off,
            hunksize,
            shadername,
        })
    }

    /// Compute the union of every frame's own bounding box in model units.
    pub fn compute_bounds(buffer: &[u8], plan: &ValidatedMesh) -> ([f32; 3], [f32; 3]) {
        let frames_base = plan.ofs_frames as usize;
        let mut mins = [
            read_f32_le(buffer, frames_base),
            read_f32_le(buffer, frames_base + 4),
            read_f32_le(buffer, frames_base + 8),
        ];
        let mut maxs = [
            read_f32_le(buffer, frames_base + 12),
            read_f32_le(buffer, frames_base + 16),
            read_f32_le(buffer, frames_base + 20),
        ];

        for f in 1..plan.numframes as usize {
            let fr_off = frames_base + f * MD3_FRAME_SIZE as usize;
            for axis in 0..3 {
                let lo = read_f32_le(buffer, fr_off + axis * 4);
                let hi = read_f32_le(buffer, fr_off + 12 + axis * 4);
                if lo < mins[axis] {
                    mins[axis] = lo;
                }
                if hi > maxs[axis] {
                    maxs[axis] = hi;
                }
            }
        }

        (mins, maxs)
    }

    /// Pass two: write the complete `aliashdr_t`, frame descriptors, GL command
    /// list, and command-list-ordered pose array into `out` (length `plan.hunksize`),
    /// returning the union of all frame bounding boxes.
    pub fn emit_mesh_bytes(
        buffer: &[u8],
        plan: &ValidatedMesh,
        out: &mut [u8],
    ) -> ([f32; 3], [f32; 3]) {
        let header_size = plan.header_size as usize;
        out[..header_size].fill(0);

        write_i32_ne(out, offset_of!(AliasHdr, ident), ALIAS_IDENT);
        write_i32_ne(out, offset_of!(AliasHdr, version), ALIAS_VERSION_H2);
        write_vec3_ne(out, offset_of!(AliasHdr, scale), [1.0, 1.0, 1.0]);
        write_vec3_ne(out, offset_of!(AliasHdr, scale_origin), [0.0, 0.0, 0.0]);
        write_i32_ne(out, offset_of!(AliasHdr, numverts), plan.poseverts);
        write_i32_ne(out, offset_of!(AliasHdr, numtris), plan.totaltris);
        write_i32_ne(out, offset_of!(AliasHdr, numframes), plan.numframes);
        write_i32_ne(out, offset_of!(AliasHdr, synctype), ST_SYNC);
        write_i32_ne(out, offset_of!(AliasHdr, numposes), plan.numframes);
        write_i32_ne(out, offset_of!(AliasHdr, poseverts), plan.poseverts);
        write_i32_ne(out, offset_of!(AliasHdr, posedata), plan.posedata_off);
        write_i32_ne(out, offset_of!(AliasHdr, commands), plan.commands_off);
        write_i32_ne(out, offset_of!(AliasHdr, poseverttype), PV_MD3);

        let frames_dst_base = offset_of!(AliasHdr, frames);
        let frame_desc_size = size_of::<MAliasFrameDesc>();
        let frames_src_base = plan.ofs_frames as usize;

        for f in 0..plan.numframes as usize {
            let dst = frames_dst_base + f * frame_desc_size;
            let src = frames_src_base + f * MD3_FRAME_SIZE as usize;

            write_i32_ne(out, dst + offset_of!(MAliasFrameDesc, firstpose), f as i32);
            write_i32_ne(out, dst + offset_of!(MAliasFrameDesc, numposes), 1);
            write_f32_ne(out, dst + offset_of!(MAliasFrameDesc, interval), 0.1f32);
            write_i32_ne(out, dst + offset_of!(MAliasFrameDesc, frame), f as i32);

            let name_off = dst + offset_of!(MAliasFrameDesc, name);
            let copy_len = FRAME_NAME_LEN - 1;
            out[name_off..name_off + copy_len].copy_from_slice(&buffer[src + 40..src + 40 + copy_len]);
            out[name_off + copy_len] = 0;
            if out[name_off] == 0 {
                let mut num_buf = [0u8; 16];
                let start = crate::prepend_decimal(&mut num_buf, f as i64);
                let digits = &num_buf[start..];
                out[name_off..name_off + 5].copy_from_slice(b"frame");
                out[name_off + 5..name_off + 5 + digits.len()].copy_from_slice(digits);
                out[name_off + 5 + digits.len()] = 0;
            }
        }

        let mut cmd_off = plan.commands_off as usize;
        let posedata_base = plan.posedata_off as usize;
        let poseverts = plan.poseverts as usize;
        let numframes = plan.numframes as usize;

        let mut v_cursor = 0usize;
        let mut sbase = plan.ofs_surfaces as usize;

        for _ in 0..plan.numsurfaces {
            let sverts = read_i32_le(buffer, sbase + 80);
            let stris = read_i32_le(buffer, sbase + 84) as usize;
            let tris_base = sbase + read_i32_le(buffer, sbase + 88) as usize;
            let st_base = sbase + read_i32_le(buffer, sbase + 96) as usize;
            let vtx_base = sbase + read_i32_le(buffer, sbase + 100) as usize;
            let snext = read_i32_le(buffer, sbase + 104) as usize;

            for t in 0..stris {
                write_i32_ne(out, cmd_off, 3);
                cmd_off += 4;

                let tri_off = tris_base + t * MD3_TRIANGLE_SIZE as usize;
                for c in 0..3 {
                    let mut vi = read_i32_le(buffer, tri_off + c * 4);
                    if vi < 0 || vi >= sverts {
                        vi = 0;
                    }
                    let vi_u = vi as usize;

                    let st_off = st_base + vi_u * MD3_ST_SIZE as usize;
                    let s_bits = read_i32_le(buffer, st_off);
                    let t_bits = read_i32_le(buffer, st_off + 4);
                    write_i32_ne(out, cmd_off, s_bits);
                    cmd_off += 4;
                    write_i32_ne(out, cmd_off, t_bits);
                    cmd_off += 4;

                    for f in 0..numframes {
                        let in_off =
                            vtx_base + (f * sverts as usize + vi_u) * MD3_VERTEX_SIZE as usize;
                        let out_off =
                            posedata_base + (f * poseverts + v_cursor) * MD3_VERTEX_SIZE as usize;
                        let vert = read_vertex(&buffer[in_off..in_off + MD3_VERTEX_SIZE as usize]);
                        out[out_off..out_off + 2].copy_from_slice(&vert.xyz[0].to_ne_bytes());
                        out[out_off + 2..out_off + 4].copy_from_slice(&vert.xyz[1].to_ne_bytes());
                        out[out_off + 4..out_off + 6].copy_from_slice(&vert.xyz[2].to_ne_bytes());
                        out[out_off + 6] = vert.normal[0];
                        out[out_off + 7] = vert.normal[1];
                    }
                    v_cursor += 1;
                }
            }

            sbase += snext;
        }
        write_i32_ne(out, cmd_off, 0);

        compute_bounds(buffer, plan)
    }
}

/// # Safety
/// `name` must be a valid NUL-terminated C string for the duration of this call.
unsafe fn report_load_error(name: *const c_char, err: core_md3::LoadError) {
    use core_md3::{LoadError, MD3_LOAD_MAX_TRIS, MD3_VERSION};

    // SAFETY: every branch passes a static NUL-terminated format string whose
    // conversion specifiers match the supplied C arguments and `name`.
    unsafe {
        match err {
            LoadError::TooSmall => {
                CON_Printf(
                    PRINT_DEVEL,
                    c"MD3_LoadMesh: %s is too small to be an .md3\n".as_ptr(),
                    name,
                );
            }
            LoadError::BadIdent => {
                CON_Printf(
                    PRINT_DEVEL,
                    c"MD3_LoadMesh: %s is not an .md3\n".as_ptr(),
                    name,
                );
            }
            LoadError::BadVersion { version } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s is version %d, expected %d\n".as_ptr(),
                    name,
                    version as c_int,
                    MD3_VERSION as c_int,
                );
            }
            LoadError::HeaderCountsOutOfRange {
                numframes,
                numsurfaces,
            } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s has %d frames and %d surfaces, out of range\n".as_ptr(),
                    name,
                    numframes as c_int,
                    numsurfaces as c_int,
                );
            }
            LoadError::HeaderOffsetsOutsideFile => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s has offsets outside the file\n".as_ptr(),
                    name,
                );
            }
            LoadError::SurfacePastEnd { surface } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s surface %d runs past the end\n".as_ptr(),
                    name,
                    surface as c_int,
                );
            }
            LoadError::SurfaceBadIdent { surface } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s surface %d has a bad ident\n".as_ptr(),
                    name,
                    surface as c_int,
                );
            }
            LoadError::SurfaceFrameMismatch {
                surface,
                sframes,
                header_frames,
            } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s surface %d has %d frames, header says %d\n".as_ptr(),
                    name,
                    surface as c_int,
                    sframes as c_int,
                    header_frames as c_int,
                );
            }
            LoadError::SurfaceCountsOutOfRange {
                surface,
                sverts,
                stris,
            } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s surface %d has %d verts and %d tris, out of range\n"
                        .as_ptr(),
                    name,
                    surface as c_int,
                    sverts as c_int,
                    stris as c_int,
                );
            }
            LoadError::SurfaceOffsetsOutsideFile { surface } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s surface %d has offsets outside the file\n".as_ptr(),
                    name,
                    surface as c_int,
                );
            }
            LoadError::TooManyTris { totaltris } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s has %d triangles, more than this engine carries (%d)\n"
                        .as_ptr(),
                    name,
                    totaltris as c_int,
                    MD3_LOAD_MAX_TRIS as c_int,
                );
            }
            LoadError::TooManyPoseVerts { poseverts } => {
                CON_Printf(
                    PRINT_NORMAL,
                    c"MD3_LoadMesh: %s needs %d pose vertices, past the 65535 the index buffer holds\n"
                        .as_ptr(),
                    name,
                    poseverts as c_int,
                );
            }
        }
    }
}

/// # Safety
/// `v` must be aligned and readable as one `Md3Vertex`, and `out` must be
/// aligned and writable for three `f32` components. `v` and `out` may alias.
#[no_mangle]
pub unsafe extern "C" fn MD3_DecodeNormal(v: *const Md3Vertex, out: *mut [f32; 3]) {
    // SAFETY: copy input vertex by value before writing potentially aliased `out`.
    let vert = unsafe { *v };
    let normal = core_md3::decode_normal(&vert);
    // SAFETY: caller supplies three writable `f32` slots at `out`.
    unsafe { out.write(normal) };
}

/// # Safety
/// `name` must be null or a valid NUL-terminated C string. When `size > 0` and
/// `buffer` is non-null, `buffer` must point to at least `size` readable bytes
/// that remain immutable for the duration of this call. `out_mins` and
/// `out_maxs` must each be null or aligned and writable for three `f32`
/// components. Must be called on the client main thread where `Hunk_Alloc`,
/// `Mod_LoadMeshSkin`, and `CON_Printf` are serialized.
#[no_mangle]
pub unsafe extern "C" fn MD3_LoadMesh(
    name: *const c_char,
    buffer: *const u8,
    size: c_int,
    out_mins: *mut [f32; 3],
    out_maxs: *mut [f32; 3],
) -> *mut AliasHdr {
    let safe_name = if name.is_null() { c"".as_ptr() } else { name };
    let (data, effective_size): (&[u8], i32) = if buffer.is_null() || size <= 0 {
        (&[], if buffer.is_null() { 0 } else { size })
    } else {
        // SAFETY: caller guarantees `buffer` points to `size` readable bytes.
        (unsafe { slice::from_raw_parts(buffer, size as usize) }, size)
    };

    let plan = match core_md3::validate_mesh(data, effective_size) {
        Ok(plan) => plan,
        Err(err) => {
            // SAFETY: `safe_name` is a valid NUL-terminated C string.
            unsafe { report_load_error(safe_name, err) };
            return ptr::null_mut();
        }
    };

    // SAFETY: `plan.hunksize` is positive and validated against all format ceilings;
    // `Hunk_Alloc` returns null or a suitably aligned block of `plan.hunksize` bytes.
    let raw = unsafe { Hunk_Alloc(plan.hunksize as c_int) };
    if raw.is_null() {
        return ptr::null_mut();
    }

    let (mins, maxs) = {
        // SAFETY: `raw` is a fresh exclusive hunk block of `plan.hunksize` bytes;
        // the mutable slice ends before any C callback (`Mod_LoadMeshSkin`).
        let out_bytes = unsafe { slice::from_raw_parts_mut(raw.cast::<u8>(), plan.hunksize as usize) };
        core_md3::emit_mesh_bytes(data, &plan, out_bytes)
    };

    if !out_mins.is_null() && !out_maxs.is_null() {
        // SAFETY: both `out_mins` and `out_maxs` are non-null writable vec3_t pointers;
        // local copies allow safe writes even if the pointers alias.
        unsafe {
            out_mins.write(mins);
            out_maxs.write(maxs);
        }
    }

    let ahdr = raw.cast::<AliasHdr>();
    // SAFETY: `ahdr` is fully initialized with no active Rust borrows, `safe_name`
    // and `plan.shadername` are NUL-terminated C strings.
    unsafe {
        Mod_LoadMeshSkin(ahdr, safe_name, plan.shadername.as_ptr().cast::<c_char>());
        CON_Printf(
            PRINT_DEVEL,
            c"MD3_LoadMesh: loaded %s (%d surfaces, %d verts, %d tris, %d frames, %d KB of poses)\n"
                .as_ptr(),
            safe_name,
            plan.numsurfaces as c_int,
            plan.totalverts as c_int,
            plan.totaltris as c_int,
            plan.numframes as c_int,
            plan.pose_kb() as c_int,
        );
    }

    ahdr
}

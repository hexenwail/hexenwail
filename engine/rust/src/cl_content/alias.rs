// SPDX-License-Identifier: GPL-2.0-or-later
//
// MDL and Raven's expanded MDL loaders from engine/h2shared/gl_model.c and model.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// C owns the buffer and renderer storage. Only validated byte ranges escape
// the reader: GL borrows the poses, software copies them to relocatable hunks.

use core::ffi::{c_char, CStr};
use core::{ptr, slice};

const MAX_FRAMES: i32 = 256;
const IDPO: i32 = i32::from_le_bytes(*b"IDPO");
const RAPO: i32 = i32::from_le_bytes(*b"RAPO");
const TRUNCATED: &CStr = c"truncated alias model";
type Result<T, E = &'static CStr> = core::result::Result<T, E>;

#[repr(C)]
pub struct Reader {
    data: *mut u8,
    left: usize,
    software: i32,
    poses: i32,
    mins: [f32; 3],
    maxs: [f32; 3],
}

// Host-endian newmdl_t for either format. Never overlay it on file bytes:
// GL accepts odd-sized skins, so even the next type word can be unaligned.
#[repr(C)]
pub struct Model {
    ident: i32,
    version: i32,
    scale: [f32; 3],
    origin: [f32; 3],
    radius: f32,
    eye: [f32; 3],
    skins: i32,
    width: i32,
    height: i32,
    verts: i32,
    tris: i32,
    frames: i32,
    sync: i32,
    flags: i32,
    size: f32,
    st: i32,
}

#[repr(C)]
pub struct Skin {
    kind: i32,
    count: i32,
    intervals: *const u8,
    pixels: *mut u8,
}

#[repr(C)]
pub struct Triangle {
    front: i32,
    verts: [u16; 3],
    st: [u16; 3],
}

#[repr(C)]
pub struct Pose {
    min: [u8; 4],
    max: [u8; 4],
    verts: *mut u8,
}

#[repr(C)]
pub struct Frame {
    kind: i32,
    first: i32,
    count: i32,
    interval: f32,
    intervals: *const u8,
    min: [u8; 4],
    max: [u8; 4],
    name: [u8; 16],
}

impl Reader {
    // The C caller supplies a live, writable range. Check products before
    // advancing, including on wasm32 where count * stride can wrap usize.
    fn take(&mut self, count: i32, stride: usize) -> Result<*mut u8> {
        let len = (count as usize).checked_mul(stride).ok_or(TRUNCATED)?;
        self.left = self.left.checked_sub(len).ok_or(TRUNCATED)?;
        let data = self.data;
        self.data = unsafe { data.add(len) };
        Ok(data)
    }

    fn bytes<const N: usize>(&mut self) -> Result<[u8; N]> {
        Ok(unsafe { self.take(1, N)?.cast::<[u8; N]>().read() })
    }

    fn int(&mut self) -> Result<i32> {
        Ok(i32::from_le_bytes(self.bytes()?))
    }

    fn float(&mut self) -> Result<f32> {
        Ok(f32::from_le_bytes(self.bytes()?))
    }

    fn vec3(&mut self) -> Result<[f32; 3]> {
        Ok([self.float()?, self.float()?, self.float()?])
    }

    fn header(&mut self) -> Result<Model> {
        let ident = self.int()?;
        let version = self.int()?;
        match ident {
            IDPO if version == 6 || version == 8 => (),
            RAPO if version == 50 => (),
            IDPO => return Err(c"wrong version number (expected 8 or 6)"),
            RAPO => return Err(c"wrong version number (expected 50)"),
            _ => return Err(c"not an alias file"),
        }
        let mut model = Model {
            ident,
            version,
            scale: self.vec3()?,
            origin: self.vec3()?,
            radius: self.float()?,
            eye: self.vec3()?,
            skins: self.int()?,
            width: self.int()?,
            height: self.int()?,
            verts: self.int()?,
            tris: self.int()?,
            frames: self.int()?,
            sync: self.int()?,
            flags: self.int()?,
            size: (self.float()? as f64 * (1.0 / 11.0)) as f32,
            st: 0,
        };
        model.st = if ident == RAPO { self.int()? } else { model.verts };

        // These counts size allocations in C; none may be used before validation.
        if !(1..=MAX_FRAMES).contains(&model.frames) {
            return Err(c"Invalid # of frames");
        }
        if !(1..=2000).contains(&model.verts) {
            return Err(c"Invalid # of vertices");
        }
        if !(1..=2000).contains(&model.st) {
            return Err(c"Invalid # of ST vertices");
        }
        if !(1..=2048).contains(&model.tris) {
            return Err(c"Invalid # of triangles");
        }
        let soft = self.software != 0;
        if model.skins < 1 || (!soft && model.skins > 32) {
            return Err(c"Invalid # of skins");
        }
        if model.height > if soft { 480 } else { 2048 } {
            return Err(c"skin too tall");
        }
        if model.width <= 0 || model.height <= 0 || model.width.checked_mul(model.height).is_none() {
            return Err(c"invalid skin dimensions");
        }
        if soft && model.width & 3 != 0 {
            return Err(c"skinwidth not multiple of 4");
        }
        if model.skins as usize > self.left / (4 + (model.width * model.height) as usize) {
            return Err(TRUNCATED);
        }
        Ok(model)
    }

    fn skin(&mut self, size: i32) -> Result<Skin> {
        let kind = self.int()?;
        let (count, intervals) = if kind == 0 {
            (1, ptr::null())
        } else {
            let count = self.int()?;
            if count < 1 {
                return Err(c"Invalid # of group skins");
            }
            (count, self.take(count, 4)? as *const u8)
        };
        Ok(Skin {
            kind,
            count,
            intervals,
            pixels: self.take(count, size as usize)?,
        })
    }

    fn triangle(&mut self, model: &Model) -> Result<Triangle> {
        let front = self.int()?;
        let mut verts = [0; 3];
        let mut st = [0; 3];
        let invalid = c"triangle index out of range";
        if model.ident == RAPO {
            for (indices, limit) in [(&mut verts, model.verts), (&mut st, model.st)] {
                for index in indices {
                    *index = u16::from_le_bytes(self.bytes()?);
                    if i32::from(*index) >= limit {
                        return Err(invalid);
                    }
                }
            }
        } else {
            for index in &mut verts {
                let value = self.int()?;
                // Check the original signed index before narrowing it.
                if !(0..model.verts).contains(&value) {
                    return Err(invalid);
                }
                *index = value as u16;
            }
            st = verts;
        }
        Ok(Triangle { front, verts, st })
    }

    fn bbox(&mut self) -> Result<[u8; 4]> {
        let mut v = self.bytes()?;
        v[3] = 0; // The normal index is unused in a bounding box.
        Ok(v)
    }

    unsafe fn frame(&mut self, model: &Model, poses: *mut Pose) -> Result<Frame> {
        let mut frame = Frame {
            kind: self.int()?,
            first: self.poses,
            count: 1,
            interval: 0.0,
            intervals: ptr::null(),
            min: [0; 4],
            max: [0; 4],
            name: [0; 16],
        };
        let soft = self.software != 0;
        if frame.kind != 0 {
            frame.count = self.int()?;
            // Only GL flattens all poses into one fixed-size table.
            let limit = if soft { MAX_FRAMES } else { MAX_FRAMES - self.poses };
            if !(1..=limit).contains(&frame.count) {
                return Err(c"Invalid # of group frames");
            }
            frame.min = self.bbox()?;
            frame.max = self.bbox()?;
            frame.intervals = self.take(frame.count, 4)?;
            // GL uses just the first interval; software consumes the whole table.
            frame.interval = f32::from_le_bytes(frame.intervals.cast::<[u8; 4]>().read());
        } else if !soft && self.poses >= MAX_FRAMES {
            return Err(c"too many poses");
        }
        if self.poses == 0 {
            self.mins = [32768.0; 3];
            self.maxs = [-32768.0; 3];
        }
        for i in 0..frame.count {
            let min = self.bbox()?;
            let max = self.bbox()?;
            let name = self.bytes::<16>()?;
            if frame.kind == 0 {
                frame.min = min;
                frame.max = max;
            }
            // Software leaves the last group member's name on the frame;
            // GL leaves grouped names empty. Names need not contain a NUL.
            if frame.kind == 0 || soft {
                frame.name[..15].copy_from_slice(&name[..15]);
            }
            let verts = self.take(model.verts, 4)?;
            for vertex in slice::from_raw_parts(verts.cast::<[u8; 4]>(), model.verts as usize) {
                for (axis, &v) in vertex[..3].iter().enumerate() {
                    let coord = f32::from(v) * model.scale[axis] + model.origin[axis];
                    if coord < self.mins[axis] {
                        self.mins[axis] = coord;
                    }
                    if coord > self.maxs[axis] {
                        self.maxs[axis] = coord;
                    }
                }
            }
            poses.add(i as usize).write(Pose { min, max, verts });
        }
        self.poses += frame.count;
        Ok(frame)
    }
}

fn status(result: Result<()>) -> *const c_char {
    result.err().map_or(ptr::null(), CStr::as_ptr)
}

// Safety contract (cl_alias.h): the input cursor names the remaining file;
// subsequent calls use the validated header and corresponding C allocations.
// Output storage may be uninitialized and does not overlap the input.
#[no_mangle]
pub unsafe extern "C" fn CL_AliasHeader(reader: &mut Reader, out: *mut Model) -> *const c_char {
    status(reader.header().map(|model| out.write(model)))
}

#[no_mangle]
pub unsafe extern "C" fn CL_AliasSkin(reader: &mut Reader, size: i32, out: *mut Skin) -> *const c_char {
    status(reader.skin(size).map(|skin| out.write(skin)))
}

#[no_mangle]
pub unsafe extern "C" fn CL_AliasIntervals(data: *const u8, count: i32, out: *mut f32) -> *const c_char {
    for i in 0..count as usize {
        let interval = f32::from_le_bytes(data.cast::<[u8; 4]>().add(i).read());
        if interval <= 0.0 {
            return c"interval <= 0".as_ptr();
        }
        out.add(i).write(interval);
    }
    ptr::null()
}

#[no_mangle]
pub unsafe extern "C" fn CL_AliasMesh(
    reader: &mut Reader,
    model: &Model,
    st: *mut [i32; 3],
    triangles: *mut Triangle,
) -> *const c_char {
    status((|| {
        let shift = if reader.software != 0 { 16 } else { 0 };
        for i in 0..model.st as usize {
            st.add(i).write([reader.int()?, reader.int()? << shift, reader.int()? << shift]);
        }
        for i in 0..model.tris as usize {
            triangles.add(i).write(reader.triangle(model)?);
        }
        Ok(())
    })())
}

#[no_mangle]
pub unsafe extern "C" fn CL_AliasFrame(
    reader: &mut Reader,
    model: &Model,
    out: *mut Frame,
    poses: *mut Pose,
) -> *const c_char {
    status(reader.frame(model, poses).map(|frame| out.write(frame)))
}

// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Run the live H2 entry point, not just decode(), with an isolated renderer
// and mixer trace. scripts/check-hw-tent.sh builds both decal configurations.
#![allow(non_snake_case, non_upper_case_globals)]

use std::cell::RefCell;
use std::ffi::{c_char, CStr};
use std::ptr;

#[allow(dead_code)]
pub(crate) const fn align_up(x: usize, align: usize) -> usize {
    (x + align - 1) & !(align - 1)
}
#[allow(dead_code)]
pub type Vec3 = [f32; 3];
#[allow(dead_code)]
pub type Text = *const core::ffi::c_char;

#[path = "../../src/sizebuf.rs"] mod sizebuf;
#[path = "../../src/msg_io.rs"] mod msg_io;
#[path = "../../src/stream_kind.rs"] mod stream_kind;
#[path = "../../src/cl_debris.rs"] mod cl_debris;
#[path = "../../src/cl_visible.rs"] mod cl_visible;
#[allow(unused_imports)]
#[path = "../../src/cl_tent.rs"] mod cl_tent;

#[test]
fn chunk_trails_use_renderer_ids_and_stop_on_contact() {
    use cl_debris::ChunkTrails::{Hexen2, HexenWorld};

    // Use the material bytes, not model indices: green flesh shares acid's trail.
    for (material, h2, hw) in [(4, 17, 2), (18, 8, 8), (21, 16, 18), (22, 1, 1), (23, 16, 18)] {
        assert_eq!(Hexen2.trail(material, true), Some(h2));
        assert_eq!(HexenWorld.trail(material, true), Some(hw));
        let resting = (material == 22).then_some(1);
        assert_eq!(Hexen2.trail(material, false), resting);
        assert_eq!(HexenWorld.trail(material, false), resting);
    }
    for material in [2, 24, 25, 255] {
        assert_eq!(Hexen2.trail(material, true), None);
        assert_eq!(HexenWorld.trail(material, true), None);
    }
}

// Only the checked ABI: callbacks return to the caller even on cancellation.
mod vm_callback {
    pub type VmResult<T> = Result<T, ()>;
    pub fn status(code: i32) -> VmResult<()> { if code == 0 { Ok(()) } else { Err(()) } }
}
#[macro_export]
macro_rules! vm_export {
    ($old:ident, $checked:ident, $body:ident($($arg:ident: $ty:ty),*)) => {
        #[no_mangle]
        pub unsafe extern "C" fn $checked($($arg: $ty),*) -> i32 {
            // SAFETY: the fixture initializes the message, mixer and renderer
            // before invoking the checked entry, as the live host does.
            unsafe { $body($($arg),*) }.is_err() as i32
        }
    };
}
extern "C" { fn CL_TryParseTEnt() -> i32; }
#[no_mangle] static mut net_message: sizebuf::SizeBufC = unsafe { std::mem::zeroed() };
#[no_mangle] static mut vec3_origin: [f32; 3] = [0.0; 3];
#[no_mangle] static mut r_partscript_live: i32 = 0;

// A mounted Quake has its own explosion sample, but not the ricochet.
const EXP: &CStr = c"weapons/r_exp3.wav";
const QEXP: &CStr = c"quake:weapons/r_exp3.wav";
const RIC: &CStr = c"weapons/ric2.wav";
mod quakefs {
    use super::*;
    pub unsafe fn FS_QuakeMode() -> i32 { 1 }
    pub unsafe fn FS_FileExists(name: *const c_char, _: *mut u8) -> i32 {
        (CStr::from_ptr(name) == c"sound/weapons/r_exp3.wav") as i32
    }
}
static mut CANCEL_RIC: bool = false;
thread_local! { static LOADS: RefCell<Vec<Vec<u8>>> = const { RefCell::new(Vec::new()) }; }
#[no_mangle]
unsafe extern "C" fn Host_TryPrecacheSound(name: *const c_char, out: *mut *mut u8) -> i32 {
    let sample = CStr::from_ptr(name);
    LOADS.with_borrow_mut(|calls| calls.push(sample.to_bytes().to_vec()));
    if CANCEL_RIC && sample == RIC { return 1; }
    *out = [EXP, QEXP, RIC].into_iter().find(|&s| s == sample)
        .map_or(ptr::null_mut(), |s| s.as_ptr().cast_mut().cast());
    0
}

#[derive(Debug, PartialEq)]
enum Event {
    Decal(i32), Script(&'static CStr), Particles(i32, i32), Roll,
    Blast, Light(f32, Option<[f32; 4]>), Blob, Sound(&'static CStr), Invalid,
}
use Event::*;
thread_local! { static TRACE: RefCell<Vec<Event>> = const { RefCell::new(Vec::new()) }; }
fn record(pos: [f32; 3], event: Event) {
    TRACE.with_borrow_mut(|t| t.push(if pos == [1.0, -2.0, 0.5] { event } else { Invalid }));
}
#[cfg(not(feature = "platform_web_soft"))]
#[no_mangle]
extern "C" fn R_AddDecal(pos: &[f32; 3], kind: i32) { record(*pos, Decal(kind)); }
#[no_mangle]
unsafe extern "C" fn R_PartScript_Effect(name: *const c_char, pos: &[f32; 3], dir: *const [f32; 3],
                                         count: f32, color: i32) -> i32 {
    record(*pos, if dir.is_null() && count == 1.0 && color == -1 {
        Script(CStr::from_ptr(name))
    } else { Invalid });
    (r_partscript_live == 2) as i32
}
#[no_mangle]
extern "C" fn R_RunParticleEffect(pos: &[f32; 3], dir: *mut [f32; 3], color: i32, count: i32) {
    record(*pos, if dir == &raw mut vec3_origin { Particles(color, count) } else { Invalid });
}
#[no_mangle]
extern "C" fn R_ParticleExplosion(pos: &[f32; 3]) { record(*pos, Blast); }
#[no_mangle]
extern "C" fn R_BlobExplosion(pos: &[f32; 3]) { record(*pos, Blob); }
mod cl_entities {
    pub unsafe fn temporary_light(pos: [f32; 3], radius: f32, color: Option<[f32; 4]>) {
        super::record(pos, super::Light(radius, color));
    }
}
#[no_mangle]
extern "C" fn rand() -> i32 {
    TRACE.with_borrow_mut(|t| {
        let roll = if t.last() == Some(&Roll) { 2 } else { 5 };
        t.push(Roll);
        roll
    })
}
static mut cancel_sound: bool = false;
#[no_mangle]
unsafe extern "C" fn Host_TrySound(ent: i32, ch: i32, sample: *mut u8, pos: *mut f32,
                                   volume: f32, attenuation: f32) -> i32 {
    record(*pos.cast::<[f32; 3]>(), if (ent, ch, volume, attenuation) == (-1, 0, 1.0, 1.0) {
        Sound(CStr::from_ptr(sample.cast()))
    } else { Invalid });
    cancel_sound as i32
}

// No world entities or streams in these packets.
mod cl_storage {
    pub struct Entity { pub model: *mut u8, pub origin: [f32; 3] }
    pub static mut cl_entities: [Entity; 0] = [];
}
mod cl_stream {
    use super::cl_tent::Effect;
    pub unsafe fn beam(_: &Effect) { unreachable!() }
    pub unsafe fn wire_stream(_: &Effect) -> Result<(), ()> { unreachable!() }
}
#[no_mangle] extern "C" fn CON_Printf() { unreachable!() }
#[no_mangle] extern "C" fn R_LavaSplash(_: *mut [f32; 3]) { unreachable!() }
#[no_mangle] extern "C" fn R_TeleportSplash(_: *mut [f32; 3]) { unreachable!() }

unsafe fn check(id: u8, expected: &[Event]) {
    use msg_io::*;
    let mut packet = [id, 8, 0, 240, 255, 4, 0, 0x5a];
    net_message.data = packet.as_mut_ptr();
    net_message.maxsize = packet.len() as i32;
    for len in 1..=6 {
        net_message.cursize = len;
        MSG_BeginReading();
        assert_eq!(CL_TryParseTEnt(), 0);
        assert_eq!((msg_badread, msg_readcount), (1, 1 + ((len - 1) & !1)));
        assert!(TRACE.take().is_empty(), "type {id}, short length {len}");
    }
    net_message.cursize = net_message.maxsize;
    MSG_BeginReading();
    assert_eq!(CL_TryParseTEnt(), cancel_sound as i32);
    assert_eq!((msg_badread, msg_readcount, MSG_ReadByte()), (0, 7, 0x5a));
    let expected = if cfg!(feature = "platform_web_soft") && matches!(expected.first(), Some(Decal(_))) {
        &expected[1..]
    } else { expected };
    assert_eq!(TRACE.take(), expected, "type {id}");
}

#[test]
fn h2_impacts() {
    unsafe {
        CANCEL_RIC = true;
        assert_eq!(cl_tent::CL_TryPrecacheTEntSounds(), 1);
        let order = [QEXP, c"weapons/tink1.wav", c"weapons/ric1.wav", RIC, c"weapons/ric3.wav", EXP]
            .map(CStr::to_bytes);
        assert_eq!(LOADS.take(), &order[..4]);
        CANCEL_RIC = false;
        assert_eq!(cl_tent::CL_TryPrecacheTEntSounds(), 0);
        assert_eq!(LOADS.take(), order);
        for (id, script, color, count) in [
            (0, c"te_spike", 0, 10), (1, c"te_superspike", 0, 20),
            (2, c"te_gunshot", 0, 20), (7, c"te_wizspike", 20, 30),
            (8, c"te_knightspike", 226, 20), (128, c"te_spike", 0, 10),
        ] {
            for mode in 0..=2 {
                r_partscript_live = mode;
                let mut expected = vec![Decal(0)];
                if mode != 0 { expected.push(Script(script)); }
                if mode != 2 { expected.push(Particles(color, count)); }
                if matches!(id, 0 | 1 | 128) { expected.extend([Roll, Roll, Sound(RIC)]); }
                check(id, &expected);
            }
        }
        for (blast, tar, sample) in [(3, 4, EXP), (131, 132, QEXP)] {
            check(blast, &[Decal(2), Blast, Light(350.0, Some([0.8, 0.2, 0.2, 0.7])), Sound(sample)]);
            check(tar, &[Blob, Sound(sample)]);
        }
        cancel_sound = true;
        check(4, &[Blob, Sound(EXP)]);
    }
}

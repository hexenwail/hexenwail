// SPDX-License-Identifier: GPL-3.0-or-later
// Desktop loader policy from gl_vidsdl.c, gl_postprocess.c, gl_shader.c,
// gl_programcache.h and rg_device.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
// Copyright (C) 2005-2016  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.
//
// The GL context and typed dispatch slots belong to the video thread. SDL
// keeps the GL library until video shutdown. A Vulkan probe, in contrast,
// releases its own SDL reference and temporary instance before returning.
// Neither GLES/WebGL nor software clients link this module.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_void, CStr};
use core::ptr::{null, null_mut};

type Str = *const c_char;
type Handle = *mut c_void;
// SDL_FunctionPointer is only a carrier. Calls through resolved GL/Vulkan
// addresses use the actual signature and APIENTRY / VKAPI_CALL, not SDLCALL.
type Proc = Option<unsafe extern "C" fn()>;

extern "C" {
    fn SDL_GL_LoadLibrary(name: Str) -> bool;
    fn SDL_GL_GetProcAddress(name: Str) -> Proc;
    fn SDL_GL_GetCurrentContext() -> Handle;
    fn SDL_GL_ExtensionSupported(name: Str) -> bool;
    fn FS_MakePath_BUF(base: c_int, error: *mut c_int, buf: *mut c_char, size: usize, path: Str) -> *mut c_char;
    fn Sys_FileType(path: Str) -> c_int;
    fn CON_Printf(flags: u32, format: Str, ...);
    static mut glGetString_fp: Proc;
}

#[forbid(unsafe_code)]
pub(crate) fn bare_name(name: &[u8]) -> bool {
    !name.contains(&b'/') && !(cfg!(windows) && (name.contains(&b'\\') || name.get(1) == Some(&b':')))
}

/// Return the selected name for the GL report, borrowing the caller's path
/// buffer on a retry. Never reinterpret an explicit path relative to basedir.
///
/// # Safety
/// Run on the SDL video thread. `name` is null or a C string and `local`
/// a separate writable `size`-byte path buffer. Keep both live through
/// logging and use of the returned pointer.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_open(name: Str, local: *mut c_char, size: usize) -> Str {
    const FS_BASEDIR: c_int = 0;
    const FS_ENT_FILE: c_int = 1;
    use crate::print_flags::PRINT_SAFE;
    // SAFETY: SDL accepts null to select the default library.
    if unsafe { SDL_GL_LoadLibrary(name) } {
        return if name.is_null() { c"SDL default".as_ptr() } else { name };
    }
    // SAFETY: a non-null path is terminated. End the borrow before FS calls.
    if name.is_null() || !bare_name(unsafe { CStr::from_ptr(name) }.to_bytes()) {
        return null();
    }
    // SAFETY: FS writes a terminated path to the caller's separate buffer.
    let kind = unsafe {
        FS_MakePath_BUF(FS_BASEDIR, null_mut(), local, size, name);
        Sys_FileType(local)
    };
    if kind & FS_ENT_FILE == 0 {
        return null();
    }
    // SAFETY: both %s arguments are live C strings; PRINT_SAFE does not
    // enter engine error recovery, and no path is borrowed across logging.
    unsafe { CON_Printf(PRINT_SAFE, c"WARNING: Could not load OpenGL library %s. Trying %s.\n".as_ptr(), name, local) };
    // SAFETY: retry with the same terminated local path on the SDL thread.
    if unsafe { SDL_GL_LoadLibrary(local) } { local } else { null() }
}

// Match the two signed decimal conversions of "%d.%d". Whitespace may
// precede each number but not the dot; vendor suffixes are ignored.
#[forbid(unsafe_code)]
fn decimal(mut input: &[u8]) -> Option<(i32, &[u8])> {
    while let [b' ' | b'\t'..=b'\r', rest @ ..] = input { input = rest; }
    let (negative, mut digits) = match input {
        [b'-', rest @ ..] => (true, rest),
        [b'+', rest @ ..] => (false, rest),
        _ => (false, input),
    };
    let mut number = 0i32;
    let start = digits.len();
    while let [digit @ b'0'..=b'9', rest @ ..] = digits {
        number = number.checked_mul(10)?.checked_sub((digit - b'0') as i32)?;
        digits = rest;
    }
    if digits.len() == start { return None; }
    Some((if negative { number } else { number.checked_neg()? }, digits))
}

#[forbid(unsafe_code)]
fn version_supported(input: &[u8]) -> Option<bool> {
    let (major, rest) = decimal(input)?;
    let (minor, _) = decimal(rest.strip_prefix(b".")?)?;
    Some((major, minor) >= (4, 3))
}

/// # Safety
/// `text` must be null or a live GL_VERSION C string.
pub(crate) unsafe fn desktop_43(text: Str) -> Option<bool> {
    if text.is_null() { return None; }
    // SAFETY: the current context keeps its version string alive.
    version_supported(unsafe { CStr::from_ptr(text) }.to_bytes())
}

/// The fallback probe must not publish a pointer from a rejected context.
///
/// # Safety
/// `context` is null or current on the video thread; `why` is a separate
/// writable `size`-byte buffer that may be returned as a diagnostic.
#[cfg(feature = "platform_vulkan")]
#[no_mangle]
pub unsafe extern "C" fn hw_gl_probe(context: Handle, why: *mut c_char, size: usize) -> Str {
    extern "C" {
        fn SDL_GetError() -> Str;
        fn q_snprintf(dest: *mut c_char, size: usize, format: Str, ...) -> c_int;
    }
    const GL_VERSION: u32 = 0x1f02;
    const GL_RENDERER: u32 = 0x1f01;
    if context.is_null() {
        // SAFETY: SDL returns a live error string for %s; the caller bounds the output.
        unsafe { q_snprintf(why, size, c"no OpenGL 4.3 context (%s)".as_ptr(), SDL_GetError()) };
        return why;
    }
    type GetString = unsafe extern "system" fn(u32) -> *const u8;
    // SAFETY: the current desktop context resolves glGetString with the
    // APIENTRY signature above. A missing function stays None.
    let get = unsafe {
        core::mem::transmute::<Proc, Option<GetString>>(SDL_GL_GetProcAddress(c"glGetString".as_ptr()))
    };
    // SAFETY: GL_VERSION and GL_RENDERER are valid for glGetString, whose
    // returned strings remain valid while this context is current.
    let query = |key| get.map_or(null(), |f| unsafe { f(key).cast::<c_char>() });
    let version = query(GL_VERSION);
    // SAFETY: query returned null or a live C string.
    if unsafe { desktop_43(version) } == Some(true) {
        return null();
    }
    let renderer = query(GL_RENDERER);
    let version = if version.is_null() { c"of unknown version".as_ptr() } else { version };
    let renderer = if renderer.is_null() { c"an unknown renderer".as_ptr() } else { renderer };
    // SAFETY: both %s arguments are terminated and disjoint from the bounded output.
    unsafe {
        q_snprintf(why, size, c"the OpenGL context is %s on %s, and 4.3 is required".as_ptr(), version, renderer);
    }
    why
}

/// Identify even a GDI GL 1.1 context before requesting driver entry points.
/// C logs the identity between these two calls and raises errors only on return.
///
/// # Safety
/// The video thread must have exclusive access to the GL dispatch slots.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_bootstrap(context: Handle) -> Str {
    // SAFETY: SDL's current-context query runs on the owning thread.
    if context.is_null() || unsafe { SDL_GL_GetCurrentContext() != context } {
        return c"The OpenGL context is not current.".as_ptr();
    }
    // SAFETY: the requested context is current and the symbol is terminated.
    let get = unsafe { SDL_GL_GetProcAddress(c"glGetString".as_ptr()) };
    // SAFETY: publish the opaque pointer to its matching C slot.
    unsafe { glGetString_fp = get };
    if get.is_none() { c"glGetString not found in GL library".as_ptr() } else { null() }
}

// gl_func.h supplies the exact target's required entries, including glDrawBuffer
// only for DRAW_PROGRESSBARS. Each slot holds a nullable native function pointer.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Entry {
    name: Str,
    error: Str,
    slot: *mut Proc,
}

/// # Safety
/// Run with a current context and a null or terminated version string.
/// `entries` must describe `count` readable records with live C strings
/// and separate initialized, exclusively writable function pointer slots.
/// The error strings must outlive the use of any returned diagnostic.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_core(version: Str, entries: *const Entry, count: usize) -> Str {
    // SAFETY: the caller keeps the context's version string live.
    match unsafe { desktop_43(version) } {
        None => return c"Could not determine the desktop OpenGL version.".as_ptr(),
        Some(false) => return c"The OpenGL context is too old.".as_ptr(),
        Some(true) => (),
    }
    for index in 0..count {
        // SAFETY: copy one descriptor in bounds, without borrowing the
        // caller's table across a driver lookup.
        let entry = unsafe { *entries.add(index) };
        // SAFETY: the matching C slot holds a nullable native function pointer.
        if unsafe { (*entry.slot).is_none() } {
            // SAFETY: the name is terminated and the context is current.
            let proc = unsafe { SDL_GL_GetProcAddress(entry.name) };
            // SAFETY: this thread exclusively owns the matching slot.
            unsafe { *entry.slot = proc };
            if proc.is_none() {
                return entry.error;
            }
        }
    }
    null()
}

// The optional table is resolved in groups at different points in renderer
// startup. Finish each group even when one of its required members is missing.
macro_rules! load {
    ($($name:ident),+ $(,)?) => {$(
        extern "C" {
            #[link_name = concat!(stringify!($name), "_fp")]
            static mut $name: Proc;
        }
        // SAFETY: the video thread owns each C slot, paired by symbol
        // name with a terminated lookup on the current GL context.
        unsafe { $name = SDL_GL_GetProcAddress(concat!(stringify!($name), "\0").as_ptr().cast()) };
    )+};
}

#[forbid(unsafe_code)]
fn missing<const N: usize>(required: [Proc; N]) -> bool {
    required.iter().any(Option::is_none)
}

/// # Safety
/// The video thread owns the current context and its dispatch slots.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_active_texture() -> bool {
    load!(glActiveTexture);
    // SAFETY: inspect the slot just initialized on this thread by value.
    !missing(unsafe { [glActiveTexture] })
}

/// # Safety
/// The video thread owns the current context and its dispatch slots.
/// `debug` must point to a writable, separate debug callback slot.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_shaders(debug: *mut Proc) -> bool {
    load!(
        glCreateShader, glDeleteShader, glShaderSource, glCompileShader, glGetShaderiv,
        glGetShaderInfoLog, glCreateProgram, glDeleteProgram, glAttachShader, glLinkProgram,
        glUseProgram, glGetProgramiv, glGetProgramInfoLog, glGetUniformLocation, glUniform1i,
        glBindAttribLocation, glGenBuffers, glDeleteBuffers, glBindBuffer, glBufferData,
        glBufferSubData, glGetBufferSubData, glGenVertexArrays, glDeleteVertexArrays,
        glBindVertexArray, glVertexAttribPointer, glEnableVertexAttribArray, glDisableVertexAttribArray,
        glVertexAttrib4f, glDrawArrays, glDrawElements, glDrawElementsInstanced, glVertexAttribDivisor,
        glVertexAttribIPointer, glVertexAttribFormat, glVertexAttribBinding, glBindVertexBuffer,
        glGetUniformBlockIndex, glUniformBlockBinding, glGetActiveUniformBlockiv, glBindBufferRange,
        glDispatchCompute, glMemoryBarrier, glMultiDrawElementsIndirect, glDrawElementsIndirect,
        glFramebufferTextureLayer, glMultiDrawElements, glBindImageTexture, glTexStorage2D,
        glBindBufferBase, glMinSampleShading, glBlendFunci, glDrawBuffers, glClearBufferfv,
        glClipControl, glGenQueries, glDeleteQueries, glQueryCounter, glGetQueryObjectui64v,
        glGetQueryObjectiv, glBufferStorage, glMapBufferRange, glUnmapBuffer, glFenceSync,
        glDeleteSync, glClientWaitSync, glWaitSync, glBindBuffersRange,
    );
    // SAFETY: copy the required slots only after resolving the entire group.
    let required = unsafe {
        [glCreateShader, glShaderSource, glCompileShader, glCreateProgram, glAttachShader,
         glLinkProgram, glUseProgram, glGetUniformLocation, glUniform1i]
    };
    if missing(required) {
        return false;
    }
    // SAFETY: optional lookup writes only the supplied callback slot.
    unsafe { *debug = SDL_GL_GetProcAddress(c"glDebugMessageCallback".as_ptr()) };
    true
}

/// # Safety
/// The video thread owns the current context and its dispatch slots.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_framebuffers() -> bool {
    load!(
        glGenFramebuffers, glDeleteFramebuffers, glBindFramebuffer, glFramebufferTexture2D,
        glFramebufferRenderbuffer, glCheckFramebufferStatus, glGenRenderbuffers, glDeleteRenderbuffers,
        glBindRenderbuffer, glRenderbufferStorage, glRenderbufferStorageMultisample,
        glTexImage2DMultisample, glBlitFramebuffer,
    );
    // SAFETY: read only the just-initialized video thread slots by value.
    let required = unsafe {
        [glGenFramebuffers, glDeleteFramebuffers, glBindFramebuffer, glFramebufferTexture2D,
         glFramebufferRenderbuffer, glCheckFramebufferStatus, glGenRenderbuffers,
         glDeleteRenderbuffers, glBindRenderbuffer, glRenderbufferStorage]
    };
    if missing(required) {
        return false;
    }
    load!(glTexImage3D);
    true
}

/// # Safety
/// Call on the video thread with a current GL context and three writable
/// consecutive native function pointer slots at `out`.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_cache(out: *mut Proc) {
    for (i, name) in [c"glProgramBinary", c"glGetProgramBinary", c"glProgramParameteri"].iter().enumerate() {
        // SAFETY: three static names map to the three caller-provided slots.
        unsafe { *out.add(i) = SDL_GL_GetProcAddress(name.as_ptr()) };
    }
}

/// # Safety
/// Run on the video thread with the GL context current. Use the returned
/// pointer only for that context and with the extension's APIENTRY signature.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_threads() -> Proc {
    for (extension, name) in [
        (c"GL_KHR_parallel_shader_compile", c"glMaxShaderCompilerThreadsKHR"),
        (c"GL_ARB_parallel_shader_compile", c"glMaxShaderCompilerThreadsARB"),
    ] {
        // SAFETY: both names are static C strings for this context.
        if unsafe { SDL_GL_ExtensionSupported(extension.as_ptr()) } {
            // SAFETY: the extension was advertised on the current context.
            let proc = unsafe { SDL_GL_GetProcAddress(name.as_ptr()) };
            if proc.is_some() {
                return proc;
            }
        }
    }
    None
}

#[cfg(feature = "platform_vulkan")]
mod vulkan {
    use super::*;
    use core::mem::{size_of, transmute};

    // Vulkan 1.0 ABI. No Vulkan SDK or link-time dependency is required.
    type Lookup = unsafe extern "system" fn(Handle, Str) -> Proc;
    type Create = unsafe extern "system" fn(*const InstanceInfo, *const c_void, *mut Handle) -> c_int;
    type Destroy = unsafe extern "system" fn(Handle, *const c_void);
    type Enumerate = unsafe extern "system" fn(Handle, *mut u32, *mut Handle) -> c_int;
    type Extensions = unsafe extern "system" fn(Str, *mut u32, *mut Extension) -> c_int;
    type Features = unsafe extern "system" fn(Handle, *mut u32);
    type Properties = unsafe extern "system" fn(Handle, *mut DeviceProperties);
    type FormatProperties = unsafe extern "system" fn(Handle, c_int, *mut FormatFeatures);

    #[repr(C)]
    struct InstanceInfo {
        stype: c_int,
        next: *const c_void,
        flags: u32,
        app: *const c_void,
        layer_count: u32,
        layers: *const Str,
        extension_count: u32,
        extensions: *const Str,
    }

    #[repr(C)]
    struct Extension {
        name: [c_char; 256],
        spec_version: u32,
    }

    // As in rg_device.c, reserve 2048 bytes for the entire properties write.
    // limits starts at offset 296, aligned for VkDeviceSize.
    #[repr(C, align(8))]
    struct DeviceProperties {
        identity: [u32; 5],
        name: [c_char; 256],
        uuid: [u8; 16],
        padding: u32,
        max_1d: u32,
        max_2d: u32,
        rest: [u8; 2048 - 304],
    }
    const _: () = assert!(core::mem::offset_of!(DeviceProperties, name) == 20);
    const _: () = assert!(core::mem::offset_of!(DeviceProperties, max_2d) == 300);

    #[repr(C)]
    #[derive(Default)]
    struct FormatFeatures {
        linear: u32,
        optimal: u32,
        buffer: u32,
    }

    // The renderer consumes bits by index, so keep one shared SDL/VkFormat map.
    #[repr(C)]
    struct Format {
        sdl: c_int,
        vk: c_int,
    }

    extern "C" {
        static RGV_DEPTH_FORMATS: [Format; 5];
        static RGV_BLEND_FORMATS: [Format; 3];
        fn SDL_Vulkan_LoadLibrary(path: Str) -> bool;
        fn SDL_Vulkan_GetVkGetInstanceProcAddr() -> Proc;
        fn SDL_Vulkan_UnloadLibrary();
        fn SDL_calloc(count: usize, size: usize) -> *mut c_void;
        fn SDL_free(mem: *mut c_void);
    }

    // Both Vulkan name fields reserve their final byte for termination,
    // including when a driver fills the entire array.
    #[forbid(unsafe_code)]
    fn named(field: &[c_char; 256], target: &CStr) -> bool {
        field[..255].iter().map(|&b| b as u8).take_while(|&b| b != 0)
            .eq(target.to_bytes().iter().copied())
    }

    /// # Safety
    /// `enumerate` is vkEnumerateInstanceExtensionProperties from the live
    /// SDL Vulkan library and respects the supplied output capacity.
    unsafe fn portability(enumerate: Extensions, name: &CStr) -> bool {
        let mut n = 0;
        // SAFETY: null layer and properties request only the extension count.
        if unsafe { enumerate(null(), &mut n, null_mut()) } != 0 || n == 0 {
            return false;
        }
        // SAFETY: calloc returns null or aligned zeroed storage for n records.
        let props = unsafe { SDL_calloc(n as usize, size_of::<Extension>()) }.cast::<Extension>();
        if props.is_null() {
            return false;
        }
        // SAFETY: n holds the allocated capacity. VK_INCOMPLETE also
        // reports the number actually written, at most that capacity.
        let status = unsafe { enumerate(null(), &mut n, props) };
        let enabled = if status >= 0 {
            // SAFETY: the returned prefix is initialized in one SDL allocation.
            let extensions = unsafe { core::slice::from_raw_parts(props, n as usize) };
            extensions.iter().any(|ext| named(&ext.name, name))
        } else {
            false
        };
        // SAFETY: no extension borrow remains; pair the successful SDL_calloc.
        unsafe { SDL_free(props.cast()) };
        enabled
    }

    struct Library;
    impl Drop for Library {
        fn drop(&mut self) {
            // SAFETY: one guard per successful SDL load; all queries and
            // instance destruction finish before its reference is released.
            unsafe { SDL_Vulkan_UnloadLibrary() }
        }
    }

    // Both probes resolve destroy and enumerate before the probe-specific
    // functions, even when an earlier lookup failed. Creation may fail without
    // a valid instance, in which case only the library reference is released.
    /// # Safety
    /// Run on the SDL video thread with a conforming Vulkan loader. `probe`
    /// must not destroy or retain the instance, devices or entry points.
    unsafe fn with_instance(
        portable: bool,
        probe: impl FnOnce(Lookup, Handle, Option<Enumerate>) -> c_int,
    ) -> Option<c_int> {
        // SAFETY: null selects the platform loader on the owning SDL thread.
        if !unsafe { SDL_Vulkan_LoadLibrary(null()) } {
            return None;
        }
        let _library = Library;
        // SAFETY: SDL returns vkGetInstanceProcAddr, or null. Its Vulkan
        // calling convention is `system`, and the guard keeps it loaded.
        let lookup = unsafe { transmute::<Proc, Option<Lookup>>(SDL_Vulkan_GetVkGetInstanceProcAddr()) }?;
        // SAFETY: vkCreateInstance is global (null instance) and has the
        // declared Vulkan 1.0 Create signature.
        let create = unsafe {
            transmute::<Proc, Option<Create>>(lookup(null_mut(), c"vkCreateInstance".as_ptr()))
        };
        let mut info = InstanceInfo {
            stype: 1, // VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO
            next: null(), flags: 0, app: null(), layer_count: 0, layers: null(),
            extension_count: 0, extensions: null(),
        };
        let ext = c"VK_KHR_portability_enumeration";
        let names = [ext.as_ptr()];
        if portable {
            // SAFETY: this global symbol has the Vulkan Extensions signature.
            let enumerate = unsafe {
                transmute::<Proc, Option<Extensions>>(lookup(null_mut(), c"vkEnumerateInstanceExtensionProperties".as_ptr()))
            };
            // SAFETY: use the resolved function while its loader is retained.
            if enumerate.is_some_and(|f| unsafe { portability(f, ext) }) {
                info.flags = 1; // VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
                info.extension_count = 1;
                info.extensions = names.as_ptr();
            }
        }
        let mut instance = null_mut();
        let create = create?;
        // SAFETY: info refers only to live names or null; use Vulkan's default
        // allocator and a single writable instance slot.
        if unsafe { create(&info, null(), &mut instance) } != 0 || instance.is_null() {
            return None;
        }
        // SAFETY: resolve both Vulkan 1.0 instance commands on this live
        // instance. The nullable carriers match the typed system ABI slots.
        let (destroy, enumerate) = unsafe {
            let destroy = lookup(instance, c"vkDestroyInstance".as_ptr());
            let enumerate = lookup(instance, c"vkEnumeratePhysicalDevices".as_ptr());
            (transmute::<Proc, Option<Destroy>>(destroy), transmute::<Proc, Option<Enumerate>>(enumerate))
        };
        let result = probe(lookup, instance, enumerate);
        if let Some(destroy) = destroy {
            // SAFETY: probe is finished and creation used the default allocator.
            unsafe { destroy(instance, null()) };
        }
        Some(result)
    }

    #[forbid(unsafe_code)]
    fn format_mask(formats: &[Format], feature: u32, query: impl Fn(c_int) -> FormatFeatures) -> u32 {
        let mut mask = 0x8000_0000; // RGV_ASKED: distinguish unsupported from unqueried
        for (bit, format) in formats.iter().enumerate() {
            let fp = query(format.vk);
            if fp.optimal & feature != 0 {
                mask |= 1 << bit;
            }
        }
        mask
    }

    /// # Safety
    /// Call on the SDL video thread. `name` is null or a C string that
    /// remains live throughout probing. Both masks must be initialized,
    /// writable and separate from the name and driver data.
    #[no_mangle]
    pub unsafe extern "C" fn RG_VulkanMax2D(name: Str, depth: *mut u32, blend: *mut u32) -> c_int {
        if name.is_null() {
            return 0;
        }
        let probe = |lookup: Lookup, instance: Handle, enumerate: Option<Enumerate>| {
            // SAFETY: with_instance keeps the instance and loader alive.
            // Resolve both Vulkan 1.0 commands with their exact signatures.
            let (props, formats) = unsafe {
                let props = lookup(instance, c"vkGetPhysicalDeviceProperties".as_ptr());
                let formats = lookup(instance, c"vkGetPhysicalDeviceFormatProperties".as_ptr());
                (transmute::<Proc, Option<Properties>>(props), transmute::<Proc, Option<FormatProperties>>(formats))
            };
            let (Some(enumerate), Some(props)) = (enumerate, props) else {
                return 0;
            };
            let mut devices = [null_mut(); 16];
            let mut n = devices.len() as u32;
            // VK_INCOMPLETE still provides the first 16 devices.
            // SAFETY: n is the capacity of the local device handle array.
            if unsafe { enumerate(instance, &mut n, devices.as_mut_ptr()) } < 0 {
                return 0;
            }
            for device in devices.into_iter().take(n as usize) {
                // SAFETY: this numeric, padded ABI buffer admits all-zero
                // initialization and holds the driver's complete properties.
                let mut pr: DeviceProperties = unsafe { core::mem::zeroed() };
                // SAFETY: enumeration yielded this device from the live instance.
                unsafe { props(device, &mut pr) };
                // SAFETY: the caller's non-null name stays live; borrow it
                // only for comparison, not across any driver query.
                if !named(&pr.name, unsafe { CStr::from_ptr(name) }) {
                    continue;
                }
                if let Some(get) = formats {
                    let query = |format| {
                        let mut fp = FormatFeatures::default();
                        // SAFETY: the device is live and the three-word local
                        // matches VkFormatProperties for this format.
                        unsafe { get(device, format, &mut fp) };
                        fp
                    };
                    // SAFETY: C exports these immutable format tables with
                    // the declared counts, layout and process lifetime.
                    let (depths, blends) = unsafe { (&RGV_DEPTH_FORMATS, &RGV_BLEND_FORMATS) };
                    let bits = format_mask(depths, 0x1000, query);
                    // SAFETY: merge into the caller's initialized output only
                    // after the queries, before querying the blend formats.
                    unsafe { *depth |= bits };
                    let bits = format_mask(blends, 0x100, query);
                    // SAFETY: same initialized output contract for blend.
                    unsafe { *blend |= bits };
                }
                if pr.max_2d != 0 {
                    return pr.max_2d as c_int;
                }
            }
            0
        };
        // SAFETY: probe uses only this call's handles and retains none.
        unsafe { with_instance(false, probe) }.unwrap_or(0)
    }

    #[forbid(unsafe_code)]
    fn large_points(status: c_int, n: u32, devices: &[Handle], query: impl Fn(Handle, &mut [u32; 55])) -> c_int {
        // Only VK_SUCCESS proves we saw every device SDL might choose.
        if status != 0 || n == 0 || n > devices.len() as u32 { return -1; }
        let mut all = true;
        for &device in devices.iter().take(n as usize) {
            let mut f = [0u32; 55]; // VkPhysicalDeviceFeatures
            query(device, &mut f);
            all &= f[16] != 0; // largePoints is the 17th VkBool32
        }
        all as c_int
    }

    /// # Safety
    /// Probe on the SDL video thread with the Vulkan loader available.
    #[no_mangle]
    pub unsafe extern "C" fn RG_VulkanLargePointsAll() -> c_int {
        let probe = |lookup: Lookup, instance: Handle, enumerate: Option<Enumerate>| {
            // SAFETY: vkGetPhysicalDeviceFeatures has the Features signature
            // and with_instance retains its loader for the entire query.
            let features = unsafe {
                transmute::<Proc, Option<Features>>(lookup(instance, c"vkGetPhysicalDeviceFeatures".as_ptr()))
            };
            let (Some(enumerate), Some(features)) = (enumerate, features) else {
                return -1;
            };
            let mut devices = [null_mut(); 16];
            let mut n = devices.len() as u32;
            // SAFETY: the live instance may fill at most n local handles.
            let status = unsafe { enumerate(instance, &mut n, devices.as_mut_ptr()) };
            large_points(status, n, &devices, |device, f| {
                // SAFETY: only successfully enumerated devices are queried;
                // the local array spans all Vulkan 1.0 feature words.
                unsafe { features(device, f.as_mut_ptr()) };
            })
        };
        // SAFETY: the probe consumes all device data before releasing the instance.
        unsafe { with_instance(true, probe) }.unwrap_or(-1)
    }
}

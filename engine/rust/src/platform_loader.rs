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
    fn sscanf(text: Str, format: Str, ...) -> c_int;
    fn FS_MakePath_BUF(base: c_int, error: *mut c_int, buf: *mut c_char, size: usize, path: Str) -> *mut c_char;
    fn Sys_FileType(path: Str) -> c_int;
    fn CON_Printf(flags: u32, format: Str, ...);
    static mut glGetString_fp: Proc;
}

fn bare_name(name: &[u8]) -> bool {
    !name.contains(&b'/') && !(cfg!(windows) && (name.contains(&b'\\') || name.get(1) == Some(&b':')))
}

// Return the selected name for the GL report, borrowing the caller's path
// buffer on a retry. Never reinterpret an explicit path relative to basedir.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_open(name: Str, local: *mut c_char, size: usize) -> Str {
    const FS_BASEDIR: c_int = 0;
    const FS_ENT_FILE: c_int = 1;
    const PRINT_SAFE: u32 = 4;
    if SDL_GL_LoadLibrary(name) {
        return if name.is_null() { c"SDL default".as_ptr() } else { name };
    }
    if name.is_null() || !bare_name(CStr::from_ptr(name).to_bytes()) {
        return null();
    }
    FS_MakePath_BUF(FS_BASEDIR, null_mut(), local, size, name);
    if Sys_FileType(local) & FS_ENT_FILE == 0 {
        return null();
    }
    CON_Printf(PRINT_SAFE, c"WARNING: Could not load OpenGL library %s. Trying %s.\n".as_ptr(), name, local);
    if SDL_GL_LoadLibrary(local) { local } else { null() }
}

unsafe fn desktop_43(text: Str) -> Option<bool> {
    let (mut major, mut minor) = (0, 0);
    if text.is_null() || sscanf(text, c"%d.%d".as_ptr(), &mut major, &mut minor) != 2 {
        return None;
    }
    Some((major, minor) >= (4, 3))
}

// The fallback probe must not publish a pointer from a rejected context.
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
        q_snprintf(why, size, c"no OpenGL 4.3 context (%s)".as_ptr(), SDL_GetError());
        return why;
    }
    type GetString = unsafe extern "system" fn(u32) -> *const u8;
    let get = core::mem::transmute::<Proc, Option<GetString>>(SDL_GL_GetProcAddress(c"glGetString".as_ptr()));
    let version = get.map_or(null(), |f| f(GL_VERSION).cast());
    if desktop_43(version) == Some(true) {
        return null();
    }
    let renderer: Str = get.map_or(null(), |f| f(GL_RENDERER).cast());
    q_snprintf(why, size, c"the OpenGL context is %s on %s, and 4.3 is required".as_ptr(),
        if version.is_null() { c"of unknown version".as_ptr() } else { version },
        if renderer.is_null() { c"an unknown renderer".as_ptr() } else { renderer });
    why
}

// Identify even a GDI GL 1.1 context before requesting driver entry points.
// C logs the identity between these two calls and raises errors only on return.
#[no_mangle]
pub unsafe extern "C" fn hw_gl_bootstrap(context: Handle) -> Str {
    if context.is_null() || SDL_GL_GetCurrentContext() != context {
        return c"The OpenGL context is not current.".as_ptr();
    }
    let get = SDL_GL_GetProcAddress(c"glGetString".as_ptr());
    glGetString_fp = get;
    if get.is_none() { c"glGetString not found in GL library".as_ptr() } else { null() }
}

// gl_func.h supplies the exact target's required entries, including glDrawBuffer
// only for DRAW_PROGRESSBARS. Each slot holds a nullable native function pointer.
#[repr(C)]
pub struct Entry {
    name: Str,
    error: Str,
    slot: *mut Proc,
}

#[no_mangle]
pub unsafe extern "C" fn hw_gl_core(version: Str, entries: *const Entry, count: usize) -> Str {
    match desktop_43(version) {
        None => return c"Could not determine the desktop OpenGL version.".as_ptr(),
        Some(false) => return c"The OpenGL context is too old.".as_ptr(),
        Some(true) => (),
    }
    for entry in core::slice::from_raw_parts(entries, count) {
        if (*entry.slot).is_none() {
            let proc = SDL_GL_GetProcAddress(entry.name);
            *entry.slot = proc;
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
        $name = SDL_GL_GetProcAddress(concat!(stringify!($name), "\0").as_ptr().cast());
    )+};
}

// Read each C slot by value rather than borrowing a mutable static.
fn missing(proc: Proc) -> bool {
    proc.is_none()
}

#[no_mangle]
pub unsafe extern "C" fn hw_gl_active_texture() -> bool {
    load!(glActiveTexture);
    !missing(glActiveTexture)
}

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
    if missing(glCreateShader) || missing(glShaderSource) || missing(glCompileShader)
        || missing(glCreateProgram) || missing(glAttachShader) || missing(glLinkProgram)
        || missing(glUseProgram) || missing(glGetUniformLocation) || missing(glUniform1i)
    {
        return false;
    }
    *debug = SDL_GL_GetProcAddress(c"glDebugMessageCallback".as_ptr());
    true
}

#[no_mangle]
pub unsafe extern "C" fn hw_gl_framebuffers() -> bool {
    load!(
        glGenFramebuffers, glDeleteFramebuffers, glBindFramebuffer, glFramebufferTexture2D,
        glFramebufferRenderbuffer, glCheckFramebufferStatus, glGenRenderbuffers, glDeleteRenderbuffers,
        glBindRenderbuffer, glRenderbufferStorage, glRenderbufferStorageMultisample,
        glTexImage2DMultisample, glBlitFramebuffer,
    );
    if missing(glGenFramebuffers) || missing(glDeleteFramebuffers) || missing(glBindFramebuffer)
        || missing(glFramebufferTexture2D) || missing(glFramebufferRenderbuffer)
        || missing(glCheckFramebufferStatus) || missing(glGenRenderbuffers)
        || missing(glDeleteRenderbuffers) || missing(glBindRenderbuffer) || missing(glRenderbufferStorage)
    {
        return false;
    }
    load!(glTexImage3D);
    true
}

#[no_mangle]
pub unsafe extern "C" fn hw_gl_cache(out: *mut Proc) {
    for (i, name) in [c"glProgramBinary", c"glGetProgramBinary", c"glProgramParameteri"].iter().enumerate() {
        *out.add(i) = SDL_GL_GetProcAddress(name.as_ptr());
    }
}

#[no_mangle]
pub unsafe extern "C" fn hw_gl_threads() -> Proc {
    for (extension, name) in [
        (c"GL_KHR_parallel_shader_compile", c"glMaxShaderCompilerThreadsKHR"),
        (c"GL_ARB_parallel_shader_compile", c"glMaxShaderCompilerThreadsARB"),
    ] {
        if SDL_GL_ExtensionSupported(extension.as_ptr()) {
            let proc = SDL_GL_GetProcAddress(name.as_ptr());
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

    unsafe fn portability(enumerate: Extensions, name: &CStr) -> bool {
        let mut n = 0;
        if enumerate(null(), &mut n, null_mut()) != 0 || n == 0 {
            return false;
        }
        let props = SDL_calloc(n as usize, size_of::<Extension>()).cast::<Extension>();
        if props.is_null() {
            return false;
        }
        let enabled = enumerate(null(), &mut n, props) >= 0
            && core::slice::from_raw_parts_mut(props, n as usize).iter_mut().any(|ext| {
                ext.name[255] = 0;
                CStr::from_ptr(ext.name.as_ptr()) == name
            });
        SDL_free(props.cast());
        enabled
    }

    struct Library;
    impl Drop for Library {
        fn drop(&mut self) {
            unsafe { SDL_Vulkan_UnloadLibrary() }
        }
    }

    // Both probes resolve destroy and enumerate before the probe-specific
    // functions, even when an earlier lookup failed. Creation may fail without
    // a valid instance, in which case only the library reference is released.
    unsafe fn with_instance(
        portable: bool,
        probe: impl FnOnce(Lookup, Handle, Option<Enumerate>) -> c_int,
    ) -> Option<c_int> {
        if !SDL_Vulkan_LoadLibrary(null()) {
            return None;
        }
        let _library = Library;
        let lookup = transmute::<Proc, Option<Lookup>>(SDL_Vulkan_GetVkGetInstanceProcAddr())?;
        let create = transmute::<Proc, Option<Create>>(lookup(null_mut(), c"vkCreateInstance".as_ptr()));
        let mut info: InstanceInfo = core::mem::zeroed();
        info.stype = 1; // VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO
        let ext = c"VK_KHR_portability_enumeration";
        let names = [ext.as_ptr()];
        if portable {
            let load = lookup(null_mut(), c"vkEnumerateInstanceExtensionProperties".as_ptr());
            if transmute::<Proc, Option<Extensions>>(load).is_some_and(|f| portability(f, ext)) {
                info.flags = 1; // VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
                info.extension_count = 1;
                info.extensions = names.as_ptr();
            }
        }
        let mut instance = null_mut();
        if create?(&info, null(), &mut instance) != 0 || instance.is_null() {
            return None;
        }
        let destroy = lookup(instance, c"vkDestroyInstance".as_ptr());
        let enumerate = lookup(instance, c"vkEnumeratePhysicalDevices".as_ptr());
        let result = probe(lookup, instance, transmute::<Proc, Option<Enumerate>>(enumerate));
        if let Some(destroy) = transmute::<Proc, Option<Destroy>>(destroy) {
            destroy(instance, null());
        }
        Some(result)
    }

    unsafe fn format_mask(device: Handle, get: FormatProperties, formats: &[Format], feature: u32) -> u32 {
        let mut mask = 0x8000_0000; // RGV_ASKED: distinguish unsupported from unqueried
        for (bit, format) in formats.iter().enumerate() {
            let mut fp = core::mem::zeroed();
            get(device, format.vk, &mut fp);
            if fp.optimal & feature != 0 {
                mask |= 1 << bit;
            }
        }
        mask
    }

    #[no_mangle]
    pub unsafe extern "C" fn RG_VulkanMax2D(name: Str, depth: *mut u32, blend: *mut u32) -> c_int {
        if name.is_null() {
            return 0;
        }
        with_instance(false, |lookup, instance, enumerate| {
            let props = lookup(instance, c"vkGetPhysicalDeviceProperties".as_ptr());
            let formats = lookup(instance, c"vkGetPhysicalDeviceFormatProperties".as_ptr());
            let (Some(enumerate), Some(props)) = (enumerate, transmute::<Proc, Option<Properties>>(props)) else {
                return 0;
            };
            let mut devices = [null_mut(); 16];
            let mut n = devices.len() as u32;
            // VK_INCOMPLETE still provides the first 16 devices.
            if enumerate(instance, &mut n, devices.as_mut_ptr()) < 0 {
                return 0;
            }
            for device in devices.into_iter().take(n as usize) {
                let mut pr: DeviceProperties = core::mem::zeroed();
                props(device, &mut pr);
                pr.name[255] = 0;
                if CStr::from_ptr(pr.name.as_ptr()) != CStr::from_ptr(name) {
                    continue;
                }
                if let Some(get) = transmute::<Proc, Option<FormatProperties>>(formats) {
                    *depth |= format_mask(device, get, &RGV_DEPTH_FORMATS, 0x1000);
                    *blend |= format_mask(device, get, &RGV_BLEND_FORMATS, 0x100);
                }
                if pr.max_2d != 0 {
                    return pr.max_2d as c_int;
                }
            }
            0
        }).unwrap_or(0)
    }

    #[no_mangle]
    pub unsafe extern "C" fn RG_VulkanLargePointsAll() -> c_int {
        with_instance(true, |lookup, instance, enumerate| {
            let features = lookup(instance, c"vkGetPhysicalDeviceFeatures".as_ptr());
            let (Some(enumerate), Some(features)) = (enumerate, transmute::<Proc, Option<Features>>(features)) else {
                return -1;
            };
            let mut devices = [null_mut(); 16];
            let mut n = devices.len() as u32;
            // Only VK_SUCCESS proves we saw every device SDL might choose.
            if enumerate(instance, &mut n, devices.as_mut_ptr()) != 0 || n == 0 || n > devices.len() as u32 {
                return -1;
            }
            let mut all = true;
            for device in devices.into_iter().take(n as usize) {
                let mut f = [0u32; 55]; // VkPhysicalDeviceFeatures, largePoints is the 17th VkBool32
                features(device, f.as_mut_ptr());
                all &= f[16] != 0;
            }
            all as c_int
        }).unwrap_or(-1)
    }
}

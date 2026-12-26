# CMake build for Hexen II OpenGL client (hexenwail)
# Builds for: Linux (x86_64) and Windows 64-bit

cmake_minimum_required(VERSION 3.16)
project(hexenwail VERSION 1.5.10 LANGUAGES C)

include(CTest)

# Set output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Project paths
set(ENGINE_TOP ${CMAKE_CURRENT_SOURCE_DIR})
set(COMMONDIR ${ENGINE_TOP}/h2shared)
set(UHEXEN2_TOP ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(UHEXEN2_SHARED ${UHEXEN2_TOP}/common)
set(LIBS_DIR ${UHEXEN2_TOP}/libs)
set(OSLIBS ${UHEXEN2_TOP}/oslibs)

#============================================================================
# Build Options
#============================================================================
option(USE_DEBUG "Debug build" OFF)
option(USE_DEBUGINFO "Release build, but keep DWARF so crashes can be backtraced" OFF)
option(USE_SOUND "Enable sound support" ON)
option(USE_ALSA "Enable ALSA audio (Linux)" ON)
option(USE_CODEC_VORBIS "Enable Ogg Vorbis codec" ON)
option(USE_CODEC_MP3 "Enable MP3 codec (dr_mp3)" ON)
option(USE_CODEC_FLAC "Enable FLAC codec" ON)
option(USE_CODEC_XMP "Enable tracker music via libxmp" ON)
option(USE_CODEC_UMX "Enable Unreal UMX container support" ON)
option(USE_CODEC_OPUS "Enable Opus codec" ON)
option(USE_CODEC_FFMPEG "Enable additional music formats via FFmpeg 6 or newer" OFF)
option(USE_FLUIDSYNTH "Use FluidSynth as the MIDI driver when available" ON)
# BGM tier 2 only: activated solely on targets where no MIDI driver claims
# tier 1 (no FluidSynth, or WASM).  FluidSynth always wins where present.
option(USE_CODEC_TIMIDITY "Enable the vendored libTiMidity MIDI fallback codec" ON)

# Rust is not optional.  engine/rust is the only implementation of the
# subsystems it has taken over from C -- hashindex, mathlib, sizebuf, crc,
# link_ops, msg_io, info_str, strlcpy, strlcat, huffman and wad -- in every
# target that compiled the C: the client, h2ded, hwsv, the MinGW cross builds
# and the WebAssembly client.
# Their C originals stay in the tree only as the reference the differential
# harnesses under engine/rust/*/tests compare against (crc, strlcpy, strlcat, huffman,
# mathlib, hashindex and info_str: the frozen fixtures that `gen_fixtures.sh --check`
# re-proves against them); no engine target compiles them.  See "Rust engine archive" below for how the archive is
# built and which target triple it is built for.

# Dedicated servers are separate, rarely-wanted artifacts.  HexenWorld client
# networking, by contrast, is part of Hexenwail itself; there is deliberately
# no separate hwcl executable.  Emscripten is excluded below because this UDP
# transport cannot run in a browser.
option(BUILD_DEDICATED "Also build the h2ded dedicated server" OFF)
option(BUILD_HEXENWORLD "Also build the hwsv HexenWorld dedicated server" OFF)
option(USE_HEXENWORLD_CLIENT "Include HexenWorld networking in Hexenwail" ON)

# The GL ES 3.0 render tier.  Emscripten/WebGL2 is one *instance* of it, not
# the definition of it: everything the ES path does differently -- statically
# linked entry points instead of dlsym, no SSBO/compute, no buffer_storage or
# fence sync, "#version 300 es" shader headers, an ES context request -- follows
# from the API level, not from running in a browser.  Keying those on
# __EMSCRIPTEN__ made the browser the only way to reach the path.  Forced ON for
# Emscripten below, and settable on a desktop build (-DUSE_GLES=ON) to exercise
# the same tier against Mesa, which is also the cheap way to validate the ANGLE
# route to macOS/Metal without a Mac.  uhexen2-0py6.
option(USE_GLES "Target the OpenGL ES 3.0 render path instead of desktop GL 4.3" OFF)
# The SDL_GPU backend (#340), chosen at run time with -gpu.  Desktop GL client
# only: the GLES tier, the browser builds and the dedicated servers never
# compile it (forced off below), and tools/test_rg_sources.py checks that
# nothing they compile names it.
option(USE_SDL_GPU "Build the SDL_GPU backend (-gpu) into the desktop GL client" ON)

# Which renderer the browser build links.  Emscripten-only; ignored elsewhere.
#
#   webgl2   -- the shipping configuration.  Hexenwail's own GL 4.3-derived
#               renderer compiled for the ES 3.0 tier, i.e. the desktop engine
#               in a browser.
#   software -- uHexen2's classic 8bpp rasterizer, presented through a WebGL2
#               palette-LUT blit.  Restored so the original renderer stays
#               compiled and runnable instead of only living in git history.
#               See docs/web/SOFTWARE_RENDERER.md.
#
# Ported from alextnewman/hexenwail 0b1906add, which defaults to software.
# Hexenwail's identity is Ironwail-parity GPU rendering, so webgl2 is the
# default here and software is the opt-in alternative.
set(WEB_RENDERER "webgl2" CACHE STRING "Web renderer: webgl2 or software")
set_property(CACHE WEB_RENDERER PROPERTY STRINGS webgl2 software)
if(NOT WEB_RENDERER STREQUAL "webgl2" AND NOT WEB_RENDERER STREQUAL "software")
    message(FATAL_ERROR "WEB_RENDERER must be 'webgl2' or 'software' (got '${WEB_RENDERER}')")
endif()
if(EMSCRIPTEN)
    message(STATUS "Web renderer: ${WEB_RENDERER}")
elseif(NOT WEB_RENDERER STREQUAL "webgl2")
    message(WARNING "WEB_RENDERER only applies to Emscripten builds - ignoring '${WEB_RENDERER}'")
    set(WEB_RENDERER "webgl2")
endif()

# Bundled gamecode (docs/BUNDLED_GAMECODE.md).  Third and last lookup layer,
# for distribution packagers who install the data somewhere neither
# <exedir>/gamecode/ nor <exedir>/../share/hexenwail/ finds.  Unset by default:
# the two exedir-relative layers cover the release zips unaided.  Applied with
# add_definitions() rather than target_compile_definitions() because both the
# client and h2ded compile the substitution.
if(BUNDLED_GAMECODE_DIR)
    add_definitions(-DBUNDLED_GAMECODE_DIR="${BUNDLED_GAMECODE_DIR}")
    message(STATUS "Bundled gamecode fallback path: ${BUNDLED_GAMECODE_DIR}")
endif()

#============================================================================
# Platform Detection
#============================================================================
if(EMSCRIPTEN)
    set(TARGET_OS "web")
elseif(WIN32)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(TARGET_OS "win64")
    else()
        set(TARGET_OS "win32")
    endif()
elseif(APPLE)
    # Ahead of UNIX deliberately: CMake sets both APPLE and UNIX on macOS, so
    # without this arm Darwin silently configures as generic unix and inherits
    # a GL/ALSA/dlsym setup that cannot work here.  uhexen2-q88b.
    set(TARGET_OS "macos")
elseif(UNIX)
    set(TARGET_OS "unix")
else()
    message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

#============================================================================
# Git Version
#============================================================================
# Append git describe suffix for dev builds (e.g. "26.03-alpha.7k-3-gabcdef")
# Tagged commits get the exact tag; the hardcoded HW_VERSION is the fallback.
execute_process(
    COMMAND git describe --tags --always
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE GIT_RESULT
)
if(GIT_RESULT EQUAL 0 AND GIT_VERSION)
    add_definitions(-DHW_GIT_VERSION="${GIT_VERSION}")
    message(STATUS "Git version: ${GIT_VERSION}")
endif()

#============================================================================
# Compiler Flags
#============================================================================
# Common flags
add_compile_options(-Wall -Wno-error=unused-result -Wno-error=array-bounds)

if(USE_DEBUG)
    add_compile_options(-g -DDEBUG=1 -DDEBUG_BUILD=1)
elseif(USE_DEBUGINFO)
    # A shipping build that can still be backtraced: byte-for-byte the same
    # flags as the plain release below, plus -g.  -g does not affect codegen,
    # so this produces the identical .text -- it only adds DWARF sections the
    # loader never maps, which is what lets us ship symbols to players at no
    # runtime cost and get a real stack trace back when they crash.
    #
    # Note -fomit-frame-pointer stays.  Forcing frame pointers was tried and
    # dropped: on x86-64 Windows, unwinding goes through the mandatory
    # .pdata/.xdata tables rather than RBP, and a test binary built both ways
    # produced the same resolved backtrace.  uhexen2-hger.
    add_compile_options(-O2 -DNDEBUG=1 -ffast-math -fomit-frame-pointer -g)
else()
    add_compile_options(-O2 -DNDEBUG=1 -ffast-math -fomit-frame-pointer)
endif()

# Platform-specific defines.
# GLQUAKE/SDLQUAKE/GL_DLSYM/NO_SPLASHES select the renderer, video backend and
# splash behaviour, so they belong to the client alone -- h2ded must never see
# them (quakeinc.h keys its whole header set off SERVERONLY vs GLQUAKE).  They
# are collected here and applied with target_compile_definitions() once the
# client target exists rather than via add_definitions(), which would leak them
# into every target in this directory.
if(EMSCRIPTEN)
    add_definitions(-D__EMSCRIPTEN__)
    if(WEB_RENDERER STREQUAL "software")
        # WEBQUAKE stands in for GLQUAKE where shared code asks whether the
        # extended 2D API exists (draw.h, vid.h, one site each in screen.c and
        # menu.c); only this build sets it, since the webgl2 build has GLQUAKE.
        # WEBSOFT marks the rasterizer itself.  They are separate because the
        # 2D API is not a rasterizer question.  SDLQUAKE stays: only the renderer is swapped,
        # the SDL3 input/sound/system layer is the same one the desktop uses.
        set(CLIENT_DEFINITIONS WEBQUAKE WEBSOFT SDLQUAKE NO_SPLASHES)
    else()
        # The browser has no GL to dlsym: WebGL2 entry points are linked in
        # statically, which is exactly what USE_GLES selects below.
        set(USE_GLES ON)
        set(CLIENT_DEFINITIONS GLQUAKE SDLQUAKE NO_SPLASHES)
    endif()
    set(USE_ALSA OFF)
    set(USE_CODEC_FLAC OFF)
    set(USE_CODEC_OPUS OFF)
    set(USE_CODEC_FFMPEG OFF)
    set(USE_CODEC_XMP OFF)
    # -sUSE_SDL=3 is already on the link line, but Emscripten's SDL3 port only
    # puts SDL3/*.h on the include path when the flag is present at *compile*
    # time too.  Without it the SDL include search below is what has to find
    # headers, and the only thing it can find is the host's.
    add_compile_options(-sUSE_SDL=3)
elseif(WIN32)
    add_definitions(-DWIN32_LEAN_AND_MEAN)
    set(CLIENT_DEFINITIONS GLQUAKE SDLQUAKE GL_DLSYM NO_SPLASHES)
    set(USE_ALSA OFF)
elseif(APPLE)
    # macOS renders through SDL_GPU's Metal driver, and only through it
    # (#340).  Apple's OpenGL stops at 4.1 Core (2.1 compatibility), and this
    # renderer's GL wants 4.3 COMPATIBILITY with compute and SSBOs: the
    # context cannot be created, so a GL renderer here is not slow but absent.
    # The second backend is what closes that: -gpu draws everything the GL
    # renderer does (P1-P7), with no GL context at all (rg_null.c's table
    # answers the GL calls), and SDL_GPU's Metal driver takes the MSL the
    # build embeds (RG_NATIVE_KINDS below).  So the client is the desktop
    # tier, every subsystem compiled in, and RG_ONLY makes -gpu the only
    # renderer: it is always requested, it starts on Metal, and a device that
    # cannot start is a fatal error, not a fallback to a GL that cannot exist.
    # Superseded: the ES 3.0 tier over ANGLE (uhexen2-6wj4), which lost GPU
    # culling, clustered lighting and GPU skeletal animation.
    set(CLIENT_DEFINITIONS GLQUAKE SDLQUAKE GL_DLSYM RG_ONLY)
    # No -D_GNU_SOURCE: it is a glibc feature-test macro that libSystem does
    # not honour.  No -D_REENTRANT either -- Darwin's libc is unconditionally
    # thread-safe and the macro selects nothing there.
    #
    # ALSA is Linux's audio API; SDL3 uses CoreAudio on this platform and
    # needs no help finding it.  Cleared here so the REQUIRED alsa
    # pkg_check_modules below is never reached with a stale default of ON.
    set(USE_ALSA OFF)
elseif(UNIX)
    add_definitions(-D_GNU_SOURCE=1 -D_REENTRANT)
    set(CLIENT_DEFINITIONS GLQUAKE SDLQUAKE GL_DLSYM)
endif()

# GL_DLSYM and USE_GLES are mutually exclusive: the ES tier resolves its entry
# points at link time (gl_func.h maps every _fp name straight onto the real
# function), so there is nothing for the dlsym loader to fill in and its
# GL_FUNCTION table would declare pointers that the ES branch never emits.
# Dropping it here is what makes a desktop -DUSE_GLES=ON build take the same
# code path Emscripten already takes, rather than a third hybrid one.
if(USE_GLES AND "GL_DLSYM" IN_LIST CLIENT_DEFINITIONS)
    list(REMOVE_ITEM CLIENT_DEFINITIONS GL_DLSYM)
endif()

# Applied with add_definitions() rather than target_compile_definitions()
# because the ES tier reaches into h2shared sources that both the client and
# any future GL-linked target compile, and glheader.h/gl_func.h are included
# from files configured outside CLIENT_DEFINITIONS' target.
if(USE_GLES)
    add_definitions(-DUSE_GLES=1)
    message(STATUS "Render tier: OpenGL ES 3.0 (USE_GLES)")
endif()

#============================================================================
# Include Directories
#============================================================================
include_directories(
    ${ENGINE_TOP}/hexen2
    ${COMMONDIR}
    ${UHEXEN2_SHARED}
    ${CMAKE_CURRENT_BINARY_DIR}/generated
)

#============================================================================
# GLSL -> C string literals
#============================================================================
# engine/shaders/*.glsl is the source of truth for the shaders that have been
# moved out of C literals so far.  A CMake script expands their #includes and
# emits one header of string literals, which the renderer sources consume.
# Done in CMake rather than with a host tool because this has to work
# identically under the native, mingw-w64 and emscripten toolchains.
set(SHADER_SRC_DIR ${ENGINE_TOP}/shaders)
set(SHADERS_GEN_H ${CMAKE_CURRENT_BINARY_DIR}/generated/shaders_gen.h)
set(SHADERS_VK_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated/vk)
file(GLOB SHADER_SOURCES LIST_DIRECTORIES false CONFIGURE_DEPENDS
     ${SHADER_SRC_DIR}/*.glsl ${SHADER_SRC_DIR}/*.inc ${SHADER_SRC_DIR}/glonly/*.glsl)
list(APPEND SHADER_SOURCES ${SHADER_SRC_DIR}/variants.txt)

add_custom_command(
    OUTPUT ${SHADERS_GEN_H}
    COMMAND ${CMAKE_COMMAND}
            -DSHADER_DIR=${SHADER_SRC_DIR}
            -DOUT_FILE=${SHADERS_GEN_H}
            -DVK_DIR=${SHADERS_VK_DIR}
            -P ${CMAKE_CURRENT_LIST_DIR}/cmake/EmbedShaders.cmake
    DEPENDS ${SHADER_SOURCES} ${CMAKE_CURRENT_LIST_DIR}/cmake/EmbedShaders.cmake
    COMMENT "Embedding GLSL shaders"
    VERBATIM
)
add_custom_target(shaders_gen DEPENDS ${SHADERS_GEN_H})

# The SPIR-V and DXIL/MSL targets (shaders_spirv, shaders_cross) are defined
# below, once USE_SDL_GPU is settled: under it the client embeds the SPIR-V.

# Windows-specific includes
if(WIN32)
    include_directories(${OSLIBS}/windows/misc/include)
endif()

#============================================================================
# Find Dependencies
#============================================================================
# SDL3 is required
if(WIN32)
    # The vendored MinGW SDK contains only x86 and x86-64 binaries.
    # Test the compiler target rather than pointer size or the build host.
    include(CheckCSourceCompiles)
    check_c_source_compiles("
        #if !defined(__i386__) && !defined(__x86_64__)
        #error unsupported vendored SDL3 target
        #endif
        int main(void) { return 0; }
    " OSLIBS_SDL3_X86)
    if(NOT MINGW OR NOT OSLIBS_SDL3_X86)
        message(FATAL_ERROR "The vendored Windows SDL3 SDK requires MinGW targeting x86 or x86-64")
    endif()
    set(SDL_INCLUDE_DIR ${OSLIBS}/windows/SDL3/include)
    set(SDL_LIB_DIR ${OSLIBS}/windows/SDL3/lib)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(SDL_LIB_DIR ${OSLIBS}/windows/SDL3/lib64)
    endif()
    set(SDL_LIBRARY ${SDL_LIB_DIR}/libSDL3.dll.a)
    set(SDL_FOUND TRUE)
else()
    if(EMSCRIPTEN)
        # Emscripten ships SDL3 itself, headers and all, behind -sUSE_SDL=3.
        # Never search for a native SDL3 here: find_package/pkg-config resolve
        # against the *host*, and every one of the old fallbacks -- nixpkgs
        # sdl3-dev via pkg-config, or a bare /usr/include -- puts host glibc
        # headers into the cross-compile sysroot.  On a runner with no SDL3 at
        # all that reached /usr/include and died in glibc's features-time64.h
        # ("bits/wordsize.h" not found); under shell-wasm.nix it silently
        # compiled the browser build against native SDL3 headers instead of
        # the port's, which is the same bug wearing a hat.
        set(SDL_FOUND TRUE)
        set(SDL_INCLUDE_DIR "")
        set(SDL_LIBRARY "")  # Link flag is set in target_link_options (-sUSE_SDL=3)
    else()
        find_package(SDL3 QUIET)
        if(SDL3_FOUND)
            set(SDL_INCLUDE_DIR ${SDL3_INCLUDE_DIRS})
            set(SDL_LIBRARY SDL3::SDL3)
        else()
            # Fallback to pkg-config
            find_package(PkgConfig REQUIRED)
            pkg_check_modules(SDL3 REQUIRED sdl3)
            set(SDL_INCLUDE_DIR ${SDL3_INCLUDE_DIRS})
            set(SDL_LIBRARY ${SDL3_LIBRARIES})
        endif()
    endif()
endif()

# USE_SDL_GPU rides on the desktop tier's GL_DLSYM loader table (rg_null.c
# fills it), so it exists only where that table does.  It also needs SDL 3.4
# (SDL_GetGPUDeviceProperties); SDL3_VERSION is unset only for the bundled
# Windows SDL, which is 3.4.  A CLIENT_DEFINITION, never add_definitions():
# h2ded and hwsv must not see it.
if(USE_SDL_GPU AND (USE_GLES OR EMSCRIPTEN OR NOT "GL_DLSYM" IN_LIST CLIENT_DEFINITIONS OR (DEFINED SDL3_VERSION AND SDL3_VERSION VERSION_LESS 3.4.0)))
    set(USE_SDL_GPU OFF)
endif()
# RG_ONLY (macOS) has no other renderer: refuse to configure a client that
# would have nothing to draw with (SDL 3.4 or newer, glslang and shadercross
# are what USE_SDL_GPU needs there).
if("RG_ONLY" IN_LIST CLIENT_DEFINITIONS AND NOT USE_SDL_GPU)
    message(FATAL_ERROR "This platform renders through SDL_GPU only (RG_ONLY): it needs USE_SDL_GPU, "
                        "which needs SDL 3.4 or newer (found ${SDL3_VERSION}); it cannot be turned off here")
endif()
# SPIR-V.  With USE_SDL_GPU the client carries the backend's Vulkan blobs
# compiled in (#340 decision 6), the way shaders_gen.h carries the GLSL: the
# build compiles generated/vk to generated/spirv (CompileSpirv.cmake, both
# frontends, so every SDL_GPU build is also the -V/-G binding check), and
# EmbedSpirv.cmake turns the .vk.spv into spirv_gen.c, which only the client
# compiles.  So glslangValidator is required exactly there: GLES, the web
# builds, h2ded and hwsv (the flake configures those two with USE_SDL_GPU=OFF)
# never need it.  Without USE_SDL_GPU, shaders_spirv is the old opt-in gate
# target, outside ALL.  tools/test_rg_sources.py holds both halves.
find_program(GLSLANG_VALIDATOR glslangValidator)
set(SPIRV_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated/spirv)
set(SPIRV_GEN_C ${CMAKE_CURRENT_BINARY_DIR}/generated/spirv_gen.c)
set(SPIRV_STAMP ${CMAKE_CURRENT_BINARY_DIR}/generated/spirv.stamp)
if(USE_SDL_GPU)
    if(NOT GLSLANG_VALIDATOR)
        message(FATAL_ERROR
            "USE_SDL_GPU builds the SDL_GPU backend (-gpu) into the client with its "
            "SPIR-V embedded, which needs glslangValidator (package: glslang) at build "
            "time.  Install glslang, or configure with -DUSE_SDL_GPU=OFF to build "
            "without the backend.")
    endif()
    list(APPEND CLIENT_DEFINITIONS USE_SDL_GPU)
    set(RG_SOURCES
        ${COMMONDIR}/rg_buffer.c
        ${COMMONDIR}/rg_compute.c
        ${COMMONDIR}/rg_device.c
        ${COMMONDIR}/rg_frame.c
        ${COMMONDIR}/rg_null.c
        ${COMMONDIR}/rg_pipeline.c
        ${COMMONDIR}/rg_resource.c
        ${COMMONDIR}/rg_shader.c
        ${COMMONDIR}/rg_target.c
        ${SPIRV_GEN_C}
    )
    # Two steps, so `--target shaders_spirv` only compiles: regenerating a
    # stale gl_progid_refl.h needs the .spv, and the embed step is what
    # refuses a stale table.  The stamp stands in for CompileSpirv's many
    # outputs.  DEPENDS names the shader sources too: EmbedShaders writes
    # shaders_gen.h only when its text changes, and a variants.txt edit can
    # change generated/vk alone.
    add_custom_command(
        OUTPUT ${SPIRV_STAMP}
        COMMAND ${CMAKE_COMMAND}
                -DVK_DIR=${SHADERS_VK_DIR}
                -DSPV_DIR=${SPIRV_DIR}
                -DGLSLANG=${GLSLANG_VALIDATOR}
                -P ${CMAKE_CURRENT_LIST_DIR}/cmake/CompileSpirv.cmake
        COMMAND ${CMAKE_COMMAND} -E touch ${SPIRV_STAMP}
        DEPENDS ${SHADERS_GEN_H}
                ${SHADER_SOURCES}
                ${CMAKE_CURRENT_LIST_DIR}/cmake/EmbedShaders.cmake
                ${CMAKE_CURRENT_LIST_DIR}/cmake/CompileSpirv.cmake
                ${GLSLANG_VALIDATOR}
        COMMENT "Compiling shaders to SPIR-V"
        VERBATIM
    )
    # The formats SDL_GPU's other drivers take, cross-compiled from the
    # Vulkan SPIR-V by shadercross and embedded beside it (#340 P7b): DXIL
    # where SDL has D3D12 (Windows), MSL where it has Metal (Apple).  SDL on
    # Linux has Vulkan alone, so a Linux client embeds neither and needs no
    # shadercross.  Where one is embedded, shadercross is required, the way
    # glslangValidator is for the SPIR-V: a Windows -gpu binary that could
    # not start D3D12 would be the silent half of a feature.
    find_program(SHADERCROSS shadercross)
    set(RG_NATIVE_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated/native)
    set(RG_NATIVE_STAMP ${CMAKE_CURRENT_BINARY_DIR}/generated/native.stamp)
    set(RG_NATIVE_KINDS)
    if(WIN32)
        list(APPEND RG_NATIVE_KINDS DXIL)
    endif()
    if(APPLE)
        list(APPEND RG_NATIVE_KINDS MSL)
    endif()
    set(RG_EMBED_ARGS)
    set(RG_EMBED_DEPENDS)
    if(RG_NATIVE_KINDS)
        if(NOT SHADERCROSS)
            string(REPLACE ";" " and " kinds "${RG_NATIVE_KINDS}")
            message(FATAL_ERROR
                "USE_SDL_GPU on this platform embeds ${kinds} for SDL_GPU's native driver, "
                "cross-compiled from the SPIR-V by shadercross (SDL_shadercross; the flake's "
                "sdl3-shadercross), which is not on PATH.  Install it, or configure with "
                "-DUSE_SDL_GPU=OFF to build without the backend.")
        endif()
        set(cross_cmds)
        foreach(kind IN LISTS RG_NATIVE_KINDS)
            list(APPEND cross_cmds
                COMMAND ${CMAKE_COMMAND}
                        -DSPV_DIR=${SPIRV_DIR}
                        -DCROSS_DIR=${RG_NATIVE_DIR}
                        -DSHADERCROSS=${SHADERCROSS}
                        -DDESTS=${kind}
                        -P ${CMAKE_CURRENT_LIST_DIR}/cmake/CrossCompileShaders.cmake)
            list(APPEND RG_EMBED_ARGS -D${kind}_DIR=${RG_NATIVE_DIR})
        endforeach()
        add_custom_command(
            OUTPUT ${RG_NATIVE_STAMP}
            COMMAND ${CMAKE_COMMAND} -E remove_directory ${RG_NATIVE_DIR}
            ${cross_cmds}
            COMMAND ${CMAKE_COMMAND} -E touch ${RG_NATIVE_STAMP}
            DEPENDS ${SPIRV_STAMP}
                    ${CMAKE_CURRENT_LIST_DIR}/cmake/CrossCompileShaders.cmake
                    ${SHADERCROSS}
            COMMENT "Cross-compiling the SPIR-V for SDL_GPU's native driver"
            VERBATIM
        )
        set(RG_EMBED_DEPENDS ${RG_NATIVE_STAMP})
    endif()
    add_custom_command(
        OUTPUT ${SPIRV_GEN_C}
        COMMAND ${CMAKE_COMMAND}
                -DSPV_DIR=${SPIRV_DIR}
                -DREFL=${COMMONDIR}/gl_progid_refl.h
                -DOUT_FILE=${SPIRV_GEN_C}
                ${RG_EMBED_ARGS}
                -P ${CMAKE_CURRENT_LIST_DIR}/cmake/EmbedSpirv.cmake
        DEPENDS ${SPIRV_STAMP}
                ${RG_EMBED_DEPENDS}
                ${CMAKE_CURRENT_LIST_DIR}/cmake/EmbedSpirv.cmake
                ${CMAKE_CURRENT_LIST_DIR}/cmake/spirv_gen.c.in
                ${COMMONDIR}/gl_progid_refl.h
        COMMENT "Embedding the SDL_GPU shaders"
        VERBATIM
    )
    # A custom command's output listed by several targets is a rule copied
    # into each of them, and unordered copies run at once under make -j.
    # So the chain is ordered: shaders_gen, then shaders_spirv (the stamp),
    # then spirv_embed (spirv_gen.c), then the client (add_dependencies below).
    add_custom_target(shaders_spirv DEPENDS ${SPIRV_STAMP})
    add_dependencies(shaders_spirv shaders_gen)
    add_custom_target(spirv_embed DEPENDS ${SPIRV_GEN_C})
    add_dependencies(spirv_embed shaders_spirv)
    if(RG_NATIVE_KINDS)
        string(REPLACE ";" ", " kinds "${RG_NATIVE_KINDS}")
        message(STATUS "SDL_GPU backend: built in (-gpu), SPIR-V and ${kinds} embedded")
    else()
        message(STATUS "SDL_GPU backend: built in (-gpu), SPIR-V embedded")
    endif()
else()
    set(RG_SOURCES)
    if(GLSLANG_VALIDATOR)
        add_custom_target(shaders_spirv
            COMMAND ${CMAKE_COMMAND}
                    -DVK_DIR=${SHADERS_VK_DIR}
                    -DSPV_DIR=${SPIRV_DIR}
                    -DGLSLANG=${GLSLANG_VALIDATOR}
                    -P ${CMAKE_CURRENT_LIST_DIR}/cmake/CompileSpirv.cmake
            DEPENDS ${SHADERS_GEN_H}
            COMMENT "Compiling shaders to SPIR-V"
            VERBATIM
        )
        add_dependencies(shaders_spirv shaders_gen)
    endif()
    message(STATUS "SDL_GPU backend: not built")
endif()

# DXIL/MSL/JSON for every stage: the cross-compile gate.  Deliberately NOT
# part of ALL -- what a client embeds is the native-driver step above
# (#340 P7b), one format, under USE_SDL_GPU.  It depends on shaders_spirv,
# so the Vulkan .spv inputs exist by the time it runs.  Run it with
# `make shaders_cross`.  GitHub #448.
find_program(SHADERCROSS shadercross)
if(SHADERCROSS AND TARGET shaders_spirv)
    add_custom_target(shaders_cross
        COMMAND ${CMAKE_COMMAND}
                -DSPV_DIR=${SPIRV_DIR}
                -DCROSS_DIR=${CMAKE_CURRENT_BINARY_DIR}/generated/cross
                -DSHADERCROSS=${SHADERCROSS}
                -P ${CMAKE_CURRENT_LIST_DIR}/cmake/CrossCompileShaders.cmake
        DEPENDS shaders_spirv
        COMMENT "Cross-compiling shaders to DXIL/MSL/JSON"
        VERBATIM
    )
endif()

if(NOT EMSCRIPTEN)
    if(APPLE)
        # Ahead of the UNIX arm for the same reason the detection block is:
        # macOS is UNIX to CMake, and every lookup in that arm is wrong here.
        #
        # pkg-config is wanted but not required.  On Linux it is how the GL
        # tier itself is found, so its absence is fatal there; on macOS the
        # renderer comes from ANGLE below and pkg-config is left to the
        # optional codecs, which already degrade gracefully when it is absent.
        find_package(PkgConfig QUIET)

        if(USE_GLES)
            # ANGLE supplies the ES 3.0 tier.  Searched by header and library
            # rather than through pkg-config: macOS ships no GLES of any kind and
            # ANGLE installs no .pc file, so there is no module to check for.
            # ANGLE_ROOT points at a tree holding include/GLES3/gl3.h and
            # lib/libGLESv2.dylib -- a built ANGLE checkout, Homebrew's angle, or
            # the vendored copy uhexen2-6wj4 will place under oslibs/macos/.
            find_path(ANGLE_INCLUDE_DIR GLES3/gl3.h
                HINTS ${ANGLE_ROOT} ENV ANGLE_ROOT
                PATH_SUFFIXES include)
            find_library(ANGLE_GLESV2_LIBRARY NAMES GLESv2 libGLESv2
                HINTS ${ANGLE_ROOT} ENV ANGLE_ROOT
                PATH_SUFFIXES lib)
            # libEGL is ANGLE's entry point.  SDL3 dlopens it rather than linking
            # it, so a missing one is not a configure error -- but when it is
            # found, recording the path is what lets the packaging step bundle it
            # next to the binary instead of hunting for it again.
            find_library(ANGLE_EGL_LIBRARY NAMES EGL libEGL
                HINTS ${ANGLE_ROOT} ENV ANGLE_ROOT
                PATH_SUFFIXES lib)

            if(NOT ANGLE_INCLUDE_DIR OR NOT ANGLE_GLESV2_LIBRARY)
                message(FATAL_ERROR
                    "macOS requires ANGLE: the system OpenGL framework caps at 4.1 "
                    "Core and cannot create the context this renderer needs. "
                    "Pass -DANGLE_ROOT=<dir> pointing at a tree that contains "
                    "include/GLES3/gl3.h and lib/libGLESv2.dylib.")
            endif()

            # Reuse the names the ES tier is already linked through, so the shared
            # UNIX link arm below covers macOS unchanged.
            set(GLESV2_INCLUDE_DIRS ${ANGLE_INCLUDE_DIR})
            set(GLESV2_LIBRARIES ${ANGLE_GLESV2_LIBRARY})
            message(STATUS "ANGLE GLESv2: ${ANGLE_GLESV2_LIBRARY}")
        else()
            # The desktop tier (RG_ONLY: the APPLE arm above).  Its GL entry
            # points are loaded at run time and never are under RG_ONLY, where
            # SDL_GPU's Metal driver draws; the system framework is what the
            # link arm's OpenGL::GL names, and nothing calls into it (#340).
            find_package(OpenGL REQUIRED)
        endif()

        find_library(M_LIBRARY m)
        # DL_LIBRARY is deliberately left unset: Darwin has no libdl, dlopen
        # lives in libSystem and every target links that already.  The link
        # step guards on if(DL_LIBRARY), so unset is the correct value rather
        # than a gap -- searching would only cache a NOTFOUND.
    elseif(UNIX)
        # Find packages using pkg-config.  Hoisted above the GL lookup because
        # the ES tier is discovered through it (there is no find_package(GLES)).
        find_package(PkgConfig QUIET)
        if(NOT PKG_CONFIG_FOUND)
            message(FATAL_ERROR "pkg-config is required for Linux builds")
        endif()

        # OpenGL, or the ES 3.0 tier when USE_GLES is on.  libglvnd supplies
        # both glesv2.pc and the GLES3/ headers glheader.h reaches for, so a
        # desktop ES build needs no extra dependency beyond the GL package
        # already present.
        if(USE_GLES)
            pkg_check_modules(GLESV2 REQUIRED glesv2)
        else()
            find_package(OpenGL REQUIRED)
        endif()

        # ALSA
        if(USE_ALSA)
            pkg_check_modules(ALSA REQUIRED alsa)
            set(USE_ALSA_FOUND ON)
        endif()

        # MP3: uses built-in dr_mp3 (no external library needed)
        # FLAC: uses built-in dr_flac (no external library needed)

        # m and dl
        find_library(M_LIBRARY m)
        find_library(DL_LIBRARY dl)
    endif()
endif()


# Codec discovery via pkg-config (skip on Emscripten)
if(NOT EMSCRIPTEN)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        if(USE_CODEC_VORBIS)
            pkg_check_modules(VORBIS vorbisfile vorbis ogg)
        endif()
        if(USE_CODEC_XMP)
            pkg_check_modules(XMP libxmp)
        endif()
        if(USE_CODEC_OPUS)
            pkg_check_modules(OPUS opusfile)
        endif()
    endif()
endif()

# Degrade instead of failing when an optional codec's dev files are absent.
# The USE_CODEC_* options default to ON and were used directly to add the
# source file and -DUSE_CODEC_x, while only the *link* step was guarded by
# the pkg-config result — so a missing libvorbis/libxmp/opusfile dev package
# broke the build (missing headers, or an unresolved symbol at link) instead
# of simply dropping that codec.  Only auto-disable when pkg-config actually
# ran and reported the module missing; if pkg-config itself is unavailable we
# cannot conclude anything and leave the user's choice alone.
if(NOT EMSCRIPTEN AND (PKG_CONFIG_FOUND OR WIN32))
    if(USE_CODEC_VORBIS AND NOT VORBIS_FOUND)
        message(STATUS "Vorbis dev files not found - disabling USE_CODEC_VORBIS")
        set(USE_CODEC_VORBIS OFF)
    endif()
    if(USE_CODEC_XMP AND NOT XMP_FOUND)
        message(STATUS "libxmp not found - disabling USE_CODEC_XMP")
        set(USE_CODEC_XMP OFF)
    endif()
    if(USE_CODEC_OPUS AND NOT OPUS_FOUND)
        message(STATUS "opusfile not found - disabling USE_CODEC_OPUS")
        set(USE_CODEC_OPUS OFF)
    endif()
endif()
# MP3/FLAC/UMX are deliberately not listed: dr_mp3/dr_flac are header-only and
# UMX is built in, so they have no external dev files that can go missing.

#============================================================================
# Source Files
#============================================================================

# GL Renderer sources
set(GL_RENDERER_SOURCES
    # From hexen2 (client-specific GL)
    ${ENGINE_TOP}/hexen2/gl_rmain.c
    ${ENGINE_TOP}/hexen2/gl_rmisc.c
    ${ENGINE_TOP}/hexen2/gl_rsurf.c
    ${ENGINE_TOP}/hexen2/gl_decal.c
    ${ENGINE_TOP}/hexen2/r_part.c
    # r_particledesc (#1304 R1): engine glue, and the engine-free core
    ${ENGINE_TOP}/hexen2/r_partscript.c
    ${COMMONDIR}/partscript.c
    # From h2shared
    ${COMMONDIR}/gl_refrag.c
    ${COMMONDIR}/gl_rlight.c
    ${COMMONDIR}/r_lightstyles.c
    ${COMMONDIR}/r_dlightvis.c
    ${COMMONDIR}/r_dlightmark.c
    ${COMMONDIR}/gl_sky.c
    ${COMMONDIR}/gl_screen.c
    ${COMMONDIR}/gl_warp.c
    ${COMMONDIR}/gl_draw.c
    ${COMMONDIR}/draw_charset.c
    ${COMMONDIR}/gl_fog.c
    ${COMMONDIR}/gl_mesh.c
    ${COMMONDIR}/gl_model.c
    ${COMMONDIR}/gl_alias_skin.c
    ${COMMONDIR}/mod_placeholder.c
    ${COMMONDIR}/md5mesh.c
    ${COMMONDIR}/md3mesh.c
    ${COMMONDIR}/gl_texmgr.c
    ${COMMONDIR}/gl_postprocess.c
    ${COMMONDIR}/gl_worldcull.c
    ${COMMONDIR}/gl_lightcluster.c
    ${COMMONDIR}/gl_shadow.c
    ${COMMONDIR}/gl_rtlights.c
    ${COMMONDIR}/gl_coronas.c
    ${COMMONDIR}/r_rtlights_parse.c
    ${COMMONDIR}/gl_ssao.c
    ${COMMONDIR}/gl_matrix.c
    ${COMMONDIR}/gl_shader.c
    ${COMMONDIR}/gl_pipeline.c
    ${COMMONDIR}/gl_buffer.c
    ${COMMONDIR}/gl_uniforms.c
    ${COMMONDIR}/gl_texbind.c
    ${COMMONDIR}/gl_fbo.c
    ${COMMONDIR}/gl_compute.c
    ${COMMONDIR}/gl_texcreate.c
    ${COMMONDIR}/gl_vbo.c
    ${COMMONDIR}/gl_texteff.c
    ${COMMONDIR}/gl_envmap.c
    ${COMMONDIR}/envmap.c
    # Planar water reflections (#30): the pass, and its maths alone.
    ${COMMONDIR}/gl_waterreflect.c
    ${COMMONDIR}/waterreflect.c
    ${COMMONDIR}/img_load.c
    ${COMMONDIR}/img_dds.c
)

# Classic 8bpp software renderer (WEB_RENDERER=software).  Restored from the
# pre-GL tree (several files carry deliberate changes since; see the doc below).
# New files are the shared mod_placeholder.c and the four adapters that bridge
# it to the browser: r_soft_web.c (renderer-owned cvars and hooks the shared client
# expects), draw_soft_web.c (extended 2D API on top of the 8bpp framebuffer),
# vid_soft_web.c (framebuffer + resolution ladder) and web_canvas_gl2.c (the
# palette-LUT presenter).  Do not reformat the restored files: a diff against
# the tree before "Hexenwail: SDL3/GL4.3 modernization (2025-2026)"
# (036a0b531~1) must keep showing deliberate changes and nothing else.  See
# docs/web/SOFTWARE_RENDERER.md.
set(SOFT_RENDERER_SOURCES
    # From hexen2 (client-specific software renderer)
    ${ENGINE_TOP}/hexen2/r_main.c
    ${ENGINE_TOP}/hexen2/r_alias.c
    ${ENGINE_TOP}/hexen2/r_misc.c
    ${ENGINE_TOP}/hexen2/r_part.c
    ${ENGINE_TOP}/hexen2/r_partscript.c
    ${COMMONDIR}/partscript.c
    ${ENGINE_TOP}/hexen2/r_soft_web.c
    # From h2shared -- scene traversal
    ${COMMONDIR}/r_aclip.c
    ${COMMONDIR}/r_bsp.c
    ${COMMONDIR}/r_draw.c
    ${COMMONDIR}/r_edge.c
    ${COMMONDIR}/r_efrag.c
    ${COMMONDIR}/r_light.c
    ${COMMONDIR}/r_lightstyles.c
    ${COMMONDIR}/r_dlightvis.c
    ${COMMONDIR}/r_dlightmark.c
    ${COMMONDIR}/r_sky.c
    ${COMMONDIR}/r_sprite.c
    ${COMMONDIR}/r_surf.c
    ${COMMONDIR}/r_vars.c
    # From h2shared -- rasterization
    ${COMMONDIR}/d_edge.c
    ${COMMONDIR}/d_fill.c
    ${COMMONDIR}/d_init.c
    ${COMMONDIR}/d_modech.c
    ${COMMONDIR}/d_part.c
    ${COMMONDIR}/d_polyse.c
    ${COMMONDIR}/d_scan.c
    ${COMMONDIR}/d_sky.c
    ${COMMONDIR}/d_sprite.c
    ${COMMONDIR}/d_surf.c
    ${COMMONDIR}/d_vars.c
    ${COMMONDIR}/d_zpoint.c
    # From h2shared -- 8bpp model layer and 2D
    ${COMMONDIR}/model.c
    ${COMMONDIR}/mod_placeholder.c
    ${COMMONDIR}/draw.c
    ${COMMONDIR}/draw_charset.c
    ${COMMONDIR}/screen.c
    # Browser adapters
    ${COMMONDIR}/draw_soft_web.c
    ${COMMONDIR}/web_canvas_gl2.c
)

# Client sources from hexen2
set(CLIENT_SOURCES
    ${ENGINE_TOP}/rust/cl_demo_target.c
    ${ENGINE_TOP}/hexen2/cl_effect.c
    ${ENGINE_TOP}/hexen2/cl_inlude.c
    ${ENGINE_TOP}/hexen2/cl_input.c
    ${ENGINE_TOP}/hexen2/cl_main.c
    ${ENGINE_TOP}/hexen2/cl_muzzle.c
    ${ENGINE_TOP}/hexen2/cl_parse.c
    ${ENGINE_TOP}/hexen2/cl_string.c
    ${ENGINE_TOP}/hexen2/cl_tent.c
    ${ENGINE_TOP}/hexen2/cl_cmd.c
    ${ENGINE_TOP}/hexen2/console.c
    ${ENGINE_TOP}/hexen2/keys.c
    ${ENGINE_TOP}/hexen2/game_rules.c
    ${ENGINE_TOP}/hexen2/menu.c
    ${ENGINE_TOP}/hexen2/menu_quake.c
    ${ENGINE_TOP}/hexen2/sbar.c
    ${ENGINE_TOP}/hexen2/sbar_quake.c
    ${ENGINE_TOP}/hexen2/view.c
    ${ENGINE_TOP}/hexen2/chase.c
    ${ENGINE_TOP}/hexen2/cl_csqc.c
    ${COMMONDIR}/pr_csqc.c
    # Both renderers use the PNG and JPEG screenshot writers.
    ${COMMONDIR}/image.c
    # jsHexen2 TextEff naming and the blood screen's timing (#808): pure C,
    # read by view.c and cl_main.c, so every client build links it.
    ${COMMONDIR}/texteff.c
)

# Shared storage, diagnostics and cvars for the Rust world and physics ports.
set(SERVER_PHYSICS_SOURCES
    ${COMMONDIR}/world.c
    ${COMMONDIR}/sv_move.c
    ${COMMONDIR}/sv_phys.c
)

# Server and common sources
set(COMMON_SOURCES
    # From hexen2
    ${ENGINE_TOP}/hexen2/host.c
    ${ENGINE_TOP}/hexen2/host_cmd.c
    ${ENGINE_TOP}/hexen2/host_async.c
    ${ENGINE_TOP}/hexen2/sv_main.c
    ${ENGINE_TOP}/hexen2/sv_quakestats.c
    ${ENGINE_TOP}/hexen2/sv_user.c
    # sv_effect.c is engine/rust/src/sv_effect_h2.rs (#1152)
    ${ENGINE_TOP}/hexen2/net_main.c
    ${ENGINE_TOP}/rust/net_dgrm_h2_target.c
    # From h2shared.  cvar.c, zone.c and cmd.c are not compiled here: all three
    # are ported, and the C originals are now only differential harness
    # fixtures.  The per-target constants and predicates the ports need come
    # from engine/rust/{zone,cmd}_target.c, which each target compiles itself.
    ${SERVER_PHYSICS_SOURCES}
    ${COMMONDIR}/pr_cmds.c
    ${COMMONDIR}/pr_edict.c
    ${COMMONDIR}/pr_exec.c
    ${COMMONDIR}/miniz.c
    # The 2021 Quake rerelease's `$' strings, for the Quake VM (#1291).
    ${COMMONDIR}/loc_core.c
    ${COMMONDIR}/localization.c
    ${COMMONDIR}/debuglog.c
    ${COMMONDIR}/host_string.c
    # The BSPX lump directory every BSP loader reads (#1304 L4).
    ${COMMONDIR}/bspx.c
    ${COMMONDIR}/cfgfile.c
    ${COMMONDIR}/common.c
    ${COMMONDIR}/sys_exedir.c
    ${COMMONDIR}/sys_fopen.c
    # From common directory
    ${UHEXEN2_SHARED}/qsnprint.c
    ${UHEXEN2_SHARED}/q_endian.c
    # hashindex, mathlib, sizebuf, link_ops, msg_io, wad, strlcpy, strlcat and
    # crc come from the Rust engine archive; see "Rust engine archive" below.
)

#============================================================================
# Sound Sources
#============================================================================
if(USE_SOUND)
    set(SOUND_SOURCES
        ${COMMONDIR}/snd_sys.c
        ${COMMONDIR}/snd_dma.c
        ${COMMONDIR}/snd_mix.c
        ${COMMONDIR}/snd_mem.c
        ${COMMONDIR}/snd_wave.c
        ${COMMONDIR}/snd_mp3tag.c
        ${COMMONDIR}/bgmusic.c
        ${COMMONDIR}/snd_codec.c
    )

    # Optional codecs
    if(USE_CODEC_VORBIS)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_vorbis.c)
        add_definitions(-DUSE_CODEC_VORBIS)
    endif()

    if(USE_CODEC_MP3)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_mp3.c)
        add_definitions(-DUSE_CODEC_MP3)
    endif()

    if(USE_CODEC_FLAC)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_flac.c)
        add_definitions(-DUSE_CODEC_FLAC)
    endif()

    if(USE_CODEC_XMP)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_xmp.c)
        add_definitions(-DUSE_CODEC_XMP)
    endif()

    if(USE_CODEC_UMX)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_umx.c)
        add_definitions(-DUSE_CODEC_UMX)
    endif()

    if(USE_CODEC_OPUS)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_opus.c)
        add_definitions(-DUSE_CODEC_OPUS)
    endif()

    if(USE_CODEC_FFMPEG)
        # Explicit opt-in: don't silently build a client without this backend.
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
            libavformat>=60 libavcodec>=60 libavutil>=58 libswresample>=4)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_ffmpeg.c)
    endif()

    # Platform-specific sound (SDL3 on all platforms)
    if(WIN32)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_sdl.c)
    elseif(UNIX)
        list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_sdl.c)
        if(USE_ALSA_FOUND)
            list(APPEND SOUND_SOURCES ${COMMONDIR}/snd_alsa.c)
        else()
            add_definitions(-DNO_ALSA_AUDIO)
        endif()
    endif()
else()
    set(SOUND_SOURCES ${COMMONDIR}/snd_null.c ${COMMONDIR}/bgmnull.c)
    add_definitions(-D_NO_SOUND)
endif()

#============================================================================
# Platform-Specific Sources
#============================================================================
if(EMSCRIPTEN)
    # Video / Input / System — same SDL3 backends as Unix.  The software
    # renderer swaps only the video backend: it owns the framebuffer and the
    # presentation canvas, but the SDL3 window, input and system layers are
    # shared with every other target.
    if(WEB_RENDERER STREQUAL "software")
        list(APPEND PLATFORM_SOURCES ${COMMONDIR}/vid_soft_web.c)
    else()
        list(APPEND PLATFORM_SOURCES ${COMMONDIR}/gl_vidsdl.c)
    endif()
    list(APPEND PLATFORM_SOURCES
        ${COMMONDIR}/in_sdl.c
        ${ENGINE_TOP}/hexen2/sys_unix.c
        ${COMMONDIR}/sys_sdl.c
    )

    # Network — browser socket API remains inert; Rust owns the Hexen II
    # tables and UDP exports as well as the working loopback driver.

    # No MIDI driver (tier 1); MIDI plays through the libTiMidity codec instead
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/midi_nul.c)
    add_definitions(-D_NO_MIDIDRV)
    set(MIDI_CODEC_FALLBACK ON)
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/cd_sdl.c)

elseif(WIN32)
    # Video (SDL3 backend, same as Unix)
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/gl_vidsdl.c)

    # Input (SDL3 backend, same as Unix)
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/in_sdl.c)

    # Network
    list(APPEND PLATFORM_SOURCES
        ${ENGINE_TOP}/hexen2/net_win.c
        ${ENGINE_TOP}/hexen2/net_wins.c
    )

    # System
    list(APPEND PLATFORM_SOURCES
        ${ENGINE_TOP}/hexen2/sys_win.c
        ${COMMONDIR}/sys_cmdline.c
        ${COMMONDIR}/sys_sdl.c
    )

    # MIDI (Windows native midiStream API)
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/midi_win.c ${COMMONDIR}/mid2strm.c)

    # CD Audio (SDL3 -- falls back to cd_null.c)
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/cd_sdl.c)

    # Resources
    set(RESOURCES ${COMMONDIR}/win32res.rc)

elseif(UNIX)
    # Video
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/gl_vidsdl.c)

    # Input
    list(APPEND PLATFORM_SOURCES ${COMMONDIR}/in_sdl.c)

    # Hexen II's driver tables, loopback and UDP land driver are Rust on every
    # Unix now, not just Linux; net_bsd.c and net_udp.c are harness-only
    # originals. Shared socket facts and H2-only scan/option values come
    # from net_udp_socket_target.c and net_udp_h2_target.c respectively.
    # Windows is a different transport (net_win.c/net_wins.c) and still C.

    # System
    list(APPEND PLATFORM_SOURCES
        ${ENGINE_TOP}/hexen2/sys_unix.c
        ${COMMONDIR}/sys_sdl.c
    )

    # MIDI (FluidSynth on Linux, with the libTiMidity codec as fallback)
    find_package(PkgConfig)
    # -DUSE_FLUIDSYNTH=OFF makes the fallback arm reachable on machines that
    # do have FluidSynth, which is the only way to exercise it in a test.
    if(USE_SOUND AND PKG_CONFIG_FOUND AND USE_FLUIDSYNTH)
        pkg_check_modules(FLUIDSYNTH fluidsynth)
    endif()
    if(USE_SOUND AND FLUIDSYNTH_FOUND)
        list(APPEND PLATFORM_SOURCES ${COMMONDIR}/midi_fluid.c)
        set(SOUNDFONT_SOURCES ${COMMONDIR}/soundfont.c)
        include_directories(${FLUIDSYNTH_INCLUDE_DIRS})
        if(SOUNDFONT_PATH)
            add_definitions(-DSOUNDFONT_PATH="${SOUNDFONT_PATH}")
            message(STATUS "FluidSynth MIDI: enabled (soundfont: ${SOUNDFONT_PATH})")
        else()
            message(STATUS "FluidSynth MIDI: enabled")
        endif()
    else()
        list(APPEND PLATFORM_SOURCES ${COMMONDIR}/midi_nul.c)
        add_definitions(-D_NO_MIDIDRV)
        set(MIDI_CODEC_FALLBACK ON)
        message(STATUS "FluidSynth MIDI: not found, disabled")
    endif()

    # CD Audio
    list(APPEND PLATFORM_SOURCES
        ${COMMONDIR}/cd_sdl.c
        ${COMMONDIR}/cd_bsd.c
        ${COMMONDIR}/cd_linux.c
    )
endif()

#============================================================================
# MIDI Fallback Codec (libTiMidity, vendored)
#============================================================================
# BGM runs MIDI as two tiers (see bgmusic.c): a MIDI driver first, then this
# streamer codec.  It is compiled only where tier 1 is midi_nul.c, so it can
# never displace FluidSynth or the Windows midiStream driver.  Pure C with no
# external dependencies, which is why it -- and not FluidSynth -- can go to
# WASM.  Reads the same SF2 file FluidSynth uses (libtimidity >= 0.2.8).
if(USE_SOUND AND USE_CODEC_TIMIDITY AND MIDI_CODEC_FALLBACK)
    set(TIMIDITY_DIR ${LIBS_DIR}/timidity)
    list(APPEND SOUND_SOURCES
        ${COMMONDIR}/snd_timidity.c
        ${TIMIDITY_DIR}/common.c
        ${TIMIDITY_DIR}/instrum.c
        ${TIMIDITY_DIR}/mix.c
        ${TIMIDITY_DIR}/output.c
        ${TIMIDITY_DIR}/playmidi.c
        ${TIMIDITY_DIR}/readmidi.c
        ${TIMIDITY_DIR}/readsbk.c
        ${TIMIDITY_DIR}/resample.c
        ${TIMIDITY_DIR}/sndfont.c
        ${TIMIDITY_DIR}/stream.c
        ${TIMIDITY_DIR}/tables.c
        ${TIMIDITY_DIR}/timidity.c
    )
    include_directories(${TIMIDITY_DIR})
    # Compiled straight into the executable, not linked as a DLL: keeps
    # TIMI_EXPORT empty instead of __declspec(dllimport) on Windows/OS2.
    add_definitions(-DUSE_CODEC_TIMIDITY -DTIMIDITY_BUILD=1 -DTIMIDITY_STATIC=1)
    set(SOUNDFONT_SOURCES ${COMMONDIR}/soundfont.c)
    set(TIMIDITY_CODEC_ENABLED ON)
else()
    set(TIMIDITY_CODEC_ENABLED OFF)
endif()

#============================================================================
# Create Executable
#============================================================================
#============================================================================
# Rust engine archive
#============================================================================
# Each binary links exactly one engine/rust staticlib, built with its own
# feature set.  Do not link per-subsystem archives: each includes compiler
# builtins and the panic/personality runtime, which caused duplicate symbols
# before the consolidated crate.  The C originals remain harness-only.
# #233 selects per-target archives so a port may use symbols that exist only
# in its target, without forcing C shims to own an entire source file.
set(RUST_ENGINE_COMMON_FEATURES
    pr_exec_live
    hashindex mathlib sizebuf crc link_ops msg_io strlcpy strlcat
    cvar zone cmd quakefs world_trace world_hull world_link world_move sv_move sv_phys sv_phys_push sv_phys_walk sv_phys_move)
# Only the listen host can recover with longjmp. Both standalone servers
# terminate on VM failure; neither needs the client's return bridge.
set(RUST_ENGINE_CLIENT_FEATURES ${RUST_ENGINE_COMMON_FEATURES} vm_callbacks wad net_loop_h2)
list(APPEND RUST_ENGINE_CLIENT_FEATURES cl_parse_h2 cl_entities cl_demo cl_content)
if(EMSCRIPTEN OR UNIX)
    list(APPEND RUST_ENGINE_CLIENT_FEATURES net_bsd_h2 net_udp_h2)
endif()
if(USE_HEXENWORLD_CLIENT AND NOT EMSCRIPTEN)
    list(APPEND RUST_ENGINE_CLIENT_FEATURES huffman net_udp_hw net_chan cl_hw_serverdata cl_entities_hw cl_predict_hw)
endif()
set(RUST_ENGINE_H2DED_FEATURES ${RUST_ENGINE_COMMON_FEATURES})
if(UNIX)
    list(APPEND RUST_ENGINE_H2DED_FEATURES net_bsd_h2 net_udp_h2)
endif()
# Winsock uses C tables but the same server-only Rust control path.
list(APPEND RUST_ENGINE_H2DED_FEATURES h2ded_target)
# Hexen II's server, engine/hexen2/sv_main.c (#469): the client's listen
# server and h2ded.  hwsv's server is HexenWorld's own sv_main.c.
# Slice D (connect/signon) rides along with C (datagrams): each needs only
# sv_main_sound/sv_main_ents, and both share sv_main_target.c.
set(RUST_ENGINE_H2_SERVER_FEATURES sv_main_sound sv_main_ents sv_main_datagram sv_main_connect)
# E1 / slice E: the extended inventory, worldspawn sky, level name and
# savegame helpers (sv_main_inv.rs); sv_main_target.c again.
list(APPEND RUST_ENGINE_H2_SERVER_FEATURES sv_main_inv)
# E2 / slice E: SV_SpawnServer and the map_checks readout.  hwsv's
# SV_SpawnServer is HexenWorld's own, sv_spawn_hw's since #1136.
list(APPEND RUST_ENGINE_H2_SERVER_FEATURES sv_main_spawn)
# Slice F: SV_Init, the sv_protocol and sv_edicts verbs, the max_edicts
# callback and SV_Edicts.  hwsv's SV_Init is HexenWorld's own, sv_main_hw's
# since slice I2.
list(APPEND RUST_ENGINE_H2_SERVER_FEATURES sv_main_init)
# Both H2 targets run client think and the network stack, including on Winsock.
list(APPEND RUST_ENGINE_H2_SERVER_FEATURES net_lifecycle_h2 sv_user_h2 sv_input_h2 host_tick)
# Hexen II's server side of the client effects, engine/hexen2/sv_effect.c
# (#1152): SV_ParseEffect, SV_UpdateEffects, SV_SaveEffects,
# SV_LoadLightstyles and SV_LoadEffects.  engine/rust/sv_effect_h2_target.c
# carries its facts.  hwsv's effects are sv_effect_hw's (#1153).
list(APPEND RUST_ENGINE_H2_SERVER_FEATURES sv_effect_h2 host_save)
list(APPEND RUST_ENGINE_CLIENT_FEATURES ${RUST_ENGINE_H2_SERVER_FEATURES})
list(APPEND RUST_ENGINE_H2DED_FEATURES ${RUST_ENGINE_H2_SERVER_FEATURES})
# world_trace_hw: hexenworld/server/world.c's hull traces report a bad node
# through SV_Error, which hwsv alone defines (#455).
set(RUST_ENGINE_HWSV_FEATURES ${RUST_ENGINE_COMMON_FEATURES}
    info_str huffman net_udp_hw net_chan pmove world_trace_hw)
# HexenWorld's server entity updates, what was hexenworld/server/sv_ents.c
# (#469 slice G).  G1: the fat PVS and the packed missile and raven updates.
# G2: the packet entity delta encoding.  G3: the inventory update.  G4: the
# player and entity frame (SV_WriteEntitiesToClient), the last of the file,
# which hwsv no longer compiles.  hwsv only; engine/rust/sv_ents_hw_target.c
# carries its facts.
list(APPEND RUST_ENGINE_HWSV_FEATURES sv_ents_hw)
# HexenWorld's server main program, hexenworld/server/sv_main.c (#469 slice
# H).  H1: the scoreboard and userinfo functions (SV_CalcPing,
# SV_FullClientUpdate, SV_ExtractFromUserinfo).  H2: the packet filtering
# (the addip, removeip, listip and writeip commands, SV_SendBan,
# SV_FilterPacket, the filter list and the filterban cvar).  H3: the
# connectionless packet handlers (SV_ConnectionlessPacket and the ping,
# status, log and rcon replies, SV_CheckLog and the rcon_password cvar).
# H4a: the client drop and the frame helpers (SV_DropClient,
# SV_CheckTimeouts, SV_GetConsoleCommands, SV_CheckVars and the timeout,
# zombietime, password and spectator_password cvars).  H4b: the connection
# request (SVC_DirectConnect).  H4c: the packet reader and the server frame
# (SV_ReadPackets, SV_Frame).  I1: the master heartbeat, final message,
# shutdown and network init (Master_Heartbeat, Master_Shutdown,
# SV_FinalMessage, SV_Shutdown, SV_InitNet).  I2: the server init (SV_Init,
# SV_InitLocal, SV_Callback_Serverinfo).  hwsv only;
# engine/rust/sv_main_hw_target.c carries its facts.  sv_multicast_hw and
# sv_send_hw: the rest of hexenworld/server/sv_send.c after the print
# functions (multicast and effects; frame updates and the send loop).
list(APPEND RUST_ENGINE_HWSV_FEATURES sv_main_hw sv_user_hw sv_multicast_hw sv_send_hw)
# HexenWorld's map spawn, hexenworld/server/sv_init.c (#1136): SV_ModelIndex,
# SV_FlushSignon, SV_CreateBaseline, SV_GetLevelname, SV_SaveSpawnparms,
# SV_CalcPHS and SV_SpawnServer.  hwsv only; engine/rust/sv_spawn_hw_target.c
# carries its facts.
list(APPEND RUST_ENGINE_HWSV_FEATURES sv_spawn_hw)
# HexenWorld's effects, hexenworld/server/sv_effect.c (#1153): the effect
# slots, SV_SendEffect, SV_ParseEffect, SV_ParseMultiEffect,
# SV_GetMultiEffectId, SV_setseed, SV_seedrand, SV_SaveEffects and
# SV_LoadEffects.  hwsv only; engine/rust/sv_effect_hw_target.c carries its
# facts.
list(APPEND RUST_ENGINE_HWSV_FEATURES sv_effect_hw)
# The rest of HexenWorld's sv_user.c (#1151): the client string commands,
# SV_ExecuteUserCommand, SV_ExecuteClientMessage and SV_UserInit.  hwsv only;
# engine/rust/sv_ucmd_hw_target.c carries its facts.
list(APPEND RUST_ENGINE_HWSV_FEATURES sv_ucmd_hw)
# HexenWorld's operator console commands, sv_ccmds.c (#1171).  hwsv only;
# engine/rust/sv_ccmds_hw_target.c carries its facts.
list(APPEND RUST_ENGINE_HWSV_FEATURES sv_ccmds_hw sv_redirect_hw)

# Each port used to have a switch that put its C original back.  A cache or a
# packaging recipe that still says OFF is asking for that C code, and linking
# Rust anyway would make the recipe lie about what it builds, so say so and
# stop.  A leftover ON is what now happens regardless and is dropped quietly.
foreach(_removed_rs_option
        USE_RUST_HASHINDEX USE_MATHLIB_RS USE_SIZEBUF_RS USE_CRC_RS
        USE_LINK_OPS_RS USE_MSG_IO_RS USE_INFO_STR_RS USE_STRLCPY_RS
        USE_STRLCAT_RS USE_HUFFMAN_RS USE_WAD_RS)
    if(DEFINED ${_removed_rs_option} AND NOT ${_removed_rs_option})
        message(FATAL_ERROR
            "${_removed_rs_option}=OFF is no longer supported: the Rust engine "
            "archive is mandatory and the C fallbacks are no longer built. "
            "Drop the flag (and delete CMakeCache.txt if it came from there).")
    endif()
    unset(${_removed_rs_option} CACHE)
endforeach()

find_program(CARGO_EXECUTABLE cargo HINTS "$ENV{CARGO_HOME}/bin")
if(NOT CARGO_EXECUTABLE)
    message(FATAL_ERROR
        "cargo was not found.  Rust is required to build Hexenwail: "
        "use `nix develop`, install a toolchain with rustup, or pass "
        "-DCARGO_EXECUTABLE=/path/to/cargo.")
endif()

# The archive must be built for the same target as the C it is linked into.
# Native builds use cargo's host default.  The cross targets this tree builds
# are derived from the C toolchain so no recipe has to spell them; anything
# else has to name its triple.  The triple's Rust target must be installed:
# `rustup target add <triple>`, or a toolchain that ships it (see flake.nix).
set(RUST_TARGET "" CACHE STRING
    "Rust target triple for the engine archive (empty: derived from the C toolchain)")
set(RUST_ENGINE_TARGET "${RUST_TARGET}")
if(NOT RUST_ENGINE_TARGET)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        set(_rust_arch x86_64)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i.86|x86)$")
        set(_rust_arch i686)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        set(_rust_arch aarch64)
    else()
        set(_rust_arch "${CMAKE_SYSTEM_PROCESSOR}")
    endif()

    if((MINGW OR MSVC) AND NOT EMSCRIPTEN AND NOT _rust_arch)
        message(FATAL_ERROR
            "CMAKE_SYSTEM_PROCESSOR is empty, so the Rust target triple for "
            "this Windows build cannot be derived.  Set it in the toolchain "
            "file, or pass -DRUST_TARGET=<arch>-pc-windows-gnu (or -msvc).")
    endif()

    if(EMSCRIPTEN)
        set(RUST_ENGINE_TARGET wasm32-unknown-emscripten)
    elseif(MINGW)
        # Native MSYS2 as much as the Linux cross build: rustup's Windows
        # default is the MSVC ABI, which is not what MinGW links.
        set(RUST_ENGINE_TARGET ${_rust_arch}-pc-windows-gnu)
    elseif(MSVC)
        set(RUST_ENGINE_TARGET ${_rust_arch}-pc-windows-msvc)
    elseif(CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR
            "Cross-compiling for ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}: "
            "pass -DRUST_TARGET=<rust triple> so the Rust engine archive is "
            "built for the same target as the C.")
    endif()
endif()

set(RUST_ENGINE_RS_DIR ${UHEXEN2_TOP}/engine/rust)
if(RUST_ENGINE_TARGET)
    set(_rust_target_args --target ${RUST_ENGINE_TARGET})
    message(STATUS "Rust engine archives: ${RUST_ENGINE_TARGET}")
else()
    set(_rust_target_args)
    message(STATUS "Rust engine archives: host target")
endif()
if(RUST_ENGINE_TARGET MATCHES "msvc$")
    set(_rust_lib_name engine_rs.lib)
else()
    set(_rust_lib_name libengine_rs.a)
endif()

# Globbed so a new port's module is a dependency without anyone remembering
# to list it here; CONFIGURE_DEPENDS re-runs the glob when a file appears.
# Not GLOB_RECURSE: that would also descend into the harness crates' target/
# directories and depend on cargo's own generated files.
file(GLOB RUST_ENGINE_RS_SOURCES CONFIGURE_DEPENDS
    ${RUST_ENGINE_RS_DIR}/src/*.rs
    ${RUST_ENGINE_RS_DIR}/src/*/*.rs
    ${RUST_ENGINE_RS_DIR}/*/src/*.rs)

# --offline is deliberate. Each variant has an isolated Cargo target dir: a
# parallel build cannot overwrite another variant's libengine_rs.a (nor race
# Cargo's fingerprint/lock). Native and cross builds still use the C target's
# triple. No --all-features: target-only symbols must stay out of other bins.
function(engine_rs_archive variant)
    set(_rust_target_dir ${CMAKE_BINARY_DIR}/rust/target-${variant})
    set(_rust_lib ${CMAKE_BINARY_DIR}/rust/${variant}/${_rust_lib_name})
    if(RUST_ENGINE_TARGET)
        set(_rust_out_dir ${_rust_target_dir}/${RUST_ENGINE_TARGET}/release)
    else()
        set(_rust_out_dir ${_rust_target_dir}/release)
    endif()
    string(JOIN "," _rust_features ${ARGN})
    add_custom_command(
        OUTPUT ${_rust_lib}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/rust/${variant}
        COMMAND ${CMAKE_COMMAND} -E env
                CARGO_HOME=${CMAKE_BINARY_DIR}/rust/cargo-home
                CARGO_TARGET_DIR=${_rust_target_dir}
                ${CARGO_EXECUTABLE} build --release --offline
                --manifest-path ${RUST_ENGINE_RS_DIR}/Cargo.toml
                ${_rust_target_args}
                --no-default-features --features ${_rust_features}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${_rust_out_dir}/${_rust_lib_name} ${_rust_lib}
        DEPENDS ${RUST_ENGINE_RS_DIR}/Cargo.toml
                ${RUST_ENGINE_RS_DIR}/Cargo.lock
                ${RUST_ENGINE_RS_DIR}/build.rs
                ${RUST_ENGINE_RS_SOURCES}
                ${UHEXEN2_TOP}/engine/hexenworld/shared/hufffreq.h
        COMMENT "Building Rust engine archive (${variant}: ${_rust_features})"
        VERBATIM)
    add_custom_target(engine_rs_${variant} DEPENDS ${_rust_lib})
    set(_rust_lib ${_rust_lib} PARENT_SCOPE)
    set(_rust_features ${_rust_features} PARENT_SCOPE)
endfunction()

function(engine_rs_attach tgt variant)
    engine_rs_archive(${variant} ${ARGN})
    target_compile_definitions(${tgt} PRIVATE PR_EXEC_LIVE)
    add_dependencies(${tgt} engine_rs_${variant})
    target_link_libraries(${tgt} PRIVATE ${_rust_lib})
    file(WRITE ${CMAKE_BINARY_DIR}/rust/archive-${tgt}.txt
        "${tgt}|${_rust_lib}|${_rust_features}\n")
    # Evaluated at generate time, after all target_link_libraries calls: the
    # gate can inspect the complete link set even with Ninja (no link.txt).
    file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/rust/link-libraries-${tgt}.txt
        CONTENT "$<TARGET_PROPERTY:${tgt},LINK_LIBRARIES>\n")

    # The per-target shims still provide C-variadic entry points and target
    # facts (including H2W_INTEGRATED's names); archives cannot replace those
    # ABI or compile-time decisions.  zone_target.h stays the source of zone
    # constants shared with zone.c.
    target_sources(${tgt} PRIVATE
        ${RUST_ENGINE_RS_DIR}/zone_target.c
        ${RUST_ENGINE_RS_DIR}/cmd_target.c
        ${RUST_ENGINE_RS_DIR}/quakefs_target.c
        # The two C-variadic entry points, FS_ResolveCasePath (struct dirent),
        # and QuakeFS_TargetHostError, whose C name differs per build: H2W has
        # no Host_Error symbol at all.  See the file's header.
        ${RUST_ENGINE_RS_DIR}/quakefs_variadic.c
        # The home folder, registry keys and ProgramData the Steam, GOG and
        # Epic Quake lookup starts from (quakestore.rs, #1186).
        ${RUST_ENGINE_RS_DIR}/quakefs_store.c
        # HexenWorld's transport storage and hwsv's plain NET_* names.  net.h
        # renames the whole transport in the client, so these cannot live in
        # the one archive.  See the file's header.
        ${RUST_ENGINE_RS_DIR}/net_udp_hw_target.c
        # The same for the channel layer: net_drop under each target's name,
        # the NOT_DEMOPLAYBACK predicate (cls exists in no dedicated binary),
        # and the C-variadic Netchan_OutOfBandPrint.  See the file's header.
        ${RUST_ENGINE_RS_DIR}/net_chan_target.c
        # The layouts hull selection reads -- edict_t, entvars_t, qmodel_t,
        # server_t -- are each target's own; this fills world_hull.rs's
        # table of offsets from them.  See world_target.h.
        ${RUST_ENGINE_RS_DIR}/world_target.c
        # The same for the physics: velocity, think, hoverz, host_frametime,
        # sv_player and the physics cvars.  See phys_target.h.
        ${RUST_ENGINE_RS_DIR}/phys_target.c)

    # Hexen II's UDP land driver reads its platform facts -- socket constants,
    # ioctl requests, errno values, the sockaddr_in family offset and the
    # ifreq scan's shape -- from the C headers through this shim, so the port
    # carries no target_os list of its own.  Only targets that link the
    # feature get it; Windows' transport is net_win.c/net_wins.c.
    # Hexen II's server state and protocol constants, for the sv_main.c
    # ports (#469).  Only Hexen II's targets link those features.
    list(FIND ARGN sv_main_sound _h2_sv_main_feature)
    if(_h2_sv_main_feature GREATER -1)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/sv_main_target.c)
    endif()
    # Hexen II's effect table layout and globals, for sv_effect_h2.rs (#1152).
    list(FIND ARGN sv_effect_h2 _h2_sv_effect_feature)
    if(_h2_sv_effect_feature GREATER -1)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/sv_effect_h2_target.c)
    endif()
    # E2 / slice E: SV_PrintMapCheck, the C-variadic half of the map_checks
    # readout sv_main_spawn.rs prints.  See the file's header.
    list(FIND ARGN sv_main_spawn _h2_sv_main_spawn_feature)
    if(_h2_sv_main_spawn_feature GREATER -1)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/sv_main_variadic.c)
    endif()

    # HexenWorld's sv_ents.c ports (#469 slice G): hwsv's layouts, the fat
    # PVS storage and sv_alpha_field_ofs.  Only hwsv links the feature.
    list(FIND ARGN sv_ents_hw _hw_sv_ents_feature)
    if(_hw_sv_ents_feature GREATER -1)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/sv_ents_hw_target.c)
    endif()

    # HexenWorld's sv_main.c ports (#469 slice H): hwsv's layouts and the
    # server globals they read.  Only hwsv links the feature.
    list(FIND ARGN sv_main_hw _hw_sv_main_feature)
    if(_hw_sv_main_feature GREATER -1)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/sv_main_hw_target.c)
    endif()

    if(net_udp_h2 IN_LIST ARGN OR net_udp_hw IN_LIST ARGN)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/net_udp_socket_target.c)
    endif()
    list(FIND ARGN net_udp_h2 _h2_udp_feature)
    if(NOT WIN32 AND _h2_udp_feature GREATER -1)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/net_udp_h2_target.c)
    endif()

    # rustc emits the archive's exported statics as local symbols on wasm32,
    # so there the C owns their storage.  See the file's header.
    if(EMSCRIPTEN)
        target_sources(${tgt} PRIVATE ${RUST_ENGINE_RS_DIR}/wasm_globals.c)
    endif()
endfunction()

# Combine all sources
if(EMSCRIPTEN AND WEB_RENDERER STREQUAL "software")
    set(RENDERER_SOURCES ${SOFT_RENDERER_SOURCES})
else()
    set(RENDERER_SOURCES ${GL_RENDERER_SOURCES})
endif()

# HexenWorld uses a QuakeWorld-style UDP/netchan stack rather than Hexen II's
# qsocket stack.  Compile that transport into Hexenwail under a namespace so
# both protocols can live in the same process.  Client handshake and packet
# parsing build on this layer; a standalone hwcl target is intentionally not
# created.
if(USE_HEXENWORLD_CLIENT AND NOT EMSCRIPTEN)
    set(HW_CLIENT_NET_SOURCES
        ${ENGINE_TOP}/hexen2/cl_hw.c
        ${RUST_ENGINE_RS_DIR}/pmove_target.c
        ${RUST_ENGINE_RS_DIR}/pmovetst_target.c
    )
    # net_udp.c and net_chan.c are not compiled here: HexenWorld's transport
    # and its channel layer are ported.  The transport's C-visible storage and
    # hwsv's plain NET_* names come from engine/rust/net_udp_hw_target.c, and
    # the channel's net_drop, its NOT_DEMOPLAYBACK predicate and its variadic
    # Netchan_OutOfBandPrint from engine/rust/net_chan_target.c, both of which
    # this target compiles itself.
    # Each target's archive contains the Huffman codec, which allocates its
    # tree with malloc in both the client and hwsv (the H2W_INTEGRATED C arm).
    list(APPEND CLIENT_DEFINITIONS H2W_INTEGRATED)
endif()

set(ALL_SOURCES
    ${RENDERER_SOURCES}
    ${RG_SOURCES}
    ${CLIENT_SOURCES}
    ${COMMON_SOURCES}
    ${SOUND_SOURCES}
    ${SOUNDFONT_SOURCES}
    ${PLATFORM_SOURCES}
    ${HW_CLIENT_NET_SOURCES}
)

# Create the executable
if(EMSCRIPTEN)
    set(EXECUTABLE_NAME hexenwail)
    add_executable(${EXECUTABLE_NAME} ${ALL_SOURCES})
    # Build stamp for the PWA launcher.  web/app.js has to know which renderer
    # is inside the .wasm so it can gate on what that renderer actually needs,
    # and the build is the only thing that knows for certain -- sniffing it from
    # the artifact would be guessing.  scripts/wasm-assemble-artifact.sh
    # substitutes this into app.js.
    file(GENERATE
        OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/hexenwail-renderer.txt
        CONTENT "${WEB_RENDERER}")
    # The shell emcc links the page from is web/index.html itself, the
    # launcher users get, with the engine script embedded: emcc's
    # {{{ SCRIPT }}} goes in ahead of app.js and the page says so, so app.js
    # does not load hexenwail.js a second time.  It used to be a hand copy,
    # engine/web/shell.html, which had drifted from the launcher it copied
    # (GitHub #155).  Generated at configure time, and configure re-runs when
    # index.html changes.
    #
    # web/ is outside the flake's filteredSrc on purpose -- a launcher edit
    # must not rebuild every native package -- so `nix build .#wasm` has no
    # index.html and links with emcc's default shell.  That output was never
    # a working launcher (no app.js), so nothing is lost there.
    set(HEXENWAIL_WEB_INDEX ${CMAKE_CURRENT_SOURCE_DIR}/../web/index.html)
    if(EXISTS ${HEXENWAIL_WEB_INDEX})
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${HEXENWAIL_WEB_INDEX})
        file(READ ${HEXENWAIL_WEB_INDEX} HEXENWAIL_SHELL)
        set(_embed_off "window.__HEXENWAIL_EMSCRIPTEN_SCRIPT_EMBEDDED = false;")
        set(_app_tag "<script type=\"module\" src=\"./app.js\"></script>")
        foreach(_anchor _embed_off _app_tag)
            string(FIND "${HEXENWAIL_SHELL}" "${${_anchor}}" _at)
            if(_at EQUAL -1)
                message(FATAL_ERROR "web/index.html has no `${${_anchor}}`: "
                    "the emcc shell is generated from it (#155)")
            endif()
        endforeach()
        string(REPLACE "${_embed_off}"
            "window.__HEXENWAIL_EMSCRIPTEN_SCRIPT_EMBEDDED = true;"
            HEXENWAIL_SHELL "${HEXENWAIL_SHELL}")
        string(REPLACE "${_app_tag}" "{{{ SCRIPT }}}\n  ${_app_tag}"
            HEXENWAIL_SHELL "${HEXENWAIL_SHELL}")
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/shell.html "${HEXENWAIL_SHELL}")
        target_link_options(${EXECUTABLE_NAME} PRIVATE
            --shell-file=${CMAKE_CURRENT_BINARY_DIR}/shell.html)
        set_target_properties(${EXECUTABLE_NAME} PROPERTIES
            LINK_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/shell.html)
    else()
        message(STATUS "web/index.html is not in this source tree: "
            "linking with emcc's default shell")
    endif()
    # Emscripten link flags: WebGL2, memory growth
    # For Nix builds, use: nix develop .#wasm
    # callMain MUST stay in EXPORTED_RUNTIME_METHODS: the launcher defers main()
    # until the user's imported paks are in the FS, and INVOKE_RUN=0 otherwise
    # leaves no callMain wrapper for it to call at all.
    target_link_options(${EXECUTABLE_NAME} PRIVATE
        -sFULL_ES3=1
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=134217728
        -sSTACK_SIZE=2097152
        -sENVIRONMENT=web
        -sFORCE_FILESYSTEM=1
        -sINVOKE_RUN=0
        -sMODULARIZE=0
        -sNO_EXIT_RUNTIME=1
        -sEXPORTED_FUNCTIONS=['_main','_Hexenwail_TouchKey','_Hexenwail_TouchLook','_Hexenwail_ResizeCanvas']
        -sEXPORTED_RUNTIME_METHODS=['FS','callMain','ccall']
        -sUSE_SDL=3
    )
    # Preload game data if specified
    if(GAME_DATA_DIR)
        target_link_options(${EXECUTABLE_NAME} PRIVATE
            --preload-file=${GAME_DATA_DIR}@/data1
        )
    endif()
    set_target_properties(${EXECUTABLE_NAME} PROPERTIES SUFFIX ".html")
elseif(WIN32)
    set(EXECUTABLE_NAME hexenwail)
    add_executable(${EXECUTABLE_NAME} WIN32 ${ALL_SOURCES} ${RESOURCES})
else()
    set(EXECUTABLE_NAME hexenwail)
    add_executable(${EXECUTABLE_NAME} ${ALL_SOURCES})
endif()

target_compile_definitions(${EXECUTABLE_NAME} PRIVATE ${CLIENT_DEFINITIONS})
add_dependencies(${EXECUTABLE_NAME} shaders_gen)
if(USE_SDL_GPU)
    add_dependencies(${EXECUTABLE_NAME} spirv_embed)
endif()

# Keep renderer-policy tests in the normal CMake graph.  The test only needs
# the backend-neutral header, so it remains cheap to build alongside the
# client and does not pull renderer or SDL linkage into the test binary.
if(BUILD_TESTING)
    add_executable(brush_render_state_test tests/brush_render_state_test.c)
    # The poly-count ordering case reads renderer sources as text, because the
    # counters are globals in TUs that cannot link without SDL and the backend.
    target_compile_definitions(brush_render_state_test PRIVATE
        BRUSH_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME brush_render_state COMMAND brush_render_state_test)
    # Lightmap gutter invariant (uhexen2-jwzf, issue #113).  Source-text
    # shape again: the gutter lives in gl_rsurf.c, a TU that cannot link
    # without SDL and the GL backend, and the guard pins AllocBlock's padded
    # reservation, the gutter fill on every rebuild, and the page fit.
    add_executable(lightmap_gutter_test tests/lightmap_gutter_test.c)
    target_compile_definitions(lightmap_gutter_test PRIVATE
        LIGHTMAP_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME lightmap_gutter COMMAND lightmap_gutter_test)
    # LUMP_MODELS in Hexen II's or Quake's layout (#169): header-only too.
    add_executable(bsp_submodels_test tests/bsp_submodels_test.c)
    add_test(NAME bsp_submodels COMMAND bsp_submodels_test)
    # Brush models from their own .bsp in the shared VBO, and Quake
    # fullbright masks that cannot flood (#1167): header plus source text.
    add_executable(bmodel_vbo_test tests/bmodel_vbo_test.c)
    target_compile_definitions(bmodel_vbo_test PRIVATE
        BMODEL_VBO_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME bmodel_vbo COMMAND bmodel_vbo_test)
    # The Quake player's HUD stats and where they are sent and read (#997):
    # header plus source text.
    add_executable(quake_stats_test tests/quake_stats_test.c)
    target_include_directories(quake_stats_test PRIVATE hexen2)
    target_compile_definitions(quake_stats_test PRIVATE
        QUAKE_STATS_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT MSVC)
        target_link_libraries(quake_stats_test PRIVATE m)
    endif()
    add_test(NAME quake_stats COMMAND quake_stats_test)
    add_executable(host_tick_test tests/host_tick_test.c)
    engine_rs_archive(clock_tests host_tick)
    add_dependencies(host_tick_test engine_rs_clock_tests)
    target_link_libraries(host_tick_test PRIVATE ${_rust_lib})
    add_test(NAME host_tick COMMAND host_tick_test)
    foreach(mode listen dedicated substeps)
        add_executable(host_serverframe_${mode}_test tests/host_serverframe_test.c)
        add_dependencies(host_serverframe_${mode}_test engine_rs_clock_tests)
        target_link_libraries(host_serverframe_${mode}_test PRIVATE ${_rust_lib})
        add_test(NAME host_serverframe_${mode} COMMAND host_serverframe_${mode}_test)
    endforeach()
    target_compile_definitions(host_serverframe_dedicated_test PRIVATE SERVERONLY)
    target_compile_definitions(host_serverframe_substeps_test PRIVATE FPS_20)
    # Group animation cycling (#1137): header-only.
    add_executable(anim_cycle_test tests/anim_cycle_test.c)
    if(NOT MSVC)
        target_link_libraries(anim_cycle_test PRIVATE m)
    endif()
    add_test(NAME anim_cycle COMMAND anim_cycle_test)
    add_executable(language_test tests/language_test.c hexen2/cl_string.c
        h2shared/host_string.c ${UHEXEN2_SHARED}/qsnprint.c)
    target_compile_definitions(language_test PRIVATE WEBSOFT WEBQUAKE NO_SPLASHES)
    add_test(NAME language COMMAND language_test)
    add_executable(game_rules_test tests/game_rules_test.c hexen2/game_rules.c)
    target_compile_definitions(game_rules_test PRIVATE WEBSOFT WEBQUAKE NO_SPLASHES)
    add_test(NAME game_rules COMMAND game_rules_test)
    # cl_muzzle's arithmetic and rules (#567): header-only.
    add_executable(cl_muzzle_test tests/cl_muzzle_test.c)
    target_include_directories(cl_muzzle_test PRIVATE hexen2)
    if(NOT MSVC)
        target_link_libraries(cl_muzzle_test PRIVATE m)
    endif()
    add_test(NAME cl_muzzle COMMAND cl_muzzle_test)
    # r_softemu_mdl_warp's scenery exemption (mdl_warp_math.h): the rule is
    # header-only; the wiring is read from gl_rmain.c / gl_model.c as text.
    add_executable(mdl_warp_test tests/mdl_warp_test.c)
    target_include_directories(mdl_warp_test PRIVATE h2shared)
    target_compile_definitions(mdl_warp_test PRIVATE
        MDLWARP_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT MSVC)
        target_link_libraries(mdl_warp_test PRIVATE m)
    endif()
    add_test(NAME mdl_warp COMMAND mdl_warp_test)
    # Sys_OpenURL's undo of the nix launcher's GL environment for a spawned
    # browser (sys_launcherenv.h): header-only, POSIX setenv/popen.
    # checks.portable-gl also runs it under the real scripts/nix-gl-env.sh.
    if(UNIX)
        add_executable(launcherenv_test tests/launcherenv_test.c)
        target_include_directories(launcherenv_test PRIVATE h2shared)
        add_test(NAME launcherenv COMMAND launcherenv_test)
    endif()
    # Menu pointer geometry (issue #137): header-only, same cheap shape.
    add_executable(menu_pointer_test tests/menu_pointer_test.c)
    add_test(NAME menu_pointer COMMAND menu_pointer_test)
    # Real loose-file lookup in temporary install/user trees (mkdtemp).
    if(UNIX)
        add_executable(mod_package_test tests/mod_package_test.c
            h2shared/sys_fopen.c ${UHEXEN2_SHARED}/qsnprint.c)
        target_compile_definitions(mod_package_test PRIVATE SERVERONLY)
        add_test(NAME mod_package COMMAND mod_package_test)
    endif()
    # scr_conchars_yellow's per-glyph swap: draw_charset.c includes no engine
    # header, so the test links the real file.
    add_executable(draw_charset_test tests/draw_charset_test.c h2shared/draw_charset.c)
    target_include_directories(draw_charset_test PRIVATE h2shared)
    add_test(NAME draw_charset COMMAND draw_charset_test)
    # jsHexen2 TextEff frame names, sequences and the blood screen's timing
    # (#808): texteff.c includes no engine header either.
    add_executable(texteff_test tests/texteff_test.c h2shared/texteff.c)
    target_include_directories(texteff_test PRIVATE h2shared)
    if(NOT MSVC)
        target_link_libraries(texteff_test PRIVATE m)
    endif()
    add_test(NAME texteff COMMAND texteff_test)
    # Cubemap chrome's strength rule, mask name, octahedral normal, normal
    # matrix and cube basis (#31): envmap.c includes no engine header either.
    add_executable(envmap_test tests/envmap_test.c h2shared/envmap.c)
    target_include_directories(envmap_test PRIVATE h2shared ${UHEXEN2_SHARED})
    if(NOT MSVC)
        target_link_libraries(envmap_test PRIVATE m)
    endif()
    add_test(NAME envmap COMMAND envmap_test)
    # Planar water reflection maths (#30): waterreflect.c includes no engine
    # header, so the test links the real file.
    add_executable(waterreflect_test tests/waterreflect_test.c h2shared/waterreflect.c)
    target_include_directories(waterreflect_test PRIVATE h2shared)
    if(NOT MSVC)
        target_link_libraries(waterreflect_test PRIVATE m)
    endif()
    add_test(NAME waterreflect COMMAND waterreflect_test)
    # vid_restart GL-context lifetime (issue #205).  Same source-text shape as
    # brush_render_state_test: the caches are file-static in TUs that need SDL
    # and the GL backend to link.
    add_executable(vid_restart_context_test tests/vid_restart_context_test.c)
    target_compile_definitions(vid_restart_context_test PRIVATE
        VID_RESTART_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME vid_restart_context COMMAND vid_restart_context_test)
    add_executable(host_class_test tests/host_class_test.c)
    target_compile_definitions(host_class_test PRIVATE SERVERONLY)
    add_test(NAME host_class COMMAND host_class_test)
    # SV_CheckBottom's corner box (issue #278).  Source-text shape again:
    # SV_CheckBottom reaches sv.models[], SV_Move and Con_Printf, so it cannot
    # link here, and the bug was an extra assignment rather than wrong
    # arithmetic -- see the test's header comment.
    add_executable(sv_checkbottom_test tests/sv_checkbottom_test.c)
    target_compile_definitions(sv_checkbottom_test PRIVATE
        SV_CHECKBOTTOM_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME sv_checkbottom COMMAND sv_checkbottom_test)
    # HW_VERSION_* vs HW_BASE_VERSION (issue #279).  Text again, but for a
    # different reason than the others: there is no runtime to link, both
    # sides are preprocessor tokens in one header.
    add_executable(version_cvar_test tests/version_cvar_test.c)
    target_compile_definitions(version_cvar_test PRIVATE
        VERSION_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME version_cvar COMMAND version_cvar_test)
    # HexenWorld wire particle types (issue #309): the map is header-only;
    # that cl_hw.c uses it is checked as source text.
    add_executable(hw_particle_map_test tests/hw_particle_map_test.c)
    target_include_directories(hw_particle_map_test PRIVATE hexen2)
    target_compile_definitions(hw_particle_map_test PRIVATE
        HW_PARTICLE_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME hw_particle_map COMMAND hw_particle_map_test)
endif()

engine_rs_attach(${EXECUTABLE_NAME} client ${RUST_ENGINE_CLIENT_FEATURES})
target_sources(${EXECUTABLE_NAME} PRIVATE ${RUST_ENGINE_RS_DIR}/net_loop_h2_target.c)

#============================================================================
# Link Libraries
#============================================================================
# SDL is always required.  Both may legitimately be empty on Emscripten, where
# SDL arrives through -sUSE_SDL=3 rather than a path; an empty entry is a hard
# error for target_include_directories, not a no-op.
if(SDL_LIBRARY)
    target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${SDL_LIBRARY})
endif()
if(SDL_INCLUDE_DIR)
    target_include_directories(${EXECUTABLE_NAME} PRIVATE ${SDL_INCLUDE_DIR})
endif()

# Platform-specific linking
if(EMSCRIPTEN)
    # Emscripten links GL/SDL statically — no extra libraries needed
    target_link_libraries(${EXECUTABLE_NAME} PRIVATE m)
elseif(WIN32)
    # Windows libraries
    target_link_libraries(${EXECUTABLE_NAME} PRIVATE
        opengl32
        ws2_32
        winmm
        shell32     # CommandLineToArgvW (sys_cmdline.c)
    )

    # Target codec packages discovered via pkg-config.
    if(USE_CODEC_VORBIS AND VORBIS_FOUND)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${VORBIS_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${VORBIS_INCLUDE_DIRS})
    endif()
    if(USE_CODEC_XMP AND XMP_FOUND)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${XMP_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${XMP_INCLUDE_DIRS})
    endif()
    if(USE_CODEC_OPUS AND OPUS_FOUND)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${OPUS_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${OPUS_INCLUDE_DIRS})
    endif()
elseif(UNIX)
    # OpenGL, or GLESv2 for the ES tier (see USE_GLES above)
    if(USE_GLES)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${GLESV2_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${GLESV2_INCLUDE_DIRS})
    else()
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE OpenGL::GL)
    endif()

    # System libraries
    target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${M_LIBRARY})
    if(DL_LIBRARY)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${DL_LIBRARY})
    endif()

    # ALSA
    if(USE_ALSA_FOUND)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${ALSA_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${ALSA_INCLUDE_DIRS})
    endif()

    # Codec libraries for Linux
    if(USE_CODEC_VORBIS AND VORBIS_FOUND)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${VORBIS_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${VORBIS_INCLUDE_DIRS})
    endif()
    # FLAC/MP3: dr_flac/dr_mp3 are built-in, no external libraries to link
    if(USE_CODEC_XMP AND XMP_FOUND)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${XMP_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${XMP_INCLUDE_DIRS})
    endif()
    if(USE_CODEC_OPUS AND OPUS_FOUND)
        target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${OPUS_LIBRARIES})
        target_include_directories(${EXECUTABLE_NAME} PRIVATE ${OPUS_INCLUDE_DIRS})
    endif()
endif()

if(USE_SOUND AND USE_CODEC_FFMPEG)
    target_compile_definitions(${EXECUTABLE_NAME} PRIVATE USE_CODEC_FFMPEG)
    target_link_libraries(${EXECUTABLE_NAME} PRIVATE PkgConfig::FFMPEG)
endif()

# FluidSynth MIDI
if(USE_SOUND AND FLUIDSYNTH_FOUND)
    target_link_libraries(${EXECUTABLE_NAME} PRIVATE ${FLUIDSYNTH_LIBRARIES})
    target_include_directories(${EXECUTABLE_NAME} PRIVATE ${FLUIDSYNTH_INCLUDE_DIRS})
endif()

#============================================================================
# Install Targets
#============================================================================
install(TARGETS ${EXECUTABLE_NAME}
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
if(WIN32)
    install(FILES "${SDL_LIB_DIR}/SDL3.dll" DESTINATION bin)
endif()

#============================================================================
# Dedicated Server (h2ded)
#============================================================================
# Client-free build: no renderer, no video, no sound, no input.  Everything is
# driven by the SERVERONLY define, which switches quakeinc.h over to the
# BSP-only sv_model.h header set and compiles out the client halves of
# sv_main/sv_user/net_*/pr_*/quakefs/zone/cmd.  This target replaces the
# engine/hexen2/server/Makefile that was dropped in the build-system cleanup.
if(BUILD_DEDICATED)
if(EMSCRIPTEN OR (NOT UNIX AND NOT WIN32))
    # The web target has no use for a server at all.
    message(WARNING "BUILD_DEDICATED is only wired up for Unix and Windows hosts - skipping h2ded")
else()
    # Shares COMMON_SOURCES with the client; the removals below are the parts
    # of that list that cannot compile without a client.
    set(SERVER_SOURCES ${COMMON_SOURCES})
    list(REMOVE_ITEM SERVER_SOURCES
        ${ENGINE_TOP}/hexen2/host.c        # superseded by hexen2/server/host.c
        ${ENGINE_TOP}/hexen2/host_cmd.c    # superseded by hexen2/server/host_cmd.c
        ${ENGINE_TOP}/hexen2/host_async.c  # background-save worker needs SDL threads
    )
    # (wad.c used to be removed here too -- gfx.wad lumps are renderer-only
    # data.  It is no longer an engine source at all: the wad port lives in the
    # Rust archive, and h2ded simply never calls it.)
    list(APPEND SERVER_SOURCES
        ${ENGINE_TOP}/hexen2/server/host.c
        ${ENGINE_TOP}/hexen2/server/host_cmd.c
        ${COMMONDIR}/sv_model.c            # BSP-only replacement for gl_model.c
    )

    # Network + system layer.  hexen2/server/sys_{unix,win}.c are the SDL-free
    # counterparts of hexen2/sys_{unix,win}.c, so sys_sdl.c is not needed either.
    if(WIN32)
        list(APPEND SERVER_SOURCES
            ${ENGINE_TOP}/hexen2/net_win.c
            ${ENGINE_TOP}/hexen2/net_wins.c
            ${ENGINE_TOP}/hexen2/server/sys_win.c
            ${COMMONDIR}/sys_cmdline.c
        )
    else()
        list(APPEND SERVER_SOURCES ${ENGINE_TOP}/hexen2/server/sys_unix.c)
    endif()

    # No WIN32 flag on Windows: h2ded is a console program with a plain main(),
    # and its output is the server console.
    add_executable(h2ded ${SERVER_SOURCES})
    target_compile_definitions(h2ded PRIVATE SERVERONLY)

    engine_rs_attach(h2ded h2ded ${RUST_ENGINE_H2DED_FEATURES})
    if(WIN32)
        target_link_libraries(h2ded PRIVATE ws2_32 winmm shell32)
    else()
        target_link_libraries(h2ded PRIVATE ${M_LIBRARY})
    endif()

    install(TARGETS h2ded RUNTIME DESTINATION bin)

    message(STATUS "Dedicated server: h2ded enabled")
endif()
endif()

#============================================================================
# HexenWorld Dedicated Server (hwsv)
#============================================================================
# Raven's QuakeWorld-derived multiplayer fork: its own protocol, its own
# gamecode (hwprogs.dat), client-side prediction, a master server.  It is a
# SEPARATE engine that happens to share h2shared with Hexen II -- not a mode of
# the Hexen II server -- so it gets its own source list rather than a subset of
# COMMON_SOURCES.  Built with H2W as well as SERVERONLY; hexenworld/shared
# carries its own quakedef.h, protocol.h and progdefs.h, and must precede
# h2shared on the include path so those shadow the Hexen II versions.
#
# Needs the official HexenWorld data (hw/pak4.pak) at runtime; the engine
# refuses to start without it.  See FS_Init's GAME_HEXENWORLD gate.
if(BUILD_HEXENWORLD)
if(EMSCRIPTEN OR (NOT UNIX AND NOT WIN32))
    message(WARNING "BUILD_HEXENWORLD is only wired up for Unix and Windows hosts - skipping hwsv")
else()
    set(HW_TOP ${ENGINE_TOP}/hexenworld)

    set(HWSV_SOURCES
        # portable bits shared with every other target
        ${UHEXEN2_SHARED}/q_endian.c
        ${UHEXEN2_SHARED}/qsnprint.c
        # h2shared, compiled here with -DH2W.  cvar.c, zone.c and cmd.c are not
        # compiled: all three are ported and live in the Rust archive, and none
        # of them has an H2W arm that changes what is compiled into this target
        # (cmd.c's H2W arm only selects a diagnostic).  The per-target values and
        # predicates the ports need come from engine/rust/{zone,cmd}_target.c,
        # which this target compiles with -DSERVERONLY.
        ${COMMONDIR}/common.c
        ${COMMONDIR}/miniz.c
        ${COMMONDIR}/host_string.c
        ${COMMONDIR}/sv_model.c
        ${COMMONDIR}/bspx.c
        ${SERVER_PHYSICS_SOURCES}
        ${COMMONDIR}/pr_cmds.c
        ${COMMONDIR}/pr_edict.c
        ${COMMONDIR}/pr_exec.c
        # PR_FindBundleDir: hwsv falls back to the hwprogs.dat shipped
        # beside it when the gamedir has none (#37).
        ${COMMONDIR}/sys_exedir.c
        # Sys_fopen: UTF-8 paths on Windows (#647).
        ${COMMONDIR}/sys_fopen.c
        # HexenWorld's own shared layer.  info_str and huffman, like the
        # h2shared ports above, come from the Rust engine archive, and so do
        # the transport and the channel: net_udp.c and net_chan.c are not
        # compiled here, the plain NET_* and Netchan_* names their C calls are
        # forwarded from the Rust modules by engine/rust/net_udp_hw_target.c
        # and engine/rust/net_chan_target.c.
        ${RUST_ENGINE_RS_DIR}/pmove_target.c
        ${RUST_ENGINE_RS_DIR}/sv_user_hw_target.c
        ${RUST_ENGINE_RS_DIR}/pmovetst_target.c
        # the server proper
        # sv_effect.c is engine/rust/src/sv_effect_hw.rs (#1153)
        ${RUST_ENGINE_RS_DIR}/sv_effect_hw_target.c
        # only the cheats flag and the flood protection settings: the
        # operator commands are engine/rust/src/sv_ccmds_hw.rs (#1171)
        ${HW_TOP}/server/sv_ccmds.c
        ${RUST_ENGINE_RS_DIR}/sv_ccmds_hw_target.c
        # sv_ents.c is engine/rust/src/sv_ents_hw.rs (#469 slice G)
        # only the server's globals: the functions are
        # engine/rust/src/sv_spawn_hw.rs (#1136)
        ${HW_TOP}/server/sv_init.c
        ${RUST_ENGINE_RS_DIR}/sv_spawn_hw_target.c
        # less SV_CalcPing, SV_FullClientUpdate and SV_ExtractFromUserinfo
        # (#469 slice H1), the packet filtering (slice H2), the
        # connectionless packet handlers (slice H3), the client drop and
        # frame helpers (slice H4a), the connection request,
        # SVC_DirectConnect (slice H4b), the packet reader and the frame,
        # SV_ReadPackets and SV_Frame (slice H4c), the master heartbeat,
        # final message, shutdown and network init (slice I1), and the
        # server init (slice I2), which are engine/rust/src/sv_main_hw.rs:
        # what is left is the server's globals, its cvars and SV_Error
        # (variadic)
        ${HW_TOP}/server/sv_main.c
        ${HW_TOP}/server/sv_send.c
        ${RUST_ENGINE_RS_DIR}/sv_multicast_hw_target.c
        ${RUST_ENGINE_RS_DIR}/sv_send_hw_target.c
        # sv_player and four cvars. sv_ucmd_hw.rs executes client commands;
        # sv_user_hw.rs owns command replay and the pmove area walk.
        ${HW_TOP}/server/sv_user.c
        ${RUST_ENGINE_RS_DIR}/sv_ucmd_hw_target.c
    )
    if(WIN32)
        list(APPEND HWSV_SOURCES ${HW_TOP}/server/sys_win.c ${COMMONDIR}/sys_cmdline.c)
    else()
        list(APPEND HWSV_SOURCES ${HW_TOP}/server/sys_unix.c)
    endif()

    add_executable(hwsv ${HWSV_SOURCES})
    target_compile_definitions(hwsv PRIVATE H2W SERVERONLY)

    engine_rs_attach(hwsv hwsv ${RUST_ENGINE_HWSV_FEATURES})
    # Order matters: hexenworld/shared shadows h2shared for quakedef.h et al.
    target_include_directories(hwsv BEFORE PRIVATE
        ${HW_TOP}/server
        ${HW_TOP}/shared
        ${COMMONDIR}
        ${UHEXEN2_SHARED}
    )
    if(WIN32)
        target_link_libraries(hwsv PRIVATE ws2_32 winmm shell32)
    else()
        target_link_libraries(hwsv PRIVATE ${M_LIBRARY})
    endif()

    install(TARGETS hwsv RUNTIME DESTINATION bin)

    message(STATUS "HexenWorld server: hwsv enabled")
endif()
endif()


#============================================================================
# Summary
#============================================================================
message(STATUS "")
message(STATUS "=== hexenwail Configuration ===")
message(STATUS "Target OS: ${TARGET_OS}")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "Sound support: ${USE_SOUND}")
message(STATUS "ALSA: ${USE_ALSA}")
message(STATUS "Vorbis codec: ${USE_CODEC_VORBIS}")
message(STATUS "MP3 codec: ${USE_CODEC_MP3}")
message(STATUS "FLAC codec: ${USE_CODEC_FLAC}")
message(STATUS "FluidSynth MIDI: ${FLUIDSYNTH_FOUND}")
message(STATUS "MIDI fallback codec (libTiMidity): ${TIMIDITY_CODEC_ENABLED}")
message(STATUS "Tracker (libxmp): ${USE_CODEC_XMP}")
message(STATUS "UMX container:    ${USE_CODEC_UMX}")
message(STATUS "Opus codec:       ${USE_CODEC_OPUS}")
message(STATUS "FFmpeg music:     ${USE_CODEC_FFMPEG}")
message(STATUS "Dedicated server: ${BUILD_DEDICATED}")
message(STATUS "=============================")
message(STATUS "")

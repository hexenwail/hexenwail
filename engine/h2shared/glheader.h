/* glheader.h: opengl system includes */

#ifndef __GLHEADER_H
#define __GLHEADER_H

/* Emscripten/WebGL2 is one instance of the GL ES 3.0 tier, not the whole of
 * it -- see the USE_GLES option in engine/CMakeLists.txt.  The build system
 * already implies one from the other, but a hand-rolled compile that defines
 * only __EMSCRIPTEN__ must not silently fall through to the desktop headers,
 * so the implication is restated here where every GL translation unit sees
 * it.  uhexen2-0py6. */
#if defined(__EMSCRIPTEN__) && !defined(USE_GLES)
#define USE_GLES 1
#endif

#if defined(USE_GLES)
#include <GLES3/gl3.h>
/* The runtime header is emscripten's alone -- a desktop ES build (Mesa,
 * ANGLE) has no such thing. */
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#elif defined(PLATFORM_WINDOWS)
#include <windows.h>
#include <GL/gl.h>

#elif defined(PLATFORM_OSX)
/* SDL's: <OpenGL/gl.h> (2.1 era), then Khronos's glext.h for the 3.x/4.x
 * names the desktop tier compiles against, each section skipped where Apple
 * already has it.  macOS draws through SDL_GPU (RG_ONLY); this is for the
 * compile, and the names the null-GL table answers (#340).
 * A compile with no SDL3 on its include path -- the transport fixture
 * (scripts/check-rust-net-h2-fixture.sh) builds the network C with
 * -DGLQUAKE and nothing else -- takes Apple's header alone, as before. */
#if defined(__has_include)
#  if __has_include(<SDL3/SDL_opengl.h>)
#    include <SDL3/SDL_opengl.h>
#  else
#    include <OpenGL/gl.h>
#  endif
#else
#include <SDL3/SDL_opengl.h>
#endif

#elif defined(PLATFORM_MAC)
#include <gl.h>

#elif defined(__MORPHOS__)
#include <proto/tinygl.h>
#include <tgl/gl.h>

#elif defined(__AROS__) /* ABIv0, AROSMesa */
#include <GL/gl.h>

#elif defined(__amigaos4__)
#include <GL/gl.h>

#else	/* other unix */
#include <GL/gl.h>
#endif

#ifndef APIENTRY
#define	APIENTRY
#endif

/* GL types that may be missing from older/minimal GL headers (e.g. MinGW) */
#ifndef GL_VERSION_1_5
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;
#endif

/* GLsync / GLuint64 — required for GL_ARB_sync (core 3.2).  Minimal GL
 * headers (MinGW, some older system headers) miss these.  uhexen2-8pc2. */
#ifndef GL_ARB_sync
typedef struct __GLsync *GLsync;
#endif
#ifndef GL_VERSION_3_2
#include <stdint.h>
typedef uint64_t GLuint64;
typedef int64_t  GLint64;
#endif

/* include our function pointers */
#include "gl_func.h"

/* VBO/VAO constants (GL 1.5+ / GL 2.0+) */
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER				0x8892
#define GL_ELEMENT_ARRAY_BUFFER			0x8893
#define GL_STREAM_DRAW				0x88E0
#define GL_STATIC_DRAW				0x88E4
#define GL_DYNAMIC_DRAW				0x88E8
#endif

/* Legacy primitive modes.  GLES3/WebGL2 drops them, but GL_ImmEnd/GL_ImmDraw
 * still take them as a mode argument and convert to triangles themselves
 * (gl_vbo.c), so they must keep their real GL values — a caller passing 0
 * here would fall through to the raw glDrawArrays path as GL_POINTS. */
#ifdef USE_GLES
#ifndef GL_QUADS
#define GL_QUADS				0x0007
#endif
#ifndef GL_POLYGON
#define GL_POLYGON				0x0009
#endif
/* Polygon mode.  GLES3/WebGL2 drops it, but the showtris pass still names
 * its modes when routing them through R_SetPolygonMode, so they must keep
 * their real GL values. */
#ifndef GL_LINE
#define GL_LINE					0x1B01
#endif
#ifndef GL_FILL
#define GL_FILL					0x1B02
#endif
#endif

#ifndef	GL_TEXTURE0
#define	GL_TEXTURE0				0x84C0
#define	GL_TEXTURE1				0x84C1
#define	GL_TEXTURE2				0x84C2
#define	GL_TEXTURE3				0x84C3
#define	GL_TEXTURE4				0x84C4
#define	GL_TEXTURE5				0x84C5

#define	GL_ACTIVE_TEXTURE			0x84E0
#define	GL_CLIENT_ACTIVE_TEXTURE_ARB		0x84E1
#define	GL_MAX_TEXTURE_UNITS_ARB		0x84E2
#endif

#ifndef	GL_MULTISAMPLE_ARB
#define	GL_MULTISAMPLE_ARB			0x809D
#endif

#ifndef	GL_SAMPLE_ALPHA_TO_COVERAGE
#define	GL_SAMPLE_ALPHA_TO_COVERAGE		0x809E
#endif

#ifndef	GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define	GL_TEXTURE_MAX_ANISOTROPY_EXT		0x84FE
#define	GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT	0x84FF
#endif

/* GL 3.3+ texture swizzle (uhexen2-khsa r11).  Mingw's GL headers stop at
 * 1.1, so spell the enum value out for the Windows cross-compile. */
#ifndef	GL_TEXTURE_SWIZZLE_A
#define	GL_TEXTURE_SWIZZLE_A			0x8E45
#endif

/* Texture LOD clamp, GL 1.2.  Same story as the swizzle above -- mingw's GL
 * headers stop at 1.1, so GL_UploadCompressed's mip-range clamp does not
 * compile for the Windows cross-build without these spelled out. */
#ifndef	GL_TEXTURE_BASE_LEVEL
#define	GL_TEXTURE_BASE_LEVEL			0x813C
#endif
#ifndef	GL_TEXTURE_MAX_LEVEL
#define	GL_TEXTURE_MAX_LEVEL			0x813D
#endif

/* FBO (framebuffer object) enums */
/* GL 4.0 / GL_ARB_sample_shading -- vid_fsaamode.  Defined here because the
 * system GL header on an older SDK may predate 4.0 even where the driver has
 * the entry point; the enum is stable.  uhexen2-a5nn.27 */
#ifndef GL_SAMPLE_SHADING
#define GL_SAMPLE_SHADING			0x8C36
#endif

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER				0x8D40
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER			0x8CA8
#define GL_DRAW_FRAMEBUFFER			0x8CA9
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING			0x8CA6
#endif
#ifndef GL_RGBA8
#define GL_RGBA8				0x8058
#endif
#ifndef GL_RGB8
#define GL_RGB8					0x8051
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER				0x8D41
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0			0x8CE0
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT			0x8D00	/* 0x8CE1 is GL_COLOR_ATTACHMENT1 */
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE			0x8CD5
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24			0x81A6
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER			0x8B31
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER			0x8B30
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS			0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS				0x8B82
#endif
#ifndef GL_SHADING_LANGUAGE_VERSION
#define GL_SHADING_LANGUAGE_VERSION		0x8B8C
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE			0x812F
#endif
#ifndef GL_TEXTURE_3D
#define GL_TEXTURE_3D				0x806F
#endif
#ifndef GL_TEXTURE_WRAP_R
#define GL_TEXTURE_WRAP_R			0x8072
#endif
#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY			0x8C1A
#endif
#ifndef GL_R8
#define GL_R8					0x8229
#endif
#ifndef GL_RED
#define GL_RED					0x1903
#endif
#ifndef GL_INFO_LOG_LENGTH
#define GL_INFO_LOG_LENGTH			0x8B84
#endif

/* FP16 texture format (OpenGL 3.0 / ES 3.0) — HDR rendering */
#ifndef GL_RGBA16F
#define GL_RGBA16F				0x881A
#endif
#ifndef GL_RGBA32F	/* MBOIT moment target (gl_postprocess.c, #87); absent from the mingw headers */
#define GL_RGBA32F				0x8814
#endif
/* r_ssao's targets and barriers (gl_ssao.c, #188); the mingw headers lack them. */
#ifndef GL_R8
#define GL_R8					0x8229
#endif
#ifndef GL_RG16F
#define GL_RG16F				0x822F
#endif
#ifndef GL_R16UI
#define GL_R16UI				0x8234
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT		0x821A
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8			0x88F0
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY				0x88B8
#endif
#ifndef GL_READ_WRITE
#define GL_READ_WRITE				0x88BA
#endif
#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY				0x88B9
#endif
#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT	0x00000020
#endif
#ifndef GL_TEXTURE_UPDATE_BARRIER_BIT
#define GL_TEXTURE_UPDATE_BARRIER_BIT		0x00000100
#endif
#ifndef GL_RGB10_A2
#define GL_RGB10_A2				0x8059
#endif

/* Integer texture formats (OpenGL 3.0 / ES 3.0) */
#ifndef GL_R32UI
#define GL_R32UI				0x8236
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER				0x8D94
#endif

/* UBO (Uniform Buffer Object) — OpenGL 3.1 / ES 3.0 */
#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER			0x8A11
#endif
#ifndef GL_INVALID_INDEX
#define GL_INVALID_INDEX			0xFFFFFFFFu
#endif
#ifndef GL_UNIFORM_BLOCK_DATA_SIZE
#define GL_UNIFORM_BLOCK_DATA_SIZE		0x8A40
#endif

/* SSBO (Shader Storage Buffer Object) — OpenGL 4.3 */
#ifndef GL_SHADER_STORAGE_BUFFER
#define GL_SHADER_STORAGE_BUFFER		0x90D2
#endif
/* How many indexed SSBO binding points the driver has.  4.3 guarantees only 8,
 * and gl_worldcull.c's cull pass already claims all eight, so the clustered
 * light buffer has to ask (uhexen2-26bm). */
#ifndef GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS
#define GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS	0x90DD
#endif

/* Compute shader (OpenGL 4.3) */
#ifndef GL_COMPUTE_SHADER
#define GL_COMPUTE_SHADER			0x91B9
#endif
#ifndef GL_SHADER_STORAGE_BARRIER_BIT
#define GL_SHADER_STORAGE_BARRIER_BIT		0x00002000
#endif
#ifndef GL_COMMAND_BARRIER_BIT
#define GL_COMMAND_BARRIER_BIT			0x00000040
#endif
#ifndef GL_BUFFER_UPDATE_BARRIER_BIT
#define GL_BUFFER_UPDATE_BARRIER_BIT		0x00000200
#endif
#ifndef GL_ELEMENT_ARRAY_BARRIER_BIT
#define GL_ELEMENT_ARRAY_BARRIER_BIT		0x00000002
#endif
#ifndef GL_DRAW_INDIRECT_BUFFER
#define GL_DRAW_INDIRECT_BUFFER			0x8F3F
#endif

/* Integer texture formats (core GL 3.0) -- the light-cluster froxel grid is
 * an RGBA32UI 3D image (gl_lightcluster.c).  uhexen2-a5nn.1. */
#ifndef GL_RGBA32UI
#define GL_RGBA32UI				0x8D70
#endif
#ifndef GL_RGBA_INTEGER
#define GL_RGBA_INTEGER				0x8D99
#endif

/* Cubemap textures (core GL 1.3, and core in GLES 3.0 / WebGL2, so the
 * cubemap skybox path reaches every tier).  MinGW's <GL/gl.h> ships only
 * GL 1.1 constants, so the Windows cross-compile needs these.  uhexen2-ctk9. */
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP			0x8513
#endif
#ifndef GL_TEXTURE_CUBE_MAP_NEGATIVE_Z
#define GL_TEXTURE_CUBE_MAP_NEGATIVE_Z		0x851A	/* mingw's gl.h stops at GL 1.1 */
#endif
#ifndef GL_TEXTURE_CUBE_MAP_POSITIVE_X
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X		0x8515
#endif
#ifndef GL_TEXTURE_BINDING_CUBE_MAP
#define GL_TEXTURE_BINDING_CUBE_MAP		0x8514
#endif
/* Desktop-only (GL 3.2 / ARB_seamless_cube_map).  Not in GLES 3.0, where
 * seamless filtering is instead mandatory behaviour -- so the ES tier gets
 * for free what this enum buys on the desktop. */
#ifndef GL_TEXTURE_CUBE_MAP_SEAMLESS
#define GL_TEXTURE_CUBE_MAP_SEAMLESS		0x884F
#endif

/* GL_ARB_shader_image_load_store (core 4.2) — image bindings used by the
 * Hi-Z pyramid build (gl_worldcull.c).  MinGW's <GL/gl.h> ships only GL
 * 1.1 constants, so the Windows cross-compile needs these explicitly. */
#ifndef GL_R32F
#define GL_R32F					0x822E
#endif
#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY				0x88B9
#endif
#ifndef GL_TEXTURE_FETCH_BARRIER_BIT
#define GL_TEXTURE_FETCH_BARRIER_BIT		0x00000008
#endif
#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT	0x00000020
#endif

#ifndef GL_MAX_SAMPLES
#define GL_MAX_SAMPLES				0x8D57
#endif

/* GL_ARB_buffer_storage (core 4.4) — persistent-mapped buffers.
 * Used by gl_buffer.c streaming ring (uhexen2-8pc2). */
#ifndef GL_MAP_PERSISTENT_BIT
#define GL_MAP_PERSISTENT_BIT			0x0040
#endif
#ifndef GL_MAP_COHERENT_BIT
#define GL_MAP_COHERENT_BIT			0x0080
#endif
#ifndef GL_DYNAMIC_STORAGE_BIT
#define GL_DYNAMIC_STORAGE_BIT			0x0100
#endif

/* GL_ARB_map_buffer_range (core 3.0) */
#ifndef GL_MAP_READ_BIT
#define GL_MAP_READ_BIT				0x0001
#define GL_MAP_WRITE_BIT			0x0002
#define GL_MAP_INVALIDATE_RANGE_BIT		0x0004
#define GL_MAP_INVALIDATE_BUFFER_BIT		0x0008
#define GL_MAP_FLUSH_EXPLICIT_BIT		0x0010
#define GL_MAP_UNSYNCHRONIZED_BIT		0x0020
#endif

/* GL_ARB_sync (core 3.2) — fence sync */
#ifndef GL_SYNC_GPU_COMMANDS_COMPLETE
#define GL_SYNC_GPU_COMMANDS_COMPLETE		0x9117
#endif
#ifndef GL_SYNC_FLUSH_COMMANDS_BIT
#define GL_SYNC_FLUSH_COMMANDS_BIT		0x00000001
#endif
#ifndef GL_TIMEOUT_EXPIRED
#define GL_TIMEOUT_EXPIRED			0x911B
#endif
#ifndef GL_CONDITION_SATISFIED
#define GL_CONDITION_SATISFIED			0x911C
#endif
#ifndef GL_ALREADY_SIGNALED
#define GL_ALREADY_SIGNALED			0x911A
#endif
#ifndef GL_WAIT_FAILED
#define GL_WAIT_FAILED				0x911D
#endif
#ifndef GL_TIMEOUT_IGNORED
#define GL_TIMEOUT_IGNORED			0xFFFFFFFFFFFFFFFFull
#endif

/* Buffer alignment queries for SSBO/UBO sub-ranges */
#ifndef GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT
#define GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT	0x90DF
#endif
#ifndef GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT		0x8A34
#endif

#endif	/* __GLHEADER_H */

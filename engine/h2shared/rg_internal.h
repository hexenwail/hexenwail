/* rg_internal.h -- SDL_GPU backend: what the rg_*.c files share (#340 P1c)
 *
 * Private to the backend: only engine/h2shared/rg_*.c include this
 * (tools/test_rg_sources.py).  The seams see rg_device.h alone.
 *
 *   rg_device.c    device, swapchain, cvars, the unhandled-request counters
 *   rg_resource.c  textures and samplers, keyed by the GL texture names
 *   rg_shader.c    SPIR-V loading and reflection, programs by GL-shaped name
 *   rg_pipeline.c  graphics pipelines, cached by draw state + program + layout
 *   rg_buffer.c    buffers and vertex arrays, keyed by the GL names (P2d)
 *   rg_frame.c     the frame recorder: draws per render-target segment, one
 *                  copy pass per segment, the scene target and the present
 *   rg_target.c    framebuffers and renderbuffers, keyed by the GL names, and
 *                  the blits between them (P4a-2)
 *   rg_compute.c   compute dispatches, a compute pass each (P5a-2)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef RG_INTERNAL_H
#define RG_INTERNAL_H

#ifndef USE_SDL_GPU
#error rg_internal.h belongs to the SDL_GPU backend; include it only from rg_*.c
#endif

#include "rg_device.h"
#include "gl_pipeline.h"

/* GL enums the backend maps, spelled here because the mingw-w64 gl.h is GL
 * 1.1 and glheader.h only carries what the GL renderer itself needs. */
#ifndef GL_BGRA
#define GL_BGRA				0x80E1
#endif
#ifndef GL_BGR
#define GL_BGR				0x80E0
#endif
#ifndef GL_RG
#define GL_RG				0x8227
#endif
#ifndef GL_RG8
#define GL_RG8				0x822B
#endif
#ifndef GL_R16F
#define GL_R16F				0x822D
#endif
#ifndef GL_R32F
#define GL_R32F				0x822E
#endif
#ifndef GL_RG16F
#define GL_RG16F			0x822F
#endif
#ifndef GL_R16UI
#define GL_R16UI			0x8234
#endif
#ifndef GL_R32UI
#define GL_R32UI			0x8236
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F			0x8814
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F			0x881A
#endif
#ifndef GL_RGBA32UI
#define GL_RGBA32UI			0x8D70
#endif
#ifndef GL_RGB10_A2
#define GL_RGB10_A2			0x8059
#endif
#ifndef GL_SRGB8
#define GL_SRGB8			0x8C41
#endif
#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8			0x8C43
#endif
#ifndef GL_DEPTH_COMPONENT16
#define GL_DEPTH_COMPONENT16		0x81A5
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24		0x81A6
#endif
#ifndef GL_DEPTH_COMPONENT32F
#define GL_DEPTH_COMPONENT32F		0x8CAC
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8		0x88F0
#endif
#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL		0x84F9
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER			0x8D94
#endif
#ifndef GL_RGBA_INTEGER
#define GL_RGBA_INTEGER			0x8D99
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT			0x140B
#endif
#ifndef GL_UNSIGNED_INT_8_8_8_8_REV
#define GL_UNSIGNED_INT_8_8_8_8_REV	0x8367
#endif
#ifndef GL_UNSIGNED_INT_24_8
#define GL_UNSIGNED_INT_24_8		0x84FA
#endif
#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY		0x8C1A
#endif
#ifndef GL_TEXTURE_CUBE_MAP_ARRAY
#define GL_TEXTURE_CUBE_MAP_ARRAY	0x9009
#endif
#ifndef GL_TEXTURE_2D_MULTISAMPLE
#define GL_TEXTURE_2D_MULTISAMPLE	0x9100
#endif
#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL		0x813C
#endif
#ifndef GL_TEXTURE_MIN_LOD
#define GL_TEXTURE_MIN_LOD		0x813A
#endif
#ifndef GL_TEXTURE_MAX_LOD
#define GL_TEXTURE_MAX_LOD		0x813B
#endif
#ifndef GL_TEXTURE_LOD_BIAS
#define GL_TEXTURE_LOD_BIAS		0x8501
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE		0x884C
#endif
#ifndef GL_TEXTURE_COMPARE_FUNC
#define GL_TEXTURE_COMPARE_FUNC		0x884D
#endif
#ifndef GL_COMPARE_REF_TO_TEXTURE
#define GL_COMPARE_REF_TO_TEXTURE	0x884E
#endif
#ifndef GL_TEXTURE_SWIZZLE_A
#define GL_TEXTURE_SWIZZLE_A		0x8E45
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT		0x8370
#endif
#ifndef GL_CLAMP_TO_BORDER
#define GL_CLAMP_TO_BORDER		0x812D
#endif
#ifndef GL_CONSTANT_COLOR
#define GL_CONSTANT_COLOR		0x8001
#endif
#ifndef GL_ONE_MINUS_CONSTANT_COLOR
#define GL_ONE_MINUS_CONSTANT_COLOR	0x8002
#endif
#ifndef GL_INCR_WRAP
#define GL_INCR_WRAP			0x8507
#endif
#ifndef GL_DECR_WRAP
#define GL_DECR_WRAP			0x8508
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY			0x88B8
#endif
#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY			0x88B9
#endif
#ifndef GL_READ_WRITE
#define GL_READ_WRITE			0x88BA
#endif
#ifndef GL_DRAW_INDIRECT_BUFFER
#define GL_DRAW_INDIRECT_BUFFER		0x8F3F
#endif

/* rg_device.c */
extern SDL_GPUDevice	*rg_dev;
extern SDL_Window	*rg_win;
extern qboolean		rg_headless;	/* -gpuheadless: no swapchain (#340 P5f) */
float	*RG_ClearColor (void);		/* gpu_clearcolor, rgb */
/* Whether the device filters depth format `fmt` linearly when it is sampled,
 * compare on or off (#340 P6b).  Optional in Vulkan
 * (VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT), so asked of the device
 * when it is made; false on a driver nothing asks, and on any format but the
 * five depth ones. */
qboolean RG_DepthFiltersLinear (SDL_GPUTextureFormat fmt);
/* Whether the device could be asked; unasked, RG_DepthFiltersLinear answers
 * yes (GL's filter kept, as before #340 P6b) and renderer_status says so. */
qboolean RG_DepthFiltersAsked (void);
/* Whether the device blends into colour format `fmt` (#340 P6c): optional in
 * Vulkan for R32_FLOAT and R32G32B32A32_FLOAT
 * (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT), asked when the device is
 * made; true for every format whose blending is mandatory, and for all of
 * them on a driver nothing asks (RG_FormatBlendsAsked false). */
qboolean RG_FormatBlends (SDL_GPUTextureFormat fmt);
qboolean RG_FormatBlendsAsked (void);

/* ------------------------------------------------------------------ */
/* rg_resource.c                                                       */
/* ------------------------------------------------------------------ */

/* What a shader samples: the image dimensionality its SPIR-V declares.  A
 * texture unit holds one texture per GL target, so this picks which. */
typedef enum {
	RG_TT_2D,
	RG_TT_3D,
	RG_TT_CUBE,
	RG_TT_2D_ARRAY,
	RG_TT_CUBE_ARRAY,
	RG_TT_COUNT
} rg_textype_t;

/* What a sampler returns, from its SPIR-V sampled type: a float sampler
 * reads a float, unorm or depth format, an int / uint sampler only an
 * integer format of its own signedness.  Vulkan makes any other pairing an
 * error at the draw. */
typedef enum {
	RG_SC_FLOAT,
	RG_SC_SINT,
	RG_SC_UINT,
	RG_SC_COUNT
} rg_sampclass_t;

/* A sampler's GL texture unit before anything names one: a draw binds it a
 * placeholder (R_ProgramSamplerUnit, gl_shader.c). */
#define RG_UNIT_NONE	0xFF

/* The zeroed buffer a read-only storage-buffer slot of a graphics stage is
 * bound to when its GL binding point holds nothing SDL_GPU can bind (since
 * P2e; before it, every slot): LightBuffer before the light cluster's
 * first build (point 8 keeps lc_ssbo after it), an instanced batch's pose
 * buffer of the format it is not.
 * Big enough for the fixed part of every such block in engine/shaders --
 * the largest is salias_inst_vert's ShadeDots, float[4096]; the others end
 * in runtime arrays, whose minimum is empty.  tools/test_sdlgpu_bindings.py
 * holds every blob to it. */
#define RG_SSBO_STANDIN_BYTES	16384

void	RG_Res_Init (void);
void	RG_Res_Shutdown (void);
/* The texture and sampler a draw binds for a sampler reading GL unit `unit`
 * (RG_UNIT_NONE: none) as dimensionality `type` and class `sclass` -- a depth
 * texture with a compare sampler when `shadow` -- created now if it has not
 * been.  A placeholder of exactly that kind when the unit holds nothing the
 * sampler can read: opaque white (float), zero (int, uint), depth 1.0
 * (shadow).  Stamps the texture as read by the current segment, so a later
 * upload into it flushes the segment first.  False, and counted, when there
 * is nothing to bind at all (a multisample sampler, a placeholder kind the
 * device lacks): the draw has to be dropped. */
qboolean RG_Res_ForDraw (GLuint unit, rg_textype_t type, rg_sampclass_t sclass, qboolean shadow,
			 SDL_GPUTextureSamplerBinding *out);
/* The depth placeholders are cleared rather than uploaded (a depth upload is
 * not portable): one depth-only render pass per layer, once, outside any
 * other pass.  rg_frame.c calls this after each copy pass. */
void	RG_Res_ClearPlaceholders (SDL_GPUCommandBuffer *cmd);
/* Bytes of queued texture uploads, and writing them: `RG_Res_StageUploads`
 * copies every queued upload into `dst` (mapped transfer memory at
 * `base`) and records where; `RG_Res_IssueUploads` issues them into the copy
 * pass and frees the queue. */
Uint32	RG_Res_PendingBytes (void);
void	RG_Res_StageUploads (Uint8 *dst, Uint32 base);
void	RG_Res_IssueUploads (SDL_GPUCopyPass *copy, SDL_GPUTransferBuffer *tb);
/* After the frame's command buffer is submitted: release what deletes and
 * re-creations retired during it. */
void	RG_Res_EndFrame (void);
void	RG_Res_Status (void);
/* Texture `name` as a render target with `usage` (COLOR_TARGET or
 * DEPTH_STENCIL_TARGET), realized now: its SDL texture, format, usage and
 * size.  `layer` -1: a defined 2D texture, as glFramebufferTexture2D
 * attaches; otherwise that layer of a 2D array, cube map or cube-map array,
 * as glFramebufferTextureLayer does (#340 P6b).  False unless it is such a
 * texture, created with that usage, and has the layer.  The first time a new
 * texture is asked for, its clears are queued, one per layer
 * (RG_Res_ClearTargets): a never-written Vulkan image loads undefined, where
 * GL gives a texture defined with no data zeros (#340 P4a-2). */
qboolean RG_Res_RenderTarget (GLuint name, SDL_GPUTextureUsageFlags usage, int layer, SDL_GPUTexture **tex,
			      SDL_GPUTextureFormat *fmt, SDL_GPUTextureUsageFlags *have, int *w, int *h,
			      int *samples);
/* Drop SAMPLER from `name`'s usage: a renderbuffer's hidden texture, with
 * `samples` per texel (1: not multisampled; #340 P6d), which nothing can
 * sample in SDL_GPU anyway.  A change of sample count re-creates the
 * texture.  The count is what RG_SupportedSamples gives for the format:
 * GL's glRenderbufferStorageMultisample makes at least the samples asked
 * for, and SDL_GPU has 2, 4 and 8, each optional per format; 0 when the
 * device has none that many (counted), and the texture then is never made,
 * so a framebuffer with it is incomplete and the chain falls back to no
 * MSAA, as GL's does on an incomplete MSAA FBO. */
void	RG_Res_TargetOnly (GLuint name, int samples);
/* The smallest sample count, at least `want`, that SDL_GPU can make a 2D
 * render target of `internalformat` with: 1 for want <= 1, 0 for none. */
int	RG_SupportedSamples (GLenum internalformat, int want);
/* SDL's sample count for `samples` (1, 2, 4, 8; anything else 1). */
SDL_GPUSampleCount RG_SampleCount (int samples);
/* The queued creation clears, a render pass each, outside any other pass.
 * rg_frame.c calls this ahead of each segment's copy pass, so an upload
 * queued into a new target lands after its clear. */
void	RG_Res_ClearTargets (SDL_GPUCommandBuffer *cmd);
/* Image unit `unit` (R_BindImageTexture's shadow) as a compute pass's
 * read-write binding for a stage image of dimensionality `type`, realized
 * now with its storage usage.  `cover` is the dispatch's extent in
 * invocations: the binding cycles only when the dispatch overwrites the
 * whole texture (write-only, one level and one layer, every texel covered),
 * since cycling discards what the texture held.  False, and counted, when
 * the unit holds nothing SDL_GPU can bind so: the dispatch is dropped
 * (#340 P5a-2). */
qboolean RG_Res_StorageImage (int unit, rg_textype_t type, const Uint32 cover[3],
			      SDL_GPUStorageTextureReadWriteBinding *out);
/* The dispatch that bound image unit `unit` was recorded: its texture holds
 * what the pass wrote, not GL's zeros (RG_ReadTexture). */
void	RG_Res_StorageImageWritten (int unit);
/* Whether image unit `unit` holds the texture the open segment draws into. */
qboolean RG_Res_ImageIsTarget (int unit);
/* Whether image unit `unit` holds the texture a sampler of dimensionality
 * `type` reading GL unit `sunit` would sample (#340 P5d). */
qboolean RG_Res_ImageSampled (int unit, GLuint sunit, rg_textype_t type);
/* A read-only storage texture (#340 P5f, graphics since P7c): the texture GL
 * unit `unit` holds for `type`, with COMPUTE_STORAGE_READ usage (compute) or
 * GRAPHICS_STORAGE_READ (graphics: an integer texture, the light grid), else
 * a placeholder -- the 2D float one for compute, the zero int / uint ones
 * for a draw.  SDL puts it in the storage layout with a barrier whose second
 * scope is the reading stage, so reading it needs no wait, where sampling
 * it does (RG_Frame_ComputeBegin).  False: nothing to bind, counted; a
 * compute caller drops its dispatch rather than read a placeholder as data. */
qboolean RG_Res_StorageRead (GLuint unit, rg_textype_t type, rg_sampclass_t sclass, qboolean graphics,
			     SDL_GPUTexture **out);
/* Image unit `unit`'s binding `b` (RG_Res_StorageImage's) moved onto a
 * scratch texture of the bound level's size and format, made once per shape
 * and kept: a dispatch that samples a texture and writes one of its levels
 * would have that level in the storage layout while the sampler's view,
 * which takes in every level, says read-only -- Vulkan faults it
 * (VUID-vkCmdDispatch-imageLayout-00344, the Hi-Z reduce).  `home` is where
 * the caller copies the scratch to once the pass ends, `size` the extent,
 * and `preload` whether the level's texels must be copied in first, which
 * GL keeps where a dispatch stores nothing.  False, and counted, when no
 * scratch can be made: the dispatch is dropped. */
qboolean RG_Res_StorageScratch (int unit, const Uint32 cover[3], SDL_GPUStorageTextureReadWriteBinding *b,
				SDL_GPUTextureLocation *home, Uint32 size[3], qboolean *preload);
/* A dispatch's bindings begin: the scratch textures it is handed are not
 * the ones a full table gives up while it binds. */
void	RG_Res_ScratchBegin (void);
/* Whether a sampler of dimensionality `type` reading GL unit `unit` would
 * be handed a texture of the engine's rather than a placeholder: what a
 * dispatch that samples has to wait for (#340 P5c).  The placeholders are
 * written once, at boot. */
qboolean RG_Res_UnitHolds (GLuint unit, rg_textype_t type);
/* Whether GL unit `unit`, for dimensionality `type`, holds the texture the
 * open segment draws into: a dispatch sampling it ends the segment first, a
 * pending clear of it among that (#340 P5d). */
qboolean RG_Res_UnitIsTarget (GLuint unit, rg_textype_t type);

/* ------------------------------------------------------------------ */
/* rg_shader.c                                                         */
/* ------------------------------------------------------------------ */

#define RG_MAX_STAGE_SAMPLERS	16
#define RG_MAX_STAGE_UBOS	4
#define RG_MAX_STAGE_SSBOS	8
#define RG_MAX_STAGE_IMAGES	8	/* GL 4.3's minimum of image units */

typedef struct {
	char		name[32];
	Uint8		binding;
	Uint8		type;		/* rg_textype_t */
	Uint8		sclass;		/* rg_sampclass_t */
	Uint8		shadow;		/* depth-compare (a *Shadow sampler) */
	Uint8		ms;		/* multisample: nothing SDL_GPU can sample (P6) */
	Uint8		unit;		/* the GL texture unit it reads, RG_UNIT_NONE */
} rgsampler_t;

typedef struct {
	char		name[32];
	Uint8		binding;	/* the SDL_GPU push slot */
	int		block;		/* rg_frame.c's registered block, -1 none */
} rgubo_t;

/* When a storage slot may read the zeroed stand-in without that being a gap
 * in the routing (#520).  A stage declares every block any of its paths
 * reads, and on GL a block the draw does not read may have nothing bound. */
typedef enum {
	RG_SSBO_NEEDED,		/* every draw reads it: nothing bound is counted */
	RG_SSBO_POSE,		/* one pose format of several, read only while VertParams'
				 * u_poseverttype is its format: unbound is expected while
				 * the flushed u_poseverttype names another pose block of
				 * the same stage */
	RG_SSBO_COMPUTE_FED	/* only the light cluster fills it, and every read is behind
				 * a uniform C leaves 0 without a grid: unbound is expected
				 * while R_LightCluster_Available () is false (#340 P5a-2);
				 * since P5b the cluster runs under -gpu, and a frame it
				 * ran finds lc_ssbo at the point */
} rg_ssbokind_t;

/* A read-only storage block (#340 P2e).  GL binds it by binding point and
 * SDL_GPU by slot, and the Vulkan SPIR-V keeps only the slot: the point is
 * found from the block's name (RG_StoragePoint), the convention every
 * engine/shaders stage keeps, as u_textureN's is for samplers. */
typedef struct {
	char		name[32];
	Uint8		slot;		/* the SDL_GPU storage-buffer slot */
	Uint8		kind;		/* rg_ssbokind_t */
	Sint8		format;		/* RG_SSBO_POSE: the poseverttype_t it is read for, else -1 */
	int		point;		/* the GL_SHADER_STORAGE_BUFFER binding point, -1 none */
} rgssbo_t;

/* A compute stage's storage image (#340 P5a-2): set 1, binding 0..n-1.
 * IMGBIND takes one number for GL and Vulkan, so the binding is also the
 * GL image unit R_BindImageTexture names. */
typedef struct {
	char		name[32];
	Uint8		binding;
	Uint8		type;		/* rg_textype_t */
} rgimage_t;

typedef struct {
	int		num_samplers;
	rgsampler_t	samplers[RG_MAX_STAGE_SAMPLERS];
	int		num_ubos;
	rgubo_t		ubos[RG_MAX_STAGE_UBOS];
	int		num_ssbos;	/* read-only storage buffers, the reflection row's */
	rgssbo_t	ssbos[RG_MAX_STAGE_SSBOS];
	/* read-only storage textures, in the samplers' set after the samplers:
	 * a compute stage's since #340 P5f (the Hi-Z pyramid, SSAO's tables),
	 * a graphics stage's since P7c (the light grid, an integer texture
	 * D3D12 cannot sample).  A texture with no sampler, read with
	 * texelFetch.  `binding` is the SDL_GPU slot, `unit` the GL texture
	 * unit it reads, as a sampler's; sclass is the texel class; shadow and
	 * ms are unused. */
	int		num_rotex;
	rgsampler_t	rotex[RG_MAX_STAGE_SAMPLERS];
	/* a compute stage's set 1 (#340 P5a-2): storage images, then
	 * read-write storage buffers, each slot counted from 0 */
	int		num_images;
	rgimage_t	images[RG_MAX_STAGE_IMAGES];
	int		num_rwssbos;
	rgssbo_t	rwssbos[RG_MAX_STAGE_SSBOS];
	/* the stage's inputs by location, and which of them are integer
	 * typed (#340 P6b): a vertex stage's attributes */
	Uint32		in_mask, in_int_mask, in_sint_mask;
} rgstage_t;

typedef struct {
	GLuint			name;
	rprog_id_t		id;
	qboolean		compute;
	SDL_GPUShader		*vs, *fs;
	SDL_GPUComputePipeline	*cs;
	rgstage_t		stage[RPROG_MAX_STAGES];
} rgprog_t;

void	RG_Shader_Init (void);
void	RG_Shader_Shutdown (void);
/* Where this run's .vk.spv blobs come from, for the log ("the embedded
 * table (N blobs)" or "-gpushaders <dir>"), NULL if nowhere; RG_CreateDevice
 * refuses -gpu without them. */
const char *RG_ShaderSource (void);
/* The shader formats this binary embeds (#340 P7b): SPIR-V always, DXIL
 * and MSL where the build's platform has D3D12 / Metal.  RG_CreateDevice
 * offers SDL these; rg_shader.c then hands each stage the one the device's
 * driver takes. */
SDL_GPUShaderFormat RG_EmbeddedFormats (void);
const rgprog_t *RG_Program (GLuint name);
int	RG_ProgramCount (void);
/* The GL_SHADER_STORAGE_BUFFER binding point the engine binds storage block
 * `block` to (GL_BindBufferBase / Range), -1 for a block it never binds, and
 * its rg_ssbokind_t (RG_SSBO_NEEDED for a block the table does not name)
 * with, in *format, the poseverttype_t an RG_SSBO_POSE block is read for
 * (-1 otherwise). */
int	RG_StoragePoint (const char *block);
rg_ssbokind_t RG_StorageKind (const char *block, int *format);
/* The binding point of a compute stage's storage block: its own table
 * (the world cull's blocks), then RG_StoragePoint's (#340 P5a-2). */
int	RG_ComputeStoragePoint (const char *block);

/* ------------------------------------------------------------------ */
/* rg_pipeline.c                                                       */
/* ------------------------------------------------------------------ */

/* A vertex layout: the pipeline's vertex input state, zero-padded so it
 * can be compared as bytes.  Interned (RG_LayoutIntern), and the pipeline
 * key carries the id (#340 P2d). */
#define RG_MAX_VBUFS	8	/* vertex buffer slots */
#define RG_MAX_VATTRS	16	/* attribute locations, GL's minimum */

typedef struct {
	Uint32		pitch;
	Uint32		instance;	/* 1: instance-rate */
} rgvslot_t;

typedef struct {
	Uint32		location, slot, format, offset;	/* format: SDL_GPUVertexElementFormat */
} rgvattr_t;

typedef struct {
	Uint32		num_slots, num_attrs;
	rgvslot_t	slot[RG_MAX_VBUFS];
	rgvattr_t	attr[RG_MAX_VATTRS];
} rgvlayout_t;

/* immvert_t (gl_vbo.c): pos3 tc2 lm2 color4, 44 bytes, interned first by
 * RG_Pipeline_Init. */
#define RG_VL_IMM	0u
/* No vertex buffer and no attribute: RG_DrawArrays's bufferless fullscreen
 * passes (#340 P4e), interned second. */
#define RG_VL_NONE	1u

void	RG_Pipeline_Init (void);
void	RG_Pipeline_Shutdown (void);
/* Pipeline pre-warm (#340 decision 7): make the pipelines earlier runs
 * recorded for `prog` (rg_progs' own copy, which outlives the call), from
 * RG_ProgramCreate; and the renderer_status line of what pipelines cost. */
void	RG_Pipeline_Prewarm (const rgprog_t *prog);
/* Evict and release every cached graphics pipeline built for `program`
 * (called from RG_ProgramDelete after RG_Frame_Flush; #77). */
void	RG_Pipeline_ForgetProgram (GLuint program);
void	RG_Pipeline_Status (void);
/* The id of `layout`, interned now if it is new; past the table's size an
 * id RG_PipelineFor refuses (counted), so the draw is dropped. */
Uint32	RG_LayoutIntern (const rgvlayout_t *layout);
int	RG_LayoutCount (void);
/* RG_PipelineFor is declared after rgtarget_t, below. */
int	RG_PipelineCount (void);

/* ------------------------------------------------------------------ */
/* rg_buffer.c                                                         */
/* ------------------------------------------------------------------ */

/* What an indexed draw reads from the bound VAO.  vb[s] NULL is the
 * constant slot, whose bytes (consts, one FLOAT4 -- or UINT4, an integer
 * input's -- per location in layout order) rg_frame.c puts in its stream
 * and whose vb_ofs it fills. */
typedef struct {
	rgvlayout_t	layout;
	SDL_GPUBuffer	*vb[RG_MAX_VBUFS];
	Uint32		vb_ofs[RG_MAX_VBUFS];
	int		const_slot;	/* -1: every input has an array */
	int		nconst;
	float		consts[RG_MAX_VATTRS][4];
	SDL_GPUBuffer	*ib;
	SDL_GPUBufferUsageFlags ib_usage;	/* the element buffer's, RGB_Usage's */
	Uint32		ib_count;	/* indices the element buffer holds */
	int		nreads;		/* rg_buffer.c's buffers the draw reads */
	void		*reads[RG_MAX_VBUFS + 1];
} rgvinput_t;

void	RG_Buf_Init (void);
void	RG_Buf_Shutdown (void);
/* The bound VAO's buffers and layout for a draw with `index_bytes`-wide
 * indices; false, and counted, when there is nothing SDL_GPU can draw from.
 * RG_Buf_MarkRead stamps those buffers as read by the open segment, once
 * the draw is recorded, so an upload into one ends the segment first. */
qboolean RG_Buf_ForDraw (int index_bytes, rgvinput_t *in);
/* After RG_Buf_ForDraw: every input in `mask` (a vertex stage's in_mask)
 * the layout still lacks gets a constant, as a GL attribute with its array
 * off reads its current value.  RG_Buf_ForDraw already feeds ATTR_POSITION ..
 * ATTR_COLOR; this is the rest, the skeletal stages' a_indices (location 4,
 * uvec4) where a Quake or MD3 VAO leaves it off and sshadow_alias_vert's
 * other arms never read it: a vertex input the pipeline does not supply is
 * VUID-VkGraphicsPipelineCreateInfo-Input-07904.  `int_mask`'s are UINT4
 * and `sint_mask`'s INT4, (0, 0, 0, 1), GL's initial value; the rest FLOAT4,
 * glVertexAttrib4f's. */
void	RG_Buf_FeedInputs (rgvinput_t *in, Uint32 mask, Uint32 int_mask, Uint32 sint_mask);
/* Whether the bound VAO is one RG_DrawArrays can draw from: made, and with
 * no attribute enabled (#340 P4e); false, and counted, otherwise.  GL core
 * draws nothing with VAO 0 bound, so neither does this. */
qboolean RG_Buf_Bufferless (void);
void	RG_Buf_MarkRead (const rgvinput_t *in);
/* Queued buffer uploads, as RG_Res_PendingBytes / StageUploads /
 * IssueUploads, and the buffers retired during the frame. */
/* The buffer bound to GL_SHADER_STORAGE_BUFFER binding point `point`, for
 * a draw's storage slot; NULL, and counted, when there is none SDL_GPU can
 * bind whole (nothing bound, no data, a range at a non-zero offset or past
 * the buffer): the slot keeps the zeroed stand-in.  `unbound_ok` is the
 * caller's proof that the draw does not read the slot (rg_ssbokind_t):
 * nothing bound is then not counted; the other refusals still are.  *read
 * is what RG_Buf_StampRead takes once the draw is recorded (#340 P2e). */
SDL_GPUBuffer *RG_Buf_Storage (int point, qboolean unbound_ok, void **read);
void	RG_Buf_StampRead (void *read);
/* The buffer bound to GL_DRAW_INDIRECT_BUFFER, for an indirect draw whose
 * command is the `bytes` at byte `offset`; NULL, and counted, when nothing
 * is bound or the command is not inside it (#340 P5c).  *read as
 * RG_Buf_Storage's. */
SDL_GPUBuffer *RG_Buf_Indirect (GLintptr offset, Uint32 bytes, void **read);
Uint32	RG_Buf_PendingBytes (void);
void	RG_Buf_StageUploads (Uint8 *dst, Uint32 base);
void	RG_Buf_IssueUploads (SDL_GPUCopyPass *copy, SDL_GPUTransferBuffer *tb);
void	RG_Buf_EndFrame (void);
void	RG_Buf_Status (void);

/* ------------------------------------------------------------------ */
/* rg_frame.c / rg_target.c: render targets (#340 P4a-2)               */
/* ------------------------------------------------------------------ */

/* The colour targets a pass can have: OIT's MRT needs 2 (#340 P6c), and
 * SDL_GPU takes up to 8. */
#define RG_MAX_COLOR	4

/* What a render pass draws into.  depth NULL and dfmt INVALID when there is
 * no depth attachment.  color[0 .. ncolor-1] are the colour targets, in
 * draw-buffer order (GL_COLOR_ATTACHMENT0 + i); ncolor 0 when none is drawn,
 * and every unused slot NULL / INVALID / 0, so two targets compare as
 * bytes (RG_Frame_BindTarget).  The read side has GL_COLOR_ATTACHMENT0
 * alone, the attachment a blit reads. */
typedef struct {
	SDL_GPUTexture			*color[RG_MAX_COLOR], *depth;
	SDL_GPUTextureFormat		cfmt[RG_MAX_COLOR], dfmt;
	SDL_GPUTextureUsageFlags	cusage[RG_MAX_COLOR], dusage;
	int				ncolor;
	int				w, h;
	/* the layer/face of each colour target (0 for a 2D texture, 0..5 for a
	 * cubemap face attached via glFramebufferTexture2D, #185) */
	int				clayer[RG_MAX_COLOR];
	/* the layer of `depth` the pass draws into, and whether it is one
	 * layer of a layered texture (glFramebufferTextureLayer: a layer-face
	 * of the shadow maps' cube-map array) or a whole 2D one (layer 0;
	 * #340 P6b) */
	int				dlayer;
	qboolean			dlayered;
	/* every attachment's sample count, 1 for none multisampled (#340 P6d:
	 * the MSAA scene's renderbuffers); the pipelines drawing into it are
	 * keyed with it.  Last, and an int, so the struct has no tail padding
	 * for RG_Frame_BindTarget's memcmp to read (pinned below). */
	int				samples;
} rgtarget_t;

COMPILE_TIME_ASSERT (rgtarget_unpadded, sizeof(rgtarget_t) == offsetof (rgtarget_t, samples) + sizeof(int));

/* The pipeline for the current draw state (gl_pipeline.c's shadow), `prog`,
 * primitive and layout id, into target `tgt`'s formats (its colour targets,
 * each with its own blend, and its depth), created on first use; NULL when
 * the state has no SDL_GPU equivalent (logged once through
 * RG_NoteUnhandled). */
SDL_GPUGraphicsPipeline *RG_PipelineFor (const rgprog_t *prog, SDL_GPUPrimitiveType prim,
					 Uint32 layout, const rgtarget_t *tgt);

void	RG_Target_Init (void);
void	RG_Target_Shutdown (void);
void	RG_Target_Status (void);
/* Texture name `tex` is deleted: GL detaches it; here every framebuffer
 * drops it, since the name is handed out again. */
void	RG_Target_TextureDeleted (GLuint tex);
/* Framebuffer `fbo` (0: the scene) as a target, if it is complete. */
qboolean RG_Target_Resolve (GLuint fbo, rgtarget_t *out);

/* ------------------------------------------------------------------ */
/* rg_frame.c                                                          */
/* ------------------------------------------------------------------ */

void	RG_Frame_Init (void);
void	RG_Frame_Shutdown (void);
/* gpu_fault_inject's arm: the next `frames` frames fail (rg_device.c). */
void	RG_Frame_FaultInject (int frames);
/* The device failed `frames` frames in a row, the first with `err`: ends
 * the run with a message saying how to start on GL (rg_device.c). */
void	RG_DeviceFailed (int frames, const char *err);
/* Ends the open segment (copy pass, then its render pass) so that what is
 * recorded next sees a change that cannot share a pass with what came
 * before: an upload into a texture an earlier draw of the segment reads.
 * Outside a frame, submits the queued uploads alone. */
void	RG_Frame_Flush (void);
/* Serial of the open segment, for RG_Res_ForDraw's hazard stamp. */
unsigned int RG_Frame_Segment (void);
/* A unit rebind dirties just its bit, independently for each graphics
 * stage. Changes to a texture object, definition, sampler state,
 * placeholder or program mapping invalidate both stages wholesale. */
extern Uint32 rg_unit_dirty[RPROG_MAX_STAGES];
extern unsigned int rg_bind_gen;
#define RG_BIND_CHANGED()	(rg_bind_gen++)
/* Every RG_NoteUnhandled call, so a memo never skips a counted one. */
extern unsigned long rg_unhandled_calls;
qboolean RG_Frame_SegmentHasDraws (void);
/* The open segment draws into or clears the current target: its render
 * pass, which runs after the segment's copy pass, writes it. */
qboolean RG_Frame_SegmentWritesTarget (void);
void	RG_Frame_End (qboolean show);	/* RG_EndFrame's body */
void	RG_Frame_Status (void);
/* The block rg_frame.c registered under `name`, -1 if none. */
int	RG_Frame_BlockIndex (const char *name);
/* A depth format with a stencil aspect (D24S8 / D32S8). */
qboolean RG_FormatHasStencil (SDL_GPUTextureFormat fmt);
/* The scene's depth format, which GL_DEPTH24_STENCIL8 maps to, so that a
 * depth copy between the scene and a framebuffer is between one format. */
SDL_GPUTextureFormat RG_Frame_DepthFormat (void);
/* Draws go to framebuffer `fbo` (0: the scene) from now on.  Ends the open
 * segment only if it has something for the old target (draws, a clear), or
 * if what `fbo` resolves to changed: a call per GL bind, and per attachment
 * change of the bound framebuffer, costs nothing otherwise. */
void	RG_Frame_BindTarget (GLuint fbo);
/* `tex` is about to be deleted or re-created: if the current target holds
 * it, what the segment drew into it lands first, and the target is resolved
 * again before the next draw. */
void	RG_Frame_ReleaseTarget (const SDL_GPUTexture *tex);
void	RG_Frame_SceneTarget (rgtarget_t *out);
/* `tex` is the colour or depth the open segment draws into (a sampler
 * reading it would be a feedback loop; a delete or a re-definition of it
 * has to let the segment's draws land first). */
qboolean RG_Frame_TargetHolds (const SDL_GPUTexture *tex);
/* Whether a compute dispatch's bindings are being made: between
 * RG_Frame_ComputeBegin, which ended the segment's render pass, and
 * RG_Frame_ComputeEnd.  A target's texture is sampler-readable then
 * (#340 P5d: the Hi-Z copy reads the post chain's scene depth while its
 * framebuffer is still the one bound). */
qboolean RG_Frame_ComputeBinding (void);
/* End the open segment and hand back the frame's command buffer, for a blit
 * or a copy between passes; NULL outside a frame or on a device failure.
 * Room is kept in it for one blit's descriptors (#617). */
SDL_GPUCommandBuffer *RG_Frame_Break (void);
/* The most sampler and view descriptors one command buffer may bind, 0 for
 * no limit: D3D12's per-command-buffer heaps, or gpu_descbudget (#617). */
void	RG_DescriptorCaps (Uint32 *samplers, Uint32 *views);
/* rg_target.c resolved a multisampled colour target into a 1x one, in a
 * render pass of its own after RG_Frame_Break (#340 P6d): counted per frame
 * for renderer_status. */
void	RG_Frame_CountResolve (void);

/* Compute (#340 P5a-2, rg_compute.c).  The command buffer a compute pass
 * goes into, after the open segment's draws -- and its clear, when
 * `touches_target` says the dispatch reads or writes the texture the segment
 * draws into -- or, with no draws, after a copy pass of the queued uploads
 * alone, the pending clear kept for the next render pass.  NULL on a device
 * failure.  RG_Frame_ComputeEnd after the pass, `dispatched` false when the
 * dispatch was dropped: outside a frame (the palette LUT at boot) it submits
 * what was recorded, as RG_Frame_Flush does. */
/* `samples`: the dispatch reads a texture through a sampler, so what the
 * command buffer has recorded is submitted and waited on first (SDL 3.4.12
 * syncs a texture's return to SAMPLER for the graphics stages only). */
/* `samplers` and `views`: the descriptors the dispatch binds, held to the
 * command buffer's budget (RG_DescriptorCaps, #617) like a draw's. */
SDL_GPUCommandBuffer *RG_Frame_ComputeBegin (qboolean touches_target, qboolean samples,
					    Uint32 samplers, Uint32 views);
void	RG_Frame_ComputeEnd (qboolean dispatched);
/* The zeroed storage stand-in, for a slot with nothing bound. */
SDL_GPUBuffer *RG_Frame_Standin (void);
/* Block `block`'s flushed copy and its size, for a dispatch's push. */
const void *RG_Frame_BlockFlushed (int block, int *size);
/* Read `bytes` back from one texture region or one buffer region (the other
 * NULL) into `dst`, synchronously: what is recorded lands first, and is
 * submitted and waited on.  In a frame the frame goes on in a new command
 * buffer with none of the end-of-frame work done (RGF_SubmitMidFrame). */
qboolean RG_Frame_Readback (const SDL_GPUTextureRegion *tex, const SDL_GPUBufferRegion *buf,
			    void *dst, Uint32 bytes);
/* The same download without the wait (#340 P5c): recorded into the frame's
 * command buffer after what is recorded lands, and read by
 * RG_ReadbackCollect once the fence of the submit that carried it has
 * signalled.  A ticket, or 0 (counted) outside a frame, with every slot of
 * the ring pending, or on a device failure. */
unsigned int RG_Frame_ReadbackRequest (const SDL_GPUBufferRegion *buf);

/* ------------------------------------------------------------------ */
/* rg_compute.c                                                        */
/* ------------------------------------------------------------------ */

void	RG_Compute_Status (void);
/* gpu_frametimes (#340 P5f, dev-only), and the copy passes it counts */
void	RG_FrameTimes_f (void);
void	RG_Frame_CountCopyPass (void);

#endif /* RG_INTERNAL_H */

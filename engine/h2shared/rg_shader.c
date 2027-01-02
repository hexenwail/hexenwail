/* rg_shader.c -- SDL_GPU backend: shaders and programs (#340 P1c)
 *
 * A program is an rprog_id_t (gl_progid.h).  Here it becomes one
 * SDL_GPUShader per stage, created from the stage's offline Vulkan SPIR-V
 * with the resource counts gl_progid_refl.h carries, and a GL-shaped name
 * the renderer binds with R_UseProgram like any other program.
 *
 * WHERE THE SPIR-V COMES FROM (decision 6 on #340).  The blobs are compiled
 * into the binary: the build turns every <blob>.vk.spv into rg_spirv[]
 * (rg_spirv.h, engine/cmake/EmbedSpirv.cmake).  One source serves a whole
 * run, picked once:
 *
 *   1. -gpushaders <dir>, if <dir> has the probe blob: every blob is read
 *      from <dir>/<blob>.vk.spv.  The developer override -- point it at
 *      <build>/engine/generated/spirv after `make shaders_spirv` to try an
 *      edited shader without relinking.  A <dir> without the probe blob is
 *      reported and ignored.
 *   2. the embedded table.
 *
 * Nothing else on disk is looked at.  P1c also searched <exe>/spirv,
 * <basedir>/spirv and the build tree; ahead of the table those would let a
 * stale directory beside an installed binary replace the blobs it was built
 * with -- the drift embedding exists to rule out -- and behind it they could
 * never be reached, since the table always has the probe blob.
 *
 * WHICH FORMAT SDL IS HANDED (#340 P7b).  The device's driver decides:
 * SPIR-V for Vulkan, DXIL for D3D12, MSL for Metal.  A Windows build embeds
 * each row's DXIL beside its SPIR-V, an Apple build its MSL (shadercross
 * translations of the same module, EmbedSpirv.cmake); a Linux build, whose
 * SDL has Vulkan alone, neither.  Under -gpushaders the native blob is
 * <dir>/<blob>.dxil or .msl beside <dir>/<blob>.vk.spv.  The build keeps
 * them apart (generated/spirv, and generated/cross from `make
 * shaders_cross`), so copy both into one directory.  A directory without the
 * driver's format falls back to the embedded table whole, and a native blob
 * older than its .vk.spv is refused.  The SPIR-V is
 * what is reflected whatever SDL is handed: shadercross keeps its set and
 * binding numbering as SDL's D3D12 register spaces and Metal slots, so the
 * counts and slots read from it are the native blob's too.  A driver whose
 * format this run's source lacks fails RG_Shader_Init, and RG_CreateDevice
 * then refuses -gpu.
 *
 * Each blob is reflected here as it loads: the sampler and uniform-block
 * bindings, with their names, read from the SPIR-V itself.  The sampler and
 * uniform-buffer counts are checked against gl_progid_refl.h, which the
 * binary was built with; an override directory from another build fails that
 * check loudly instead of binding the wrong slots.
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef USE_SDL_GPU
#error rg_shader.c is the SDL_GPU backend; CMake compiles it only with USE_SDL_GPU
#endif

#include "quakedef.h"
#include "rg_internal.h"
#include "rg_spirv.h"
#include "gl_texbind.h"		/* RT_MAX_TEXTURE_UNITS */
#include "gl_lightcluster.h"	/* LIGHT_SSBO_BINDING */

/* This run's blob source (see the top): a -gpushaders directory, or the
 * embedded table. */
static char		rg_spvdir[MAX_OSPATH];
static char		rg_spvsource[MAX_OSPATH + 64];
static qboolean		rg_spv_fromdir, rg_spv_found;

/* The format SDL is handed (#340 P7b), picked by the driver the device
 * started on: SPIR-V for Vulkan, DXIL for D3D12, MSL for Metal.  Whatever it
 * is, the SPIR-V is still what each stage is reflected from -- the DXIL and
 * MSL are shadercross's translation of that same module, so its bindings
 * and counts are theirs. */
static SDL_GPUShaderFormat	rg_fmt = SDL_GPU_SHADERFORMAT_SPIRV;

/* One allocation per program: a recorded draw holds its rgprog_t * until
 * the segment replays, and a program created mid-frame must not move it. */
static rgprog_t		**rg_progs;
static int		rg_numprogs, rg_maxprogs;

/* ------------------------------------------------------------------ */
/* Finding the blobs                                                   */
/* ------------------------------------------------------------------ */

/* The blob every program set has; its presence marks a usable source. */
#define RG_PROBE_BLOB	"s2d.vert"

static qboolean RG_DirHasBlobs (const char *dir)
{
	char	path[MAX_OSPATH];
	FILE	*f;

	if (!dir || !*dir)
		return false;
	q_snprintf (path, sizeof(path), "%s/%s.vk.spv", dir, RG_PROBE_BLOB);
	f = Sys_fopen (path, "rb");
	if (!f)
		return false;
	fclose (f);
	q_strlcpy (rg_spvdir, dir, sizeof(rg_spvdir));
	return true;
}

static const rg_spirv_t *RG_EmbeddedBlob (const char *blob)
{
	int	i;

	for (i = 0; i < rg_spirv_count; i++)
	{
		if (!strcmp (rg_spirv[i].name, blob))
			return &rg_spirv[i];
	}
	return NULL;
}

SDL_GPUShaderFormat RG_EmbeddedFormats (void)
{
	const rg_spirv_t	*e = RG_EmbeddedBlob (RG_PROBE_BLOB);
	SDL_GPUShaderFormat	f = SDL_GPU_SHADERFORMAT_SPIRV;

	/* EmbedSpirv.cmake gives every row a format or none of them. */
	if (e && e->dxil)
		f |= SDL_GPU_SHADERFORMAT_DXIL;
	if (e && e->msl)
		f |= SDL_GPU_SHADERFORMAT_MSL;
	return f;
}

static const char *RG_FormatExt (SDL_GPUShaderFormat f)
{
	switch (f)
	{
	case SDL_GPU_SHADERFORMAT_DXIL:	return "dxil";
	case SDL_GPU_SHADERFORMAT_MSL:	return "msl";
	default:			return "vk.spv";
	}
}

/* The device's driver's format, and whether this run's source has it for
 * the probe blob: a D3D12 device with no DXIL can build no program. */
static qboolean RG_PickFormat (void)
{
	const char		*d = RG_DriverName ();
	const rg_spirv_t	*e;
	char			path[MAX_OSPATH];
	FILE			*f;

	if (!strcmp (d, "direct3d12"))
		rg_fmt = SDL_GPU_SHADERFORMAT_DXIL;
	else if (!strcmp (d, "metal"))
		rg_fmt = SDL_GPU_SHADERFORMAT_MSL;
	else
		rg_fmt = SDL_GPU_SHADERFORMAT_SPIRV;
	if (rg_fmt == SDL_GPU_SHADERFORMAT_SPIRV)
		return true;
	if (rg_spv_fromdir)
	{
		q_snprintf (path, sizeof(path), "%s/%s.%s", rg_spvdir, RG_PROBE_BLOB, RG_FormatExt (rg_fmt));
		f = Sys_fopen (path, "rb");
		if (f)
		{
			fclose (f);
			return true;
		}
		/* As a directory without the .vk.spv is: the whole run takes the
		 * embedded table, never the directory's SPIR-V with the table's
		 * DXIL, which could be two different builds of a stage. */
		Con_SafePrintf ("SDL_GPU: -gpushaders %s has no %s.%s for %s; using the embedded blobs\n",
				rg_spvdir, RG_PROBE_BLOB, RG_FormatExt (rg_fmt), d);
		rg_spv_fromdir = false;
		q_snprintf (rg_spvsource, sizeof(rg_spvsource), "the embedded table (%d blobs)",
			    rg_spirv_count);
	}
	e = RG_EmbeddedBlob (RG_PROBE_BLOB);
	if (!e || !(rg_fmt == SDL_GPU_SHADERFORMAT_DXIL ? e->dxil : e->msl))
	{
		Con_SafePrintf ("SDL_GPU: this build embeds no %s shaders for %s\n",
				RG_FormatExt (rg_fmt), d);
		return false;
	}
	return true;
}

static void RG_FindShaders (void)
{
	int	i;

	rg_spv_found = rg_spv_fromdir = false;
	i = COM_CheckParm ("-gpushaders");
	if (i && i + 1 < com_argc)
	{
		if (RG_DirHasBlobs (com_argv[i + 1]))
		{
			rg_spv_fromdir = rg_spv_found = true;
			q_snprintf (rg_spvsource, sizeof(rg_spvsource), "-gpushaders %s", rg_spvdir);
			return;
		}
		Con_SafePrintf ("SDL_GPU: -gpushaders %s has no %s.vk.spv; using the embedded blobs\n",
				com_argv[i + 1], RG_PROBE_BLOB);
	}
	if (RG_EmbeddedBlob (RG_PROBE_BLOB))
	{
		rg_spv_found = true;
		q_snprintf (rg_spvsource, sizeof(rg_spvsource), "the embedded table (%d blobs)",
			    rg_spirv_count);
	}
	else
		Con_SafePrintf ("SDL_GPU: the embedded table has no %s, and no -gpushaders <dir> "
				"holding %s.vk.spv was given\n", RG_PROBE_BLOB, RG_PROBE_BLOB);
}

const char *RG_ShaderSource (void)
{
	return rg_spv_found ? rg_spvsource : NULL;
}

/* ------------------------------------------------------------------ */
/* Reflection                                                          */
/* ------------------------------------------------------------------ */

enum {
	SPV_OpName = 5,
	SPV_OpTypeInt = 21,
	SPV_OpTypeFloat = 22,
	SPV_OpTypeVector = 23,
	SPV_OpTypeImage = 25,
	SPV_OpTypeSampledImage = 27,
	SPV_OpTypeStruct = 30,
	SPV_OpTypePointer = 32,
	SPV_OpVariable = 59,
	SPV_OpDecorate = 71,
	SPV_DecBlock = 2,
	SPV_DecBufferBlock = 3,
	SPV_DecBinding = 33,
	SPV_DecDescriptorSet = 34,
	SPV_DecLocation = 30,
	SPV_ScUniformConstant = 0,
	SPV_ScInput = 1,
	SPV_ScUniform = 2,
	SPV_ScStorageBuffer = 12,
	SPV_Dim2D = 1,
	SPV_Dim3D = 2,
	SPV_DimCube = 3
};

typedef struct {
	Uint32		op;		/* the instruction that defines the id */
	Uint32		a, b, c, d, e, f;	/* its first operands after the result id */
	Uint32		set, binding, location;
	qboolean	has_set, has_binding, has_location, block, bufblock;
	const char	*name;
} spvid_t;

/* Each storage block's GL binding point, by block name (#340 P2e).  The
 * Vulkan SPIR-V carries only the SDL_GPU slot (VERT_SSBO / FRAG_SSBO's `vk`
 * in layout.inc); the point is the `gl` beside it, which the C side binds
 * with GL_BindBufferBase / Range.  A name keeps one point in every stage
 * that declares it, so the name is the key: tools/test_rg_sources.py holds
 * this table to every storage block in engine/shaders.  The kind is when
 * nothing bound there is expected rather than a routing gap (#520). */
static const struct {
	const char	*block;
	int		point;
	rg_ssbokind_t	kind;
	int		format;		/* RG_SSBO_POSE: the u_poseverttype it is read at */
} rg_storage_points[] = {
	{ "InstanceBuffer",	0, RG_SSBO_NEEDED, -1 },	/* R_DrawAliasInstanced's GL_Upload */
	{ "PoseBuffer",		1, RG_SSBO_POSE, PV_QUAKE1 },	/* gl_mesh.c ssbo_pose */
	{ "ShadeDots",		2, RG_SSBO_NEEDED, -1 },	/* gl_shader.c ubo_shadedots */
	{ "MD3PoseBuffer",	3, RG_SSBO_POSE, PV_MD3 },	/* gl_mesh.c ssbo_pose_md3 */
	{ "BoneBuffer",		4, RG_SSBO_POSE, PV_IQM },	/* gl_mesh.c ssbo_bones */
	{ "GpuParticleBuffer",	0, RG_SSBO_NEEDED, -1 },	/* r_part.c, never drawn */
	{ "LightBuffer",	LIGHT_SSBO_BINDING, RG_SSBO_COMPUTE_FED, -1 },	/* gl_lightcluster.c lc_ssbo (P5b) */
};

/* The compute stages' storage blocks, read-only and read-write, by name
 * (#340 P5a-2).  Their GL points overlap the graphics table's (SurfaceBuffer
 * and InstanceBuffer are both point 0), so a compute stage looks here first
 * and then in rg_storage_points, which has LightBuffer: SSBO_RO / SSBO_RW's
 * `gl` in each *_comp.glsl, which tools/test_rg_sources.py holds this to. */
static const struct {
	const char	*block;
	int		point;
} rg_compute_points[] = {
	{ "SurfaceBuffer",	0 },	/* gl_worldcull.c cull_surf_ssbo */
	{ "MarkSurfBuffer",	1 },	/* cull_marksurf_ssbo */
	{ "VisBuffer",		2 },	/* the PVS, GL_Upload */
	{ "IndirectBuffer",	3 },	/* cull_indirect_buf, read-write */
	{ "SrcIndexBuffer",	4 },	/* cull_src_ibo */
	{ "DstIndexBuffer",	5 },	/* cull_dst_ibo, read-write */
	{ "DedupBuffer",	6 },	/* cull_dedup_ssbo, read-write */
	{ "StatsBuffer",	7 },	/* cull_stats_ssbo, read-write */
};

static int RG_StorageRow (const char *block)
{
	int	i;

	for (i = 0; i < (int)(sizeof(rg_storage_points) / sizeof(rg_storage_points[0])); i++)
	{
		if (!strcmp (rg_storage_points[i].block, block))
			return i;
	}
	return -1;
}

int RG_StoragePoint (const char *block)
{
	int	i = RG_StorageRow (block);

	return (i < 0) ? -1 : rg_storage_points[i].point;
}

rg_ssbokind_t RG_StorageKind (const char *block, int *format)
{
	int	i = RG_StorageRow (block);

	*format = (i < 0) ? -1 : rg_storage_points[i].format;
	return (i < 0) ? RG_SSBO_NEEDED : rg_storage_points[i].kind;
}

int RG_ComputeStoragePoint (const char *block)
{
	int	i;

	for (i = 0; i < (int)(sizeof(rg_compute_points) / sizeof(rg_compute_points[0])); i++)
	{
		if (!strcmp (rg_compute_points[i].block, block))
			return rg_compute_points[i].point;
	}
	return RG_StoragePoint (block);
}

/* An OpTypeImage's Dim and Arrayed operands as the texture kind a unit
 * holds.  Anything else (1D, rect, buffer) reads as 2D; no stage in
 * engine/shaders declares one. */
static rg_textype_t RG_ImageType (Uint32 dim, Uint32 arrayed)
{
	if (dim == SPV_Dim3D)
		return RG_TT_3D;
	if (dim == SPV_DimCube)
		return arrayed ? RG_TT_CUBE_ARRAY : RG_TT_CUBE;
	return arrayed ? RG_TT_2D_ARRAY : RG_TT_2D;
}

/* The sampler and uniform-block bindings of one stage, by name; for a
 * compute stage (rw_set 1, -1 for a graphics one) its read-write storage
 * images and buffers too. */
static qboolean RG_Reflect (const Uint32 *w, size_t nwords, int sampler_set, int ubo_set,
			    int rw_set, rgstage_t *out, const char *blob)
{
	spvid_t		*ids;
	Uint32		bound, id;
	size_t		p;
	int		nssbo = 0, nrw = 0;

	memset (out, 0, sizeof(*out));
	if (nwords < 5 || w[0] != 0x07230203u)
	{
		Con_Printf ("SDL_GPU: %s is not SPIR-V\n", blob);
		return false;
	}
	bound = w[3];
	if (bound == 0 || bound > 1u << 22)
		return false;
	ids = (spvid_t *) calloc (bound, sizeof(spvid_t));
	if (!ids)
		Sys_Error ("SDL_GPU: out of memory reflecting %s", blob);

	for (p = 5; p < nwords; )
	{
		Uint32	op = w[p] & 0xFFFF, wc = w[p] >> 16;

		if (wc == 0 || p + wc > nwords)
			break;
		switch (op)
		{
		case SPV_OpName:
			if (wc >= 3 && w[p + 1] < bound)
				ids[w[p + 1]].name = (const char *) &w[p + 2];
			break;
		case SPV_OpDecorate:
			if (wc >= 3 && w[p + 1] < bound)
			{
				spvid_t	*d = &ids[w[p + 1]];

				if (w[p + 2] == SPV_DecBlock)
					d->block = true;
				else if (w[p + 2] == SPV_DecBufferBlock)
					d->bufblock = true;
				else if (w[p + 2] == SPV_DecBinding && wc >= 4)
					d->binding = w[p + 3], d->has_binding = true;
				else if (w[p + 2] == SPV_DecDescriptorSet && wc >= 4)
					d->set = w[p + 3], d->has_set = true;
				else if (w[p + 2] == SPV_DecLocation && wc >= 4)
					d->location = w[p + 3], d->has_location = true;
			}
			break;
		case SPV_OpTypeImage:		/* result, sampled type, dim, depth, arrayed, ms, sampled */
			if (wc >= 7 && w[p + 1] < bound)
			{
				ids[w[p + 1]].op = op;
				ids[w[p + 1]].a = w[p + 3];	/* dim */
				ids[w[p + 1]].b = w[p + 5];	/* arrayed */
				ids[w[p + 1]].c = w[p + 4];	/* depth: 1 a shadow sampler */
				ids[w[p + 1]].d = w[p + 2];	/* sampled type */
				ids[w[p + 1]].e = w[p + 6];	/* multisampled */
				ids[w[p + 1]].f = (wc >= 8) ? w[p + 7] : 0;	/* 2: a storage image */
			}
			break;
		case SPV_OpTypeInt:		/* result, width, signedness */
			if (wc >= 4 && w[p + 1] < bound)
			{
				ids[w[p + 1]].op = op;
				ids[w[p + 1]].b = w[p + 3];
			}
			break;
		case SPV_OpTypeFloat:		/* result, width */
			if (wc >= 3 && w[p + 1] < bound)
				ids[w[p + 1]].op = op;
			break;
		case SPV_OpTypeVector:		/* result, component type, count */
			if (wc >= 4 && w[p + 1] < bound)
			{
				ids[w[p + 1]].op = op;
				ids[w[p + 1]].a = w[p + 2];
			}
			break;
		case SPV_OpTypeSampledImage:	/* result, image */
		case SPV_OpTypeStruct:
			if (wc >= 2 && w[p + 1] < bound)
			{
				ids[w[p + 1]].op = op;
				ids[w[p + 1]].a = (wc >= 3) ? w[p + 2] : 0;
			}
			break;
		case SPV_OpTypePointer:		/* result, storage class, type */
			if (wc >= 4 && w[p + 1] < bound)
			{
				ids[w[p + 1]].op = op;
				ids[w[p + 1]].a = w[p + 2];
				ids[w[p + 1]].b = w[p + 3];
			}
			break;
		case SPV_OpVariable:		/* result type, result, storage class */
			if (wc >= 4 && w[p + 2] < bound)
			{
				ids[w[p + 2]].op = op;
				ids[w[p + 2]].a = w[p + 1];
				ids[w[p + 2]].b = w[p + 3];
			}
			break;
		}
		p += wc;
	}

	for (id = 1; id < bound; id++)
	{
		spvid_t	*v = &ids[id], *ptr, *ty;

		if (v->op != SPV_OpVariable || v->a >= bound)
			continue;
		ptr = &ids[v->a];
		if (ptr->op != SPV_OpTypePointer || ptr->b >= bound)
			continue;
		ty = &ids[ptr->b];
		if (v->b == SPV_ScInput && v->has_location && v->location < 32)
		{
			/* An input by location (#340 P6b): a vertex stage's
			 * attributes, which a draw's vertex input has to supply
			 * whether or not the VAO enables them.  Integer ones are
			 * fed an integer constant (RG_Buf_FeedInputs). */
			Uint32	comp = (ty->op == SPV_OpTypeVector && ty->a < bound) ? ty->a : ptr->b;

			out->in_mask |= 1u << v->location;
			if (ids[comp].op == SPV_OpTypeInt)
			{
				if (ids[comp].b)
					out->in_sint_mask |= 1u << v->location;
				else
					out->in_int_mask |= 1u << v->location;
			}
			continue;
		}
		if (v->b == SPV_ScUniformConstant && ty->op == SPV_OpTypeSampledImage && ty->a < bound)
		{
			spvid_t		*img = &ids[ty->a];
			rgsampler_t	*s;
			const char	*nm = v->name ? v->name : "";

			if (out->num_samplers == RG_MAX_STAGE_SAMPLERS || !v->has_binding ||
			    v->binding >= RG_MAX_STAGE_SAMPLERS || (int)v->set != sampler_set)
			{
				Con_Printf ("SDL_GPU: %s: sampler %s outside set %d's 0..%d\n",
					    blob, nm, sampler_set, RG_MAX_STAGE_SAMPLERS - 1);
				free (ids);
				return false;
			}
			s = &out->samplers[out->num_samplers++];
			q_strlcpy (s->name, nm, sizeof(s->name));
			s->binding = (Uint8) v->binding;
			s->type = RG_ImageType (img->a, img->b);
			s->sclass = (img->d < bound && ids[img->d].op == SPV_OpTypeInt)
				    ? (ids[img->d].b ? RG_SC_SINT : RG_SC_UINT) : RG_SC_FLOAT;
			/* Every integer texture is made without SAMPLER usage
			 * (RGT_ReadUsage: D3D12 samples no integer format, SDL's
			 * validation refuses the 8- and 16-bit ones everywhere), so no
			 * texture could ever be bound here (#340 P7c).  The Vulkan arm
			 * reads integer textures as utexture* with texelFetch instead
			 * (lightgrid.inc). */
			if (s->sclass != RG_SC_FLOAT)
			{
				Con_Printf ("SDL_GPU: %s: %s is an integer sampler; integer textures are "
					    "read-only storage textures here, so declare it a utexture / "
					    "itexture under VULKAN\n", blob, nm);
				free (ids);
				return false;
			}
			s->shadow = (img->c == 1);
			s->ms = (img->e != 0);
			/* The GL unit: u_textureN reads unit N, the convention every
			 * 2D, flat, sky and particle stage follows and the unit its
			 * builder gives it.  Every other sampler (light grid,
			 * lightstyle layers, MBOIT, shadow maps, soft depth) reads
			 * the unit R_ProgramSamplerUnit names, and none until then:
			 * its binding is a slot in the SPIR-V, not a GL unit. */
			if (!strncmp (nm, "u_texture", 9) && nm[9] >= '0' && nm[9] <= '9' && !nm[10])
				s->unit = (Uint8)(nm[9] - '0');
			else
				s->unit = RG_UNIT_NONE;
		}
		else if (v->b == SPV_ScUniformConstant && ty->op == SPV_OpTypeImage && ty->f == 1)
		{
			/* A texture with no sampler (#340 P5f): what SDL_GPU binds
			 * as a read-only storage texture, in the samplers' set after
			 * the samplers -- a compute stage's set 0 (the Hi-Z pyramid,
			 * SSAO's integer tables) and, since P7c, a graphics stage's
			 * set 0 / 2 (the light grid, an integer texture SDL_GPU will
			 * not sample).  Its GL unit is named by R_ProgramSamplerUnit,
			 * as a sampler's is; `binding` is made the slot in
			 * RG_CheckStage. */
			rgsampler_t	*s;
			const char	*nm = v->name ? v->name : "";

			if (out->num_rotex == RG_MAX_STAGE_SAMPLERS || !v->has_binding ||
			    v->binding > 255 || (int)v->set != sampler_set)
			{
				Con_Printf ("SDL_GPU: %s: read-only storage texture %s outside the stage's "
					    "set %d\n", blob, nm, sampler_set);
				free (ids);
				return false;
			}
			s = &out->rotex[out->num_rotex++];
			memset (s, 0, sizeof(*s));
			q_strlcpy (s->name, nm, sizeof(s->name));
			s->binding = (Uint8) v->binding;
			s->type = RG_ImageType (ty->a, ty->b);
			s->sclass = (ty->d < bound && ids[ty->d].op == SPV_OpTypeInt)
				    ? (ids[ty->d].b ? RG_SC_SINT : RG_SC_UINT) : RG_SC_FLOAT;
			s->unit = RG_UNIT_NONE;
		}
		else if (rw_set >= 0 && v->b == SPV_ScUniformConstant && ty->op == SPV_OpTypeImage &&
			 ty->f == 2)
		{
			/* A storage image (#340 P5a-2): set 1, before the read-write
			 * buffers.  Its binding is the GL image unit as well (IMGBIND
			 * takes one number), which is how rg_compute.c finds what
			 * R_BindImageTexture put there. */
			rgimage_t	*im;
			const char	*nm = v->name ? v->name : "";

			if (out->num_images == RG_MAX_STAGE_IMAGES || !v->has_binding ||
			    v->binding >= RG_MAX_STAGE_IMAGES || (int)v->set != rw_set)
			{
				Con_Printf ("SDL_GPU: %s: storage image %s outside set %d's 0..%d\n",
					    blob, nm, rw_set, RG_MAX_STAGE_IMAGES - 1);
				free (ids);
				return false;
			}
			im = &out->images[out->num_images++];
			q_strlcpy (im->name, nm, sizeof(im->name));
			im->binding = (Uint8) v->binding;
			im->type = RG_ImageType (ty->a, ty->b);
		}
		else if (ty->op == SPV_OpTypeStruct &&
			 ((v->b == SPV_ScStorageBuffer && ty->block) || (v->b == SPV_ScUniform && ty->bufblock)))
		{
			/* A storage block: StorageBuffer + Block from SPIR-V 1.3, Uniform
			 * + BufferBlock before: the read-only set's (the samplers' set),
			 * and a compute stage's read-write set (rw_set).  `slot` holds
			 * the raw binding until RG_CheckStage knows how many textures
			 * come first. */
			rgssbo_t	*sb;
			int		format;

			if (v->has_binding && rw_set >= 0 && (int)v->set == rw_set)
			{
				/* read-write (#340 P5a-2): `slot` the raw set-1 binding,
				 * past the images, until RG_CheckStage */
				if (nrw == RG_MAX_STAGE_SSBOS || v->binding > 255)
				{
					Con_Printf ("SDL_GPU: %s: more than %d read-write storage blocks, or a "
						    "binding past 255\n", blob, RG_MAX_STAGE_SSBOS);
					free (ids);
					return false;
				}
				sb = &out->rwssbos[nrw++];
				q_strlcpy (sb->name, ty->name ? ty->name : "", sizeof(sb->name));
				sb->slot = (Uint8) v->binding;
				sb->point = RG_ComputeStoragePoint (sb->name);
				sb->kind = RG_SSBO_NEEDED;
				sb->format = -1;
				continue;
			}
			if (!v->has_binding || (int)v->set != sampler_set)
				continue;
			if (nssbo == RG_MAX_STAGE_SSBOS || v->binding > 255)
			{
				Con_Printf ("SDL_GPU: %s: more than %d storage blocks, or a binding past 255\n",
					    blob, RG_MAX_STAGE_SSBOS);
				free (ids);
				return false;
			}
			sb = &out->ssbos[nssbo++];
			q_strlcpy (sb->name, ty->name ? ty->name : "", sizeof(sb->name));
			sb->slot = (Uint8) v->binding;
			sb->point = (rw_set >= 0) ? RG_ComputeStoragePoint (sb->name) : RG_StoragePoint (sb->name);
			sb->kind = (Uint8) RG_StorageKind (sb->name, &format);
			sb->format = (Sint8) format;
		}
		else if (v->b == SPV_ScUniform && ty->op == SPV_OpTypeStruct && ty->block)
		{
			rgubo_t		*u;

			if (out->num_ubos == RG_MAX_STAGE_UBOS || !v->has_binding ||
			    v->binding >= RG_MAX_STAGE_UBOS || (int)v->set != ubo_set)
			{
				Con_Printf ("SDL_GPU: %s: uniform block %s outside set %d's 0..%d\n",
					    blob, ty->name ? ty->name : "?", ubo_set, RG_MAX_STAGE_UBOS - 1);
				free (ids);
				return false;
			}
			u = &out->ubos[out->num_ubos++];
			q_strlcpy (u->name, ty->name ? ty->name : "", sizeof(u->name));
			u->binding = (Uint8) v->binding;
			u->block = -2;	/* resolved on first draw */
		}
	}
	free (ids);
	out->num_ssbos = nssbo;
	out->num_rwssbos = nrw;
	/* SDL_GPU numbers each class densely from 0, and the recorder indexes
	 * its binding arrays with these: a hole or a repeat would hand SDL a
	 * NULL texture or write past the array. */
	{
		Uint32	seen = 0;
		int	i;

		for (i = 0; i < out->num_samplers; i++)
		{
			Uint8	b = out->samplers[i].binding;

			if (b >= out->num_samplers || (seen & (1u << b)))
			{
				Con_Printf ("SDL_GPU: %s: sampler bindings are not 0..%d, each once\n",
					    blob, out->num_samplers - 1);
				return false;
			}
			seen |= 1u << b;
		}
		seen = 0;
		for (i = 0; i < out->num_ubos; i++)
		{
			Uint8	b = out->ubos[i].binding;

			if (b >= out->num_ubos || (seen & (1u << b)))
			{
				Con_Printf ("SDL_GPU: %s: uniform block slots are not 0..%d, each once\n",
					    blob, out->num_ubos - 1);
				return false;
			}
			seen |= 1u << b;
		}
	}
	return true;
}

/* ------------------------------------------------------------------ */
/* Programs                                                            */
/* ------------------------------------------------------------------ */

/* *owned is what the caller SDL_frees: the file read from an override
 * directory, or NULL for a blob in the embedded table. */
static const void *RG_LoadBlob (const char *blob, size_t *size, void **owned)
{
	char			path[MAX_OSPATH];
	const rg_spirv_t	*e;

	*owned = NULL;
	if (!rg_spv_found)
		return NULL;
	if (rg_spv_fromdir)
	{
		q_snprintf (path, sizeof(path), "%s/%s.vk.spv", rg_spvdir, blob);
		*owned = SDL_LoadFile (path, size);
		if (!*owned)
			Con_Printf ("SDL_GPU: cannot read %s (%s)\n", path, SDL_GetError ());
		return *owned;
	}
	e = RG_EmbeddedBlob (blob);
	if (!e)
	{
		Con_Printf ("SDL_GPU: %s.vk.spv is not in the embedded table\n", blob);
		return NULL;
	}
	*size = e->size;
	return e->code;
}

/* What SDL is handed for `blob` in this run's format (#340 P7b): the SPIR-V
 * itself for Vulkan, else the row's DXIL or MSL, or <dir>/<blob>.dxil|.msl
 * under -gpushaders.  NULL, said, when there is none. */
static const void *RG_NativeBlob (const char *blob, const void *spirv, size_t spirv_size,
				  size_t *size, void **owned, const char **entry)
{
	char			path[MAX_OSPATH];
	const rg_spirv_t	*e;
	qboolean		dxil = (rg_fmt == SDL_GPU_SHADERFORMAT_DXIL);

	*owned = NULL;
	/* SPIRV-Cross renames an MSL entry point named main (a reserved name
	 * there) to main0; DXIL keeps it. */
	*entry = (rg_fmt == SDL_GPU_SHADERFORMAT_MSL) ? "main0" : "main";
	if (rg_fmt == SDL_GPU_SHADERFORMAT_SPIRV)
	{
		*size = spirv_size;
		return spirv;
	}
	if (rg_spv_fromdir)
	{
		char		spv[MAX_OSPATH];
		SDL_PathInfo	ni, si;

		q_snprintf (path, sizeof(path), "%s/%s.%s", rg_spvdir, blob, RG_FormatExt (rg_fmt));
		q_snprintf (spv, sizeof(spv), "%s/%s.vk.spv", rg_spvdir, blob);
		/* The stage is reflected from the .vk.spv and created from this:
		 * one older than the other is a stage edited and only half rebuilt,
		 * whose counts and bytecode disagree. */
		if (SDL_GetPathInfo (path, &ni) && SDL_GetPathInfo (spv, &si) && ni.modify_time < si.modify_time)
		{
			Con_Printf ("SDL_GPU: %s is older than %s.vk.spv; rebuild it (make shaders_cross)\n",
				    path, blob);
			return NULL;
		}
		*owned = SDL_LoadFile (path, size);
		if (!*owned)
			Con_Printf ("SDL_GPU: cannot read %s (%s)\n", path, SDL_GetError ());
		return *owned;
	}
	e = RG_EmbeddedBlob (blob);
	if (!e || !(dxil ? e->dxil : e->msl))
	{
		Con_Printf ("SDL_GPU: %s.%s is not in the embedded table\n", blob, RG_FormatExt (rg_fmt));
		return NULL;
	}
	*size = dxil ? e->dxil_size : e->msl_size;
	return dxil ? e->dxil : e->msl;
}

/* Reflect a stage and hold it to the counts this binary was built with. */
static qboolean RG_CheckStage (rprog_id_t id, int stage, const void *code, size_t size,
			       int sampler_set, int ubo_set, int rw_set, rgstage_t *out)
{
	const rprog_refl_t	*refl = R_Program_Reflection (id, stage);
	const char		*blob = R_Program_Blob (id, stage);

	if (!refl)
	{
		Con_Printf ("SDL_GPU: %s has no reflection row\n", blob);
		return false;
	}
	if (!RG_Reflect ((const Uint32 *) code, size / 4, sampler_set, ubo_set, rw_set, out, blob))
		return false;
	if (refl->ro_storage_buffers > RG_MAX_STAGE_SSBOS)
	{
		Con_Printf ("SDL_GPU: %s has %d read-only storage buffers, the backend binds %d\n",
			    blob, refl->ro_storage_buffers, RG_MAX_STAGE_SSBOS);
		return false;
	}
	if (out->num_ssbos != refl->ro_storage_buffers)
	{
		Con_Printf ("SDL_GPU: %s.vk.spv from %s has %d read-only storage blocks, this build "
			    "expects %d\n", blob, rg_spvsource, out->num_ssbos, refl->ro_storage_buffers);
		return false;
	}
	/* In the read-only set the storage buffers follow the sampled and the
	 * storage textures: the SDL_GPU slot is the binding past those, and
	 * the slots are 0..n-1, each once, like every other class. */
	{
		Uint32	seen = 0;
		int	i, first = refl->samplers + refl->ro_storage_textures;

		for (i = 0; i < out->num_ssbos; i++)
		{
			int	slot = (int) out->ssbos[i].slot - first;

			if (slot < 0 || slot >= out->num_ssbos || (seen & (1u << slot)))
			{
				Con_Printf ("SDL_GPU: %s: storage block %s at binding %d is not one of slots "
					    "0..%d after the %d textures\n", blob, out->ssbos[i].name,
					    out->ssbos[i].slot, out->num_ssbos - 1, first);
				return false;
			}
			seen |= 1u << slot;
			out->ssbos[i].slot = (Uint8) slot;
		}
	}
	/* The read-only storage textures sit between the samplers and the
	 * storage buffers (#340 P5f): slots 0..n-1 past the samplers, each
	 * once. */
	if (out->num_rotex != refl->ro_storage_textures)
	{
		Con_Printf ("SDL_GPU: %s.vk.spv from %s has %d read-only storage textures, this build "
			    "expects %d\n", blob, rg_spvsource, out->num_rotex, refl->ro_storage_textures);
		return false;
	}
	{
		Uint32	seen = 0;
		int	i;

		for (i = 0; i < out->num_rotex; i++)
		{
			int	slot = (int) out->rotex[i].binding - refl->samplers;

			if (slot < 0 || slot >= out->num_rotex || (seen & (1u << slot)))
			{
				Con_Printf ("SDL_GPU: %s: read-only storage texture %s at binding %d is not one "
					    "of slots 0..%d after the %d samplers\n", blob, out->rotex[i].name,
					    out->rotex[i].binding, out->num_rotex - 1, refl->samplers);
				return false;
			}
			seen |= 1u << slot;
			out->rotex[i].binding = (Uint8) slot;
		}
	}
	/* Set 1 (#340 P5a-2): the storage images at 0..n-1, image unit N at
	 * binding N, then the read-write buffers, their slots counted from 0
	 * past the images, each once. */
	if (out->num_images != refl->rw_storage_textures || out->num_rwssbos != refl->rw_storage_buffers)
	{
		Con_Printf ("SDL_GPU: %s.vk.spv from %s has %d storage images and %d read-write storage "
			    "blocks, this build expects %d and %d\n", blob, rg_spvsource, out->num_images,
			    out->num_rwssbos, refl->rw_storage_textures, refl->rw_storage_buffers);
		return false;
	}
	{
		Uint32	seen = 0;
		int	i;

		for (i = 0; i < out->num_images; i++)
		{
			Uint8	b = out->images[i].binding;

			if (b >= out->num_images || (seen & (1u << b)))
			{
				Con_Printf ("SDL_GPU: %s: storage image bindings are not 0..%d, each once\n",
					    blob, out->num_images - 1);
				return false;
			}
			seen |= 1u << b;
		}
		seen = 0;
		for (i = 0; i < out->num_rwssbos; i++)
		{
			int	slot = (int) out->rwssbos[i].slot - out->num_images;

			if (slot < 0 || slot >= out->num_rwssbos || (seen & (1u << slot)))
			{
				Con_Printf ("SDL_GPU: %s: read-write storage block %s at binding %d is not one of "
					    "slots 0..%d after the %d images\n", blob, out->rwssbos[i].name,
					    out->rwssbos[i].slot, out->num_rwssbos - 1, out->num_images);
				return false;
			}
			seen |= 1u << slot;
			out->rwssbos[i].slot = (Uint8) slot;
		}
	}
	if (out->num_samplers != refl->samplers || out->num_ubos != refl->uniform_buffers)
	{
		Con_Printf ("SDL_GPU: %s.vk.spv from %s has %d samplers and %d uniform blocks, this "
			    "build expects %d and %d -- %s\n",
			    blob, rg_spvsource, out->num_samplers, out->num_ubos,
			    refl->samplers, refl->uniform_buffers,
			    rg_spv_fromdir ? "the blobs are from another build"
					   : "gl_progid_refl.h is stale; regenerate it with "
					     "tools/gen_program_reflection.py");
		return false;
	}
	return true;
}

static SDL_GPUShader *RG_MakeShader (rprog_id_t id, int stage, SDL_GPUShaderStage kind,
				     rgstage_t *out)
{
	const rprog_refl_t	*refl = R_Program_Reflection (id, stage);
	const char		*blob = R_Program_Blob (id, stage);
	SDL_GPUShaderCreateInfo	ci;
	SDL_GPUShader		*sh;
	size_t			size, nsize;
	void			*owned, *nowned;
	const char		*entry;
	const void		*code = RG_LoadBlob (blob, &size, &owned), *native;

	if (!code)
		return NULL;
	if (!RG_CheckStage (id, stage, code, size,
			    kind == SDL_GPU_SHADERSTAGE_VERTEX ? 0 : 2,
			    kind == SDL_GPU_SHADERSTAGE_VERTEX ? 1 : 3, -1, out))
	{
		SDL_free (owned);
		return NULL;
	}
	native = RG_NativeBlob (blob, code, size, &nsize, &nowned, &entry);
	if (!native)
	{
		SDL_free (owned);
		return NULL;
	}
	SDL_zero (ci);
	ci.code = (const Uint8 *) native;
	ci.code_size = nsize;
	ci.entrypoint = entry;
	ci.format = rg_fmt;
	ci.stage = kind;
	ci.num_samplers = refl->samplers;
	ci.num_storage_textures = refl->ro_storage_textures;
	ci.num_storage_buffers = refl->ro_storage_buffers;
	ci.num_uniform_buffers = refl->uniform_buffers;
	sh = SDL_CreateGPUShader (rg_dev, &ci);
	if (!sh)
		Con_Printf ("SDL_GPU: shader %s failed (%s)\n", blob, SDL_GetError ());
	SDL_free (nowned);
	SDL_free (owned);
	return sh;
}

static SDL_GPUComputePipeline *RG_MakeCompute (rprog_id_t id, rgstage_t *out)
{
	const rprog_refl_t		*refl = R_Program_Reflection (id, RPROG_STAGE_COMPUTE);
	const char			*blob = R_Program_Blob (id, RPROG_STAGE_COMPUTE);
	SDL_GPUComputePipelineCreateInfo ci;
	SDL_GPUComputePipeline		*cp;
	size_t				size, nsize;
	void				*owned, *nowned;
	const char			*entry;
	const void			*code = RG_LoadBlob (blob, &size, &owned), *native;

	if (!code)
		return NULL;
	/* Compute: set 0 samplers and read-only storage, set 1 read-write
	 * storage, set 2 uniform buffers. */
	if (!RG_CheckStage (id, RPROG_STAGE_COMPUTE, code, size, 0, 2, 1, out))
	{
		SDL_free (owned);
		return NULL;
	}
	native = RG_NativeBlob (blob, code, size, &nsize, &nowned, &entry);
	if (!native)
	{
		SDL_free (owned);
		return NULL;
	}
	SDL_zero (ci);
	ci.code = (const Uint8 *) native;
	ci.code_size = nsize;
	ci.entrypoint = entry;
	ci.format = rg_fmt;
	ci.num_samplers = refl->samplers;
	ci.num_readonly_storage_textures = refl->ro_storage_textures;
	ci.num_readonly_storage_buffers = refl->ro_storage_buffers;
	ci.num_readwrite_storage_textures = refl->rw_storage_textures;
	ci.num_readwrite_storage_buffers = refl->rw_storage_buffers;
	ci.num_uniform_buffers = refl->uniform_buffers;
	ci.threadcount_x = refl->threads[0];
	ci.threadcount_y = refl->threads[1];
	ci.threadcount_z = refl->threads[2];
	cp = SDL_CreateGPUComputePipeline (rg_dev, &ci);
	if (!cp)
		Con_Printf ("SDL_GPU: compute pipeline %s failed (%s)\n", blob, SDL_GetError ());
	SDL_free (nowned);
	SDL_free (owned);
	return cp;
}

GLuint RG_ProgramCreate (rprog_id_t id)
{
	RG_BIND_CHANGED ();	/* a stage at an address a freed one had (vid_restart) */
	rgprog_t	p;
	const char	*name = R_Program_Name (id);

	memset (&p, 0, sizeof(p));
	p.id = id;
	if (!R_Program_Blob (id, 1))
	{
		p.compute = true;
		p.cs = RG_MakeCompute (id, &p.stage[RPROG_STAGE_COMPUTE]);
		if (!p.cs)
			return 0;
	}
	else
	{
		p.vs = RG_MakeShader (id, RPROG_STAGE_VERTEX, SDL_GPU_SHADERSTAGE_VERTEX,
				      &p.stage[RPROG_STAGE_VERTEX]);
		p.fs = p.vs ? RG_MakeShader (id, RPROG_STAGE_FRAGMENT, SDL_GPU_SHADERSTAGE_FRAGMENT,
					     &p.stage[RPROG_STAGE_FRAGMENT]) : NULL;
		if (!p.vs || !p.fs)
		{
			if (p.vs)
				SDL_ReleaseGPUShader (rg_dev, p.vs);
			Con_Printf ("[SHADER] %s: no SDL_GPU program\n", name ? name : "?");
			return 0;
		}
	}
	if (rg_numprogs == rg_maxprogs)
	{
		rg_maxprogs = rg_maxprogs ? rg_maxprogs * 2 : 64;
		rg_progs = (rgprog_t **) realloc (rg_progs, rg_maxprogs * sizeof(rgprog_t *));
		if (!rg_progs)
			Sys_Error ("SDL_GPU: out of memory for programs");
	}
	p.name = (GLuint)(rg_numprogs + 1);
	rg_progs[rg_numprogs] = (rgprog_t *) malloc (sizeof(rgprog_t));
	if (!rg_progs[rg_numprogs])
		Sys_Error ("SDL_GPU: out of memory for programs");
	*rg_progs[rg_numprogs++] = p;
	if (developer.integer)
		Con_SafePrintf ("[SHADER] program '%s' built on SDL_GPU (id=%u)\n", name, p.name);
	/* the pipelines earlier runs met for it, made now rather than on the
	 * frame that first wants each (#340 decision 7) */
	RG_Pipeline_Prewarm (rg_progs[rg_numprogs - 1]);
	return p.name;
}

const rgprog_t *RG_Program (GLuint name)
{
	const rgprog_t	*p;

	if (name == 0 || (int)name > rg_numprogs)
		return NULL;
	p = rg_progs[name - 1];
	if (!p->compute && !p->vs && !p->fs)
		return NULL;
	return p;
}

int RG_ProgramCount (void)
{
	return rg_numprogs;
}

void RG_ProgramDelete (GLuint program)
{
	rgprog_t	*p;

	if (program == 0 || (int)program > rg_numprogs)
		return;
	p = rg_progs[program - 1];
	if (!p->compute)
	{
		if (!p->vs && !p->fs)
			return;
		/* Flush recorded draws first so any pending segment referencing
		 * this program's pipelines replays into the command buffer before
		 * the pipelines and shaders are released (#77). */
		RG_Frame_Flush ();
		RG_Pipeline_ForgetProgram (program);
		if (p->vs && rg_dev)
			SDL_ReleaseGPUShader (rg_dev, p->vs);
		if (p->fs && rg_dev)
			SDL_ReleaseGPUShader (rg_dev, p->fs);
		p->vs = NULL;
		p->fs = NULL;
		return;
	}
	/* The name is not handed out again (RG_ProgramCreate numbers in order),
	 * so a dispatch through it after this finds no pipeline and is counted.
	 * SDL releases the pipeline once the work recorded with it retires. */
	if (p->cs && rg_dev)
		SDL_ReleaseGPUComputePipeline (rg_dev, p->cs);
	p->cs = NULL;
}

GLint RG_ProgramBlock (GLuint program, const char *block)
{
	const rgprog_t	*p = RG_Program (program);
	int		s, i;

	if (!p)
		return -1;
	for (s = 0; s < RPROG_MAX_STAGES; s++)
	{
		for (i = 0; i < p->stage[s].num_ubos; i++)
		{
			if (!strcmp (p->stage[s].ubos[i].name, block))
				return p->stage[s].ubos[i].binding;
		}
	}
	return -1;
}

GLint RG_ProgramSampler (GLuint program, const char *name)
{
	const rgprog_t	*p = RG_Program (program);
	int		s, i;

	if (!p)
		return -1;
	for (s = 0; s < RPROG_MAX_STAGES; s++)
	{
		for (i = 0; i < p->stage[s].num_samplers; i++)
		{
			if (!strcmp (p->stage[s].samplers[i].name, name))
				return p->stage[s].samplers[i].binding;
		}
		/* a read-only storage texture is named the way a sampler is
		 * (#340 P5f): its slot past the samplers' */
		for (i = 0; i < p->stage[s].num_rotex; i++)
		{
			if (!strcmp (p->stage[s].rotex[i].name, name))
				return p->stage[s].num_samplers + p->stage[s].rotex[i].binding;
		}
	}
	return -1;
}

void RG_ProgramSamplerUnit (GLuint program, const char *name, GLint unit)
{
	rgprog_t	*p;
	int		s, i;

	if (program == 0 || (int)program > rg_numprogs)
		return;
	if (unit < 0 || unit >= RT_MAX_TEXTURE_UNITS)
	{
		RG_NoteUnhandled ("sampler pointed past the last texture unit (left unmapped)");
		return;
	}
	p = rg_progs[program - 1];
	for (s = 0; s < RPROG_MAX_STAGES; s++)
	{
		for (i = 0; i < p->stage[s].num_samplers; i++)
		{
			if (!strcmp (p->stage[s].samplers[i].name, name) &&
			    p->stage[s].samplers[i].unit != (Uint8) unit)
			{
				p->stage[s].samplers[i].unit = (Uint8) unit;
				RG_BIND_CHANGED ();
			}
		}
		for (i = 0; i < p->stage[s].num_rotex; i++)
		{
			if (!strcmp (p->stage[s].rotex[i].name, name) &&
			    p->stage[s].rotex[i].unit != (Uint8) unit)
			{
				p->stage[s].rotex[i].unit = (Uint8) unit;
				RG_BIND_CHANGED ();
			}
		}
	}
}

void RG_Shader_Init (void)
{
	size_t	n;

	RG_FindShaders ();
	if (rg_spv_found && !RG_PickFormat ())
		rg_spv_found = false;
	if (rg_spv_found && rg_fmt != SDL_GPU_SHADERFORMAT_SPIRV)
	{
		n = strlen (rg_spvsource);
		q_snprintf (rg_spvsource + n, sizeof(rg_spvsource) - n, ", %s for %s",
			    rg_fmt == SDL_GPU_SHADERFORMAT_DXIL ? "DXIL" : "MSL", RG_DriverName ());
	}
}

void RG_Shader_Shutdown (void)
{
	int	i;

	for (i = 0; i < rg_numprogs; i++)
	{
		if (rg_progs[i]->vs)
			SDL_ReleaseGPUShader (rg_dev, rg_progs[i]->vs);
		if (rg_progs[i]->fs)
			SDL_ReleaseGPUShader (rg_dev, rg_progs[i]->fs);
		if (rg_progs[i]->cs)
			SDL_ReleaseGPUComputePipeline (rg_dev, rg_progs[i]->cs);
		free (rg_progs[i]);
	}
	free (rg_progs);
	rg_progs = NULL;
	rg_numprogs = rg_maxprogs = 0;
}

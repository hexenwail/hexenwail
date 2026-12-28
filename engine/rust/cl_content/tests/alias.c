/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Test both alias loaders at their renderer boundary. Inputs are synthetic
 * little-endian files, not extracted game data. */
#include <assert.h>
#include <setjmp.h>
#include "quakedef.h"
#include "digest.h"
#ifndef GLQUAKE
#include "r_local.h"
#define MAXALIASFRAMES 256
#define MAXALIASTRIS 2048
#endif
#include "cl_alias.h"

static jmp_buf failed;
static char loadname[MAX_QPATH] = "sample";
static _Alignas(16) byte hunk[65536], cached[65536];
static int mark, cached_size;
static qmodel_t model;

void Sys_Error (const char *fmt, ...) { longjmp(failed, 1); }
int Hunk_LowMark (void) { return mark; }
void *Hunk_AllocName (int size, const char *name)
{
	int pos = mark;
	assert(size > 0 && size <= sizeof(hunk) - mark);
	mark += (size + 15) & ~15;
	return memset(hunk + pos, 0, mark - pos);
}
void Hunk_FreeToLowMark (int pos)
{
	memset(hunk + pos, 0xa5, mark - pos);
	mark = pos;
}
void *Cache_Alloc (cache_user_t *cache, int size, const char *name)
{
	assert(size == mark);
	cached_size = size;
	return cache->data = cached;
}
static void Mod_SetAliasModelExtraFlags (qmodel_t *m) { m->ex_flags = XF_TORCH_GLOW; }
void Mod_SaveAliasModelDefaults (qmodel_t *m) { m->orig_flags = m->flags; }

#ifdef GLQUAKE
#include "mdl_warp_math.h"
aliashdr_t *pheader;
stvert_t stverts[MAXALIASVERTS];
mtriangle_t triangles[MAXALIASTRIS];
trivertx_t *poseverts[MAXALIASFRAMES];
unsigned int d_8to24table[256], gl_quakepalette[256];
static int defer_upload, uploaded, filled;
static byte player[4];
static struct { char name[MAX_QPATH]; byte texels[4]; int mode; } uploads[8];
#define q_strlcpy(d,s,n) snprintf(d,n,"%s",s)
byte GL_WaterAlphaByte (void) { return 0; }
static int Mod_StreamAliasSkins (void) { return defer_upload; }
static int Mod_UsesQuakePalette (qmodel_t *m) { return m->synctype == ST_RAND; }
static byte *Mod_PlayerSkin (const char *name, int size) { assert(size == 4); return player; }
static void Mod_FloodFillSkin (byte *p, int w, int h, const unsigned int *pal)
{
	assert(w * h == 4 && pal == gl_quakepalette);
	++p[0];
	++filled;
}
static void Mod_UploadAliasSkin (qmodel_t *m, aliashdr_t *hdr, int i, int j,
				 const char *name, byte *pixels, int mode)
{
	assert(uploaded < 8);
	strcpy(uploads[uploaded].name, name);
	memcpy(uploads[uploaded].texels, pixels, 4);
	uploads[uploaded].mode = mode;
	hdr->gl_texturenum[i][j] = ++uploaded;
	hdr->gl_fb_texturenum[i][j] = uploaded + 10;
	hdr->gl_norm_texturenum[i][j] = uploaded + 20;
	hdr->gl_gloss_texturenum[i][j] = uploaded + 30;
	hdr->gl_orm[i][j] = uploaded & 1;
	hdr->gl_reflect_texturenum[i][j] = uploaded + 40;
}
void GL_ReleaseAliasGPUMesh (int slot, int gen) { assert(slot == 0 && gen == 0); }
void GL_MakeAliasModelDisplayLists (qmodel_t *m, aliashdr_t *h)
{
	h->gpu_mesh = 7;
	h->gpu_mesh_gen = 9;
}
static void Mod_FixupMissingModelFlags (qmodel_t *m) { m->flags |= EF_HOLEY; }
void Mod_SetExtraFlags (qmodel_t *m) { m->ex_flags |= XF_TORCH_GLOW; }
static void Mod_ComputeFlipbookRatio (qmodel_t *m, aliashdr_t *h)
{
	assert(mark && h == pheader);
	m->flipbook_max_ratio = h->numposes;
}
#include "measure.inc"
#ifdef ORIGINAL
#include "alias_original_gl.inc"
#else
static qmodel_t *loadmodel;
static int move_header;
long fs_filesize;
static int batch;
void FS_LookupBatchBegin (void) { assert(!batch); batch = 1; }
void FS_LookupBatchEnd (void) { assert(batch); batch = 0; }
void *Cache_Check (cache_user_t *cache) { return cache->data; }
byte *FS_LoadMallocFile (const char *path, unsigned int *id) { abort(); }
void Mod_EnsureMeshSkin (aliashdr_t *h, const char *name) { abort(); }
#undef Con_Printf
#undef Con_DPrintf
#define Con_Printf(...) abort()
#define Con_DPrintf(...) abort()
void *Mod_Extradata (qmodel_t *m)
{
	/* Simulate the cache moving during upload, before slots are published. */
	if (move_header && uploaded)
	{
		memcpy(hunk, cached, cached_size);
		memset(cached, 0xa5, cached_size);
		m->cache.data = hunk;
		move_header = 0;
	}
	return m->cache.data;
}
#include "alias_gl.inc"
static qboolean spr_reload_only;
void Cache_Free (cache_user_t *cache) { abort(); }
void Mod_LoadMeshSkin (aliashdr_t *h, const char *name, const char *shader) { abort(); }
static qmodel_t *Mod_LoadModelBatched (qmodel_t *m, qboolean crash) { abort(); }
#include "cl_reload.h"
static void restart (void)
{
	qmodel_t *mod_known = &model;
	int j, mod_numknown = 1;
#include "alias_restart.inc"
}
#endif
#else
int r_pixbytes;
unsigned short d_8to16table[256];
#ifdef ORIGINAL
#include "alias_original_soft.inc"
#else
#include "alias_soft.inc"
#endif
#endif

/* The two formats place all data after the header identically; RAPO adds
 * a fourth ST vertex and indexes it separately from the pose vertices. */
static _Alignas(16) byte image[16384], input[16384];
static int length, tri, skin_intervals, frame_intervals, group_count;
static void put (const void *data, size_t len)
{
	assert(length + len <= sizeof(image));
	memcpy(image + length, data, len);
	length += len;
}
static void word (int value) { value = LittleLong(value); put(&value, 4); }
static void real (float value) { value = LittleFloat(value); put(&value, 4); }
static void pose (int n)
{
	word(0xff030201 + n);
	word(0xff090807 + n);
	put(n ? "group member 123" : "abcdefghijklmno!", 16);
	word(0x04112233 + n * 11);
	word(0x050307c0 + n * 5);
	word(0x06bd0341 + n * 3);
}
static void build (int version)
{
	int i, raven = version == 50;
	length = 0;
	word(raven ? RAPOLYHEADER : IDPOLYHEADER); word(version);
	real(0.25f); real(-1.25f); real(2.5f);
	real(-21); real(7); real(14); real(50);
	real(1); real(2); real(3);
	word(2); word(4); word(1); word(3); word(1); word(2);
	word(ST_RAND); word(EF_ROTATE); real(3.75f);
	if (raven) word(4);
	word(0); word(0x04030201);
	word(1); word(2); skin_intervals = length;
	real(0.125f); real(0.75f); word(0x04030211); word(0x04030221);
	for (i = 0; i < 3 + raven; ++i) { word(i ? ALIAS_ONSEAM : 0); word(i); word(3 - i); }
	word(DT_FACES_FRONT); tri = length;
	if (raven) { word(0x00010000); word(0x00030002); word(0x00010000); }
	else { word(0); word(1); word(2); }
	word(0); pose(0);
	word(1); group_count = length; word(2);
	word(0x00050403); word(0x00c0f7fe); frame_intervals = length;
	real(0.125f); real(0.25f); pose(1); pose(2);
}

static int load (int size)
{
	mark = cached_size = 0;
	memset(&model, 0, sizeof(model));
	strcpy(model.name, "models/sample.mdl");
#ifdef GLQUAKE
	filled = uploaded = 0;
	memset(uploads, 0, sizeof(uploads));
#endif
	if (setjmp(failed)) return 0;
#ifdef ORIGINAL
	memcpy(input, image, length);
	if (!memcmp(input, "RAPO", 4)) Mod_LoadAliasModelNew(&model, input);
	else Mod_LoadAliasModel(&model, input);
#else
	/* Misalign all records to exercise byte reads after odd-sized skins. */
	memcpy(input + 1, image, length);
	Mod_LoadAliasModel(&model, input + 1, size);
#endif
	assert(model.type == mod_alias && model.cache.data == cached && !mark);
	return 1;
}

#define emit(x) hsum = digest(hsum, &(x), sizeof(x))
static void trace (int version, int mode)
{
	uint64_t hsum = FNV_OFFSET;
	assert(load(length));
	emit(model.flags); emit(model.orig_flags); emit(model.numframes); emit(model.synctype);
	emit(model.mins); emit(model.maxs);
#ifdef GLQUAKE
	aliashdr_t *h = model.cache.data;
	if (defer_upload)
	{
		assert(!uploaded && model.pending_skins);
#ifdef ORIGINAL
		Mod_LoadAllSkins(&model, h, (daliasskintype_t *)model.pending_skins, false);
#else
		assert(Mod_AliasForDraw(&model, 1) == h);
		assert(!model.pending_skins);
#endif
		free(model.pending_skins);
	}
	assert(filled == 3 && uploaded == 3 && model.alias_warp.size > 0);
	emit(player); emit(uploads); emit(model.alias_warp);
	emit(model.gpu_mesh_slot); emit(model.gpu_mesh_slot_gen);
	hsum = digest(hsum, stverts, sizeof(*stverts) * h->version);
	hsum = digest(hsum, triangles, sizeof(*triangles) * h->numtris);
	for (int i = 0; i < h->numposes; ++i)
		hsum = digest(hsum, poseverts[i], sizeof(trivertx_t) * h->numverts);
#endif
	emit(cached_size);
	hsum = digest(hsum, cached, cached_size);
	printf("%d %d %d %016" PRIx64 "\n", version, mode, cached_size, hsum);
}
static void change (int offset, int value, int accepted)
{
	int old;
	memcpy(&old, image + offset, 4);
	value = LittleLong(value);
	memcpy(image + offset, &value, 4);
	assert(load(length) == accepted);
	memcpy(image + offset, &old, 4);
}
int main (void)
{
	const int versions[] = { 6, 8, 50 };
#ifdef GLQUAKE
	const int gl = 1;
#else
	const int gl = 0;
	for (int i = 0; i < 256; ++i) d_8to16table[i] = 0xbe00 + i;
#endif
	for (int i = 0; i < 3; ++i)
	{
		int raven = versions[i] == 50;
		build(versions[i]);
#if defined(GLQUAKE) && !defined(ORIGINAL)
		defer_upload = 1;
		assert(load(length));
		model.flags &= ~EF_HOLEY;
		move_header = 1;
		aliashdr_t *h = Mod_AliasForDraw(&model, 1);
		assert((void *)h == hunk && uploaded == 2 && filled == 3);
		assert(model.pending_skins && !h->gl_texturenum[0][0]);
		assert(!strcmp(uploads[0].name, "models/sample.mdl_1_0"));
		for (int j = 0; j < 4; ++j)
		{
			int texture = 1 + (j & 1);
			assert(h->gl_texturenum[1][j] == texture);
			assert(h->gl_fb_texturenum[1][j] == texture + 10);
			assert(h->gl_norm_texturenum[1][j] == texture + 20);
			assert(h->gl_gloss_texturenum[1][j] == texture + 30);
			assert(h->gl_orm[1][j] == (texture & 1));
			assert(h->gl_reflect_texturenum[1][j] == texture + 40);
		}
		assert(Mod_AliasForDraw(&model, 1) == h && uploaded == 2);
		assert(Mod_AliasForDraw(&model, -1) == h && uploaded == 3);
		assert(!model.pending_skins && h->gl_texturenum[0][3] == 3);
		assert(h->gl_texturenum[1][3] == 2 && filled == 3);

		assert(load(length));
		model.flags &= ~EF_HOLEY;
		h = Mod_AliasForDraw(&model, 99);
		assert(uploaded == 1 && h->gl_texturenum[0][0] == 1);
		/* A streaming restart keeps the prepared indices but invalidates
		 * all old texture names, even on a second draw of the same row. */
		restart();
		assert(Mod_AliasForDraw(&model, 0) == h && uploaded == 2);
		assert(h->gl_texturenum[0][0] == 2 && h->gl_reflect_texturenum[0][3] == 42);
		model.flags |= EF_HOLEY;
		Mod_ReuploadAliasSkins(&model);
		assert(Mod_AliasForDraw(&model, 0) == h && uploaded == 5);
		assert(!model.pending_skins && h->gl_texturenum[0][0] == 3);
		assert(h->gl_texturenum[1][3] == 5 && (uploads[2].mode & TEX_HOLEY));
		assert(!batch && filled == 3);

		/* The last legal skin must be addressable without shifting a
		 * 32-bit mask by 32, or releasing the lower rows early. */
		unsigned int many[2 * MAX_SKINS];
		for (int s = 0; s < MAX_SKINS; ++s)
		{
			many[2*s] = 0;
			many[2*s+1] = LittleLong(s);
		}
		alias_reader_t records = { .data = (byte *)many, .left = sizeof(many) };
		h->numskins = MAX_SKINS;
		model.flags &= ~EF_HOLEY;
		Mod_LoadAllSkins(&model, h, &records, true, -1);
		assert(!records.left);
		for (int s = MAX_SKINS - 1; s >= 0; --s)
		{
			uploaded = 0;
			assert(Mod_AliasForDraw(&model, s) == h);
			assert(uploaded == 1 && uploads[0].texels[0] == s + 1);
			assert(!!model.pending_skins == (s != 0));
		}
#endif
#ifdef GLQUAKE
		defer_upload = 1; trace(versions[i], defer_upload);
		defer_upload = 0; trace(versions[i], defer_upload);
#else
		r_pixbytes = 2; trace(versions[i], r_pixbytes);
		r_pixbytes = 1; trace(versions[i], r_pixbytes);
#endif
		change(4, raven ? 8 : 50, 0);
		change(offsetof(mdl_t, numframes), 1 << 27, 0);
		change(offsetof(mdl_t, numverts), MAXALIASVERTS + 1, 0);
		change(offsetof(mdl_t, numtris), MAXALIASTRIS + 1, 0);
		change(tri, raven ? 3 : 65536, 0);
		if (raven) {
			change(tri + 4, 0x00040002, 0);
			change(offsetof(newmdl_t, num_st_verts), MAXALIASVERTS + 1, 0);
		}
		change(group_count, -1, 0);
		change(group_count, MAXALIASFRAMES + 1, 0);
		change(skin_intervals + 4, 0, gl);
		change(frame_intervals, 0, gl);
		change(frame_intervals + 4, 0, gl);
#ifndef ORIGINAL
		/* The old casts had no end pointer. Check every file prefix only
		 * against the bounded reader, never feed these to the oracle. */
		for (int n = 0; n < length; ++n) assert(!load(n));
		change(skin_intervals - 4, INT_MAX, 0);
		change(offsetof(mdl_t, skinwidth), INT_MAX, 0);
		change(offsetof(mdl_t, numskins), INT_MAX, 0);
#endif
		/* One single pose plus one group: GL has a global pose budget,
		 * software caps each group's allocation independently. */
		for (int n = MAXALIASFRAMES - 1; n <= MAXALIASFRAMES; ++n)
		{
			length = group_count;
			word(n); word(0); word(0);
			for (int j = 0; j < n; ++j) real(j + 1);
			for (int j = 0; j < n; ++j) pose(j);
			assert(load(length) == (!gl || n < MAXALIASFRAMES));
		}
	}
	return 0;
}

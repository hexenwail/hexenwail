/* SPDX-License-Identifier: GPL-2.0-or-later
 * A complete brush with a backwards edge, two nodes sharing a solid leaf,
 * an inline model, a BSPX directory, and an optional episode vispatch. */
#include "quakedef.h"
#include "bsp_submodels.h"
#include "bsp_vis.h"
#include "bsp_liquid.h"
#include "bspx.h"
#include <assert.h>
#include <setjmp.h>

static qmodel_t world, part, *loadmodel;
static char loadname[MAX_QPATH] = "start";
static byte *mod_base;
static bspx_t mod_bspx;
static long mod_lightsamples;
static cvar_t external_vis, external_ents;
static texture_t water, checker, *textures[] = {&water};
texture_t *r_notexture_mip = &checker;
server_t sv;
int entity_file_size;
long fs_filesize;
char fs_gamedir_nopath[MAX_QPATH] = "data1";
static byte patch[256];
static int patch_size, sidecar_priority;
static _Alignas(16) byte heap[65536];
static int used;
static jmp_buf recovery;
static char last_error[160];
static byte image[4096];
static int size;
static dheader_t hdr;

void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(last_error, sizeof(last_error), fmt, ap);
	va_end(ap);
	longjmp(recovery, 1);
}
void CON_Printf (unsigned flags, const char *fmt, ...)
{
	/* Exercise all formatting, including diagnostics on rejected patches. */
	char msg[512];
	va_list ap;
	(void)flags;
	va_start(ap, fmt);
	assert(vsnprintf(msg, sizeof(msg), fmt, ap) >= 0);
	va_end(ap);
}
void *Hunk_AllocName (int len, const char *tag)
{
	int off = used;
	assert(len >= 0 && len <= (int)sizeof(heap) - off && *tag);
	used += (len + 15) & ~15;
	return memset(heap + off, 0, len);
}
int Hunk_LowMark (void) { return used; }
void Hunk_FreeToLowMark (int mark)
{
	assert(mark <= used);
	memset(heap + mark, 0xdc, used - mark);
	used = mark;
}
qmodel_t *Mod_FindName (const char *name)
{
	assert(!strcmp(name, "*1"));
	return &part;
}
byte *FS_LoadHunkFile (const char *path, unsigned *id)
{
	assert(!strcmp(path, "maps/start.ent"));
	*id = sidecar_priority;
	fs_filesize = 5;
	return memcpy(Hunk_AllocName(6, "ent"), "patch", 6);
}
long FS_OpenFileHandle (const char *path, fshandle_t *fh, unsigned *id)
{
	if (!strcmp(path, "maps/start.vis")) return -1;
	assert(!strcmp(path, "data1.vis"));
	*id = sidecar_priority;
	*fh = (fshandle_t){.data = patch, .length = patch_size};
	return patch_size;
}
size_t FS_fread (void *out, size_t unit, size_t n, fshandle_t *fh)
{
	assert(unit == 1);
	if (n > (size_t)(fh->length - fh->pos)) return 0;
	memcpy(out, fh->data + fh->pos, n);
	fh->pos += n;
	return n;
}
long FS_ftell (fshandle_t *fh) { return fh->pos; }
int FS_fseek (fshandle_t *fh, long offset, int whence)
{
	assert(whence == SEEK_CUR && offset >= 0 && fh->pos + offset <= fh->length);
	fh->pos += offset;
	return 0;
}
int FS_fclose (fshandle_t *fh) { fh->data = NULL; return 0; }

static void Mod_LoadTextures (lump_t *l)
{
	assert(l->filelen == 0);
	loadmodel->textures = textures;
	loadmodel->numtextures = 1;
}
static void Mod_LoadLighting (lump_t *l)
{
	mod_lightsamples = l->filelen;
	loadmodel->lightdata = memcpy(Hunk_AllocName(l->filelen, "light"), mod_base + l->fileofs, l->filelen);
}
#ifdef GLQUAKE
static int divided;
static void Mod_LoadDeluxemap (void)
{
	long len;
	const byte *dir = BSPX_FindLump(&mod_bspx, "LIGHTINGDIR", &len);
	assert(dir && len == 3 * mod_lightsamples && loadmodel->lightdata);
	loadmodel->deluxdata = memcpy(Hunk_AllocName(len, "deluxe"), dir, len);
}
void GL_SubdivideSurface (qmodel_t *m, msurface_t *s)
{
	assert(m == &world && s == world.surfaces && s->numedges == 3);
	divided++;
}
void GL_FinishTurbSurfaces (qmodel_t *m)
{
	assert(m == &world && m->leafs && divided == 1);
}
#endif
#include "brush_renderer.inc"
#include "cl_brush.h"

static void lump (int id, const void *src, int n)
{
	hdr.lumps[id] = (lump_t){size, n};
	memcpy(image + size, src, n);
	size += n;
}
static void word (byte *p, int value) { memcpy(p, &value, 4); }
static byte *data (int id) { return image + hdr.lumps[id].fileofs; }

static void fixture (int wide, int quake)
{
	dvertex_t vertices[] = {{{-4, 0, 0}}, {{20, 0, 0}}, {{-4, 16, 0}}};
	dedge2_t edges[] = {{{0, 0}}, {{0, 1}}, {{2, 1}}, {{2, 0}}};
	dedge_t small[] = {{{0, 0}}, {{0, 1}}, {{2, 1}}, {{2, 0}}};
	int surfedges[] = {1, -2, 3};
	dplane_t plane = {{-1, 0, -0.25f}, 5, 3};
	texinfo_t tex = {.vecs = {{1, 0, 0, 0}, {0, 1, 0, 0}}};
	dface_t face = {.side = 1, .numedges = 3, .styles = {1,255,255,255}, .lightofs = 1};
	dface2_t face2 = {.side = 1, .numedges = 3, .styles = {1,255,255,255}, .lightofs = 1};
	int mark = 0;
	byte samples[64] = {1, 2, 3, 4};
	dleaf_t leaves[] = {{.contents = CONTENTS_SOLID, .visofs = -1},
		{.contents = CONTENTS_WATER, .mins = {-2, 0, 0}, .nummarksurfaces = 1, .ambient_level = {9}}};
	dleaf2_t leaves2[] = {{.contents = CONTENTS_SOLID, .visofs = -1},
		{.contents = CONTENTS_WATER, .mins = {-2.5f, 0, 0}, .nummarksurfaces = 1, .ambient_level = {9}}};
	dnode_t nodes[] = {{.children = {1, -1}, .numfaces = 1}, {.children = {-1, -2}, .maxs = {21, 0, 0}}};
	dnode2_t nodes2[] = {{.children = {1, -1}, .numfaces = 1}, {.children = {-1, -2}, .maxs = {21.5f, 0, 0}}};
	dclipnode_t clip = {.children = {-1, -2}};
	dclipnode2_t clip2 = {.children = {-1, -2}};
	dmodel_t model = {.mins = {-2, -3, -1}, .maxs = {1, 1, 0}, .origin = {11, 12, 13},
		.headnode = {0, 0, -1, -2, -1, -2}, .visleafs = 1, .numfaces = 1};
	byte records[160];
	int stride = quake ? 64 : 80;

	memset(image, 0, sizeof(image));
	hdr = (dheader_t){.version = wide ? BSP2VERSION : BSPVERSION};
	hdr.lumps[LUMP_TEXTURES].fileofs = INT_MAX; /* ignored for an empty lump */
	size = sizeof(hdr) + 1; /* unaligned records */
	lump(LUMP_ENTITIES, "{}", 2);
	lump(LUMP_VERTEXES, vertices, sizeof(vertices));
	lump(LUMP_PLANES, &plane, sizeof(plane));
	lump(LUMP_TEXINFO, &tex, sizeof(tex));
	lump(LUMP_SURFEDGES, surfedges, sizeof(surfedges));
	lump(LUMP_MARKSURFACES, &mark, wide ? 4 : 2);
	lump(LUMP_VISIBILITY, "\x01", 1);
	lump(LUMP_LIGHTING, samples, sizeof(samples));
	if (wide)
	{
		lump(LUMP_EDGES, edges, sizeof(edges));
		lump(LUMP_FACES, &face2, sizeof(face2));
		lump(LUMP_LEAFS, leaves2, sizeof(leaves2));
		lump(LUMP_NODES, nodes2, sizeof(nodes2));
		lump(LUMP_CLIPNODES, &clip2, sizeof(clip2));
	}
	else
	{
		lump(LUMP_EDGES, small, sizeof(small));
		lump(LUMP_FACES, &face, sizeof(face));
		lump(LUMP_LEAFS, leaves, sizeof(leaves));
		lump(LUMP_NODES, nodes, sizeof(nodes));
		lump(LUMP_CLIPNODES, &clip, sizeof(clip));
	}
	for (int i = 0; i < 2; i++)
	{
		model.headnode[0] = i;
		memcpy(records + i * stride, &model, stride - 12);
		memcpy(records + (i + 1) * stride - 12, &model.visleafs, 12);
	}
	lump(LUMP_MODELS, records, 2 * stride);
	size = (size + 3) & ~3;
	memcpy(image + size, "BSPX", 4);
	word(image + size + 4, 2);
	memcpy(image + size + 8, "LMSHIFT", 7);
	word(image + size + 32, size + 72);
	word(image + size + 36, 1);
	memcpy(image + size + 40, "LIGHTINGDIR", 11);
	word(image + size + 64, size + 73);
	word(image + size + 68, 3 * sizeof(samples));
	image[size + 72] = 3;
	image[size + 73] = 12;
	size += 73 + 3 * sizeof(samples);

	memset(patch, 0, sizeof(patch));
	memcpy(patch, "other.bsp", 9);
	word(patch + 32, 4);
	memcpy(patch + 40, "START.BSP", 9);
	word(patch + 72, 9 + sizeof(leaves));
	word(patch + 76, 1);
	patch[80] = 7;
	word(patch + 81, sizeof(leaves));
	leaves[1].contents = CONTENTS_SLIME;
	memcpy(patch + 85, leaves, sizeof(leaves));
	patch_size = 85 + sizeof(leaves);
	sidecar_priority = 1;
}

static int load (void)
{
	used = 0;
	world = (qmodel_t){.name = "maps/start.bsp", .path_id = 2};
	loadmodel = &world;
	water = (texture_t){.name = "*water"};
#ifdef GLQUAKE
	world.haslit = world.haslitwater = true;
	divided = 0;
#endif
	memcpy(image, &hdr, sizeof(hdr));
	if (setjmp(recovery)) return 0;
	Mod_LoadBrushModel(&world, image, size);
	return 1;
}

static void check (int wide, int quake, int patched)
{
	assert(load());
	assert(world.numsubmodels == 2 && !strcmp(part.name, "*1") && part.needload == NL_PRESENT);
	assert(world.hulls[0].firstclipnode == 0 && part.hulls[0].firstclipnode == 1);
	assert(world.hulls[0].clipnodes[0].children[0] == 1 && world.hulls[0].clipnodes[1].children[1] == world.leafs[1].contents);
	assert(world.hulls[1].clipnodes[0].children[1] == -2 && world.hulls[1].lastclipnode == 0);
	assert(world.hulls[2].firstclipnode == (quake ? 0 : -1));
	assert(world.hulls[4].clip_maxs[2] == (quake ? 32 : 8) && world.hulls[5].clip_mins[0] == (quake ? -16 : -48));
	assert(world.mins[1] == -4 && world.maxs[0] == 2 && world.submodels[1].origin[1] == 12);
	assert(fabs(world.radius - sqrt(29.0)) < 1e-6 && part.radius == world.radius);
	assert(world.planes->signbits == 5 && world.planes->type == 3 && world.planes->dist == 5);
	assert(world.nodes[1].parent == world.nodes && !world.nodes[0].parent && !world.nodes[1].visframe);
	assert(world.nodes[1].minmaxs[3] == (wide ? 21.5f : 21));
	assert(world.leafs[1].minmaxs[0] == (wide ? -2.5f : -2));
	assert(world.leafs[0].parent == world.nodes && world.leafs[1].parent == &world.nodes[1]);
	assert(world.leafs[1].ambient_sound_level[0] == 9 && world.leafs[1].firstmarksurface[0] == world.surfaces);
	assert(*Mod_DecompressVis(world.leafs[1].compressed_vis, &world) == (patched ? 7 : 1));
	assert(!world.leafs[0].compressed_vis && water.content_class == (patched ? CONTENTS_SLIME : CONTENTS_WATER));
	assert(!strcmp(world.entities, sidecar_priority >= 2 ? "patch" : "{}"));
	assert(entity_file_size == (sidecar_priority >= 2 ? 5 : 2));
	assert(!mod_bspx.dir && !mod_lmlumps.shifts);
	msurface_t *s = world.surfaces;
	assert(s->styles[0] == 1 && s->plane == world.planes && s->texinfo->texture == &water);
	assert(s->flags & SURF_PLANEBACK);
	assert(s->flags & SURF_TRANSLUCENT);
#ifdef GLQUAKE
	assert(RadiusFromBounds(world.mins, world.maxs) == world.radius);
	assert(!world.haslit && world.haslitwater && !mod_facelms && water.translucent_turb);
	assert(s->lm && s->lm->shift == 3 && s->lm->size[0] == 5 && s->lm->size[1] == 3);
	assert(s->texturemins[0] == -8 && s->extents[0] == 32 && s->flags & SURF_UNDERWATER);
	assert(s->samples == world.lightdata + 3 && *world.deluxdata == 12);
#else
	assert(s->texinfo->mipadjust == 1 && s->samples == world.lightdata + 1);
	assert(s->flags & SURF_DRAWTILED && s->extents[0] == 16384 && s->texturemins[1] == -8192);
#endif
}

static void rejected (const char *why)
{
	assert(!load() && strstr(last_error, why));
}

static void check_records (void)
{
	/* Compare ambiguous 320-byte model lumps to the dedicated reader. */
	const bsp_submodel_limits_t limits = {1, 2, 2, 1};
	byte records[320];
	dmodel_t models[5], expected;
	for (int stride = 64; stride <= 80; stride += 16)
	{
		fixture(0, stride == 64);
		for (int i = 0; i < 320 / stride; i++)
			memcpy(records + i * stride, data(LUMP_MODELS) + (i % 2) * stride, stride);
		assert(BSP_SubmodelStride(records, 320, &limits) == stride);
		assert(CL_BrushModelStride(records, 320, 1, 2, 2, 1) == stride);
		assert(CL_BrushModels(records, 320 / stride, stride, models, 2, 1, 2) == 1);
		for (int i = 0; i < 320 / stride; i++)
		{
			BSP_ReadSubmodel(records + i * stride, stride, &expected);
			assert(!memcmp(&models[i], &expected, sizeof(expected)));
		}
	}

	/* The upper half of a v29 marksurface index is not a negative short. */
	static msurface_t *marks[32770];
	msurface_t surface = {0};
	mleaf_t leaf = {0};
	dleaf_t disk = {.contents = CONTENTS_EMPTY, .firstmarksurface = 32769, .nummarksurfaces = 1};
	marks[32769] = &surface;
	assert(CL_BrushLeaves((byte *)&disk, 1, sizeof(disk), &leaf, NULL, 0, marks, 32770, 0, 0));
	assert(!leaf.compressed_vis && *leaf.firstmarksurface == &surface);
	/* A build without BSP2 uses short clipnode children even in memory. */
	dclipnode_t clip = {.children = {-2, -3}}, out;
	const brush_step_t step = {LUMP_CLIPNODES, 1, sizeof(clip)};
	assert(CL_BrushClips((byte *)&clip, &step, (mclipnode_t *)(void *)&out, 0, 1));
	assert(!memcmp(&out, &clip, sizeof(clip)));
	const byte styles[4] = {0, 1, 2, 3};
	assert(!CL_BrushSamples(INT_MAX, INT_MAX, styles, 0, 1));
}

int main (void)
{
	check_records();
	external_vis.integer = external_ents.integer = 1;
	strcpy(sv.name, "start");
	strcpy(sv.modelname, "maps/start.bsp");
	for (int wide = 0; wide <= 1; wide++)
	{
		for (int quake = 0; quake <= 1; quake++)
		{
			fixture(wide, quake);
			check(wide, quake, 0);
			sidecar_priority = 3;
			check(wide, quake, !wide);
			word(patch + 81, 99999);
			check(wide, quake, 0); /* a half patch must not leak vis or marks */
		}
		fixture(wide, 0);
		word(data(LUMP_MODELS) + 36, -1);
		rejected("invalid world BSP root");
		fixture(wide, 0);
		word(data(LUMP_NODES) + 4, 0);
		rejected("invalid BSP tree");
		fixture(wide, 0);
		word(data(LUMP_SURFEDGES), INT_MIN);
		rejected("invalid edge");
		fixture(wide, 0);
		memset(data(LUMP_EDGES) + (wide ? 12 : 6), 0xff, wide ? 4 : 2);
		rejected("invalid edge vertex"); /* unused endpoint */
		fixture(wide, 0);
		memset(data(LUMP_MARKSURFACES), 0xff, wide ? 4 : 2);
		rejected("bad surface number");
		fixture(wide, 0);
		hdr.lumps[LUMP_FACES].filelen--;
		rejected("funny lump size");
		hdr.lumps[LUMP_FACES].fileofs = INT_MAX;
		rejected("outside the file");
		hdr.version = 30;
		rejected("unsupported version");
		size = sizeof(hdr) - 1;
		rejected("too small");
	}
	fixture(0, 0);
	word(data(LUMP_TEXINFO) + 36, TEX_SPECIAL);
	assert(load());
	assert(world.surfaces->flags & SURF_DRAWTILED);
#ifdef GLQUAKE
	assert(!world.surfaces->lm && !world.haslitwater);
#endif
	puts("BSP29/BSP2 geometry, sidecars, lightmaps, hulls and rejection cases passed");
	return 0;
}

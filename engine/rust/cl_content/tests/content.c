/* SPDX-License-Identifier: GPL-2.0-or-later
 * The original GL and software loaders run against the same synthetic files,
 * sidecar search, renderer callbacks and hunk addresses as the Rust reader.
 * Compare the complete resulting model, heap, errors and ordered effects. */
#include "quakedef.h"
#include <assert.h>
#include <setjmp.h>
#include <time.h>
#ifdef GLQUAKE
#include "img_load.h"
#endif

static struct {
	qmodel_t model;
	_Alignas(16) byte heap[2048];
	size_t used;
	int result;
	char events[2048], error[160];
	unsigned dirs, settings;
	int world;
} state, expected;
static struct {
	const char *name;
	int missing, placeholder, crash, alias, resident, hunk, present, interrupt;
	int md3, md5, priority, no_mesh, no_anim, reload, palette, streaming;
	int precache, restart, pending, unreferenced;
	unsigned settings, old_dirs, dirs;
	int world;
	byte data[512];
	int len;
} in;

static jmp_buf recovery;
static qmodel_t *loadmodel;
static char loadname[MAX_QPATH];
long fs_filesize;
static int cases;
static int timing;
static mdl_t placeholder = {.ident = IDPOLYHEADER};

void CON_Printf (unsigned flags, const char *fmt, ...)
{
	va_list ap;
	if (timing) return;
	size_t pos = strlen(state.events);
	(void)flags;
	va_start(ap, fmt);
	int n = vsnprintf(state.events + pos, sizeof(state.events) - pos, fmt, ap);
	va_end(ap);
	assert(n >= 0 && pos + n < sizeof(state.events));
}

void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(state.error, sizeof(state.error), fmt, ap);
	va_end(ap);
	longjmp(recovery, 1);
}

void *Hunk_AllocName (int size, const char *tag)
{
	size_t off = (state.used + 15) & ~(size_t)15;
	assert(size > 0 && off + size <= sizeof(state.heap));
	CON_Printf(0, "alloc:%d:%s;", size, tag);
	state.used = off + size;
	return state.heap + off;
}

void *Cache_Check (cache_user_t *cache)
{
	CON_Printf(0, "cache;");
	return cache->data;
}

byte *FS_LoadStackFile (const char *path, void *buf, long size, unsigned *id)
{
	CON_Printf(0, "open:%s;", path);
	if (in.missing) { fs_filesize = -1; return NULL; }
	assert(size > in.len);
	fs_filesize = in.len;
	*id = 3;
	memcpy(buf, in.data, in.len);
	return buf;
}

static void *Mod_SynthPlaceholderMDL (size_t *len)
{
	CON_Printf(0, "placeholder;");
	if (len) *len = sizeof(placeholder);
	return &placeholder;
}

static void loading (qmodel_t *mod)
{
	CON_Printf(0, "load:%s:%d;", loadname, mod->needload);
#ifdef GLQUAKE
	CON_Printf(0, "warp:%g:%g;", mod->alias_warp.size, mod->alias_warp.flat);
#endif
	if (in.interrupt) Sys_Error("interrupted load");
#ifdef GLQUAKE
	mod->flags = 17;
	if (in.streaming) mod->pending_skins = in.data;
#endif
}

static void Mod_LoadAliasModel (qmodel_t *mod, void *data, long length)
{
	loading(mod);
	CON_Printf(0, "alias:%.4s:%ld;", (char *)data, length);
	mod->type = mod_alias;
}

static void Mod_LoadBrushModel (qmodel_t *mod, void *data, long length)
{
	loading(mod);
	CON_Printf(0, "brush:%.4s:%ld;", (char *)data, length);
	mod->type = mod_brush;
}

#ifdef GLQUAKE
static cvar_t r_enhancedmodels, r_enhancedmodels_prio;
cvar_t r_texture_streaming, r_external_textures;
static qboolean spr_reload_only;
static qmodel_t *mod_texture_world;
static unsigned mod_texture_settings, mod_mapdirs;
static unsigned Mod_TextureSettings (void) { return in.settings; }
unsigned IMG_SetTextureMap (const char *name)
{
	CON_Printf(0, "world:%s;", name);
	return in.dirs;
}
static void Mod_InvalidateAliasModels (void) { CON_Printf(0, "invalidate;"); }
void R_TextEff_Apply (void) { CON_Printf(0, "text;"); }
static void Mod_ClearLerpPairs (qmodel_t *mod) { CON_Printf(0, "lerp:%s;", mod->name); }
static void Mod_SetAliasModelExtraFlags (qmodel_t *mod) { mod->ex_flags = 7; CON_Printf(0, "ex;"); }
static void Mod_FixupMissingModelFlags (qmodel_t *mod) { mod->flags |= 1; CON_Printf(0, "fix;"); }
void Mod_SetExtraFlags (qmodel_t *mod) { mod->flags |= 2; CON_Printf(0, "extra;"); }
void Mod_SaveAliasModelDefaults (qmodel_t *mod) { mod->orig_flags = mod->flags; CON_Printf(0, "save;"); }
static float RadiusFromBounds (const vec3_t lo, const vec3_t hi)
{
	return hi[0] - lo[0] + hi[1] - lo[1] + hi[2] - lo[2];
}

static int candidate (const char *path)
{
	return strstr(path, ".md5mesh") ? in.md5 : in.md3;
}

qboolean FS_FileExists (const char *path, unsigned *id)
{
	int kind = candidate(path);
	CON_Printf(0, "probe:%s;", path);
	*id = kind == 1 ? 2 : kind == 2 ? 3 : 4;
	fs_filesize = 123;
	return kind != 0;
}

byte *FS_LoadMallocFile (const char *path, unsigned *id)
{
	assert(!id);
	CON_Printf(0, "sibling:%s;", path);
	if (candidate(path) == 4) return NULL;
	fs_filesize = 19;
	return calloc(1, 19);
}

static struct { aliashdr_t hdr; iqmvert_t vertices[3]; } mesh;
static aliashdr_t *read_mesh (const char *name, int length, vec3_t mins, vec3_t maxs, int kind)
{
	loading(loadmodel);
	CON_Printf(0, "mesh:%s:%d;", name, length);
	if (kind == 3) return NULL;
	memset(&mesh, 0, sizeof(mesh));
	mesh.hdr.numframes = 15;
	if (!in.no_mesh)
	{
		mesh.hdr.numverts = 3;
		mesh.hdr.posedata = (byte *)mesh.vertices - (byte *)&mesh;
		mesh.vertices[0].xyz[0] = 7;
		mesh.vertices[1].xyz[2] = -8;
		mesh.vertices[2].xyz[1] = 12;
	}
	if (!in.no_anim)
	{
		mins[0] = -3; mins[1] = -8; mins[2] = -1;
		maxs[0] = 2; maxs[1] = 5; maxs[2] = 16;
	}
	return &mesh.hdr;
}
aliashdr_t *MD5_LoadMesh (const char *name, const byte *data, int length, vec3_t mins, vec3_t maxs)
{
	assert(data);
	return read_mesh(name, length, mins, maxs, in.md5);
}
aliashdr_t *MD3_LoadMesh (const char *name, const byte *data, int length, vec3_t mins, vec3_t maxs)
{
	assert(data);
	return read_mesh(name, length, mins, maxs, in.md3);
}
static qboolean Mod_UsesQuakePalette (const qmodel_t *mod)
{
	assert(mod == loadmodel);
	return in.palette;
}
void Mod_EnsureSpriteFrame (const char *name, mspriteframe_t *frame)
{
	CON_Printf(0, "replace:%s:%d;", name, frame->pending_frame);
	if (frame->pending_frame == 101) { frame->indexed = false; frame->gl_texturenum = 98; }
	frame->pending_frame = -1;
}
GLuint GL_LoadTexture (const char *name, byte *data, int width, int height, int flags)
{
	CON_Printf(0, "upload:%s:%d:%d:%d:%d;", name, width, height, flags, data[width*height-1]);
	return data[0];
}
#endif

typedef qmodel_t *(*reader_t)(qmodel_t *, qboolean);
static reader_t active_reader;

static qmodel_t *Mod_LoadModelBatched (qmodel_t *mod, qboolean crash)
{
	CON_Printf(0, "batch:%d;", mod->needload);
	return active_reader(mod, crash);
}
qmodel_t *Mod_FindName (const char *name)
{
	assert(!strcmp(state.model.name, name));
	return &state.model;
}

#include "cl_sprite.h"
#include "cl_content.h"
#define Mod_ForNamePlaceholder Ref_Mod_ForNamePlaceholder
#include "original_precache.inc"
#undef Mod_ForNamePlaceholder

#ifdef GLQUAKE
static int Mod_StreamAliasSkins (void) { return in.streaming; }
static void Mod_FreePendingSkins (qmodel_t *mod)
{
	CON_Printf(0, "drop pending;");
	mod->pending_skins = NULL;
}
void Cache_Free (cache_user_t *cache)
{
	CON_Printf(0, "free cache;");
	cache->data = NULL;
}
void Mod_LoadMeshSkin (aliashdr_t *hdr, const char *name, const char *shader)
{
	CON_Printf(0, "mesh skin:%s:%d:%d;", name, hdr != NULL, shader != NULL);
}
#include "cl_reload.h"
static void Ref_ReloadModel (qmodel_t *mod_known)
{
	int j, mod_numknown = 1;
#include "original_reload.inc"
}
#endif

/* Preserve function names in the error text, including during the renamed
 * original. Only the two legacy MDL callback signatures need adapting. */
#undef __thisfunc__
#define __thisfunc__ (strncmp(__func__, "Ref_", 4) ? __func__ : __func__ + 4)
#define Mod_LoadModel Ref_Mod_LoadModel
#define Mod_LoadSpriteModel Ref_Mod_LoadSpriteModel
#define Mod_SynthPlaceholderMDL() Mod_SynthPlaceholderMDL(NULL)
#define Mod_LoadAliasModel(m,b) Mod_LoadAliasModel(m,b,in.missing ? (long)sizeof(placeholder) : in.len)
#define Mod_LoadAliasModelNew(m,b) (Mod_LoadAliasModel)(m,b,in.len)
static void Mod_LoadSpriteModel (qmodel_t *, void *);
#ifdef GLQUAKE
#include "original_gl_model.inc"
#else
#include "original_model.inc"
#endif
#undef Mod_LoadAliasModelNew
#undef Mod_LoadAliasModel
#undef Mod_SynthPlaceholderMDL
#undef Mod_LoadSpriteModel
#undef Mod_LoadModel

static char *const orders[] = {"md3,md5", " ,MD5, md3", "unknown token,md3 md5", "MD5 ,abcdefghijklmnopqrstuvwxyz,md3"};

static void invoke (reader_t reader)
{
	qmodel_t *mod = &state.model;
	memset(&state, 0, sizeof(state));
	active_reader = reader;
	loadmodel = NULL;
	loadname[0] = '\0';
	mod->needload = in.present ? NL_PRESENT : NL_NEEDS_LOADED;
	mod->is_placeholder = in.placeholder;
	mod->type = in.alias ? mod_alias : mod_brush;
	mod->flags = 0x226;
	if (in.resident) mod->cache.data = &placeholder;
	strcpy(mod->name, in.name);
	if (in.unreferenced) mod->needload = NL_UNREFERENCED;
#ifdef GLQUAKE
	if (in.pending) mod->pending_skins = in.data;
	mod->cache_is_hunk = in.hunk;
	mod->alias_warp.size = 17;
	mod->alias_warp.flat = 0.5f;
	mod_texture_world = in.world ? mod : NULL;
	mod_texture_settings = 7;
	mod_mapdirs = in.old_dirs;
	r_enhancedmodels.integer = in.priority < 0 ? 2 : 1;
	r_enhancedmodels_prio.string = orders[in.priority < 0 ? 0 : in.priority];
	r_external_textures.integer = 1;
	r_texture_streaming.integer = in.streaming;
	spr_reload_only = false;
#else
	(void)orders;
#endif
	if (setjmp(recovery)) state.result = -1;
	else
	{
		if (in.precache)
		{
			qmodel_t *(*precache)(const char *) = reader == Ref_Mod_LoadModel ?
				Ref_Mod_ForNamePlaceholder : Mod_ForNamePlaceholder;
			state.result = precache(in.name) == mod;
			state.result += precache(in.name) == mod;
		}
#ifdef GLQUAKE
		else if (in.restart)
		{
			if (reader == Ref_Mod_LoadModel) Ref_ReloadModel(mod);
			else Mod_ReloadModel(mod);
		}
#endif
		else
			state.result = reader(mod, in.crash) == mod;
#ifdef GLQUAKE
		if (in.reload)
		{
			if (reader == Ref_Mod_LoadModel) Ref_ReloadModel(mod);
			else Mod_ReloadModel(mod);
			assert(!spr_reload_only);
		}
#endif
	}
#ifdef GLQUAKE
	state.settings = mod_texture_settings;
	state.dirs = mod_mapdirs;
	state.world = mod_texture_world != NULL;
#endif
}

static void compare (void)
{
	invoke(Ref_Mod_LoadModel);
	memcpy(&expected, &state, sizeof(state));
	invoke(Mod_LoadModel);
	if (memcmp(&expected, &state, sizeof(state)))
	{
		size_t i = 0;
		while (((byte *)&state)[i] == ((byte *)&expected)[i]) i++;
		fprintf(stderr, "case %d %s: byte %zu, C %d [%s] %s; Rust %d [%s] %s\n",
			cases, in.name, i, expected.result, expected.events, expected.error,
			state.result, state.events, state.error);
		exit(1);
	}
	cases++;
}

static void put (int offset, unsigned v)
{
	for (int i = 0; i < 4; i++) in.data[offset+i] = (byte)(v >> (8*i));
}
static void start (const char *name, const char *magic)
{
	memset(&in, 0, sizeof(in));
	in.name = name;
	in.len = 92;
	memcpy(in.data, magic, 4);
	put(72, 1);
	put(76, 0x12003400);
}
static void add (int v)
{
	put(in.len, v);
	in.len += 4;
}
static void frame (int index)
{
	add(-4 - index); add(12 + index); add(3); add(2);
	for (int i = 0; i < 6; i++) in.data[in.len++] = 10 * index + i;
}
/* CPU time for a tiny grouped sprite including dispatch, hunk allocations
 * and uploads. Suppress trace formatting, not the renderer callbacks. */
static double measure (reader_t reader)
{
	const int iterations = 20000;
	timing = 1;
	clock_t start_time = clock();
	for (int i = 0; i < iterations; i++)
		invoke(reader);
	clock_t elapsed = clock() - start_time;
	timing = 0;
	assert(state.result == 1 && state.model.type == mod_sprite);
	return (double)elapsed * 1e9 / CLOCKS_PER_SEC / iterations;
}

static void sprites (void)
{
	start("sprites/sign.spr", "IDSP");
	in.len = 4;
	add(1); add(3); add(0); add(17); add(27); add(3); add(0x3f000000); add(1);
	add(0); frame(1);
	add(1);
	int group = in.len;
	add(2); add(0x3e800000); add(0x3f000000);
	frame(2); frame(3);
	add(0); frame(4);
	double before = measure(Ref_Mod_LoadModel);
	double after = measure(Mod_LoadModel);
	printf("grouped sprite C %.0f/Rust %.0f ns; ", before, after);
	for (int mode = 0; mode < 8; mode++)
	{
		in.reload = mode & 1;
		in.palette = (mode >> 1) & 1;
		in.streaming = mode >> 2;
		compare();
	}
	in.reload = 0;
	int full = in.len;
	for (in.len = 4; in.len < full; in.len++)
	{
		/* Prefixes beyond the old reader's buffer contract: only the
		 * bounded reader can be invoked on these. */
		invoke(Mod_LoadModel);
		assert(state.result == -1 && state.model.needload != NL_PRESENT);
		assert(strstr(state.error, "truncated sprite"));
	}
	put(4, 5); compare(); put(4, 1);
	const int invalid[] = {0, -1, 32768, 0x10000001};
	for (int i = 0; i < 4; i++)
	{
		put(24, invalid[i]); compare(); put(24, 3);
		put(group, invalid[i]); compare(); put(group, 2);
	}
	put(group + 8, 0); compare();
	put(group + 4, 0xbf800000); compare();
}

static void loaders (void)
{
	for (int i = 0; i < 128; i++)
	{
		start("models/post.mdl", "IDPO");
		in.alias = i & 1;
		in.present = (i >> 1) & 1;
		in.hunk = (i >> 2) & 1;
		in.resident = (i >> 3) & 1;
		in.missing = (i >> 4) & 1;
		in.crash = (i >> 5) & 1;
		in.placeholder = i >> 6;
		compare();
	}
	for (int i = 0; i < 128; i++)
	{
		start(i & 1 ? "MAPS/a.bsp" : "models/b.bsp", "BSP2");
		in.dirs = (i >> 1) & 3;
		in.old_dirs = (i >> 3) & 3;
		in.settings = i & 32 ? 7 : 0;
		in.world = i >> 6;
		compare();
	}
	start("maps/bad.bsp", "BSP2");
	in.interrupt = 1; compare();
	assert(state.result == -1 && state.model.needload != NL_PRESENT);
	in.interrupt = 0;
	assert(Mod_LoadModel(&state.model, true) == &state.model && state.model.needload == NL_PRESENT);
	for (int md5 = 0; md5 < 2; md5++)
	for (int i = 0; i < 16; i++)
	{
		start(md5 ? "models/post.md5mesh" : "models/post.md3", "IDP3");
		in.crash = i & 1;
		in.no_mesh = (i >> 1) & 1;
		in.no_anim = (i >> 2) & 1;
		in.md3 = in.md5 = i & 8 ? 3 : 2;
		compare();
	}
	for (int version = 0; version < 2; version++)
	for (int order = -1; order < 4; order++)
	for (int a = 0; a < 5; a++)
	for (int b = 0; b < 5; b++)
	{
		start("models/rune.mdl", version ? "RAPO" : "IDPO");
		in.priority = order;
		in.md3 = a;
		in.md5 = b;
		compare();
	}
	for (int i = 0; i < 8; i++)
	{
		start("models/pickup.mdl", "IDPO");
		in.precache = 1;
		in.missing = i & 1;
		in.placeholder = (i >> 1) & 1;
		in.alias = i >> 2;
		compare();
	}
#ifdef GLQUAKE
	for (int i = 0; i < 128; i++)
	{
		start("models/restart.mdl", "IDPO");
		in.restart = 1;
		in.alias = i & 1;
		in.present = (i >> 1) & 1;
		in.hunk = (i >> 2) & 1;
		in.streaming = (i >> 3) & 1;
		in.pending = (i >> 4) & 1;
		in.resident = (i >> 5) & 1;
		in.unreferenced = i >> 6;
		compare();
	}
#endif
}

int main (void)
{
	loaders();
	sprites();
	printf("%d identical model traces, plus sprite truncations and recovery\n", cases);
	return 0;
}

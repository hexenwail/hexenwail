#!/usr/bin/env python3
"""Model opacity and its water fallback reach EF_TRANSPARENT alias skins (#124, #1330).

An EF_TRANSPARENT alias skin has model opacity baked into its alpha at upload:
GL_Upload8 gives every odd palette index that alpha, and Mod_RestoreIndexAlpha
does the same for a replacement skin rebuilt from the indices.  World water
reads the cvar per frame, so a change used to reach the water and never the
models, until something reloaded them.

Compiled from the real source with stubs around it:
  1. GL_WaterAlphaByte clamps to the [0.1, 1] the draw paths clamp to.  The old
     `(int)(255 * v) & 0xff` wrapped 1.5 to 126.
  2. GL_LoadTextureEx keys an indexed TEX_TRANSPARENT texture on the baked
     byte: same byte is a cache hit, a new byte is a fresh upload, and nothing
     else (opaque, RGBA, other flags) re-uploads because the cvar moved.
  3. Mod_WaterAlphaChanged / Mod_WaterAlphaFrame re-upload exactly the loaded
     EF_TRANSPARENT alias models, once per distinct byte, nothing before host
     init, and once per slider drag rather than once per step.
  4. Embedded sprite holes survive upload at both transparent indices (#941).
"""

from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GLDRAW = ROOT / "engine/h2shared/gl_draw.c"
GLMODEL = ROOT / "engine/h2shared/gl_model.c"
GLMODELH = ROOT / "engine/h2shared/gl_model.h"
GLQUAKE = ROOT / "engine/h2shared/glquake.h"


def function(text, signature):
    """The definition of signature: the first occurrence whose next `{` comes
    before any `;`, so a forward declaration is skipped."""
    start = text.index(signature)
    while ";" in text[start:text.index("{", start)]:
        start = text.index(signature, start + 1)
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def define(text, name):
    m = re.search(r"#define\s+%s\s+(\([^)]*\)|\S+)" % name, text)
    if not m:
        raise AssertionError(f"cannot find #define {name}")
    return m.group(1)


draw = GLDRAW.read_text()
model = GLMODEL.read_text()
glq = GLQUAKE.read_text()
mh = GLMODELH.read_text()

DEFS = {n: define(glq, n) for n in
        ("TEX_MIPMAP", "TEX_ALPHA", "TEX_RGBA", "TEX_TRANSPARENT", "TEX_HOLEY",
         "TEX_FENCE", "TEX_SPECIAL_TRANS", "TEX_EMBEDDED_MIPS", "TEX_QUAKE_PALETTE")}
DEFS["EF_TRANSPARENT"] = define(mh, "EF_TRANSPARENT")
DEFS["NL_PRESENT"] = define(mh, "NL_PRESENT")
DEFS["NL_NEEDS_LOADED"] = define(mh, "NL_NEEDS_LOADED")

PRELUDE = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
extern byte h2_rs_water_byte(float model, float water);
typedef unsigned int GLuint;
typedef int qboolean;
enum { false, true };
#define MAX_QPATH 64
#define MAX_GLTEXTURES 64
#define GL_UNUSED_TEXTURE (~(GLuint)0)
#define __thisfunc__ __func__
''' + "".join(f"#define {k} {v}\n" for k, v in DEFS.items()) + r'''
typedef struct cvar_s { float value; int integer; } cvar_t;
cvar_t r_wateralpha = { 1.0f, 1 };
cvar_t r_model_alpha = { -1.0f, -1 };
'''

HELPER = function(draw, "byte GL_WaterAlphaByte (void)")

# --------------------------------------------------------------------------
# Parts 1 and 2: the helper, and the cache test in GL_LoadTextureEx.
LOADEX = function(draw, "static GLuint GL_LoadTextureEx (")
LOADTEX = function(draw, "GLuint GL_LoadTexture (const char *identifier")

PART12 = PRELUDE + r'''
typedef struct { GLuint texnum; char identifier[MAX_QPATH]; int width, height;
		 int flags; unsigned short crc; byte wateralpha; } gltexture_t;
typedef struct { byte *blocks; int nummips; size_t mipofs[4], mipsize[4]; } imgreplace_t;
typedef struct { int dummy; } hashindex_t;
gltexture_t gltextures[MAX_GLTEXTURES];
int numgltextures;
hashindex_t hash_gltextures;
enum { ca_dedicated = 1, ca_connected };
struct { int state; } cls = { ca_connected };
GLuint currenttexture;
qboolean gl_stale_gltextures;
int host_framecount;
cvar_t gl_log_texgen;
static int uploads8, uploads32;
static byte last_baked;

static int Hash_GenerateKeyString (hashindex_t *h, const char *s, qboolean c)
{ (void)h; (void)s; (void)c; return 0; }
static int Hash_First (hashindex_t *h, int key)
{ (void)h; (void)key; for (int i = 0; i < numgltextures; i++) if (gltextures[i].identifier[0]) return i; return -1; }
static int Hash_Next (hashindex_t *h, int i)
{ (void)h; for (i++; i < numgltextures; i++) if (gltextures[i].identifier[0]) return i; return -1; }
static void Hash_Remove (hashindex_t *h, int key, int i) { (void)h; (void)key; (void)i; }
static void Hash_Add (hashindex_t *h, int key, int i) { (void)h; (void)key; (void)i; }
static unsigned short CRC_Block (const byte *d, int n)
{ unsigned short c = 0; while (n--) c = (unsigned short)(c * 31 + *d++); return c; }
static int GL_ClaimStaleTexture (void) { return -1; }
static void Sys_Error (const char *f, ...) { (void)f; abort (); }
static void q_strlcpy (char *d, const char *s, size_t n) { snprintf (d, n, "%s", s); }
#define Con_Printf(...) ((void)0)
#define Con_DPrintf(...) ((void)0)
static GLuint next_name = 1;
/* gl_texcreate.h (#340 P1a): names come from the texture-creation module. */
static void R_GenTextures (int n, GLuint *t) { (void)n; *t = next_name++; }
static void glDeleteTextures_fp (int n, GLuint *t) { (void)n; (void)t; }
/* gl_texbind.h (#338): GL_LoadTextureEx's cache-mismatch delete goes through
 * the binding module so a recycled name cannot hit a stale shadow entry. */
static void R_DeleteTextures (int n, const GLuint *t) { (void)n; (void)t; }
static void R_BindTextureSlot (GLuint s, GLuint t) { (void)s; (void)t; }
static void GL_UploadCompressed (const imgreplace_t *r, unsigned f, gltexture_t *g)
{ (void)r; (void)f; (void)g; }
static void GL_Upload32 (unsigned int *d, gltexture_t *g) { (void)d; (void)g; uploads32++; }
/* The real one reads glt->wateralpha in its `p & 1` arm (part 4 checks that);
 * record what it would have baked. */
static void GL_Upload8 (byte *d, gltexture_t *g) { (void)d; uploads8++; last_baked = g->wateralpha; }

@HELPER@
@LOADEX@
@LOADTEX@

static void set (float v) { r_wateralpha.value = v; r_wateralpha.integer = (int)v; }

int main (void)
{
	static byte skin[16 * 16], opaque[8 * 8], rgba[4 * 4 * 4];
	GLuint a, b;
	int i;

	for (i = 0; i < (int)sizeof skin; i++) skin[i] = (byte)i;
	for (i = 0; i < (int)sizeof opaque; i++) opaque[i] = (byte)(i * 3);

	/* Part 1: the clamp. */
	set (0.5f);  assert (GL_WaterAlphaByte () == 127);
	set (0.33f); assert (GL_WaterAlphaByte () == 84);
	set (1.0f);  assert (GL_WaterAlphaByte () == 255);
	set (1.5f);  assert (GL_WaterAlphaByte () == 255);	/* was 126 */
	set (0.0f);  assert (GL_WaterAlphaByte () == 25);
	set (-1.0f); assert (GL_WaterAlphaByte () == 25);
	set (0.05f); assert (GL_WaterAlphaByte () == 25);

	/* Part 2: an indexed EF_TRANSPARENT skin. */
	set (0.5f);
	a = GL_LoadTexture ("models/x_0", skin, 16, 16, TEX_MIPMAP | TEX_TRANSPARENT);
	assert (uploads8 == 1 && last_baked == 127);
	b = GL_LoadTexture ("models/x_0", skin, 16, 16, TEX_MIPMAP | TEX_TRANSPARENT);
	assert (b == a && uploads8 == 1);		/* same byte: cache hit */

	set (1.0f);
	b = GL_LoadTexture ("models/x_0", skin, 16, 16, TEX_MIPMAP | TEX_TRANSPARENT);
	assert (b != a && uploads8 == 2 && last_baked == 255);	/* #124 */

	set (1.2f);	/* clamps to the byte already uploaded */
	a = GL_LoadTexture ("models/x_0", skin, 16, 16, TEX_MIPMAP | TEX_TRANSPARENT);
	assert (a == b && uploads8 == 2);

	/* An opaque skin does not depend on the cvar and must not churn. */
	set (0.5f);
	a = GL_LoadTexture ("models/y_0", opaque, 8, 8, TEX_MIPMAP);
	set (0.9f);
	b = GL_LoadTexture ("models/y_0", opaque, 8, 8, TEX_MIPMAP);
	assert (a == b && uploads8 == 3);

	r_model_alpha.value = 0.25f;
	GL_LoadTexture ("models/fresh_0", skin, 16, 16, TEX_MIPMAP | TEX_TRANSPARENT);
	assert (uploads8 == 4 && last_baked == 63);
	assert (GL_LoadTexture ("models/y_0", opaque, 8, 8, TEX_MIPMAP) == b);
	r_model_alpha.value = 0;
	assert (GL_WaterAlphaByte () == 0);
	r_model_alpha.value = 1.5f;
	assert (GL_WaterAlphaByte () == 255);
	r_model_alpha.value = -1;

	/* An RGBA texture carries its own alpha; the crc decides, not the cvar. */
	set (0.5f);
	a = GL_LoadTexture ("models/z_0", rgba, 4, 4, TEX_RGBA | TEX_TRANSPARENT);
	set (0.9f);
	b = GL_LoadTexture ("models/z_0", rgba, 4, 4, TEX_RGBA | TEX_TRANSPARENT);
	assert (a == b && uploads32 == 1);
	rgba[3] = 7;	/* what a rebuilt replacement looks like after the change */
	b = GL_LoadTexture ("models/z_0", rgba, 4, 4, TEX_RGBA | TEX_TRANSPARENT);
	assert (a != b && uploads32 == 2);

	puts ("ok   GL_WaterAlphaByte clamp and GL_LoadTextureEx cache key");
	return 0;
}
'''.replace("@HELPER@", HELPER).replace("@LOADEX@", LOADEX).replace("@LOADTEX@", LOADTEX)

# --------------------------------------------------------------------------
# Part 3: the callback.
# The settle constant, the pending timestamp, the callback and the frame hook,
# as one span of the source.
_start = model.index("#define WATERALPHA_SETTLE")
CALLBACK = model[_start:model.index(function(model, "void Mod_WaterAlphaFrame (void)"))] + \
    function(model, "void Mod_WaterAlphaFrame (void)")

PART3 = PRELUDE + r'''
typedef enum { mod_brush, mod_sprite, mod_alias } modtype_t;
typedef struct { void *data; } cache_user_t;
typedef struct { byte skin_wateralpha; } aliashdr_t;
typedef struct qmodel_s { char name[MAX_QPATH]; modtype_t type; int flags;
			  int needload; qboolean cache_is_hunk; cache_user_t cache;
			  aliashdr_t hdr; byte *pending_skins;
			  int reuploads; } qmodel_t;
#define MAX_MOD_KNOWN 16
static qmodel_t mod_known[MAX_MOD_KNOWN];
static int mod_numknown;
qboolean host_initialized;
double realtime = 100.0;
static void *Cache_Check (cache_user_t *c) { return c->data; }
byte GL_WaterAlphaByte (void);
static void Mod_ReuploadAliasSkins (qmodel_t *m)
{
	m->hdr.skin_wateralpha = GL_WaterAlphaByte ();
	m->reuploads++;
}
/* A function, not ((void)0): a macro that drops its arguments leaves the
 * callback's count set and never read, which GCC 16 fails under -Werror. */
#undef Con_DPrintf
static void Con_DPrintf (const char *f, ...) { (void)f; }

@HELPER@
@CALLBACK@

static qmodel_t *add (const char *n, modtype_t t, int flags, int needload,
		      qboolean hunk, int cached)
{
	qmodel_t *m = &mod_known[mod_numknown++];
	snprintf (m->name, sizeof m->name, "%s", n);
	m->type = t; m->flags = flags; m->needload = needload;
	m->cache_is_hunk = hunk; m->cache.data = cached ? &m->hdr : NULL;
	return m;
}

/* A set, then frames until well past the settle time. */
static void set (float v)
{
	r_wateralpha.value = v;
	Mod_WaterAlphaChanged (&r_wateralpha);
	Mod_WaterAlphaFrame ();
	realtime += 1.0;
	Mod_WaterAlphaFrame ();
}

int main (void)
{
	qmodel_t *hit  = add ("models/stclrbm.mdl", mod_alias, EF_TRANSPARENT, NL_PRESENT, false, 1);
	qmodel_t *hunk = add ("models/md5.mdl", mod_alias, EF_TRANSPARENT, NL_PRESENT, true, 1);
	qmodel_t *opq  = add ("models/paladin.mdl", mod_alias, 0, NL_PRESENT, false, 1);
	qmodel_t *spr  = add ("sprites/s.spr", mod_sprite, EF_TRANSPARENT, NL_PRESENT, false, 1);
	qmodel_t *gone = add ("models/evicted.mdl", mod_alias, EF_TRANSPARENT, NL_PRESENT, false, 0);
	qmodel_t *nl   = add ("models/unloaded.mdl", mod_alias, EF_TRANSPARENT, NL_NEEDS_LOADED, false, 1);
	qmodel_t *anon = add ("", mod_alias, EF_TRANSPARENT, NL_PRESENT, false, 1);

	set (0.5f);	/* config.cfg, before host init: nothing to do */
	assert (hit->reuploads == 0);

	host_initialized = true;
	qmodel_t *fresh = add ("models/fresh.mdl", mod_alias, EF_TRANSPARENT, NL_PRESENT, false, 1);
	fresh->hdr.skin_wateralpha = GL_WaterAlphaByte ();
	set (0.5f);
	assert (hit->reuploads == 1);
	assert (fresh->reuploads == 0);	/* loaded at the new opacity */
	/* An MD5/MD3 substitute: the .mdl skins would clobber its material. */
	assert (hunk->reuploads == 0);
	assert (opq->reuploads == 0 && spr->reuploads == 0);
	assert (gone->reuploads == 0 && nl->reuploads == 0 && anon->reuploads == 0);

	set (0.5f);	/* same byte: no work */
	set (0.501f);	/* still 127 */
	assert (hit->reuploads == 1);

	set (1.0f);
	assert (hit->reuploads == 2 && hunk->reuploads == 0);
	set (3.0f);	/* clamps to 255, already applied */
	assert (hit->reuploads == 2);

	/* A slider drag: a set every 50 ms with a frame between.  Nothing goes
	 * up while the value is moving; one pass goes up once it holds still. */
	for (int step = 0; step < 12; step++)
	{
		r_wateralpha.value = 0.95f - 0.05f * step;
		Mod_WaterAlphaChanged (&r_wateralpha);
		realtime += 0.05;
		Mod_WaterAlphaFrame ();
	}
	assert (hit->reuploads == 2);
	realtime += 0.1;
	Mod_WaterAlphaFrame ();
	assert (hit->reuploads == 2);		/* 0.15 s after the last step */
	realtime += 0.2;
	Mod_WaterAlphaFrame ();
	assert (hit->reuploads == 3);		/* settled */
	Mod_WaterAlphaFrame ();
	assert (hit->reuploads == 3);		/* and only once */

	/* A drag that ends where it began only affects skins loaded mid-drag. */
	r_wateralpha.value = 0.5f; Mod_WaterAlphaChanged (&r_wateralpha);
	fresh->hdr.skin_wateralpha = GL_WaterAlphaByte ();	/* first drawn mid-drag */
	int before = fresh->reuploads;
	r_wateralpha.value = 0.95f - 0.05f * 11; Mod_WaterAlphaChanged (&r_wateralpha);
	realtime += 1.0; Mod_WaterAlphaFrame ();
	assert (hit->reuploads == 3);
	assert (fresh->reuploads == before + 1 && fresh->hdr.skin_wateralpha == GL_WaterAlphaByte ());

	r_model_alpha.value = 1;
	Mod_WaterAlphaChanged (&r_model_alpha);
	realtime += 1;
	Mod_WaterAlphaFrame ();
	assert (hit->reuploads == 4 && GL_WaterAlphaByte () == 255);
	set (0.33f);
	assert (hit->reuploads == 4 && GL_WaterAlphaByte () == 255);
	r_model_alpha.value = -1;
	Mod_WaterAlphaChanged (&r_model_alpha);
	realtime += 1;
	Mod_WaterAlphaFrame ();
	assert (hit->reuploads == 5 && GL_WaterAlphaByte () == 84);
	assert (opq->reuploads == 0);

	puts ("ok   Mod_WaterAlphaChanged picks the loaded EF_TRANSPARENT alias models");
	return 0;
}
'''.replace("@HELPER@", HELPER).replace("@CALLBACK@", CALLBACK)


PART4 = PRELUDE + r'''
#define SHIFT_a 24
#define MASK_rgb 0x00ffffffu
#define MASK_a 0xff000000u
typedef struct { int width, height, flags, wateralpha; } gltexture_t;
static unsigned int d_8to24table[256], gl_quakepalette[256], pixels[4];
static int ColorIndex[16], ColorPercent[16];
static cvar_t r_embeddedmipmaps;
static int gl_max_size = 16384;	/* the embedded-mip path's fit test (#1274) */
#define Hunk_LowMark() 0
#define Hunk_AllocName(n,name) pixels
#define Hunk_FreeToLowMark(mark) assert((mark) == 0)
#define GL_Upload8_EmbeddedMips(data,glt) abort()
static void GL_Upload32(unsigned *rgba, gltexture_t *tex)
{
    assert(tex->flags & TEX_ALPHA);
    if (tex->flags & TEX_TRANSPARENT) {
        assert((rgba[0] >> SHIFT_a) == 0 && (rgba[2] >> SHIFT_a) == 255);
        assert((rgba[1] >> SHIFT_a) == 90 && (rgba[3] >> SHIFT_a) == 90);
        return;
    }
    assert((rgba[0] >> SHIFT_a) == 0 && (rgba[3] >> SHIFT_a) == 0);
    assert((rgba[1] >> SHIFT_a) == 255 && (rgba[2] >> SHIFT_a) == 255);
}
''' + function(draw, "static void GL_Upload8 (") + r'''
int main(void)
{
    byte indices[] = {0, 17, 32, 255};
    gltexture_t tex = {4, 1, TEX_ALPHA | TEX_MIPMAP | TEX_HOLEY, 90};
    d_8to24table[0] = d_8to24table[17] = d_8to24table[32] = MASK_a;
    GL_Upload8(indices, &tex);
    tex.flags = TEX_TRANSPARENT;
    GL_Upload8(indices, &tex);
    puts("ok   both sprite holes survive; visible indices retain full coverage");
    return 0;
}
'''


def run(src, name, tmp):
    c = Path(tmp) / f"{name}.c"
    exe = Path(tmp) / name
    c.write_text(src)
    cc = os.environ.get("CC", "cc")
    r = subprocess.run([cc, "-std=gnu99", "-O1", "-Wall", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-variable",
                        "-o", str(exe), str(c), str(Path(tmp) / "release/libengine_rs.a"),
                        "-Wl,--gc-sections", "-lm"], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"FAIL compiling {name}:\n{r.stderr}")
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    sys.stdout.write(r.stdout)
    if r.returncode:
        sys.exit(f"FAIL {name}:\n{r.stderr}")


with tempfile.TemporaryDirectory() as tmp:
    subprocess.run(["cargo", "build", "--manifest-path", str(ROOT / "engine/rust/Cargo.toml"),
                    "--offline", "--release", "--features", "render_state", "--target-dir", tmp], check=True)
    run(PART12, "part12", tmp)
    run(PART3, "part3", tmp)
    run(PART4, "part4", tmp)
print("PASS r_wateralpha reaches EF_TRANSPARENT alias skins (#124)")

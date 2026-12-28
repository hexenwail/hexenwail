#!/usr/bin/env python3
"""Data-free regressions for the vanilla liquid/brush alpha contract (#250).

Compiles the production R_LiquidAlpha, the GL brush adapter and the 8bpp
adapter against the shared classifier, then checks the rules vanilla actually
has:

  * r_wateralpha defaults to 0.33, not 1 (gl_rmain.c), and the Water Alpha row
    can still reach it (menu.c).
  * A regular DRF_TRANSLUCENT brush takes r_wateralpha -- vanilla reads the
    same cvar for the translucent turb allowlist and for every DRF_TRANSLUCENT
    brush entity, so Hexen II's teleporter shells (func_illusionary with
    spawnflags 1) are translucent out of the box and opaque at r_wateralpha 1.
  * *lowlight, *rtex078 and mod names containing water, ice or glass
    follow Water Alpha in water volumes. Other turbulent textures, including
    *rtex346 (the Castle gold pool) and *tele, stay opaque there.
  * An explicit entity alpha still wins on every surface kind.
  * In software, only the marked liquids follow Water Alpha. Regular
    brushes retain their independent palette/override policy. soft_brush_test.c
    exercises the actual edge scanner and rasterizer.
  * Both renderers read r_lavaalpha, r_slimealpha, r_telealpha and
    r_turbalpha through Mod_LiquidAlpha (bsp_liquid.h): leaf contents first,
    then the name. Software keeps two differences: r_transwater 0 makes
    marked water opaque, and stock *lowlight / *rtex078 follow Water Alpha
    even without a water leaf.
  * Opt-in indexed sprite alpha coexists with explicit/class opacity.
    Where a world texture spans pools with different visibility, only
    the vised faces enter the sorted or OIT translucent passes (#941).
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile

from test_multiplayer_transparency import ROOT, function

PRELUDE = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "brush_render_state.h"
#include "bspfile.h"
#include "q_endian.h"
#define ASM_LINKAGE_BEGIN
#define ASM_LINKAGE_END
#include "mathlib.h"
#include <stdlib.h>
#define GLQUAKE
#define EF_TRANSPARENT (1 << 12)
#define DRF_TRANSLUCENT 128
/* engine/h2shared/gl_model.h — bspfile.h does not carry the render flags. */
#define SURF_DRAWTURB 0x10
#define SURF_TRANSLUCENT 0x80
#define SURF_DRAWSKY 4
#define SURF_UNDERWATER 0x200
#define SURF_DRAWFENCE 0x800
#define SURF_DRAWTILED 0x20
#define SURF_DRAWBACKGROUND 0x40
#define SURF_DRAWBLACK 0x100
#define q_min(a,b) ((a) < (b) ? (a) : (b))
#define q_max(a,b) ((a) > (b) ? (a) : (b))
#define ENTALPHA_DEFAULT 0
#define ENTALPHA_DECODE(a) (((a)==ENTALPHA_DEFAULT)?1.0f:((float)(a)-1)/254.0f)
#define q_strncasecmp strncasecmp
typedef struct { float value; int integer; } cvar_t;
static cvar_t r_wateralpha, r_lavaalpha, r_slimealpha, r_telealpha, r_turbalpha;
static cvar_t r_transwater;
static cvar_t r_fx_alpha, gl_spritealpha, r_brush_alpha, r_force_liquid_transparency;
typedef struct msurface_s msurface_t;
typedef struct {
    char name[16]; int content_class; qboolean translucent_turb;
    msurface_t *texturechain; unsigned gl_texturenum;
    const char *pending_bsp;
} texture_t;
static void Mod_UploadPendingTexture(texture_t *t)
{
    assert(t->pending_bsp && !t->gl_texturenum);
    t->pending_bsp = NULL;
    t->gl_texturenum = 5;
}
typedef struct { int flags; } model_t;
typedef struct { int drawflags; uint8_t alpha; model_t *model; } entity_t;
typedef struct { qboolean indexed; } mspriteframe_t;
typedef struct { texture_t *texture; } mtexinfo_t;
typedef struct { vec3_t normal; float dist; byte type; } mplane_t;
#define VERTEXSIZE 7
#define POLY_VBO_IDENTICAL 0x10000
typedef struct glpoly_s { struct glpoly_s *next; int numverts, flags; float verts[5][VERTEXSIZE]; } glpoly_t;
struct msurface_s {
    int flags; mtexinfo_t *texinfo; msurface_t *texturechain;
    mplane_t *plane; glpoly_t *polys; int liquid_visframe;
    int lightmaptexturenum;
    int vbo_firstindex, vbo_numtris;
};

/* Two pools under one room. Use the real point lookup and PVS decoder,
 * with one bit for the room and one per pool. */
typedef struct node_s {
    int contents, visframe;
    float bounds[6];
    struct node_s *parent;
    mplane_t *plane;
    struct node_s *children[2];
    unsigned firstsurface, numsurfaces;
} mnode_t;
typedef struct {
    int contents, visframe;
    float bounds[6];
    mnode_t *parent;
    byte *compressed_vis;
    void *efrags;
    msurface_t **firstmarksurface;
    int nummarksurfaces, key;
    byte ambient[NUM_AMBIENTS];
} mleaf_t;
typedef struct {
    mnode_t *nodes; const char *name;
    int numleafs; mleaf_t *leafs;
    int numtextures; texture_t **textures; int haslitwater;
    int numnodes; struct { int firstclipnode; } hulls[1];
} qmodel_t;
#include "bsp_liquid.h"
static struct { qmodel_t *worldmodel; } cl;
static mleaf_t *r_viewleaf, *r_oldviewleaf;
static int r_visframecount, mirror, r_waterpass;
static cvar_t r_novis, r_litwater;
static byte mod_novis[(MAX_MAP_LEAFS+7)/8];
#include "bsp_vis.h"
#define Sys_Error(...) abort()
#include "bsp_point.h"

/* Record the world pass at its geometry submission boundary. */
#define WATER_PHASE_ALL 0
#define WATER_PHASE_OPAQUE 1
#define WATER_PHASE_TRANSLUCENT 2
static int oit, keep, blend, depth, emitted, forced;
static float alpha;
static msurface_t *last;
#define OIT_InPass() oit
#define OIT_KeepChains() keep
#define R_SetBlend(v) (blend = (v))
#define R_SetDepthMask(v) (depth = (v))
#define R_SetBlendFunc(s,d) assert(!oit)
#define GL_SetForceOpaqueAlpha(a) (forced = (a))
#define GL_ImmColor4f(r,g,b,a) (alpha = (a))
#define R_BindTextureSlot(slot,t) assert((slot) == 0 && (t) == 5)
#define GL_LoadMatrixf(m) ((void)0)
#define GL_SetAlphaThreshold(a) ((void)0)
#define R_LitWaterSurface(s) false
#define R_LightmapRebuildIfDirty(s) abort()
#define R_UpdateLightmaps(v) abort()
static float drawn;
/* r_water_refract (#1304 W2): which face the frame's refraction covers, and
 * the bracket R_DrawRefractingLiquids puts around it. */
static int refract_ready, refract_draw, refracted;
static msurface_t *refract_face;
#define R_WaterReflect_RefractReady() refract_ready
#define R_WaterReflect_Refracts(s) (refract_ready && (s) == refract_face)
#define R_WaterReflect_RefractDraw(on) (refract_draw = (on))
static int batches;
static void EmitWaterPolys(msurface_t *s, const msurface_t *end)
{
    if (refract_draw)
    {
        /* Covers what is under it: depth, no blend, opaque out, with the
         * liquid's own alpha still handed to the shader. */
        assert(s == refract_face && !blend && depth && forced && alpha < 1);
        refracted++;
    }
    else
        assert(blend == (alpha < 1) && depth == !blend && forced == !blend);
    batches++;
    while (s != end)
    {
        assert(s->texturechain && s->plane == end->plane);
        emitted++;
        s = s->texturechain;
    }
    last = s;
    drawn = alpha;
    emitted++;
}

/* A small stream to exercise both exact fit and fan overflow. Record the
 * actual coordinates, including the two sets of UVs on the lit path. */
#define GL_IMM_MAX_VERTS 12
typedef int GLenum, glprogram_t;
enum {GL_POLYGON, GL_TRIANGLES, GL_QUADS};
static glprogram_t gl_shader_world, gl_shader_world_oit, gl_shader_alias, gl_shader_alias_oit;
static const glprogram_t *program;
static int lm_atlas_texture, mode, nverts, span;
static float xy[GL_IMM_MAX_VERTS], st[GL_IMM_MAX_VERTS], lm[GL_IMM_MAX_VERTS];
#define imm_count nverts
static int imm_index_count;
static unsigned short imm_indices[3 * (GL_IMM_MAX_VERTS - 2)];
#define GL_ImmTexCoord2f(s,t) (st[nverts] = (s))
#define GL_ImmLMCoord2f(s,t) (lm[nverts] = (t))
#define GL_ImmVertex3f(x,y,z) (xy[nverts++] = (x))
#define R_SpanCell(liquid) 8
#define R_SetSpanCell(prog,v) (span = (v))
static int world_vao, world_ibo, brush_draws, brush_count;
static unsigned int world_index_data[] = {0,1,2, 3,4,5, 6,7,8, 6,8,9, 6,9,10};
static const unsigned int *brush_indices;
static void GL_ImmDrawBrush(const glprogram_t *prog, int vao, int ibo, int first, int count,
                            const unsigned int *indices)
{
    assert(vao && ibo);
    assert(span == ((prog == &gl_shader_alias || prog == &gl_shader_alias_oit) ? 8 : 0));
    program = prog;
    brush_indices = indices ? indices : world_index_data + first;
    brush_count = count;
    brush_draws++;
}
static void GL_ImmEnd(GLenum primitive, const glprogram_t *prog)
{
    assert(span == ((prog == &gl_shader_alias || prog == &gl_shader_alias_oit) ? 8 : 0));
    program = prog;
    mode = primitive;
}
'''

TEST = r'''
static void check_brush_runs(void)
{
    texture_t a = {.name="a"}, b = {.name="b"};
    mtexinfo_t ta = {&a}, tb = {&b};
    glpoly_t p = {.numverts=3}, q = {.numverts=5};
    msurface_t one = {.texinfo=&ta, .polys=&p}, two = {.texinfo=&ta, .polys=&q};
    msurface_t *faces[] = {&one, &two, &one};
    const int fan[] = {0,1,2, 5,6,7, 5,7,8, 5,8,9};
    for (int i = 0; i < 10; i++) {
        float *v = (i < 5 ? &p : &q)->verts[i % 5];
        v[0] = i; v[3] = 10+i; v[6] = 20+i;
    }
    assert(R_BrushRunLength(faces, 3) == 3);
    DrawGLPoly(faces, 2, true);
    assert(program == &gl_shader_world && mode == GL_TRIANGLES && nverts == 8 && imm_index_count == 12);
    for (int i = 0; i < imm_index_count; i++) {
        int j = imm_indices[i];
        assert(j < nverts && xy[j] == fan[i] && st[j] == 10+fan[i] && lm[j] == 20+fan[i]);
    }
    world_vao = world_ibo = 1;
    p.flags = q.flags = POLY_VBO_IDENTICAL;
    one.vbo_numtris = 1;
    two.vbo_firstindex = 6;
    two.vbo_numtris = 3;
    DrawGLPoly(faces, 2, true);
    assert(brush_draws == 1 && brush_count == 12 && program == &gl_shader_world);
    for (int i = 0; i < brush_count; ++i)
        assert(brush_indices[i] == (unsigned)(fan[i] + (i >= 3)));
    oit = 1;
    one.vbo_firstindex = 3;
    DrawGLPoly(faces, 2, false);
    assert(brush_draws == 2 && brush_count == 12 && program == &gl_shader_alias_oit && !span);
    assert(brush_indices == world_index_data + 3);
    q.flags = 0;
    DrawGLPoly(faces, 2, true);
    assert(brush_draws == 2 && nverts == 8 && imm_index_count == 12);
    /* A co-linear vertex stripped from just one face must not bring
     * the extra triangle back or split the draw. */
    q.numverts = 4;
    DrawGLPoly(faces, 2, true);
    assert(brush_draws == 2 && nverts == 7 && imm_index_count == 9 && program == &gl_shader_world_oit);
    oit = world_vao = world_ibo = 0;
    q.flags = POLY_VBO_IDENTICAL;
    q.numverts = 5;
    p.numverts = 4;
    assert(R_BrushRunLength(faces, 3) == 2);
    p.numverts = q.numverts = 3;
    DrawGLPoly(faces, 2, false);
    assert(mode == GL_TRIANGLES && nverts == 6 && !imm_index_count);
    p.numverts = q.numverts = 4;
    two.texinfo = &tb;
    assert(R_BrushRunLength(faces, 3) == 1);
    two.texinfo = &ta;
    two.flags = SURF_DRAWFENCE;
    assert(R_BrushRunLength(faces, 3) == 1);
    one.flags = SURF_DRAWFENCE;
    two.lightmaptexturenum = 1;
    assert(R_BrushRunLength(faces, 3) == 1);
    lm_atlas_texture = 5;
    assert(R_BrushRunLength(faces, 3) == 3);
    oit = 1;
    DrawGLPoly(faces, 2, false);
    assert(mode == GL_QUADS && program == &gl_shader_alias_oit && nverts == 8 && span == 0);
    assert(!imm_index_count);
    for (int i = 0; i < nverts; i++) assert(xy[i] == i + i/4);
    oit = lm_atlas_texture = 0;
    two.lightmaptexturenum = 0;
    two.flags |= SURF_UNDERWATER;
    assert(R_BrushRunLength(faces, 3) == 1);
    assert(R_BrushRunLength(faces+1, 2) == 1);
    two.flags = SURF_DRAWTURB | SURF_DRAWFENCE;
    assert(R_BrushRunLength(faces, 3) == 1);
    two.flags = SURF_DRAWSKY | SURF_DRAWFENCE;
    assert(R_BrushRunLength(faces, 3) == 1);
    DrawGLPoly(faces, 1, false);
    assert(mode == GL_POLYGON && program == &gl_shader_alias && nverts == 4 && span == 0);
}

/* Exercise the exact per-face draw plan, including the default opacity
 * that gl_rsurf used to select before calling the shared classifier. */
static void check_portal(float wateralpha)
{
    entity_t portal = {DRF_TRANSLUCENT, ENTALPHA_DEFAULT, NULL};
    brush_render_state_t state = h2_rs_brush_draw(portal.alpha, portal.drawflags,
        0, 0, 1, -1, r_wateralpha.value, 0, 0).state;
    assert(state.visible);
    /* Vanilla reads r_wateralpha here: 1.0 is opaque, anything below blends. */
    assert(state.alpha == wateralpha);
    /* The drawflag keeps it in the blend pass, exactly as vanilla's
     * glEnable(GL_BLEND) does; at alpha 1.0 that pass is a no-op. */
    assert(state.translucent);
    state = h2_rs_brush_draw(portal.alpha, portal.drawflags,
        0, 0, 1, 0.42f, r_wateralpha.value, 0, 0).state;
    assert(state.alpha == 0.42f && state.translucent);
    assert(h2_rs_translucent(3.0f, wateralpha) == 1.0f);
    assert(h2_rs_translucent(0.0f, wateralpha) == 0.0f);
    /* Without the flag the same expression yields 1.0 and stays opaque,
     * whatever the water slider says. */
    portal.drawflags = 0;
    state = h2_rs_brush_draw(portal.alpha, portal.drawflags,
        0, 0, 1, -1, r_wateralpha.value, 0, 0).state;
    assert(state.visible && !state.translucent && state.alpha == 1.0f);
}

static void check_liquid(const char *name, int contents, qboolean translucent, float alpha)
{
    texture_t t = {.content_class = contents};
    strcpy(t.name, name);
    t.translucent_turb = Mod_TranslucentTurb(&t);
    assert(t.translucent_turb == translucent);
    assert(R_LiquidAlpha(&t) == alpha);
}

/* Software reads the same policy through its own adapter. It differs from
 * GL in two places only: its loader-marked stock water (*lowlight, *rtex078)
 * follows Water Alpha even where no water leaf classified the texture, and
 * r_transwater 0 (software only) makes marked water opaque. */
static void check_soft_liquid(const char *name, int contents, float alpha)
{
    entity_t world = {0, ENTALPHA_DEFAULT, NULL};
    texture_t t = {.content_class = contents};
    mtexinfo_t info = {&t};
    msurface_t s = {.flags = SURF_DRAWTURB, .texinfo = &info};
    brush_render_state_t state;
    int coverage;
    strcpy(t.name, name);
    t.translucent_turb = Mod_TranslucentTurb(&t);
    if (t.translucent_turb)
        s.flags |= SURF_TRANSLUCENT;
    state = R_SoftwareBrushRenderState(&world, &s, &coverage);
    assert(state.visible && state.alpha == alpha);
    assert(coverage == R_WaterCoverage(alpha));
    assert(state.translucent == (coverage < 16));
    if (!t.translucent_turb || (r_transwater.integer &&
        (contents || Mod_HasWaterSubstring(&t))))
        assert(R_LiquidAlpha(&t) == alpha);
}

static void check_sprites(void)
{
    model_t model = {0};
    entity_t sprite = {0, ENTALPHA_DEFAULT, &model};
    mspriteframe_t embedded = {true}, replacement = {false};
    r_wateralpha.value = 0.33f;
    r_fx_alpha.value = gl_spritealpha.value = -1;
    assert(R_SpriteAlpha(&sprite, &embedded) == 1);
    sprite.drawflags = DRF_TRANSLUCENT;
    assert(R_SpriteAlpha(&sprite, &embedded) == 0.33f);
    gl_spritealpha.value = 90;
    assert(R_SpriteAlpha(&sprite, &embedded) == 90.0f / 255);
    assert(R_SpriteAlpha(&sprite, &replacement) == 0.33f);
    sprite.drawflags = 0;
    assert(R_SpriteAlpha(&sprite, &embedded) == 90.0f / 255);
    assert(R_SpriteAlpha(&sprite, &replacement) == 1);
    gl_spritealpha.value = 300;
    assert(R_SpriteAlpha(&sprite, &embedded) == 1);
    gl_spritealpha.value = 0;
    assert(R_SpriteAlpha(&sprite, &embedded) == 0);
    model.flags = EF_TRANSPARENT;
    assert(R_SpriteAlpha(&sprite, &embedded) == 127.0f / 255);
    r_fx_alpha.value = 0.7f;
    assert(R_SpriteAlpha(&sprite, &embedded) == 0.7f);
    sprite.alpha = 128;
    assert(R_SpriteAlpha(&sprite, &embedded) == 0.5f);
    sprite.alpha = 255;
    assert(R_SpriteAlpha(&sprite, &embedded) == 1);
    sprite.alpha = 1;
    assert(R_SpriteAlpha(&sprite, &embedded) == 0);
}

/* r_water_refract (#1304 W2): a refracting face leaves its translucent
 * texture's chain in the opaque phase, at the liquid's alpha, and the rest
 * of the chain stays translucent; an opaque liquid is never refracted, and
 * neither phase changes while the frame has no refraction. */
static void check_refraction(void)
{
    texture_t pool = {.name="*rtex078", .content_class=CONTENTS_WATER, .gl_texturenum=5};
    texture_t gold = {.name="*rtex346", .content_class=CONTENTS_WATER, .gl_texturenum=5};
    texture_t *tex[2] = {&pool, &gold};
    mtexinfo_t info = {&pool}, ginfo = {&gold};
    mplane_t level = {{0,0,1},0,2};
    glpoly_t poly = {.numverts=3, .verts={{1,0,0},{3,0,0},{1,2,0}}};
    msurface_t near = {.flags=SURF_DRAWTURB, .texinfo=&info, .plane=&level, .polys=&poly};
    msurface_t far = {.flags=SURF_DRAWTURB, .texinfo=&info, .texturechain=&near, .plane=&level, .polys=&poly};
    msurface_t gpool = {.flags=SURF_DRAWTURB, .texinfo=&ginfo, .plane=&level, .polys=&poly};
    qmodel_t world = {NULL, "pools", 0, NULL, 2, tex, 0, 0, {{0}}};
    mleaf_t here = {.contents=CONTENTS_EMPTY};

    pool.translucent_turb = Mod_TranslucentTurb(&pool);
    gold.translucent_turb = Mod_TranslucentTurb(&gold);
    cl.worldmodel = &world;
    r_viewleaf = &here;
    r_wateralpha.value = 0.4f;
    r_force_liquid_transparency.integer = 0;
    assert(R_LiquidDrawAlpha(&pool) == 0.4f && R_LiquidDrawAlpha(&gold) == 1);
    {
        /* Forced transparency counts too: an opaque-by-default slime pool
         * the force switch makes see-through can refract. */
        byte pvs = 1;
        texture_t slime = {.name="*slime", .content_class=CONTENTS_SLIME};
        here.compressed_vis = &pvs;
        r_slimealpha.value = 0;
        r_brush_alpha.value = 0;
        r_force_liquid_transparency.integer = 1;
        assert(R_LiquidDrawAlpha(&slime) == 0.4f);
        r_force_liquid_transparency.integer = 0;
        assert(R_LiquidDrawAlpha(&slime) == 1);
        here.compressed_vis = NULL;
    }

    /* No refraction this frame: the opaque phase leaves the pool alone. */
    refract_ready = 0;
    refract_face = &near;
    batches = emitted = refracted = 0;
    pool.texturechain = &far;
    gold.texturechain = &gpool;
    R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
    assert(emitted == 1 && last == &gpool && drawn == 1 && pool.texturechain == &far);
    R_DrawWaterSurfaces(WATER_PHASE_TRANSLUCENT);
    assert(emitted == 3 && !refracted && fabsf(drawn - 0.4f) < 1e-6f && !pool.texturechain);
    assert(batches == 2 && last == &near);

    for (oit = 0; oit <= 1; oit++) {
        /* The refracting face goes with the opaque liquids, the other
         * face of its texture waits for the translucent phase. */
        refract_ready = 1;
        emitted = refracted = 0;
        near.texturechain = NULL;
        far.texturechain = &near;
        pool.texturechain = &far;
        gold.texturechain = &gpool;
        R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
        assert(refracted == 1 && emitted == 2 && !refract_draw);
        assert(pool.texturechain == &far && !far.texturechain && !gold.texturechain);
        R_DrawWaterSurfaces(WATER_PHASE_TRANSLUCENT);
        assert(refracted == 1 && emitted == 3 && last == &far && fabsf(drawn - 0.4f) < 1e-6f);
        assert(!pool.texturechain);
    }
    oit = 0;

    /* Inside OIT the translucent phase never switches to the opaque state:
     * a refracting face still on the chain there (none should be) is drawn
     * translucent, not through the refraction. */
    refract_ready = 1;
    emitted = refracted = 0;
    near.texturechain = NULL;
    pool.texturechain = &near;
    oit = 1;
    R_DrawWaterSurfaces(WATER_PHASE_TRANSLUCENT);
    assert(emitted == 1 && !refracted && fabsf(drawn - 0.4f) < 1e-6f);
    oit = 0;

    /* The gold pool is opaque: even named as the refracting face it is
     * drawn as it always was, never through the refraction. */
    refract_face = &gpool;
    emitted = refracted = 0;
    gold.texturechain = &gpool;
    R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
    assert(emitted == 1 && !refracted && drawn == 1);

    /* Every face refracting: the chain empties in the opaque phase. */
    refract_face = &near;
    emitted = refracted = 0;
    near.texturechain = NULL;
    pool.texturechain = &near;
    R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
    assert(emitted == 1 && refracted == 1 && !pool.texturechain);
    R_DrawWaterSurfaces(WATER_PHASE_TRANSLUCENT);
    assert(emitted == 1);

    /* The mirror's and the passes' own WATER_PHASE_ALL never see a ready
     * refraction (R_WaterReflect_RefractReady), so ALL draws as before. */
    refract_ready = 0;
    emitted = refracted = 0;
    pool.texturechain = &near;
    R_DrawWaterSurfaces(WATER_PHASE_ALL);
    assert(emitted == 1 && !refracted && fabsf(drawn - 0.4f) < 1e-6f);
    refract_face = NULL;
}

static void check_leaf_marks(void)
{
    /* First and last bits of a word, a hidden word, then 11 bits and
     * set padding. Leave space for the padding so bad marks are observable. */
    byte pvs[] = {1, 0, 2, 0x80, 0, 4, 2, 0xfc};
    mleaf_t leaves[97] = {{0}};
    mnode_t root = {0}, visible = {.parent=&root}, hidden = {.parent=&root};
    qmodel_t world = {.numleafs=75, .leafs=leaves};
    cl.worldmodel = &world;
    r_oldviewleaf = NULL;
    r_viewleaf = leaves+1;
    r_viewleaf->compressed_vis = pvs;
    leaves[32].parent = &visible;
    leaves[64].parent = &hidden;
    R_MarkLeaves();
    for (int i = 0; i <= 96; i++)
        assert((leaves[i].visframe == r_visframecount) ==
               (i == 1 || i == 32 || i == 66 || i == 75));
    assert(visible.visframe == r_visframecount && root.visframe == r_visframecount);
    assert(hidden.visframe != r_visframecount);
    r_novis.integer = 1;
    R_MarkLeaves();
    for (int i = 0; i <= 96; i++)
        assert((leaves[i].visframe == r_visframecount) == (i >= 1 && i <= 75));
    assert(hidden.visframe == r_visframecount);
    r_novis.integer = 0;
    r_viewleaf = NULL;
    cl.worldmodel = NULL;
}

static void check_pools(void)
{
    byte pvs = 3, below = 3;
    mleaf_t leaves[4] = {{0}, {.contents=CONTENTS_EMPTY, .compressed_vis=&pvs},
        {.contents=CONTENTS_WATER, .compressed_vis=&below}, {.contents=CONTENTS_WATER}};
    mplane_t level = {{0,0,1},0,2}, divider = {{1,0,0},0,0};
    mnode_t lower = {.plane=&divider, .children={(mnode_t *)(leaves+2), (mnode_t *)(leaves+3)}};
    mnode_t root = {.plane=&level, .children={(mnode_t *)(leaves+1), &lower}};
    texture_t pool = {.name="*pool", .content_class=CONTENTS_WATER, .pending_bsp="pools"};
    texture_t *tex = &pool;
    mtexinfo_t info = {tex};
    glpoly_t right = {.numverts=3, .verts={{1,0,0},{3,0,0},{1,2,0}}};
    glpoly_t left = {.numverts=3, .verts={{-1,0,0},{-3,0,0},{-1,2,0}}};
    msurface_t hidden = {.flags=SURF_DRAWTURB, .texinfo=&info, .plane=&level, .polys=&left};
    msurface_t seen = {.flags=SURF_DRAWTURB, .texinfo=&info, .texturechain=&hidden, .plane=&level, .polys=&right};
    mnode_t nodes[2] = {{0}, root};
    qmodel_t world = {nodes, "pools", 3, leaves, 1, &tex, 0, 2, {{1}}};
    /* Start at the inline root, taking the back child on both splits. */
    vec3_t point = {0, 1, 0};
    assert(Mod_PointInLeaf(point, &world) == leaves+3);
    mplane_t slope = {{0.6f,0.8f,0},0.5f,4};
    lower.plane = &slope;
    assert(Mod_PointInLeaf(point, &world) == leaves+2);
    lower.plane = &divider;
    float lo = 0, hi = 0;
    point[2] = 1;
    assert(BSP_RainInEmpty(point, &world, &lo, &hi));
    point[2] = 0.5f;
    assert(BSP_RainInEmpty(point, &world, &lo, &hi));
    point[2] = 0;
    assert(!BSP_RainInEmpty(point, &world, &lo, &hi));
    assert(!BSP_RainInEmpty(point, &world, &lo, &hi));
    mplane_t incline = {{0,0.6f,0.8f},0.5f,5};
    nodes[1].plane = &incline;
    assert(BSP_RainInEmpty(point, &world, &lo, &hi));
    point[2] = -1;
    assert(!BSP_RainInEmpty(point, &world, &lo, &hi));
    nodes[1].plane = &level;
    cl.worldmodel = &world;
    r_viewleaf = leaves+1;
    R_MarkLeaves();
    r_wateralpha.value = 0.5f;
    r_brush_alpha.value = -1;
    pool.texturechain = &seen;
    R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
    assert(emitted == 2 && drawn == 1 && !pool.texturechain);
    r_force_liquid_transparency.integer = 1;
    for (oit = 0; oit <= 2; oit++) {
        emitted = 0;
        seen.texturechain = &hidden;
        pool.texturechain = &seen;
        R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
        assert(emitted == 1 && drawn == 1 && last == &hidden);
        keep = oit == 2;
        R_DrawWaterSurfaces(WATER_PHASE_TRANSLUCENT);
        assert(emitted == 2 && last == &seen && fabsf(drawn - 0.7f) < 1e-6f);
        if (keep) {
            keep = 0;
            R_DrawWaterSurfaces(WATER_PHASE_TRANSLUCENT);
            assert(emitted == 3 && last == &seen && fabsf(drawn - 0.7f) < 1e-6f);
        }
        assert(!pool.texturechain);
    }
    /* A stationary r_novis round-trip must invalidate cached pool visibility. */
    r_oldviewleaf = r_viewleaf;
    r_novis.integer = 1;
    R_MarkLeaves();
    assert(R_LiquidVisible(&hidden));
    r_novis.integer = 0;
    R_MarkLeaves();
    assert(!R_LiquidVisible(&hidden) && R_LiquidVisible(&seen));
    oit = 0;
    r_viewleaf = leaves+2;
    R_MarkLeaves();
    r_brush_alpha.value = 0;
    pool.texturechain = &seen;
    R_DrawWaterSurfaces(WATER_PHASE_ALL);
    assert(drawn == 0.5f && last == &seen);
    /* Same polygons, now a map with no cross-water visibility. */
    r_oldviewleaf = r_viewleaf;
    Mod_ClearVisCache();
    pvs = 1;
    r_viewleaf = leaves+1;
    R_MarkLeaves();
    emitted = 0;
    seen.texturechain = &hidden;
    pool.texturechain = &seen;
    R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
    assert(emitted == 2 && drawn == 1 && !pool.texturechain);
    r_viewleaf->compressed_vis = NULL;
    assert(R_ForcedLiquidAlpha(&pool) == 1);
    r_viewleaf->compressed_vis = &pvs;
    pool.content_class = 0;
    assert(R_ForcedLiquidAlpha(&pool) == 1);
    pool.content_class = CONTENTS_SLIME;
    assert(R_ForcedLiquidAlpha(&pool) == 0.5f);
    r_slimealpha.value = 1;
    assert(R_ForcedLiquidAlpha(&pool) == 1);
    pool.content_class = CONTENTS_LAVA;
    assert(R_ForcedLiquidAlpha(&pool) == 0.5f);
    r_lavaalpha.value = 0.6f;
    assert(R_ForcedLiquidAlpha(&pool) == 1);
}

static void check_vis_rows(void)
{
    qmodel_t world = {.numleafs = 48};
    byte mixed[] = {0x81, 0, 2, 0x42, 0, 255};
    byte want[] = {0x81, 0, 0, 0x42, 0};
    byte *row = Mod_DecompressVis(NULL, &world);
    assert(row[0] == 255 && row[5] == 255);
    world.numleafs = 33;
    row = Mod_DecompressVis(mixed, &world);
    assert(!memcmp(row, want, sizeof(want)));
    byte guarded[6] = {0, 0, 0, 0, 0, 255};
    Mod_ExpandVis(mixed, guarded, 5);
    assert(guarded[5] == 255); /* oversized final run stops at the partial byte */

    /* The same visibility offset can name differently sized submodel rows. */
    byte literal[] = {1, 2, 3, 4, 5, 6};
    assert(!memcmp(Mod_DecompressVis(literal, &world), literal, 5));
    world.numleafs = 48;
    assert(!memcmp(Mod_DecompressVis(literal, &world), literal, 6));
    assert(Mod_DecompressVis(NULL, &world)[5] == 255);
    world.numleafs = 33;
    assert(!memcmp(Mod_DecompressVis(mixed, &world), want, sizeof(want)));

    /* A map reload can put new data at the previous hunk address. */
    Mod_ClearVisCache();
    mixed[0] = 0x40;
    assert(Mod_DecompressVis(mixed, &world)[0] == 0x40);
    world.numleafs = MAX_MAP_LEAFS;
    row = Mod_DecompressVis(NULL, &world);
    assert(row[(MAX_MAP_LEAFS + 7) / 8 - 1] == 255);
    assert(row[(MAX_MAP_LEAFS + 31) / 8 - 1] == 0);
    Mod_ClearVisCache();
}

int main(void)
{
    check_brush_runs();
    check_vis_rows();
    entity_t portal = {DRF_TRANSLUCENT, ENTALPHA_DEFAULT, NULL};
    brush_render_state_t state;
    int coverage;
    const float water_values[] = {1.0f, 0.5f, 0.33f};
    unsigned i;
    texture_t regular = {.name="rtex412"};
    mtexinfo_t texinfo = {&regular};
    msurface_t surface = {.texinfo=&texinfo};
    check_sprites();
    check_leaf_marks();
    check_pools();
    check_refraction();

    r_lavaalpha.value = 0.8f;
    r_slimealpha.value = 0.6f;
    r_telealpha.value = 0.3f;
    r_turbalpha.value = 1.0f;
    r_brush_alpha.value = -1;
    r_transwater.integer = 1;

    /* A surface can request blending without an entity drawflag. */
    {
        entity_t wall = {0, ENTALPHA_DEFAULT, NULL};
        surface.flags = SURF_TRANSLUCENT;
        state = R_SoftwareBrushRenderState(&wall, &surface, &coverage);
        assert(state.visible && state.translucent && coverage == -1);
        r_brush_alpha.value = 0;
        state = R_SoftwareBrushRenderState(&wall, &surface, &coverage);
        assert(!state.visible && coverage == 0);
        r_brush_alpha.value = 1;
        state = R_SoftwareBrushRenderState(&wall, &surface, &coverage);
        assert(state.visible && !state.translucent && coverage == 16);
        wall.alpha = 128;
        state = R_SoftwareBrushRenderState(&wall, &surface, &coverage);
        assert(state.visible && state.translucent && coverage == 8);
        r_brush_alpha.value = -1;
        surface.flags = 0;
    }

    for (i = 0; i < sizeof(water_values)/sizeof(water_values[0]); i++)
    {
        r_wateralpha.value = water_values[i];
        check_portal(water_values[i]);

        /* The stock prefixes and mod substrings both read r_wateralpha. */
        check_liquid("*lowlight", CONTENTS_WATER, 1, r_wateralpha.value);
        check_liquid("*rtex078", CONTENTS_WATER, 1, r_wateralpha.value);
        check_liquid("*coldwater", CONTENTS_WATER, 1, r_wateralpha.value);
        check_liquid("*icewall", CONTENTS_WATER, 1, r_wateralpha.value);
        check_liquid("*blueglass", CONTENTS_WATER, 1, r_wateralpha.value);
        /* Not allowlisted -> opaque even in a water volume.  This is the
         * Castle gold pool, and it is also why *tele is not special here:
         * vanilla has no teleport contents and no r_telealpha. */
        check_liquid("*rtex346", CONTENTS_WATER, 0, 1.0f);
        check_liquid("*teleport", CONTENTS_WATER, 0, 1.0f);
        check_liquid("*telewater", CONTENTS_WATER, 1, r_wateralpha.value);
        /* Lava and slime contents stay authoritative for a water-named tex. */
        check_liquid("*water", CONTENTS_LAVA, 1, 0.8f);
        check_liquid("*lava", CONTENTS_WATER, 0, 1.0f);

        /* Software's regular palette pass is independent of the water slider. */
        surface.flags = 0;
        state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
        assert(state.visible && state.translucent && coverage < 0);
        /* A liquid's own bit decides there, and a non-allowlisted liquid
         * stays opaque. */
        surface.flags = SURF_DRAWTURB;
        state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
        assert(state.visible && !state.translucent && state.alpha == 1.0f);
        surface.flags |= SURF_TRANSLUCENT;
        state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
        assert(state.visible && state.alpha == r_wateralpha.value);
        assert(state.translucent == (r_wateralpha.value < 1.0f));
    }
    r_wateralpha.value = -1;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.visible && state.translucent && state.alpha == 0.1f);
    r_transwater.integer = 0;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.visible && !state.translucent && state.alpha == 1.0f);
    portal.alpha = 128;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.visible && state.translucent && state.alpha == 0.5f);
    r_transwater.integer = 1;
    r_wateralpha.value = 0.33f;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.visible && state.translucent && state.alpha == 0.165f);
    assert(coverage == R_WaterCoverage(0.165f));
    r_transwater.integer = 0;
    r_wateralpha.value = -1;
    portal.alpha = ENTALPHA_DEFAULT;

    /* Name fallback still runs where content_class is 0 (brush submodels and
     * illusionary turb brushes in empty/solid space). */
    r_wateralpha.value = 0.33f;
    check_liquid("*lowlight", 0, 1, 1.0f);
    check_liquid("*coldwater", 0, 1, r_wateralpha.value);
    check_liquid("*COLDWATER", 0, 0, 1.0f);
    check_liquid("*teleport", 0, 0, 0.3f);
    check_liquid("*tele", 0, 0, 0.3f);
    r_telealpha.value = 0.0f;
    check_liquid("*teleport", 0, 0, 0.7f);
    r_telealpha.value = -1.0f;
    check_liquid("*teleport", 0, 0, 0.7f);
    r_telealpha.value = 0.01f;
    check_liquid("*teleport", 0, 0, 0.1f);
    r_telealpha.value = 2.0f;
    check_liquid("*teleport", 0, 0, 1.0f);

    /* Every liquid cvar reaches the 8bpp adapter, contents first. */
    r_transwater.integer = 1;
    r_wateralpha.value = 0.5f;
    r_lavaalpha.value = 0.8f;
    r_slimealpha.value = 0.6f;
    r_telealpha.value = 0.3f;
    r_turbalpha.value = 0.4f;
    check_soft_liquid("*rtex078", CONTENTS_WATER, 0.5f);
    check_soft_liquid("*rtex346", CONTENTS_WATER, 1.0f);
    check_soft_liquid("*rtex078", CONTENTS_LAVA, 0.8f);
    check_soft_liquid("*lava1", CONTENTS_SLIME, 0.6f);
    check_soft_liquid("*rtex346", CONTENTS_LAVA, 0.8f);
    check_soft_liquid("*rtex400", CONTENTS_SLIME, 0.6f);
    check_soft_liquid("*lava1", 0, 0.8f);
    check_soft_liquid("*SLIME2", 0, 0.6f);
    check_soft_liquid("*teleport", 0, 0.3f);
    check_soft_liquid("*rtex346", 0, 0.4f);
    check_soft_liquid("*lowlight", 0, 0.5f);
    check_soft_liquid("*coldwater", 0, 0.5f);
    r_transwater.integer = 0;
    check_soft_liquid("*lowlight", CONTENTS_WATER, 1.0f);
    check_soft_liquid("*lava1", CONTENTS_LAVA, 0.8f);
    r_transwater.integer = 1;
    /* Zero is the opaque default for lava and slime, 70% for teleporters. */
    r_lavaalpha.value = r_slimealpha.value = r_telealpha.value = 0;
    r_turbalpha.value = 1;
    check_soft_liquid("*lava1", CONTENTS_LAVA, 1.0f);
    check_soft_liquid("*slime", CONTENTS_SLIME, 1.0f);
    check_soft_liquid("*lava1", 0, 1.0f);
    check_soft_liquid("*teleport", 0, 0.7f);
    check_soft_liquid("*rtex346", 0, 1.0f);
    r_lavaalpha.value = 0.01f;
    check_soft_liquid("*lava1", 0, 0.1f);
    r_lavaalpha.value = 2;
    check_soft_liquid("*lava1", 0, 1.0f);
    r_lavaalpha.value = 0;

    /* Entity fades scale liquid opacity but replace regular and cutout defaults. */
    for (i = BRUSH_SURFACE_REGULAR; i <= BRUSH_SURFACE_CUTOUT; i++)
    {
        const float full = i == BRUSH_SURFACE_LIQUID ? 0.33f : 1.0f;
        portal.alpha = 1;
        state = R_BrushEntityRenderState(&portal, i, 0.33f);
        assert(state.has_explicit_alpha && !state.visible && state.alpha == 0.0f);
        portal.alpha = 128;
        state = R_BrushEntityRenderState(&portal, i, 0.33f);
        assert(state.visible && state.translucent && state.alpha == 0.5f * full);
        portal.alpha = 255;
        state = R_BrushEntityRenderState(&portal, i, 0.33f);
        assert(state.visible && state.alpha == full);
        if (i == BRUSH_SURFACE_LIQUID)
            assert(state.translucent);
    }

    /* Cutouts keep their hole semantics and stay opaque by default. */
    portal.alpha = ENTALPHA_DEFAULT;
    strcpy(regular.name, "{fence");
    r_brush_alpha.value = 0;
    surface.flags = 0;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.cutout && !state.translucent && state.alpha == 1.0f);
    portal.alpha = 128;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.cutout && state.translucent && state.alpha == 0.5f);
    assert(coverage == 8);
    portal.alpha = 2;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.cutout && !state.visible && coverage == 0);
    portal.alpha = 255;
    state = R_SoftwareBrushRenderState(&portal, &surface, &coverage);
    assert(state.cutout && state.visible && !state.translucent && coverage == 16);

    puts("PASS: brush, sprite and liquid alpha, mixed PVS, OIT passes and palette path");
    return 0;
}
'''


def main():
    gl_rmain = (ROOT / "engine/hexen2/gl_rmain.c").read_text()
    # Vanilla's default.  A default of 1 is what made the portals opaque out
    # of the box; this is the whole of #250's fix.
    assert re.search(r'cvar_t\s+r_wateralpha\s*=\s*\{"r_wateralpha",\s*"0\.33",\s*CVAR_ARCHIVE\};', gl_rmain), \
        "r_wateralpha must default to vanilla's 0.33"

    menu = (ROOT / "engine/hexen2/menu.c").read_text()
    # The row must be able to represent the default, or the slider would snap
    # 0.33 up to its old 0.7 floor on the first keypress.
    case = menu[menu.index("case REND_WATERALPHA:"):]
    case = case[:case.index("case REND_WATERWARP:")]
    assert "0.1f" in case and "0.7f" not in case, "Water Alpha row must reach 0.1"
    assert re.search(r'\{ REND_WATERALPHA,\s*"r_wateralpha",\s*0\.0f,\s*1\.0f,\s*0\.1f,\s*1\.0f,',
                     menu), "Water Alpha slider range must include 0.33"

    liquid = function("engine/hexen2/gl_rsurf.c", "static float R_LiquidAlpha (const texture_t *t)\n{")
    soft = (ROOT / "engine/hexen2/r_main.c").read_text()
    start = soft.index("brush_render_state_t R_SoftwareBrushRenderState")
    # First unindented closing brace ends this top-level function; unlike a
    # naive brace counter, this isn't confused by the '{' texture-name literal.
    soft_adapter = soft[start:soft.index("\n}", start) + 2]

    source = PRELUDE + function("engine/h2shared/gl_vbo.c", "void GL_ImmBegin (") + \
        function("engine/h2shared/gl_vbo.c", "void GL_ImmFan (") + \
        function("engine/hexen2/gl_rmain.c", "static float R_SpriteAlpha") + "".join(
        function("engine/h2shared/gl_model.c", sig) for sig in
        ("mleaf_t *Mod_PointInLeaf", "byte *Mod_LeafPVS")
    ) + '\n#include "r_markleaves.inc"\n' + liquid + "".join(
        function("engine/hexen2/gl_rsurf.c", sig) for sig in
        ("static inline void R_BrushVertex", "static qboolean R_DrawBrushIndexed (msurface_t *const *faces, int count, const glprogram_t *prog)\n{",
         "static void DrawGLPoly (", "static int R_BrushRunLength",
         "static float R_ForcedLiquidAlpha", "static qboolean R_LiquidVisible",
         "static void R_OpaqueWaterState", "static void R_DrawBlockedLiquids",
         "float R_LiquidDrawAlpha", "static void R_DrawRefractingLiquids", "void R_DrawWaterSurfaces")
    ) + function(
        "engine/hexen2/gl_rsurf.c", "brush_render_state_t R_BrushEntityRenderState"
    ) + "\n#define WEBSOFT\n" + "".join(
        function("engine/h2shared/soft_web.h", "static inline int " + name)
        for name in ("Stipple_Threshold", "R_WaterCoverage")
    ) + soft_adapter + TEST
    with tempfile.TemporaryDirectory(prefix="brush-alpha-") as tmp:
        cfile = Path(tmp) / "brush_alpha.c"
        binary = Path(tmp) / "brush_alpha"
        cfile.write_text(source)
        subprocess.run(["cargo", "build", "--manifest-path", str(ROOT / "engine/rust/Cargo.toml"),
                        "--offline", "--release", "--features", "render_vis,render_state",
                        "--target-dir", tmp], check=True)
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-Wno-misleading-indentation", "-I" + str(ROOT / "engine/h2shared"),
            "-I" + str(ROOT / "engine/hexen2"), "-I" + str(ROOT / "common"), str(cfile),
            str(Path(tmp) / "release/libengine_rs.a"), "-Wl,--gc-sections", "-lm", "-o", str(binary)
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()

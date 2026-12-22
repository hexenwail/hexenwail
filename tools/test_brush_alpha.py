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
typedef struct glpoly_s { struct glpoly_s *next; int numverts; vec3_t verts[3]; } glpoly_t;
struct msurface_s {
    int flags; mtexinfo_t *texinfo; msurface_t *texturechain;
    mplane_t *plane; glpoly_t *polys; int liquid_visframe;
};

/* Two pools under one room. Use the real point lookup and PVS decoder,
 * with one bit for the room and one per pool. */
typedef struct node_s {
    int contents, visframe;
    struct node_s *parent, *children[2];
    mplane_t *plane;
    byte *compressed_vis;
    msurface_t **firstmarksurface; int nummarksurfaces;
} mnode_t, mleaf_t;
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
static void EmitWaterPolys(msurface_t *s)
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
    last = s;
    drawn = alpha;
    emitted++;
}
'''

TEST = r'''
/* The GL path hands the regular-surface default in from r_wateralpha.  Assert
 * the classifier passes it through untouched: vanilla's coupling is the
 * caller's, and this is the rule that made demo1's portals opaque at 1. */
static void check_portal(float wateralpha)
{
    entity_t portal = {DRF_TRANSLUCENT, ENTALPHA_DEFAULT, NULL};
    brush_render_state_t state = R_BrushEntityRenderState(&portal, BRUSH_SURFACE_REGULAR,
        R_TranslucentAlpha(-1.0f));
    assert(state.visible);
    /* Vanilla reads r_wateralpha here: 1.0 is opaque, anything below blends. */
    assert(state.alpha == wateralpha);
    /* The drawflag keeps it in the blend pass, exactly as vanilla's
     * glEnable(GL_BLEND) does; at alpha 1.0 that pass is a no-op. */
    assert(state.translucent);
    state = R_BrushEntityRenderState(&portal, BRUSH_SURFACE_REGULAR, R_TranslucentAlpha(0.42f));
    assert(state.alpha == 0.42f && state.translucent);
    assert(R_TranslucentAlpha(3.0f) == 1.0f);
    assert(R_TranslucentAlpha(0.0f) == 0.0f);
    /* Without the flag the same expression yields 1.0 and stays opaque,
     * whatever the water slider says. */
    portal.drawflags = 0;
    state = R_BrushEntityRenderState(&portal, BRUSH_SURFACE_REGULAR,
        (portal.drawflags & DRF_TRANSLUCENT) ? wateralpha : 1.0f);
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
    glpoly_t poly = {NULL, 3, {{1,0,0},{3,0,0},{1,2,0}}};
    msurface_t near = {SURF_DRAWTURB, &info, NULL, &level, &poly, 0};
    msurface_t far = {SURF_DRAWTURB, &info, &near, &level, &poly, 0};
    msurface_t gpool = {SURF_DRAWTURB, &ginfo, NULL, &level, &poly, 0};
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
    emitted = refracted = 0;
    pool.texturechain = &far;
    gold.texturechain = &gpool;
    R_DrawWaterSurfaces(WATER_PHASE_OPAQUE);
    assert(emitted == 1 && last == &gpool && drawn == 1 && pool.texturechain == &far);
    R_DrawWaterSurfaces(WATER_PHASE_TRANSLUCENT);
    assert(emitted == 3 && !refracted && fabsf(drawn - 0.4f) < 1e-6f && !pool.texturechain);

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
    mnode_t lower = {.plane=&divider, .children={leaves+2, leaves+3}};
    mnode_t root = {.plane=&level, .children={leaves+1, &lower}};
    texture_t pool = {.name="*pool", .content_class=CONTENTS_WATER, .pending_bsp="pools"};
    texture_t *tex = &pool;
    mtexinfo_t info = {tex};
    glpoly_t right = {NULL, 3, {{1,0,0},{3,0,0},{1,2,0}}};
    glpoly_t left = {NULL, 3, {{-1,0,0},{-3,0,0},{-1,2,0}}};
    msurface_t hidden = {SURF_DRAWTURB, &info, NULL, &level, &left, 0};
    msurface_t seen = {SURF_DRAWTURB, &info, &hidden, &level, &right, 0};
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

    # No *tele carve-out ahead of the content switch: vanilla's allowlist
    # decides, and *tele is not on it. GL and software share the policy.
    liquid = function("engine/hexen2/gl_rsurf.c", "static float R_LiquidAlpha (const texture_t *t)\n{")
    policy = function("engine/h2shared/bsp_liquid.h", "static inline float Mod_LiquidAlpha")
    assert "Mod_LiquidAlpha (" in liquid, "GL must use the shared liquid policy"
    assert '"*tele"' not in policy, "no *tele exception may precede the content switch"
    assert policy.index("switch (t->content_class)") < policy.index('"tele"'), \
        "the unclassified fallback keeps r_telealpha, after the contents"

    # Both loaders must classify liquid textures once, after the leafs (lump
    # or external .vis) and marksurfaces exist. Without the call every
    # liquid falls back to its name, and *rtex346 follows r_turbalpha.
    for loader in ("engine/h2shared/model.c", "engine/h2shared/gl_model.c"):
        text = (ROOT / loader).read_text()
        call = "\tMod_ClassifyLiquidTextures (loadmodel);"
        assert text.count(call) == 1, f"{loader} must classify liquids exactly once"
        at = text.index(call)
        for prior in ("Mod_LoadMarksurfaces (&header->lumps[LUMP_MARKSURFACES]",
                      "Mod_LoadLeafsExternal (fvis);",
                      "Mod_LoadLeafs (&header->lumps[LUMP_LEAFS]"):
            assert 0 <= text.find(prior) < at, f"{loader}: classify after {prior}"

    main_source = (ROOT / "engine/hexen2/gl_rmain.c").read_text()
    assert main_source.count("R_BrushEntityRenderState(e,") >= 3
    soft = (ROOT / "engine/hexen2/r_main.c").read_text()
    start = soft.index("brush_render_state_t R_SoftwareBrushRenderState")
    # First unindented closing brace ends this top-level function; unlike a
    # naive brace counter, this isn't confused by the '{' texture-name literal.
    soft_adapter = soft[start:soft.index("\n}", start) + 2]

    source = PRELUDE + function(
        "engine/h2shared/glquake.h", "static inline float R_TranslucentAlpha"
    ) + function("engine/hexen2/gl_rmain.c", "static float R_SpriteAlpha") + "".join(
        function("engine/h2shared/gl_model.c", sig) for sig in
        ("mleaf_t *Mod_PointInLeaf", "byte *Mod_LeafPVS")
    ) + function("engine/hexen2/r_markleaves.inc", "static void R_MarkLeaves") + liquid + "".join(
        function("engine/hexen2/gl_rsurf.c", sig) for sig in
        ("static float R_ForcedLiquidAlpha", "static qboolean R_LiquidVisible",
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
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-Wno-misleading-indentation", "-I" + str(ROOT / "engine/h2shared"),
            "-I" + str(ROOT / "common"), str(cfile), "-o", str(binary)
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()

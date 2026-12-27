/* SPDX-License-Identifier: GPL-2.0-or-later
 * Record only the pre-port decisions. Use the GL and software input
 * layouts, without any dependency on an initialized engine or display. */
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "../../engine/h2shared/brush_render_state.h"
#include "../../common/bspfile.h"
#define q_strncasecmp strncasecmp
#define q_min(a,b) ((a) < (b) ? (a) : (b))
#define DRF_TRANSLUCENT 128
#define EF_TRANSPARENT (1 << 12)
#define EF_HOLEY (1 << 14)
#define EF_SPECIAL_TRANS (1 << 15)
#define ENTALPHA_DEFAULT 0
#define ENTALPHA_ZERO 1
#define ENTALPHA_OPAQUE(a) ((byte)((a)-1) >= 254)
#define ENTALPHA_DECODE(a) ((a) == ENTALPHA_DEFAULT ? 1.0f : ((float)(a)-1)/254)
#define SURF_DRAWTURB 0x10
#define SURF_TRANSLUCENT 0x80
#define SURF_DRAWSKY 4
#define SURF_DRAWTILED 0x20
#define SURF_DRAWBACKGROUND 0x40
#define SURF_DRAWBLACK 0x100

typedef float vec3_t[3];
typedef struct { int flags, skin_soft_alpha, type; } model_t;
typedef struct { byte alpha; int drawflags; model_t *model; vec3_t origin; } entity_t;
typedef struct { int indexed; } mspriteframe_t;
typedef struct { char name[16]; int content_class, translucent_turb; } texture_t;
typedef struct { texture_t *texture; } mtexinfo_t;
typedef struct { int flags; mtexinfo_t *texinfo; } msurface_t;
typedef struct { int contents, nummarksurfaces; msurface_t **firstmarksurface; byte *compressed_vis; } mleaf_t;
typedef struct { int numleafs; mleaf_t *leafs; } qmodel_t;
#include "../../engine/h2shared/bsp_liquid.h"
static mleaf_t leaf, *r_viewleaf = &leaf;
static struct { float value; int integer; } r_wateralpha, r_lavaalpha, r_slimealpha,
    r_telealpha, r_turbalpha, r_brush_alpha, r_model_alpha, r_fx_alpha,
    r_force_liquid_transparency, gl_spritealpha, r_alphatocoverage, r_transwater;
static int oit, blend, blend_func, no_cull, coverage;
static float model_constant_alpha, threshold, force_opaque;
static const char *branch_taken;
#define OIT_InPass() oit
#define R_SetBlend(v) (blend = (v))
#define R_SetBlendFunc(src,dst) (blend_func = 1)
#define R_SetCull(v) (no_cull = !(v))
#define R_SetAlphaToCoverage(v) (coverage = (v))
#define GL_SetAlphaThreshold(v) (threshold = (v))
#define GL_SetForceOpaqueAlpha(v) (force_opaque = (v))
#define Mod_LiquidAlpha OriginalLiquidAlpha
#include "original_alpha.inc"
#undef Mod_LiquidAlpha
static vec3_t r_origin;
enum { mod_alias = 2 };
#define VectorSubtract(a,b,d) do { for (int k=0;k<3;k++) (d)[k]=(a)[k]-(b)[k]; } while (0)
#define DotProduct(a,b) ((a)[0]*(b)[0] + (a)[1]*(b)[1] + (a)[2]*(b)[2])
#define MAX_VISEDICTS 511
#define vec_t float
#define R_AlphaSortRadix OriginalSort
#define sortedent_s original_s
#define sortedent_t original_t
#include "original_sort.inc"
#undef R_AlphaSortRadix
#undef sortedent_s
#undef sortedent_t

static uint64_t digest = UINT64_C(14695981039346656037);
static void word(uint32_t v) { digest = (digest ^ v) * UINT64_C(1099511628211); }
static void scalar(float v) { uint32_t u; memcpy(&u,&v,sizeof u); word(u); }
static void brush(brush_render_state_t s)
{
    word(s.has_explicit_alpha); word(s.visible); word(s.translucent); word(s.cutout); scalar(s.alpha);
}
static void checkpoint(const char *kind)
{
    printf("%s %016llx\n", kind, (unsigned long long)digest);
    digest = UINT64_C(14695981039346656037);
}
static void order(void)
{
    original_t old[MAX_VISEDICTS];
    entity_t entities[MAX_VISEDICTS] = {0};
    unsigned random = 1;
    r_origin[1] = -17.25f;
    for (int n = 0; n <= MAX_VISEDICTS; n += n < 65 ? 1 : 17)
    for (int shape = 0; shape < 5; shape++) {
        for (int j = 0; j < n; j++) {
            random = random * 1664525u + 1013904223u;
            entities[j].origin[0] = shape == 0 ? n-j : shape == 1 ? j :
                shape == 2 ? random%7 : shape == 3 ? 1 : (int)random/85.0f;
            entities[j].origin[2] = shape == 4 ? j%23 : 0;
            old[j].ent = entities+j;
            old[j].len = -1;
        }
        OriginalSort(old, n);
        for (int j=0; j<n; j++) {
            word(old[j].ent - entities);
            scalar(old[j].len);
        }
    }
    checkpoint("order");
}

static const float options[] = {-1, 0, 0.001f, 0.03125f, 0.33f, 0.5f, 0.99f, 1, 3, 90.9f, 256};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void brushes(void)
{
    static const char names[][16] = {"*water", "*lowlight", "*rtex346", "*LaVa", "*sliMe",
        "*tele", "*ice", "*glass", "*unclassifiedabc", "{fence", "stone"};
    const int contents[] = {0, CONTENTS_WATER, CONTENTS_LAVA, CONTENTS_SLIME};
    const int flags[] = {0, SURF_DRAWTURB, SURF_TRANSLUCENT, SURF_DRAWTURB | SURF_TRANSLUCENT,
        SURF_DRAWSKY, SURF_DRAWBLACK, SURF_DRAWBACKGROUND, SURF_DRAWTILED};
    const byte alpha[] = {0, 1, 2, 9, 128, 254, 255};
    byte pvs = 1;
    for (size_t n = 0; n < COUNT(names); n++)
    for (size_t c = 0; c < COUNT(contents); c++)
    for (size_t i = 0; i < COUNT(options); i++) {
        texture_t texture = {.content_class = contents[c]};
        memcpy(texture.name, names[n], sizeof(texture.name));
        texture.translucent_turb = Mod_TranslucentTurb(&texture);
        mtexinfo_t texinfo = {&texture};
        r_wateralpha.value = options[i];
        r_lavaalpha.value = options[(i+2)%COUNT(options)];
        r_slimealpha.value = options[(i+4)%COUNT(options)];
        r_telealpha.value = options[(i+5)%COUNT(options)];
        r_turbalpha.value = options[(i+6)%COUNT(options)];
        r_brush_alpha.value = options[(i+1)%COUNT(options)];
        scalar(R_LiquidAlpha(&texture));
        for (int k = 0; k < 4; k++) {
            leaf.compressed_vis = (k & 1) ? &pvs : NULL;
            r_force_liquid_transparency.integer = k & 2;
            scalar(R_ForcedLiquidAlpha(&texture));
        }
        for (size_t f = 0; f < COUNT(flags); f++)
        for (size_t j = 0; j < COUNT(alpha); j++)
        for (int draw = 0; draw <= DRF_TRANSLUCENT; draw += DRF_TRANSLUCENT) {
            msurface_t surface = {flags[f], &texinfo};
            entity_t e = {alpha[j], draw, NULL};
            int coverage;
            r_transwater.integer = j & 1;
            brush(R_SoftwareBrushRenderState(&e, &surface, &coverage));
            word(coverage);
            int turb = flags[f] & SURF_DRAWTURB, fence = texture.name[0] == '{';
            brush_surface_kind_t kind = turb ? BRUSH_SURFACE_LIQUID : fence ? BRUSH_SURFACE_CUTOUT : BRUSH_SURFACE_REGULAR;
            float material = turb ? R_LiquidAlpha(&texture) : (!fence && draw) ? R_TranslucentAlpha(r_brush_alpha.value) : 1;
            brush_render_state_t old = R_BrushEntityRenderState(&e, kind, material);
            brush(old);
            scalar(R_BrushFenceThreshold(&old));
        }
        checkpoint("brush");
    }
}

static void models(void)
{
    for (int a = 0; a <= 255; a++)
    for (int bits = 0; bits < 256; bits++) {
        model_t model = {(bits & 1 ? EF_SPECIAL_TRANS : 0) | (bits & 2 ? EF_TRANSPARENT : 0) |
            (bits & 4 ? EF_HOLEY : 0), bits & 8, mod_alias};
        entity_t e = {a, bits & DRF_TRANSLUCENT, &model};
        mspriteframe_t frame = {bits & 16};
        oit = !!(bits & 32);
        r_alphatocoverage.integer = bits & 64;
        r_model_alpha.value = options[(bits+a)%COUNT(options)];
        r_wateralpha.value = options[bits%COUNT(options)];
        r_fx_alpha.value = options[(bits+2*a)%COUNT(options)];
        gl_spritealpha.value = options[(bits+3*a)%COUNT(options)];
        word(GL_WaterAlphaByte());
        word(R_AliasCoverage(&e));
        scalar(R_SpriteAlpha(&e,&frame));
        scalar(Soft_SpriteAlpha(&e));
        word(R_SpriteCoverage(Soft_SpriteAlpha(&e)));
        blend = -1;
        threshold = -1;
        blend_func = no_cull = coverage = 0;
        original_alias(&e);
        for (const char *s=branch_taken; *s; s++) word(*s);
        scalar(model_constant_alpha); word(blend); word(blend_func); word(no_cull);
        scalar(threshold); word(coverage); scalar(force_opaque);
        if (bits == 255) checkpoint("models");
    }
    model_t model = {.flags=EF_TRANSPARENT};
    entity_t e = {.model=&model};
    mspriteframe_t frame = {1};
    r_fx_alpha.value = -1;
    gl_spritealpha.value = 1;
    scalar(R_SpriteAlpha(&e,&frame));
    checkpoint("indexed");
}

int main(void)
{
    order();
    brushes();
    models();
    for (int i = -1; i <= 1025; i++) {
        float a = i/1024.0f;
        word(Stipple_Threshold(a));
        word(R_WaterCoverage(a));
    }
    const float distances[] = {-1, 0, 0.99f, 1, 10, NAN, INFINITY};
    for (size_t i = 0; i < COUNT(distances); i++)
        word(R_SoftSpritesEnabled(1, distances[i]));
    checkpoint("coverage");
    return ferror(stdout);
}

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Original renderer decisions versus Rust. Use the GL and software input
 * layouts, without any dependency on an initialized engine or display. */
#include <assert.h>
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
static entity_t cl_entities[2];
static struct { entity_t viewent; int viewentity; } cl;
static struct { float value; } r_entdist;
enum { mod_alias = 2 };
#define qmodel_t model_t
#define R_IsMenuPanel(e) ((e) == &cl_entities[1])
#define VectorSubtract(a,b,d) do { for (int k=0;k<3;k++) (d)[k]=(a)[k]-(b)[k]; } while (0)
#define DotProduct(a,b) ((a)[0]*(b)[0] + (a)[1]*(b)[1] + (a)[2]*(b)[2])
#include "eligible.inc"
#undef qmodel_t

#define MAX_VISEDICTS 511
#define vec_t float
#define R_AlphaSortRadix OriginalSort
#define sortedent_s original_s
#define sortedent_t original_t
#include "original_sort.inc"
#undef R_AlphaSortRadix
#undef sortedent_s
#undef sortedent_t
#include "../../engine/hexen2/r_alphasort.inc"

static void order(void)
{
    original_t old[MAX_VISEDICTS];
    sortedent_t next[MAX_VISEDICTS];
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
            old[j].ent = next[j].ent = entities+j;
            old[j].len = next[j].len = -1;
        }
        OriginalSort(old, n);
        R_AlphaSortRadix(next, n);
        for (int j = 0; j < n; j++)
            assert(old[j].ent == next[j].ent && old[j].len == next[j].len);
    }
    for (int mask = 0; mask < 256; mask++)
    for (int oit_pass = 0; oit_pass < 2; oit_pass++) {
        int expected = 0, actual = 0;
        for (int j = 0; j <= 8; j++) {
            int sprite = (mask >> j) & 1;
            int toggle = !oit_pass && (sprite == expected);
            assert(h2_rs_trans_depth(&actual, sprite, oit_pass) == toggle);
            if (toggle) expected = !sprite;
            assert(actual == expected);
        }
        assert(h2_rs_sort_enabled(mask, mask&4, mask&8) == (mask > 1 && (mask&4) && !(mask&8)));
    }
}

static void compare(brush_render_state_t a, brush_render_state_t b)
{
    assert(a.has_explicit_alpha == b.has_explicit_alpha);
    assert(a.visible == b.visible && a.translucent == b.translucent);
    assert(a.cutout == b.cutout && a.alpha == b.alpha);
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
        liquid_alpha_t a = {r_wateralpha.value, r_lavaalpha.value, r_slimealpha.value, r_telealpha.value, r_turbalpha.value};
        assert(R_LiquidAlpha(&texture) == Mod_LiquidAlpha(&texture,
            texture.name[0] != '*' || texture.translucent_turb,
            texture.name[0] == '*' && Mod_HasWaterSubstring(&texture), &a));
        for (int k = 0; k < 4; k++) {
            leaf.compressed_vis = (k & 1) ? &pvs : NULL;
            r_force_liquid_transparency.integer = k & 2;
            assert(R_ForcedLiquidAlpha(&texture) == h2_rs_forced_liquid(contents[c],
                texture.translucent_turb, k & 2, k & 1, a.water, a.lava, a.slime, r_brush_alpha.value));
        }
        for (size_t f = 0; f < COUNT(flags); f++)
        for (size_t j = 0; j < COUNT(alpha); j++)
        for (int draw = 0; draw <= DRF_TRANSLUCENT; draw += DRF_TRANSLUCENT) {
            msurface_t surface = {flags[f], &texinfo};
            entity_t e = {alpha[j], draw, NULL};
            int expected, actual, marked = !!(flags[f] & SURF_TRANSLUCENT);
            r_transwater.integer = j & 1;
            a.water = r_transwater.integer ? r_wateralpha.value : 1.0f;
            float liquid = Mod_LiquidAlpha(&texture, marked, marked, &a);
            compare(R_SoftwareBrushRenderState(&e, &surface, &expected),
                h2_rs_soft_brush(alpha[j], draw, flags[f], texture.name[0] == '{',
#ifdef WEBSOFT
                    1,
#else
                    0,
#endif
                    liquid, r_brush_alpha.value, &actual));
            assert(expected == actual);
            int turb = flags[f] & SURF_DRAWTURB, fence = texture.name[0] == '{';
            brush_surface_kind_t kind = turb ? BRUSH_SURFACE_LIQUID : fence ? BRUSH_SURFACE_CUTOUT : BRUSH_SURFACE_REGULAR;
            float material = turb ? R_LiquidAlpha(&texture) : (!fence && draw) ? R_TranslucentAlpha(r_brush_alpha.value) : 1;
            brush_render_state_t old = R_BrushEntityRenderState(&e, kind, material);
            brush_draw_t next = h2_rs_brush_draw(e.alpha, draw, turb, fence, material,
                r_brush_alpha.value, r_wateralpha.value, j & 1, 1);
            compare(old, next.state);
            assert(h2_rs_batch_brush(&next.state, i, j & 2 ? EF_TRANSPARENT : 0, j & 1) ==
                (old.visible && !old.translucent && !(i & 7) && !(j & 3)));
            assert(h2_rs_surface_flags(flags[f], draw, -1) == (flags[f] | (draw ? SURF_TRANSLUCENT : 0)));
            assert(h2_rs_surface_flags(flags[f], draw, old.translucent) ==
                ((flags[f] & ~SURF_TRANSLUCENT) | (old.translucent ? SURF_TRANSLUCENT : 0)));
            assert(next.threshold == R_BrushFenceThreshold(&old));
            assert(next.blend_func == (old.translucent && !(j & 1)));
            assert(next.opaque == (!old.translucent && (turb || fence) && !(j & 1)));
            assert(next.restore == ((old.translucent || turb) && !(j & 1)));
            assert(next.coverage == !old.has_explicit_alpha);
        }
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
        assert(GL_WaterAlphaByte() == h2_rs_water_byte(r_model_alpha.value, r_wateralpha.value));
        assert(R_AliasCoverage(&e) == h2_rs_alias_coverage(a, e.drawflags, model.flags, r_model_alpha.value));
        float sprite = h2_rs_sprite_alpha(a, e.drawflags, model.flags, frame.indexed,
            r_fx_alpha.value, gl_spritealpha.value, r_wateralpha.value, 0);
        assert(R_SpriteAlpha(&e, &frame) == sprite);
        float soft = h2_rs_sprite_alpha(a, e.drawflags, model.flags, 1,
            r_fx_alpha.value, gl_spritealpha.value, r_wateralpha.value, 1);
        assert(Soft_SpriteAlpha(&e) == soft && R_SpriteCoverage(soft) == h2_rs_sprite_coverage(soft));
        int translucent = e.drawflags || (model.flags & EF_TRANSPARENT);
        int defer = translucent || (model.flags & (EF_HOLEY | EF_SPECIAL_TRANS)) || !ENTALPHA_OPAQUE(a);
        assert(SH_AliasEligible(&e) == !defer);
        for (int web = 0; web <= 1; web++) {
            int mode = (bits & 1) ? 5 : e.drawflags ? 1 : (bits & 2) ? 2 : (bits & 4) ? 3 : 0;
            soft_alias_t alias = h2_rs_soft_alias(a, e.drawflags, model.flags, r_model_alpha.value, web, bits&8);
            int cov = web ? R_AliasCoverage(&e) : mode ? -1 : 16;
            assert(alias.mode == mode && alias.coverage == cov);
            assert(alias.stipple == (cov >= 0 && cov < 16));
            assert(alias.pass == (cov == 0 ? -1 : cov < 16));
            assert(alias.spans == (web && ((bits&1) || (e.drawflags ? cov < 0 : (bits&2)))));
            assert(alias.depth == (cov == 16 || (bits&8)));
            soft_sprite_t sp = h2_rs_soft_sprite(a, e.drawflags, model.flags,
                r_fx_alpha.value, gl_spritealpha.value, web && (bits&16), 32, web);
            int soft_on = web && (bits&16);
            cov = web ? R_SpriteCoverage(soft) : translucent ? -1 : 16;
            assert(sp.coverage == cov && sp.scale == (soft_on ? 1024 : 0));
            assert(sp.mode == (cov < 0 ? e.drawflags ? 1 : 2 : 0));
            assert(sp.pass == (cov == 0 ? -1 : (cov < 16 || soft_on)));
        }
        int indexed = frame.indexed && gl_spritealpha.value >= 0;
        int active = bits & 8;
        sprite_draw_t p = h2_rs_sprite_draw(sprite, e.drawflags, model.flags, frame.indexed,
            gl_spritealpha.value, active, oit);
        int on = translucent || sprite < 1 || active || indexed;
        assert(p.blend == (on ? 1 : oit ? -1 : 0));
        assert(p.blend_func == (on && !oit) && p.restore == !oit);
        assert(p.threshold == (indexed ? 0.01f * sprite : -1));
        assert(h2_rs_skip_sprite(a, e.drawflags, model.flags, r_fx_alpha.value) ==
            (a == 1 || (!a && r_fx_alpha.value == 0 && translucent)));
        assert(h2_rs_skip_alias(a, e.drawflags, model.flags, r_model_alpha.value) ==
            (r_model_alpha.value == 0 && e.drawflags && !a && !(model.flags & EF_SPECIAL_TRANS)));
        blend = -1;
        threshold = -1;
        blend_func = no_cull = coverage = 0;
        original_alias(&e);
        alias_draw_t d = h2_rs_alias_draw(a, e.drawflags, model.flags, model.skin_soft_alpha,
            r_model_alpha.value, r_wateralpha.value, oit, r_alphatocoverage.integer);
        assert(!strcmp(branch_taken, d.branch) && model_constant_alpha == d.alpha);
        assert(blend == d.blend && blend_func == d.blend_func && no_cull == d.no_cull);
        assert(threshold == d.threshold && coverage == d.coverage && force_opaque == d.force_opaque);
        int masked = model.flags & EF_HOLEY;
        int fade = translucent || (model.flags & EF_SPECIAL_TRANS) || !ENTALPHA_OPAQUE(a);
        assert(d.no_depth == (masked && model.skin_soft_alpha && !oit));
        assert(d.fullbright == (!oit && !fade) && d.restore_blend == (!oit && fade));
        assert(d.restore_func == (!oit && (model.flags & EF_SPECIAL_TRANS)));
        assert(d.restore_coverage == (masked && !model.skin_soft_alpha && r_alphatocoverage.integer));
    }
}

int main(void)
{
    order();
    brushes();
    models();
    for (int i = -1; i <= 1025; i++) {
        float a = i/1024.0f;
        assert(Stipple_Threshold(a) == h2_rs_stipple(a));
        assert(R_WaterCoverage(a) == h2_rs_water_coverage(a));
        for (int phase = 0; phase < 3; phase++)
        for (int forced = 0; forced <= 1; forced++) {
            water_pass_t p = h2_rs_water_pass(a, forced, phase, phase == 2);
            assert(p.blocked == (forced && a < 1 && phase != 2));
            assert(p.refract == (a < 1 && phase != 2));
            assert(p.draw == !((phase == 1 && a < 1) || (phase == 2 && a >= 1)));
            assert(p.opaque == (a >= 1) && p.blend_func == (a < 1 && phase != 2));
        }
    }
    const float distances[] = {-1, 0, 0.99f, 1, 10, NAN, INFINITY};
    for (size_t i = 0; i < COUNT(distances); i++)
        assert(R_SoftSpritesEnabled(1, distances[i]) == h2_rs_soft_sprites(1, distances[i]));
    puts("brush, alias, sprite, liquid and coverage policies match original C");
    return 0;
}

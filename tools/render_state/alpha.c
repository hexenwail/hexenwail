/* SPDX-License-Identifier: GPL-2.0-or-later
 * Real eligibility and sort adapter ABI. Use the GL and software input
 * layouts, without any dependency on an initialized engine or display. */
#include <assert.h>
#include "../../engine/h2shared/brush_render_state.h"
#define DRF_TRANSLUCENT 128
#define EF_TRANSPARENT (1 << 12)
#define EF_HOLEY (1 << 14)
#define EF_SPECIAL_TRANS (1 << 15)
#define ENTALPHA_OPAQUE(a) ((byte)((a)-1) >= 254)
typedef float vec3_t[3];
typedef struct { int flags, skin_soft_alpha, type; } model_t;
typedef struct { byte alpha; int drawflags; model_t *model; vec3_t origin; } entity_t;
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
#include "../../engine/hexen2/r_alphasort.inc"

int main(void)
{
    model_t model = {.type = mod_alias};
    entity_t e = {.model = &model};
    for (int a=0; a<=255; a++)
    for (int bits=0; bits<16; bits++) {
        model.flags = (bits & 1 ? EF_SPECIAL_TRANS : 0) | (bits & 2 ? EF_TRANSPARENT : 0) |
            (bits & 4 ? EF_HOLEY : 0);
        e.alpha = a;
        e.drawflags = bits & 8 ? DRF_TRANSLUCENT : 0;
        assert(SH_AliasEligible(&e) == (!bits && ENTALPHA_OPAQUE(a)));
    }
    entity_t ents[3] = {0};
    sortedent_t sorted[] = {{ents}, {ents+1}, {ents+2}};
    ents[1].origin[0] = 4;
    R_AlphaSortRadix(sorted, 3);
    assert(sorted[0].ent == ents+1 && sorted[0].len == 16);
    assert(sorted[1].ent == ents && sorted[2].ent == ents+2);
    return 0;
}

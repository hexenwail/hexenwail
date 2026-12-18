/* Exercise both software entity passes and the separate weapon draw. */
#include <assert.h>
#include "../hexen2/r_main.c"

client_state_t cl;
entity_t cl_entities[MAX_EDICTS], *cl_visedicts[MAX_VISEDICTS], *currententity;
int cl_numvisedicts;
dlight_t cl_dlights[MAX_DLIGHTS];
cvar_t chase_active, r_dlight_occlusion;
vec3_t modelorg, r_entorigin;

static int aliases, sprites;

qboolean R_AliasCheckBBox (void) { return true; }
int R_LightPoint (vec3_t p) { return 64; }
qboolean R_DlightVis_Entity (int lnum, const entity_t *e) { abort (); }
void R_AliasDrawModel (alight_t *lighting) { aliases++; }
void R_DrawSprite (void) { sprites++; }

static void Check (entity_t *ent, float radius, int expected)
{
	cl_visedicts[0] = ent;
	r_entdist.value = radius;
	aliases = sprites = 0;
	R_DrawEntitiesOnList ();
	assert (aliases == expected && sprites == 0);
}

cvar_t scr_viewsize;

int main (void)
{
	static const int flags[] = {0, EF_TRANSPARENT, EF_HOLEY, EF_SPECIAL_TRANS};
	qmodel_t model = {.type = mod_alias};
	entity_t ent = {.model = &model, .origin = {12, 17, 36}};
	size_t i;

	cl.viewentity = 1;
	cl_numvisedicts = 1;
	r_drawentities.integer = 1;
	// (2, -3, 6) from the camera, exactly seven units in 3-D.
	r_origin[0] = 10;
	r_origin[1] = 20;
	r_origin[2] = 30;
	for (i = 0; i < sizeof(flags) / sizeof(flags[0]); i++)
	{
		model.flags = flags[i];
		Check (&ent, 7, 1);
		Check (&ent, 6.99f, 0);
	}
	model.flags = 0;
	ent.drawflags = DRF_TRANSLUCENT;
	Check (&ent, 7, 1);
	Check (&ent, 6.99f, 0);
	Check (&ent, 0, 1);
	Check (&ent, -1, 1);

	cl_entities[1] = ent;
	Check (&cl_entities[1], 0, 0);
	chase_active.integer = 1;
	Check (&cl_entities[1], 1, 1);
	Check (&ent, 1, 0);
	chase_active.integer = 0;

	cl.viewent.model = &model;
	cl.v.health = 100;
	r_drawviewmodel.integer = 1;
	R_DrawViewModel ();
	assert (aliases == 1);

	model.type = mod_sprite;
	R_DrawEntitiesOnList ();
	assert (sprites == 1);
	return 0;
}

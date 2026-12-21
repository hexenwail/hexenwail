/* Exercise both software entity passes and the separate weapon draw. */
#include <assert.h>
#include "../hexen2/r_main.c"

client_state_t cl;
entity_t cl_entities[MAX_EDICTS], *cl_visedicts[MAX_VISEDICTS], *currententity;
int cl_numvisedicts;
dlight_t cl_dlights[MAX_DLIGHTS];
cvar_t chase_active, r_dlight_occlusion, map_checks;
cvar_t r_softparticles, r_softparticles_scale;
vec3_t modelorg, r_entorigin;

static int aliases, sprites;
static entity_t *drawn[MAX_VISEDICTS];
static entity_t *rejected;

qboolean R_AliasCheckBBox (void) { return currententity != rejected; }
int R_LightPoint (vec3_t p) { return 64; }
qboolean R_DlightVis_Entity (int lnum, const entity_t *e) { abort (); }
void R_AliasDrawModel (alight_t *lighting, qboolean panel)
{
	assert (currententity->model->type == mod_alias);
	drawn[aliases + sprites] = currententity;
	aliases++;
}

void R_DrawSprite (void)
{
	assert (currententity->model->type == mod_sprite);
	drawn[aliases + sprites] = currententity;
	sprites++;
}

static void CheckOrder (int sort, int checks, entity_t **expected)
{
	int i;

	r_alphasort.integer = sort;
	map_checks.integer = checks;
	aliases = sprites = 0;
	R_DrawEntitiesOnList ();
	assert (aliases == 4 && sprites == 3);
	for (i = 0; i < aliases + sprites; i++)
		assert (drawn[i] == expected[i]);
}

static void CheckAlphaSort (void)
{
	qmodel_t alias = {.type = mod_alias};
	qmodel_t sprite = {.type = mod_sprite};
	qmodel_t transparent = {.type = mod_sprite, .flags = EF_TRANSPARENT};
	qmodel_t special = {.type = mod_alias, .flags = EF_SPECIAL_TRANS};
	qmodel_t holey = {.type = mod_alias, .flags = EF_HOLEY};
	entity_t close = {.model = &alias, .origin = {10, 20, 31}, .drawflags = DRF_TRANSLUCENT};
	entity_t opaque_sprite = {.model = &sprite, .origin = {10, 20, 32}};
	entity_t opaque_alias = {.model = &alias, .origin = {10, 20, 34}};
	// Equal distances from the camera, not from the world origin.
	entity_t tie_sprite = {.model = &transparent, .origin = {13, 24, 30}};
	entity_t tie_alias = {.model = &special, .origin = {10, 20, 25}};
	entity_t cutout = {.model = &holey, .origin = {10, 14, 30}};
	// The alias range limit must not cull a more distant sprite.
	entity_t culled = {.model = &special, .origin = {18, 20, 30}};
	entity_t distant = {.model = &sprite, .origin = {10, 20, 18}, .drawflags = DRF_TRANSLUCENT};
	entity_t *visible[] = {&close, &tie_sprite, &opaque_sprite, &culled, &cl_entities[1],
	                       &distant, &tie_alias, &opaque_alias, &cutout};
	entity_t *sorted[] = {&opaque_sprite, &opaque_alias, &distant, &cutout, &tie_sprite, &tie_alias, &close};
	entity_t *original[] = {&opaque_sprite, &opaque_alias, &close, &tie_sprite, &distant, &tie_alias, &cutout};

	cl_entities[1] = close;
	cl_numvisedicts = sizeof(visible) / sizeof(visible[0]);
	memcpy (cl_visedicts, visible, sizeof(visible));
	r_entdist.value = 7;
	CheckOrder (1, 0, sorted);
	assert (!memcmp (cl_visedicts, visible, sizeof(visible)));
	CheckOrder (0, 0, original);
	CheckOrder (1, 1, original);
	CheckOrder (1, 0, sorted);

	/* A soft sprite needs the opaque alias depth even if the sprite
	 * was listed first. Sub-unit fade distances disable the effect. */
	entity_t *soft[] = {&opaque_alias, &distant, &cutout, &tie_sprite, &tie_alias, &opaque_sprite, &close};
	r_softparticles.integer = 1;
	r_softparticles_scale.value = 8;
	CheckOrder (1, 0, soft);
	r_softparticles_scale.value = 0.5f;
	CheckOrder (1, 0, sorted);
	r_softparticles.integer = 0;

	/* A solid override moves the near alias into the first pass. An
	 * explicitly faded, otherwise opaque entity goes into the sort. */
	entity_t *overridden[] = {&close, &opaque_sprite, &distant, &cutout, &tie_sprite, &tie_alias, &opaque_alias};
	r_model_alpha.value = 1;
	opaque_alias.alpha = 128;
	CheckOrder (1, 0, overridden);
	assert (close.alpha == ENTALPHA_DEFAULT && opaque_alias.alpha == 128);

	/* A late inversion must not lose the leading distances. Two
	 * equidistant sprites straddle it; retain their submission order. */
	{
		sortedent_t list[96];
		int i, n;
		for (n = 12; n <= 96; n *= 2)
		{
			for (i = 0; i < n; i++)
			{
				list[i].ent = &cl_entities[i+2];
				VectorCopy (r_origin, list[i].ent->origin);
				list[i].ent->origin[2] += i == n-1 ? n-1 : n-i;
			}
			R_AlphaSortRadix (list, n);
			assert (list[0].ent == &cl_entities[2]);
			assert (list[1].ent == &cl_entities[3]);
			assert (list[2].ent == &cl_entities[n+1]);
			for (i = 3; i < n; i++)
				assert (list[i].ent == &cl_entities[i+1]);
		}
	}
}

static void Check (entity_t *ent, float radius, int expected)
{
	cl_visedicts[0] = ent;
	r_entdist.value = radius;
	aliases = sprites = 0;
	R_DrawEntitiesOnList ();
	assert (aliases == expected && sprites == 0);
}

static void CheckChase (modtype_t type, int flags)
{
	qmodel_t model = {.type = type, .flags = flags};
	entity_t actor = {.model = &model, .angles = {-40, 28, -7}};
	entity_t *player = &cl_entities[cl.viewentity];
	vec3_t original;
	int i;

	*player = actor;
	VectorCopy (actor.angles, original);
	cl_visedicts[0] = player;
	cl_visedicts[1] = &actor;
	cl_numvisedicts = 2;
	r_entdist.value = 0;
	chase_active.integer = 1;
	for (i = 0; i < 2; i++)
	{
		aliases = sprites = 0;
		R_DrawEntitiesOnList ();
		assert (aliases + sprites == 2 && drawn[0] == player && drawn[1] == &actor);
		assert (!memcmp (player->angles, original, sizeof(original)));
		assert (!memcmp (actor.angles, original, sizeof(original)));
	}

	if (type == mod_alias)
	{
		rejected = player;
		aliases = 0;
		R_DrawEntitiesOnList ();
		assert (aliases == 1 && drawn[0] == &actor);
		assert (!memcmp (player->angles, original, sizeof(original)));
		rejected = NULL;
	}
	chase_active.integer = 0;
}

static void CheckPanel (void)
{
	qmodel_t model = {.type = mod_alias};
	entity_t ent = {.model = &model, .origin = {12, 21, 42}, .drawflags = MLS_FULLBRIGHT};
	vec3_t origin;

	/* Looking straight up: the lift must move along camera up, not Z.
	 * Ignore small lateral offsets from view bob and interpolation. */
	VectorCopy (r_origin, r_refdef.vieworg);
	vpn[2] = vup[0] = 1;
	vright[1] = -1;
	verticalFieldOfView = 2;
	r_menupanel_dist.value = 24;
	r_menupanel_lift.value = 0.1f;
	assert (R_MenuPanelOrigin (&ent, origin));
	assert (fabsf (origin[0] - 14.8f) < 0.001f && origin[1] == 20 && origin[2] == 54);
	verticalFieldOfView = 1;
	r_menupanel_lift.value = -0.25f;
	assert (R_MenuPanelOrigin (&ent, origin) && origin[0] == 4);

	/* Software MDL bounds have no ten-unit pad on either side. */
	model.maxs[0] = 2;
	assert (!R_MenuPanelOrigin (&ent, origin));
	model.maxs[0] = 1;
	ent.drawflags |= DRF_TRANSLUCENT;
	assert (R_MenuPanelOrigin (&ent, origin));
	ent.drawflags = MLS_ABSLIGHT;
	assert (!R_MenuPanelOrigin (&ent, origin));
	ent.drawflags = MLS_FULLBRIGHT;
	model.type = mod_sprite;
	assert (!R_MenuPanelOrigin (&ent, origin));
	model.type = mod_alias;
	ent.origin[1] = 27;
	assert (!R_MenuPanelOrigin (&ent, origin));
	ent.origin[1] = 20;
	ent.origin[0] = 3;
	assert (!R_MenuPanelOrigin (&ent, origin));
	ent.origin[0] = 10;
	ent.origin[2] = 18;
	assert (!R_MenuPanelOrigin (&ent, origin));
	ent.origin[2] = 54;
	assert (!R_MenuPanelOrigin (&ent, origin));
	r_menupanel_dist.value = 48;
	ent.origin[2] = 62;
	assert (R_MenuPanelOrigin (&ent, origin));
	ent.origin[2] = 63;
	assert (!R_MenuPanelOrigin (&ent, origin));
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
	gl_spritealpha.value = r_fx_alpha.value = r_model_alpha.value = -1;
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
	r_model_alpha.value = 0;
	Check (&ent, 0, 0);
	ent.alpha = ENTALPHA_ONE;
	Check (&ent, 0, 1);
	ent.alpha = ENTALPHA_DEFAULT;
	r_model_alpha.value = -1;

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

	CheckChase (mod_alias, 0);
	CheckChase (mod_alias, EF_TRANSPARENT);
	CheckChase (mod_sprite, 0);
	CheckChase (mod_sprite, EF_TRANSPARENT);
	CheckAlphaSort ();
	CheckPanel ();
	return 0;
}

/* Run the real pose, transform and lighting code without a GL context. Link with
 * --gc-sections so the rest of the renderer needs no engine or GL stubs. */
#include <assert.h>
#include "../hexen2/gl_rmain.c"
#include "../h2shared/gl_matrix.c"
#include "../h2shared/mathlib.c"

client_state_t cl;
entity_t cl_entities[MAX_EDICTS];
vec3_t lightcolor;
int host_framecount;

void Sys_Error (const char *error, ...)
{
	fprintf (stderr, "%s\n", error);
	abort ();
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list ap;
	(void)flags;
	va_start (ap, fmt);
	vfprintf (stderr, fmt, ap);
	va_end (ap);
	abort ();
}

static qmodel_t model, replacement;
static aliashdr_t hdr;

static float pose (entity_t *e, double time, int first, int from, int to)
{
	int a, b;
	float blend;
	cl.time = time;
	hdr.frames[0].firstpose = first;
	R_AliasResolveLerp (e, &hdr, &a, &b, &blend);
	assert (a == from && b == to);
	assert (blend >= 0 && blend <= 1);
	return blend;
}

static void close_enough (float actual, float expected)
{
	assert (fabsf (actual - expected) < 0.0001f);
}

static void check_timing (void)
{
	entity_t e = {0};
	e.model = &model;
	hdr.numframes = hdr.frames[0].numposes = 1;
	r_lerpmodels.integer = r_lerp_complete.integer = 1;
	pose (&e, 1, 0, 0, 0);
	pose (&e, 1.0625, 1, 0, 1);
	close_enough (pose (&e, 1.078125, 1, 0, 1), 0.5f);
	r_lerp_fixed.integer = 1;
	close_enough (pose (&e, 1.0875, 1, 0, 1), 0.5f);
	/* A server deadline overrides both the 50 ms profile and midpoint
	 * completion. The same pose returns to the local cadence without it. */
	e.lerpflags |= LERP_FINISH;
	e.lerpfinish = 1.1625;
	close_enough (pose (&e, 1.0875, 1, 0, 1), 0.25f);
	e.lerpflags &= ~LERP_FINISH;
	close_enough (pose (&e, 1.0875, 1, 0, 1), 0.5f);
	pose (&e, 1.115, 1, 1, 1);
	/* An attack advances before the previous blend finishes. */
	pose (&e, 1.125, 2, 1, 2);
	pose (&e, 1.15625, 3, 2, 3);
	close_enough (pose (&e, 1.18125, 3, 2, 3), 0.5f);
	r_lerp_fixed.integer = 0;
	pose (&e, 1.18125, 3, 3, 3);
	r_lerp_fixed.integer = 1;
	model.flags |= MOD_NOLERP;
	pose (&e, 1.1875, 4, 4, 4);
	model.flags &= ~MOD_NOLERP;
	r_lerpmodels.integer = 0;
	pose (&e, 1.22, 5, 5, 5);
	r_lerpmodels.integer = 1;
	/* Group timing and native midpoint completion still apply. */
	hdr.frames[0].numposes = 2;
	hdr.frames[0].interval = 0.125f;
	pose (&e, 2.0625, 0, 0, 0);
	pose (&e, 2.125, 0, 0, 1);
	close_enough (pose (&e, 2.15625, 0, 0, 1), 0.5f);
	hdr.frames[0].numposes = 1;
}

/* #1144: a pose group stays inside [firstpose, firstpose + numposes) at
 * negative and huge times. Fresh entities, so no blend is in flight. */
static int group_pose (double time)
{
	entity_t e = {0};
	int a, b;
	float blend;
	e.model = &model;
	cl.time = time;
	R_AliasResolveLerp (&e, &hdr, &a, &b, &blend);
	assert (a == b);
	return b;
}

static void check_group_wrap (void)
{
	hdr.numframes = 1;
	hdr.frames[0].firstpose = 4;
	hdr.frames[0].numposes = 3;
	hdr.frames[0].interval = 0.125f;
	assert (group_pose (0.0) == 4);
	assert (group_pose (0.25) == 6);
	assert (group_pose (0.375) == 4);
	/* floor(-1.2) = -2, wraps to pose 1; the old cast gave -1 */
	assert (group_pose (-0.15) == 5);
	assert (group_pose (-0.0625) == 6);
	/* 1e9 / 0.125 = 8e9 > INT_MAX; 8e9 mod 3 = 2 */
	assert (group_pose (1e9) == 6);
	hdr.frames[0].firstpose = 0;
	hdr.frames[0].numposes = 1;
}

static void check_flash (void)
{
	entity_t *gun = &cl.viewent, *other = &cl_entities[2];
	cl.viewentity = 1;
	gun->model = other->model = &model;
	pose (gun, 3, 0, 0, 0);
	pose (gun, 3.03, 1, 1, 1); /* viewmodel gate */
	r_lerp_viewmodel.integer = 1;
	R_AliasMuzzleFlash (1, true); /* disabled */
	pose (gun, 3.0625, 2, 1, 2);
	close_enough (pose (gun, 3.0875, 2, 1, 2), 0.5f);
	r_lerp_muzzle.integer = 1;
	cl_entities[1].effects = EF_MUZZLEFLASH;
	R_AliasMuzzleFlash (1, false);
	pose (gun, 3.09, 2, 2, 2);
	pose (gun, 3.10, 2, 2, 2);
	R_AliasMuzzleFlash (1, false); /* same retained effect */
	pose (gun, 3.11, 3, 3, 3);
	pose (gun, 3.13, 4, 3, 4);
	assert (!(cl_entities[1].lerpflags & LERP_MUZZLE));
	cl_entities[1].effects = 0;
	R_AliasMuzzleFlash (1, false);
	cl_entities[1].effects = EF_MUZZLEFLASH;
	R_AliasMuzzleFlash (1, false);
	pose (gun, 3.14, 4, 4, 4);
	/* HW event has no EF bit. Reset the remote actor, not our weapon. */
	pose (other, 3.14, 1, 1, 1);
	pose (other, 3.17, 2, 1, 2);
	R_AliasMuzzleFlash (2, true);
	pose (other, 3.18, 3, 3, 3);
	pose (other, 3.20, 4, 4, 4);
	pose (other, 3.22, 5, 4, 5);
	gun->model = &replacement;
	gun->lerpflags |= LERP_RESETANIM;
	pose (gun, 3.19, 0, 0, 0);
	pose (gun, 3.22, 1, 0, 1);
}

static void sample (entity_t *e, int frame, float red, float expected, qboolean sampled)
{
	host_framecount = frame;
	VectorSet (lightcolor, red, 200 - red, 100);
	R_AliasFinishLight (e, sampled);
	close_enough (lightcolor[0], expected / 200);
	close_enough (lightcolor[1], (200 - expected) / 200);
	close_enough (lightcolor[2], 0.5f);
}

static void check_light (void)
{
	entity_t a = {0}, b = {0};
	a.model = b.model = &model;
	r_lerpmodels.integer = 0;
	sample (&a, 1, 0, 0, true);
	sample (&a, 2, 200, 200, true);
	r_lerp_model_light.integer = 1;
	sample (&a, 3, 0, 0, true);
	sample (&b, 3, 200, 200, true);
	sample (&a, 4, 200, 100, true);
	sample (&a, 4, 200, 100, true); /* second pass */
	sample (&b, 4, 120, 160, true);
	sample (&a, 5, 200, 150, true);
	sample (&a, 7, 0, 0, true); /* hidden */
	a.model = &replacement;
	sample (&a, 8, 200, 200, true);
	a.lerpflags = LERP_RESETANIM;
	sample (&a, 9, 0, 0, true);
	a.lerpflags = 0;
	sample (&a, 10, 200, 200, false); /* authored light */
	sample (&a, 11, 0, 0, true);
	r_fullbright.integer = 1;
	model_dlight_gpu = true;
	R_AliasFinishLight (&a, true);
	assert (!model_dlight_gpu && lightcolor[0] == 1 && lightcolor[1] == 1 && lightcolor[2] == 1);
	r_fullbright.integer = 0;
	sample (&a, 12, 200, 200, true);

	/* Negative pitch crosses the row 15/0 seam. Blend both pose normals. */
	a.angles[0] = -11.25f;
	float (*dots)[256] = r_avertexnormal_dots;
	float expected = (dots[15][0] + dots[15][1] + dots[0][0] + dots[0][1]) / 4;
	int row = R_AliasShadeRow (&a);
	close_enough (R_AliasShadeDot (row | ALIAS_INST_DLIGHT_BIT, 1, 0, 0.5f), expected);
	r_lerp_model_light.integer = 0;
	close_enough (R_AliasShadeDot (R_AliasShadeRow (&a), 1, 0, 0.5f), dots[0][1]);
}

static void check_matrix (float pitch, float yaw, float roll, float offset, const vec3_t origin)
{
	float m[16];
	vec3_t angles = {pitch, yaw, roll}, forward, right, up;
	AngleVectors (angles, forward, right, up);
	GL_GetModelview (m);
	for (int i = 0; i < 3; ++i)
	{
		close_enough (m[i], forward[i]);
		close_enough (m[4+i], -right[i]);
		close_enough (m[8+i], up[i]);
		close_enough (m[12+i], origin[i] + offset);
	}
}

static void check_chase_draws (void)
{
	entity_t *e = &cl_entities[3];
	mspriteframe_t frame = {0};
	msprite_t sprite = {.type = SPR_ORIENTED, .numframes = 1};
	const vec3_t origin = {8, -8, 16}, angles = {-50, 42, 17};

	sprite.frames[0].type = SPR_SINGLE;
	sprite.frames[0].frameptr = &frame;
	model.cache.data = &sprite;
	e->model = &model;
	VectorCopy (origin, e->origin);
	VectorCopy (angles, e->angles);
	r_lerp_model_light.integer = 1;
	/* Two views of the player without an update, then the same entity
	 * viewed as another player. The viewmodel never takes chase pitch. */
	VectorCopy (angles, cl.viewent.angles);
	for (int pass = 0; pass < 3; ++pass)
	{
		float pitch = pass < 2 ? -15 : -50;
		float m[16];
		vec3_t world, local;
		spritedesc_t desc;
		cl.viewentity = pass < 2 ? 3 : 1;
		model.type = mod_alias;
		GL_LoadIdentity ();
		R_RotateForEntity2 (e);
		check_matrix (-pitch, 42, -17, 0, origin);
		assert ((R_AliasShadeRow (e) & 15) == (pass < 2 ? 1 : 15));
		assert ((R_AliasShadeRow (&cl.viewent) & 15) == 15);

		model.type = mod_brush;
		GL_LoadIdentity ();
		R_RotateForEntity (e, -DIST_EPSILON);
		check_matrix (pitch, 42, 17, -DIST_EPSILON, origin);
		GL_LoadIdentity ();
		R_RotateForEntity (e, 0);
		check_matrix (pitch, 42, 17, 0, origin);
		GL_GetModelview (m);
		for (int i = 0; i < 3; ++i)
			world[i] = m[12+i] + 10*m[i] + 20*m[4+i] + 30*m[8+i];
		R_DlightModelOrigin (e, world, local);
		close_enough (local[0], 10);
		close_enough (local[1], 20);
		close_enough (local[2], 30);

		model.type = mod_sprite;
		assert (R_SpriteAxes (e, &desc) == &frame);
		for (int i = 0; i < 3; ++i)
		{
			close_enough (desc.vpn[i], m[i]);
			close_enough (desc.vright[i], -m[4+i]);
			close_enough (desc.vup[i], m[8+i]);
			assert (e->angles[i] == angles[i] && e->origin[i] == origin[i]);
		}
	}
	/* A per-entity override must still find the live slot, not a copy. */
	model.cache.data = NULL;
	model.type = mod_alias;
	cl.viewentity = 3;
	cl.time = 0;
	pimp_overrides[3].active = true;
	pimp_overrides[3].ex_flags = EF_SPIN;
	GL_LoadIdentity ();
	R_RotateForEntity2 (e);
	check_matrix (15, 0, -17, 0, origin);
}

/* Sprite groups go through the same cycle selector as software (#1137). */
static void check_sprite_groups (void)
{
	mspriteframe_t frames[3] = {{.width = 1}, {.width = 2}, {.width = 3}};
	float intervals[3] = {0.125f, 0.25f, 0.5f};
	mspritegroup_t *group = malloc (sizeof(*group) + 2 * sizeof(group->frames[0]));
	msprite_t sprite = {.type = SPR_VP_PARALLEL, .numframes = 1};
	qmodel_t spritemodel = {.type = mod_sprite, .cache = {.data = &sprite}};
	entity_t e = {.model = &spritemodel};
	int i;

	group->numframes = 3;
	group->intervals = intervals;
	for (i = 0; i < 3; i++)
		group->frames[i] = &frames[i];
	sprite.frames[0].type = SPR_GROUP;
	sprite.frames[0].frameptr = (mspriteframe_t *)group;
	cl.time = 0.1;
	assert (R_GetSpriteFrame (&e) == &frames[0]);
	cl.time = 0.125;	/* an exact boundary selects the next frame */
	assert (R_GetSpriteFrame (&e) == &frames[1]);
	cl.time = 1e6 + 0.24;
	assert (R_GetSpriteFrame (&e) == &frames[1]);
	cl.time = 1e9 + 0.3;
	assert (R_GetSpriteFrame (&e) == &frames[2]);
	cl.time = -0.1;	/* negative time cycles backwards */
	assert (R_GetSpriteFrame (&e) == &frames[2]);
	e.syncbase = 0.25f;
	cl.time = 1e9;
	assert (R_GetSpriteFrame (&e) == &frames[2]);
	cl.time = 0;
	free (group);
}

/* #1219: a model from the Quake PAK (path_id 0) follows r_lerpmodels_quake,
 * on by default, and blends over its whole pose interval as Ironwail's
 * R_SetupAliasFrame does.  Hexen II models keep r_lerpmodels and
 * r_lerp_complete's half interval. */
static void check_quake_models (void)
{
	qmodel_t quake = {0}, hexen2 = {0}, missing = {0};
	entity_t q = {0}, h = {0};
	int saved_lerpmodels = r_lerpmodels.integer;

	assert (!strcmp (r_lerpmodels_quake.name, "r_lerpmodels_quake"));
	assert (!strcmp (r_lerpmodels_quake.string, "1"));
	assert (r_lerpmodels_quake.flags & CVAR_ARCHIVE);
	assert (!strcmp (r_lerpmodels.string, "0"));	/* Hexen II's default stays */

	hexen2.path_id = 1;		/* data1 and anything above it */
	missing.is_placeholder = true;	/* the engine's stand-in, path_id 0 */
	assert (R_AliasIsQuakeModel (&quake));
	assert (!R_AliasIsQuakeModel (&hexen2));
	assert (!R_AliasIsQuakeModel (&missing));
	assert (!R_AliasIsQuakeModel (NULL));

	hdr.numframes = hdr.frames[0].numposes = 1;
	r_lerp_fixed.integer = 0;
	r_lerp_complete.integer = 1;
	r_lerpmodels.integer = 0;
	r_lerpmodels_quake.integer = 1;	/* what Cvar_RegisterVariable makes of "1" */
	q.model = &quake;
	h.model = &hexen2;

	/* Quake: poses 0.1 s apart, sampled halfway through the next one. */
	pose (&q, 10.0, 0, 0, 0);
	pose (&q, 10.1, 1, 0, 1);
	pose (&q, 10.2, 2, 1, 2);
	close_enough (pose (&q, 10.25, 2, 1, 2), 0.5f);	/* whole interval */
	close_enough (pose (&q, 10.275, 2, 1, 2), 0.75f);

	/* Hexen II: r_lerpmodels 0 snaps, as before */
	pose (&h, 10.0, 0, 0, 0);
	pose (&h, 10.1, 1, 1, 1);
	/* and with it on, r_lerp_complete still halves the interval */
	r_lerpmodels.integer = 1;
	pose (&h, 10.2, 2, 1, 2);
	close_enough (pose (&h, 10.25, 2, 2, 2), 1.0f);	/* done at the midpoint */
	pose (&h, 10.3, 3, 2, 3);
	close_enough (pose (&h, 10.325, 3, 2, 3), 0.5f);

	/* r_lerpmodels_quake 0 snaps Quake models whatever r_lerpmodels says */
	r_lerpmodels_quake.integer = 0;
	pose (&q, 10.3, 3, 3, 3);
	r_lerpmodels.integer = saved_lerpmodels;
}

static void check_instance_order (void)
{
	static qmodel_t models[2];
	static entity_t entities[3];
	static const int order[] = {2, 1, 0};
	alias_instance_t *draw;
	int i;

	for (i = 0; i < 3; i++)
	{
		entities[i].model = &models[i == 0];
		inst_entities[i].ent = &entities[i];
		inst_entities[i].skin_tex = 3 - i;
		collected_instances[i].blend = i * 0.25f;
	}
	draw = R_OrderAliasInstances (3);
	for (i = 0; i < 3; i++)
	{
		assert (draw[i].blend == order[i] * 0.25f);
	}
	/* Same ordering, different poses. */
	for (i = 0; i < 3; i++)
		collected_instances[i].blend = i * 0.125f;
	draw = R_OrderAliasInstances (3);
	for (i = 0; i < 3; i++)
		assert (draw[i].blend == order[i] * 0.125f);
	/* A subsequent already-grouped frame must not draw stale sorted data. */
	for (i = 0; i < 3; i++)
	{
		entities[i].model = &models[0];
		inst_entities[i].skin_tex = 1;
		collected_instances[i].blend = 1 - i * 0.25f;
	}
	draw = R_OrderAliasInstances (3);
	for (i = 0; i < 3; i++)
		assert (draw[i].blend == 1 - i * 0.25f);
	/* Shrink and restore the list with a different skin sort. */
	inst_entities[0].skin_tex = 2;
	draw = R_OrderAliasInstances (2);
	assert (draw[0].blend == 0.75f && draw[1].blend == 1);
	draw = R_OrderAliasInstances (3);
	assert (draw[0].blend == 0.75f && draw[1].blend == 0.5f && draw[2].blend == 1);
}

static void check_masked_state (void)
{
	static qmodel_t tree;
	entity_t e = {0};
	alias_draw_t state;

	tree.flags = EF_HOLEY;
	e.model = &tree;
	r_alphatocoverage.integer = 1;
	assert (R_MaskedAliasState (&e, &state));
	assert (state.coverage && state.restore_coverage && !state.no_depth);
	assert (state.threshold == 0.666f && state.force_opaque == 1);
	e.alpha = 128;
	assert (!R_MaskedAliasState (&e, &state));
	e.alpha = 255;
	assert (R_MaskedAliasState (&e, &state));
	/* Same model after a replacement skin resolves, or an entity
	 * requesting translucency next to a solid instance of that model. */
	tree.skin_soft_alpha = true;
	assert (!R_MaskedAliasState (&e, &state));
	tree.skin_soft_alpha = false;
	e.drawflags = DRF_TRANSLUCENT;
	assert (!R_MaskedAliasState (&e, &state));
	r_alphatocoverage.integer = 0;
}

static void check_masked_poses (void)
{
	alias_gpu_mesh_t mesh = {.numposes = 3, .poseverts = 17};
	alias_instance_t v;

	/* A zero blend also selects the OLD pose's normal, not merely its
	 * position. Neither endpoint should perform interpolated lighting. */
	R_MaskedPose (&v, &mesh, 1, 2, 0);
	assert (v.pose0 == 17 && v.pose1 == 17 && v.blend == 0);
	R_MaskedPose (&v, &mesh, 1, 2, 0.25f);
	assert (v.pose0 == 34 && v.pose1 == 17 && v.blend == 0.25f);
	R_MaskedPose (&v, &mesh, 1, 2, 1);
	assert (v.pose0 == 34 && v.pose1 == 34 && v.blend == 0);
	/* Stale previous pose after a model change. */
	R_MaskedPose (&v, &mesh, 3, 1, 0.5f);
	assert (v.pose0 == 17 && v.pose1 == 17 && v.blend == 0);
}

static void check_box_culling (void)
{
	vec3_t mins = {-8, -3, 2}, maxs = {1, 7, 13};
	int f, bits, axis, d;

	for (f = 0; f < 4; f++)
	{
		mplane_t *p = &frustum[f];
		for (bits = 0; bits < 8; bits++)
		{
			for (axis = 0; axis < 3; axis++)
				p->normal[axis] = (bits & (1 << axis)) ? -1 : 1;
			p->signbits = bits;
			/* Integer coordinates include exact contact on both sides. */
			for (d = -32; d <= 32; d++)
			{
				p->dist = d;
				assert (R_CullBox (mins, maxs) == (BoxOnPlaneSide (mins, maxs, p) == 2));
				assert (R_CullBox (mins, mins) == (BoxOnPlaneSide (mins, mins, p) == 2));
			}
		}
		memset (p, 0, sizeof(*p));
	}
}

int main (void)
{
	/* the shared test models stand for Hexen II's; Quake's are checked
	 * on their own */
	model.path_id = replacement.path_id = 1;
	check_box_culling ();
	check_instance_order ();
	check_masked_state ();
	check_masked_poses ();
	check_quake_models ();
	check_timing ();
	check_flash ();
	check_group_wrap ();
	check_light ();
	check_chase_draws ();
	check_sprite_groups ();
	puts ("PASS alias pose timing, muzzle resets, moving model light, chase transforms and sprite groups");
	return 0;
}

/* Render an in-memory MDL through the software alias and polyset paths (#1048). */
#include <assert.h>
#include <float.h>
#include <stddef.h>
#include "../hexen2/r_main.c"
#include "../h2shared/r_sprite.c"

client_state_t cl;
int host_framecount;
entity_t cl_entities[MAX_EDICTS], *currententity;
dlight_t cl_dlights[MAX_DLIGHTS];
cvar_t scr_fov, scr_viewsize, chase_active;
vec3_t modelorg, r_entorigin;
clipplane_t view_clipplanes[4];
int ubasestep, errorterm, erroradjustup, erroradjustdown;
byte globalcolormap[VID_GRADES * 256], lastglobalcolor, *lastsourcecolormap;

enum { WIDTH = 520, HEIGHT = 40, BACKGROUND = 11, TEXEL = 7, TRANSLATED = 80, BLENDED = 150, TINTED = 220 };
static byte pixels[HEIGHT][MAXWIDTH], translations[VID_GRADES * 256], blend[256 * 256];
static short depth[HEIGHT][MAXWIDTH];
byte *d_viewbuffer = pixels[0];
short *d_pzbuffer = depth[0], *zspantable[MAXHEIGHT];
int d_zwidth = MAXWIDTH, d_scantable[MAXHEIGHT];

typedef struct {
	aliashdr_t header;
	newmdl_t mdl;
	maliasskindesc_t skin;
	trivertx_t vertices[3];
	mtriangle_t triangle[2];
	byte texels[MAX_SKIN_HEIGHT];
	stvert_t st[3];
} testmdl_t;

/* At depth 16 these project to (512,0), (512,32), (32,32). The top
 * normal points along +X, the other two along -X. All sample one texel. */
static testmdl_t mesh = {
	.header = {
		.model = offsetof(testmdl_t, mdl), .skindesc = offsetof(testmdl_t, skin),
		.stverts = offsetof(testmdl_t, st), .triangles = offsetof(testmdl_t, triangle),
		.frames = {{.frame = offsetof(testmdl_t, vertices),
		            .bboxmin = {{16, 0, 0}}, .bboxmax = {{16, 240, 32}}}}
	},
	.mdl = {
		.scale = {1, 1, 1}, .numskins = 1, .skinwidth = 1, .skinheight = 1,
		.numverts = 3, .numtris = 1, .numframes = 1, .num_st_verts = 3
	},
	.skin = {.skin = offsetof(testmdl_t, texels)},
	.vertices = {{{16, 0, 32}, 52}, {{16, 0, 0}, 143}, {{16, 240, 0}, 143}},
	.triangle = {{.facesfront = 1, .vertindex = {0, 1, 2}, .stindex = {0, 1, 2}}},
	.texels = {TEXEL}
};
static qmodel_t model = {.cache = {.data = &mesh}};

/* The same triangle with a two-pose frame group and a two-skin skin group,
 * both cycling over [0, 1/4) and [1/4, 1/2) (#1137). */
typedef struct {
	testmdl_t base;
	maliasgroup_t frames;
	maliasgroupframedesc_t frame1;
	float frameintervals[2];
	trivertx_t vertices1[3];
	maliasskingroup_t skins;
	maliasskindesc_t skin1;
	float skinintervals[2];
	byte texels1[MAX_SKIN_HEIGHT];
} groupmdl_t;
static groupmdl_t grouped;
static qmodel_t groupmodel = {.cache = {.data = &grouped}};
extern trivertx_t *r_apverts;

static int sample;
int R_LightPoint (vec3_t p) { return sample; }
qboolean R_DlightVis_Entity (int lnum, const entity_t *e) { abort (); }
void *Mod_Extradata (qmodel_t *mod) { return mod->cache.data; }
qpic_t *Draw_CachePic (const char *path) { abort (); }
static int devprints_expected;
void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	if (flags != _PRINT_DEVEL || !devprints_expected)
		abort ();
	devprints_expected--;
}
void Sys_Error (const char *error, ...) { abort (); }
void TransformVector (vec3_t in, vec3_t out) { abort (); }
void D_DrawSprite (void) { abort (); }
/* These are world models, never a shot still leaving the gun: the world's
 * depth scale, as before #1197. */
qboolean CL_Muzzle_InGunSpace (const entity_t *ent) { return false; }

static void SetupDraw (int flags, int ex_flags, int drawflags)
{
	model.flags = flags;
	model.ex_flags = ex_flags;
	currententity->model = &model;
	currententity->colormap = translations;
	currententity->abslight = 128;
	currententity->drawflags = drawflags;
	memset (pixels, BACKGROUND, sizeof(pixels));
	memset (depth, 0, sizeof(depth));
}

static void Draw (int flags, int ex_flags, int drawflags)
{
	vec3_t direction = {-1, 0, 0};
	alight_t light = {64, 32, direction};
	SetupDraw (flags, ex_flags, drawflags);
	R_AliasDrawModel (&light, false);
}

static void CheckFlat (int flags, int ex_flags, int drawflags, byte expected)
{
	Draw (flags, ex_flags, drawflags);
	/* Both near the top and after the left edge has moved >256 pixels. */
	assert (pixels[4][470] == expected);
	assert (pixels[28][110] == expected);
}

static void CheckLighting (void)
{
	r_fullbright.integer = 0;
	Draw (0, 0, MLS_NONE);
	assert (pixels[4][470] < pixels[12][460]);
	assert (pixels[4][470] > TRANSLATED);

	r_fullbright.integer = 1;
	CheckFlat (0, 0, MLS_NONE, TRANSLATED);
	CheckFlat (EF_ROTATE, 0, MLS_NONE, TRANSLATED);
	CheckFlat (0, EF_SPIN, MLS_NONE, TRANSLATED);
	CheckFlat (0, EF_FLOAT, MLS_NONE, TRANSLATED);
	CheckFlat (0, 0, MLS_ABSLIGHT, TRANSLATED);
	CheckFlat (0, 0, MLS_TORCH, TRANSLATED);
	CheckFlat (0, 0, DRF_TRANSLUCENT, BLENDED);
	CheckFlat (EF_TRANSPARENT, 0, MLS_NONE, BLENDED);
	mesh.texels[0] = 0;
	CheckFlat (EF_HOLEY, 0, MLS_NONE, BACKGROUND);
	mesh.texels[0] = TEXEL;

	/* The multiplayer guard clears only the integer field. */
	r_fullbright.integer = 0;
	Draw (0, 0, MLS_NONE);
	assert (pixels[4][470] == TRANSLATED + 40);
	Draw (EF_ROTATE, 0, MLS_NONE);
	assert (pixels[4][470] == TRANSLATED + 40);
	Draw (0, 0, MLS_ABSLIGHT);
	assert (pixels[4][470] == TRANSLATED + 31);
	Draw (0, 0, MLS_TORCH);
	assert (pixels[4][470] == TRANSLATED + 33);
}

/* Inside the sloping left edge, including when the right edge is clipped.
 * Check the phase as well as the number of visible pixels. */
static void CheckCoverage (int count, byte color)
{
	for (int y = 4; y < 8; y++)
	{
		for (int x = 464; x < 468; x++)
		{
			int covered = count == 16 || (count == 8 && !((x ^ y) & 1)) ||
				      (count == 4 && !((x | y) & 1));
			int z = currententity == &cl.viewent ? 6144 : count == 16 ? 2048 : 0;
			assert (pixels[y][x] == (covered ? color : BACKGROUND));
			assert (depth[y][x] == (covered ? z : 0));
		}
	}
}

static void CheckOpacity (int path)
{
	currententity->trivial_accept = path;
	r_fullbright.integer = 1;
	r_model_alpha.value = 0;
	Draw (0, 0, DRF_TRANSLUCENT);
	CheckCoverage (0, TRANSLATED);
	Draw (0, 0, MLS_NONE);
	CheckCoverage (16, TRANSLATED);

	currententity->alpha = 128;
	Draw (0, 0, DRF_TRANSLUCENT);
	CheckCoverage (8, TRANSLATED);
	assert (currententity->alpha == 128 && currententity->drawflags == DRF_TRANSLUCENT);
	Draw (0, 0, MLS_NONE);
	CheckCoverage (8, TRANSLATED);
	Draw (EF_HOLEY, 0, MLS_NONE);
	CheckCoverage (8, TRANSLATED);
	Draw (EF_TRANSPARENT, 0, MLS_NONE);
	CheckCoverage (8, BLENDED);
	mesh.texels[0] = 0;
	Draw (EF_TRANSPARENT, 0, MLS_NONE);
	CheckCoverage (0, BLENDED);
	Draw (EF_HOLEY, 0, MLS_NONE);
	CheckCoverage (0, TRANSLATED);
	mesh.texels[0] = TEXEL;
	currententity->alpha = ENTALPHA_ONE;
	Draw (0, 0, DRF_TRANSLUCENT);
	CheckCoverage (16, TRANSLATED);
	r_model_alpha.value = 1;
	currententity->alpha = ENTALPHA_ZERO;
	Draw (0, 0, DRF_TRANSLUCENT);
	CheckCoverage (0, TRANSLATED);
	Draw (EF_SPECIAL_TRANS, 0, DRF_TRANSLUCENT);
	CheckCoverage (0, TINTED);
	Draw (EF_TRANSPARENT, 0, MLS_NONE);
	CheckCoverage (0, BLENDED);
	Draw (EF_HOLEY, 0, MLS_NONE);
	CheckCoverage (0, TRANSLATED);
	currententity->alpha = ENTALPHA_DEFAULT;
	Draw (0, 0, DRF_TRANSLUCENT);
	CheckCoverage (16, TRANSLATED);
	mesh.texels[0] = 0;
	Draw (EF_HOLEY, 0, DRF_TRANSLUCENT);
	CheckCoverage (0, TRANSLATED);
	mesh.texels[0] = TEXEL;

	r_model_alpha.value = 0.25f;
	Draw (EF_HOLEY, 0, DRF_TRANSLUCENT);
	CheckCoverage (4, TRANSLATED);
	assert (currententity->alpha == ENTALPHA_DEFAULT);
	if (path == 3)
	{
		/* Initial vertices are drawn separately from recursive splits. */
		assert (pixels[0][512] == TRANSLATED && depth[0][512] == 0);
		mesh.vertices[0].v[2] = 31;
		Draw (0, 0, DRF_TRANSLUCENT);
		assert (pixels[1][512] == BACKGROUND && depth[1][512] == 0);
		mesh.vertices[0].v[2] = 32;
	}
	r_model_alpha.value = -1;
	r_fullbright.integer = 0;
}

/* One alias draw with its own dynamic-light snapshot. */
static void PrepareAlias (void)
{
	aliaslights_t lights;
	lights.count = -1;
	R_PrepareAlias (&lights);
}

/* Exercise the world sample, dynamic lights and clamps before the rasterizer.
 * The two probes get 7/8 and 1/8 of the directional light, respectively. */
static void CheckPrepared (int flags, int ex_flags, int drawflags, int top, int bottom)
{
	SetupDraw (flags, ex_flags, drawflags);
	PrepareAlias ();
	assert (pixels[4][72] == TRANSLATED + top);
	assert (pixels[28][110] == TRANSLATED + bottom);
}

static void CheckGun (int viewsize, int entities, qboolean visible)
{
	scr_viewsize.integer = viewsize;
	r_drawentities.integer = entities;
	/* Change the light on hidden frames to catch a stale gameplay sample. */
	sample = visible ? 0 : 32;
	cl_dlights[0].radius = visible ? 0 : 16;
	SetupDraw (0, 0, MLS_NONE);
	R_DrawViewModel ();
	assert (cl.light_level == (visible ? 24 : 48));
	assert (pixels[4][72] == (visible ? TRANSLATED + 52 : BACKGROUND));
	assert (pixels[28][110] == (visible ? TRANSLATED + 57 : BACKGROUND));
}

static void CheckMinlight (void)
{
	/* A vertical left edge keeps both probes inside the triangle. */
	mesh.vertices[0].v[1] = 240;
	currententity = &cl_entities[1];
	sample = 0;
	r_alias_minlight.value = 0;
	CheckPrepared (0, 0, MLS_NONE, 62, 62);
	r_alias_minlight.value = -24;
	CheckPrepared (0, 0, MLS_NONE, 62, 62);
	r_alias_minlight.value = 24;
	CheckPrepared (0, 0, MLS_NONE, 60, 61);	// 8 ambient, 8 shade
	r_alias_minlight.value = 24.5f;
	CheckPrepared (0, 0, MLS_NONE, 59, 61);	// round up to 9
	r_alias_minlight.value = 24;
	sample = 64;
	CheckPrepared (0, 0, MLS_NONE, 33, 45);

	/* A torch can remove the need for a lift. A dark light can trigger
	 * one without losing a stronger directional sample. */
	r_dynamic.integer = 1;
	sample = 0;
	cl_dlights[0].radius = 16;
	CheckPrepared (0, 0, MLS_NONE, 59, 59);
	sample = 12;
	cl_dlights[0].radius = -16;
	CheckPrepared (0, 0, MLS_NONE, 59, 61);
	r_dynamic.integer = 0;

	sample = 0;
	r_alias_minlight.value = FLT_MAX;
	CheckPrepared (0, 0, MLS_NONE, 17, 29);	// 128 ambient, 64 shade
	CheckPrepared (EF_ROTATE, 0, MLS_NONE, 40, 40);
	CheckPrepared (0, EF_SPIN, MLS_NONE, 40, 40);
	CheckPrepared (0, EF_FLOAT, MLS_NONE, 40, 40);
	CheckPrepared (0, 0, MLS_ABSLIGHT, 31, 31);
	CheckPrepared (0, 0, MLS_TORCH, 33, 45);
	r_fullbright.integer = 1;
	CheckPrepared (0, 0, MLS_NONE, 0, 0);
	r_fullbright.integer = 0;

	currententity = &cl.viewent;
	cl.v.health = 100;
	r_drawviewmodel.integer = 1;
	r_dynamic.integer = 1;
	CheckGun (130, 1, true);
	CheckGun (140, 1, false);
	CheckGun (130, 1, true);
	CheckGun (130, 0, false);
	CheckGun (130, 1, true);
	r_dynamic.integer = 0;
	/* The invisibility ring sets a draw flag on the gun. Hiding it
	 * must not freeze the sample sent back to the server. */
	r_model_alpha.value = 0;
	sample = 64;
	SetupDraw (0, 0, DRF_TRANSLUCENT);
	R_DrawViewModel ();
	assert (cl.light_level == 64 && pixels[4][72] == BACKGROUND && !depth[4][72]);
	r_model_alpha.value = 0.5f;
	sample = 0;
	SetupDraw (0, 0, DRF_TRANSLUCENT);
	R_DrawViewModel ();
	assert (cl.light_level == 24 && pixels[4][72] == TRANSLATED + 52);
	assert (depth[4][72] == 6144 && pixels[4][73] == BACKGROUND && !depth[4][73]);
	r_model_alpha.value = -1;
	mesh.vertices[0].v[1] = 0;
}

static void CheckGunLight (int level, int top, int bottom)
{
	currententity = &cl.viewent;
	SetupDraw (0, 0, MLS_NONE);
	R_DrawViewModel ();
	assert (cl.light_level == level);
	assert (pixels[4][72] == TRANSLATED + top);
	assert (pixels[28][110] == TRANSLATED + bottom);
}

static void CheckOverbright (void)
{
	/* End-to-end rendered pixel checks for gl_overbright_models 0/1/2
	 * across world alias models and the viewmodel, while keeping
	 * cl.light_level clamped to the vanilla [0, 128] gameplay reading. */
	mesh.vertices[0].v[1] = 240;
	r_alias_minlight.value = 0;
	r_lerp_model_light.integer = 0;
	r_fullbright.integer = 0;
	r_dynamic.integer = 0;

	/* World alias model in a bright room (sample = 160):
	 *   mode 0: clamped to ambient 128, shade 64 -> rows 17 / 29
	 *   mode 1: lifted to ambient 160, shade 160 -> rows 2 / 20
	 *   mode 2: doubled and clamped to 255 / 255 -> rows 0 / 0 */
	currententity = &cl_entities[1];
	sample = 160;
	gl_overbright_models.integer = 0;
	CheckPrepared (0, 0, MLS_NONE, 17, 29);
	gl_overbright_models.integer = 1;
	CheckPrepared (0, 0, MLS_NONE, 2, 20);
	gl_overbright_models.integer = 2;
	CheckPrepared (0, 0, MLS_NONE, 0, 0);

	/* Mid-lit room (sample = 64): mode 1 matches mode 0 below the cap;
	 * mode 2 doubles to ambient 128, shade 128 -> rows 3 / 27. */
	sample = 64;
	gl_overbright_models.integer = 0;
	CheckPrepared (0, 0, MLS_NONE, 33, 45);
	gl_overbright_models.integer = 1;
	CheckPrepared (0, 0, MLS_NONE, 33, 45);
	gl_overbright_models.integer = 2;
	CheckPrepared (0, 0, MLS_NONE, 3, 27);

	/* Strong dynamic light pushing ambient past 255 never wraps colormap rows. */
	r_dynamic.integer = 1;
	sample = 200;
	cl_dlights[0].radius = 200;
	gl_overbright_models.integer = 0;
	CheckPrepared (0, 0, MLS_NONE, 17, 29);
	gl_overbright_models.integer = 1;
	CheckPrepared (0, 0, MLS_NONE, 0, 0);
	gl_overbright_models.integer = 2;
	CheckPrepared (0, 0, MLS_NONE, 0, 0);
	r_dynamic.integer = 0;

	/* Viewmodel: rendered brightness tracks modes 0/1/2, while cl.light_level
	 * always stays at the pre-overbright [0, 128]-clamped reading. */
	cl.v.health = 100;
	scr_viewsize.integer = 100;
	r_drawentities.integer = 1;
	r_drawviewmodel.integer = 1;
	sample = 160;
	gl_overbright_models.integer = 0;
	CheckGunLight (128, 17, 29);
	gl_overbright_models.integer = 1;
	CheckGunLight (128, 2, 20);
	gl_overbright_models.integer = 2;
	CheckGunLight (128, 0, 0);

	sample = 64;
	gl_overbright_models.integer = 0;
	CheckGunLight (64, 33, 45);
	gl_overbright_models.integer = 1;
	CheckGunLight (64, 33, 45);
	gl_overbright_models.integer = 2;
	CheckGunLight (64, 3, 27);

	/* Negative dlight on the viewmodel clamps cl.light_level to 0 across all modes. */
	r_dynamic.integer = 1;
	sample = 0;
	cl_dlights[0].radius = -40;
	gl_overbright_models.integer = 0;
	CheckGunLight (0, 57, 61);
	gl_overbright_models.integer = 1;
	CheckGunLight (0, 57, 61);
	gl_overbright_models.integer = 2;
	CheckGunLight (0, 52, 61);
	r_dynamic.integer = 0;

	gl_overbright_models.integer = 0;
	mesh.vertices[0].v[1] = 0;
}

static void CheckLightHistory (void)
{
	entity_t *world = &cl_entities[1];
	qmodel_t replacement = {.cache = {.data = &mesh}};
	const int other = LERP_RESETMOVE | LERP_MOVESTEP | LERP_FINISH;
	mesh.vertices[0].v[1] = 240;
	r_alias_minlight.value = 24;
	r_lerp_model_light.integer = 1;

	/* Same model, independent world and weapon samples. */
	currententity = world;
	sample = 24;
	CheckPrepared (0, 0, MLS_NONE, 52, 57);
	sample = 64;
	CheckGunLight (64, 33, 45);
	host_framecount++;
	currententity = world;
	r_dynamic.integer = 1;
	cl_dlights[0].radius = 16;
	CheckPrepared (0, 0, MLS_NONE, 41, 49);	// 52 ambient, 44 shade
	sample = 32;
	CheckGunLight (48, 39, 48);		// 56 ambient, 48 shade

	/* Another pass changes the game reading but not the displayed light. */
	r_dynamic.integer = 0;
	sample = 96;
	CheckGunLight (96, 39, 48);
	currententity = world;
	CheckPrepared (0, 0, MLS_NONE, 41, 49);
	host_framecount++;
	CheckPrepared (0, 0, MLS_NONE, 29, 43);	// 74 ambient, 70 shade
	r_drawviewmodel.integer = 0;
	R_DrawViewModel ();
	assert (cl.light_level == 96);
	r_drawviewmodel.integer = 1;
	host_framecount++;
	sample = 0;
	CheckGunLight (24, 52, 57);		// hidden frame: seed at gun floor
	host_framecount++;
	cl.viewent.lerpflags = LERP_RESETANIM | other;
	sample = 64;
	CheckGunLight (64, 33, 45);
	assert (cl.viewent.lerpflags == other);
	host_framecount++;
	sample = 0;
	CheckGunLight (24, 43, 51);
	cl.viewent.lerpflags = 0;

	currententity = world;
	CheckPrepared (0, 0, MLS_NONE, 60, 61);	// gap: seed at world floor
	host_framecount++;
	world->lerpflags = LERP_RESETANIM | other;
	sample = 64;
	CheckPrepared (0, 0, MLS_NONE, 33, 45);
	assert (world->lerpflags == other);
	host_framecount++;
	sample = 0;
	CheckPrepared (0, 0, MLS_NONE, 46, 53);
	world->lerpflags = 0;
	host_framecount++;
	SetupDraw (0, 0, MLS_NONE);
	world->model = &replacement;
	PrepareAlias ();
	assert (pixels[4][72] == TRANSLATED + 60 && pixels[28][110] == TRANSLATED + 61);

	/* Every bypass must discard the previous sample, not just skip blending. */
	static const struct {
		int flags, ex_flags, drawflags, top, bottom;
	} authored[] = {
		{EF_ROTATE, 0, MLS_NONE, 40, 40},
		{0, EF_SPIN, MLS_NONE, 40, 40},
		{0, EF_FLOAT, MLS_NONE, 40, 40},
		{0, 0, MLS_ABSLIGHT, 31, 31},
		{0, 0, MLS_TORCH, 33, 45}
	};
	sample = 64;
	CheckPrepared (0, 0, MLS_NONE, 33, 45);
	for (size_t i = 0; i < sizeof(authored) / sizeof(authored[0]); i++)
	{
		sample = 0;
		CheckPrepared (authored[i].flags, authored[i].ex_flags, authored[i].drawflags,
		               authored[i].top, authored[i].bottom);
		host_framecount++;
		CheckPrepared (0, 0, MLS_NONE, 60, 61);
		host_framecount++;
		sample = 64;
		CheckPrepared (0, 0, MLS_NONE, 46, 53);
	}
	r_fullbright.integer = 1;
	CheckPrepared (0, 0, MLS_NONE, 0, 0);
	r_fullbright.integer = 0;
	host_framecount++;
	CheckPrepared (0, 0, MLS_NONE, 33, 45);
	r_lerp_model_light.integer = 0;
	sample = 0;
	CheckPrepared (0, 0, MLS_NONE, 60, 61);
	r_lerp_model_light.integer = 1;
	host_framecount++;
	CheckPrepared (0, 0, MLS_NONE, 60, 61);

	/* With all normals facing away, ambient 31 is exactly the start of
	 * palette row 56. A fading flash must not leave it on row 55. */
	mesh.vertices[0].lightnormalindex = 143;
	sample = 31;
	host_framecount += 2;
	CheckPrepared (0, 0, MLS_NONE, 56, 56);
	r_dynamic.integer = 1;
	cl_dlights[0].radius = 256;
	host_framecount++;
	SetupDraw (0, 0, MLS_NONE);
	PrepareAlias ();
	assert (pixels[4][72] < TRANSLATED + 56);
	r_dynamic.integer = 0;
	for (int i = 0; i < 16; i++)
	{
		host_framecount++;
		SetupDraw (0, 0, MLS_NONE);
		PrepareAlias ();
	}
	assert (pixels[4][72] == TRANSLATED + 56);
	mesh.vertices[0].lightnormalindex = 52;
	r_lerp_model_light.integer = 0;
	mesh.vertices[0].v[1] = 0;
}

static void CheckChasePitch (void)
{
	mspriteframe_t frame = {.width = 1, .height = 1};
	msprite_t sprite = {.type = SPR_ORIENTED, .numframes = 1, .frames = {{SPR_SINGLE, &frame}}};
	qmodel_t oriented = {.type = mod_sprite, .cache = {.data = &sprite}};

	cl.viewentity = 1;
	chase_active.integer = 1;
	r_fullbright.integer = 1;
	for (int i = 1; i <= 2; i++)
	{
		currententity = &cl_entities[i];
		currententity->angles[PITCH] = -40;
		SetupDraw (0, 0, MLS_NONE);
		PrepareAlias ();
		/* At -12 degrees the triangle spans rows 12..34 and fits the
		 * viewport. At -40 it starts at row 25 and extends offscreen. */
		assert (currententity->trivial_accept == (i == 1));
		assert (pixels[20][490] == (i == 1 ? TRANSLATED : BACKGROUND));
		assert (pixels[37][490] == (i == 1 ? BACKGROUND : TRANSLATED));

		/* An oriented sprite uses the opposite pitch sign. Backface
		 * culling happens after its axes are built, before projection. */
		currententity->model = &oriented;
		modelorg[0] = 1;
		R_DrawSprite ();
		assert (fabs (r_spritedesc.vpn[2] - sin ((i == 1 ? 12 : 40) * M_PI / 180)) < 1e-6);
		assert (currententity->angles[PITCH] == -40);
		modelorg[0] = 0;
		currententity->angles[PITCH] = 0;
		currententity->model = &model;
	}
	r_fullbright.integer = 0;
	chase_active.integer = 0;
}

static void DrawGrouped (double time, float syncbase, int member)
{
	vec3_t direction = {-1, 0, 0};
	alight_t light = {64, 32, direction};
	SetupDraw (0, 0, MLS_NONE);
	currententity->model = &groupmodel;
	currententity->syncbase = syncbase;
	cl.time = time;
	R_AliasDrawModel (&light, false);
	assert (r_apverts == (member ? grouped.vertices1 : grouped.base.vertices));
	assert (r_affinetridesc.pskindesc == (member ? &grouped.skin1 : &grouped.skins.skindescs[0]));
	assert (r_affinetridesc.pskin == (member ? grouped.texels1 : grouped.base.texels));
	assert (pixels[4][470] == TRANSLATED && pixels[28][110] == TRANSLATED);
}

static void CheckGroups (void)
{
	mspriteframe_t frames[3] = {{.width = 1, .height = 1}, {.width = 2, .height = 1}, {.width = 3, .height = 1}};
	float intervals[3] = {0.125f, 0.25f, 0.5f};
	mspritegroup_t *group = malloc (sizeof(*group) + 2 * sizeof(group->frames[0]));
	msprite_t sprite = {.type = SPR_VP_PARALLEL, .numframes = 1};
	msprite_t empty = {.type = SPR_VP_PARALLEL};
	qmodel_t groupsprite = {.type = mod_sprite, .cache = {.data = &sprite}};
	qmodel_t emptysprite = {.type = mod_sprite, .name = "empty.spr", .cache = {.data = &empty}};

	/* Grouped alias poses and skins share the selector with sprites. */
	grouped.base = mesh;
	grouped.base.header.frames[0].type = ALIAS_GROUP;
	grouped.base.header.frames[0].frame = offsetof(groupmdl_t, frames);
	grouped.frames = (maliasgroup_t){.numframes = 2, .intervals = offsetof(groupmdl_t, frameintervals),
		.frames = {{.frame = offsetof(groupmdl_t, base.vertices)}}};
	grouped.frame1.frame = offsetof(groupmdl_t, vertices1);
	grouped.frameintervals[0] = grouped.skinintervals[0] = 0.25f;
	grouped.frameintervals[1] = grouped.skinintervals[1] = 0.5f;
	memcpy (grouped.vertices1, mesh.vertices, sizeof(mesh.vertices));
	grouped.base.skin.type = ALIAS_SKIN_GROUP;
	grouped.base.skin.skin = offsetof(groupmdl_t, skins);
	grouped.skins = (maliasskingroup_t){.numskins = 2, .intervals = offsetof(groupmdl_t, skinintervals),
		.skindescs = {{.skin = offsetof(groupmdl_t, base.texels)}}};
	grouped.skin1.skin = offsetof(groupmdl_t, texels1);
	grouped.texels1[0] = TEXEL;

	r_fullbright.integer = 1;
	currententity = &cl_entities[1];
	currententity->trivial_accept = 1;
	DrawGrouped (0.1, 0, 0);
	DrawGrouped (0.25, 0, 1);	/* an exact boundary selects the next member */
	DrawGrouped (1e9 + 0.3, 0, 1);	/* a float clock reads 1e9 here */
	DrawGrouped (1e9, 0.3f, 1);
	DrawGrouped (-0.1, 0, 1);	/* negative time cycles backwards */
	DrawGrouped (-0.3, 0, 0);
	currententity->syncbase = 0;
	r_fullbright.integer = 0;

	group->numframes = 3;
	group->intervals = intervals;
	for (int i = 0; i < 3; i++)
		group->frames[i] = &frames[i];
	sprite.frames[0].type = SPR_GROUP;
	sprite.frames[0].frameptr = (mspriteframe_t *)group;
	currententity = &cl_entities[2];
	currententity->model = &groupsprite;
	currententity->frame = 0;
	cl.time = 1e6 + 0.24;
	assert (R_GetSpriteframe (&sprite) == &frames[1]);
	cl.time = 1e9 + 0.3;
	assert (R_GetSpriteframe (&sprite) == &frames[2]);
	cl.time = 0.125;
	assert (R_GetSpriteframe (&sprite) == &frames[1]);
	cl.time = -0.1;
	assert (R_GetSpriteframe (&sprite) == &frames[2]);
	currententity->syncbase = 0.25f;
	cl.time = 1e9;
	assert (R_GetSpriteframe (&sprite) == &frames[2]);
	currententity->syncbase = 0;

	/* Like GL, a sprite with no frames is skipped, not indexed. */
	currententity->model = &emptysprite;
	r_spritedesc.pspriteframe = &frames[0];
	devprints_expected = 2;
	assert (R_GetSpriteframe (&empty) == NULL);
	R_DrawSprite ();
	assert (!devprints_expected && r_spritedesc.pspriteframe == NULL);
	cl.time = 0;
	free (group);
}

static void CheckPanel (void)
{
	entity_t panel = {.origin = {12, 2, 1}, .trivial_accept = 3};
	currententity = &panel;
	model.type = mod_alias;
	mesh.mdl.scale_origin[0] = -16;	/* plane at the entity origin */
	d_lightstylevalue[24 + MLS_FULLBRIGHT] = 510;
	verticalFieldOfView = HEIGHT / yscale;
	r_menupanel_lift.value = 0.1f;
	r_menupanel_dist.value = 24;
	r_entdist.value = 16;	/* test the original distance, not the pinned one */

	/* The triangle now spans x=192..512 and ends four rows above
	 * centre. Draw over a near wall without changing either depth. */
	SetupDraw (EF_HOLEY, 0, MLS_FULLBRIGHT);
	depth[15][490] = 32767;
	PrepareAlias ();
	assert (pixels[15][490] == TRANSLATED && depth[15][490] == 32767);
	assert (pixels[16][490] == TRANSLATED && depth[16][490] == 0);
	assert (pixels[27][240] == TRANSLATED && pixels[27][140] == BACKGROUND);
	assert (pixels[28][490] == BACKGROUND);
	assert (panel.origin[0] == 12 && panel.origin[1] == 2 && panel.origin[2] == 1);
	assert (panel.trivial_accept == 3);

	/* Clip through the right edge and blend, still ignoring the wall. */
	r_refdef.aliasvrectright = 480;
	SetupDraw (0, 0, MLS_FULLBRIGHT | DRF_TRANSLUCENT);
	depth[15][460] = 32767;
	PrepareAlias ();
	assert (pixels[15][460] == BLENDED && depth[15][460] == 32767);
	assert (pixels[15][490] == BACKGROUND);
	r_refdef.aliasvrectright = WIDTH;

	/* Both off settings restore original projection and depth handling. */
	for (int dist = 0; dist >= -1; dist--)
	{
		r_menupanel_dist.value = dist;
		SetupDraw (EF_HOLEY, 0, MLS_FULLBRIGHT);
		depth[15][490] = 32767;
		PrepareAlias ();
		assert (pixels[15][490] == BACKGROUND && depth[15][490] == 32767);
		assert (pixels[27][140] == TRANSLATED && depth[27][140] == 2730);
		assert (pixels[28][490] == TRANSLATED);
	}
	mesh.mdl.scale_origin[0] = 0;
	r_entdist.value = 0;
	VectorClear (modelorg);
	currententity = NULL;
}

static void CheckProjection (void)
{
	float side, up;

	/* A translated gun, depth 16, on a non-square-pixel world projection.
	 * At vertical FOV 90 both axes instead use HEIGHT/2 = 20 pixels. */
	aliasxcenter = WIDTH / 2;
	aliasycenter = HEIGHT / 2;
	r_refdef.vrect.width = WIDTH;
	r_refdef.vrect.height = HEIGHT;
	r_refdef.aliasvrectright = WIDTH;
	modelorg[1] = modelorg[2] = -4;
	mesh.vertices[0].v[2] = 8;
	mesh.vertices[2].v[1] = 16;
	r_fullbright.integer = 1;
	currententity = &cl.viewent;
	r_viewmodel_fov.value = 90;
	for (int fast = 0; fast <= 1; fast++)
	{
		currententity->trivial_accept = fast;
		Draw (0, 0, MLS_NONE);
		/* Vertices (255,5), (255,15), (235,15). */
		assert (pixels[6][254] == TRANSLATED && pixels[6][255] == BACKGROUND);
		assert (pixels[14][239] == TRANSLATED && pixels[15][239] == BACKGROUND);
	}
	currententity->trivial_accept = 0;
	r_refdef.aliasvrectright = 250;
	Draw (0, 0, MLS_NONE);
	assert (pixels[14][249] == TRANSLATED && pixels[14][251] == BACKGROUND);
	r_refdef.aliasvrectright = WIDTH;

	/* World, disabled and negative: (252,8), (252,16), (220,16). */
	for (int fov = 1; fov >= -1; fov--)
	{
		currententity = fov > 0 ? &cl_entities[1] : &cl.viewent;
		r_viewmodel_fov.value = fov;
		Draw (0, 0, MLS_NONE);
		assert (pixels[15][226] == TRANSLATED && pixels[15][252] == BACKGROUND);
		assert (pixels[6][254] == BACKGROUND);
	}

	r_viewmodel_fov.value = 1;
	R_GunProjectionScale (&side, &up);
	assert (fabs(side * xscale - 74.641) < 0.001 && fabs(up * yscale - 74.641) < 0.001);
	r_viewmodel_fov.value = 180;
	R_GunProjectionScale (&side, &up);
	assert (fabs(side * xscale - 1.7498) < 0.001 && fabs(up * yscale - 1.7498) < 0.001);
}

/* At depth 16, model Y = 160 projects to x = 0 and Y = 0 to x = width.
 * Normals on the left receive the full directional light, those on the
 * right receive none. Lit blends preserve the grade in the result. */
static void CheckWide (int width, int flags, int drawflags, int base)
{
	vec3_t direction = {-1, 0, 0};
	alight_t light = {5, 0, direction};
	const trivertx_t left[] = {{{16, 0, 32}, 143}, {{16, 0, 0}, 143}, {{16, 160, 0}, 52}};
	const trivertx_t right[] = {{{16, 160, 32}, 52}, {{16, 0, 32}, 143}, {{16, 0, 0}, 143}};
	const trivertx_t split[] = {{{16, 0, 32}, 143}, {{16, 160, 0}, 52}, {{16, 20, 30}, 143}};

	aliasxscale = width / 10;
	aliasxcenter = r_refdef.aliasvrectright = width;
	for (int i = 0; i < 3; i++)
	{
		/* Darkest ambient, brightest ambient, fullbright override. */
		r_fullbright.integer = i == 2;
		light.ambientlight = i == 1 ? 255 : 5;
		int expected = base + (i == 0 && flags != EF_SPECIAL_TRANS ? 62 : 0);

		memcpy (mesh.vertices, left, sizeof(left));
		SetupDraw (flags, 0, drawflags);
		R_AliasDrawModel (&light, false);
		assert (pixels[31][width / 32] == expected && pixels[31][width - 1] == expected);

		memcpy (mesh.vertices, right, sizeof(right));
		SetupDraw (flags, 0, drawflags);
		R_AliasDrawModel (&light, false);
		assert (pixels[0][width - 1] == expected && pixels[31][width - 1] == expected);

		/* The second left edge travels 392 pixels even at width 480. */
		memcpy (mesh.vertices, split, sizeof(split));
		SetupDraw (flags, 0, drawflags);
		R_AliasDrawModel (&light, false);
		assert (pixels[30][width / 16 - 1] == expected);
	}

	if (width == MAXWIDTH && flags != EF_SPECIAL_TRANS)
	{
		/* A 0..16000 gradient over 1280 pixels rounds up to 13 per pixel.
		 * Starting on the left overruns the dark end. Starting on the
		 * right underruns zero on the last scanline, then recovers. */
		r_fullbright.integer = 0;
		light.shadelight = 250;
		memcpy (mesh.vertices, right, sizeof(right));
		SetupDraw (flags, 0, drawflags);
		R_AliasDrawModel (&light, false);
		assert (pixels[0][128] == base + 6);
		assert (pixels[0][width - 1] == base + VID_GRADES - 1);

		memcpy (mesh.vertices, left, sizeof(left));
		SetupDraw (flags, 0, drawflags);
		R_AliasDrawModel (&light, false);
		assert (pixels[31][40] == base);
		assert (pixels[31][64] == base);	// 16000 - 1216 * 13 = 192
		assert (pixels[31][1240] == base + 60);
	}
}

int main (void)
{
	int i;
	for (i = 0; i < HEIGHT; i++)
	{
		d_scantable[i] = i * MAXWIDTH;
		zspantable[i] = depth[i];
	}
	for (i = 0; i < VID_GRADES; i++)
	{
		translations[256 * i + TEXEL] = translations[256 * i + TEXEL + 1] = TRANSLATED + i;
		blend[256 * (TRANSLATED + i) + BACKGROUND] = BLENDED + i;
	}
	blend[256 * TEXEL + BACKGROUND] = TINTED;
	transTable = blend;
	d_lightstylevalue[24 + MLS_TORCH] = 128;
	mainTransTable = blend;
	screenwidth = MAXWIDTH;
	vpn[0] = vup[2] = 1;
	vright[1] = -1;
	xscale = aliasxscale = 32;
	yscale = aliasyscale = 16;
	xcenter = aliasxcenter = 512;
	ycenter = aliasycenter = 32;
	r_refdef.fvrectright = WIDTH;
	r_refdef.fvrectbottom = HEIGHT;
	r_aliastransition = 32;
	r_fullbright.value = 1;
	r_model_alpha.value = -1;
	r_refdef.vrectright = r_refdef.aliasvrectright = WIDTH;
	r_refdef.vrectbottom = r_refdef.aliasvrectbottom = HEIGHT;

	CheckMinlight ();
	CheckOverbright ();
	CheckLightHistory ();
	CheckChasePitch ();
	CheckPanel ();
	CheckGroups ();

	currententity = &cl_entities[1];
	currententity->trivial_accept = 1;
	CheckLighting ();
	CheckOpacity (1);
	CheckOpacity (3);

	currententity->trivial_accept = 1;
	r_model_alpha.value = 0;
	r_fullbright.integer = 1;
	currententity->alpha = ENTALPHA_DEFAULT;
	CheckFlat (EF_SPECIAL_TRANS, 0, DRF_TRANSLUCENT, TINTED);
	CheckFlat (EF_TRANSPARENT, 0, MLS_NONE, BLENDED);
	CheckFlat (EF_HOLEY, 0, MLS_NONE, TRANSLATED);
	r_model_alpha.value = -1;
	CheckFlat (0, 0, DRF_TRANSLUCENT, BLENDED);

	/* The left edge advances two columns per row. Its horizontal
	 * depth contribution is 18/16, but the net step is only 5/32. */
	{
		finalvert_t verts[3] = {
			{.v = {10, 0, 0, 0, 0, 1 << 27}},
			{.v = {15, 2, 0, 0, 0, 15 << 27}},
			{.v = {14, 2, 0, 0, 0, 6 << 27}}
		};
		Draw (0, 0, MLS_NONE);
		r_affinetridesc.pfinalverts = verts;
		D_PolysetDraw ();
		assert (pixels[1][12] == TRANSLATED && depth[1][12] == 7168);

		/* Three columns per row pushes the vertical gradient out of
		 * range in either direction. The midpoint depth still fits. */
		verts[1].v[0] = 17;
		verts[2].v[0] = 16;
		D_PolysetDraw ();
		assert (pixels[1][13] == TRANSLATED && depth[1][13] == 7168);
		verts[1].v[5] = 6 << 27;
		verts[2].v[5] = 15 << 27;
		D_PolysetDraw ();
		assert (depth[1][13] == 16384);
	}

	/* Recursive subdivision draws the original vertices separately. */
	currententity->trivial_accept = 3;
	r_fullbright.integer = 0;
	{
		const int flags[] = {0, EF_HOLEY, EF_TRANSPARENT, 0};
		for (i = 0; i < 4; i++)
		{
			Draw (flags[i], 0, i == 3 ? DRF_TRANSLUCENT : MLS_NONE);
			assert (pixels[4][464] >= (i < 2 ? TRANSLATED : BLENDED));
			assert (pixels[4][464] < pixels[28][110]);
		}
	}
	r_fullbright.integer = 1;
	/* Only the first blend over BACKGROUND produces the expected color. */
	CheckFlat (EF_TRANSPARENT, 0, MLS_NONE, BLENDED);
	CheckFlat (EF_SPECIAL_TRANS, 0, MLS_NONE, TINTED);
	CheckFlat (0, 0, DRF_TRANSLUCENT, BLENDED);
	Draw (0, 0, MLS_NONE);
	assert (pixels[0][512] == TRANSLATED && pixels[32][32] == TRANSLATED);

	/* One RAPO UV shared by three positions, at the end of the model
	 * so ASan catches projection reading beyond the texture array. */
	mesh.header.stverts = offsetof(testmdl_t, st[2]);
	mesh.mdl.num_st_verts = 1;
	mesh.triangle[0].stindex[1] = mesh.triangle[0].stindex[2] = 0;
	Draw (0, 0, MLS_NONE);
	assert (pixels[4][464] == TRANSLATED);
	mesh.header.stverts = offsetof(testmdl_t, st);
	mesh.mdl.num_st_verts = 3;

	/* Back-skin seam: the original corner and subdivided interior
	 * must both use the second texel, not the transparent first. */
	mesh.mdl.skinwidth = 2;
	mesh.triangle[0].facesfront = 0;
	mesh.st[0].onseam = ALIAS_ONSEAM;
	mesh.texels[0] = 0;
	mesh.texels[1] = TEXEL;
	Draw (EF_HOLEY, 0, MLS_NONE);
	assert (pixels[0][512] == TRANSLATED && pixels[4][464] == TRANSLATED);
	mesh.st[0].onseam = 0;
	mesh.texels[0] = TEXEL;

	/* A culled triangle uses seam coordinates on all three shared
	 * vertices. The visible back skin face uses only non-seam UVs. */
	mesh.mdl.numtris = 2;
	mesh.st[1].onseam = ALIAS_ONSEAM;
	mesh.texels[1] = 0;
	mesh.triangle[1] = (mtriangle_t){.vertindex = {0, 1, 2}};
	mesh.triangle[0] = (mtriangle_t){.facesfront = 1, .vertindex = {0, 2, 1},
		.stindex = {1, 1, 1}};
	for (i = 0; i <= 1; i++)
	{
		currententity->trivial_accept = i;
		Draw (0, 0, MLS_NONE);
		assert (pixels[4][464] == TRANSLATED);
	}
	/* Recursive subdivision must not leave isolated corner pixels. */
	currententity->trivial_accept = 3;
	mesh.mdl.numtris = 1;
	Draw (0, 0, MLS_NONE);
	assert (pixels[0][512] == BACKGROUND && !depth[0][512]);
	mesh.triangle[0].vertindex[1] = 1;
	Draw (EF_TRANSPARENT, 0, MLS_NONE);
	assert (pixels[32][512] == BACKGROUND && !depth[32][512]);
	mesh.triangle[0] = (mtriangle_t){.facesfront = 1, .vertindex = {0, 1, 2},
		.stindex = {0, 1, 2}};
	mesh.st[1].onseam = 0;
	mesh.mdl.numtris = mesh.mdl.skinwidth = 1;

	/* Put the long negative-X slope on the second left edge. */
	currententity->trivial_accept = 1;
	mesh.vertices[1].v[1] = 240;
	mesh.vertices[2].v[1] = 80;
	mesh.vertices[2].v[2] = 24;
	Draw (0, 0, MLS_NONE);
	assert (pixels[28][89] == TRANSLATED);
	mesh.vertices[1].v[1] = 0;
	mesh.vertices[2].v[1] = 240;
	mesh.vertices[2].v[2] = 0;

	/* Near clipping leaves a quad with only its fourth point off the
	 * left edge. Clamping that point instead of clipping loses pixels. */
	currententity->trivial_accept = 0;
	mesh.vertices[0].v[0] = 4;
	mesh.vertices[0].v[2] = 6;
	mesh.vertices[2].v[0] = 8;
	Draw (0, 0, MLS_NONE);
	assert (pixels[25][10] == TRANSLATED && pixels[17][10] == BACKGROUND);
	mesh.vertices[0].v[0] = mesh.vertices[2].v[0] = 16;
	mesh.vertices[0].v[2] = 32;

	/* The gun uses the general path. Clip both right vertices, so the
	 * rasterizer also receives interpolated light from the clipper. */
	currententity = &cl.viewent;
	/* Keep the projection fixed while moving to depth 5.5. The gun's
	 * triple depth must survive both projection paths and subdivision. */
	for (i = 0; i < 3; i++)
		mesh.mdl.scale[i] = 5.5f / 16;
	for (i = 0; i <= 3; i = 2 * i + 1)
	{
		currententity->trivial_accept = i;
		Draw (0, 0, MLS_NONE);
		assert (depth[4][464] == 17873);
	}
	for (i = 0; i < 3; i++)
		mesh.mdl.scale[i] = 1;
	currententity->trivial_accept = 0;
	r_refdef.aliasvrectright = 480;
	CheckLighting ();
	assert (pixels[4][500] == BACKGROUND);
	CheckOpacity (0);
	CheckProjection ();

	VectorClear (modelorg);
	aliasycenter = 32;
	currententity = &cl_entities[1];
	currententity->trivial_accept = 1;
	for (i = 0; i < 2; i++)
	{
		int width = i ? MAXWIDTH : 480;
		CheckWide (width, 0, MLS_NONE, TRANSLATED);
		CheckWide (width, EF_HOLEY, MLS_NONE, TRANSLATED);
		CheckWide (width, 0, DRF_TRANSLUCENT, BLENDED);
		CheckWide (width, EF_SPECIAL_TRANS, MLS_NONE, TINTED);
		CheckWide (width, EF_TRANSPARENT, MLS_NONE, BLENDED);
		mesh.texels[0] = TEXEL + 1;
		CheckWide (width, EF_TRANSPARENT, MLS_NONE, TRANSLATED);
		mesh.texels[0] = TEXEL;
	}
	return 0;
}

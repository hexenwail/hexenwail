/* Exercise the renderer's view selection, including the real worldspawn
 * parser and the CPU shadow of the shader block. No GL context required. */
#include <assert.h>
#include "gl_fog.c"
#include "gl_uniforms.c"

/* The shared shader helper is scalar; exercise it on the same inputs as
 * the CPU glow path, including points well off the view axis. */
#define clamp(x, lo, hi) fminf(hi, fmaxf(lo, x))
#include "../shaders/fog.inc"
#undef clamp

client_state_t cl;
vec3_t vpn = {1, 0, 0};
vec3_t r_origin;
float skyfog = 0.5f;
static mleaf_t eye;
mleaf_t *r_viewleaf = &eye;
static qmodel_t world;

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list ap;
	(void)flags;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

static void Map (const char *name, char *entities)
{
	cl.worldmodel = &world;
	world.entities = entities;
	q_strlcpy(cl.mapname, name, sizeof(cl.mapname));
	Fog_NewMap ();
}

static void View (int contents, float r, float g, float b)
{
	eye.contents = contents;
	Fog_SetupFrame ();
	R_SetSkyWind (0.5f, 0.75f);
	R_SetFog (r_fog_density, r_fog_color);
	assert(fragparams.fog[0] == r && fragparams.fog[1] == g && fragparams.fog[2] == b);
	assert(!memcmp(fragparams.fog, fragparams.skyfog, sizeof(vec3_t)));
	assert(fragparams.skyfog[3] == skyfog);
}

static void Visibility (float depth, float expected)
{
	vec3_t offset = {depth, 100, 0};
	float radial = sqrtf(depth * depth + 10000);
	float fog = FogVisibility(radial, depth, fragparams.sky[2], fragparams.fog[3]);
	assert(fabsf(fog - expected) < 0.000001f);
	assert(fabsf(Fog_GlowVisibility(radial, offset) - expected) < 0.000001f);
}

static void BrushFog (void)
{
	/* A half-space within the model bounds. The second instance has
	 * the same hull, translated by four units. */
	static mplane_t plane = {.normal = {1, 0, 0}};
	static mnode_t solid = {.contents = CONTENTS_SOLID};
	static mnode_t air = {.contents = CONTENTS_EMPTY};
	static mnode_t node = {.plane = &plane, .children = {&solid, &air}};
	static dmodel_t models[2] = {[1] = {.mins = {-8,-8,-8}, .maxs = {8,8,8}}};
	world.nodes = &node;
	world.numnodes = 1;
	world.submodels = models;
	world.numsubmodels = 2;
	r_vfog.integer = 1;
	Map ("brush", "{ \"_fog\" \"0.25 1 0 0\" }\n"
	     "{ \"model\" \"*1\" \"_fog\" \"0.5 0 1 0\" \"classname\" \"trigger_fog\" }\n"
	     "{ \"classname\" \"trigger_fog\" \"_fog\" \"1 -2 0 2\" \"model\" \"*1\" \"origin\" \"4 0 0\" }\n"
	     "{ \"classname\" \"func_wall\" \"model\" \"*1\" \"_fog\" \"1 1 1 1\" }\n"
	     "{ \"classname\" \"trigger_fog\" \"model\" \"*1x\" \"_fog\" \"1 1 1 1\" }\n"
	     "{ \"classname\" \"trigger_fog\" \"model\" \"*1\" \"_fog\" \"nan 1 1 1\" }\n"
	     "{ \"classname\" \"trigger_fog\" \"model\" \"*1\" \"_fog\" \"1 1 1\" }\n"
	     "{ \"classname\" \"trigger_fog\" \"origin\" \"0 0\" \"model\" \"*1\" \"_fog\" \"1 1 1 1\" }");
	r_origin[0] = -1;
	View (CONTENTS_EMPTY, 1, 0, 0);
	r_origin[0] = 2;
	View (CONTENTS_EMPTY, 0, 1, 0);
	Visibility (0, expf(-10000.0f / (128 * 128)));
	r_origin[0] = 6;
	View (CONTENTS_EMPTY, 0, 0, 1);
	assert (fragparams.fog[3] == 1.0f / 64 && Fog_GetDensity () == 0.25f);

	Fog_Update (0.75f, 0, 1, 0, 4);
	cl.time += 2;
	View (CONTENTS_WATER, 0, 0, 1);
	gl_underwaterfog.integer = 1;
	View (CONTENTS_WATER, 0, 0, 0.75f);
	gl_underwaterfog.integer = 0;
	r_vfog.integer = 0;
	View (CONTENTS_EMPTY, 128.0f / 255, 128.0f / 255, 0);
	r_vfog.integer = 1;
	View (CONTENTS_EMPTY, 0, 0, 1);
	cl.time += 2;
	r_origin[0] = 16;
	View (CONTENTS_EMPTY, 0, 1, 0);
	assert (fragparams.fog[3] == 0.75f / 64);

	r_origin[0] = 2;
	Map ("clear", "{ \"fog\" \"1 1 0 0\" }\n"
	     "{ \"classname\" \"trigger_fog\" \"model\" \"*1\" \"_fog\" \"0 0 0 0\" }");
	Fog_SetupFrame ();
	assert (!r_fog_density && !fragparams.skyfog[3]);
	Map ("next", "{ \"_fog\" \"1 1 0 0\" }");
	View (CONTENTS_EMPTY, 1, 0, 0);
}

int main (void)
{
	fog_profile_t *air = &fog_profiles[FOG_AIR];
	fog_profile_t *water = &fog_profiles[FOG_WATER];
	fog_profile_t *lava = &fog_profiles[FOG_LAVA];
	fog_profile_t *slime = &fog_profiles[FOG_SLIME];
	Map ("demo1", "{ \"_fog\" \"0.5 1 0 0\" }");
	View (CONTENTS_EMPTY, 1, 0, 0);
	Visibility (0, expf(-10000.0f / (128 * 128)));
	gl_fogenable.integer = gl_fogautocolor.integer = 1;
	gl_fogstart.value = 50;
	air->end.value = 150;
	View (CONTENTS_EMPTY, 0.28f, 0.20f, 0.16f);
	Visibility (10, 1);
	Visibility (100, 0.5f);
	Visibility (200, 0);
	Fog_StartAdditive ();
	assert(!r_fog_color[0] && !r_fog_color[1] && !r_fog_color[2]);
	Fog_StopAdditive ();
	assert(!memcmp(r_fog_color, fragparams.fog, sizeof(vec3_t)));

	/* Only the client map changes, as on remote signon. */
	Map ("DeMo2_extra", "{}");
	View (CONTENTS_EMPTY, 0.30f, 0.14f, 0.10f);
	air->red.value = -1;
	air->green.value = 0.5f;
	air->blue.value = 2;
	gl_fogautocolor.integer = 0;
	View (CONTENTS_EMPTY, 0, 0.5f, 1);
	gl_fogautocolor.integer = 1;
	Map ("unknown", "{ \"fog\" \"0.25 0 1 0\" }");
	View (CONTENTS_EMPTY, 0, 0.5f, 1);
	air->end.value = 40;
	View (CONTENTS_EMPTY, 0, 0.5f, 1);
	Visibility (50.5f, 0.5f);
	assert(air->end.value == 40);

	/* The air override must not mask native underwater fog. */
	View (CONTENTS_WATER, 0, 1, 0);
	assert(fragparams.sky[2] == 0 && fragparams.fog[3] == 0.25f / 64);
	gl_underwaterfog.integer = 1;
	water->blue.value = lava->red.value = slime->green.value = 0.75f;
	water->end.value = 105;
	lava->end.value = 45;
	slime->end.value = 65;
	View (CONTENTS_WATER, 0, 0, 0.75f);
	Visibility (55, 0.5f);
	View (CONTENTS_LAVA, 0.75f, 0, 0);
	Visibility (25, 0.5f);
	View (CONTENTS_SLIME, 0, 0.75f, 0);
	Visibility (35, 0.5f);
	View (CONTENTS_EMPTY, 0, 0.5f, 1);

	/* A new authored fade during the override must keep running. */
	Fog_Update (0.75f, 0, 0, 1, 4);
	gl_fogenable.integer = 0;
	cl.time = 2;
	View (CONTENTS_WATER, 0, 0, 0.75f);
	View (CONTENTS_EMPTY, 0, 128.0f / 255, 128.0f / 255);
	Visibility (0, expf(-10000.0f / (128 * 128)));
	gl_underwaterfog.integer = 0;
	cl.time = 4;
	View (CONTENTS_SLIME, 0, 0, 1);
	assert(fragparams.sky[2] == 0 && fragparams.fog[3] == 0.75f / 64);
	Map ("village4", "{}");
	Fog_SetupFrame ();
	assert(fragparams.skyfog[3] == 0 && r_fog_density == 0);
	BrushFog ();
	puts("PASS: map, liquid and brush fog, sky, glows and authored fade restoration");
	return 0;
}

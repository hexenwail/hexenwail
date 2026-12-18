/* Render an in-memory MDL through the software alias and polyset paths (#1048). */
#include <assert.h>
#include <stddef.h>
#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"

client_state_t cl;
entity_t cl_entities[MAX_EDICTS], *currententity;
cvar_t r_fullbright, scr_fov, r_viewmodel_fov;
refdef_t r_refdef;
vec3_t r_origin, modelorg, vpn = {1, 0, 0}, vright = {0, -1, 0}, vup = {0, 0, 1};
float xscale = 32, yscale = 16;
float aliasxscale = 32, aliasyscale = 16, aliasxcenter = 512, aliasycenter = 32;
int d_lightstylevalue[256];
qboolean r_recursiveaffinetriangles = true;
int ubasestep, errorterm, erroradjustup, erroradjustdown;
byte globalcolormap[VID_GRADES * 256], lastglobalcolor, *lastsourcecolormap;
byte *transTable;

enum { WIDTH = 520, HEIGHT = 40, BACKGROUND = 11, TEXEL = 7, TRANSLATED = 80, BLENDED = 42 };
static byte pixels[HEIGHT][WIDTH], translations[VID_GRADES * 256], blend[256 * 256];
static short depth[HEIGHT][WIDTH];
byte *d_viewbuffer = pixels[0], *mainTransTable = blend;
short *d_pzbuffer = depth[0], *zspantable[MAXHEIGHT];
int screenwidth = WIDTH, d_zwidth = WIDTH, d_scantable[MAXHEIGHT];

typedef struct {
	aliashdr_t header;
	newmdl_t mdl;
	maliasskindesc_t skin;
	trivertx_t vertices[3];
	stvert_t st[3];
	mtriangle_t triangle;
	byte texels[MAX_SKIN_HEIGHT];
} testmdl_t;

/* At depth 16 these project to (512,0), (512,32), (32,32). The top
 * normal points along +X, the other two along -X. All sample one texel. */
static testmdl_t mesh = {
	.header = {
		.model = offsetof(testmdl_t, mdl), .skindesc = offsetof(testmdl_t, skin),
		.stverts = offsetof(testmdl_t, st), .triangles = offsetof(testmdl_t, triangle),
		.frames = {{.frame = offsetof(testmdl_t, vertices)}}
	},
	.mdl = {
		.scale = {1, 1, 1}, .numskins = 1, .skinwidth = 1, .skinheight = 1,
		.numverts = 3, .numtris = 1, .numframes = 1, .num_st_verts = 3
	},
	.skin = {.skin = offsetof(testmdl_t, texels)},
	.vertices = {{{16, 0, 32}, 52}, {{16, 0, 0}, 143}, {{16, 240, 0}, 143}},
	.triangle = {.facesfront = 1, .vertindex = {0, 1, 2}, .stindex = {0, 1, 2}},
	.texels = {TEXEL}
};
static qmodel_t model = {.cache = {.data = &mesh}};

void *Mod_Extradata (qmodel_t *mod) { return mod->cache.data; }
qpic_t *Draw_CachePic (const char *path) { abort (); }
void CON_Printf (unsigned int flags, const char *fmt, ...) { abort (); }
void Sys_Error (const char *error, ...) { abort (); }

static void Draw (int flags, int ex_flags, int drawflags)
{
	vec3_t direction = {-1, 0, 0};
	alight_t light = {64, 32, direction};

	model.flags = flags;
	model.ex_flags = ex_flags;
	currententity->model = &model;
	currententity->colormap = translations;
	currententity->abslight = 128;
	currententity->drawflags = drawflags;
	memset (pixels, BACKGROUND, sizeof(pixels));
	memset (depth, 0, sizeof(depth));
	R_AliasDrawModel (&light);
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

int main (void)
{
	int i;
	for (i = 0; i < HEIGHT; i++)
	{
		d_scantable[i] = i * WIDTH;
		zspantable[i] = depth[i];
	}
	for (i = 0; i < VID_GRADES; i++)
		translations[256 * i + TEXEL] = TRANSLATED + i;
	blend[256 * TRANSLATED + BACKGROUND] = BLENDED;
	d_lightstylevalue[24 + MLS_TORCH] = 128;
	r_fullbright.value = 1;
	r_refdef.vrectright = r_refdef.aliasvrectright = WIDTH;
	r_refdef.vrectbottom = r_refdef.aliasvrectbottom = HEIGHT;

	currententity = &cl_entities[1];
	currententity->trivial_accept = 1;
	CheckLighting ();

	/* Recursive subdivision draws the original vertices separately. */
	r_fullbright.integer = 1;
	currententity->trivial_accept = 3;
	Draw (0, 0, MLS_NONE);
	assert (pixels[0][512] == TRANSLATED && pixels[32][32] == TRANSLATED);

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

	/* The gun uses the general path. Clip both right vertices, so the
	 * rasterizer also receives interpolated light from the clipper. */
	currententity = &cl.viewent;
	r_refdef.aliasvrectright = 480;
	CheckLighting ();
	assert (pixels[4][500] == BACKGROUND);
	CheckProjection ();
	return 0;
}

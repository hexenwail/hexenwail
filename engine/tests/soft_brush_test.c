/* Project a brush through both face submitters and replay the real edge scan. */
#include <assert.h>
#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"
#include "common.c"
#include "model.c"

extern cvar_t r_brush_alpha, r_lavaalpha, r_slimealpha, r_telealpha, r_turbalpha;
client_state_t cl;
viddef_t vid;
cvar_t gl_waterwarp_amount, gl_waterwarp_speed, r_wateralpha;
int d_minmip;
float d_scalemip[3];
void (*d_drawspans)(espan_t *) = D_DrawSpans8;

enum { WIDTH = 14, HEIGHT = 4, BACKGROUND = 7, COLOR = 41, BLOCKER = 2 };
static byte pixels[WIDTH * HEIGHT], tint[65536], colormap[256];
static short depth[WIDTH * HEIGHT];
static edge_t edges[16];
static surf_t faces[4];
static mvertex_t verts[] = {{{1,0,4}}, {{13,0,4}}, {{13,-4,4}}, {{1,-4,4}}};
static medge_t lines[] = {{{0,0}}, {{0,1}}, {{1,2}}, {{2,3}}, {{3,0}}};
static int indices[] = {1,2,3,4};
static qmodel_t model = {.type = mod_brush, .edges = lines, .surfedges = indices};
static entity_t brush = {.model = &model, .drawflags = DRF_TRANSLUCENT};
static mplane_t plane = {.normal = {0,0,1}, .dist = 4};
static struct { texture_t header; byte texels[64 * 64]; } texture =
	{{.name = "rtex", .offsets = {sizeof(texture_t)}}, {13}};
static mtexinfo_t info = {.texture = &texture.header, .vecs = {{0.25f,0,0,0}}};
static msurface_t face = {.plane = &plane, .texinfo = &info, .numedges = 4, .extents = {4,1}};

/* A pre-lit four-texel gradient; the solid shortcut reads the base texel. */
surfcache_t *D_CacheSurface (msurface_t *s, int mip)
{
	static surfcache_t cache = {.width = 4, .data = {41,42,43,44}};
	assert (s == &face && mip == 0);
	return &cache;
}

void D_DrawSkyScans8 (espan_t *span) { (void)span; abort (); }
void VID_LockBuffer (void) { abort (); }
void VID_UnlockBuffer (void) { abort (); }
void S_ExtraUpdate (void) { abort (); }
void CON_Printf (unsigned int flags, const char *fmt, ...) { (void)flags; (void)fmt; abort (); }

enum { BRUSH, CLIPPED, WORLD };

static void LoadFace (const char *name)
{
	strcpy (texture.header.name, name);
	texture.header.content_class = 0;
	face.flags = 0;
	Mod_SetDrawingFlags (&face);
}

/* Load the face, then let the loader classify it from the leaves that
 * mark it, as Mod_LoadBrushModel does. */
static void LoadLiquid (const char *name, int contents)
{
	msurface_t other = {.flags = 0, .texinfo = &info};
	msurface_t *marks[] = {&other, &face};
	mleaf_t leafs[] = {
		{.contents = CONTENTS_EMPTY, .firstmarksurface = marks + 1, .nummarksurfaces = 1},
		{.contents = contents, .firstmarksurface = marks, .nummarksurfaces = 2},
		{.contents = CONTENTS_SLIME, .firstmarksurface = marks, .nummarksurfaces = 2}};
	qmodel_t world = {.leafs = leafs, .numleafs = 3};

	LoadFace (name);
	if (!contents)
		world.numleafs = 1;
	Mod_ClassifyLiquidTextures (&world);
	assert (texture.header.content_class == contents);
}

/* Positive partial coverage selects solid pixels, with tint between
 * them for water. Negative coverage selects tint only: -1 for the
 * native full tint or -8 for half the pixels tinted over clear water. */

static void Draw (int clipped, float opacity, byte alpha, int coverage)
{
	bedge_t list[4];
	edge_t saved_edges[16];
	surf_t saved_faces[4];
	int x, y;

	insubmodel = clipped != WORLD;
	currententity = insubmodel ? &brush : &r_worldentity;
	brush.alpha = alpha;
	r_brush_alpha.value = opacity;
	r_polycount = 0;
	R_BeginEdgeFrame ();
	if (clipped == CLIPPED)
	{
		for (x = 0; x < 4; x++)
		{
			list[x].v[0] = &verts[x];
			list[x].v[1] = &verts[(x+1) % 4];
			list[x].pnext = x < 3 ? &list[x+1] : NULL;
		}
		R_RenderBmodelFace (list, &face);
	}
	else
		R_RenderFace (&face, 0);
	assert (r_polycount == (coverage != 0));
	/* A hidden face must leave no edges referring to the next surface. */
	assert (edge_p == edges + (coverage ? 2 : 0));
	memcpy (saved_edges, edges, sizeof(edges));
	memcpy (saved_faces, faces, sizeof(faces));
	R_ScanEdges (false);
	assert (!!TransCount == (coverage != 0 && coverage != 16));
	if (TransCount)
	{
		/* Opaque entities behind the brush and one nearer pixel. */
		for (x = 0; x < WIDTH * HEIGHT; x++)
			depth[x] = 1024;
		depth[BLOCKER] = 16384;
		memcpy (edges, saved_edges, sizeof(edges));
		memcpy (faces, saved_faces, sizeof(faces));
		R_ScanEdges (true);
	}
	assert (brush.alpha == alpha);
	for (y = 0; y < HEIGHT; y++)
	{
		for (x = 0; x < WIDTH; x++)
		{
			int i = y * WIDTH + x;
			int inside = x >= 1 && x < 13 &&
				y >= -verts[0].position[1] && y < -verts[2].position[1];
			int blocked = i == BLOCKER && TransCount;
			int covered = coverage == 16 || coverage < 0 ||
				(coverage == 8 && (x+y) % 2 == 0) ||
				(coverage == 4 && x % 2 == 0 && y % 2 == 0);
			int color = COLOR + ((face.flags & (SURF_DRAWSOLID | SURF_DRAWTURB)) ? 0 : x / 4);
			int expected_z = TransCount ? (blocked ? 16384 : 1024) : inside && coverage == 16 ? 8192 : 0;
			if (inside && !blocked && TransCount && (face.flags & SURF_DRAWTURB))
			{
				if (coverage == -12 || coverage == -11)
					covered = (!(x & 1) && !(y & 1)) ||
						(coverage == -11 && x % 4 == 1 && y % 4 == 1);
				else if (coverage == -8)
					covered = (x+y) % 2 == 0;
				else
				{
					if (!covered)
						color += 50;
					covered = 1;
				}
				if (covered)
					expected_z = 8192;
			}
			if (coverage < 0)
				color += 50;
			if (!inside || !covered || blocked)
				color = BACKGROUND;
			if (pixels[i] != color || (expected_z ? depth[i] != expected_z : depth[i] >= 0))
			{
				fprintf (stderr, "clipped=%d flags=%d opacity=%g alpha=%u at (%d,%d): "
					"got color=%d depth=%d, expected %d %d\n", clipped, face.flags,
					opacity, alpha, x, y, pixels[i], depth[i], color, expected_z);
				abort ();
			}
		}
	}
}

int main (void)
{
	int i, clipped, solid;
	r_edges = edges;
	r_numallocatededges = 16;
	surfaces = faces;
	surf_max = faces + 4;
	r_pcurrentvertbase = verts;
	r_worldentity.model = &model;
	vright[0] = base_vright[0] = vup[1] = base_vup[1] = vpn[2] = base_vpn[2] = 1;
	xscale = yscale = 4;
	xscaleinv = yscaleinv = 0.25f;
	r_refdef.vrect.width = r_refdef.vrectright = r_refdef.fvrectright_adj = WIDTH;
	r_refdef.vrectbottom = r_refdef.fvrectbottom_adj = HEIGHT;
	r_refdef.vrectright_adj_shift20 = WIDTH << 20;
	screenwidth = d_zwidth = WIDTH;
	d_viewbuffer = pixels;
	d_pzbuffer = depth;
	r_clearcolor.integer = BACKGROUND;
	r_turbalpha.value = 1;	/* registered default */
	r_fullbright.integer = 1;
	vid.colormap = colormap;
	colormap[texture.texels[0]] = COLOR;
	mainTransTable = tint;
	for (i = COLOR; i < COLOR + 4; i++)
		tint[(i << 8) + BACKGROUND] = i + 50;

	for (clipped = 0; clipped <= 1; clipped++)
	{
		for (solid = 0; solid <= 1; solid++)
		{
			face.flags = solid ? SURF_DRAWSOLID : 0;
			Draw (clipped, -1, ENTALPHA_DEFAULT, -1);
			Draw (clipped, 0, ENTALPHA_DEFAULT, 0);
			Draw (clipped, 0.25f, ENTALPHA_DEFAULT, 4);
			Draw (clipped, 0.5f, ENTALPHA_DEFAULT, 8);
			Draw (clipped, 1, ENTALPHA_DEFAULT, 16);
			Draw (clipped, 2, ENTALPHA_DEFAULT, 16);
			Draw (clipped, 0, 128, 8);
			Draw (clipped, 0, 255, 16);
			Draw (clipped, 1, ENTALPHA_ZERO, 0);
			Draw (clipped, -1, ENTALPHA_DEFAULT, -1);
		}
		brush.drawflags = 0;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		Draw (clipped, 0, 128, 8);
		face.flags = SURF_TRANSLUCENT;
		Draw (clipped, -1, ENTALPHA_DEFAULT, -1);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 0);
		Draw (clipped, 0.5f, ENTALPHA_DEFAULT, 8);
		brush.drawflags = DRF_TRANSLUCENT;
		face.flags = 0;
		texture.header.name[0] = '{';
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		Draw (clipped, 0, 128, 8);
		texture.header.name[0] = 'r';
	}
	face.flags = SURF_TRANSLUCENT;
	Draw (WORLD, -1, ENTALPHA_DEFAULT, -1);
	Draw (WORLD, 0, ENTALPHA_DEFAULT, 0);
	Draw (WORLD, 0.5f, ENTALPHA_DEFAULT, 8);
	Draw (WORLD, 1, ENTALPHA_DEFAULT, 16);

	/* Replay a single translucent row at either scan boundary, then a
	 * middle band with opaque-only rows before and after it. */
	verts[2].position[1] = verts[3].position[1] = -1;
	Draw (WORLD, -1, ENTALPHA_DEFAULT, -1);
	verts[0].position[1] = verts[1].position[1] = 1 - HEIGHT;
	verts[2].position[1] = verts[3].position[1] = -HEIGHT;
	Draw (WORLD, -1, ENTALPHA_DEFAULT, -1);
	verts[0].position[1] = verts[1].position[1] = -1;
	verts[2].position[1] = verts[3].position[1] = 1 - HEIGHT;
	Draw (WORLD, -1, ENTALPHA_DEFAULT, -1);
	verts[0].position[1] = verts[1].position[1] = 0;
	verts[2].position[1] = verts[3].position[1] = -HEIGHT;

	/* Use the loader's flags through both edge passes, including for world
	 * geometry. Mod substrings are case-sensitive, stock prefixes aren't. */
	memset (texture.texels, COLOR, sizeof(texture.texels));
	for (clipped = BRUSH; clipped <= WORLD; clipped++)
	{
		static const char *const pools[] = {"*LOWLIGHT6", "*Rtex078b", "*blueice1", "*123456789glass"};
		r_transwater.integer = 1;
		r_wateralpha.value = 0.33f;
		for (i = 0; i < (int)(sizeof(pools) / sizeof(pools[0])); i++)
		{
			LoadFace (pools[i]);
			Draw (clipped, 0, ENTALPHA_DEFAULT, -1);
		}
		LoadFace ("*coldwater");
		r_wateralpha.value = 0.165f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -8);
		r_wateralpha.value = 0.33f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -1);
		r_wateralpha.value = 0.665f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 8);
		r_transwater.integer = 0;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		if (clipped != WORLD)
			Draw (clipped, 0, 128, 4);
		r_transwater.integer = 1;
		r_wateralpha.value = 1;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		if (clipped != WORLD)
		{
			Draw (clipped, 0, 128, 4);
			Draw (clipped, 0, ENTALPHA_ZERO, 0);
			r_wateralpha.value = 0.1f;
			Draw (clipped, 0, 255, -11);
		}
		r_wateralpha.value = 0.1f;
		LoadFace ("*rtex346");
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		LoadFace ("*COLDWATER");
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
	}
	LoadFace ("*BLACKwater");
	assert (face.flags == (SURF_DRAWBLACK | SURF_DRAWTILED));

	/* The other liquid controls, through both edge passes. Contents win
	 * over names; names classify only textures no liquid leaf marks. */
	for (clipped = BRUSH; clipped <= WORLD; clipped++)
	{
		r_transwater.integer = 1;
		r_wateralpha.value = 0.33f;
		r_lavaalpha.value = r_slimealpha.value = r_telealpha.value = 0;
		r_turbalpha.value = 1;

		/* Zero, the default, keeps lava and slime opaque. */
		LoadLiquid ("*rtex400", CONTENTS_LAVA);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		r_lavaalpha.value = 0.665f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 8);
		r_lavaalpha.value = 0.33f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -1);
		r_lavaalpha.value = 0.165f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -8);
		/* Water blending is a water switch; lava keeps its own. */
		r_transwater.integer = 0;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -8);
		r_transwater.integer = 1;
		if (clipped != WORLD)
		{
			/* Entity opacity scales the material's half-tint coverage. */
			Draw (clipped, 0, 128, -12);
			Draw (clipped, 0, 255, -8);
			Draw (clipped, 0, ENTALPHA_ZERO, 0);
			r_lavaalpha.value = 0;
			Draw (clipped, 0, 128, 4);
		}
		r_lavaalpha.value = 0;
		/* Marked water in a lava leaf is lava. */
		LoadLiquid ("*lowlight", CONTENTS_LAVA);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		LoadLiquid ("*lava1", CONTENTS_SLIME);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		r_slimealpha.value = 0.665f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 8);
		r_slimealpha.value = 0;

		/* Unclassified liquids fall back to their names. */
		LoadLiquid ("*LAVA1", 0);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		r_lavaalpha.value = 0.165f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -8);
		LoadLiquid ("*slime0", 0);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		r_slimealpha.value = 0.665f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 8);
		LoadLiquid ("*teleport", 0);
		r_telealpha.value = 0.665f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 8);
		r_telealpha.value = 0.165f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -8);
		if (clipped != WORLD)
			Draw (clipped, 0, 255, -8);
		r_telealpha.value = 2;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		LoadLiquid ("*rtex400", 0);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		r_turbalpha.value = 0.665f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 8);
		r_turbalpha.value = 0.165f;
		Draw (clipped, 0, ENTALPHA_DEFAULT, -8);

		/* The gold pool's water leaf keeps it opaque under every control. */
		r_wateralpha.value = r_lavaalpha.value = r_slimealpha.value = 0.1f;
		r_telealpha.value = r_turbalpha.value = 0.1f;
		LoadLiquid ("*rtex346", CONTENTS_WATER);
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
		/* Stock water still follows Water Alpha without a water leaf. */
		r_wateralpha.value = 0.165f;
		LoadLiquid ("*rtex078", 0);
		Draw (clipped, 0, ENTALPHA_DEFAULT, -8);
		r_transwater.integer = 0;
		Draw (clipped, 0, ENTALPHA_DEFAULT, 16);
	}

	/* Teleporters default to 70% (between the 4x4 test patterns), and the
	 * *BLACK vis blocker never enters the liquid path. */
	r_transwater.integer = 1;
	r_telealpha.value = 0;
	LoadLiquid ("*tele01", 0);
	{
		int coverage;
		brush_render_state_t state = R_SoftwareBrushRenderState (&r_worldentity, &face, &coverage);
		assert (state.visible && state.translucent && state.alpha == 0.7f);
		assert (coverage == R_WaterCoverage (0.7f) && coverage > 8 && coverage < 16);
		LoadLiquid ("*BLACK", 0);
		state = R_SoftwareBrushRenderState (&r_worldentity, &face, &coverage);
		assert (state.visible && !state.translucent && coverage == -1);
	}
	r_lavaalpha.value = r_slimealpha.value = r_telealpha.value = 0;
	r_turbalpha.value = 1;

	/* r_brush_alpha 0 does not suppress other materials on this entity. */
	r_brush_alpha.value = 0;
	for (i = 0; i < 4; i++)
	{
		const int flags[] = {SURF_DRAWTURB, SURF_DRAWTURB | SURF_TRANSLUCENT, SURF_DRAWSKY, SURF_DRAWBLACK};
		brush_render_state_t state;
		int coverage;
		brush.alpha = ENTALPHA_DEFAULT;
		face.flags = flags[i];
		state = R_SoftwareBrushRenderState (&brush, &face, &coverage);
		assert (state.visible);
		if (face.flags & SURF_DRAWTURB)
			assert (state.translucent == !!(face.flags & SURF_TRANSLUCENT));
		else
			assert (coverage < 0);
	}
	return 0;
}

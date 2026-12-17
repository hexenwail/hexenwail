#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mdl_warp_math.h"

/* The selector only needs program handles, not a GL context. */
typedef unsigned int GLuint;
typedef int GLint;
typedef int qboolean;
#include "gl_shader.h"

/*
 * r_softemu_mdl_warp leaves scenery-sized models perspective-correct.
 *
 * At r_softemu 3 the shipped r_softemu_mdl_warp -1 drew every alias model
 * affinely, and on Storm over Thyrion's fog_90.mdl -- an 18-triangle floor
 * plane under the mist in demo1's portal chamber -- the whole texture slid
 * across the floor as the view turned.  It came in with
 * "feat(renderer): r_softemu_mdl_warp -- affine texture mapping on models"
 * and was bisected there by the maintainer (0.8.0-beta.r27 good, r28 bad).
 *
 * Four parts:
 *   1. MdlWarp_Measure, the exact C Mod_ComputeAliasTriSize runs, on byte
 *      vertices and triangles laid out like trivertx_t / mtriangle_t;
 *   2. the rule, MdlWarp_Exempt, on the shapes the thresholds were measured
 *      from;
 *   3. program selection, including chrome, OIT and missing affine programs;
 *   4. the wiring, read from the engine sources as text (the
 *      lightmap_gutter_test.c pattern: gl_rmain.c and gl_model.c cannot link
 *      here).  Against the sources before the fix every wiring check fails.
 *
 * Usage: ./mdl_warp_test [engine source dir]
 */

static int failures;

static void Check (int ok, const char *what)
{
	if (!ok)
	{
		fprintf(stderr, "mdl_warp: FAIL: %s\n", what);
		failures++;
	}
}

static int Near (float a, float b, float eps)
{
	return fabsf(a - b) <= eps;
}

/* trivertx_t and mtriangle_t as the engine lays them out (gl_model.h). */
typedef struct { unsigned char v[3]; unsigned char lightnormalindex; } tv_t;
typedef struct { int facesfront; unsigned short vertindex[3]; unsigned short stindex[3]; } tri_t;

/* A (cx+1) x (cy+1) byte grid on one plane, two triangles per cell, measured
 * through MdlWarp_Measure with the given header scale and origin. */
static mdlwarp_measure_t MeasureGrid (int cx, int cy, int zbyte,
				      const float *scale, const float *origin)
{
	static tv_t	verts[256];
	static tri_t	tris[512];
	static float	scratch[512];
	int		x, y, nv = 0, nt = 0;

	for (y = 0; y <= cy; y++)
	{
		for (x = 0; x <= cx; x++)
		{
			verts[nv].v[0] = (unsigned char)(x * 255 / cx);
			verts[nv].v[1] = (unsigned char)(y * 255 / cy);
			verts[nv].v[2] = (unsigned char)zbyte;
			verts[nv].lightnormalindex = 0;
			nv++;
		}
	}
	for (y = 0; y < cy; y++)
	{
		for (x = 0; x < cx; x++)
		{
			unsigned short	a = (unsigned short)(y * (cx + 1) + x);
			unsigned short	b = (unsigned short)(a + 1);
			unsigned short	c = (unsigned short)(a + cx + 2);
			unsigned short	d = (unsigned short)(a + cx + 1);

			tris[nt].vertindex[0] = a; tris[nt].vertindex[1] = b; tris[nt].vertindex[2] = c; nt++;
			tris[nt].vertindex[0] = a; tris[nt].vertindex[1] = c; tris[nt].vertindex[2] = d; nt++;
		}
	}
	return MdlWarp_Measure(verts[0].v, sizeof(tv_t), nv,
			       (const unsigned char *)tris[0].vertindex, sizeof(tri_t), nt,
			       scale, origin, scratch);
}

static void TestMeasure (void)
{
	/* fog_90.mdl's own header scale and origin: bytes 0..255 span 576 x 1152
	 * units, z is flat.  A 3x3-cell grid of it has cells 192 x 384, so every
	 * triangle's longest edge is the cell diagonal. */
	const float	fogscale[3] = { 2.2588239f, 4.5176473f, 0.0039453f };
	const float	fogorigin[3] = { -288.0f, -576.0f, -1.0f };
	const float	diag = sqrtf(192.0f * 192.0f + 384.0f * 384.0f);
	mdlwarp_measure_t	m = MeasureGrid(3, 3, 0, fogscale, fogorigin);

	Check(Near(m.size, diag, 1.0f), "fog_90 grid measures its cell diagonal in model units (header scale applied)");
	Check(m.flat == 0.0f, "fog_90 grid is a perfect sheet");
	Check(MdlWarp_Exempt(m, 114, 0), "fog_90 as demo1 places it (scale 1.14) is exempt");

	/* The same grid at unit scale: 85 bytes a cell.  A measure that dropped
	 * the header scale would return this instead of the diagonal above. */
	{
		const float	one[3] = { 1, 1, 1 }, zero[3] = { 0, 0, 0 };
		mdlwarp_measure_t	u = MeasureGrid(3, 3, 0, one, zero);
		Check(Near(u.size, sqrtf(85.0f * 85.0f * 2.0f), 0.5f), "unit-scale grid measures in bytes");
	}

	/* A triangle naming a vertex past numverts is skipped, not read. */
	{
		tv_t	v[3] = { {{0,0,0},0}, {{3,0,0},0}, {{0,4,0},0} };
		tri_t	t[2] = { { 0, {0,1,2}, {0,0,0} }, { 0, {0,1,9}, {0,0,0} } };
		float	s[2];
		const float	one[3] = { 1, 1, 1 }, zero[3] = { 0, 0, 0 };
		mdlwarp_measure_t	r = MdlWarp_Measure(v[0].v, sizeof(tv_t), 3,
					(const unsigned char *)t[0].vertindex, sizeof(tri_t), 2, one, zero, s);
		Check(Near(r.size, 5.0f, 0.001f), "bad vertex index skipped; 3-4-5 triangle measures 5");
	}

	/* Nothing to measure: size 0, flat 1, never exempt. */
	{
		const float	one[3] = { 1, 1, 1 }, zero[3] = { 0, 0, 0 };
		mdlwarp_measure_t	e = MdlWarp_Measure(NULL, 4, 0, NULL, 16, 0, one, zero, NULL);
		Check(e.size == 0.0f && e.flat == 1.0f && !MdlWarp_Exempt(e, 0, 0),
		      "an empty model measures {0, 1} and is never exempt");
	}
}

static void TestRule (void)
{
	float			e[4];
	mdlwarp_measure_t	m;

	/* Median: odd, even, empty. */
	e[0] = 9; e[1] = 1; e[2] = 5;
	Check(MdlWarp_Median(e, 3) == 5.0f, "odd median");
	e[0] = 8; e[1] = 2; e[2] = 6; e[3] = 4;
	Check(MdlWarp_Median(e, 4) == 5.0f, "even median is the mean of the middle two");

	/* A creature: a fine mesh with a few long slivers (a spear, a cape).
	 * The median ignores the slivers; creatures are thick (flat >= 0.3). */
	{
		float	edges[512];
		int	i;

		for (i = 0; i < 500; i++)
			edges[i] = 4.0f + (float)(i % 7);
		for (; i < 512; i++)
			edges[i] = 300.0f;
		m.size = MdlWarp_Median(edges, 512);
		m.flat = 0.5f;
		Check(!MdlWarp_Exempt(m, 0, 0), "a creature with a few long slivers keeps the warp");
	}

	/* The largest creature measured (boss/chaosorb, 14.2; call it 15) keeps
	 * the warp even at the network byte's largest scale, 2.5x. */
	m.size = 15.0f; m.flat = 0.35f;
	Check(!MdlWarp_Exempt(m, 250, 0), "largest creature at max scale keeps the warp");

	/* Any shape: the threshold itself keeps the warp, just over does not. */
	m.flat = 0.5f;
	m.size = MDLWARP_MAX_TRI_EDGE;
	Check(!MdlWarp_Exempt(m, 100, 0), "exactly the size threshold keeps the warp");
	m.size = MDLWARP_MAX_TRI_EDGE + 1.0f;
	Check(MdlWarp_Exempt(m, 100, 0), "just over the size threshold is exempt");

	/* Sheets go at half the size: SoT bloodpool1 (2 tris, 53, flat 0) is
	 * exempt; a thick prop the same size (chest-like) keeps the warp. */
	m.size = 53.3f; m.flat = 0.0f;
	Check(MdlWarp_Exempt(m, 0, 0), "a 53-unit sheet (bloodpool1) is exempt");
	m.flat = 0.4f;
	Check(!MdlWarp_Exempt(m, 0, 0), "a 53-unit thick prop keeps the warp");
	m.size = MDLWARP_MAX_FLAT_TRI_EDGE; m.flat = 0.0f;
	Check(!MdlWarp_Exempt(m, 0, 0), "a sheet exactly at the sheet threshold keeps the warp");
	m.size = 40.0f; m.flat = MDLWARP_FLAT + 0.001f;
	Check(!MdlWarp_Exempt(m, 0, 0), "just thicker than a sheet is judged by size alone");
	m.flat = MDLWARP_FLAT;
	Check(MdlWarp_Exempt(m, 0, 0), "exactly the flatness bound counts as a sheet");

	/* Entity scale: 0 and 100 are 1.0; a uniform scale multiplies the size. */
	Check(MdlWarp_EntScale(0, 0) == 1.0f && MdlWarp_EntScale(100, 0) == 1.0f,
	      "scale bytes 0 and 100 both mean 1.0");
	m.size = 40.0f; m.flat = 0.5f;
	Check(!MdlWarp_Exempt(m, 100, 0) && MdlWarp_Exempt(m, 200, 0),
	      "a 40-unit prop scaled 2x crosses the threshold");
	m.size = 100.0f;
	Check(!MdlWarp_Exempt(m, 50, 0), "a 100-unit model scaled 0.5x keeps the warp");

	/* Non-uniform scale is measured at the model's own size. */
	Check(MdlWarp_Exempt(m, 50, MDLWARP_SCALE_TYPE_ZONLY),
	      "ZONLY 0.5x leaves a 100-unit plane's XY alone: still exempt");
	m.size = 40.0f;
	Check(!MdlWarp_Exempt(m, 200, MDLWARP_SCALE_TYPE_ZONLY) &&
	      !MdlWarp_Exempt(m, 200, MDLWARP_SCALE_TYPE_XYONLY),
	      "a non-uniform 2x does not exempt a 40-unit prop");
	Check(MdlWarp_Exempt(m, 200, MDLWARP_SCALE_TYPE_MASK),
	      "drawflags scale type 24 (both bits) reads as uniform, as the renderer does");

	/* Unmeasured (MD3/MD5 substitutes) keeps the cvar's answer. */
	m.size = 0.0f; m.flat = 1.0f;
	Check(!MdlWarp_Exempt(m, 250, 0), "an unmeasured model is never exempt");
}

static char *ReadFile (const char *dir, const char *rel)
{
	char	path[2048];
	FILE	*f;
	long	n;
	char	*buf;

	snprintf(path, sizeof(path), "%s/%s", dir, rel);
	f = fopen(path, "rb");
	if (!f)
	{
		fprintf(stderr, "mdl_warp: cannot open %s\n", path);
		failures++;
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = (char *)malloc((size_t)n + 1);
	if (fread(buf, 1, (size_t)n, f) != (size_t)n)
		n = 0;
	buf[n] = 0;
	fclose(f);
	return buf;
}

/* Calls of `name`, allowing whitespace before the parenthesis, and not as
 * the tail of a longer identifier. */
static int CountCalls (const char *src, const char *name)
{
	int		c = 0;
	size_t		len = strlen(name);
	const char	*p = src;

	while ((p = strstr(p, name)) != NULL)
	{
		const char	*q = p + len;
		int		ident_before = (p > src) && (isalnum((unsigned char)p[-1]) || p[-1] == '_');

		while (*q == ' ' || *q == '\t')
			q++;
		if (*q == '(' && !ident_before)
			c++;
		p += len;
	}
	return c;
}

/* Occurrences of `needle` that are not the head of a longer identifier. */
static int CountWord (const char *src, const char *needle)
{
	int		c = 0;
	size_t		len = strlen(needle);
	const char	*p = src;

	while ((p = strstr(p, needle)) != NULL)
	{
		char	after = p[len];

		if (!(isalnum((unsigned char)after) || after == '_'))
			c++;
		p += len;
	}
	return c;
}

/* A copy of the function whose definition starts with `sig`, up to the first
 * line that is just "}".  A forward declaration (`sig;`) is skipped.  NULL if
 * the definition is not there. */
static char *Body (const char *src, const char *sig)
{
	const char	*s = src, *e;
	size_t		len, siglen = strlen(sig);
	char		*copy;

	while ((s = strstr(s, sig)) != NULL && s[siglen] == ';')
		s += siglen;
	if (!s)
		return NULL;
	e = strstr(s, "\n}\n");
	len = e ? (size_t)(e - s) : strlen(s);
	copy = (char *)malloc(len + 1);
	memcpy(copy, s, len);
	copy[len] = 0;
	return copy;
}

/* `stmt` occurs in the body of `sig` as a statement of its own: with comments
 * blanked, the last code character before it is ';', '{' or '}'.  A guard
 * left after an `if (...)` whose own body was lost in a merge would become
 * that if's body instead -- which happened once, in this function. */
static int BodyStatement (const char *src, const char *sig, const char *stmt)
{
	char	*b = Body(src, sig), *p, *q;
	int	ok = 0;

	if (!b)
		return 0;
	for (p = b; (p = strstr(p, "/*")) != NULL; )
	{
		q = strstr(p + 2, "*/");
		if (!q)
			break;
		memset(p, ' ', (size_t)(q + 2 - p));
		p = q + 2;
	}
	p = strstr(b, stmt);
	if (p)
	{
		while (p > b && isspace((unsigned char)p[-1]))
			p--;
		ok = p > b && (p[-1] == ';' || p[-1] == '{' || p[-1] == '}');
	}
	free(b);
	return ok;
}

static int BodyHas (const char *src, const char *sig, const char *needle)
{
	char	*b = Body(src, sig);
	int	ok = b && strstr(b, needle) != NULL;

	free(b);
	return ok;
}

/* In the body of `sig`, `first` occurs and comes before `second`. */
static int BodyOrder (const char *src, const char *sig, const char *first, const char *second)
{
	char		*b = Body(src, sig);
	const char	*f, *s;
	int		ok;

	if (!b)
		return 0;
	f = strstr(b, first);
	s = strstr(b, second);
	ok = f && s && f < s;
	free(b);
	return ok;
}

static const char *EngineSourceDir (int argc, char **argv)
{
	static char	dir[1024];
	const char	*self = __FILE__, *tail;

	if (argc > 1)
		return argv[1];
#ifdef MDLWARP_TEST_ENGINE_SOURCE_DIR
	return MDLWARP_TEST_ENGINE_SOURCE_DIR;
#endif
	tail = strstr(self, "tests/");
	if (!tail)
		return "engine";
	snprintf(dir, sizeof(dir), "%.*s", (int)(tail - self - 1), self);
	if (!dir[0])
		return ".";
	return dir;
}

static void TestPrograms (void)
{
	glprogram_t plain = {.program = 1}, affine = {.program = 2}, chrome = {.program = 3}, both = {.program = 4};
	glprogram_t oit = {.program = 5}, oit_affine = {.program = 6}, oit_chrome = {.program = 7}, oit_both = {.program = 8};
	const gl_modelprograms_t passes[] = {
		{ &plain, &affine, &chrome, &both },
		{ &oit, &oit_affine, &oit_chrome, &oit_both }
	};

	Check(GL_SelectModelProgram(passes, 0, 1, 1) == &both,
	      "chrome does not suppress the skin's affine warp");
	Check(GL_SelectModelProgram(passes, 1, 1, 1) == &oit_both,
	      "a translucent warped chrome model still writes OIT outputs");
	Check(GL_SelectModelProgram(passes, 1, 0, 1) == &oit_chrome,
	      "scenery exemption keeps chrome and OIT, without warping");
	Check(GL_SelectModelProgram(passes, 1, 1, 0) == &oit_affine &&
	      GL_SelectModelProgram(passes, 0, 1, 0) == &affine,
	      "chrome off or no map: use the original affine programs");
	oit_both.program = 0;
	Check(GL_SelectModelProgram(passes, 1, 1, 1) == &oit_affine,
	      "a missing combined variant must not lose OIT or warp");
	oit_affine.program = 0;
	Check(GL_SelectModelProgram(passes, 1, 1, 1) == &oit_chrome &&
	      GL_SelectModelProgram(passes, 1, 1, 0) == &oit,
	      "affine fallback never crosses output passes");
	affine.program = both.program = 0;
	Check(GL_SelectModelProgram(passes, 0, 1, 1) == &chrome &&
	      GL_SelectModelProgram(passes, 0, 1, 0) == &plain,
	      "GLES keeps perspective chrome when the warp cvar is on");
}

static void TestWiring (const char *dir)
{
	char	*rmain = ReadFile(dir, "hexen2/gl_rmain.c");
	char	*model = ReadFile(dir, "h2shared/gl_model.c");
	char	*qdef = ReadFile(dir, "hexen2/quakedef.h");

	if (rmain)
	{
		Check(BodyHas(rmain, "static qboolean R_AliasWarp (const entity_t *e)",
			      "MdlWarp_Exempt (e->model->alias_warp, e->scale, e->drawflags)"),
		      "R_AliasWarp applies MdlWarp_Exempt to the entity's model, scale and drawflags");
		Check(BodyHas(rmain, "static const glprogram_t *R_AliasProgram (const entity_t *e)",
			      "R_AliasWarp(e)"),
		      "R_AliasProgram decides per entity");
		Check(BodyHas(rmain, "static const glprogram_t *R_SkeletalProgram (const entity_t *e)",
			      "R_AliasWarp(e)"),
		      "R_SkeletalProgram decides per entity");
		/* Every program choice passes its entity.  CountCalls tolerates the
		 * house `Func ()` spacing, so `R_AliasProgram ()` cannot slip by. */
		/* Every call passes the entity being drawn: the definition plus
		 * N calls written exactly `name(e)`.  R_AliasWarp(NULL) answers
		 * "warp", so a call with anything else would bypass the exemption. */
		Check(CountCalls(rmain, "R_AliasProgram") == 1 + CountWord(rmain, "R_AliasProgram(e)") &&
		      CountWord(rmain, "R_AliasProgram(e)") == 4,
		      "every R_AliasProgram call passes its entity (two per alias frame path)");
		Check(CountCalls(rmain, "R_SkeletalProgram") == 1 + CountWord(rmain, "R_SkeletalProgram(e)") &&
		      CountWord(rmain, "R_SkeletalProgram(e)") == 1,
		      "every R_SkeletalProgram call passes its entity");
		/* An extra site naming an affine program directly would bypass
		 * the per-entity decision. */
		Check(CountWord(rmain, "gl_shader_alias_np") + CountWord(rmain, "gl_shader_alias_np_oit") == 2,
		      "gl_shader_alias_np{,_oit} are named only in R_AliasProgram");
		Check(CountWord(rmain, "gl_shader_skeletal_np") + CountWord(rmain, "gl_shader_skeletal_np_oit") == 2,
		      "gl_shader_skeletal_np{,_oit} are named only in R_SkeletalProgram");
		Check(CountWord(rmain, "gl_shader_alias_inst_np") == 2,
		      "gl_shader_alias_inst_np is named only in the instanced draw");
		/* Frame-wide reads of the cvar decision: R_AliasWarp, the collector
		 * and the instanced draw.  The last is safe only because the
		 * collector hands exempt models back. */
		/* Before the instance slot is taken: a guard after it would draw
		 * the entity twice, once affine in the batch and once on the
		 * per-entity path (inst_collected is set only on a true return). */
		Check(BodyOrder(rmain, "static qboolean R_CollectAliasInstance (entity_t *e)",
				"R_SoftEmuMdlWarp() && !R_AliasWarp(e)",
				"inst = &alias_instances[num_alias_instances];"),
		      "the instanced collector hands exempt models back before taking a slot");
		Check(BodyStatement(rmain, "static qboolean R_CollectAliasInstance (entity_t *e)",
				    "if (R_SoftEmuMdlWarp() && !R_AliasWarp(e))"),
		      "the collector's warp guard is a statement of its own, not another if's body");
		Check(CountCalls(rmain, "R_SoftEmuMdlWarp") == 3,
		      "R_SoftEmuMdlWarp is called from R_AliasWarp, the collector and the instanced draw only");
		Check(CountCalls(rmain, "R_AliasWarp") == 4 && CountWord(rmain, "R_AliasWarp(e)") == 3,
		      "R_AliasWarp: its definition, each selector and the collector, each passing e");
		free(rmain);
	}
	if (model)
	{
		/* Cleared after the slot is claimed and BEFORE any loader runs: a
		 * reset after the loaders would zero every measure just taken. */
		Check(BodyOrder(model, "static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash)",
				"loadmodel = mod;", "mod->alias_warp.size = 0.0f;") &&
		      BodyOrder(model, "static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash)",
				"mod->alias_warp.size = 0.0f;", "Mod_TryEnhancedModel (mod,") &&
		      BodyOrder(model, "static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash)",
				"mod->alias_warp.size = 0.0f;", "Mod_LoadAliasModelNew (mod, buf);"),
		      "Mod_LoadModel clears the measure before any loader (MD3/MD5 substitutes, evicted reloads)");
		/* The call site's arguments, exactly: pose 0's xyz bytes, the pose
		 * vertex index (not the ST index), and the header scale and origin
		 * -- each of which TestMeasure shows changes the answer. */
		{
			const char	*sig = "static void Mod_ComputeAliasTriSize (qmodel_t *mod, const aliashdr_t *hdr)";
			Check(BodyHas(model, sig, "(const unsigned char *)poseverts[0]->v, sizeof(trivertx_t), hdr->numverts,"),
			      "the loader measures pose 0's vertices");
			Check(BodyHas(model, sig, "(const unsigned char *)triangles[0].vertindex, sizeof(mtriangle_t),"),
			      "the loader measures through the pose vertex index, not stindex");
			Check(BodyHas(model, sig, "hdr->scale, hdr->scale_origin, scratch);"),
			      "the loader applies the header scale and origin");
		}
		Check(BodyOrder(model, "static void Mod_LoadAliasModelNew (qmodel_t *mod, void *buffer)",
				"Mod_ComputeAliasTriSize (mod, pheader);", "Hunk_FreeToLowMark (start);"),
		      "Mod_LoadAliasModelNew measures before freeing the pose data");
		Check(BodyOrder(model, "static void Mod_LoadAliasModel (qmodel_t *mod, void *buffer)",
				"Mod_ComputeAliasTriSize (mod, pheader);", "Hunk_FreeToLowMark (start);"),
		      "Mod_LoadAliasModel measures before freeing the pose data");
		free(model);
	}
	if (qdef)
	{
		Check(strstr(qdef, "#define SCALE_TYPE_MASKIN\t\t24") != NULL &&
		      strstr(qdef, "#define SCALE_TYPE_XYONLY\t\t8") != NULL &&
		      strstr(qdef, "#define SCALE_TYPE_ZONLY\t\t16") != NULL,
		      "MDLWARP_SCALE_TYPE_* match quakedef.h's SCALE_TYPE_*");
		free(qdef);
	}
}

int main (int argc, char **argv)
{
	TestMeasure();
	TestRule();
	TestPrograms();
	TestWiring(EngineSourceDir(argc, argv));
	if (failures)
	{
		fprintf(stderr, "mdl_warp: %d failure(s)\n", failures);
		return 1;
	}
	printf("mdl_warp: all checks passed\n");
	return 0;
}

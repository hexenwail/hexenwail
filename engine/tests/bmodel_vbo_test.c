/*
 * bmodel_vbo_test.c -- brush models from their own .bsp are drawn (#1167)
 *
 * Two bugs hid Quake's maps/b_explob.bsp exploding box and the maps/b_*.bsp
 * item boxes:
 *
 * 1. R_BuildWorldVBO built the shared brush VBO from cl.worldmodel alone.
 *    Inline "*N" submodels share the world's surfaces, so they were in it;
 *    a model loaded from its own .bsp has surfaces of its own, which kept
 *    vbo_numtris 0, and every VBO draw path (instanced, batched, desktop
 *    and GLES) skipped all of them.
 * 2. With that fixed, Quake-palette fullbright masks lit the whole face:
 *    Mod_LoadFullbrightTexture left the non-glowing texels transparent
 *    black, GL_Upload32 floods every transparent texel of an RGBA upload
 *    with its nearest opaque colour, and the world shaders add the mask's
 *    rgb without reading alpha.
 *
 * The model selection is header-only (bmodel_vbo.h) and is driven here
 * directly.  Both renderer sites live in TUs that cannot link without SDL
 * and the GL backend, so -- the lightmap_gutter_test.c pattern -- they are
 * pinned against the source text.
 *
 * Usage: ./bmodel_vbo_test [gl_rsurf.c] [gl_model.c]
 * With no arguments the paths resolve from the engine source dir (CMake
 * passes it; plain cc falls back to __FILE__).  The arguments let it run
 * against another copy of the sources, e.g. the pre-#1167 ones as a
 * negative control.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bmodel_vbo.h"

static int failures;

#define CHECK(cond, what) do { if (!(cond)) { printf ("FAIL: %s\n", what); failures++; } } while (0)

static const char *EngineSourceDir (void)
{
#ifdef BMODEL_VBO_TEST_ENGINE_SOURCE_DIR
	return BMODEL_VBO_TEST_ENGINE_SOURCE_DIR;
#else
	static char	dir[1024];
	const char	*self = __FILE__;
	const char	*tail = strstr (self, "tests/");
	size_t		len;

	if (!tail || tail == self)
		return ".";
	len = (size_t)(tail - self) - 1;
	if (len >= sizeof(dir))
		return ".";
	memcpy (dir, self, len);
	dir[len] = '\0';
	return dir;
#endif
}

static char *ReadSource (const char *given, const char *relative)
{
	char	path[1024];
	FILE	*f;
	long	size;
	char	*text;

	if (given)
		snprintf (path, sizeof(path), "%s", given);
	else
		snprintf (path, sizeof(path), "%s/%s", EngineSourceDir (), relative);
	f = fopen (path, "rb");
	if (!f)
	{
		printf ("FAIL: cannot open %s\n", path);
		return NULL;
	}
	if (fseek (f, 0, SEEK_END) != 0 || (size = ftell (f)) < 0 || fseek (f, 0, SEEK_SET) != 0)
	{
		fclose (f);
		return NULL;
	}
	text = (char *) malloc ((size_t)size + 1);
	if (text && fread (text, 1, (size_t)size, f) != (size_t)size)
	{
		free (text);
		text = NULL;
	}
	if (text)
		text[size] = '\0';
	fclose (f);
	return text;
}

/* A top-level function's body: from its definition to the first "\n}". */
static int Body (const char *text, const char *signature, const char **start, const char **end)
{
	const char *s = strstr (text, signature);

	if (!s)
		return 0;
	*start = s;
	*end = strstr (s, "\n}");
	if (!*end)
		*end = s + strlen (s);
	return 1;
}

static int InBody (const char *start, const char *end, const char *needle)
{
	const char *hit = strstr (start, needle);

	return hit && hit < end;
}

static void TestSelection (void)
{
	/* e1m1 under -quakeprogs, abridged: the world, two of its submodels,
	 * an alias model, three external boxes, then the end of the list. */
	const char *names[] = {
		NULL, "maps/e1m1.bsp", "*1", "*2", "progs/soldier.mdl",
		"maps/b_explob.bsp", "maps/b_bh25.bsp", "maps/b_shell0.bsp",
		NULL, "maps/b_never.bsp"
	};
	const int is_brush[] = { 0, 1, 1, 1, 0, 1, 1, 1, 0, 1 };
	const int count = (int)(sizeof(names) / sizeof(names[0]));
	int	out[10], n;

	n = BModel_ExternalSlots (names, is_brush, count, 1, out);
	CHECK (n == 3, "three external .bsp models are selected");
	CHECK (n >= 1 && out[0] == 5, "b_explob.bsp is selected");
	CHECK (n >= 2 && out[1] == 6, "b_bh25.bsp is selected, in precache order");
	CHECK (n >= 3 && out[2] == 7, "b_shell0.bsp is selected");

	/* A Hexen II map: inline submodels only, so the VBO is the world's. */
	{
		const char *h2[] = { NULL, "maps/village1.bsp", "*1", "*2", "models/torch.mdl" };
		const int h2b[] = { 0, 1, 1, 1, 0 };
		CHECK (BModel_ExternalSlots (h2, h2b, 5, 1, out) == 0,
		       "a Hexen II map adds nothing to the world's VBO");
	}

	/* The world is never listed twice, wherever its slot is. */
	{
		const char *w[] = { NULL, "maps/b_explob.bsp", "maps/start.bsp" };
		const int wb[] = { 0, 1, 1 };
		n = BModel_ExternalSlots (w, wb, 3, 2, out);
		CHECK (n == 1 && out[0] == 1, "the world's own slot is skipped");
	}

	CHECK (!BModel_OwnsSurfaces ("*12", 1), "an inline submodel owns no surfaces");
	CHECK (!BModel_OwnsSurfaces ("progs/player.mdl", 0), "an alias model is not a brush model");
	CHECK (!BModel_OwnsSurfaces ("", 1), "an empty name is skipped");
	CHECK (BModel_OwnsSurfaces ("maps/b_explob.bsp", 1), "an external .bsp owns its surfaces");
}

static void TestRenderer (const char *gl_rsurf)
{
	const char *s, *e;

	if (!Body (gl_rsurf, "static int R_VBOModels (qmodel_t **out)", &s, &e))
	{
		printf ("FAIL: R_VBOModels not found in gl_rsurf.c\n");
		failures++;
		return;
	}
	CHECK (InBody (s, e, "out[0] = cl.worldmodel;"),
	       "R_VBOModels puts the world first, so its index ranges do not move");
	CHECK (InBody (s, e, "BModel_ExternalSlots"),
	       "R_VBOModels selects the external brush models through bmodel_vbo.h");

	if (!Body (gl_rsurf, "void R_BuildWorldVBO (void)\n{", &s, &e))
	{
		printf ("FAIL: R_BuildWorldVBO not found in gl_rsurf.c\n");
		failures++;
		return;
	}
	CHECK (InBody (s, e, "R_VBOModels (models)"),
	       "R_BuildWorldVBO walks every brush model, not cl.worldmodel alone");
	CHECK (!InBody (s, e, "qmodel_t	*m = cl.worldmodel;"),
	       "R_BuildWorldVBO no longer builds from the world model only");
}

static void TestFullbrightMask (const char *gl_model)
{
	const char *s, *e;

	if (!Body (gl_model, "static GLuint Mod_LoadFullbrightTexture (const char *name,", &s, &e))
	{
		printf ("FAIL: Mod_LoadFullbrightTexture not found in gl_model.c\n");
		failures++;
		return;
	}
	CHECK (InBody (s, e, "(gl_quakepalette[data[i]] | MASK_a) : MASK_a;"),
	       "Quake fullbright masks are opaque black where nothing glows");
	CHECK (!InBody (s, e, "(gl_quakepalette[data[i]] | MASK_a) : 0;"),
	       "Quake fullbright masks have no transparent texels for GL_Upload32 to flood");
}

int main (int argc, char **argv)
{
	char	*gl_rsurf, *gl_model;

	TestSelection ();

	gl_rsurf = ReadSource (argc > 1 ? argv[1] : NULL, "hexen2/gl_rsurf.c");
	gl_model = ReadSource (argc > 2 ? argv[2] : NULL, "h2shared/gl_model.c");
	if (!gl_rsurf || !gl_model)
		failures++;
	else
	{
		TestRenderer (gl_rsurf);
		TestFullbrightMask (gl_model);
	}
	free (gl_rsurf);
	free (gl_model);

	if (failures)
	{
		printf ("bmodel_vbo_test: %d failure(s)\n", failures);
		return 1;
	}
	printf ("bmodel_vbo_test: all checks passed\n");
	return 0;
}

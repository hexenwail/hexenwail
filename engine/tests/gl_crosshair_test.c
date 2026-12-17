/* Exercise GL/GLES crosshairs through quad submission, without a GL context (#933). */
#include <assert.h>
#include <float.h>
#include "gl_draw.c"
#include "gl_texteff.c"

viddef_t vid;
vrect_t scr_vrect;
cvar_t crosshair, crosshaircolor, cl_crossx, cl_crossy;
int glx, gly, glwidth, glheight;
unsigned int d_8to24table[256];
glprogram_t gl_shader_2d;

static int vertices, draws, projections;
static float xy[4][2];
static GLuint texture;

void GL_ImmVertex2f (float x, float y)
{
	assert (vertices < 4);
	xy[vertices][0] = x;
	xy[vertices][1] = y;
	vertices++;
}

void GL_ImmEnd (GLenum mode, const glprogram_t *shader)
{
	assert (currentcanvas == CANVAS_CROSSHAIR);
	assert (mode == GL_QUADS && vertices == 4 && shader == &gl_shader_2d);
	draws++;
}

void GL_Ortho (double l, double r, double b, double t, double n, double f)
{
	assert (l == 0 && t == 0 && n < f);
	if (currentcanvas == CANVAS_CROSSHAIR)
		assert (r == 400 && b == 300);
	else
		assert (currentcanvas == CANVAS_DEFAULT && r == vid.width && b == vid.height);
	projections++;
}

void R_BindTextureSlot (GLuint slot, GLuint tex) { assert (!slot); texture = tex; }
void R_SetViewport (int x, int y, int w, int h) { assert (!x && !y && w == glwidth && h == glheight); }
void GL_MatrixMode (int mode) { assert (mode == GL_MAT_PROJECTION || mode == GL_MAT_MODELVIEW); }
void GL_LoadIdentity (void) {}
void GL_ImmBegin (void) { assert (!vertices); }
void GL_ImmColor4ubv (const unsigned char *c) { assert (c); }
void GL_ImmColor4f (float r, float g, float b, float a) { assert (r == 1 && g == 1 && b == 1 && a == 1); }
void GL_ImmTexCoord2f (float s, float t) { assert (s >= 0 && s <= 1 && t >= 0 && t <= 1); }
void R_TexSetWrap (GLenum target, GLuint tex, GLint wrap) { assert (target == GL_TEXTURE_2D && tex == texture && wrap == GL_CLAMP_TO_EDGE); }
void R_SetBlend (qboolean enable) { (void)enable; }
void GL_SetAlphaThreshold (float threshold) { assert (threshold >= 0 && threshold <= 1); }

static void Draw (float dx, float dy)
{
	vertices = draws = projections = 0;
	texture = 0;
	cl_crossx.value = dx;
	cl_crossy.value = dy;
	Draw_Crosshair ();
	assert (currentcanvas == CANVAS_DEFAULT);
}

static void Check (float dx, float dy, GLuint tex, int x, int y, int w, int h)
{
	Draw (dx, dy);
	assert (draws == 1 && texture == tex);
	assert (xy[0][0] == x && xy[0][1] == y);
	assert (xy[1][0] == x + w && xy[1][1] == y);
	assert (xy[2][0] == x + w && xy[2][1] == y + h);
	assert (xy[3][0] == x && xy[3][1] == y + h);
}

static void Reject (float dx, float dy)
{
	Draw (dx, dy);
	assert (!projections && !vertices && !draws);
}

int main (void)
{
	vid.width = 800;
	vid.height = 600;
	glwidth = 1600;
	glheight = 1200;
	scr_crosshairscale.value = 4;
	scr_vrect.x = 31;
	scr_vrect.y = 51;
	scr_vrect.width = 437;
	scr_vrect.height = 439;
	GL_SetCanvas (CANVAS_DEFAULT);

	/* View centre (249,270) maps to (124,135) before offset truncation. */
	char_texture = 1;
	cs_texture = 2;
	crosshair.integer = 1;
	Check (-2.75f, 3.75f, char_texture, 118, 134, 8, 8);
	Check (-127, 167, char_texture, -7, 298, 8, 8);
	crosshair.integer = 2;
	Check (2.75f, -3.75f, cs_texture, 119, 125, 16, 16);
	Check (282, -143, cs_texture, 399, -15, 16, 16);

	/* The last float below 2^31 fits alone, but overflows at the right
	 * vertex on x, or when adding the centre itself on y. */
	for (; crosshair.integer; crosshair.integer--)
	{
		Reject (2147483520.0f, 0);
		Reject (0, 2147483520.0f);
		Reject (2147483648.0f, 0);
		Reject (0, -2147483904.0f);
		Reject (FLT_MAX, 0);
		Reject (0, -FLT_MAX);
		Reject (NAN, 0);
		Reject (0, INFINITY);
		Reject (-INFINITY, 0);
	}

	/* The image reaches into the canvas well beyond either built-in. */
	crosshair.integer = 1;
	cross_count = 1;
	cross_tex[0] = 3;
	cross_w[0] = 32;
	cross_h[0] = 24;
	crosshair_image.integer = 0;
	crosshair_image_size.value = 2;
	crosshair_image_alpha.value = 1;
	crosshair_image_pixels.string = "";
	Check (-148, 185, cross_tex[0], -56, 296, 64, 48);
	Reject (0, NAN);
	Reject (FLT_MAX, 0);

	/* A centre near zero leaves no room to subtract the left edge. */
	scr_vrect.x = 0;
	scr_vrect.width = 8;
	Reject (-2147483648.0f, 0);
	return 0;
}

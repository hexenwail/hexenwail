/* Exercise GL/GLES crosshairs through quad submission, without a GL context (#933). */
#include <assert.h>
#include <float.h>
#include "gl_draw.c"
#include "gl_texteff.c"
#define GL_ImmBegin BeginUnchecked
#define GL_SetAlphaThreshold SetUnchecked
#define GL_ImmEnd DriverEnd
#include "gl_vbo.c"
#undef GL_ImmEnd
#undef GL_SetAlphaThreshold
#undef GL_ImmBegin

viddef_t vid;
vrect_t scr_vrect;
cvar_t crosshair, crosshaircolor, cl_crossx, cl_crossy;
int glx, gly, glwidth, glheight;
unsigned int d_8to24table[256];
glprogram_t gl_shader_2d;

static int draws, projections;
static GLuint texture;

void GL_ImmBegin (void)
{
	assert (!imm_count);
	BeginUnchecked ();
}

void GL_SetAlphaThreshold (float threshold)
{
	assert (threshold >= 0 && threshold <= 1);
	SetUnchecked (threshold);
}

void GL_ImmEnd (GLenum mode, const glprogram_t *shader)
{
	assert (currentcanvas == CANVAS_CROSSHAIR || currentcanvas == CANVAS_MENU);
	assert (mode == GL_QUADS && imm_count == 4 && shader == &gl_shader_2d);
	for (int i = 0; i < imm_count; i++)
	{
		const immvert_t *v = &imm_buffer[i];
		assert (v->texcoord[0] >= 0 && v->texcoord[0] <= 1);
		assert (v->texcoord[1] >= 0 && v->texcoord[1] <= 1);
		if (texture != cs_texture)
			assert (v->color[0] == 1 && v->color[1] == 1 && v->color[2] == 1);
	}
	imm_count = 0;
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
void R_TexSetWrap (GLenum target, GLuint tex, GLint wrap) { assert (target == GL_TEXTURE_2D && tex == texture && wrap == GL_CLAMP_TO_EDGE); }
void R_SetBlend (qboolean enable) { (void)enable; }

static void Draw (float dx, float dy)
{
	assert (!imm_count);
	draws = projections = 0;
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
	assert (imm_buffer[0].pos[0] == x && imm_buffer[0].pos[1] == y);
	assert (imm_buffer[1].pos[0] == x + w && imm_buffer[1].pos[1] == y);
	assert (imm_buffer[2].pos[0] == x + w && imm_buffer[2].pos[1] == y + h);
	assert (imm_buffer[3].pos[0] == x && imm_buffer[3].pos[1] == y + h);
}

static void Reject (float dx, float dy)
{
	Draw (dx, dy);
	assert (!projections && !imm_count && !draws);
}

static void Preview (GLuint tex, int w, int h, float alpha)
{
	currentcanvas = CANVAS_MENU;
	assert (!imm_count);
	draws = 0;
	Draw_CrosshairPreview (276, 140, 64);
	Draw_FlushCharBatch ();
	assert (currentcanvas == CANVAS_MENU);
	assert (draws == 1 && texture == tex);
	assert (imm_buffer[0].pos[0] == 276 - w/2 && imm_buffer[0].pos[1] == 140 - h/2);
	assert (imm_buffer[2].pos[0] == 276 + w/2 && imm_buffer[2].pos[1] == 140 + h/2);
	if (tex != char_texture.texnum)
		assert (imm_buffer[0].color[3] == alpha);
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
	char_texture = (drawatlas_t){1, CONCHARS_W, CONCHARS_H};
	cs_texture = 2;
	crosshair.integer = 1;
	Check (-2.75f, 3.75f, char_texture.texnum, 118, 134, 8, 8);
	Check (-127, 167, char_texture.texnum, -7, 298, 8, 8);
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

	/* Menu and sight scale independently. A fixed pixel size is not
	 * multiplied by either; native sizes are reduced only to fit. */
	glwidth = 320;
	glheight = 240;
	scr_crosshairscale.value = 1;
	crosshair_image_alpha.value = 0.35f;
	Preview (3, 64, 48, 0.35f);
	crosshair_image_size.value = 8;
	Preview (3, 64, 48, 0.35f);
	crosshair_image_pixels.string = "48";
	crosshair_image_pixels.value = 48;
	scr_crosshairscale.value = 2;
	Preview (3, 48, 48, 0.35f);
	crosshair_image_alpha.value = 0;
	draws = 0;
	Draw_CrosshairPreview (276, 140, 64);
	assert (!draws);

	/* Missing on gamedir switch: show the actual built-in fallback. A
	 * reload must sample the new texture, never a cached menu handle. */
	cross_count = 0;
	Preview (char_texture.texnum, 8, 8, 1);
	cross_count = 1;
	cross_tex[0] = 4;
	crosshair_image_alpha.value = 1;
	glwidth = 1280;
	glheight = 960;
	scr_menuscale.integer = 2;
	Preview (4, 24, 24, 1);
	return 0;
}

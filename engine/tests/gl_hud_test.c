/* HUD sampler changes and quad coverage at the renderer boundary (#941). */
#include <assert.h>
#include "gl_draw.c"

viddef_t vid;
int glwidth, glheight;
glprogram_t gl_shader_2d;

static GLuint bound;
static GLint filters[5];
static int vertices, draws;
static float uv[4][2], opacity, cutoff = 0.666f;
static qboolean blending;

void R_BindTextureSlot (GLuint slot, GLuint tex)
{
	assert (!slot && tex < 5);
	bound = tex;
}

void R_TexSetFilter (GLenum target, GLuint tex, GLint min, GLint mag)
{
	assert (target == GL_TEXTURE_2D && tex == bound && min == mag);
	filters[tex] = min;
}

void R_TexSetWrap (GLenum target, GLuint tex, GLint wrap)
{
	assert (target == GL_TEXTURE_2D && tex == bound);
	assert (wrap == GL_CLAMP_TO_EDGE || wrap == GL_REPEAT);
}

void GL_Ortho (double l, double r, double b, double t, double n, double f)
{
	assert (l == 0 && t == 0 && r == UI_CANVAS_WIDTH && b == UI_SBAR_CANVAS_HEIGHT && n < f);
}

void GL_ImmBegin (void) { assert (vertices == 0); }
void GL_ImmColor4f (float r, float g, float b, float a) { assert (r == 1 && g == 1 && b == 1); opacity = a; }
void R_SetBlend (qboolean enabled) { blending = enabled; }
void GL_SetAlphaThreshold (float a) { cutoff = a; }
void Sys_Error (const char *error, ...) { fprintf (stderr, "%s\n", error); abort (); }

void GL_ImmTexCoord2f (float s, float t)
{
	assert (vertices < 4);
	uv[vertices][0] = s;
	uv[vertices][1] = t;
}

void GL_ImmVertex2f (float x, float y)
{
	assert (x >= 0 && x <= UI_CANVAS_WIDTH && y >= 0 && y <= UI_SBAR_CANVAS_HEIGHT);
	vertices++;
}

void GL_ImmEnd (GLenum mode, const glprogram_t *shader)
{
	assert (mode == GL_QUADS && shader == &gl_shader_2d && vertices == 4);
	if (draws < 3)
	{
		/* Interleaved glyph / picture / glyph. All three should survive
		 * the cutout and blend at the requested opacity. */
		assert (bound == (draws == 1 ? 3 : 1));
		assert (blending && opacity == 0.25f && cutoff > 0 && cutoff < opacity);
	}
	else if (draws == 3)
		assert (!blending && opacity == 1 && cutoff == 0.666f);
	else
		assert (blending && opacity == 1 && cutoff < 0.25f);
	draws++;
	vertices = 0;
}

static void Filters (void)
{
	gltextures[0] = (gltexture_t){.texnum = 1, .flags = TEX_UI_FONT | TEX_NEAREST};
	gltextures[1] = (gltexture_t){.texnum = 2, .flags = TEX_UI_FONT | TEX_LINEAR | TEX_RGBA};
	gltextures[2] = (gltexture_t){.texnum = 3, .flags = TEX_UI_PIC | TEX_NEAREST | TEX_RGBA};
	gltextures[3] = (gltexture_t){.texnum = 4, .flags = TEX_LINEAR};
	gltextures[4] = (gltexture_t){.texnum = GL_UNUSED_TEXTURE, .flags = TEX_UI_FONT};
	numgltextures = 5;
	gl_menu_linear.integer = 0;
	Draw_UIFilter_f (&gl_menu_linear);
	assert (filters[1] == GL_NEAREST && filters[2] == GL_NEAREST && !filters[3]);
	gl_hud_linear.integer = 1;
	Draw_UIFilter_f (&gl_hud_linear);
	assert (filters[1] == GL_NEAREST && filters[2] == GL_NEAREST && filters[3] == GL_LINEAR);
	gl_menu_linear.integer = 1;
	Draw_UIFilter_f (&gl_menu_linear);
	assert (filters[1] == GL_LINEAR && filters[2] == GL_LINEAR);
	gl_menu_linear.integer = -1;
	Draw_UIFilter_f (&gl_menu_linear);
	assert (filters[1] == GL_NEAREST && filters[2] == GL_LINEAR && filters[3] == GL_LINEAR);
	gl_hud_linear.integer = 0;
	Draw_UIFilter_f (&gl_hud_linear);
	assert (filters[3] == GL_NEAREST && !filters[4]);
}

static void Canvas (int width, int height, float scale, int expected_w, int expected_h)
{
	int w, h;
	vid.width = glwidth = width;
	vid.height = glheight = height;
	scr_sbarscale.value = scale;
	SCR_SbarCanvasSize (&w, &h);
	assert (w == expected_w && h == expected_h);
	Draw_CanvasOrtho (w, h, UI_CANVAS_WIDTH, UI_SBAR_CANVAS_HEIGHT);
}

static void Digit (void)
{
	Draw_SmallCharacter (10, 110, '0'); /* first cell on second row */
	Draw_FlushCharBatch ();
	assert (!blending && cutoff == 0.666f);
}

int main (void)
{
	cachepic_t pic = {.pic = {.width = 32, .height = 32}};
	glpic_t gl = {.texnum = 3, .sh = 1, .th = 1};
	memcpy (pic.pic.data, &gl, sizeof(gl));
	char_smalltexture = (drawatlas_t){1, 128, 32};
	Filters ();
	Canvas (320, 240, 8, 320, 193);
	Draw_SetCharacterAlpha (0.25f);
	Draw_SetPicAlpha (0.25f);
	Draw_SmallCharacter (10, 110, '0');
	Draw_TransPicCropped (64, 120, &pic.pic);
	Draw_SmallCharacter (10, 128, '1');
	Draw_SetCharacterAlpha (1);
	Draw_SetPicAlpha (1);
	Digit ();
	assert (draws == 4);

	gl_menu_linear.integer = 1;
	Draw_UIFilter_f (&gl_menu_linear);
	Digit ();
	assert (uv[0][0] == 0 && uv[0][1] == 0.25f && uv[2][0] == 0.0625f);
	Canvas (800, 600, 2, 640, 386);
	Digit ();
	/* At 2x, first and last pixel centres still sample this glyph only. */
	float step = (uv[2][0] - uv[0][0]) / 16;
	assert (fabsf ((uv[0][0] + step / 2) * 128 - 0.5f) < 1e-5f);
	assert (fabsf ((uv[2][0] - step / 2) * 128 - 7.5f) < 1e-5f);
	char_smalltexture = (drawatlas_t){1, 512, 128};
	Digit ();
	assert (uv[0][0] == 0 && uv[0][1] == 0.25f);
	Canvas (800, 600, 1.5f, 480, 289);
	Digit ();
	assert (uv[0][0] == 0.5f / 512 && uv[0][1] == 0.25f + 0.5f / 128);
	Canvas (1280, 386, 4, 640, 386);
	assert (draws == 8);
	return 0;
}

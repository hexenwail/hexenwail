/* HUD sampler changes and quad coverage at the renderer boundary (#941). */
#include <assert.h>
#include "gl_draw.c"
/* Inspect the actual streaming vertices just before the driver upload. */
#define GL_ImmBegin BeginUnchecked
#define GL_ImmEnd DriverEnd
#include "gl_vbo.c"
#undef GL_ImmEnd
#undef GL_ImmBegin

viddef_t vid;
int glwidth, glheight;
glprogram_t gl_shader_2d;

static GLuint bound;
static GLint filters[5];
static int draws;
static int expected_quads = 1;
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

void R_SetBlend (qboolean enabled) { blending = enabled; }
void Sys_Error (const char *error, ...) { fprintf (stderr, "%s\n", error); abort (); }

void GL_ImmBegin (void)
{
	assert (!imm_count);
	BeginUnchecked ();
}

void GL_ImmEnd (GLenum mode, const glprogram_t *shader)
{
	float opacity = imm_buffer[0].color[3], cutoff = GL_GetAlphaThreshold ();
	assert (mode == GL_QUADS && shader == &gl_shader_2d);
	assert (imm_count == 4 * expected_quads);
	for (int i = 0; i < imm_count; ++i)
	{
		const immvert_t *v = &imm_buffer[i];
		assert (v->color[0] == 1 && v->color[1] == 1 && v->color[2] == 1 && v->color[3] == opacity);
		assert (v->pos[0] >= 0 && v->pos[0] <= UI_CANVAS_WIDTH);
		assert (v->pos[1] >= 0 && v->pos[1] <= UI_SBAR_CANVAS_HEIGHT);
	}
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
	imm_count = 0;
}

static void Filters (void)
{
	gltextures[0] = (gltexture_t){.texnum = 1, .flags = TEX_UI_FONT | TEX_NEAREST};
	gltextures[1] = (gltexture_t){.texnum = 2, .flags = TEX_UI_FONT | TEX_LINEAR | TEX_RGBA};
	gltextures[2] = (gltexture_t){.texnum = 3, .flags = TEX_UI_PIC | TEX_NEAREST | TEX_RGBA};
	gltextures[3] = (gltexture_t){.texnum = 4, .flags = TEX_LINEAR};
	gltextures[4] = (gltexture_t){.texnum = GL_UNUSED_TEXTURE, .flags = TEX_UI_FONT};
	numgltextures = 5;
	assert (!strcmp (gl_menu_linear.string, "-1") && !strcmp (gl_hud_linear.string, "0"));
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
	assert (!blending && GL_GetAlphaThreshold () == 0.666f);
}

static void GlyphBoundary (void)
{
	char_texture = (drawatlas_t){2, CONCHARS_W, CONCHARS_H};
	for (int i = 0; i < MAX_CHAR_BATCH_QUADS; ++i)
		Draw_Character (i % 32 * 8, i % 16 * 8, 'A');
	Draw_String (0, -8, "invisible");
	Draw_String (0, 0, " ");
	assert (draws == 8 && imm_count == 4 * MAX_CHAR_BATCH_QUADS);
	expected_quads = MAX_CHAR_BATCH_QUADS;
	Draw_RedString (12, 20, " ");
	expected_quads = 1;
	assert (draws == 9 && imm_count == 4 && bound == 2);
	assert (imm_buffer[0].pos[0] == 12 && imm_buffer[0].pos[1] == 20);
	assert (imm_buffer[2].pos[0] == 20 && imm_buffer[2].pos[1] == 28);
	assert (imm_buffer[0].texcoord[1] >= 9.0f / 16 && imm_buffer[2].texcoord[1] <= 10.0f / 16);
	Draw_FlushCharBatch ();
	assert (draws == 10 && !imm_count);
}

static void QuadState (void)
{
	const float xy[4][2] = {{-2, -7}, {6, -7}, {6, 1}, {-2, 1}};
	const float st[4][2] = {{.25f, .5f}, {.375f, .5f}, {.375f, 1}, {.25f, 1}};
	const float rgba[] = {.5f, .25f, .75f, .125f};
	GL_ImmBegin ();
	GL_ImmLMCoord2f (0.125f, 0.875f);
	GL_ImmColor4f (rgba[0], rgba[1], rgba[2], rgba[3]);
	imm_count = GL_IMM_MAX_VERTS - 4;
	GL_ImmQuad2f (-2, -7, 6, 1, .25f, .5f, .375f, 1);
	assert (imm_count == GL_IMM_MAX_VERTS);
	for (int i = 0; i < 4; ++i)
	{
		const immvert_t *v = &imm_buffer[imm_count - 4 + i];
		assert (v->pos[0] == xy[i][0] && v->pos[1] == xy[i][1] && v->pos[2] == 0);
		assert (!memcmp (v->texcoord, st[i], sizeof(st[i])));
		assert (!memcmp (v->color, rgba, sizeof(rgba)));
		assert (v->lmcoord[0] == .125f && v->lmcoord[1] == .875f);
	}
	imm_count = GL_IMM_MAX_VERTS - 3;
	GL_ImmQuad2f (0, 0, 1, 1, 0, 0, 1, 1);
	assert (imm_count == GL_IMM_MAX_VERTS - 3);
	BeginUnchecked ();
	GL_ImmVertex2f (7, 9);
	assert (!memcmp (imm_buffer[0].texcoord, st[3], sizeof(st[3])));
	assert (!memcmp (imm_buffer[0].color, rgba, sizeof(rgba)));
	assert (imm_buffer[0].lmcoord[0] == .125f && imm_buffer[0].lmcoord[1] == .875f);
}

static void ParticleQuadState (void)
{
	const float org[] = {5, 7, 11}, up[] = {0, 1, 2}, right[] = {-1, 2, 0};
	const float xyz[4][3] = {{5, 7, 11}, {5, 9, 15}, {3, 13, 15}, {3, 11, 11}};
	const float uv[4][2] = {{.45f,.55f}, {.05f,.55f}, {.05f,.95f}, {.45f,.95f}};
	immvert_t expected[4];

	BeginUnchecked ();
	GL_ImmColor4f (.25f, .5f, .75f, .25f);
	GL_ImmLMCoord2f (.5f, .625f);
	for (int i = 0; i < 4; ++i)
	{
		GL_ImmTexCoord2f (uv[i][0], uv[i][1]);
		GL_ImmVertex3f (xyz[i][0], xyz[i][1], xyz[i][2]);
	}
	memcpy (expected, imm_buffer, sizeof(expected));
	GL_ImmTexCoord2f (0, 0);
	imm_count = GL_IMM_MAX_VERTS - 4;
	GL_ImmParticleQuad (org, up, right, 2, uv);
	assert (imm_count == GL_IMM_MAX_VERTS);
	assert (!memcmp (&imm_buffer[imm_count - 4], expected, sizeof(expected)));
	imm_count -= 3;
	GL_ImmParticleQuad (org, up, right, 1, uv);
	assert (imm_count == GL_IMM_MAX_VERTS - 3);
	BeginUnchecked ();
	GL_ImmVertex3f (3, 11, 11);
	assert (!memcmp (imm_buffer, &expected[3], sizeof(expected[3])));
}

static void CheckMipChain (int w, int h, qboolean cutout)
{
	byte storage[32 * 17 * 4 + 1], reference[32 * 17 * 4];
	byte reduced[sizeof(reference) / 2];
	byte *pixels = storage + 1; /* deliberately unaligned */
	int i, x, y, c;

	for (i = 0; i < w * h * 4; i++)
		pixels[i] = reference[i] = (byte)(i * 37 + i / 7);
	while (w > 1 || h > 1)
	{
		int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
		int rw = w, rh = h;
		GL_MipMap (pixels, reduced, &rw, &rh, cutout);
		assert (rw == nw && rh == nh);
		assert (!memcmp (pixels, reference, w * h * 4));
		for (y = 0; y < nh; y++)
		for (x = 0; x < nw; x++)
		for (c = 0; c < 4; c++)
		{
			const byte *p = reference + (2 * y * w + 2 * x) * 4 + c;
			int dx = w > 1 ? 4 : 0, dy = h > 1 ? 4 * w : 0;
			int top = (p[0] + p[dx] + 1) / 2;
			int bottom = (p[dy] + p[dy + dx] + 1) / 2;
			int v = (top + bottom + 1) / 2;
			reference[(y * nw + x) * 4 + c] = cutout && c == 3 ? (v >= 128 ? 255 : 0) : v;
		}
		GL_MipMap (pixels, pixels, &w, &h, cutout);
		assert (w == nw && h == nh);
		assert (!memcmp (pixels, reference, w * h * 4));
		assert (!memcmp (reduced, reference, w * h * 4));
	}
}

static void CheckAlphaRows (void)
{
	/* SIMD groups cross row boundaries; RGB zeros and soft alpha aren't holes. */
	byte image[5 * 3 * 4] = {0};
	int i;
	for (i = 0; i < 15; i++)
		image[i * 4 + 3] = 1;
	assert (GL_FirstTransparentRow (image, 5, 3) == -1);
	for (i = 0; i < 15; i++)
	{
		image[i * 4 + 3] = 0;
		assert (GL_FirstTransparentRow (image, 5, 3) == i / 5);
		image[i * 4 + 3] = 255;
	}
}

int main (void)
{
	const float *first = imm_buffer[0].texcoord, *third = imm_buffer[2].texcoord;
	cachepic_t pic = {.pic = {.width = 32, .height = 32}};
	glpic_t gl = {.texnum = 3, .sh = 1, .th = 1};
	memcpy (pic.pic.data, &gl, sizeof(gl));
	char_smalltexture = (drawatlas_t){1, 128, 32};
	CheckAlphaRows ();
#ifdef __SSE2__
	r_simd.integer = 1;
	CheckAlphaRows ();
#endif
	CheckMipChain (32, 17, false);
	CheckMipChain (16, 16, true);
	CheckMipChain (8, 2, true);
	CheckMipChain (1, 16, false);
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
	assert (first[0] == 0 && first[1] == 0.25f && third[0] == 0.0625f);
	Canvas (800, 600, 2, 640, 386);
	Digit ();
	/* At 2x, first and last pixel centres still sample this glyph only. */
	float step = (third[0] - first[0]) / 16;
	assert (fabsf ((first[0] + step / 2) * 128 - 0.5f) < 1e-5f);
	assert (fabsf ((third[0] - step / 2) * 128 - 7.5f) < 1e-5f);
	char_smalltexture = (drawatlas_t){1, 512, 128};
	Digit ();
	assert (first[0] == 0 && first[1] == 0.25f);
	Canvas (800, 600, 1.5f, 480, 289);
	Digit ();
	assert (first[0] == 0.5f / 512 && first[1] == 0.25f + 0.5f / 128);
	Canvas (1280, 386, 4, 640, 386);
	assert (draws == 8);
	GlyphBoundary ();
	QuadState ();
	ParticleQuadState ();
	return 0;
}

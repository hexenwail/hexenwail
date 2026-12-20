/* Exercise the software span walker on a clipped 4x4 sprite. */
#include <assert.h>
#include "../h2shared/d_sprite.c"

static byte pixels[4][6], tint[65536], texel;
static short depth[4][6];
static qmodel_t model = {.type = mod_sprite};
static entity_t sprite = {.model = &model};
entity_t *currententity = &sprite;
cvar_t gl_spritealpha, r_fx_alpha;
cvar_t r_softparticles, r_softparticles_scale;
byte *mainTransTable = tint;
int screenwidth = 6;

static int DrawAgainst (short scenezi, byte color, qboolean opaque)
{
	sspan_t spans[] = {{1,0,4}, {1,1,4}, {1,2,4}, {1,3,4}, {0,0,DS_SPAN_LIST_END}};
	int x, y, count = 0;

	memset (pixels, 0, sizeof(pixels));
	for (y = 0; y < 4; y++)
		for (x = 0; x < 6; x++)
			depth[y][x] = scenezi;
	D_SpriteDrawSpans (spans);
	for (y = 0; y < 4; y++)
	{
		for (x = 0; x < 6; x++)
		{
			if (pixels[y][x])
			{
				assert (x >= 1 && x <= 4 && pixels[y][x] == color);
				count++;
			}
			assert (depth[y][x] == ((opaque && pixels[y][x]) ? 8192 : scenezi));
		}
	}
	return count;
}

static int Draw (byte color, qboolean opaque)
{
	return DrawAgainst (0, color, opaque);
}

static void CheckSoftSprites (void)
{
	/* View distances 4 (sprite) and 8 (wall). With the effect off
	 * or the scale invalid the solid sprite still writes depth. */
	r_softparticles_scale.value = 8;
	assert (DrawAgainst (4096, 3, true) == 16);
	r_softparticles.integer = 1;
	r_softparticles_scale.value = 0.5f;
	assert (DrawAgainst (4096, 3, true) == 16);
	r_softparticles_scale.value = NAN;
	assert (DrawAgainst (4096, 3, true) == 16);
	r_softparticles_scale.value = INFINITY;
	assert (DrawAgainst (4096, 3, true) == 16);
	r_softparticles_scale.value = 4;
	assert (DrawAgainst (4096, 3, false) == 16);
	r_softparticles_scale.value = 8;
	assert (DrawAgainst (4096, 3, false) == 8);
	assert (!pixels[0][1] && pixels[0][2]);
	assert (DrawAgainst (8192, 3, false) == 0);
	assert (DrawAgainst (8193, 3, false) == 0);
	assert (DrawAgainst (2048, 3, false) == 16);
	assert (DrawAgainst (0, 3, false) == 16);
	assert (DrawAgainst (-29492, 3, false) == 16);

	/* A receding wall across a single row, with existing scene color. */
	sspan_t row[] = {{1,1,4}, {0,0,DS_SPAN_LIST_END}};
	const short wall[] = {0, 8193, 8192, 4096, 2048, 0};
	memcpy (depth[1], wall, sizeof(wall));
	memset (pixels[1], 17, sizeof(pixels[1]));
	D_SpriteDrawSpans (row);
	assert (pixels[1][1] == 17 && pixels[1][2] == 17);
	assert (pixels[1][3] == 3 && pixels[1][4] == 3);
	assert (!memcmp (depth[1], wall, sizeof(wall)));

	/* A sloped sprite crosses the wall within each clipped span:
	 * behind, coincident, then distances 16/3 and 4. */
	r_softparticles_scale.value = 6;
	d_ziorigin = 0;
	d_zistepu = 1.0f / 16;
	assert (DrawAgainst (4096, 3, false) == 4);
	for (int y = 0; y < 4; y++)
	{
		assert (!pixels[y][1] && !pixels[y][2]);
		assert (pixels[y][3] == (y % 2 ? 3 : 0));
		assert (pixels[y][4] == (y % 2 ? 0 : 3));
	}
	r_softparticles_scale.value = 8;
	d_zistepu = 0;
	assert (DrawAgainst (0, 3, false) == 0);
	d_ziorigin = 1.0f / 65536;
	assert (DrawAgainst (-29492, 3, false) == 0);
	d_ziorigin = 1;
	assert (DrawAgainst (0, 3, false) == 0);
	d_ziorigin = NAN;
	assert (DrawAgainst (0, 3, false) == 0);
	d_ziorigin = 0.25f;

	/* The fade modulates the original palette operations rather than
	 * replacing them with opaque texels or a second stipple test. */
	sprite.drawflags = DRF_TRANSLUCENT;
	assert (DrawAgainst (4096, 42, false) == 8);
	sprite.drawflags = 0;
	model.flags = EF_TRANSPARENT;
	assert (DrawAgainst (4096, 42, false) == 8);
	texel = 2;
	assert (DrawAgainst (4096, 2, false) == 8);
	gl_spritealpha.value = 90;
	assert (DrawAgainst (4096, 2, false) == 4);
	r_fx_alpha.value = 0.25f;
	assert (DrawAgainst (4096, 2, false) == 2);
	sprite.alpha = 128;
	assert (DrawAgainst (4096, 2, false) == 4);
	texel = 255;
	assert (DrawAgainst (4096, 0, false) == 0);
	sprite.alpha = ENTALPHA_DEFAULT;
	model.flags = 0;
	texel = 3;
	/* 90/255 times 3/4 rounds to four cells, not round(6 * 3/4). */
	r_softparticles_scale.value = 16;
	assert (DrawAgainst (2048, 3, false) == 4);
}

int main (void)
{
	d_viewbuffer = pixels[0];
	d_pzbuffer = depth[0];
	d_zwidth = screenwidth;
	d_ziorigin = 0.25f;
	cachewidth = 1;
	cacheblock = &texel;
	texel = 3;
	tint[3 << 8] = 42;
	gl_spritealpha.value = r_fx_alpha.value = -1;
	assert (Draw (3, true) == 16);
	/* Invalid projection must not touch either buffer, even with
	 * soft particles disabled and the legacy blend walkers active. */
	for (int mode = 0; mode < 3; mode++)
	{
		sprite.drawflags = mode == 1 ? DRF_TRANSLUCENT : 0;
		model.flags = mode == 2 ? EF_TRANSPARENT : 0;
		d_zistepu = 0;
		/* Extreme projections clamp to opposite corners of a 2x2 skin. */
		byte skin[] = {255, 3, 3, 255};
		cacheblock = skin;
		cachewidth = 2;
		bbextents = bbextentt = (2 << 16) - 1;
		d_ziorigin = 0.25f;
		d_sdivzorigin = 16384;
		d_tdivzorigin = -16384;
		assert (Draw (mode ? 42 : 3, !mode) == 16);
		d_sdivzorigin = -16384;
		d_tdivzorigin = 16384;
		assert (Draw (mode ? 42 : 3, !mode) == 16);
		/* An origin beyond either 16.16 limit cancels in projection. */
		sprite_sadjust = 4294967296.0;
		sprite_tadjust = -4294967296.0;
		assert (Draw (0, false) == 0);
		sprite_sadjust = sprite_tadjust = 0;
		d_sdivzorigin = d_tdivzorigin = 0;
		cacheblock = &texel;
		cachewidth = 1;
		bbextents = bbextentt = (1 << 16) - 1;
		sspan_t clipped[] = {{1, 0, 4}, {2, 1, 1}, {0, 0, DS_SPAN_LIST_END}};
		d_ziorigin = 0.25f;
		memset (pixels, 0, sizeof(pixels));
		memset (depth, 0, sizeof(depth));
		D_SpriteDrawSpans (clipped);
		assert (pixels[1][2] == (mode ? 42 : 3));
		assert (!pixels[1][1] && !pixels[1][3]);
		assert (depth[1][2] == (mode ? 0 : 8192));
		d_ziorigin = NAN;
		assert (DrawAgainst (0, 0, false) == 0);
		d_ziorigin = 0;
		assert (DrawAgainst (0, 0, false) == 0);
		d_zistepu = 0.25f;
		assert (DrawAgainst (0, 0, false) == 0);
		d_zistepu = 1;
		assert (DrawAgainst (0, 0, false) == 0);
	}
	model.flags = 0;
	/* Pixels 1..4 have valid inverse depths 6/16..15/16, but the
	 * unused step to pixel 5 exceeds signed fixed-point range. */
	d_ziorigin = d_zistepu = 3.0f / 16;
	sprite.drawflags = DRF_TRANSLUCENT;
	assert (Draw (42, false) == 16);
	sprite.drawflags = 0;
	model.flags = EF_TRANSPARENT;
	assert (Draw (42, false) == 16);
	d_zistepu = 0;
	d_ziorigin = 0.25f;
	texel = 2;
	assert (Draw (2, false) == 16);

	gl_spritealpha.value = 0;
	assert (Draw (2, false) == 8); /* model flag selects fixed 127 */
	model.flags = 0;
	assert (Draw (2, false) == 0);
	gl_spritealpha.value = 300;
	assert (Draw (2, true) == 16);
	gl_spritealpha.value = 90;
	assert (Draw (2, false) == 6);
	r_fx_alpha.value = 0.25f;
	assert (Draw (2, false) == 6); /* ordinary sprite */
	sprite.drawflags = DRF_TRANSLUCENT;
	assert (Draw (2, false) == 4);
	assert (!pixels[0][1] && pixels[0][2]); /* screen, not span, coordinates */
	r_fx_alpha.value = 0;
	assert (Draw (2, false) == 0);
	sprite.alpha = 128;
	assert (Draw (2, false) == 8);
	texel = 255;
	assert (Draw (0, false) == 0);
	texel = 3;
	sprite.alpha = 255;
	assert (Draw (3, true) == 16);
	sprite.alpha = ENTALPHA_ZERO;
	assert (Draw (0, false) == 0);
	sprite.alpha = ENTALPHA_DEFAULT;
	sprite.drawflags = 0;
	gl_spritealpha.value = r_fx_alpha.value = -1;
	CheckSoftSprites ();
	return 0;
}

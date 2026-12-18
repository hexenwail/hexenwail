/* Exercise the software span walker on a clipped 4x4 sprite. */
#include <assert.h>
#include "../h2shared/d_sprite.c"

static byte pixels[4][6], tint[65536], texel;
static short depth[4][6];
static qmodel_t model = {.type = mod_sprite};
static entity_t sprite = {.model = &model};
entity_t *currententity = &sprite;
cvar_t gl_spritealpha, r_fx_alpha;
byte *mainTransTable = tint;
int screenwidth = 6;

static int Draw (byte color, qboolean opaque)
{
	sspan_t spans[] = {{1,0,4}, {1,1,4}, {1,2,4}, {1,3,4}, {0,0,DS_SPAN_LIST_END}};
	int x, y, count = 0;

	memset (pixels, 0, sizeof(pixels));
	memset (depth, 0, sizeof(depth));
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
			assert (depth[y][x] == ((opaque && pixels[y][x]) ? 8192 : 0));
		}
	}
	return count;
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
	sprite.drawflags = DRF_TRANSLUCENT;
	assert (Draw (42, false) == 16);
	sprite.drawflags = 0;
	model.flags = EF_TRANSPARENT;
	assert (Draw (42, false) == 16);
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
	return 0;
}

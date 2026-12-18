/* Temporary marks on static BSP faces. SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_decal_project.h"

static cvar_t r_decals = {"r_decals", "0", CVAR_ARCHIVE};
static GLuint decal_texture;

/* One spare slot: a miss must not evict the oldest visible mark. The
 * entire ring fits in a single immediate batch, oldest first. */
#define DECAL_VERTS 48
#define DECAL_SLOTS 129
#define DECAL_LIFE 30.0
#if (DECAL_SLOTS - 1) * DECAL_VERTS > GL_IMM_MAX_VERTS
#error Decal batch exceeds immediate buffer
#endif

typedef struct
{
	double born;
	vec3_t origin, mins, maxs;
	decal_kind_t kind;
	int count;
	decal_vertex_t verts[DECAL_VERTS];
} decal_t;

static decal_t marks[DECAL_SLOTS];
static int oldest, next_mark;

void R_ClearDecals (void)
{
	oldest = next_mark = 0;
}

/* Three alpha masks in a 2x2 atlas. Local noise keeps cosmetic effects
 * out of the random stream shared with the game. */
enum { DECAL_TILE = 32 };
void R_InitDecalTexture (void)
{
	byte pixels[2 * DECAL_TILE][2 * DECAL_TILE][4];
	unsigned int seed = 1729;
	int x, y;

	memset (pixels, 255, sizeof(pixels));
	for (y = 0; y < DECAL_TILE; y++)
	for (x = 0; x < DECAL_TILE; x++)
	{
		float u = (2*x + 1 - DECAL_TILE) / (float)DECAL_TILE;
		float v = (2*y + 1 - DECAL_TILE) / (float)DECAL_TILE;
		float r = sqrtf (u*u + v*v);
		float angle = atan2f (v, u);
		float noise, edge, chip, blood, soot;

		seed = seed * 1664525u + 1013904223u;
		noise = (seed >> 24) / 255.0f;
		edge = r + 0.08f * sinf (7*angle) + 0.045f * sinf (13*angle) + 0.12f * noise;
		chip = edge < 0.45f ? 0.92f : (0.80f - edge) * noise;
		blood = edge < 0.49f || (edge < 0.83f && noise > 0.90f) ? 0.88f : 0;
		soot = (0.84f - edge) * (0.72f + 0.28f * noise);
		pixels[y][x][3] = (byte)(255 * q_max (chip, 0));
		pixels[y][x+DECAL_TILE][3] = (byte)(255 * blood);
		pixels[y+DECAL_TILE][x][3] = (byte)(255 * q_max (soot, 0));
	}
	decal_texture = GL_LoadTexture ("", (byte *)pixels, 2*DECAL_TILE, 2*DECAL_TILE,
					TEX_ALPHA | TEX_RGBA | TEX_LINEAR | TEX_UNCOMPRESSED);
}

static void R_DecalsChanged (cvar_t *var)
{
	if (!var->integer)
		R_ClearDecals ();
}

void R_InitDecals (void)
{
	Cvar_RegisterVariable (&r_decals);
	Cvar_SetCallback (&r_decals, R_DecalsChanged);
}

void R_AddDecal (const vec3_t origin, decal_kind_t kind)
{
	static const struct { float radius, reach; } sizes[] = {
		{6, 16}, {16, 56}, {32, 40}
	};
	decal_t *m;
	int i, j;

	if (!r_decals.integer || !cl.worldmodel)
		return;

	/* One explosion can send both a temp entity and a sprite effect. */
	if (kind == DECAL_SCORCH)
	{
		for (i = next_mark; i != oldest; )
		{
			vec3_t delta;
			i = (i + DECAL_SLOTS - 1) % DECAL_SLOTS;
			m = &marks[i];
			if (cl.time - m->born > 0.1)
				break;
			VectorSubtract (origin, m->origin, delta);
			if (m->kind == kind && DotProduct (delta, delta) < 0.25f)
				return;
		}
	}

	m = &marks[next_mark];
	m->count = R_ProjectDecal (cl.worldmodel, origin, sizes[kind].radius,
				   sizes[kind].reach, m->verts, DECAL_VERTS);
	if (!m->count)
		return;
	m->kind = kind;
	m->born = cl.time;
	VectorCopy (origin, m->origin);
	VectorCopy (m->verts[0].xyz, m->mins);
	VectorCopy (m->verts[0].xyz, m->maxs);
	for (i = 0; i < m->count; i++)
	{
		decal_vertex_t *v = &m->verts[i];
		for (j = 0; j < 3; j++)
		{
			m->mins[j] = q_min (m->mins[j], v->xyz[j]);
			m->maxs[j] = q_max (m->maxs[j], v->xyz[j]);
		}
		/* Flip the stamp between hits and inset by half a texel. */
		if (next_mark & 1)
			v->s = 1 - v->s;
		if (next_mark & 2)
			v->t = 1 - v->t;
		v->s = (kind == DECAL_BLOOD ? 0.5f : 0) + (0.5f + (DECAL_TILE - 1) * v->s) / (2 * DECAL_TILE);
		v->t = (kind == DECAL_SCORCH ? 0.5f : 0) + (0.5f + (DECAL_TILE - 1) * v->t) / (2 * DECAL_TILE);
	}
	next_mark = (next_mark + 1) % DECAL_SLOTS;
	if (next_mark == oldest)
		oldest = (oldest + 1) % DECAL_SLOTS;
}

void R_DrawDecals (void)
{
	float offset = gl_clipcontrol_able ? 1.0f : -1.0f;
	int i, j;

	while (oldest != next_mark && cl.time - marks[oldest].born >= DECAL_LIFE)
		oldest = (oldest + 1) % DECAL_SLOTS;
	if (oldest == next_mark || !r_drawworld.integer || r_lightmap.integer)
		return;

	GL_ImmBegin ();
	for (i = oldest; i != next_mark; i = (i + 1) % DECAL_SLOTS)
	{
		decal_t *m = &marks[i];
		float remaining = (float)(m->born + DECAL_LIFE - cl.time);
		if (R_CullBox (m->mins, m->maxs))
			continue;
		GL_ImmColor4f (m->kind == DECAL_BLOOD ? 0.42f : 0.02f, 0.01f, 0.005f,
			       q_min (1.0f, remaining / 4));
		for (j = 0; j < m->count; j++)
		{
			const decal_vertex_t *v = &m->verts[j];
			GL_ImmTexCoord2f (v->s, v->t);
			GL_ImmVertex3f (v->xyz[0], v->xyz[1], v->xyz[2]);
		}
	}
	if (!GL_ImmCount ())
		return;
	R_BindTextureSlot (0, decal_texture);
	R_SetBlend (true);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_SetDepthMask (false);
	R_SetPolygonOffsetFill (true, offset, offset);
	GL_ImmEnd (GL_TRIANGLES, &gl_shader_particle);
	R_SetPolygonOffsetFill (false, 0, 0);
	R_SetDepthMask (true);
	R_SetBlend (false);
	GL_ImmColor4f (1, 1, 1, 1);
}

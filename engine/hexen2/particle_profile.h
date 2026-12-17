/* Optional jsHexen2 1.21.01 particle conventions. */
#ifndef PARTICLE_PROFILE_H
#define PARTICLE_PROFILE_H

#include "particle.h"

/* A trail consumes length independently of how far it moves its emitter.
 * In particular jsHexen2's ice spends 45 units but advances only 15. */
typedef struct {
	float cost, step, lifetime;
} particle_trail_t;

static inline particle_trail_t Particle_Trail (int type, int js)
{
	particle_trail_t trail = {js ? 5 : 3, 3, 2};
	switch (type)
	{
	case rt_spit:
		trail.cost = js ? 3 : 1;
		trail.step = 1;
		break;
	case rt_ice:
		trail.cost = js ? 45 : 15;
		trail.step = 15;
		break;
	case rt_acidball:
		trail.cost = js ? 8 : 5;
		trail.step = 1;
		trail.lifetime = 0.8f;
		break;
	case rt_slight_blood:
	case rt_bloodshot:
		trail.cost *= 2;
		break;
	case rt_grensmoke:
	case rt_purify:
		trail.cost = trail.step = 5;
		if (type == rt_purify)
			trail.lifetime = 0.5f;
		break;
	}
	return trail;
}

static inline unsigned Particle_OrbitRadius (unsigned sample, int js)
{
	/* The reference masks after adding 300. Use unsigned arithmetic so
	 * even RAND_MAX is well-defined on platforms with a 31-bit rand(). */
	return js ? ((sample + 300u) & 255u) : 300u + (sample & 255u);
}

static inline void Particle_IceToSnow (particle_t *p)
{
	/* No emitter bounds or flake size survive from a recycled pool slot.
	 * Keep the ice colour, velocity and expiry after its first update. */
	p->type = pt_snow;
	p->flags = 0;
#ifdef GLQUAKE
	p->count = 10;
#else
	p->count = 1;
#endif
}

/* Generate the three sampled 8x8 masks in texture (not source array)
 * order. Fold the two symmetric sprites about their half-pixel centres.
 * The fourth quadrant isn't sampled by any of the reference quads. */
static inline byte Particle_AtlasAlpha (int x, int y)
{
	static const byte flake[4][4] = {
		{0}, {0,0,4,1}, {0,4,1,6}, {0,2,6,8}
	};
	static const byte dot[4][4] = {
		{0}, {0,0,1,3}, {0,1,5,7}, {0,3,7,8}
	};
	static const byte rain[8] = {0,2,4,8,4,2,0,0};
	int level;
	if (y >= 8)
		level = x < 7 ? rain[y - 8] : 0;
	else
	{
		const byte (*mask)[4] = x < 8 ? flake : dot;
		x &= 7;
		level = mask[x < 4 ? x : 7-x][y < 4 ? y : 7-y];
	}
	return (byte)(level * 31 / 2);
}

#endif

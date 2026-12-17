/* Fixed-length emission comparisons and pooled particle edge cases. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#include "r_part.c"

client_state_t cl;

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "line %d: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

static void compare (int type, int length, int native_count, int js_count,
		     int native_end, int js_end)
{
	int js;
	float native_position = 0;
	for (js = 0; js <= 1; ++js)
	{
		vec3_t start = {0}, dest = {length, 0, 0};
		particle_t *p;
		int count = 0;
		R_ClearParticles ();
		r_particle_jstrails.integer = js;
		R_RocketTrail (start, dest, type);
		for (p = active_particles; p; p = p->next)
			++count;
		/* HexenWorld-only effects retain native approximate normalization
		 * in both profiles; their positions must be identical. */
		if (!js)
			native_position = start[0];
		else if (type == rt_grensmoke || type == rt_purify)
			CHECK (start[0] == native_position);
		if (count != (js ? js_count : native_count) ||
		    fabs (start[0] - (js ? js_end : native_end)) > 0.2)
		{
			fprintf (stderr, "type %d, length %d, js %d: %d particles, end %g\n",
				 type, length, js, count, start[0]);
			exit (1);
		}
	}
}

int main (void)
{
	particle_t p = {.type = pt_ice, .flags = 255, .count = 69, .vel = {0,2,-35},
			.color = 401, .die = 6, .ramp = 1};
	static particle_t pool[128];
	particles = pool;
	r_numparticles = 128;
	compare (rt_rocket_trail, 64, 22, 13, 66, 39);
	compare (rt_spit, 64, 64, 22, 64, 22);
	/* Native Q_sqrt estimates a 90-unit span as 95.28. The js profile
	 * must hit the exact boundary at two emissions, not round up. */
	compare (rt_ice, 90, 7, 2, 105, 30);
	compare (rt_ice, 91, 7, 3, 105, 45);
	compare (rt_acidball, 64, 13, 8, 13, 8);
	compare (rt_slight_blood, 64, 11, 7, 33, 21);
	compare (rt_bloodshot, 64, 11, 7, 33, 21);
	compare (rt_grensmoke, 64, 13, 13, 65, 65);
	compare (rt_purify, 64, 13, 13, 65, 65);
	CHECK (Particle_Trail(rt_purify, 1).lifetime == 0.5f);
	CHECK (Particle_Trail(rt_acidball, 1).lifetime == 0.8f);
	CHECK (Particle_OrbitRadius (0, 0) == 300);
	CHECK (Particle_OrbitRadius (INT_MAX, 0) == 555);
	CHECK (Particle_OrbitRadius (211, 1) == 255);
	CHECK (Particle_OrbitRadius (212, 1) == 0);
	CHECK (Particle_OrbitRadius (INT_MAX, 1) == 43);
	Particle_IceToSnow (&p);
	CHECK (p.type == pt_snow && p.flags == 0);
#ifdef GLQUAKE
	CHECK (p.count == 10);
#else
	CHECK (p.count == 1);
#endif
	CHECK (p.color == 401 && p.ramp == 1 && p.vel[2] == -35 && p.die == 6);
	CHECK (Particle_AtlasAlpha (3, 3) == 124 && Particle_AtlasAlpha (12, 4) == 124);
	CHECK (Particle_AtlasAlpha (2, 1) == 62 && Particle_AtlasAlpha (10, 1) == 15);
	CHECK (Particle_AtlasAlpha (0, 11) == 124 && Particle_AtlasAlpha (6, 11) == 124);
	CHECK (Particle_AtlasAlpha (6, 9) == 31 && Particle_AtlasAlpha (7, 11) == 0);
	return 0;
}

/*
 * envmap_dyn_test.c -- unit tests for dynamic cubemap reflections (#185).
 *
 * Verifies:
 *   1. Size and face-budget clamping (power-of-two, hw_max cap, defaults).
 *   2. Exact cubemap face camera orientation: projects world directions through
 *      Quake's R_SetupGL modelview + 90x90 Y-flipped projection for all 6 faces
 *      and checks every projected (s, t) matches GL 4.6 Spec Table 8.19 under
 *      EnvMap_Basis(yaw = 0) swizzle c = (-w.y, w.z, w.x).
 *   3. Probe center midpoint calculation.
 *   4. Face scheduling: initial 6-face fill, probe-jump 6-face snap, NaN snap,
 *      and round-robin steady-state cadence.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "envmap_dyn.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int fails;

#define CHECK(cond, msg) do { \
	if (!(cond)) { \
		fprintf (stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, msg); \
		fails++; \
	} \
} while (0)

/* Quake's AngleVectors (mathlib.c) for verifying face camera orientations. */
static void angle_vectors (const float angles[3], float fwd[3], float right[3], float up[3])
{
	float	angle, sr, sp, sy, cr, cp, cy;

	angle = angles[1] * (float)(M_PI * 2.0 / 360.0);
	sy = sinf (angle);
	cy = cosf (angle);
	angle = angles[0] * (float)(M_PI * 2.0 / 360.0);
	sp = sinf (angle);
	cp = cosf (angle);
	angle = angles[2] * (float)(M_PI * 2.0 / 360.0);
	sr = sinf (angle);
	cr = cosf (angle);

	fwd[0] = cp * cy;
	fwd[1] = cp * sy;
	fwd[2] = -sp;
	right[0] = (-1.0f * sr * sp * cy + -1.0f * cr * -sy);
	right[1] = (-1.0f * sr * sp * sy + -1.0f * cr * cy);
	right[2] = -1.0f * sr * cp;
	up[0] = (cr * sp * cy + -sr * -sy);
	up[1] = (cr * sp * sy + -sr * cy);
	up[2] = cr * cp;
}

static float dot3 (const float a[3], const float b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* GL 4.6 Spec Table 8.19 (sc, tc, ma) for GL_TEXTURE_CUBE_MAP_POSITIVE_X + f. */
static const float gl_table819[6][3][3] = {
	/*   sc            tc            ma         */
	{ {  0, 0,-1 }, {  0,-1, 0 }, {  1, 0, 0 } },	/* +X */
	{ {  0, 0, 1 }, {  0,-1, 0 }, { -1, 0, 0 } },	/* -X */
	{ {  1, 0, 0 }, {  0, 0, 1 }, {  0, 1, 0 } },	/* +Y */
	{ {  1, 0, 0 }, {  0, 0,-1 }, {  0,-1, 0 } },	/* -Y */
	{ {  1, 0, 0 }, {  0,-1, 0 }, {  0, 0, 1 } },	/* +Z */
	{ { -1, 0, 0 }, {  0,-1, 0 }, {  0, 0,-1 } },	/* -Z */
};

static void test_clamp (void)
{
	CHECK (EnvMap_DynClampSize (0, 4096) == ENVMAP_DYN_DEFAULT_SIZE, "0 -> default 128");
	CHECK (EnvMap_DynClampSize (-64, 4096) == ENVMAP_DYN_DEFAULT_SIZE, "negative -> default");
	CHECK (EnvMap_DynClampSize (16, 4096) == ENVMAP_DYN_MIN_SIZE, "16 -> min 32");
	CHECK (EnvMap_DynClampSize (32, 4096) == 32, "32 -> 32");
	CHECK (EnvMap_DynClampSize (100, 4096) == 64, "100 -> floor POT 64");
	CHECK (EnvMap_DynClampSize (128, 4096) == 128, "128 -> 128");
	CHECK (EnvMap_DynClampSize (255, 4096) == 128, "255 -> floor POT 128");
	CHECK (EnvMap_DynClampSize (256, 4096) == 256, "256 -> 256");
	CHECK (EnvMap_DynClampSize (1024, 4096) == ENVMAP_DYN_MAX_SIZE, "1024 -> max 512");
	CHECK (EnvMap_DynClampSize (512, 128) == 128, "hw_max 128 caps size");
	CHECK (EnvMap_DynClampSize (512, 100) == 64, "non-POT hw_max floors to POT");

	CHECK (EnvMap_DynClampFaces (-3) == 1, "negative faces -> 1");
	CHECK (EnvMap_DynClampFaces (0) == 1, "0 faces -> 1");
	CHECK (EnvMap_DynClampFaces (1) == 1, "1 face -> 1");
	CHECK (EnvMap_DynClampFaces (3) == 3, "3 faces -> 3");
	CHECK (EnvMap_DynClampFaces (6) == 6, "6 faces -> 6");
	CHECK (EnvMap_DynClampFaces (99) == 6, "99 faces -> 6");
}

static void test_face_projection_matches_table819 (void)
{
	/* Sample 25 points (5x5 grid) inside every cubemap face in cube space,
	 * map back to Quake world direction via inverse of EnvMap_Basis(yaw=0)
	 * (c = (-w.y, w.z, w.x) <=> w = (c.z, -c.x, c.y)), then project through
	 * the face's R_SetupGL camera (angles + 90x90 FOV + Y-flip GL_Scalef(1,-1,1))
	 * and verify exact agreement with GL 4.6 Table 8.19 (s, t) and right-handedness. */
	static const float	coords[5] = { -0.8f, -0.4f, 0.0f, 0.35f, 0.75f };
	int			f, iu, iv;

	for (f = 0; f < 6; f++)
	{
		float	ang[3], fwd[3], right[3], up[3];
		float	cross_ru[3];

		EnvMap_DynFaceAngles (f, ang);
		angle_vectors (ang, fwd, right, up);

		/* Verify proper Quake camera basis: right x up == -fwd (det = -1). */
		cross_ru[0] = right[1] * up[2] - right[2] * up[1];
		cross_ru[1] = right[2] * up[0] - right[0] * up[2];
		cross_ru[2] = right[0] * up[1] - right[1] * up[0];
		CHECK (fabsf (cross_ru[0] + fwd[0]) < 1e-5f &&
		       fabsf (cross_ru[1] + fwd[1]) < 1e-5f &&
		       fabsf (cross_ru[2] + fwd[2]) < 1e-5f,
		       "face camera must be an orthonormal right-handed Quake basis");

		for (iu = 0; iu < 5; iu++)
		{
			for (iv = 0; iv < 5; iv++)
			{
				float	u = coords[iu];
				float	v = coords[iv];
				float	c[3], w[3];
				float	sc, tc, ma, s_spec, t_spec;
				float	x_eye, y_eye, z_eye, ndc_x, ndc_y, s_cam, t_cam;
				int	k;

				/* Build cube-space ray c = ma + u*sc + v*tc (strictly inside face f). */
				for (k = 0; k < 3; k++)
					c[k] = gl_table819[f][2][k]
					     + u * gl_table819[f][0][k]
					     + v * gl_table819[f][1][k];

				/* Spec Table 8.19 sample coordinates for ray c on face f. */
				sc = dot3 (gl_table819[f][0], c);
				tc = dot3 (gl_table819[f][1], c);
				ma = dot3 (gl_table819[f][2], c);
				CHECK (ma > 0.99f, "constructed ray must lie in positive ma half-space");
				s_spec = 0.5f * (sc / ma + 1.0f);
				t_spec = 0.5f * (tc / ma + 1.0f);

				/* Inverse of EnvMap_Basis(yaw=0): w = (c.z, -c.x, c.y). */
				w[0] = c[2];
				w[1] = -c[0];
				w[2] = c[1];

				/* R_SetupGL eye space: x = right.w, y = up.w, z = -fwd.w. */
				x_eye = dot3 (right, w);
				y_eye = dot3 (up, w);
				z_eye = -dot3 (fwd, w);
				CHECK (z_eye < -0.5f, "ray must be in front of face camera");

				/* 90x90 frustum (tan 45 = 1) + RF_FLIP_Y (GL_Scalef(1, -1, 1)):
				 * ndc_x = x_eye / (-z_eye), ndc_y = -y_eye / (-z_eye). */
				ndc_x = x_eye / (-z_eye);
				ndc_y = -y_eye / (-z_eye);
				s_cam = 0.5f * (ndc_x + 1.0f);
				t_cam = 0.5f * (ndc_y + 1.0f);

				CHECK (fabsf (s_cam - s_spec) < 1e-5f,
				       "projected s coordinate must match GL Table 8.19");
				CHECK (fabsf (t_cam - t_spec) < 1e-5f,
				       "projected t coordinate must match GL Table 8.19");
			}
		}
	}
}

static void test_probe_and_schedule (void)
{
	const float	ent_org[3] = { 100.0f, -50.0f, 24.0f };
	const float	mins[3] = { -16.0f, -16.0f, 0.0f };
	const float	maxs[3] = { 16.0f, 16.0f, 56.0f };
	float		center[3];
	const float	p0[3] = { 10.0f, 20.0f, 30.0f };
	const float	p_near[3] = { 20.0f, 20.0f, 30.0f };
	const float	p_far[3] = { 300.0f, 20.0f, 30.0f };
	const float	p_nan[3] = { NAN, 0.0f, 0.0f };
	int		faces[6], n, next;

	EnvMap_DynProbeCenter (ent_org, mins, maxs, center);
	CHECK (fabsf (center[0] - 100.0f) < 1e-5f &&
	       fabsf (center[1] - (-50.0f)) < 1e-5f &&
	       fabsf (center[2] - 52.0f) < 1e-5f,
	       "probe center must be entity origin plus bounds midpoint");

	/* Invalid -> all 6 faces immediately. */
	n = EnvMap_DynSchedule (0, p0, p0, 3, 1, faces, &next);
	CHECK (n == 6 && next == 0 && faces[0] == 0 && faces[5] == 5,
	       "invalid cubemap must capture all 6 faces");

	/* Steady state: 1 face/frame round-robin wraps 0..5 -> 0. */
	next = 0;
	for (int step = 0; step < 6; step++)
	{
		n = EnvMap_DynSchedule (1, p0, p_near, next, 1, faces, &next);
		CHECK (n == 1 && faces[0] == step && next == ((step + 1) % 6),
		       "1 face/frame must advance round-robin");
	}
	CHECK (next == 0, "round-robin must wrap to 0 after 6 steps");

	/* 2 faces/frame starting at 5 wraps 5, 0 -> next 1. */
	n = EnvMap_DynSchedule (1, p0, p_near, 5, 2, faces, &next);
	CHECK (n == 2 && faces[0] == 5 && faces[1] == 0 && next == 1,
	       "2 faces/frame must wrap around 6");

	/* Probe jump beyond snap distance refreshes all 6 faces immediately. */
	n = EnvMap_DynSchedule (1, p0, p_far, 2, 1, faces, &next);
	CHECK (n == 6 && next == 0 && faces[0] == 0 && faces[5] == 5,
	       "probe jump past snap distance must capture all 6 faces");

	/* NaN probe delta must also trigger safe full refresh. */
	n = EnvMap_DynSchedule (1, p0, p_nan, 2, 1, faces, &next);
	CHECK (n == 6 && next == 0, "NaN delta must refresh all 6 faces");
}

int main (void)
{
	test_clamp ();
	test_face_projection_matches_table819 ();
	test_probe_and_schedule ();
	if (fails)
	{
		fprintf (stderr, "envmap_dyn_test: %d failure(s)\n", fails);
		return 1;
	}
	printf ("PASS envmap_dyn_test (#185)\n");
	return 0;
}

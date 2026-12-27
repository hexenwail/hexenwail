/*
 * Gate test for engine/rust/src/reflection.rs: cubemap chrome on alias models
 * (#31).  The strength rule r_skychrome reaches the shader through, the
 * _reflect sidecar name, the octahedral normal the immediate path streams,
 * the normal matrix under scaled and mirrored modelviews, and the eye ->
 * cube basis against the sky pass's own swizzle.
 *
 * Each block names the mutant it exists to kill.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "envmap.h"

static int	failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) \
		{ \
			fprintf(stderr, "envmap: " __VA_ARGS__); \
			fputc('\n', stderr); \
			failures++; \
		} \
	} while (0)

static const float anorms[162][3] = {
#include "anorms.h"
};

static float Dot3 (const float *a, const float *b)
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void Norm3 (float *v)
{
	float	l = sqrtf (Dot3 (v, v));

	v[0] /= l;
	v[1] /= l;
	v[2] /= l;
}

/* Column-major 4x4 helpers, GL's layout, as gl_matrix.c keeps it. */
static void MatIdentity (float *m)
{
	memset (m, 0, 16 * sizeof(float));
	m[0] = m[5] = m[10] = m[15] = 1.0f;
}

static void MatMul (const float *a, const float *b, float *out)
{
	float	t[16];
	int	r, c, k;

	for (c = 0; c < 4; c++)
	{
		for (r = 0; r < 4; r++)
		{
			t[c * 4 + r] = 0.0f;
			for (k = 0; k < 4; k++)
				t[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k];
		}
	}
	memcpy (out, t, sizeof(t));
}

/* glRotatef, degrees about a unit axis. */
static void MatRotate (float *m, float deg, float x, float y, float z)
{
	float	r[16], a = deg * (float)M_PI / 180.0f, c = cosf (a), s = sinf (a);

	MatIdentity (r);
	r[0] = x * x * (1 - c) + c;	r[4] = x * y * (1 - c) - z * s;	r[8] = x * z * (1 - c) + y * s;
	r[1] = y * x * (1 - c) + z * s;	r[5] = y * y * (1 - c) + c;	r[9] = y * z * (1 - c) - x * s;
	r[2] = x * z * (1 - c) - y * s;	r[6] = y * z * (1 - c) + x * s;	r[10] = z * z * (1 - c) + c;
	MatMul (m, r, m);
}

static void MatScale (float *m, float x, float y, float z)
{
	float	s[16];

	MatIdentity (s);
	s[0] = x;
	s[5] = y;
	s[10] = z;
	MatMul (m, s, m);
}

static void MatTranslate (float *m, float x, float y, float z)
{
	float	t[16];

	MatIdentity (t);
	t[12] = x;
	t[13] = y;
	t[14] = z;
	MatMul (m, t, m);
}

/* The linear part of m applied to v. */
static void MatDir (const float *m, const float *v, float *out)
{
	int	r;

	for (r = 0; r < 3; r++)
		out[r] = m[r] * v[0] + m[4 + r] * v[1] + m[8 + r] * v[2];
}

/* R_SetupGL's view: Quake's axis swap, then the view angles, then the
 * origin (gl_rmain.c, as GLQuake builds r_world_matrix). */
static void QuakeView (float *m, float pitch, float yaw, float roll, const float *org)
{
	MatIdentity (m);
	MatRotate (m, -90, 1, 0, 0);
	MatRotate (m, 90, 0, 0, 1);
	MatRotate (m, -roll, 1, 0, 0);
	MatRotate (m, -pitch, 0, 1, 0);
	MatRotate (m, -yaw, 0, 0, 1);
	MatTranslate (m, -org[0], -org[1], -org[2]);
}

static void TestStrength (void)
{
	/* Mutant: dropping the NaN guard (a plain `cvar <= 0` lets NaN
	 * through and every flagged model draws at NaN strength). */
	CHECK (EnvMap_Strength (NAN, 1, 1) == 0.0f, "NaN r_skychrome must be off");
	/* Mutant: default-on, or a model with neither route reflecting. */
	CHECK (EnvMap_Strength (0.0f, 1, 1) == 0.0f, "r_skychrome 0 must be off");
	CHECK (EnvMap_Strength (-1.0f, 1, 0) == 0.0f, "negative r_skychrome must be off");
	CHECK (EnvMap_Strength (1.0f, 0, 0) == 0.0f, "no mask and no pimp grant: no chrome");
	/* Mutant: either route ignored. */
	CHECK (EnvMap_Strength (1.0f, 1, 0) == 1.0f, "a _reflect mask alone arms it");
	CHECK (EnvMap_Strength (1.0f, 0, 1) == 1.0f, "a pimp grant alone arms it");
	CHECK (EnvMap_Strength (0.5f, 1, 1) == 0.5f, "the cvar is the strength");
	/* Mutant: no upper clamp. */
	CHECK (EnvMap_Strength (100.0f, 1, 0) == ENVMAP_MAX_STRENGTH, "r_skychrome is clamped");
	CHECK (EnvMap_Strength (INFINITY, 0, 1) == ENVMAP_MAX_STRENGTH, "inf r_skychrome is clamped");
}

static void TestMaskName (void)
{
	char	buf[64], small[16];

	CHECK (EnvMap_MaskName (buf, sizeof(buf), "models/paladin_0") &&
	       !strcmp (buf, "models/paladin_0_reflect"),
	       "mask name for models/paladin_0 is %s", buf);
	/* A group skin keeps its .mdl in the name, as Mod_LoadAllSkins spells it. */
	CHECK (EnvMap_MaskName (buf, sizeof(buf), "models/torch.mdl_0_2") &&
	       !strcmp (buf, "models/torch.mdl_0_2_reflect"), "group skin mask name %s", buf);
	/* "abcdefg" + "_reflect" + NUL is exactly 16. */
	CHECK (EnvMap_MaskName (small, sizeof(small), "abcdefg") && !strcmp (small, "abcdefg_reflect"),
	       "a name that exactly fits must be accepted");
	/* Mutant: snprintf-style truncation probing "abcdefgh_reflec". */
	strcpy (small, "junk");
	CHECK (!EnvMap_MaskName (small, sizeof(small), "abcdefgh") && !small[0],
	       "a name one byte too long must be refused, not truncated");
	CHECK (!EnvMap_MaskName (buf, sizeof(buf), ""), "no mask for an empty skin name");
	CHECK (!EnvMap_MaskName (buf, 0, "x"), "zero-size buffer");
}

static void RoundTrip (const float *n, const char *what, int i)
{
	float	e[2], d[3], want[3] = { n[0], n[1], n[2] };

	Norm3 (want);
	EnvMap_OctEncode (n, e);
	EnvMap_OctDecode (e, d);
	CHECK (e[0] >= -1.0f && e[0] <= 1.0f && e[1] >= -1.0f && e[1] <= 1.0f,
	       "%s %d encodes out of range (%g %g)", what, i, e[0], e[1]);
	CHECK (Dot3 (d, want) > 0.99999f, "%s %d: (%g %g %g) came back (%g %g %g)",
	       what, i, want[0], want[1], want[2], d[0], d[1], d[2]);
}

static void TestOctahedral (void)
{
	static const float	axes[6][3] = {
		{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
	};
	float	z[3] = { 0, 0, 0 }, e[2];
	int	i;

	/* Mutants: the lower-hemisphere fold dropped or its sign flipped, and
	 * a sign(0) that disagrees with the decoder's >= 0 (the -Z axis and
	 * the y = 0 / x = 0 seams are where that shows). */
	for (i = 0; i < 162; i++)
		RoundTrip (anorms[i], "anorm", i);
	for (i = 0; i < 6; i++)
		RoundTrip (axes[i], "axis", i);
	srand (31);
	for (i = 0; i < 2000; i++)
	{
		float	v[3];

		v[0] = (float)rand () / RAND_MAX * 2.0f - 1.0f;
		v[1] = (float)rand () / RAND_MAX * 2.0f - 1.0f;
		v[2] = (float)rand () / RAND_MAX * 2.0f - 1.0f;
		if (Dot3 (v, v) < 1e-4f)
			continue;
		/* Not normalised on purpose: the immediate path passes the
		 * normal matrix's raw product. */
		v[0] *= 7.0f;
		RoundTrip (v, "random", i);
	}
	EnvMap_OctEncode (z, e);
	CHECK (e[0] == 0.0f && e[1] == 0.0f, "a zero normal encodes as +Z, not NaN");
}

static void TestNormalMatrix (void)
{
	float	mv[16], nm[9], one[3] = { 1, 1, 1 };
	int	i;

	/* A rotation: the normal matrix is the rotation itself. */
	MatIdentity (mv);
	MatRotate (mv, 37, 0.267261f, 0.534522f, 0.801784f);
	MatTranslate (mv, 10, -20, 30);
	CHECK (EnvMap_NormalMatrix (mv, one, nm), "rotation is invertible");
	for (i = 0; i < 162; i++)
	{
		float	a[3], b[3];

		MatDir (mv, anorms[i], a);
		EnvMap_Mul3 (nm, anorms[i], b);
		CHECK (Dot3 (a, b) > 0.9999f, "rotation: anorm %d differs", i);
	}

	/* Anisotropic scale in the modelview and raw-space vertices, as an
	 * MDL with a drawflags SCALE_TYPE_ZONLY draws: the eye normal must
	 * stay perpendicular to every eye-space tangent.  Mutant: using mv's
	 * 3x3 directly, or forgetting the header scale. */
	{
		const float	hdr[3] = { 0.5f, 2.0f, 0.25f };
		float		model[16], raw2model_inv[3];

		MatIdentity (model);
		MatRotate (model, 20, 0, 0, 1);
		MatScale (model, 1.0f, 1.0f, 3.0f);	/* SCALE_TYPE_ZONLY */
		MatScale (model, hdr[0], hdr[1], hdr[2]);	/* raw bytes in */
		raw2model_inv[0] = 1.0f / hdr[0];
		raw2model_inv[1] = 1.0f / hdr[1];
		raw2model_inv[2] = 1.0f / hdr[2];
		CHECK (EnvMap_NormalMatrix (model, hdr, nm), "scaled modelview is invertible");
		for (i = 0; i < 162; i++)
		{
			const float	*n = anorms[i];
			float		t[3], traw[3], teye[3], neye[3];

			/* any model-space tangent t with t . n = 0 */
			t[0] = n[1] - n[2];
			t[1] = n[2] - n[0];
			t[2] = n[0] - n[1];
			if (Dot3 (t, t) < 1e-6f)
			{
				t[0] = -n[1];
				t[1] = n[0];
				t[2] = 0.0f;
			}
			traw[0] = t[0] * raw2model_inv[0];
			traw[1] = t[1] * raw2model_inv[1];
			traw[2] = t[2] * raw2model_inv[2];
			MatDir (model, traw, teye);
			EnvMap_Mul3 (nm, n, neye);
			Norm3 (teye);
			Norm3 (neye);
			CHECK (fabsf (Dot3 (teye, neye)) < 1e-4f,
			       "scaled: anorm %d normal not perpendicular (%g)", i, Dot3 (teye, neye));
		}
	}

	/* A mirrored view (the r_mirroralpha pass): the normal must still
	 * face out of the model.  Mutant: cofactors without the 1/det. */
	MatIdentity (mv);
	MatScale (mv, 1, 1, -1);
	CHECK (EnvMap_NormalMatrix (mv, one, nm), "mirror is invertible");
	{
		float	n[3] = { 0, 0, 1 }, o[3];

		EnvMap_Mul3 (nm, n, o);
		CHECK (o[2] < -0.999f, "mirror: +Z normal must map to -Z, got %g", o[2]);
	}

	memset (mv, 0, sizeof(mv));
	CHECK (!EnvMap_NormalMatrix (mv, one, nm), "a singular modelview must be refused");
}

static void TestBasis (void)
{
	static const float	org[3] = { 128, -64, 40 };
	static const float	views[][3] = {
		{0, 0, 0}, {0, 90, 0}, {30, 45, 0}, {-60, 200, 10}, {89, -170, -5}
	};
	float	view[16], basis[16];
	unsigned	v;
	int	i;

	/* The sky pass samples its cube at (-w.y, w.z, w.x) for a world
	 * direction w (ssky_cube_vert).  A reflection computed in eye space
	 * has to land on the same texel.  Mutants: the transpose skipped, a
	 * swizzle row swapped or its sign dropped. */
	for (v = 0; v < sizeof(views) / sizeof(views[0]); v++)
	{
		QuakeView (view, views[v][0], views[v][1], views[v][2], org);
		EnvMap_Basis (view, 0.0f, basis);
		for (i = 0; i < 162; i++)
		{
			const float	*w = anorms[i];
			float		eye[3], cube[3], want[3];

			MatDir (view, w, eye);
			MatDir (basis, eye, cube);
			want[0] = -w[1];
			want[1] = w[2];
			want[2] = w[0];
			CHECK (Dot3 (cube, want) > 0.9999f,
			       "view %u, direction %d: cube (%g %g %g), sky pass (%g %g %g)",
			       v, i, cube[0], cube[1], cube[2], want[0], want[1], want[2]);
		}
	}

	/* r_skybox_speed's yaw, applied as ssky_cube_frag applies it:
	 * dir.xz = (x cs - z sn, x sn + z cs).  Mutant: yaw ignored or its
	 * sense reversed. */
	QuakeView (view, 10, 33, 0, org);
	EnvMap_Basis (view, 0.7f, basis);
	for (i = 0; i < 162; i++)
	{
		const float	*w = anorms[i];
		float		eye[3], cube[3], d[3], want[3];

		MatDir (view, w, eye);
		MatDir (basis, eye, cube);
		d[0] = -w[1];
		d[1] = w[2];
		d[2] = w[0];
		want[0] = d[0] * cosf (0.7f) - d[2] * sinf (0.7f);
		want[1] = d[1];
		want[2] = d[0] * sinf (0.7f) + d[2] * cosf (0.7f);
		CHECK (Dot3 (cube, want) > 0.9999f, "yawed sky, direction %d", i);
	}
	CHECK (basis[3] == 0.0f && basis[7] == 0.0f && basis[11] == 0.0f &&
	       basis[12] == 0.0f && basis[13] == 0.0f && basis[14] == 0.0f && basis[15] == 1.0f,
	       "the basis is a pure rotation in a mat4");
}

int main (void)
{
	TestStrength ();
	TestMaskName ();
	TestOctahedral ();
	TestNormalMatrix ();
	TestBasis ();
	if (failures)
	{
		fprintf (stderr, "envmap: %d failure(s)\n", failures);
		return 1;
	}
	printf ("envmap: all checks passed\n");
	return 0;
}

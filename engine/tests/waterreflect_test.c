/*
 * Gate test for engine/h2shared/waterreflect.c: planar water reflections
 * (#30).  The r_water_planar presets, the reflection target's size and
 * viewport, the mirrored camera against the view it has to line up with,
 * the plane scoring that picks the water, and the oblique near plane in both
 * clip conventions.
 *
 * The camera is built the way R_SetupGL builds it (GL_Frustum, the three
 * GL_Rotatef of the Quake angles, the floor mirror's vertical flip), so a
 * change to the conventions on either side fails here rather than on screen.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "waterreflect.h"

static int	failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) \
		{ \
			fprintf(stderr, "waterreflect: " __VA_ARGS__); \
			fputc('\n', stderr); \
			failures++; \
		} \
	} while (0)

/* Column-major, gl_matrix.c's layout and multiplication order. */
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
		for (r = 0; r < 4; r++)
		{
			t[c*4 + r] = 0;
			for (k = 0; k < 4; k++)
				t[c*4 + r] += a[k*4 + r] * b[c*4 + k];
		}
	memcpy (out, t, sizeof(t));
}

static void Rotate (float *m, float angle, float x, float y, float z)
{
	float	r[16], s = sinf (angle * (float)M_PI / 180.0f), c = cosf (angle * (float)M_PI / 180.0f);
	float	ic = 1.0f - c;

	MatIdentity (r);
	r[0] = x*x*ic + c;   r[1] = y*x*ic + z*s; r[2] = z*x*ic - y*s;
	r[4] = x*y*ic - z*s; r[5] = y*y*ic + c;   r[6] = z*y*ic + x*s;
	r[8] = x*z*ic + y*s; r[9] = y*z*ic - x*s; r[10] = z*z*ic + c;
	MatMul (m, r, m);
}

static void Translate (float *m, float x, float y, float z)
{
	float	t[16];

	MatIdentity (t);
	t[12] = x;
	t[13] = y;
	t[14] = z;
	MatMul (m, t, m);
}

/* GL_Frustum, both arms. */
static void Frustum (float *m, float xmax, float ymax, float zn, float zf, int reversed)
{
	float	f[16];

	memset (f, 0, sizeof(f));
	f[0] = zn / xmax;
	f[5] = zn / ymax;
	f[11] = -1.0f;
	if (reversed)
	{
		f[10] = zn / (zf - zn);
		f[14] = zf * zn / (zf - zn);
	}
	else
	{
		f[10] = -(zf + zn) / (zf - zn);
		f[14] = -2.0f * zf * zn / (zf - zn);
	}
	MatIdentity (m);
	MatMul (m, f, m);
}

/* R_SetupGL's modelview for a Quake eye and angles. */
static void View (float *mv, const float eye[3], const float ang[3])
{
	MatIdentity (mv);
	Rotate (mv, -90, 1, 0, 0);
	Rotate (mv, 90, 0, 0, 1);
	Rotate (mv, -ang[2], 1, 0, 0);
	Rotate (mv, -ang[0], 0, 1, 0);
	Rotate (mv, -ang[1], 0, 0, 1);
	Translate (mv, -eye[0], -eye[1], -eye[2]);
}

static void Xform (const float *m, const float v[4], float out[4])
{
	int	r;

	for (r = 0; r < 4; r++)
		out[r] = m[r] * v[0] + m[4 + r] * v[1] + m[8 + r] * v[2] + m[12 + r] * v[3];
}

static float Rand (float lo, float hi)
{
	return lo + (hi - lo) * (float)rand () / (float)RAND_MAX;
}

/* Inside the clip volume, with a little slack for float rounding. */
static int Inside (const float c[4], int reversed, float slack)
{
	float	zlo = reversed ? 0.0f : -c[3];

	return c[3] > 0 && fabsf (c[0]) <= c[3] * (1 + slack) && fabsf (c[1]) <= c[3] * (1 + slack) &&
	       c[2] >= zlo - slack * c[3] && c[2] <= c[3] * (1 + slack);
}

static int NearOK (const float c[4], int reversed)
{
	return reversed ? c[3] - c[2] >= 0 : c[2] + c[3] >= 0;
}

static void TestQuality (void)
{
	float	s = -1;
	int	e = -1;

	/* mutant: a level that lets NaN or a fraction through */
	CHECK (!WaterReflect_Quality (0, &s, &e), "0 must be off");
	CHECK (!WaterReflect_Quality (0.99f, &s, &e), "0.99 must be off");
	CHECK (!WaterReflect_Quality (-2, &s, &e), "-2 must be off");
	CHECK (!WaterReflect_Quality (NAN, &s, &e), "NaN must be off");
	/* mutant: presets swapped or entities on at low */
	CHECK (WaterReflect_Quality (1, &s, &e) == 1 && s == 0.5f && e == 0, "1 is half resolution, no entities");
	CHECK (WaterReflect_Quality (1.9f, &s, &e) == 1, "1.9 truncates to low");
	CHECK (WaterReflect_Quality (2, &s, &e) == 2 && s == 0.5f && e == 1, "2 is half resolution with entities");
	CHECK (WaterReflect_Quality (3, &s, &e) == 3 && s == 1.0f && e == 1, "3 is full resolution with entities");
	CHECK (WaterReflect_Quality (99, &s, &e) == 3 && s == 1.0f, "past 3 is 3");
}

static void TestSizes (void)
{
	int	tw, th, out[4], x;

	WaterReflect_TargetSize (960, 540, 0.5f, &tw, &th);
	CHECK (tw == 480 && th == 270, "960x540 at half is %dx%d", tw, th);
	WaterReflect_TargetSize (961, 541, 0.5f, &tw, &th);
	CHECK (tw == 481 && th == 271, "odd sizes round to nearest, got %dx%d", tw, th);
	WaterReflect_TargetSize (0, 3, 0.5f, &tw, &th);
	CHECK (tw == 1 && th == 2, "never below 1x1, got %dx%d", tw, th);

	{
		const int	full[4] = {0, 0, 960, 540};

		WaterReflect_ScaleRect (full, 0.5f, 480, 270, out);
		CHECK (out[0] == 0 && out[1] == 0 && out[2] == 480 && out[3] == 270,
		       "the full view fills the target, got %d %d %d %d", out[0], out[1], out[2], out[3]);
	}
	{
		/* The status bar's view: offset, odd edges. */
		const int	rect[4] = {0, 49, 961, 491};

		WaterReflect_TargetSize (961, 541, 0.5f, &tw, &th);
		WaterReflect_ScaleRect (rect, 0.5f, tw, th, out);
		CHECK (out[0] + out[2] <= tw && out[1] + out[3] <= th && out[2] >= 1 && out[3] >= 1,
		       "a scaled rect stays inside the target");
		CHECK (out[1] == 25 && out[1] + out[3] == 270, "edges round, got y %d..%d", out[1], out[1] + out[3]);
	}
	/* mutant: rounding origin and size separately; neighbours must share
	 * their scaled edge for every split, the first starting off the
	 * target's edge as a status-bar view does. */
	for (x = 9; x < 960; x += 7)
	{
		const int	a[4] = {7, 0, x - 7, 540}, b[4] = {x, 0, 960 - x, 540};
		int		oa[4], ob[4];

		WaterReflect_ScaleRect (a, 0.5f, 480, 270, oa);
		WaterReflect_ScaleRect (b, 0.5f, 480, 270, ob);
		if (oa[0] + oa[2] != ob[0] && x < 958)
		{
			CHECK (0, "split at %d: %d+%d vs %d", x, oa[0], oa[2], ob[0]);
			break;
		}
	}
	{
		const int	off[4] = {2000, 2000, 10, 10};

		WaterReflect_ScaleRect (off, 0.5f, 480, 270, out);
		CHECK (out[0] + out[2] <= 480 && out[1] + out[3] <= 270 && out[2] >= 1 && out[3] >= 1,
		       "an off-target rect is clamped in");
	}
}

static void TestPolyScore (void)
{
	/* 128x128 square at z = 0, stride 7 like glpoly_t's verts. */
	float	sq[4 * 7] = {0};
	float	eye[3] = {64, 64, 512}, s1, s2, s3;
	int	i;

	sq[0*7+0] = 0;   sq[0*7+1] = 0;
	sq[1*7+0] = 128; sq[1*7+1] = 0;
	sq[2*7+0] = 128; sq[2*7+1] = 128;
	sq[3*7+0] = 0;   sq[3*7+1] = 128;
	s1 = WaterReflect_PolyScore (sq, 4, 7, eye);
	CHECK (fabsf (s1 - 16384.0f / (512.0f * 512.0f)) < 1e-6f, "area over distance squared, got %g", s1);
	eye[2] = 1024;
	s2 = WaterReflect_PolyScore (sq, 4, 7, eye);
	CHECK (s2 < s1 && fabsf (s1 / s2 - 4) < 1e-3f, "twice as far scores a quarter");
	/* mutant: the 64-unit floor dropped */
	eye[2] = 1;
	s3 = WaterReflect_PolyScore (sq, 4, 7, eye);
	CHECK (fabsf (s3 - 16384.0f / 4096.0f) < 1e-4f, "closer than 64 counts as 64, got %g", s3);
	/* mutant: the eye-below test dropped or inverted */
	eye[2] = -10;
	CHECK (WaterReflect_PolyScore (sq, 4, 7, eye) == 0, "seen from below scores 0");
	eye[2] = 0;
	CHECK (WaterReflect_PolyScore (sq, 4, 7, eye) == 0, "seen edge-on scores 0");
	CHECK (WaterReflect_PolyScore (sq, 2, 7, eye) == 0, "a degenerate poly scores 0");
	/* winding does not matter */
	for (i = 0; i < 7; i++)
	{
		float t = sq[1*7+i];
		sq[1*7+i] = sq[3*7+i];
		sq[3*7+i] = t;
	}
	eye[2] = 512;
	CHECK (fabsf (WaterReflect_PolyScore (sq, 4, 7, eye) - s1) < 1e-6f, "either winding");
}

static void TestInvert (void)
{
	float	m[16], inv[16], p[16], sing[16];
	int	n, i;

	for (n = 0; n < 200; n++)
	{
		for (i = 0; i < 16; i++)
			m[i] = Rand (-3, 3);
		m[0] += 4; m[5] += 4; m[10] += 4; m[15] += 4;
		if (!WaterReflect_Invert (m, inv))
		{
			CHECK (0, "a well-conditioned matrix inverts");
			continue;
		}
		MatMul (m, inv, p);
		for (i = 0; i < 16; i++)
			if (fabsf (p[i] - ((i % 5) == 0)) > 1e-4f)
			{
				CHECK (0, "m * inverse is identity (entry %d is %g)", i, p[i]);
				break;
			}
	}
	memset (sing, 0, sizeof(sing));
	sing[0] = sing[5] = 1;
	CHECK (!WaterReflect_Invert (sing, inv), "a singular matrix is refused");
}

/* The planar-reflection identity the whole feature rests on: a point P
 * above the water, seen by the mirrored camera through the flipped
 * projection, lands on the pixel where the main camera sees P's mirror
 * image below the water.  So the main view's screen position indexes the
 * reflection texture directly. */
static void TestMirrorView (void)
{
	int	n;

	for (n = 0; n < 500; n++)
	{
		float	h = Rand (-200, 200);
		float	eye[3] = {Rand (-500, 500), Rand (-500, 500), h + Rand (8, 400)};
		float	ang[3] = {Rand (-60, 80), Rand (-180, 180), Rand (-20, 20)};
		float	meye[3], mang[3], back[3], bang[3];
		float	proj[16], mproj[16], mv[16], mmv[16], a[16], b[16];
		float	p[4], pstar[4], ca[4], cb[4];

		WaterReflect_MirrorView (eye, ang, h, meye, mang);
		/* mutant: pitch kept, roll kept, or the eye mirrored about 0 */
		WaterReflect_MirrorView (meye, mang, h, back, bang);
		if (fabsf (back[2] - eye[2]) > 1e-3f || bang[0] != ang[0] || bang[2] != ang[2] ||
		    back[0] != eye[0] || bang[1] != ang[1])
		{
			CHECK (0, "mirroring twice is the identity");
			break;
		}
		Frustum (proj, 4 * 1.2f, 4 * 0.7f, 4, 16384, n & 1);
		memcpy (mproj, proj, sizeof(proj));
		/* R_SetupGL's floor-mirror flip, GL_Scalef (1, -1, 1) */
		mproj[1] = -mproj[1]; mproj[5] = -mproj[5]; mproj[9] = -mproj[9]; mproj[13] = -mproj[13];
		View (mv, eye, ang);
		View (mmv, meye, mang);
		MatMul (proj, mv, a);
		MatMul (mproj, mmv, b);
		p[0] = eye[0] + Rand (-300, 300);
		p[1] = eye[1] + Rand (-300, 300);
		p[2] = h + Rand (1, 300);
		p[3] = 1;
		memcpy (pstar, p, sizeof(p));
		pstar[2] = 2 * h - p[2];
		Xform (a, pstar, ca);
		Xform (b, p, cb);
		if (fabsf (ca[3]) < 1 || fabsf (cb[3]) < 1)
			continue;
		if (fabsf (ca[0] / ca[3] - cb[0] / cb[3]) > 1e-3f * fmaxf (1, fabsf (ca[0] / ca[3])) ||
		    fabsf (ca[1] / ca[3] - cb[1] / cb[3]) > 1e-3f * fmaxf (1, fabsf (ca[1] / ca[3])) ||
		    fabsf (ca[3] - cb[3]) > 1e-2f * fabsf (ca[3]))
		{
			CHECK (0, "mirror view %d: (%g, %g) vs (%g, %g)", n, ca[0] / ca[3], ca[1] / ca[3],
			       cb[0] / cb[3], cb[1] / cb[3]);
			break;
		}
	}
}

/* The oblique near plane: below the water is clipped, above it nothing of
 * the original frustum is lost, and x / y / w are as they were. */
static void TestOblique (int reversed)
{
	int	n, kept = 0, cut = 0;

	for (n = 0; n < 300; n++)
	{
		float	h = Rand (-100, 100);
		float	eye[3] = {Rand (-300, 300), Rand (-300, 300), h + Rand (16, 300)};
		float	ang[3] = {Rand (-70, 80), Rand (-180, 180), Rand (-10, 10)};
		float	meye[3], mang[3], proj[16], obl[16], mv[16], c[4];
		int	k, i;

		WaterReflect_MirrorView (eye, ang, h, meye, mang);
		Frustum (proj, 4 * 1.2f, 4 * 0.7f, 4, 8192, reversed);
		proj[1] = -proj[1]; proj[5] = -proj[5]; proj[9] = -proj[9]; proj[13] = -proj[13];
		View (mv, meye, mang);
		if (!WaterReflect_EyePlane (mv, h, c))
		{
			CHECK (0, "a view matrix is invertible");
			continue;
		}
		memcpy (obl, proj, sizeof(proj));
		if (!WaterReflect_Oblique (obl, c, reversed))
			continue;	/* the water is wholly out of this view */
		for (i = 0; i < 16; i++)
			if ((i & 3) != 2 && obl[i] != proj[i])
			{
				CHECK (0, "only the depth row may change (entry %d)", i);
				break;
			}
		{
			/* Lengyel's construction puts the new far plane through
			 * the original frustum's far corner on the plane's side,
			 * which keeps depth precision: a far plane pushed out
			 * past it (mutant: GL's factor of 2 dropped) still clips
			 * nothing wrongly, so only this sees it. */
			float	inv[16], cc[4], q[4], qe[4], cn[4];
			int	r;

			WaterReflect_Invert (proj, inv);
			for (r = 0; r < 4; r++)
				cc[r] = c[0] * inv[r*4 + 0] + c[1] * inv[r*4 + 1] + c[2] * inv[r*4 + 2] + c[3] * inv[r*4 + 3];
			q[0] = cc[0] > 0 ? 1.0f : cc[0] < 0 ? -1.0f : 0.0f;
			q[1] = cc[1] > 0 ? 1.0f : cc[1] < 0 ? -1.0f : 0.0f;
			q[2] = reversed ? 0.0f : 1.0f;
			q[3] = 1.0f;
			Xform (inv, q, qe);
			Xform (obl, qe, cn);
			if (fabsf (reversed ? cn[2] : cn[2] - cn[3]) > 1e-3f * fabsf (cn[3]))
			{
				CHECK (0, "%s: the far plane misses the frustum's far corner (z %g, w %g)",
				       reversed ? "reversed" : "GL", cn[2], cn[3]);
				return;
			}
		}
		for (k = 0; k < 400; k++)
		{
			float	pw[4], pe[4], co[4], cn[4];

			pw[0] = meye[0] + Rand (-4000, 4000);
			pw[1] = meye[1] + Rand (-4000, 4000);
			pw[2] = h + Rand (-1500, 1500);
			pw[3] = 1;
			Xform (mv, pw, pe);
			Xform (proj, pe, co);
			if (!Inside (co, reversed, 0))
				continue;
			Xform (obl, pe, cn);
			if (pw[2] > h + 0.05f)
			{
				/* mutant: q's far-z for the wrong convention, or a
				 * left at 1 -- the far plane cuts the view */
				kept++;
				if (!Inside (cn, reversed, 1e-3f))
				{
					CHECK (0, "%s: a point %g above the water was clipped",
					       reversed ? "reversed" : "GL", pw[2] - h);
					return;
				}
			}
			else if (pw[2] < h - 0.05f)
			{
				/* mutant: the plane's sign, or the near row built
				 * for the other convention */
				cut++;
				if (NearOK (cn, reversed))
				{
					CHECK (0, "%s: a point %g below the water survived the near plane",
					       reversed ? "reversed" : "GL", h - pw[2]);
					return;
				}
			}
		}
	}
	CHECK (kept > 1000 && cut > 1000, "%s: too few samples (%d kept, %d cut)",
	       reversed ? "reversed" : "GL", kept, cut);

	{
		/* A plane behind the whole view is refused, proj untouched. */
		float	proj[16], keep[16];
		const float	away[4] = {0, 0, 1, -100};	/* eye space z >= 100: behind the eye */

		Frustum (proj, 4, 3, 4, 8192, reversed);
		memcpy (keep, proj, sizeof(proj));
		CHECK (!WaterReflect_Oblique (proj, away, reversed) && !memcmp (keep, proj, sizeof(proj)),
		       "%s: a plane with the whole frustum below it is refused", reversed ? "reversed" : "GL");
	}
}

static void TestEyePlane (void)
{
	const float	eye[3] = {10, 20, 300}, ang[3] = {30, 45, 5};
	float		mv[16], c[4], pw[4] = {50, -70, 123, 1}, pe[4];

	View (mv, eye, ang);
	CHECK (WaterReflect_EyePlane (mv, 100, c), "eye plane");
	Xform (mv, pw, pe);
	/* mutant: the plane carried by mv instead of its inverse */
	CHECK (fabsf (c[0] * pe[0] + c[1] * pe[1] + c[2] * pe[2] + c[3] - (123 - 100)) < 1e-2f,
	       "eye-space plane keeps the world height above the water, got %g",
	       c[0] * pe[0] + c[1] * pe[1] + c[2] * pe[2] + c[3]);
}

/* Refraction (#1304 W2): the eye's own view, clipped to what lies under the
 * water.  The same construction as the reflection's, with the plane facing
 * down and no mirror, so this is TestOblique with the sides swapped. */
static void TestRefractOblique (int reversed)
{
	int	n, kept = 0, cut = 0, refused = 0;

	for (n = 0; n < 300; n++)
	{
		float	h = Rand (-100, 100);
		float	eye[3] = {Rand (-300, 300), Rand (-300, 300), h + Rand (16, 300)};
		float	ang[3] = {Rand (-10, 80), Rand (-180, 180), Rand (-10, 10)};
		float	proj[16], obl[16], mv[16], c[4];
		int	k, i;

		Frustum (proj, 4 * 1.2f, 4 * 0.7f, 4, 8192, reversed);
		View (mv, eye, ang);
		if (!WaterReflect_EyePlaneBelow (mv, h, c))
		{
			CHECK (0, "a view matrix is invertible");
			continue;
		}
		/* mutant: the plane facing up -- the eye is then on its visible
		 * side and nothing about the view is clipped right */
		CHECK (c[3] < 0, "the eye, above the water, is on the clipped side (w %g)", c[3]);
		memcpy (obl, proj, sizeof(proj));
		if (!WaterReflect_Oblique (obl, c, reversed))
		{
			refused++;
			continue;	/* looking up: no water in view */
		}
		for (i = 0; i < 16; i++)
			if ((i & 3) != 2 && obl[i] != proj[i])
			{
				CHECK (0, "refraction: only the depth row may change (entry %d)", i);
				break;
			}
		for (k = 0; k < 400; k++)
		{
			float	pw[4], pe[4], co[4], cn[4];

			pw[0] = eye[0] + Rand (-4000, 4000);
			pw[1] = eye[1] + Rand (-4000, 4000);
			pw[2] = h + Rand (-1500, 1500);
			pw[3] = 1;
			Xform (mv, pw, pe);
			Xform (proj, pe, co);
			if (!Inside (co, reversed, 0))
				continue;
			Xform (obl, pe, cn);
			if (pw[2] < h - 0.05f)
			{
				kept++;
				if (!Inside (cn, reversed, 1e-3f))
				{
					CHECK (0, "%s refraction: a point %g under the water was clipped",
					       reversed ? "reversed" : "GL", h - pw[2]);
					return;
				}
			}
			else if (pw[2] > h + 0.05f)
			{
				cut++;
				if (NearOK (cn, reversed))
				{
					CHECK (0, "%s refraction: a point %g above the water survived",
					       reversed ? "reversed" : "GL", pw[2] - h);
					return;
				}
			}
		}
	}
	CHECK (kept > 1000 && cut > 1000 && refused < 150,
	       "%s refraction: too few samples (%d kept, %d cut, %d refused)",
	       reversed ? "reversed" : "GL", kept, cut, refused);
}

static void TestEyePlaneBelow (void)
{
	const float	eye[3] = {10, 20, 300}, ang[3] = {30, 45, 5};
	float		mv[16], c[4], pw[4] = {50, -70, 123, 1}, pe[4];

	View (mv, eye, ang);
	CHECK (WaterReflect_EyePlaneBelow (mv, 100, c), "eye plane below");
	Xform (mv, pw, pe);
	/* mutant: the reflection's sign, or the height dropped */
	CHECK (fabsf (c[0] * pe[0] + c[1] * pe[1] + c[2] * pe[2] + c[3] - (100 - 123)) < 1e-2f,
	       "eye-space plane below keeps the depth under the water, got %g",
	       c[0] * pe[0] + c[1] * pe[1] + c[2] * pe[2] + c[3]);
}

static void TestRefractWanted (void)
{
	/* mutant: any of the four conditions dropped, or the limit halved
	 * the wrong way */
	CHECK (WaterReflect_RefractWanted (1, 1, 40, 960, 16384), "on, translucent, eye high: refract");
	CHECK (WaterReflect_RefractWanted (7, 1, 40, 960, 16384), "values above 1 are on");
	CHECK (!WaterReflect_RefractWanted (0, 1, 40, 960, 16384), "off");
	CHECK (!WaterReflect_RefractWanted (0.5f, 1, 40, 960, 16384), "below 1 is off");
	CHECK (!WaterReflect_RefractWanted (NAN, 1, 40, 960, 16384), "NaN is off");
	CHECK (!WaterReflect_RefractWanted (1, 0, 40, 960, 16384), "an opaque liquid is never refracted");
	CHECK (!WaterReflect_RefractWanted (1, 1, 2.0f * WATERREFLECT_CLIP_BIAS, 960, 16384),
	       "an eye at the clip plane's height is not on its clipped side");
	CHECK (WaterReflect_RefractWanted (1, 1, 2.0f * WATERREFLECT_CLIP_BIAS + 0.5f, 960, 16384),
	       "an eye just above the clip plane refracts");
	CHECK (!WaterReflect_RefractWanted (1, 1, NAN, 960, 16384), "a NaN eye height does not refract");
	CHECK (WaterReflect_RefractWanted (1, 1, 40, 2048, 4096), "two columns that just fit");
	CHECK (!WaterReflect_RefractWanted (1, 1, 40, 2049, 4096), "two columns past the limit");
	CHECK (!WaterReflect_RefractWanted (1, 1, 40, 0, 4096), "an empty target");
}

static void TestAtlasRect (void)
{
	int	n;

	for (n = 0; n < 2000; n++)
	{
		const float	scale = (n & 1) ? 1.0f : 0.5f;
		int		fw = 1 + rand () % 3840, fh = 1 + rand () % 2160, tw, th, col;
		int		rect[4], plain[4], out[4];

		rect[0] = rand () % fw;
		rect[1] = rand () % fh;
		rect[2] = 1 + rand () % (fw - rect[0]);
		rect[3] = 1 + rand () % (fh - rect[1]);
		WaterReflect_TargetSize (fw, fh, scale, &tw, &th);
		WaterReflect_ScaleRect (rect, scale, tw, th, plain);
		for (col = 0; col < 2; col++)
		{
			WaterReflect_AtlasRect (rect, scale, tw, th, col, out);
			/* mutant: the column offset dropped, or by the full width */
			CHECK (out[0] == plain[0] + col * tw && out[1] == plain[1] &&
			       out[2] == plain[2] && out[3] == plain[3],
			       "column %d is the scaled viewport moved %d right", col, col * tw);
			CHECK (out[0] >= col * tw && out[0] + out[2] <= (col + 1) * tw,
			       "column %d's viewport stays in its column", col);
		}
	}
}

int main (void)
{
	srand (1);
	TestQuality ();
	TestSizes ();
	TestPolyScore ();
	TestInvert ();
	TestMirrorView ();
	TestEyePlane ();
	TestOblique (1);
	TestOblique (0);
	TestEyePlaneBelow ();
	TestRefractWanted ();
	TestAtlasRect ();
	TestRefractOblique (1);
	TestRefractOblique (0);
	if (failures)
	{
		fprintf (stderr, "waterreflect: %d failure(s)\n", failures);
		return 1;
	}
	printf ("waterreflect: all checks passed\n");
	return 0;
}

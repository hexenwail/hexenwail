#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cl_muzzle_math.h"

/*
 * cl_muzzle.c draws your own new missiles from the gun and slides them onto
 * their real path (#567).  Everything it decides is in cl_muzzle_math.h; this
 * pins it: the easing curve, the transforms that find the drawn gun's tip, the
 * r_viewmodel_fov correction, nearest-point selection, the offset clamp and
 * the accept/reject rules.
 */

static int failures;

static void Check (int ok, const char *what)
{
	if (!ok)
	{
		fprintf(stderr, "cl_muzzle: FAIL: %s\n", what);
		failures++;
	}
}

static int Near (double a, double b, double eps)
{
	return fabs(a - b) <= eps;
}

static int NearVec (const float a[3], const float b[3], double eps)
{
	return Near(a[0], b[0], eps) && Near(a[1], b[1], eps) && Near(a[2], b[2], eps);
}

/* ---- easing ------------------------------------------------------------ */

static void TestWeight (void)
{
	const double	T = 0.1;
	double		t;
	float		prev, w;
	int		monotone = 1, bounded = 1;

	Check(MZ_Weight(0, T) == 1.0f, "w(0) is exactly 1: the first frame is at the muzzle");
	Check(MZ_Weight(-0.01, T) == 1.0f, "a clock behind the start holds at the muzzle");
	Check(MZ_Weight(T, T) == 0.0f, "w(T) is exactly 0");
	Check(MZ_Weight(T * 1.5, T) == 0.0f, "w after T is exactly 0");
	Check(MZ_Weight(1e9, T) == 0.0f, "w long after T is exactly 0");
	Check(MZ_Weight(0.05, 0) == 0.0f, "no duration, no slide");
	Check(MZ_Weight(0.05, -1) == 0.0f, "negative duration, no slide");
	Check(Near(MZ_Weight(T / 2, T), 0.5, 1e-6), "smoothstep is halfway at T/2");

	prev = 1.0f;
	for (t = 0; t <= T * 1.2; t += T / 1000)
	{
		w = MZ_Weight(t, T);
		if (w > prev)
			monotone = 0;
		if (w < 0 || w > 1)
			bounded = 0;
		prev = w;
	}
	Check(monotone, "w never rises: no overshoot past the real path");
	Check(bounded, "w stays in [0, 1]");

	/* Zero slope at both ends: the shot leaves the muzzle at the real
	 * missile's velocity and joins the real path tangentially. */
	Check(1.0f - MZ_Weight(T * 0.01, T) < 1e-3f, "w is flat at the start");
	Check(MZ_Weight(T * 0.99, T) < 1e-3f, "w is flat at the end");
}

/* ---- transforms -------------------------------------------------------- */

/* R_RotateForEntity2 composed literally: GL_Rotatef(yaw, z), then
 * GL_Rotatef(-pitch, y), then GL_Rotatef(-roll, x), applied to v. */
static void RotZ (double deg, const double v[3], double out[3])
{
	double c = cos(deg * MZ_PI / 180), s = sin(deg * MZ_PI / 180);
	out[0] = c * v[0] - s * v[1];
	out[1] = s * v[0] + c * v[1];
	out[2] = v[2];
}

static void RotY (double deg, const double v[3], double out[3])
{
	double c = cos(deg * MZ_PI / 180), s = sin(deg * MZ_PI / 180);
	out[0] = c * v[0] + s * v[2];
	out[1] = v[1];
	out[2] = -s * v[0] + c * v[2];
}

static void RotX (double deg, const double v[3], double out[3])
{
	double c = cos(deg * MZ_PI / 180), s = sin(deg * MZ_PI / 180);
	out[0] = v[0];
	out[1] = c * v[1] - s * v[2];
	out[2] = s * v[1] + c * v[2];
}

static void GLEntity (const float angles[3], const double model[3], float out[3])
{
	double	a[3], b[3], c[3];

	RotX(-angles[2], model, a);
	RotY(-angles[0], a, b);
	RotZ(angles[1], b, c);
	out[0] = (float)c[0];
	out[1] = (float)c[1];
	out[2] = (float)c[2];
}

static void TestAxes (void)
{
	static const float	cases[][3] =
	{
		{0, 0, 0}, {0, 90, 0}, {-30, 45, 0}, {20, 200, 0},
		{-12.5f, 317, 7}, {45, -60, -20}, {-80, 10, 3}
	};
	static const double	mfwd[3] = {1, 0, 0}, mleft[3] = {0, 1, 0}, mup[3] = {0, 0, 1};
	float			f[3], r[3], u[3], gf[3], gl[3], gu[3];
	unsigned		i;

	MZ_AngleVectors(cases[0], f, r, u);
	{
		const float	ef[3] = {1, 0, 0}, er[3] = {0, -1, 0}, eu[3] = {0, 0, 1};
		Check(NearVec(f, ef, 1e-6) && NearVec(r, er, 1e-6) && NearVec(u, eu, 1e-6),
		      "AngleVectors at rest: +x forward, -y right, +z up");
	}
	{
		const float	down[3] = {30, 0, 0};
		MZ_AngleVectors(down, f, r, u);
		Check(f[2] < 0, "positive view pitch looks down");
	}

	/* The model's +x is forward, +y LEFT, +z up: right is -left. */
	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		MZ_EntityAxes(cases[i], f, r, u);
		GLEntity(cases[i], mfwd, gf);
		GLEntity(cases[i], mleft, gl);
		GLEntity(cases[i], mup, gu);
		gl[0] = -gl[0];
		gl[1] = -gl[1];
		gl[2] = -gl[2];
		Check(NearVec(f, gf, 1e-5), "entity forward matches R_RotateForEntity2");
		Check(NearVec(r, gl, 1e-5), "entity right matches R_RotateForEntity2");
		Check(NearVec(u, gu, 1e-5), "entity up matches R_RotateForEntity2");
	}

	/* The view model is stored with pitch negated (CalcGunAngle): its axes
	 * must be the view's own. */
	{
		const float	view[3] = {-25, 130, 0};
		const float	gun[3] = {25, 130, 0};
		float		vf[3], vr[3], vu[3];

		MZ_AngleVectors(view, vf, vr, vu);
		MZ_EntityAxes(gun, f, r, u);
		Check(NearVec(f, vf, 1e-6) && NearVec(r, vr, 1e-6) && NearVec(u, vu, 1e-6),
		      "a view model with negated pitch has the view's axes");
	}
}

static void TestLocalWorld (void)
{
	const float	org[3] = {100, -50, 24};
	const float	ang[3] = {-17, 233, 4};
	const float	local[3] = {23, 7, -4};
	float		f[3], r[3], u[3], w[3], back[3];

	MZ_AngleVectors(ang, f, r, u);
	MZ_LocalToWorld(org, f, r, u, local, w);
	MZ_WorldToLocal(org, f, r, u, w, back);
	Check(NearVec(back, local, 1e-4), "world to local undoes local to world");

	{
		const float	rest[3] = {0, 0, 0}, o[3] = {0, 0, 0};
		const float	expect[3] = {23, -7, -4};

		MZ_AngleVectors(rest, f, r, u);
		MZ_LocalToWorld(o, f, r, u, local, w);
		Check(NearVec(w, expect, 1e-6), "a point right of a view at rest is at -y");
	}
}

/* ---- r_viewmodel_fov ----------------------------------------------------- */

/* NDC of an eye-space point under a GL_Frustum with these half extents at
 * unit distance. */
static void Project (const float eye[3], double tx, double ty, double *x, double *y)
{
	*x = eye[1] / (eye[0] * tx);
	*y = eye[2] / (eye[0] * ty);
}

static void TestFov (void)
{
	static const struct { float fov_x, fov_y, vfov, aspect; } cases[] =
	{
		{90, 73.74f, 60, 4.0f / 3},
		{90, 73.74f, 110, 4.0f / 3},
		{106.26f, 73.74f, 60, 16.0f / 9},
		{106.26f, 73.74f, 110, 16.0f / 9},
		{120, 90, 90, 1.6f}
	};
	unsigned	i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		const float	gun[3] = {28, 9, -11};
		float		eye[3];
		double		gx, gy, wx, wy, tv;

		memcpy(eye, gun, sizeof(eye));
		MZ_ViewmodelFovToWorld(eye, cases[i].fov_x, cases[i].fov_y,
				       cases[i].vfov, cases[i].aspect);
		tv = tan(cases[i].vfov * MZ_PI / 360);
		Project(gun, tv * cases[i].aspect, tv, &gx, &gy);
		Project(eye, tan(cases[i].fov_x * MZ_PI / 360), tan(cases[i].fov_y * MZ_PI / 360), &wx, &wy);
		Check(Near(gx, wx, 1e-5) && Near(gy, wy, 1e-5),
		      "the corrected point is on the gun's pixel under the world projection");
		Check(eye[0] == gun[0], "the correction keeps the depth");
	}

	{
		float	eye[3] = {28, 9, -11};
		const float	same[3] = {28, 9, -11};

		MZ_ViewmodelFovToWorld(eye, 90, 73.74f, 0, 4.0f / 3);
		Check(NearVec(eye, same, 0), "r_viewmodel_fov 0 changes nothing");
	}
	{
		/* At a gun fov equal to the world's vertical fov with the world's
		 * own aspect, the projections match: no change. */
		float		eye[3] = {28, 9, -11};
		const float	same[3] = {28, 9, -11};
		double		fy = 73.739795, fx = atan(tan(fy * MZ_PI / 360) * 4.0 / 3) * 360 / MZ_PI;

		MZ_ViewmodelFovToWorld(eye, (float)fx, (float)fy, (float)fy, 4.0f / 3);
		Check(NearVec(eye, same, 1e-3), "a gun fov equal to the world's moves nothing");
	}
	{
		float	a[3] = {28, 9, -11}, b[3] = {28, 9, -11};

		MZ_ViewmodelFovToWorld(a, 90, 73.74f, 10, 4.0f / 3);
		MZ_ViewmodelFovToWorld(b, 90, 73.74f, 30, 4.0f / 3);
		Check(NearVec(a, b, 0), "the gun fov is clamped to 30 as R_ViewModelBegin does");
		a[1] = b[1] = 9;
		a[2] = b[2] = -11;
		MZ_ViewmodelFovToWorld(a, 90, 73.74f, 179, 4.0f / 3);
		MZ_ViewmodelFovToWorld(b, 90, 73.74f, 170, 4.0f / 3);
		Check(NearVec(a, b, 0), "the gun fov is clamped to 170 as R_ViewModelBegin does");
	}
	{
		/* A narrow gun fov draws the gun bigger: its tip lands farther
		 * from the centre, so the world point moves outwards. */
		float	eye[3] = {28, 9, -11};

		MZ_ViewmodelFovToWorld(eye, 90, 73.74f, 60, 4.0f / 3);
		Check(eye[1] > 9 && eye[2] < -11, "r_viewmodel_fov 60 pushes the tip outwards");
	}
}

/* ---- selection and clamp --------------------------------------------------- */

static void TestNearest (void)
{
	/* purifier, view space: power shot centre, right barrel, left barrel.
	 * Vanilla spawns a barrel shot 6 forward 10 to the side, 6 below the
	 * eye; first seen a tick of flight later. */
	static const float	pur[3][3] = {{27, 0, -11}, {38, 8, -10}, {38, -8, -10}};
	/* spellbook: magic missile hand, bone shards hand */
	static const float	book[2][3] = {{23, 7, -4}, {23, 11, -4}};
	const float		right_shot[3] = {14, 10, -6};
	const float		left_shot[3] = {14, -10, -6};
	const float		centre_shot[3] = {16, 0, -6};
	const float		missile[3] = {20, 7, -1};
	const float		shard[3] = {20, 12, -6};

	Check(MZ_Nearest(pur, 3, right_shot) == 1, "a right-barrel shot takes the right muzzle");
	Check(MZ_Nearest(pur, 3, left_shot) == 2, "a left-barrel shot takes the left muzzle");
	Check(MZ_Nearest(pur, 3, centre_shot) == 0, "a centre shot takes the centre muzzle");
	Check(MZ_Nearest(book, 2, missile) == 0, "a magic missile takes its own hand point");
	Check(MZ_Nearest(book, 2, shard) == 1, "a bone shard takes its own hand point");
	Check(MZ_Nearest(pur, 0, centre_shot) == -1, "no points, no muzzle");
}

static void TestOffset (void)
{
	const float	ok[3] = {0, 39.9f, 0}, edge[3] = {0, 0, 40}, longer[3] = {24, 24, 24};

	Check(!MZ_OffsetTooLong(ok), "a 39.9 unit slide is taken");
	Check(!MZ_OffsetTooLong(edge), "a 40 unit slide is taken");
	Check(MZ_OffsetTooLong(longer), "a 41.6 unit slide is not");
}

/* ---- rules -------------------------------------------------------------- */

static mz_candidate_t Base (void)
{
	mz_candidate_t	c;

	memset(&c, 0, sizeof(c));
	c.enabled = 1;
	c.duration_ok = 1;
	c.entnum = 40;
	c.viewentity = 1;
	c.maxclients = 4;
	c.has_point = 1;
	c.eye_dist = 20;
	c.front = 15;
	c.other_dist = -1;
	c.attack_age = 0.1;
	return c;
}

static void Expect (mz_candidate_t c, mz_verdict_t v, const char *what)
{
	mz_verdict_t	got = MZ_Judge(&c);

	if (got != v)
		fprintf(stderr, "cl_muzzle: %s: got \"%s\", expected \"%s\"\n",
			what, mz_verdict_names[got], mz_verdict_names[v]);
	Check(got == v, what);
}

static void TestJudge (void)
{
	mz_candidate_t	c;

	/* local server: the owner is exact */
	c = Base(); c.local = 1; c.owned = 1; c.moving = 1;
	Expect(c, MZ_ACCEPT, "local, owned, moving, just attacked: accept");
	c.owned = 0;
	Expect(c, MZ_R_NOTMINE, "local, someone else's (a monster's): reject");
	c.gone = 1;
	Expect(c, MZ_R_GONE, "local, freed before the client saw it (hit a wall at once): reject");
	c.gone = 0; c.owned = 1; c.moving = 0;
	Expect(c, MZ_R_STILL, "local, owned but still (the spellbook's hand flash): reject");
	c.moving = 1; c.attack_age = -1;
	Expect(c, MZ_R_NOATTACK, "local, owned but never attacked (a thrown item): reject");
	c.attack_age = MZ_ATTACK_WINDOW + 0.01;
	Expect(c, MZ_R_NOATTACK, "local, owned, attack too long ago: reject");
	c.attack_age = MZ_ATTACK_WINDOW;
	Expect(c, MZ_ACCEPT, "local, owned, attack at the window's edge: accept");
	c.attack_age = 0.1; c.eye_dist = MZ_EYE_RANGE + 1;
	Expect(c, MZ_R_FAR, "local, owned, but first seen far from the eye (a grenade back in view): reject");
	c.eye_dist = 20; c.front = -3;
	Expect(c, MZ_R_BEHIND, "local, owned, but behind the eye: reject");
	c.front = 15; c.eye_dist = MZ_EYE_RANGE;
	Expect(c, MZ_ACCEPT, "local, at the range's edge: accept");

	/* remote server: geometry and the attack bit */
	c = Base();
	Expect(c, MZ_ACCEPT, "remote, near, in front, just attacked: accept");
	c.eye_dist = MZ_EYE_RANGE;
	Expect(c, MZ_ACCEPT, "remote, at the range's edge: accept");
	c.eye_dist = MZ_EYE_RANGE + 0.1f;
	Expect(c, MZ_R_FAR, "remote, beyond the range: reject");
	c = Base(); c.front = 0;
	Expect(c, MZ_R_BEHIND, "remote, level with the eye: reject");
	c.front = -5;
	Expect(c, MZ_R_BEHIND, "remote, behind the eye: reject");
	c = Base(); c.attack_age = -1;
	Expect(c, MZ_R_NOATTACK, "remote, no attack: reject");
	c.attack_age = 0.6;
	Expect(c, MZ_R_NOATTACK, "remote, stale attack: reject");

	/* remote: someone else's shot leaves someone else */
	c = Base(); c.other_dist = 12;
	Expect(c, MZ_R_THEIRS, "remote, nearer a monster than the eye (its arrow): reject");
	c.other_dist = 25;
	Expect(c, MZ_ACCEPT, "remote, nearer the eye than any other entity: accept");
	c.other_dist = -1; c.motion_known = 1; c.moving = 0;
	Expect(c, MZ_R_NOTOUT, "remote effect not flying out along the view: reject");
	c.moving = 1;
	Expect(c, MZ_ACCEPT, "remote effect flying out: accept");
	c = Base(); c.demo = 1; c.attack_age = -1; c.other_dist = 5;
	Expect(c, MZ_R_THEIRS, "demo, a monster's shot by the monster: reject");

	/* demo: no input to read */
	c = Base(); c.demo = 1; c.attack_age = -1;
	Expect(c, MZ_ACCEPT, "demo, near and in front: accept without input");
	c.eye_dist = 100;
	Expect(c, MZ_R_FAR, "demo, too far: reject");
	c.eye_dist = 20; c.front = -1;
	Expect(c, MZ_R_BEHIND, "demo, behind: reject");

	/* the shooter's own entities */
	c = Base(); c.local = 1; c.owned = 1; c.moving = 1; c.entnum = 1;
	Expect(c, MZ_R_PLAYER, "the view entity: reject");
	c.entnum = 4;
	Expect(c, MZ_R_PLAYER, "a player slot: reject");
	c.entnum = 5;
	Expect(c, MZ_ACCEPT, "the first slot past the players: accept");
	c = Base(); c.entnum = 0;
	Expect(c, MZ_ACCEPT, "a client-side effect (no slot): judged on geometry");
	c = Base(); c.entnum = 77; c.viewentity = 77;
	Expect(c, MZ_R_PLAYER, "a view entity past the player slots (a camera): reject");

	/* no gun on screen to start from */
	c = Base(); c.local = 1; c.owned = 1; c.moving = 1; c.chase = 1;
	Expect(c, MZ_R_CHASE, "chase view: reject");
	c.chase = 0; c.intermission = 1;
	Expect(c, MZ_R_INTERMISSION, "intermission: reject");
	c.intermission = 0; c.dead = 1;
	Expect(c, MZ_R_DEAD, "dead: reject");
	c.dead = 0; c.gun_hidden = 1;
	Expect(c, MZ_R_NOGUN, "r_drawviewmodel 0: reject");
	c.gun_hidden = 0; c.has_point = 0;
	Expect(c, MZ_R_NOPOINT, "a view model with no muzzle entry: reject");
	c.foreign_mesh = 1;
	Expect(c, MZ_R_FOREIGN, "a mod's mesh under a retail name: reject, said as such");

	/* the cvars */
	c = Base(); c.local = 1; c.owned = 1; c.moving = 1; c.enabled = 0;
	Expect(c, MZ_R_OFF, "cl_muzzle 0: reject everything");
	c.enabled = 1; c.duration_ok = 0;
	Expect(c, MZ_R_NOTIME, "cl_muzzle_time 0: reject");

	Check(sizeof(mz_verdict_names) / sizeof(mz_verdict_names[0]) == MZ_NUM_VERDICTS,
	      "every verdict has a name");
}

/* ---- whose mesh the gun is ---------------------------------------------- */

/* The muzzle points fit the retail meshes only.  Storm over Thyrion ships its
 * own models/spllbook.mdl, the casting hand on the other side; before
 * mz_meshes the tomed fire spell's shards left from the retail hand's spot,
 * beside SoT's.  The SoT numbers are that file's header. */
static void TestRetailMesh (void)
{
	const float	sc[3] = {0.155869484f, 0.233552173f, 0.194873005f};
	const float	so[3] = {-1.07000065f, -35.0960007f, -45.0040016f};
	const float	sot_sc[3] = {0.105882354f, 0.160784319f, 0.101960786f};
	const float	sot_so[3] = {11.0f, -21.0f, -21.0f};
	/* Portals' RAPO axe: data1's counts but for the verts, which are not compared */
	const float	axe_sc[3] = {0.286862046f, 0.159159824f, 0.307913244f};
	const float	axe_so[3] = {-22.572998f, -31.6089993f, -53.3149986f};
	float		nudged[3];
	int		i, j;

	Check(MZ_RetailMesh("models/spllbook.mdl", 438, 118, sc, so), "the retail spellbook is retail");
	Check(!MZ_RetailMesh("models/spllbook.mdl", 592, 218, sot_sc, sot_so),
	      "Storm over Thyrion's spellbook is not");
	Check(MZ_RetailMesh("models/axe.mdl", 332, 20, axe_sc, axe_so), "data1's and Portals' axe are one mesh");
	Check(!MZ_RetailMesh("models/axe.mdl", 438, 118, sc, so), "the spellbook's numbers under another name");
	Check(!MZ_RetailMesh("models/spllbook2.mdl", 438, 118, sc, so), "a name with no row");
	Check(!MZ_RetailMesh("models/spllbook.md", 438, 118, sc, so), "a prefix of a name is not the name");
	Check(!MZ_RetailMesh("models/spllbook.mdl", 437, 118, sc, so), "one triangle fewer");
	Check(!MZ_RetailMesh("models/spllbook.mdl", 438, 119, sc, so), "one frame more");
	for (i = 0; i < 6; i++)
	{
		const float	*src = i < 3 ? sc : so;

		for (j = 0; j < 3; j++)
			nudged[j] = src[j];
		nudged[i % 3] = nextafterf(nudged[i % 3], 1e9f);
		Check(!MZ_RetailMesh("models/spllbook.mdl", 438, 118, i < 3 ? nudged : sc, i < 3 ? so : nudged),
		      "one ulp off in the quantisation frame is another mesh");
	}

	/* every row matches itself, and only its own name */
	for (i = 0; i < MZ_NUMMESHES; i++)
	{
		const mz_mesh_t	*m = &mz_meshes[i];

		Check(MZ_RetailMesh(m->model, m->numtris, m->numframes, m->scale, m->scale_origin),
		      "a fingerprint row matches its own mesh");
		for (j = 0; j < i; j++)
			Check(strcmp(mz_meshes[j].model, m->model) != 0, "one row per model");
	}
}

/* ---- proving and holding a provisional slide ------------------------------ */

static void TestFliesOut (void)
{
	const float	fwd[3] = {1, 0, 0};
	const float	still[3] = {0, 0, 0};
	const float	shot[3] = {13.9f, 0.5f, 0};	/* 1000 u/s for one 72 Hz tick */
	const float	slow[3] = {1.0f, 0, 0};		/* 72 u/s */
	const float	back[3] = {-14, 0, 0};		/* a monster's shot coming at you */
	const float	across[3] = {3, 14, 0};		/* crossing the view */
	const float	spread[3] = {12, 6, 2};		/* a spread shot, 28 degrees out */
	const float	vel[3] = {777, 100, -50};	/* a bone shard's velocity */

	Check(!MZ_FliesOut(still, 1.0 / 72, fwd), "an entity that held still did not fly out");
	Check(MZ_FliesOut(shot, 1.0 / 72, fwd), "a shot at 1000 u/s flew out");
	Check(!MZ_FliesOut(slow, 1.0 / 72, fwd), "72 u/s is too slow for a shot");
	Check(!MZ_FliesOut(back, 1.0 / 72, fwd), "coming back at the eye is not flying out");
	Check(!MZ_FliesOut(across, 1.0 / 72, fwd), "crossing the view is not flying out");
	Check(MZ_FliesOut(spread, 1.0 / 72, fwd), "a spread shot flies out");
	Check(MZ_FliesOut(vel, 1, fwd), "a velocity is a displacement over one second");
	Check(!MZ_FliesOut(shot, 0, fwd), "no time passed, nothing proven");
}

static void TestHold (void)
{
	const float	u[3] = {1, 0, 0};
	const float	prev[3] = {-888.1f, 0, 41};
	float		d[3];

	/* the real shot held still and the weight fell: the natural drawn
	 * position walked back 2.9 along the way it is going */
	d[0] = -891.0f; d[1] = 0.5f; d[2] = 41.2f;
	MZ_HoldProgress(prev, u, 26, d);
	Check(Near(d[0], -888.1, 1e-4), "a falling weight never walks the shot backwards");
	Check(Near(d[1], 0.5, 1e-6) && Near(d[2], 41.2, 1e-6), "only progress along the way is held");

	d[0] = -880.0f; d[1] = 0; d[2] = 41;
	MZ_HoldProgress(prev, u, 26, d);
	Check(d[0] == -880.0f, "progress ahead of last frame is left alone");

	d[0] = -891.0f; d[1] = 0; d[2] = 41;
	MZ_HoldProgress(prev, u, 1, d);
	Check(Near(d[0], -890.0, 1e-4), "the hold is capped, so the slide still ends on the real origin");

	d[0] = -891.0f; d[1] = 0; d[2] = 41;
	MZ_HoldProgress(prev, u, 0, d);
	Check(d[0] == -891.0f, "at the end of the slide nothing is held");
}

static void TestSegment (void)
{
	const float	a[3] = {0, 0, 0}, b[3] = {20, 0, 0};
	const float	mid[3] = {10, 5, 0}, past[3] = {26, 0, 8}, before[3] = {-3, 4, 0};

	Check(Near(MZ_SegmentDist(a, b, mid), 5, 1e-5), "distance to the middle of a segment");
	Check(Near(MZ_SegmentDist(a, b, past), 10, 1e-5), "distance past its end");
	Check(Near(MZ_SegmentDist(a, b, before), 5, 1e-5), "distance before its start");
	Check(Near(MZ_SegmentDist(a, a, mid), sqrt(125), 1e-4), "a segment of no length is a point");

	/* raven staff: a split raven 26 from the eye, 6 from the raven */
	Check(MZ_IsChild(6, 26), "a shot leaving a sliding shot in flight is its child");
	/* crossbow: the next bolt 10 from the eye, 25 from the first bolt */
	Check(!MZ_IsChild(25, 10), "the gun's next shot is not the last one's child");
	Check(!MZ_IsChild(33, 60), "too far from the sliding shot");
	Check(MZ_IsChild(32, 60), "at the edge of the range");
}


/* ---- the gun's depth slice (#1197) ------------------------------------ */

static void TestGunReach (void)
{
	/* models/boneshot.mdl and models/spllbook.mdl as retail ships them: the
	 * .mdl header's origin, and origin + 255 * scale */
	const float	shard_mins[3] = {-3.5f, -1.4369f, -1.0352f};
	const float	shard_maxs[3] = {12.6f, 1.4224f, 1.0286f};
	const float	book_mins[3] = {-1.07f, -35.096f, -45.004f};
	const float	book_maxs[3] = {38.677f, 24.460f, 4.689f};
	const float	eye[3] = {100, 200, 50};
	const float	unit_mins[3] = {-1, -2, -2}, unit_maxs[3] = {1, 1, 2};
	float		shard_r = MZ_BoundsRadius(shard_mins, shard_maxs);
	float		book_r = MZ_BoundsRadius(book_mins, book_maxs);
	float		shot[3], gun[3], reach;

	Check(Near(MZ_BoundsRadius(unit_mins, unit_maxs), 3.0, 1e-6),
	      "bounds radius takes the far side of each axis");
	Check(Near(shard_r, 12.724, 0.01), "the bone shard's radius");

	/* The bone shards spell's muzzle, 23 forward, 11 right, 4 down, with the
	 * view along +x (right is -y): the shot's first drawn frame.  It is level
	 * with the hand, so it has to share the hand's slice, or the hand drawn
	 * nearer than the world hides it there and it seems to start behind. */
	shot[0] = eye[0] + 23; shot[1] = eye[1] - 11; shot[2] = eye[2] - 4;
	Check(MZ_InGunReach(shot, shard_r, eye, eye, book_r),
	      "a bone shard at the casting hand is drawn in the gun's slice");

	/* One tick of flight at 1500 u/s past the hand is still within it. */
	shot[0] = eye[0] + 23 + 21;
	Check(MZ_InGunReach(shot, shard_r, eye, eye, book_r),
	      "a bone shard a tick past the hand is still in the gun's slice");

	/* Past the gun's far side it is behind all of it: back to the world's
	 * slice, so a wall it reaches sorts against it again. */
	shot[0] = eye[0] + 200; shot[1] = eye[1]; shot[2] = eye[2];
	Check(!MZ_InGunReach(shot, shard_r, eye, eye, book_r),
	      "a bone shard 200 out is drawn in the world's slice");

	/* The boundary: shot's near side exactly at the gun's far side is out. */
	reach = book_r;
	shot[0] = eye[0] + reach + shard_r + 0.01f;
	Check(!MZ_InGunReach(shot, shard_r, eye, eye, book_r),
	      "just past the gun's far side is out");
	shot[0] = eye[0] + reach + shard_r - 0.01f;
	Check(MZ_InGunReach(shot, shard_r, eye, eye, book_r),
	      "just inside the gun's far side is in");

	/* The bob and cl_gun_z push the gun out from the eye; its reach goes
	 * with it. */
	gun[0] = eye[0] + 6; gun[1] = eye[1]; gun[2] = eye[2];
	shot[0] = eye[0] + reach + shard_r + 3;
	Check(MZ_InGunReach(shot, shard_r, eye, gun, book_r),
	      "a gun moved out from the eye reaches farther");
}

int main (void)
{
	TestWeight();
	TestAxes();
	TestLocalWorld();
	TestFov();
	TestNearest();
	TestOffset();
	TestJudge();
	TestRetailMesh();
	TestFliesOut();
	TestHold();
	TestSegment();
	TestGunReach();

	if (failures)
	{
		fprintf(stderr, "cl_muzzle: %d failure(s)\n", failures);
		return 1;
	}
	printf("cl_muzzle: all checks passed\n");
	return 0;
}

/*
 * cl_muzzle_math.h -- the arithmetic and the rules behind cl_muzzle.c
 *
 * Header-only and dependency-free, like host_tick.h, so
 * engine/tests/cl_muzzle_test.c can pin every decision cl_muzzle.c makes
 * without linking the client.  Vectors are plain float[3].
 */
#ifndef H2_CL_MUZZLE_MATH_H
#define H2_CL_MUZZLE_MATH_H

#include <math.h>
#include <string.h>

#define MZ_PI		3.14159265358979323846

/* How far from the camera a shot may first be seen and still be ours, when
 * only geometry can say so.  Vanilla puts a player shot at most 16 forward of
 * the eye, 20 to the side and 6 below it, under 27 units away, and one 72 Hz
 * tick of flight at up to 1500 u/s adds 21 before the client sees it.  The
 * one spawn farther out, the tomed magic missile 48 forward, does without a
 * slide; a monster's shot, leaving a body at least two hulls away, mostly
 * starts beyond this. */
#define MZ_EYE_RANGE		48.0f
/* Longest slide.  The longest a real shot needs is the axe blade's, from a
 * muzzle 43 forward of the eye to its spawn 10 forward: 34 units in-engine.
 * Anything farther is not the shot the gun fired, or has already flown too
 * far for a slide to read as leaving the gun. */
#define MZ_MAX_OFFSET		40.0f
/* The attack bit must have gone to the server this recently.  A tap starts the
 * weapon's fire animation and the shot leaves on a later frame of it, at
 * 0.05 s a frame: the warhammer's Throw7 about 0.35 s in, the spellbook's
 * mfire5 about 0.25 s. */
#define MZ_ATTACK_WINDOW	0.5
/* Off a local server nothing says a new entity moves, so it is kept undrawn
 * until the next server update shows it flying out along the view: at least
 * this fast (the slowest player shot, the raven, makes 600), and within 60
 * degrees of the view (MZ_OUT_COS). */
#define MZ_MIN_SPEED		200.0f
#define MZ_OUT_COS		0.5f
/* A new shot first seen this close to where a sliding shot has just been,
 * and nearer it than the eye, is that shot's child (the raven staff's split
 * ravens leave from the raven in flight) and takes over its slide. */
#define MZ_INHERIT_RANGE	32.0f
/* The server keeps a freed edict out of use this long (ED_Alloc), so the same
 * slot coming back with the same model sooner is the same entity, resent.
 * Not quite always: ED_Alloc reuses at once a slot that was freed in the
 * first 2 s of a map (freetime < 2, pr_edict.c).  A same-model shot there carries on the old slide, at
 * worst a 40-unit offset for cl_muzzle_time, which is cosmetic and rare
 * enough not to be worth another mechanism. */
#define MZ_SAME_LIFE		0.5

/* Weight of the offset, age seconds into a slide of duration seconds.
 * Smoothstep, 1 - s^2 (3 - 2s) = (1 - s)^2 (1 + 2s): its slope is zero at both
 * ends, so on the first frame the drawn missile leaves the muzzle at the real
 * missile's velocity (no kink out of the gun), and at the end it merges into
 * the real path tangentially (no kink onto it).  Monotone in between, so it
 * never overshoots the real path.  Exactly 0 at and after duration: the caller
 * then draws the real origin untouched. */
static inline float MZ_Weight (double age, double duration)
{
	double	s;

	if (duration <= 0 || age >= duration)
		return 0.0f;
	if (age <= 0)
		return 1.0f;
	s = age / duration;
	return (float)((1.0 - s) * (1.0 - s) * (1.0 + 2.0 * s));
}

/* Quake's AngleVectors: forward, right and up of a view with these
 * (pitch, yaw, roll) angles, positive pitch looking down. */
static inline void MZ_AngleVectors (const float angles[3], float fwd[3],
				    float right[3], float up[3])
{
	double	sp, cp, sy, cy, sr, cr;

	sp = sin(angles[0] * MZ_PI / 180.0);	cp = cos(angles[0] * MZ_PI / 180.0);
	sy = sin(angles[1] * MZ_PI / 180.0);	cy = cos(angles[1] * MZ_PI / 180.0);
	sr = sin(angles[2] * MZ_PI / 180.0);	cr = cos(angles[2] * MZ_PI / 180.0);

	fwd[0] = (float)(cp * cy);
	fwd[1] = (float)(cp * sy);
	fwd[2] = (float)(-sp);
	right[0] = (float)(-sr * sp * cy + cr * sy);
	right[1] = (float)(-sr * sp * sy - cr * cy);
	right[2] = (float)(-sr * cp);
	up[0] = (float)(cr * sp * cy + sr * sy);
	up[1] = (float)(cr * sp * sy - sr * cy);
	up[2] = (float)(cr * cp);
}

/* The axes an entity is drawn with.  R_RotateForEntity2 turns the model by
 * yaw about +z, then by -angles[PITCH] about +y, then by -angles[ROLL] about
 * +x, which is a view with pitch and roll both negated (entity pitch is stored
 * negated, "because entity pitches are actually backward"). */
static inline void MZ_EntityAxes (const float angles[3], float fwd[3],
				  float right[3], float up[3])
{
	float	view[3];

	view[0] = -angles[0];
	view[1] = angles[1];
	view[2] = -angles[2];
	MZ_AngleVectors(view, fwd, right, up);
}

/* org + fwd*local[0] + right*local[1] + up*local[2] */
static inline void MZ_LocalToWorld (const float org[3], const float fwd[3],
				    const float right[3], const float up[3],
				    const float local[3], float out[3])
{
	int	i;

	for (i = 0; i < 3; i++)
		out[i] = org[i] + fwd[i] * local[0] + right[i] * local[1] + up[i] * local[2];
}

/* The inverse for orthonormal axes: p in (forward, right, up) of the frame. */
static inline void MZ_WorldToLocal (const float org[3], const float fwd[3],
				    const float right[3], const float up[3],
				    const float p[3], float out[3])
{
	float	d[3];
	int	i;

	for (i = 0; i < 3; i++)
		d[i] = p[i] - org[i];
	out[0] = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
	out[1] = d[0] * right[0] + d[1] * right[1] + d[2] * right[2];
	out[2] = d[0] * up[0] + d[1] * up[1] + d[2] * up[2];
}

/*
 * r_viewmodel_fov: move an eye-space point drawn with the gun's projection
 * to where the world's projection draws the same pixel.  eye is (depth,
 * right, up) from the camera.
 *
 * Both projections are GL_Frustum on the same viewport with the camera at the
 * eye; only their extents differ.  At depth d a point (r, u) lands on
 *   world (R_SetupGL):          x = r / (d tan(fov_x/2)),
 *                               y = u / (d tan(fov_y/2));
 *   gun   (R_ViewModelBegin):   x = r / (d tan(vfov/2) aspect),
 *                               y = u / (d tan(vfov/2)),
 * r_viewmodel_fov being the gun's VERTICAL fov, clamped to [30, 170], and
 * aspect the refdef vrect's width / height.  Keeping the depth, the world
 * point on the gun's pixel is
 *   r' = r tan(fov_x/2) / (tan(vfov/2) aspect),   u' = u tan(fov_y/2) / tan(vfov/2).
 * vfov <= 0 is the cvar off: the gun is drawn with the world's projection.
 */
static inline void MZ_ViewmodelFovToWorld (float eye[3], float fov_x, float fov_y,
					   float vfov, float aspect)
{
	double	tv;

	if (vfov <= 0 || aspect <= 0)
		return;
	if (vfov < 30)
		vfov = 30;
	if (vfov > 170)
		vfov = 170;
	tv = tan(vfov * MZ_PI / 360.0);
	eye[1] = (float)(eye[1] * tan(fov_x * MZ_PI / 360.0) / (tv * aspect));
	eye[2] = (float)(eye[2] * tan(fov_y * MZ_PI / 360.0) / tv);
}

/* Index of the view-space point nearest target across the view, or -1 for
 * none.  Depth is left out: by the time the client first sees a missile it
 * has flown an unknown distance forward, but hardly any sideways, so depth
 * would pick the purifier's centre muzzle (27 forward) for a barrel shot
 * first seen 14 forward and 10 right, over the barrel's (38 forward, 8 right). */
static inline int MZ_Nearest (const float (*points)[3], int count, const float target[3])
{
	int	i, best;
	float	d, bestd;

	best = -1;
	bestd = 0;
	for (i = 0; i < count; i++)
	{
		float	dr = points[i][1] - target[1];
		float	du = points[i][2] - target[2];

		d = dr * dr + du * du;
		if (best < 0 || d < bestd)
		{
			best = i;
			bestd = d;
		}
	}
	return best;
}

/* Did a displacement d over dt seconds fly out along the view fwd, at shot
 * speed?  An entity that held still, came at the eye or crossed the view did
 * not.  A velocity is a displacement over one second. */
static inline int MZ_FliesOut (const float d[3], double dt, const float fwd[3])
{
	float	along = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
	float	len = (float)sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);

	if (dt <= 0)
		return 0;
	return along >= MZ_MIN_SPEED * dt && along >= MZ_OUT_COS * len;
}

/* Hold drawn so its progress along the direction of travel u (unit) is not
 * behind last frame's drawn prev, holding back at most cap.  Vanilla parks a
 * new missile for a frame or two before its lerp starts; the slide's weight
 * falls meanwhile and would walk the drawn shot backwards.  cap shrinks with
 * the weight, so the slide still ends exactly on the real origin. */
static inline void MZ_HoldProgress (const float prev[3], const float u[3], float cap,
				    float drawn[3])
{
	float	behind = (prev[0] - drawn[0]) * u[0] + (prev[1] - drawn[1]) * u[1]
			+ (prev[2] - drawn[2]) * u[2];
	int	i;

	if (behind <= 0)
		return;
	if (behind > cap)
		behind = cap;
	for (i = 0; i < 3; i++)
		drawn[i] += u[i] * behind;
}

/* Distance from p to the segment a-b. */
static inline float MZ_SegmentDist (const float a[3], const float b[3], const float p[3])
{
	float	ab[3], ap[3], t, len2, d2;
	int	i;

	for (i = 0; i < 3; i++)
	{
		ab[i] = b[i] - a[i];
		ap[i] = p[i] - a[i];
	}
	len2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
	t = len2 > 0 ? (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / len2 : 0;
	if (t < 0)
		t = 0;
	if (t > 1)
		t = 1;
	d2 = 0;
	for (i = 0; i < 3; i++)
	{
		float	e = ap[i] - ab[i] * t;
		d2 += e * e;
	}
	return (float)sqrt(d2);
}

/* A shot first seen parent_dist from a sliding shot's recent path and
 * eye_dist from the eye is that shot's child.  The second test keeps out the
 * gun's own next shot: the crossbow's three bolts leave 0.05 s apart from the
 * eye, while the first is still sliding 20 to 30 units ahead. */
static inline int MZ_IsChild (float parent_dist, float eye_dist)
{
	return parent_dist <= MZ_INHERIT_RANGE && parent_dist < eye_dist;
}

/* A slide this long is not taken (MZ_MAX_OFFSET). */
static inline int MZ_OffsetTooLong (const float offset[3])
{
	return offset[0] * offset[0] + offset[1] * offset[1] + offset[2] * offset[2]
		> MZ_MAX_OFFSET * MZ_MAX_OFFSET;
}

/* Radius of the sphere about a model's origin that holds its bounds. */
static inline float MZ_BoundsRadius (const float mins[3], const float maxs[3])
{
	float	r2 = 0;
	int	i;

	for (i = 0; i < 3; i++)
	{
		float	a = fabsf(mins[i]) > fabsf(maxs[i]) ? fabsf(mins[i]) : fabsf(maxs[i]);
		r2 += a * a;
	}
	return (float)sqrt(r2);
}

/*
 * GitHub #1197.  The view model is drawn in its own depth slice, in front of
 * everything the world draws, so a shot drawn at the muzzle in the world's
 * depth is hidden wherever the gun covers it on screen: the bone shards
 * seemed to come from behind the Necromancer's hand.  A sliding shot that
 * could still be level with some part of the gun is drawn in the gun's slice,
 * where the two sort by their real depths.  Past the far side of the gun's
 * bounds it is behind all of the gun in either slice, so it goes back to the
 * world's and sorts against a wall again.  Distances are from the eye; each
 * radius bounds its model about its origin.
 */
static inline int MZ_InGunReach (const float shot[3], float shot_radius,
				 const float eye[3], const float gun[3], float gun_radius)
{
	float	s = 0, g = 0;
	int	i;

	for (i = 0; i < 3; i++)
	{
		s += (shot[i] - eye[i]) * (shot[i] - eye[i]);
		g += (gun[i] - eye[i]) * (gun[i] - eye[i]);
	}
	return (float)sqrt(s) - shot_radius < (float)sqrt(g) + gun_radius;
}

/* The same, for a shot fired from an eye eyeshift behind the camera's (a
 * HexenWorld shot, fired where the server had us a round trip ago): the
 * slide carries the camera's move since, and only the rest is held to
 * MZ_MAX_OFFSET.  A zero eyeshift is MZ_OffsetTooLong. */
static inline int MZ_OffsetTooLongShifted (const float offset[3], const float eyeshift[3])
{
	float	rest[3];
	int	i;

	for (i = 0; i < 3; i++)
		rest[i] = offset[i] - eyeshift[i];
	return MZ_OffsetTooLong (rest);
}

/*
 * The retail view models the muzzle points were measured on, one row per
 * mesh: the .mdl header's triangle and frame counts and its quantisation frame
 * (scale, scale_origin), exactly as the file stores them and the loader keeps
 * them.  A mod that ships its own mesh under a retail name -- Storm over
 * Thyrion's spllbook.mdl, whose casting hand is on the other side -- matches
 * none of them, and its shots draw from the eye as vanilla's do, instead of
 * from a point beside the gun (#567).  A reskin keeps the mesh and matches.
 * The vertex count is not compared: Portals' RAPO copies count theirs
 * differently from data1's IDPO ones while the mesh is the same.
 *
 * Written by `tools/muzzle_fingerprints.py --emit <basedir>` from the retail
 * paks; `--check` holds them to the paks bit for bit, and its no-data mode
 * (lint) to mz_points in cl_muzzle.c, one row per model there.
 */
typedef struct
{
	const char	*model;
	int		numtris;
	int		numframes;
	float		scale[3];
	float		scale_origin[3];
} mz_mesh_t;

static const mz_mesh_t mz_meshes[] =
{
	{"models/axe.mdl",	332, 20, {0.286862046f, 0.159159824f, 0.307913244f}, {-22.572998f, -31.6089993f, -53.3149986f}},
	{"models/vorpal.mdl",	276, 41, {0.238178968f, 0.286424369f, 0.224243864f}, {-21.8220005f, -43.0369987f, -39.4230042f}},
	{"models/purifier.mdl",	334, 37, {0.183786631f, 0.147725686f, 0.133618593f}, {-8.20899963f, -20.1760006f, -32.2169991f}},
	{"models/crossbow.mdl",	182, 34, {0.1716685f, 0.218456432f, 0.0894533321f}, {0.573655486f, -27.7490005f, -29.3890018f}},
	{"models/v_assgr.mdl",	443, 19, {0.162909478f, 0.20604533f, 0.149736807f}, {-13.5270004f, -32.5649986f, -25.5790005f}},
	{"models/scarabst.mdl",	422, 44, {0.144736469f, 0.278757334f, 0.274419039f}, {4.23912764f, -44.8660011f, -63.7249985f}},
	{"models/spllbook.mdl",	438, 118, {0.155869484f, 0.233552173f, 0.194873005f}, {-1.07000065f, -35.0960007f, -45.0040016f}},
	{"models/ravenstf.mdl",	313, 17, {0.108198516f, 0.111688167f, 0.0472470149f}, {-0.68200016f, -11.0930004f, -16.9400005f}},
	{"models/warhamer.mdl",	302, 71, {0.276965886f, 0.351061106f, 0.340309471f}, {-23.6955738f, -53.6057663f, -56.9872208f}},
	{"models/icestaff.mdl",	341, 50, {0.118155427f, 0.104185231f, 0.100589618f}, {1.83240438f, -6.88000011f, -30.3090019f}},
	{"models/meteor.mdl",	244, 28, {0.265513867f, 0.14588511f, 0.145770013f}, {-36.1969986f, -22.2360001f, -36.0009995f}},
	{"models/sucwp1.mdl",	332, 80, {0.136451736f, 0.19999218f, 0.159660012f}, {0.0f, -15.8290005f, -36.0629997f}},
	{"models/sucwp2.mdl",	504, 190, {0.13626416f, 0.292004704f, 0.21978116f}, {0.0f, -35.4770012f, -47.9990005f}},
	{"models/sucwp3.mdl",	500, 190, {0.142384142f, 0.315949321f, 0.221476808f}, {0.0f, -37.3260155f, -48.7746315f}},
	{"models/sucwp4.mdl",	388, 92, {0.0726638064f, 0.172989443f, 0.155439615f}, {9.26463509f, -24.3519993f, -33.855999f}},
};
#define MZ_NUMMESHES	(int)(sizeof(mz_meshes) / sizeof(mz_meshes[0]))

/* Is the mesh loaded as `model` the retail one its muzzle points were read
 * off?  Exact float compares: both sides are the file's own bits. */
static inline int MZ_RetailMesh (const char *model, int numtris, int numframes,
				 const float scale[3], const float scale_origin[3])
{
	int	i, j;

	for (i = 0; i < MZ_NUMMESHES; i++)
	{
		const mz_mesh_t	*m = &mz_meshes[i];
		const char	*a = m->model, *b = model;

		while (*a && *a == *b)
			a++, b++;
		if (*a || *b || m->numtris != numtris || m->numframes != numframes)
			continue;
		for (j = 0; j < 3; j++)
			if (m->scale[j] != scale[j] || m->scale_origin[j] != scale_origin[j])
				break;
		if (j == 3)
			return 1;
	}
	return 0;
}

/*
 * HexenWorld, cl_muzzle_hw (#574).  The server there is always remote and
 * sends no owner, so a shot is ours only by the evidence the client has:
 * a recent attack of ours, the view model that fires this kind of shot, a
 * first position near our eye, and one shot per attack for a weapon that
 * fires once per attack.
 *
 * Covered: the flyers HexenWorld draws as client effects (bone shards, bone
 * ball, crossbow bolts, scarab drill), the single-missile temp-entity
 * flyers (cl_hw_tent_fx.inc: axe blade and its tail, vorpal shot, purifier
 * fireball, ice shard, meteor, mega meteor, acid orb, acid blob, lightning
 * ball, blood rain), the pooled flyers (cl_hw_projectiles.inc: the magic
 * missile and its tomed volley, the blizzard ball, the raven staff's shot
 * and the shots it splits into), and the packet entities (the tomed
 * warhammer throw, the assassin's grenade and its tomed big one, the tomed
 * scarab staff's ball and its wings, the tomed raven staff's birdmsl2).
 *
 * Never: the tomed raven staff's ravens (svc_nails group 0), which burst
 * from that missile half a second out (ravenstf.hc, ravenmissile_explode),
 * not from the gun; the streams and beams, which leave nothing to slide
 * (sunstaff, cube beam, chain lightning, TE_FIREWALL, TE_POWERFLAME); and
 * CE_HW_SCARABCHAIN, no shot at all: the HexenWorld gamecode starts it at a
 * hooked victim (setstaff.hc, Hook), never at the gun.  Nor a packet-entity
 * shot first seen behind the eye: the warhammer spawns 2 forward of a point
 * 6 below it (warhamer.hc, ThrowHammer; client.hc proj_ofs), so thrown more
 * than about 20 degrees up it is judged behind and drawn as stock.
 */

/* effects.h's numbers, which cl_muzzle.c asserts equal; this header has no
 * engine includes. */
#define MZ_CE_BONESHARD		40
#define MZ_CE_HW_BONEBALL	67
#define MZ_CE_HW_XBOWSHOOT	71
#define MZ_CE_HW_DRILLA		73

/* HexenWorld temp entities have numbers of their own that overlap the
 * effects' (TE 71 is the purifier fireball, CE 71 the crossbow), so a temp
 * entity is judged as type MZ_HW_TENT (its TE number).  The TE numbers are
 * cl_hw_tent.inc's, which tools/test_hw_muzzle.py holds these to. */
#define MZ_HW_TENT(te)		(256 + (te))
#define MZ_TE_BLOODRAIN		MZ_HW_TENT (69)
#define MZ_TE_AXE		MZ_HW_TENT (70)
#define MZ_TE_PURIFY2_MISSILE	MZ_HW_TENT (71)
#define MZ_TE_SWORD_SHOT	MZ_HW_TENT (72)
#define MZ_TE_ICESHOT		MZ_HW_TENT (73)
#define MZ_TE_METEOR		MZ_HW_TENT (74)
#define MZ_TE_LIGHTNINGBALL	MZ_HW_TENT (75)
#define MZ_TE_MEGAMETEOR	MZ_HW_TENT (76)
#define MZ_TE_ACID_BALL_FLY	MZ_HW_TENT (79)
#define MZ_TE_ACID_BLOB_FLY	MZ_HW_TENT (80)

/* The parts of one temp-entity shot all start within this of its first: the
 * blood rain's side drops 7 to either side, the axe blade's tail and the ice
 * shard's glow on it, the tomed axe's second blade half a unit off. */
#define MZ_HW_GROUP_RANGE	16.0f

/*
 * The pooled flyers.  HexenWorld's server sends some missiles not as
 * entities but as bare positions, rebuilt with every message: svc_packmissile
 * for every ball.mdl edict, typed 1 when its scale is about 0.1 (the tomed
 * ice staff's blizzard ball) and 2 otherwise (the magic missile, and the
 * eidolon's), and svc_nails for ravproj.mdl (group 0) and vindsht1.mdl
 * (group 1, the raven staff's shot) (engine/rust/src/sv_ents_hw.rs, once
 * hexenworld/server/sv_ents.c: SV_EmitMissileUpdate, SV_EmitRavenUpdate).  A kind is the pool and its
 * type.  Any other packed type is no retail shot and slides never.
 */
#define MZ_HW_POOL(k)		(512 + (k))
#define MZ_PM_BLIZZARD		MZ_HW_POOL (1)
#define MZ_PM_MAGICMISSILE	MZ_HW_POOL (2)
#define MZ_NAIL_RAVEN		MZ_HW_POOL (16)
#define MZ_NAIL_RAVENSHOT	MZ_HW_POOL (17)

static inline int MZ_HW_PoolKind (int nails, int type)
{
	if (nails)
		return MZ_HW_POOL (16 + (type & 1));
	return MZ_HW_POOL (type & 15);
}

/* Does a pooled shot of this kind split in flight?  Only the raven staff's:
 * 0.05 s out it becomes three, and each of those two more 0.2 to 0.3 s on,
 * all from its real origin (ravenstf.hc, split, missle_straight1).  A new
 * entry beside any other kind's sliding shot is another shot. */
static inline int MZ_HW_PoolSplits (int kind)
{
	return kind == MZ_NAIL_RAVENSHOT;
}

/* A pooled shot is first seen where the server has flown it, not where it
 * was fired: hwsv runs a new missile one 0.05 s tick at once (SV_RunNewmis),
 * then up to sv_maxtic (0.1 s) more before the message goes out, so our
 * own magic missile is first seen 50 to 150 units out.  It is judged off
 * the view axis instead (MZ_HW_OffAxis): our shot leaves at most 21 units
 * off it (the magic missile's 7 right and 5 up, plus the tomed volley's
 * 75 u/s of spread over 0.15 s), and no farther ahead than the raven
 * staff's shot gets: 14 forward, then 0.15 s at 1200 u/s, 194 units. */
#define MZ_HW_POOL_LATERAL	32.0f
#define MZ_HW_POOL_AHEAD	208.0f
/* Nor can an entity's centre lie this near the path from beside our eye to
 * where it is first seen: whoever stands there fired it, or our own would
 * have hit them (a player's hull is 32 wide and 56 tall). */
#define MZ_HW_POOL_BODY		32.0f
/* The parts of one pooled volley: the tomed magic missile's three leave in
 * one server frame, and the last of them alone gets SV_RunNewmis's tick, 50
 * units on. */
#define MZ_HW_POOL_GROUP	64.0f

/*
 * A pooled entry carries no id and no lifetime, so a slide follows it from
 * one message to the next by nearest neighbour: each track predicts where
 * its missile is now from its last position and velocity, and takes the
 * nearest entry of its kind inside its gate.  hwsv moves a missile only on
 * a physics frame (sv_mintic 0.03 to sv_maxtic 0.1 s), so between two
 * messages it may have moved nothing or a whole tick: the gate runs from
 * MZ_HW_POOL_SLACK behind the last position to a tick past the prediction,
 * and allows MZ_HW_POOL_TURN of sideways drift per unit flown (gravity on
 * the blizzard ball, the tomed magic missile homing) plus the slack, which
 * also covers the wire's 2-unit grid.  An entry no track takes is a new
 * missile.  A track missing from an update, and not seen for
 * MZ_HW_POOL_LOST, is gone, and its slide with it: a new entry after that is
 * a new shot.  Only missing counts: a client frame that stalls past
 * MZ_HW_POOL_LOST (a screenshot, a map's first draw) sees no update in
 * between, and its missiles are still where they were headed.  Past
 * MZ_HW_POOL_STALE a track is gone however it went.  `now` is the time the
 * server sent the message, not when the client read it (MZ_HW_PoolClock):
 * a speed sampled on the client's clock is off by however much the
 * network bunched or delayed the messages.
 */
#define MZ_HW_POOL_TRACKS	64	/* both pools, 32 each (sv_ents.c MAX_MISSILES) */
#define MZ_HW_POOL_ENTRIES	64
#define MZ_HW_POOL_SLACK	16.0f
#define MZ_HW_POOL_TURN		0.25f
#define MZ_HW_POOL_MAXSPEED	1500.0f
#define MZ_HW_POOL_TIC		0.1
#define MZ_HW_POOL_LOST		0.1
#define MZ_HW_POOL_STALE	1.0
/* Two tracks whose entries, swapped, cost no more than this over the
 * matching taken could have been swapped: a missile of another shot
 * crossing ours.  Their slides drop (MZ_HW_PoolUpdate's ambiguous). */
#define MZ_HW_POOL_MARGIN	8.0f

typedef struct
{
	int	live;
	int	kind;		/* MZ_HW_PoolKind */
	int	id;		/* never reused while it lives: a slide holds it */
	int	group;		/* the caller's: the shot it slides with, 0 none */
	int	hasvel;
	int	isnew;		/* first seen in the last update */
	int	ambiguous;	/* the last update could have swapped it with another shot's */
	int	misses;		/* updates since it was last in one */
	float	org[3];
	float	prev[3];	/* org before the last update */
	float	vel[3];
	double	time;		/* last seen */
	double	movetime;	/* last seen somewhere new */
} mz_track_t;

/* What matching track t to an entry at e costs (the distance from where t
 * should be now), or -1 for an entry outside its gate. */
static inline float MZ_HW_TrackCost (const mz_track_t *t, const float e[3], double now)
{
	double	dtm = now - t->movetime;
	float	d[3], err[3], speed, along, side2;
	int	i;

	if (dtm < 0)
		dtm = 0;
	for (i = 0; i < 3; i++)
		d[i] = e[i] - t->org[i];
	if (!t->hasvel)
	{
		float	reach = MZ_HW_POOL_SLACK + MZ_HW_POOL_MAXSPEED * (float)(dtm + MZ_HW_POOL_TIC);
		float	dist2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];

		return dist2 > reach * reach ? -1.0f : (float)sqrt (dist2);
	}
	speed = (float)sqrt (t->vel[0] * t->vel[0] + t->vel[1] * t->vel[1] + t->vel[2] * t->vel[2]);
	if (speed <= 0)
		return -1.0f;
	along = (d[0] * t->vel[0] + d[1] * t->vel[1] + d[2] * t->vel[2]) / speed;
	side2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - along * along;
	/* as far ahead as a track with no speed reaches: a speed sampled
	 * across a late message is too low */
	if (along < -MZ_HW_POOL_SLACK ||
	    along > MZ_HW_POOL_MAXSPEED * (float)(dtm + MZ_HW_POOL_TIC) + MZ_HW_POOL_SLACK)
		return -1.0f;
	{
		float	side = MZ_HW_POOL_SLACK + MZ_HW_POOL_TURN * (along > 0 ? along : 0);

		if (side2 > side * side)
			return -1.0f;
	}
	for (i = 0; i < 3; i++)
		err[i] = d[i] - t->vel[i] * (float)dtm;
	return (float)sqrt (err[0] * err[0] + err[1] * err[1] + err[2] * err[2]);
}

/* Each entry's track: the cheapest track and entry pair first, then the
 * cheapest of the rest, each track and entry taken once, kinds never
 * mixed.  assign[i] is entry i's track, or -1 for none. */
static inline void MZ_HW_PoolMatch (const mz_track_t *tracks, int ntracks,
				    const float (*orgs)[3], const int *kinds, int count,
				    double now, int *assign)
{
	int	used[MZ_HW_POOL_TRACKS];
	int	i, k;

	for (i = 0; i < count; i++)
		assign[i] = -1;
	for (k = 0; k < ntracks && k < MZ_HW_POOL_TRACKS; k++)
		used[k] = !tracks[k].live;
	for (;;)
	{
		int	bi = -1, bk = -1;
		float	best = 0;

		for (k = 0; k < ntracks && k < MZ_HW_POOL_TRACKS; k++)
		{
			if (used[k])
				continue;
			for (i = 0; i < count; i++)
			{
				float	cost;

				if (assign[i] >= 0 || kinds[i] != tracks[k].kind)
					continue;
				cost = MZ_HW_TrackCost (&tracks[k], orgs[i], now);
				if (cost >= 0 && (bi < 0 || cost < best))
				{
					bi = i;
					bk = k;
					best = cost;
				}
			}
		}
		if (bi < 0)
			return;
		assign[bi] = bk;
		used[bk] = 1;
	}
}

/*
 * One pool update: tracks gone (MZ_HW_POOL_LOST) are retired, the rest
 * matched (MZ_HW_PoolMatch), a matched track moved on and its velocity
 * refreshed when it has moved, two matched tracks of different shots that
 * could have been swapped marked ambiguous, and each entry no track took
 * made a new track, if one is free.  assign[i] is entry i's track
 * afterwards, -1 for none.  *nextid numbers the new tracks.
 */
static inline void MZ_HW_PoolUpdate (mz_track_t *tracks, int ntracks, int *nextid,
				     const float (*orgs)[3], const int *kinds, int count,
				     double now, int *assign)
{
	int	i, j, k;

	if (ntracks > MZ_HW_POOL_TRACKS)
		ntracks = MZ_HW_POOL_TRACKS;
	for (k = 0; k < ntracks; k++)
	{
		tracks[k].isnew = 0;
		tracks[k].ambiguous = 0;
		if (tracks[k].live && ((tracks[k].misses && !(now - tracks[k].time <= MZ_HW_POOL_LOST)) ||
					!(now - tracks[k].time <= MZ_HW_POOL_STALE)))
			tracks[k].live = 0;
	}
	MZ_HW_PoolMatch (tracks, ntracks, orgs, kinds, count, now, assign);

	/* could two of them have been swapped? */
	for (i = 0; i < count; i++)
	for (j = i + 1; j < count; j++)
	{
		const mz_track_t	*a, *b;
		float			aa, bb, ab, ba;

		if (assign[i] < 0 || assign[j] < 0)
			continue;
		a = &tracks[assign[i]];
		b = &tracks[assign[j]];
		if (a->kind != b->kind || (a->group && a->group == b->group))
			continue;	/* one shot's missiles share one slide */
		ab = MZ_HW_TrackCost (a, orgs[j], now);
		ba = MZ_HW_TrackCost (b, orgs[i], now);
		if (ab < 0 || ba < 0)
			continue;
		aa = MZ_HW_TrackCost (a, orgs[i], now);
		bb = MZ_HW_TrackCost (b, orgs[j], now);
		if (ab + ba <= aa + bb + MZ_HW_POOL_MARGIN)
		{
			tracks[assign[i]].ambiguous = 1;
			tracks[assign[j]].ambiguous = 1;
		}
	}
	/* could an entry no track took have been this track's?  Not for a kind
	 * that splits: its new shots start on it and carry on its slide */
	for (i = 0; i < count; i++)
	for (j = 0; j < count; j++)
	{
		const mz_track_t	*a;
		float			aj;

		if (assign[i] < 0 || assign[j] >= 0)
			continue;
		a = &tracks[assign[i]];
		if (a->kind != kinds[j] || MZ_HW_PoolSplits (a->kind))
			continue;
		aj = MZ_HW_TrackCost (a, orgs[j], now);
		if (aj >= 0 && aj <= MZ_HW_TrackCost (a, orgs[i], now) + MZ_HW_POOL_MARGIN)
			tracks[assign[i]].ambiguous = 1;
	}

	for (k = 0; k < ntracks; k++)
		tracks[k].misses++;
	for (i = 0; i < count; i++)
	{
		mz_track_t	*t;
		float		d[3];
		double		dtm;

		if (assign[i] < 0)
			continue;
		t = &tracks[assign[i]];
		t->misses = 0;
		dtm = now - t->movetime;
		for (k = 0; k < 3; k++)
		{
			d[k] = orgs[i][k] - t->org[k];
			t->prev[k] = t->org[k];
			t->org[k] = orgs[i][k];
		}
		t->time = now;
		if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.25f && dtm > 0.005)
		{
			float	sample[3], len2, cap = MZ_HW_POOL_MAXSPEED * (float)dtm;

			/* no faster than the fastest flyer: two messages a tick apart
			 * on the server can still come in a few ms apart */
			len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
			for (k = 0; k < 3; k++)
				sample[k] = len2 > cap * cap ? d[k] * cap / (float)sqrt (len2) : d[k];
			for (k = 0; k < 3; k++)
			{
				sample[k] = (float)(sample[k] / dtm);
				t->vel[k] = t->hasvel ? t->vel[k] + 0.5f * (sample[k] - t->vel[k]) : sample[k];
			}
			t->hasvel = 1;
			t->movetime = now;
		}
	}

	for (i = 0; i < count; i++)
	{
		mz_track_t	*t;

		if (assign[i] >= 0)
			continue;
		for (k = 0; k < ntracks && tracks[k].live; k++)
			;
		if (k == ntracks)
			continue;	/* full: drawn as stock */
		t = &tracks[k];
		memset (t, 0, sizeof(*t));
		t->live = 1;
		t->isnew = 1;
		t->kind = kinds[i];
		t->id = ++*nextid;
		for (j = 0; j < 3; j++)
			t->org[j] = t->prev[j] = orgs[i][j];
		t->time = t->movetime = now;
		assign[i] = k;
	}
}

/* The clock a pool update is timed on: when the client sent the command
 * the message answers (sent, from the MZ_HW_RING entry for the message's
 * ack; < 0 when the ring has none), which hwsv answers at once, so two
 * messages' times are as far apart as the server sent them, whatever the
 * network did on the way back.  With no entry, the client's clock less the
 * offset last seen between the two (*offset, kept here), so the clock
 * never jumps. */
static inline double MZ_HW_PoolClock (double sent, double now, double *offset)
{
	if (sent >= 0)
	{
		*offset = now - sent;
		return sent;
	}
	return now - *offset;
}

/* How far off the view axis a pooled shot lies, eye_dist from the eye and
 * front along the view: the distance from the eye of the point it would
 * have left from, had it flown straight out along the view. */
static inline float MZ_HW_OffAxis (float eye_dist, float front)
{
	float	side2 = eye_dist * eye_dist - front * front;

	return side2 > 0 ? (float)sqrt (side2) : 0.0f;
}

/* A pooled shot's slide is mostly along the view: from the muzzle up to
 * MZ_HW_POOL_AHEAD back to where the server has flown it, which only makes
 * it leave the gun faster for cl_muzzle_time.  Only its sideways part, and
 * anything ahead of the shot, is held to MZ_MAX_OFFSET, after the camera's
 * move since it was fired (eyeshift). */
static inline int MZ_HW_PoolOffsetTooLong (const float offset[3], const float eyeshift[3],
					   const float fwd[3])
{
	float	rest[3], along, side2;
	int	i;

	for (i = 0; i < 3; i++)
		rest[i] = offset[i] - eyeshift[i];
	along = rest[0] * fwd[0] + rest[1] * fwd[1] + rest[2] * fwd[2];
	side2 = rest[0] * rest[0] + rest[1] * rest[1] + rest[2] * rest[2] - along * along;
	return side2 > MZ_MAX_OFFSET * MZ_MAX_OFFSET || along > MZ_MAX_OFFSET ||
	       along < -(MZ_HW_POOL_AHEAD + MZ_MAX_OFFSET);
}

/*
 * The packet entities: shots hwsv sends as ordinary entities, each with a
 * number of its own for its whole flight (sv_ents.c, SV_WritePacketEntities;
 * only ball.mdl, ravproj.mdl and vindsht1.mdl go to the pools).  A kind is
 * read off the model, which in the HexenWorld gamecode only these shots use
 * (gamecode/hc/hw: warhamer.hc ThrowHammer, assgren.hc ThrowMiniGrenade and
 * ThrowMultiGrenade, ravenstf.hc launch_superraven, setstaff.hc
 * TheOldBallAndChain).  The scarab's wings are an entity of their own on
 * the ball's movechain, a few units off it: they slide with the ball when
 * it slides (MZ_HW_EntAttaches) and never on their own.
 *
 * hwsv runs physics before it reads our command (sv_main.c, SV_Frame), so a
 * packet-entity shot is first seen where the gamecode spawned it, or up to
 * sv_maxtic of flight on when the message waited: the 1000 u/s cooked
 * grenade 100 units out.  It is judged off the view axis, as a pooled
 * flyer is (MZ_HW_OffAxis): each of these leaves along the view, but for
 * the grenade's 8 to the right and its 200 u/s up (20 more in 0.1 s), and
 * the scarab ball's veer.
 */
#define MZ_HW_ENT(k)		(768 + (k))
#define MZ_ENT_HAMMER		MZ_HW_ENT (1)
#define MZ_ENT_GRENADE		MZ_HW_ENT (2)
#define MZ_ENT_SUPERRAVEN	MZ_HW_ENT (3)
#define MZ_ENT_SCARAB		MZ_HW_ENT (4)
#define MZ_ENT_SCARABWINGS	MZ_HW_ENT (5)

/* The kind of packet entity drawn with this model, or 0 for none. */
static inline int MZ_HW_EntKind (const char *model)
{
	if (!model)
		return 0;
	if (!strcmp (model, "models/hamthrow.mdl"))
		return MZ_ENT_HAMMER;
	if (!strcmp (model, "models/assgren.mdl"))
		return MZ_ENT_GRENADE;
	if (!strcmp (model, "models/birdmsl2.mdl"))
		return MZ_ENT_SUPERRAVEN;
	if (!strcmp (model, "models/scrbpbdy.mdl"))
		return MZ_ENT_SCARAB;
	if (!strcmp (model, "models/scrbpwng.mdl"))
		return MZ_ENT_SCARABWINGS;
	return 0;
}

/* Longest round trip the attack window stretches for.  A ping above this is
 * a stall or a spike, and a shot that late reads as an echo, not our press. */
#define MZ_HW_MAX_RTT		0.5
/* Weight of a new round-trip sample in the running estimate. */
#define MZ_HW_RTT_GAIN		0.125

/* The view model that fires this effect, temp entity, pooled flyer or
 * packet entity, or NULL for one no gun fires (HexenWorld's gamecode:
 * hw/boner.hc, crossbow.hc, setstaff.hc; axe.hc, vorpal.hc and purifier.hc
 * tomed; icemace.hc, meteor.hc; bldrain.hc, acidorb.hc, lightwp.hc;
 * magicmis.hc, icemace.hc tomed (FireBlizzard), ravenstf.hc (launch_set);
 * warhamer.hc tomed (warhammer_throw), assgren.hc, ravenstf.hc and
 * setstaff.hc tomed.  The ravens, MZ_NAIL_RAVEN, leave from a missile half a
 * second out; the scarab's wings ride their ball). */
static inline const char *MZ_HW_EffectGun (int efftype)
{
	switch (efftype)
	{
	case MZ_CE_BONESHARD:
	case MZ_CE_HW_BONEBALL:
		return "models/spllbook.mdl";
	case MZ_CE_HW_XBOWSHOOT:
		return "models/crossbow.mdl";
	case MZ_CE_HW_DRILLA:
		return "models/scarabst.mdl";
	case MZ_TE_AXE:
		return "models/axe.mdl";
	case MZ_TE_SWORD_SHOT:
		return "models/vorpal.mdl";
	case MZ_TE_PURIFY2_MISSILE:
		return "models/purifier.mdl";
	case MZ_TE_ICESHOT:
		return "models/icestaff.mdl";
	case MZ_TE_METEOR:
	case MZ_TE_MEGAMETEOR:
		return "models/meteor.mdl";
	case MZ_TE_BLOODRAIN:
		return "models/sucwp1.mdl";
	case MZ_TE_ACID_BALL_FLY:
	case MZ_TE_ACID_BLOB_FLY:
		return "models/sucwp2.mdl";
	case MZ_TE_LIGHTNINGBALL:
		return "models/sucwp4.mdl";
	case MZ_PM_MAGICMISSILE:
		return "models/spllbook.mdl";
	case MZ_PM_BLIZZARD:
		return "models/icestaff.mdl";
	case MZ_NAIL_RAVENSHOT:
		return "models/ravenstf.mdl";
	case MZ_ENT_HAMMER:
		return "models/warhamer.mdl";
	case MZ_ENT_GRENADE:
		return "models/v_assgr.mdl";
	case MZ_ENT_SUPERRAVEN:
		return "models/ravenstf.mdl";
	case MZ_ENT_SCARAB:
		return "models/scarabst.mdl";
	}
	return 0;
}

/* Is a new temp-entity part, of type efftype, first at org and parsed at
 * time, part of the shot the last group started (type, time and origin
 * last*)?  Then it follows that shot's lead, as a crossbow bolt does: the
 * axe blade's tail, the ice shard's second model, the blood rain's side
 * drops, the tomed axe's second blade (axe.hc fires both in one frame).
 * Only a shot of the same type, parsed in the same frame and starting
 * beside the first, is one: another player stands at least a body away. */
static inline int MZ_HW_JoinsWithin (int efftype, double time, const float org[3],
				     int lasttype, double lasttime, const float lastorg[3],
				     float range)
{
	float	d[3];
	int	i;

	if (efftype != lasttype || time != lasttime)
		return 0;
	for (i = 0; i < 3; i++)
		d[i] = org[i] - lastorg[i];
	return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= range * range;
}

static inline int MZ_HW_TEntJoins (int efftype, double time, const float org[3],
				   int lasttype, double lasttime, const float lastorg[3])
{
	return MZ_HW_JoinsWithin (efftype, time, org, lasttype, lasttime, lastorg, MZ_HW_GROUP_RANGE);
}

/* The same for a new pooled entry, first seen in the update at time: the
 * tomed magic missile's volley (MZ_HW_POOL_GROUP). */
static inline int MZ_HW_PoolJoins (int efftype, double time, const float org[3],
				   int lasttype, double lasttime, const float lastorg[3])
{
	return MZ_HW_JoinsWithin (efftype, time, org, lasttype, lasttime, lastorg, MZ_HW_POOL_GROUP);
}

/* Does a new packet entity of kind `kind`, first seen at org in the message
 * of time `time`, ride the slide of a shot of kind parentkind first seen at
 * parentorg in the message of parenttime?  The scarab's wings do, on their
 * ball, set 5 above it and 3 back (setstaff.hc, TheOldBallAndChain); another
 * player's ball stands at least a body away. */
static inline int MZ_HW_EntAttaches (int kind, double time, const float org[3],
				     int parentkind, double parenttime, const float parentorg[3])
{
	return kind == MZ_ENT_SCARABWINGS && parentkind == MZ_ENT_SCARAB &&
	       MZ_HW_JoinsWithin (parentkind, time, org, parentkind, parenttime, parentorg,
				  MZ_HW_GROUP_RANGE);
}

/* The gun in view fires this effect. */
static inline int MZ_HW_GunMatches (int efftype, const char *viewmodel)
{
	const char	*a = MZ_HW_EffectGun (efftype), *b = viewmodel;

	if (!a || !b)
		return 0;
	while (*a && *a == *b)
		a++, b++;
	return !*a && !*b;
}

/* Which of an effect's missiles slide, one bit each.  A single-missile
 * effect is bit 0.  The crossbow sends its 3 bolts, or 5 tomed, in one
 * effect (crossbow.hc, crossbow_fire); a bolt the effect already turned or
 * stopped is not leaving the gun.  Any other bolt count is not a retail
 * volley, and none of it slides. */
static inline int MZ_HW_VolleyMask (int efftype, int bolts, int turnedbolts, int activebolts)
{
	if (efftype == MZ_CE_HW_XBOWSHOOT)
	{
		if (bolts != 3 && bolts != 5)
			return 0;
		return ((1 << bolts) - 1) & ~turnedbolts & activebolts;
	}
	return MZ_HW_EffectGun (efftype) ? 1 : 0;
}

/* The round trip as far as the attack window goes: unknown is none, and a
 * spike is clamped. */
static inline double MZ_HW_Rtt (double rtt)
{
	if (!(rtt > 0))
		return 0;
	return rtt > MZ_HW_MAX_RTT ? MZ_HW_MAX_RTT : rtt;
}

/* How long after the attack bit last went out a shot may still be ours:
 * the fire animation's delay, as anywhere, plus the round trip, since the
 * shot comes back from the server. */
static inline double MZ_HW_Window (double rtt)
{
	return MZ_ATTACK_WINDOW + MZ_HW_Rtt (rtt);
}

/* The running round-trip estimate after one more sample; srtt < 0 is none
 * yet.  A negative sample (a clock step) is ignored. */
static inline double MZ_HW_RttSample (double srtt, double sample)
{
	if (sample < 0)
		return srtt;
	if (srtt < 0)
		return sample;
	return srtt + MZ_HW_RTT_GAIN * (sample - srtt);
}

/* Does this effect fire once per attack, so that a second one off the same
 * attack is not ours?  The crossbow's volley, the scarab staff's drill (on
 * the release) and the tomed bone ball do.  The bone shards spell does not:
 * each frame of its fire animation sends a shard half the time
 * (hw/boner.hc, boneshard_fire), so one tap sprays several, and two can
 * come in one packet.  Every temp-entity flyer fires once per attack (the
 * tomed axe's second blade follows its first), and the latch matters more
 * there: the server sends the same flyer again as a new temp entity every
 * 0.2 or 0.3 s of its flight (axe.hc axeblade_think, lightwp.hc
 * lightningHomeThink, ...), and only the first is leaving the gun. */
static inline int MZ_HW_OncePerAttack (int efftype)
{
	return efftype == MZ_CE_HW_XBOWSHOOT || efftype == MZ_CE_HW_DRILLA ||
	       efftype == MZ_CE_HW_BONEBALL ||
	       (efftype > MZ_HW_TENT (0) && MZ_HW_EffectGun (efftype));
}

/* Has the attack bit gone out since the last shot we slid took it?  A held
 * button keeps sending it, so each shot of a held stream finds a newer one,
 * but a tap is spent by its first shot.  A consumed time ahead of now is
 * from before cl.time restarted, and spent nothing. */
static inline int MZ_HW_AttackFresh (double attacktime, double consumed, double now)
{
	if (attacktime < 0)
		return 0;
	if (consumed > now)
		consumed = -1;
	return attacktime > consumed;
}

/*
 * The eye a HexenWorld shot left from.  The server fires from where it has
 * us after running our command, which prediction drew a round trip ago, not
 * from the camera now: moving at 300 u/s on a 100 ms trip, that is 60 units
 * back.  So each packet's sequence is recorded with the camera as it went
 * out, and a shot is judged from the eye of the newest command the server
 * had acknowledged when it sent the shot (the packet's ack, read just before
 * the shot is judged).  The round trip is measured off the same ring.
 */
#define MZ_HW_RING		64

typedef struct
{
	int	seq;		/* netchan outgoing sequence; < 0 empty */
	double	time;		/* realtime it went out */
	float	eye[3];		/* the camera then */
	float	angles[3];
} mz_hwsent_t;

static inline void MZ_HW_RingClear (mz_hwsent_t *ring)
{
	int	i;

	for (i = 0; i < MZ_HW_RING; i++)
		ring[i].seq = -1;
}

/* A choked tick stamps its sequence again when the packet really goes out,
 * and the later stamp stands. */
static inline void MZ_HW_Record (mz_hwsent_t *ring, int seq, double time,
				 const float eye[3], const float angles[3])
{
	mz_hwsent_t	*s = &ring[seq & (MZ_HW_RING - 1)];
	int		i;

	s->seq = seq;
	s->time = time;
	for (i = 0; i < 3; i++)
	{
		s->eye[i] = eye[i];
		s->angles[i] = angles[i];
	}
}

/* The entry for exactly this sequence, or NULL. */
static inline const mz_hwsent_t *MZ_HW_Sent (const mz_hwsent_t *ring, int seq)
{
	const mz_hwsent_t	*s = &ring[seq & (MZ_HW_RING - 1)];

	return (seq >= 0 && s->seq == seq) ? s : 0;
}

/* The camera of the newest recorded packet the server had acknowledged
 * (sequence <= ack), or NULL for none: then the caller has only the camera
 * now. */
static inline const mz_hwsent_t *MZ_HW_FiringEye (const mz_hwsent_t *ring, int ack)
{
	const mz_hwsent_t	*best = 0;
	int			i;

	for (i = 0; i < MZ_HW_RING; i++)
	{
		const mz_hwsent_t	*s = &ring[i];

		if (s->seq < 0 || s->seq > ack || ack - s->seq >= MZ_HW_RING)
			continue;
		if (!best || s->seq > best->seq)
			best = s;
	}
	return best;
}

/* A sliding effect's trail or particles, drawn this frame from `from` to `to`
 * (its real origins), moved onto the path it is drawn on: from last frame's
 * drawn origin, when there is one, to where this frame draws it, the real
 * origin plus weight * offset. */
static inline void MZ_TrailOnSlide (int drawn_valid, const float drawn[3],
				    const float offset[3], float weight,
				    float from[3], float to[3])
{
	int	i;

	for (i = 0; i < 3; i++)
	{
		if (drawn_valid)
			from[i] = drawn[i];
		to[i] += weight * offset[i];
	}
}

/* Where a shot first seen at org lies from an eye looking along angles:
 * distance, depth along the view, and the view's forward. */
static inline void MZ_ShotFromEye (const float org[3], const float eye[3],
				   const float angles[3], float *eye_dist,
				   float *front, float fwd[3])
{
	float	right[3], up[3], d[3];
	int	i;

	MZ_AngleVectors (angles, fwd, right, up);
	for (i = 0; i < 3; i++)
		d[i] = org[i] - eye[i];
	*eye_dist = (float)sqrt (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	*front = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
}

/* What cl_muzzle.c knows about a new entity when it decides whether it is the
 * shot the gun in view just fired. */
typedef struct
{
	int	enabled;	/* cl_muzzle */
	int	duration_ok;	/* cl_muzzle_time > 0 */
	int	entnum;		/* cl_entities slot; 0 for a client-side effect */
	int	viewentity;
	int	maxclients;
	int	chase;		/* chase_active */
	int	intermission;
	int	dead;		/* the view entity's health <= 0 */
	int	gun_hidden;	/* no view model, r_drawviewmodel 0, ... */
	int	has_point;	/* the view model has a muzzle entry */
	int	foreign_mesh;	/* ... under a retail name, but not the retail mesh */
	int	local;		/* sv.active and an entity: the owner can be read */
	int	gone;		/* local: the server has already freed the edict */
	int	owned;		/* local: the server edict's owner is the player */
	int	moving;		/* local: the edict has a velocity; else MZ_FliesOut */
	int	motion_known;	/* off a local server: a velocity came with it (an effect) */
	int	demo;		/* demo playback: there is no input to read */
	float	eye_dist;	/* first-seen origin to the camera */
	float	other_dist;	/* to the nearest other entity's centre; < 0 none */
	float	front;		/* (origin - camera) . view forward */
	double	attack_age;	/* since the attack bit last went out; < 0 never */
	/* HexenWorld only; all 0 elsewhere, where none of them is read */
	int	hexenworld;	/* a HexenWorld session */
	int	hw_enabled;	/* cl_muzzle_hw */
	int	efftype;	/* the effect's CE_ type */
	int	gun_matches;	/* MZ_HW_GunMatches */
	int	attack_fresh;	/* MZ_HW_AttackFresh */
	int	follower;	/* a volley's later bolt */
	int	lead_accepted;	/* ... whose first bolt was taken */
	double	rtt;		/* the round trip; <= 0 unknown */
	int	pooled;		/* a pooled flyer or a packet entity: eye_dist is
				 * MZ_HW_OffAxis, and other_dist to its path from
				 * beside the eye */
} mz_candidate_t;

typedef enum
{
	MZ_ACCEPT,
	MZ_R_OFF,
	MZ_R_NOTIME,
	MZ_R_PLAYER,
	MZ_R_CHASE,
	MZ_R_INTERMISSION,
	MZ_R_DEAD,
	MZ_R_NOGUN,
	MZ_R_NOPOINT,
	MZ_R_FOREIGN,
	MZ_R_GONE,
	MZ_R_NOTMINE,
	MZ_R_STILL,
	MZ_R_NOATTACK,
	MZ_R_FAR,
	MZ_R_BEHIND,
	MZ_R_THEIRS,
	MZ_R_NOTOUT,
	MZ_R_OFFSET,
	MZ_R_WALL,
	MZ_R_FULL,
	MZ_R_HWOFF,
	MZ_R_WRONGGUN,
	MZ_R_LATCHED,
	MZ_R_NOLEAD,
	MZ_NUM_VERDICTS
} mz_verdict_t;

static const char *const mz_verdict_names[MZ_NUM_VERDICTS] =
{
	"accept",
	"cl_muzzle is 0",
	"cl_muzzle_time is 0",
	"player or view entity",
	"chase view",
	"intermission",
	"view entity is dead",
	"view model not drawn",
	"view model has no muzzle entry",
	"view model is not the retail mesh",
	"already freed on the server",
	"server owner is not the player",
	"not moving: a flash, not a shot",
	"no attack in the last 0.5s",
	"too far from the eye",
	"behind the eye",
	"nearer another entity than the eye",
	"not flying out along the view",
	"slide longer than 40 units",
	"wall between muzzle and shot",
	"slide pool full",
	"cl_muzzle_hw is 0",
	"view model does not fire this effect",
	"this attack already slid a shot",
	"its volley's first bolt was not taken"
};

/*
 * Is this new entity the shot the gun in view just fired?  The view checks
 * come first: with no gun on screen there is nothing to start a shot from.
 *
 * Every shot is first seen near the eye and in front of it.  On a local
 * server (single player, listen host) the server edict then says who owns it,
 * exactly.  Ownership alone would also take anything else the player
 * spawns: the spellbook's hand flash (handfx.mdl), parked where the gamecode
 * put it, has no velocity; a thrown inventory item has no attack behind it.
 *
 * A remote server sends no owner, so geometry stands in for it: near the eye,
 * in front of it, nearer the eye than any other entity (a monster's shot
 * leaves the monster), and just after an attack.  A demo carries no input, so
 * it is geometry alone.  Whether it moves is known only for an effect, which
 * brings its velocity; an entity is kept undrawn until the next update shows
 * it flying out (MZ_FliesOut), and drawn untouched if it does not.
 *
 * HexenWorld is a remote server with more to check: the attack window
 * stretches by the round trip, the gun in view must be the one that fires
 * this effect, a demo is not let off the attack, and an attack slides one
 * shot, or one volley, of a weapon that fires once per attack
 * (MZ_HW_OncePerAttack).
 */
static inline mz_verdict_t MZ_Judge (const mz_candidate_t *c)
{
	double	window = c->hexenworld ? MZ_HW_Window (c->rtt) : MZ_ATTACK_WINDOW;
	int	attacked = c->attack_age >= 0 && c->attack_age <= window;

	if (!c->enabled)
		return MZ_R_OFF;
	if (c->hexenworld && !c->hw_enabled)
		return MZ_R_HWOFF;
	if (!c->duration_ok)
		return MZ_R_NOTIME;
	if (c->entnum == c->viewentity ||
	    (c->entnum >= 1 && c->entnum <= c->maxclients))
		return MZ_R_PLAYER;
	if (c->chase)
		return MZ_R_CHASE;
	if (c->intermission)
		return MZ_R_INTERMISSION;
	if (c->dead)
		return MZ_R_DEAD;
	if (c->gun_hidden)
		return MZ_R_NOGUN;
	if (c->foreign_mesh)
		return MZ_R_FOREIGN;
	if (!c->has_point)
		return MZ_R_NOPOINT;
	if (c->hexenworld && !c->gun_matches)
		return MZ_R_WRONGGUN;

	/* where a shot leaves the gun, a tick or so of flight on; a pooled one
	 * off the view axis, and up to two ticks out */
	if (c->hexenworld && c->pooled &&
	    (c->eye_dist > MZ_HW_POOL_LATERAL || c->front > MZ_HW_POOL_AHEAD))
		return MZ_R_FAR;
	if (c->eye_dist > MZ_EYE_RANGE)
		return MZ_R_FAR;
	if (c->front <= 0)
		return MZ_R_BEHIND;

	if (c->local && !c->hexenworld)
	{
		if (c->gone)
			return MZ_R_GONE;	/* it hit something at once */
		if (!c->owned)
			return MZ_R_NOTMINE;
		if (!c->moving)
			return MZ_R_STILL;
		if (!attacked)
			return MZ_R_NOATTACK;
		return MZ_ACCEPT;
	}

	if (c->hexenworld && c->pooled && c->other_dist >= 0 && c->other_dist < MZ_HW_POOL_BODY)
		return MZ_R_THEIRS;
	if (c->other_dist >= 0 && c->other_dist < c->eye_dist)
		return MZ_R_THEIRS;
	if (c->motion_known && !c->moving)
		return MZ_R_NOTOUT;
	if ((!c->demo || c->hexenworld) && !attacked)
		return MZ_R_NOATTACK;
	if (c->hexenworld)
	{
		if (c->follower)
		{
			if (!c->lead_accepted)
				return MZ_R_NOLEAD;
		}
		else if (!c->attack_fresh && MZ_HW_OncePerAttack (c->efftype))
			return MZ_R_LATCHED;
	}
	return MZ_ACCEPT;
}

#endif	/* H2_CL_MUZZLE_MATH_H */

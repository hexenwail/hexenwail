#!/usr/bin/env python3
"""cl_muzzle in HexenWorld, under cl_muzzle_hw (GitHub #574, slices 1 to 4).

cl_muzzle draws your own new shot leaving the view model's muzzle and slides
it onto the real path; the server missile stays vanilla.  In single player
the server edict says whose a shot is.  A HexenWorld server is always
remote and sends no owner, so cl_muzzle_hw decides from what the client
has, all of it in cl_muzzle_math.h's MZ_Judge:

  * the cvar (default 0, and 0 judges nothing: MZ_R_HWOFF);
  * an attack of ours that went out within MZ_ATTACK_WINDOW plus the
    measured round trip, the trip clamped to MZ_HW_MAX_RTT;
  * the view model in hand is the one that fires this effect
    (MZ_HW_EffectGun), and the retail mesh (mz_meshes);
  * a first position within MZ_EYE_RANGE of our eye and in front of it,
    and nearer our eye than any other entity;
  * one shot per attack for the weapons that fire once per attack (the
    crossbow, the scarab drill, the bone ball): the first slid shot takes
    the attack time, and a later shot needs a newer one (a held button
    sends one every frame); a crossbow volley's later bolts follow its
    first.  The bone shards spell sprays several shards per attack, and
    each slides.

This compiles cl_muzzle_math.h against fixtures that model a session (a
press, a round trip, the shot coming back) and checks:

  * cl_muzzle_hw 0 rejects every shot the other fixtures accept;
  * our own shot, for each of the four client-effect flyers (bone shard,
    bone ball, crossbow, scarab drill), at 0, 50, 150 and 300 ms round
    trip, both at a quick fire frame and at the slowest the window allows;
  * another player's identical shot is rejected by distance (no entity
    nearer it) or by the nearer entity;
  * no press, a press too long ago, a spike past the clamp: rejected;
  * a second shot off one tap of the crossbow, drill or bone ball is
    rejected, in a later packet or the same one, and a held button's next
    shot is taken; every shard of a bone shard spray is taken;
  * the crossbow slides 3 bolts, or 5 tomed, less any already turned or
    stopped, and no other count; a bolt whose volley lead was not taken is
    rejected;
  * a weapon and effect that do not pair, and the scarab chain (no gun
    fires it), are rejected;
  * a non-retail mesh under a retail name is rejected;
  * a HexenWorld demo is not let off the attack, a stale sv.active does not
    switch on the single-player owner rules, and a consumed attack time
    from before a clock restart does not block;
  * the round-trip estimate converges and ignores negative samples;
  * a moving player (0, 150, 320 u/s, forward and strafing) at every round
    trip: our shot is judged from the eye the server fired from (the
    camera recorded with the packet it had acknowledged, MZ_HW_FiringEye)
    and taken, its slide length allowing for the camera's move since;
    another player's shot standing ahead by our move plus a body width is
    not; judged from the camera now, a running shot would be lost;
  * a drill or bone ball trail follows the drawn missile while it slides;
  * with hexenworld 0, MZ_Judge gives exactly what it gives with the
    HexenWorld fields zeroed (single player is untouched);
  * slice 2, the temp-entity flyers (axe blade, vorpal shot, purifier
    fireball, ice shard, meteor, mega meteor, blood rain, acid orb and
    blob, lightning ball): each pairs with its own gun and no other (TE 71
    and 73 are not CE 71 and 73), is taken standing and moving at every
    round trip, rejected as another player's, latched once per press (the
    server resends every flyer as a new temp entity), and its parts (the
    axe tail, the ice shard's glow, the blood rain's side drops, the tomed
    axe's second blade) follow the first part (MZ_HW_TEntJoins);
  * slice 3, the pooled flyers (the magic missile and its tomed volley,
    the tomed ice staff's blizzard ball, the raven staff's shot): the
    packed type and the nails group give the kind (type 1 the blizzard
    ball, 2 the magic missile; group 1 the raven shot, group 0's ravens
    never), each pairs with its own gun only; first seen up to two server
    ticks out, a shot is judged off the firing eye's view axis
    (MZ_HW_OffAxis, MZ_HW_POOL_LATERAL, MZ_HW_POOL_AHEAD), taken standing
    and moving at every round trip, rejected as another player's (off the
    axis, past the reach, or first seen past another entity), latched
    once per press, a volley following its first, its slide held across
    the view only (MZ_HW_PoolOffsetTooLong); the tracker
    (MZ_HW_PoolUpdate) keeps a missile's track across updates and ticks,
    turns down an entry outside its gate, never swaps two crossing
    missiles, marks two shots that could have swapped, retires a missing
    track after MZ_HW_POOL_LOST, and makes a fresh missile after the gap a
    new one;
  * slice 4, the packet entities (the tomed warhammer throw, the grenade
    and the cooked one, the tomed raven staff's birdmsl2, the tomed scarab
    ball): the model gives the kind (MZ_HW_EntKind), each pairs with its
    own gun only, the scarab's wings with none; first seen at the spawn
    the gamecode gives it or up to 0.1 s flown, a shot is judged off the
    view axis like a pooled one, taken standing and moving at every round
    trip, rejected when another player a body ahead or aside, or ahead by
    our move, fired it, latched once per press; the wings ride their own
    ball's slide only (MZ_HW_EntAttaches);

It also compiles cl_muzzle.c's own slot code (MZ_Alloc, the volley lead,
CL_Muzzle_NewHWEffect, CL_Muzzle_HWEffectMoved, MZ_PutBackEffects,
CL_Muzzle_EffectTrail) against stubs and a fake effect table, and checks
the gate, one slide per bolt with bolt 0 leading, a restarted effect
replacing its slides, a follower never taking another volley's lead, a
moved bolt put back and dropped, the cvar-off put-back, and the trail.
For the temp entities it compiles, with them, MZ_Slide, the temp-entity
slot code (CL_Muzzle_NewHWTEnt, CL_Muzzle_HWTEntSlide, MZ_Stale) and
cl_hw_tent_fx.inc's own pool and HWCL_UpdateTempEntities, and checks the
whole lifecycle: the gate, one slide per part on its slot and allocation,
judged where the server put it, drawn from the gun while its think trails
there and the flyer itself keeps its real path, done onto the real path,
cvar off mid-slide, a flyer ending mid-slide (the temp entities' update
drop: the server never moves one, it sends the next stretch as a new temp
entity), a freed slot reused, a slot taken by another explosion or by the
flyer's own think.  The real MZ_Judge_Shot and MZ_EffectVelocity are
compiled too (only the engine-bound callees stubbed): a temp entity judged
for real is never provisional and is drawn at the gun on its first frame,
and an unproven slide is reported not slid.
scripts/hw_tent_test.c checks the parser hands every
part over and nothing else.

For the pooled flyers it compiles cl_hw_projectiles.inc's decoder,
cl_hw.c's HWCL_LinkPackedProjectiles and
cl_muzzle.c's tracker and pooled slide code, feeds them svc_packmissile and
svc_nails bytes as hwsv writes them, and checks with the real judge: the
gate (nothing tracked or slid with the cvar 0), our magic missile drawn at
the gun, half way, followed into the next message and onto its real path,
its particles where it is drawn; one pool tracked once however many frames
draw it; a missing missile's slide freed; one not flying out dropped;
another player's off the axis, too far, or past someone not slid; the type
and the gun agreeing; the latch, and a new press; the tomed volley's
three, and another volley's follower not riding our lead; the raven
shot's split shots carrying on its slide, a magic missile in the same
message untouched; the ravens never slid; the cvar off mid-slide; two
shots' missiles that could have swapped both dropped.

For packet activation and retirement it compiles cl_hw.c's HWCL_CopyEntity
with HWCL_TryProjectPacket and cl_muzzle.c's CL_Muzzle_NewHWEntity,
CL_Muzzle_HWEntities, CL_Muzzle_BeginFrame, CL_Muzzle_Apply and
CL_Muzzle_Clear, drives them as HWCL_ApplyState and the relink do, and
checks with the real judge: the gate; our grenade drawn at the gun, half
way, seen flying out, done on its real path, the real origin back before
every lerp and the updates never written; a cooked grenade a tick out
taken; one not flying out dropped; another player's off the axis, too far
or past someone, the wrong weapon, the latch and a new press; the number
reused for another model (the slide goes, the new one judged as itself),
removed, the cvar off mid-slide; the warhammer and the raven shot; the
scarab ball with its wings riding its slide, numbered first, dropped
together, wings alone or another ball's never; a model no gun fires and a
player's slot never.

It pins the wiring in cl_muzzle.c, cl_effect.rs, cl_receive.rs and cl_hw.c:
the cvar's default and registration, every HexenWorld entry point returning
at once with the cvar 0, the HexenWorld clear in CL_Muzzle_BeginFrame, the
latch being taken, the hooks at the four effect paths and the round trip;
and for the temp entities, their numbers against cl_hw_tent.inc's and the
absence of hand-overs in streams or bursts; for the
pooled flyers, a new pool serial per server message, the pool handed over
before any of it is drawn, the tracks cleared with the rest; for the
packet entities, the hand-over at the end of HWCL_CopyEntity and the judge
at the end of HWCL_ApplyState.

Every run also applies a list of mutations in memory and requires each to
be caught (a mutant that no longer compiles counts as missed), plus a
control that must still pass, so a check that has gone blind fails here.

Stock python3 and a C compiler; extended.yml.

  python3 tools/test_hw_muzzle.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "math": "engine/hexen2/cl_muzzle_math.h",
    "muzzle": "engine/hexen2/cl_muzzle.c",
    "ring": "engine/rust/src/cl_muzzle.rs",
    "init": "engine/rust/src/cl_init.rs",
    "effect": "engine/rust/src/cl_effect.rs",
    "clmain": "engine/rust/src/cl_receive.rs",
    "hostvm": "engine/hexen2/host_vm.inc",
    "clhw": "engine/hexen2/cl_hw.c",
    "parse": "engine/rust/src/cl_parse_h2.rs",
    "tentfx": "engine/hexen2/cl_hw_tent_fx.inc",
    "tent": "engine/hexen2/cl_hw_tent.inc",
    "muzzleh": "engine/hexen2/cl_muzzle.h",
    "proj": "engine/hexen2/cl_hw_projectiles.inc",
}

HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include "cl_muzzle_math.h"

static int failures;

static void Expect (mz_verdict_t got, mz_verdict_t want, const char *what)
{
	if (got != want)
	{
		printf ("FAIL %s: got \"%s\", expected \"%s\"\n", what,
			mz_verdict_names[got], mz_verdict_names[want]);
		failures++;
	}
}

static void Check (int ok, const char *what)
{
	if (!ok)
	{
		printf ("FAIL %s\n", what);
		failures++;
	}
}

static const int types[4] = {MZ_CE_BONESHARD, MZ_CE_HW_BONEBALL,
			     MZ_CE_HW_XBOWSHOOT, MZ_CE_HW_DRILLA};
static const char *const guns[4] = {"models/spllbook.mdl", "models/spllbook.mdl",
				     "models/crossbow.mdl", "models/scarabst.mdl"};

/* The temp-entity flyers (slice 2) and the gun each comes from, read off
 * gamecode/hc/hw (axe.hc, vorpal.hc, purifier.hc, icemace.hc, meteor.hc,
 * bldrain.hc, acidorb.hc, lightwp.hc), and for each a gun that does not
 * fire it: for TE 71 and 73 the gun of CE 71 and 73, whose numbers they
 * share. */
#define NTE	10
static const int tetypes[NTE] = {MZ_TE_AXE, MZ_TE_SWORD_SHOT, MZ_TE_PURIFY2_MISSILE,
				 MZ_TE_ICESHOT, MZ_TE_METEOR, MZ_TE_MEGAMETEOR,
				 MZ_TE_BLOODRAIN, MZ_TE_ACID_BALL_FLY, MZ_TE_ACID_BLOB_FLY,
				 MZ_TE_LIGHTNINGBALL};
static const char *const teguns[NTE] = {"models/axe.mdl", "models/vorpal.mdl", "models/purifier.mdl",
					"models/icestaff.mdl", "models/meteor.mdl", "models/meteor.mdl",
					"models/sucwp1.mdl", "models/sucwp2.mdl", "models/sucwp2.mdl",
					"models/sucwp4.mdl"};
static const char *const tewrong[NTE] = {"models/vorpal.mdl", "models/axe.mdl", "models/crossbow.mdl",
					 "models/scarabst.mdl", "models/icestaff.mdl", "models/purifier.mdl",
					 "models/sucwp2.mdl", "models/sucwp1.mdl", "models/sucwp4.mdl",
					 "models/sucwp3.mdl"};

static const char *GunOf (int type)
{
	int	i;

	for (i = 0; i < 4; i++)
		if (types[i] == type)
			return guns[i];
	for (i = 0; i < NTE; i++)
		if (tetypes[i] == type)
			return teguns[i];
	if (type == MZ_PM_MAGICMISSILE)
		return "models/spllbook.mdl";
	if (type == MZ_PM_BLIZZARD)
		return "models/icestaff.mdl";
	if (type == MZ_NAIL_RAVENSHOT || type == MZ_ENT_SUPERRAVEN)
		return "models/ravenstf.mdl";
	if (type == MZ_ENT_HAMMER)
		return "models/warhamer.mdl";
	if (type == MZ_ENT_GRENADE)
		return "models/v_assgr.mdl";
	if (type == MZ_ENT_SCARAB)
		return "models/scarabst.mdl";
	return "models/none.mdl";
}

/* Our own shot, the gun in hand, judged now: first seen 20 units out, a
 * little below and beside the eye, flying out, nothing else near it. */
static mz_candidate_t Shot (int type, const char *gun, double attack_age,
			    double consumed_age, double rtt)
{
	mz_candidate_t	c;
	double		now = 100.0;

	memset (&c, 0, sizeof(c));
	c.enabled = 1;
	c.duration_ok = 1;
	c.entnum = 0;
	c.viewentity = 1;
	c.maxclients = 32;
	c.has_point = 1;
	c.motion_known = 1;
	c.moving = 1;
	c.eye_dist = 20.0f;
	c.front = 18.0f;
	c.other_dist = -1;
	c.attack_age = attack_age;
	c.hexenworld = 1;
	c.hw_enabled = 1;
	c.efftype = type;
	c.gun_matches = MZ_HW_GunMatches (type, gun);
	c.attack_fresh = MZ_HW_AttackFresh (attack_age < 0 ? -1 : now - attack_age,
					    consumed_age < 0 ? -1 : now - consumed_age, now);
	c.rtt = rtt;
	return c;
}

/* A session: the attack bit goes out at the press, held for `held`
 * seconds (one sample a frame), the server fires `delay` after the press
 * and the shot comes back a round trip later.  Each shot in `shots`
 * (fire times after the press) is judged in order, as cl_muzzle.c does,
 * the first accepted taking the attack time.  Returns the number taken. */
static int Session (int type, double rtt, double delay, double held,
		    const double *shots, int nshots, mz_verdict_t *verdicts)
{
	double	press = 10.0, frame = 1.0 / 72.0, consumed = -1;
	int	i, taken = 0;

	for (i = 0; i < nshots; i++)
	{
		double		now = press + delay + shots[i] + rtt;
		double		last = press;	/* the last attack sample by now */
		double		t;
		mz_candidate_t	c;

		for (t = press; t <= press + held && t <= now; t += frame)
			last = t;
		c = Shot (type, GunOf (type), now - last, -1, rtt);
		c.attack_fresh = MZ_HW_AttackFresh (last, consumed, now);
		verdicts[i] = MZ_Judge (&c);
		if (verdicts[i] == MZ_ACCEPT)
		{
			consumed = last;
			taken++;
		}
	}
	return taken;
}

/* One crossbow effect: the lead bolt judged, then each other bolt in the
 * mask as a follower.  Returns the bolts that slide. */
static int Volley (int bolts, int turned, int active, int lead_ok)
{
	int		mask = MZ_HW_VolleyMask (MZ_CE_HW_XBOWSHOOT, bolts, turned, active);
	int		i, first = 1, lead_taken = 0, slid = 0;

	for (i = 0; i < 5; i++)
	{
		mz_candidate_t	c;
		mz_verdict_t	v;

		if (!(mask & (1 << i)))
			continue;
		c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", 0.15, -1, 0.05);
		if (!lead_ok && first)
			c.eye_dist = 200.0f;	/* the lead is not ours */
		c.follower = !first;
		c.lead_accepted = !first && lead_taken;
		if (!first && lead_taken)
			c.attack_fresh = 0;	/* the lead took the attack time */
		v = MZ_Judge (&c);
		if (first)
			lead_taken = v == MZ_ACCEPT;
		else if (!lead_taken)
			Expect (v, MZ_R_NOLEAD, "a bolt whose lead was not taken");
		if (v == MZ_ACCEPT)
			slid++;
		first = 0;
	}
	return slid;
}

/* One temp-entity shot of `parts` parts (the axe blade and tail, the blood
 * rain's three drops): the first part judged, the rest following it, as
 * cl_muzzle.c judges a group MZ_HW_TEntJoins made.  Returns the parts that
 * slide. */
static int TEGroup (int type, int parts, int lead_ok)
{
	int	i, lead_taken = 0, slid = 0;

	for (i = 0; i < parts; i++)
	{
		mz_candidate_t	c = Shot (type, GunOf (type), 0.15, -1, 0.05);
		mz_verdict_t	v;

		if (!lead_ok && !i)
			c.eye_dist = 200.0f;	/* the lead is not ours */
		c.follower = i > 0;
		c.lead_accepted = i > 0 && lead_taken;
		if (i)
			c.attack_fresh = 0;	/* the lead took the attack time */
		v = MZ_Judge (&c);
		if (!i)
			lead_taken = v == MZ_ACCEPT;
		else if (!lead_taken)
			Expect (v, MZ_R_NOLEAD, "a temp-entity part whose lead was not taken");
		if (v == MZ_ACCEPT)
			slid++;
	}
	return slid;
}

/* A moving player.  The client sends a packet every 1/72 s, recording the
 * camera with it; eye(t) = vel * t, looking along +x.  The tap goes out at
 * `press`; the server fires `delay` later from where it has us then, which
 * is eye(fire) (prediction put the camera there when that command left), a
 * shot 8 forward and 2 down, one frame of flight (14) on when first drawn.
 * It reaches us a round trip later, in a packet acknowledging the command
 * sent at the fire.  own 0: another player, standing as far ahead of our
 * camera as our camera moved since the press (plus a player's width), fires
 * the same shot at the same time.  Returns the verdict, MZ_R_OFFSET if the slide would be too
 * long. */
static mz_verdict_t Moving (int type, const char *gun, const float vel[3],
			    double rtt, int own, int naive)
{
	static mz_hwsent_t	ring[MZ_HW_RING];
	const float		zero[3] = {0, 0, 0};
	const double		frame = 1.0 / 72.0, press = 2.0, delay = 0.1;
	double			fire = press + delay, now = fire + rtt;
	float			eye_fire[3], eye_now[3], shooter[3], org[3], muzzle[3];
	float			offset[3], shift[3], fwd[3];
	const mz_hwsent_t	*s;
	mz_candidate_t		c;
	mz_verdict_t		v;
	int			seq, ack = -1, k;

	MZ_HW_RingClear (ring);
	for (seq = 0; seq * frame <= now + 1e-9; seq++)
	{
		float	e[3];

		for (k = 0; k < 3; k++)
			e[k] = (float)(vel[k] * seq * frame);
		MZ_HW_Record (ring, seq, seq * frame, e, zero);
		if (seq * frame <= fire + 1e-9)
			ack = seq;
	}
	for (k = 0; k < 3; k++)
	{
		eye_fire[k] = (float)(vel[k] * ack * frame);
		eye_now[k] = (float)(vel[k] * now);
	}
	/* the other player: as far ahead of our camera as it moved since the
	 * press, plus a player's width (two bodies stand no closer) */
	{
		double	speed = sqrt (vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);

		for (k = 0; k < 3; k++)
			shooter[k] = own || speed <= 0 ? eye_fire[k] : eye_now[k] +
				(float)(vel[k] * (now - press) + vel[k] / speed * 32.0);
	}
	org[0] = shooter[0] + 8 + 14;
	org[1] = shooter[1];
	org[2] = shooter[2] - 2;
	muzzle[0] = eye_now[0] + 30;
	muzzle[1] = eye_now[1] - 8;
	muzzle[2] = eye_now[2] - 10;

	s = naive ? 0 : MZ_HW_FiringEye (ring, ack);
	c = Shot (type, gun, now - (press + 0.03), -1, rtt);
	MZ_ShotFromEye (org, s ? s->eye : eye_now, s ? s->angles : zero,
			&c.eye_dist, &c.front, fwd);
	v = MZ_Judge (&c);
	if (v != MZ_ACCEPT)
		return v;
	for (k = 0; k < 3; k++)
	{
		offset[k] = muzzle[k] - org[k];
		shift[k] = eye_now[k] - (s ? s->eye[k] : eye_now[k]);
	}
	return MZ_OffsetTooLongShifted (offset, shift) ? MZ_R_OFFSET : MZ_ACCEPT;
}

/* slice 3: a pooled flyer, our own, the gun in hand, judged now: first
 * seen `front` along the view and `side` off its axis (MZ_HW_OffAxis),
 * nothing else near its path. */
static mz_candidate_t Pooled (int kind, const char *gun, double attack_age, double rtt,
			      float front, float side)
{
	mz_candidate_t	c = Shot (kind, gun, attack_age, -1, rtt);

	c.pooled = 1;
	c.front = front;
	c.eye_dist = side;
	return c;
}

/* Moving's pooled twin: the shot first seen 80 out along the view, 7 right
 * and 5 up of the eye it left (magicmis.hc's spawn, two ticks flown);
 * another player's from as far ahead of our camera as it moved since the
 * press, plus a body.  Judged as cl_muzzle.c judges a pooled shot: off the
 * view axis of the firing eye, nearer-entity distance to its path from
 * beside that eye (the other player's centre 20 below their eye), slide
 * length by MZ_HW_PoolOffsetTooLong. */
static mz_verdict_t MovingPooled (int kind, const char *gun, const float vel[3], double rtt, int own)
{
	static mz_hwsent_t	ring[MZ_HW_RING];
	const float		zero[3] = {0, 0, 0};
	const double		frame = 1.0 / 72.0, press = 2.0, delay = 0.1;
	double			fire = press + delay, now = fire + rtt;
	float			eye_fire[3], eye_now[3], shooter[3], centre[3], org[3], muzzle[3];
	float			offset[3], shift[3], fwd[3], from[3];
	const mz_hwsent_t	*s;
	mz_candidate_t		c;
	mz_verdict_t		v;
	int			seq, ack = -1, k;
	double			speed = sqrt (vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);

	MZ_HW_RingClear (ring);
	for (seq = 0; seq * frame <= now + 1e-9; seq++)
	{
		float	e[3];

		for (k = 0; k < 3; k++)
			e[k] = (float)(vel[k] * seq * frame);
		MZ_HW_Record (ring, seq, seq * frame, e, zero);
		if (seq * frame <= fire + 1e-9)
			ack = seq;
	}
	for (k = 0; k < 3; k++)
	{
		eye_fire[k] = (float)(vel[k] * ack * frame);
		eye_now[k] = (float)(vel[k] * now);
		shooter[k] = own || speed <= 0 ? eye_fire[k] : eye_now[k] +
			(float)(vel[k] * (now - press) + vel[k] / speed * 32.0);
		centre[k] = shooter[k];
	}
	centre[2] -= 20;
	org[0] = shooter[0] + 80;
	org[1] = shooter[1] - 7;
	org[2] = shooter[2] + 5;
	muzzle[0] = eye_now[0] + 30;
	muzzle[1] = eye_now[1] - 8;
	muzzle[2] = eye_now[2] - 10;

	s = MZ_HW_FiringEye (ring, ack);
	c = Shot (kind, gun, now - (press + 0.03), -1, rtt);
	c.pooled = 1;
	MZ_ShotFromEye (org, s->eye, s->angles, &c.eye_dist, &c.front, fwd);
	for (k = 0; k < 3; k++)
		from[k] = org[k] - c.front * fwd[k];
	c.eye_dist = MZ_HW_OffAxis (c.eye_dist, c.front);
	c.other_dist = own ? -1 : MZ_SegmentDist (from, org, centre);
	v = MZ_Judge (&c);
	if (v != MZ_ACCEPT)
		return v;
	for (k = 0; k < 3; k++)
	{
		offset[k] = muzzle[k] - org[k];
		shift[k] = eye_now[k] - s->eye[k];
	}
	return MZ_HW_PoolOffsetTooLong (offset, shift, fwd) ? MZ_R_OFFSET : MZ_ACCEPT;
}

/* One pooled volley of `parts` (the tomed magic missile's three): the first
 * judged, the rest following it.  Returns the parts that slide. */
static int PoolGroup (int kind, int parts, int lead_ok)
{
	int	i, lead_taken = 0, slid = 0;

	for (i = 0; i < parts; i++)
	{
		mz_candidate_t	c = Pooled (kind, GunOf (kind), 0.15, 0.05, 60.0f + 25 * i, 9.0f);
		mz_verdict_t	v;

		if (!lead_ok && !i)
			c.eye_dist = 60.0f;	/* the lead is not ours */
		c.follower = i > 0;
		c.lead_accepted = i > 0 && lead_taken;
		if (i)
			c.attack_fresh = 0;
		v = MZ_Judge (&c);
		if (!i)
			lead_taken = v == MZ_ACCEPT;
		else if (!lead_taken)
			Expect (v, MZ_R_NOLEAD, "a pooled volley part whose lead was not taken");
		if (v == MZ_ACCEPT)
			slid++;
	}
	return slid;
}

/* The tracker: one update of `n` entries of kind kinds[i] at orgs[i]. */
static mz_track_t	tracks[MZ_HW_POOL_TRACKS];
static int		track_ids;
static int		assigned[MZ_HW_POOL_ENTRIES];

static void Pool (double now, int n, const float (*orgs)[3], const int *kinds)
{
	MZ_HW_PoolUpdate (tracks, MZ_HW_POOL_TRACKS, &track_ids, orgs, kinds, n, now, assigned);
}

static void Pool1 (double now, float x, float y, float z, int kind)
{
	float	o[1][3];

	o[0][0] = x; o[0][1] = y; o[0][2] = z;
	Pool (now, 1, (const float (*)[3]) o, &kind);
}

static void Tracking (void)
{
	const int	mm[4] = {MZ_PM_MAGICMISSILE, MZ_PM_MAGICMISSILE, MZ_PM_MAGICMISSILE, MZ_PM_MAGICMISSILE};
	float		o[4][3];
	int		id, a, b, i;

	memset (o, 0, sizeof(o));
	/* a missile persists across updates, moving or held between ticks */
	memset (tracks, 0, sizeof(tracks));
	Pool1 (1.0, 0, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] >= 0 && tracks[assigned[0]].isnew && !tracks[assigned[0]].hasvel, "a new missile, a new track");
	a = assigned[0];
	id = tracks[a].id;
	Pool1 (1.014, 14, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == a && tracks[a].id == id && !tracks[a].isnew && tracks[a].hasvel &&
	       tracks[a].vel[0] > 900 && tracks[a].vel[0] < 1100, "the next update: the same track, its speed known");
	Pool1 (1.028, 28, 0, 0, MZ_PM_MAGICMISSILE);
	Pool1 (1.042, 28, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == a && tracks[a].id == id, "held between two physics ticks: the same track");
	Pool1 (1.07, 70, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == a && tracks[a].id == id, "a long tick on: the same track");
	Check (tracks[a].prev[0] == 28 && tracks[a].org[0] == 70, "its last two positions");
	/* outside the gate: a missile somewhere else is another */
	Pool1 (1.08, 500, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] != a && tracks[assigned[0]].isnew, "far along its way, too soon: another missile");
	Check (tracks[a].live, "the first, missing from one update, still lives");
	Pool1 (1.085, 84, 60, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] != a && tracks[assigned[0]].isnew, "beside its path: another missile");
	/* gone: missing MZ_HW_POOL_LOST, it is retired, and a new one in its
	 * place after the gap is a new missile */
	Pool (1.2, 0, (const float (*)[3]) o, mm);
	Check (!tracks[a].live, "missing 0.13 s: retired");
	Pool1 (1.25, 70, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] >= 0 && tracks[assigned[0]].isnew && tracks[assigned[0]].id != id,
	       "a fresh missile after a gap, where the old one was: a new track");
	/* a client frame stalls past MZ_HW_POOL_LOST: no update went missing,
	 * and the missile is where it was headed */
	memset (tracks, 0, sizeof(tracks));
	Pool1 (6.0, 0, 0, 0, MZ_PM_MAGICMISSILE);
	a = assigned[0];
	id = tracks[a].id;
	Pool1 (6.014, 14, 0, 0, MZ_PM_MAGICMISSILE);
	Pool1 (6.3, 300, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == a && tracks[a].id == id && tracks[a].live, "a 0.29 s stall: the same track");
	Pool1 (7.5, 1500, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] >= 0 && tracks[assigned[0]].id != id, "past MZ_HW_POOL_STALE: a new track");
	/* bunched: two messages a server tick (0.05 s) apart read 7 ms apart,
	 * then an enemy missile head-on on our line: the speed is held to the
	 * fastest flyer's, and our track keeps our missile.  The control is the
	 * same three messages on the server's clock. */
	for (i = 0; i < 2; i++)
	{
		const double	t1 = i ? 0.05 : 0.007, t2 = i ? 0.10 : 0.057;
		float		sp;

		memset (tracks, 0, sizeof(tracks));
		Pool1 (8.0, 0, 0, 0, MZ_PM_MAGICMISSILE);
		a = assigned[0];
		Pool1 (8.0 + t1, 50, 0, 0, MZ_PM_MAGICMISSILE);
		sp = (float)sqrt (tracks[a].vel[0] * tracks[a].vel[0] + tracks[a].vel[1] * tracks[a].vel[1]);
		Check (sp <= MZ_HW_POOL_MAXSPEED + 1, "a sampled speed is never past the fastest flyer's");
		o[0][0] = 350; o[0][1] = 0; o[0][2] = 0;	/* theirs, head-on */
		o[1][0] = 100; o[1][1] = 0; o[1][2] = 0;	/* ours */
		Pool (8.0 + t2, 2, (const float (*)[3]) o, mm);
		Check (assigned[1] == a && assigned[0] != a,
		       i ? "on the server's clock: our track keeps our missile"
			 : "bunched messages: our track keeps our missile, not the one head-on");
	}
	/* delayed: a late message samples too low a speed, and the next one,
	 * on time, is still inside the gate */
	memset (tracks, 0, sizeof(tracks));
	Pool1 (9.0, 0, 0, 0, MZ_PM_MAGICMISSILE);
	a = assigned[0];
	Pool1 (9.15, 50, 0, 0, MZ_PM_MAGICMISSILE);
	Pool1 (9.16, 150, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == a && !tracks[a].isnew, "after a late message: the same track");
	/* each sample moves the speed half way */
	memset (tracks, 0, sizeof(tracks));
	Pool1 (10.0, 0, 0, 0, MZ_PM_MAGICMISSILE);
	a = assigned[0];
	Pool1 (10.05, 30, 0, 0, MZ_PM_MAGICMISSILE);
	Pool1 (10.10, 90, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == a && tracks[a].vel[0] > 850 && tracks[a].vel[0] < 950,
	       "600 then 1200 u/s: the speed 900, smoothed");
	/* an entry left over could have been our track's: ambiguous */
	memset (tracks, 0, sizeof(tracks));
	Pool1 (11.0, 0, 0, 0, MZ_PM_MAGICMISSILE);
	a = assigned[0];
	tracks[a].group = 1;
	Pool1 (11.05, 50, 0, 0, MZ_PM_MAGICMISSILE);
	o[0][0] = 100; o[0][1] = 0; o[0][2] = 0;
	o[1][0] = 104; o[1][1] = 2; o[1][2] = 0;
	Pool (11.10, 2, (const float (*)[3]) o, mm);
	Check (assigned[0] == a && assigned[1] != a && tracks[a].ambiguous,
	       "a new missile beside ours, as good a match: ambiguous");
	o[1][0] = 200; o[1][1] = 30;
	Pool (11.15, 2, (const float (*)[3]) o, mm);
	Check (!tracks[a].ambiguous, "a new missile well off ours: no doubt");
	{
		const int	rs[2] = {MZ_NAIL_RAVENSHOT, MZ_NAIL_RAVENSHOT};

		memset (tracks, 0, sizeof(tracks));
		Pool1 (12.0, 0, 0, 0, MZ_NAIL_RAVENSHOT);
		a = assigned[0];
		Pool1 (12.05, 60, 0, 0, MZ_NAIL_RAVENSHOT);
		o[0][0] = 120; o[0][1] = 0;
		o[1][0] = 120; o[1][1] = 0;
		Pool (12.10, 2, (const float (*)[3]) o, rs);
		Check (assigned[0] == a && !tracks[a].ambiguous, "a raven shot's split is not a rival");
	}
	/* a new track's gate, speed unknown: a tick of the fastest flyer */
	memset (tracks, 0, sizeof(tracks));
	Pool1 (2.0, 0, 0, 0, MZ_PM_MAGICMISSILE);
	a = assigned[0];
	Pool1 (2.01, 400, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] != a, "400 units in 0.01 s: not the new missile");
	Pool1 (2.02, 120, 0, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == a, "120 units in 0.02 s: the new missile");
	/* kinds never mix */
	Pool1 (2.03, 135, 0, 0, MZ_PM_BLIZZARD);
	Check (assigned[0] != a && tracks[assigned[0]].kind == MZ_PM_BLIZZARD, "a blizzard ball is no magic missile's");

	/* two crossing missiles do not swap */
	memset (tracks, 0, sizeof(tracks));
	o[0][0] = -21; o[0][1] = 0; o[0][2] = 0;
	o[1][0] = 21;  o[1][1] = 2; o[1][2] = 0;
	Pool (3.0, 2, (const float (*)[3]) o, mm);
	a = assigned[0];
	b = assigned[1];
	tracks[a].group = 1;	/* ours, sliding */
	o[0][0] = -7; o[1][0] = 7;
	Pool (3.014, 2, (const float (*)[3]) o, mm);
	Check (assigned[0] == a && assigned[1] == b, "two missiles closing: each keeps its own");
	o[0][0] = 21; o[0][1] = 0;	/* a, past where b came from */
	o[1][0] = -21; o[1][1] = 2;	/* b, nearer a's last place than a is */
	Pool (3.042, 2, (const float (*)[3]) o, mm);
	Check (assigned[0] == a && assigned[1] == b, "crossed: matched on their headings, not swapped");
	Check (!tracks[a].ambiguous && !tracks[b].ambiguous, "crossed well apart: no doubt about it");
	/* side by side, the same speed, a few units apart: they could have
	 * swapped, and a slide on either must not ride the other */
	memset (tracks, 0, sizeof(tracks));
	o[0][0] = 0; o[0][1] = 0; o[0][2] = 0;
	o[1][0] = 0; o[1][1] = 3; o[1][2] = 0;
	Pool (4.0, 2, (const float (*)[3]) o, mm);
	a = assigned[0];
	b = assigned[1];
	tracks[a].group = 1;
	for (i = 0; i < 2; i++)
		o[i][0] = 14;
	Pool (4.014, 2, (const float (*)[3]) o, mm);
	Check (tracks[a].ambiguous && tracks[b].ambiguous, "two shots 3 units apart: ambiguous");
	tracks[b].group = 1;	/* one volley: they share a slide */
	for (i = 0; i < 2; i++)
		o[i][0] = 28;
	Pool (4.028, 2, (const float (*)[3]) o, mm);
	Check (!tracks[a].ambiguous && !tracks[b].ambiguous, "one volley's missiles may swap freely");

	/* the table full: the rest are drawn as stock */
	memset (tracks, 0, sizeof(tracks));
	for (i = 0; i < MZ_HW_POOL_TRACKS; i++)
	{
		tracks[i].live = 1;
		tracks[i].kind = MZ_PM_BLIZZARD;
		tracks[i].time = tracks[i].movetime = 5.0;
		tracks[i].org[0] = 1000.0f * i;
	}
	Pool1 (5.01, 0, 500, 0, MZ_PM_MAGICMISSILE);
	Check (assigned[0] == -1, "no free track: no track");
}

/* slice 4: a packet-entity shot, read off gamecode/hc/hw: where it
 * spawns from the eye (forward, right, up: proj_ofs is 6 below view_ofs)
 * and how it flies (warhamer.hc ThrowHammer 800 u/s; assgren.hc
 * ThrowMiniGrenade 500 to 1000 u/s plus 200 up, falling; ravenstf.hc
 * launch_superraven 600; setstaff.hc TheOldBallAndChain 600). */
#define NENT	5
static const int	entkinds[NENT] = {MZ_ENT_HAMMER, MZ_ENT_GRENADE, MZ_ENT_GRENADE,
					  MZ_ENT_SUPERRAVEN, MZ_ENT_SCARAB};
static const float	entspawn[NENT][3] = {{2, 0, -6}, {8, 8, -6}, {8, 8, -6}, {10, 0, -6}, {12, 0, -6}};
static const float	entvel[NENT][3] = {{800, 0, 0}, {500, 0, 200}, {1000, 0, 200}, {600, 0, 0}, {600, 0, 0}};
/* each gun's muzzle (cl_muzzle.rs tips), forward, right, up */
static const float	entmuzzle[NENT][3] = {{22, 2, -6}, {11, 19, -3}, {11, 19, -3}, {18, 0, -7}, {33, 0, -12}};

/* Where shot e is, flown `t` seconds from a shooter's eye looking along
 * +x (right is -y). */
static void EntAt (int e, const float eye[3], double t, float out[3])
{
	out[0] = eye[0] + entspawn[e][0] + entvel[e][0] * (float)t;
	out[1] = eye[1] - entspawn[e][1] - entvel[e][1] * (float)t;
	out[2] = eye[2] + entspawn[e][2] + entvel[e][2] * (float)t;
	if (entkinds[e] == MZ_ENT_GRENADE)
		out[2] -= (float)(400 * t * t);	/* sv_gravity 800 */
}

/* MovingPooled's twin for a packet entity, first seen `flown` seconds
 * after its spawn (0 to sv_maxtic, as hwsv runs physics before it reads
 * the command).  other: 0 ours; 1 another player as far ahead as our camera
 * moved since the press, plus a body; 2 one standing a body ahead of us; 3
 * one standing a body to our side. */
static mz_verdict_t MovingEnt (int e, const char *gun, const float vel[3], double rtt,
			       int other, double flown)
{
	static mz_hwsent_t	ring[MZ_HW_RING];
	const float		zero[3] = {0, 0, 0};
	const double		frame = 1.0 / 72.0, press = 2.0, delay = 0.1;
	double			fire = press + delay, now = fire + rtt;
	float			eye_fire[3], eye_now[3], shooter[3], centre[3], org[3], muzzle[3];
	float			offset[3], shift[3], fwd[3], from[3];
	const mz_hwsent_t	*s;
	mz_candidate_t		c;
	mz_verdict_t		v;
	int			seq, ack = -1, k;
	double			speed = sqrt (vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);

	MZ_HW_RingClear (ring);
	for (seq = 0; seq * frame <= now + 1e-9; seq++)
	{
		float	ev[3];

		for (k = 0; k < 3; k++)
			ev[k] = (float)(vel[k] * seq * frame);
		MZ_HW_Record (ring, seq, seq * frame, ev, zero);
		if (seq * frame <= fire + 1e-9)
			ack = seq;
	}
	for (k = 0; k < 3; k++)
	{
		eye_fire[k] = (float)(vel[k] * ack * frame);
		eye_now[k] = (float)(vel[k] * now);
		shooter[k] = eye_fire[k];
		if (other == 1 && speed > 0)
			shooter[k] = eye_now[k] + (float)(vel[k] * (now - press) + vel[k] / speed * 32.0);
	}
	if (other == 2)
		shooter[0] = eye_now[0] + 40;
	if (other == 3)
		shooter[1] = eye_now[1] + 40;
	for (k = 0; k < 3; k++)
		centre[k] = shooter[k];
	centre[2] -= 20;
	EntAt (e, shooter, flown, org);
	muzzle[0] = eye_now[0] + entmuzzle[e][0];
	muzzle[1] = eye_now[1] - entmuzzle[e][1];
	muzzle[2] = eye_now[2] + entmuzzle[e][2];

	s = MZ_HW_FiringEye (ring, ack);
	c = Shot (entkinds[e], gun, now - (press + 0.03), -1, rtt);
	c.pooled = 1;
	MZ_ShotFromEye (org, s->eye, s->angles, &c.eye_dist, &c.front, fwd);
	for (k = 0; k < 3; k++)
		from[k] = org[k] - c.front * fwd[k];
	c.eye_dist = MZ_HW_OffAxis (c.eye_dist, c.front);
	c.other_dist = other ? MZ_SegmentDist (from, org, centre) : -1;
	v = MZ_Judge (&c);
	if (v != MZ_ACCEPT)
		return v;
	for (k = 0; k < 3; k++)
	{
		offset[k] = muzzle[k] - org[k];
		shift[k] = eye_now[k] - s->eye[k];
	}
	return MZ_HW_PoolOffsetTooLong (offset, shift, fwd) ? MZ_R_OFFSET : MZ_ACCEPT;
}

int main (void)
{
	static const double rtts[4] = {0.0, 0.05, 0.15, 0.30};
	char		what[160];
	int		t, r, i;
	mz_candidate_t	c;

	/* own shots, every flyer, every round trip */
	for (t = 0; t < 4; t++)
	{
		for (r = 0; r < 4; r++)
		{
			/* a quick fire frame */
			c = Shot (types[t], guns[t], 0.1 + rtts[r], -1, rtts[r]);
			snprintf (what, sizeof(what), "own type %d at rtt %.0f ms", types[t], rtts[r] * 1000);
			Expect (MZ_Judge (&c), MZ_ACCEPT, what);
			/* the slowest fire frame the window allows */
			c = Shot (types[t], guns[t], MZ_ATTACK_WINDOW - 0.01 + rtts[r], -1, rtts[r]);
			snprintf (what, sizeof(what), "own type %d, slow fire frame, rtt %.0f ms", types[t], rtts[r] * 1000);
			Expect (MZ_Judge (&c), MZ_ACCEPT, what);
			/* the same just past the window */
			c = Shot (types[t], guns[t], MZ_ATTACK_WINDOW + 0.02 + rtts[r], -1, rtts[r]);
			snprintf (what, sizeof(what), "type %d past the window at rtt %.0f ms", types[t], rtts[r] * 1000);
			Expect (MZ_Judge (&c), MZ_R_NOATTACK, what);
			/* cl_muzzle_hw 0: nothing */
			c = Shot (types[t], guns[t], 0.1 + rtts[r], -1, rtts[r]);
			c.hw_enabled = 0;
			snprintf (what, sizeof(what), "cl_muzzle_hw 0, type %d at rtt %.0f ms", types[t], rtts[r] * 1000);
			Expect (MZ_Judge (&c), MZ_R_HWOFF, what);
			/* cl_muzzle 0 still wins */
			c.enabled = 0;
			Expect (MZ_Judge (&c), MZ_R_OFF, "cl_muzzle 0 in HexenWorld");
		}
	}

	/* moving: 0, 150 and 320 u/s, forward and strafing */
	{
		static const float	speeds[3] = {0, 150, 320};
		int			sp, dir;

		for (t = 0; t < 4; t++)
		for (r = 0; r < 4; r++)
		for (sp = 0; sp < 3; sp++)
		for (dir = 0; dir < 2; dir++)
		{
			float	vel[3] = {0, 0, 0};

			vel[dir ? 1 : 0] = dir ? -speeds[sp] : speeds[sp];
			snprintf (what, sizeof(what), "own type %d, %s at %.0f u/s, rtt %.0f ms",
				  types[t], dir ? "strafing" : "forward", speeds[sp], rtts[r] * 1000);
			Expect (Moving (types[t], guns[t], vel, rtts[r], 1, 0), MZ_ACCEPT, what);
			if (speeds[sp] > 0)
			{
				snprintf (what, sizeof(what), "another player's type %d, %s at %.0f u/s, rtt %.0f ms",
					  types[t], dir ? "strafing" : "forward", speeds[sp], rtts[r] * 1000);
				Check (Moving (types[t], guns[t], vel, rtts[r], 0, 0) != MZ_ACCEPT, what);
			}
		}
		/* the camera now would have lost it: the reason for the ring */
		{
			float	vel[3] = {320, 0, 0};

			Check (Moving (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", vel, 0.15, 1, 1) != MZ_ACCEPT,
			       "judged from the camera now, a shot fired running is lost");
		}
	}

	/* the ring: exact sequences, wrap-around, the newest acknowledged */
	{
		static mz_hwsent_t	ring[MZ_HW_RING];
		const float		e[3] = {1, 2, 3}, a[3] = {0, 90, 0};

		MZ_HW_RingClear (ring);
		Check (!MZ_HW_FiringEye (ring, 10), "an empty ring has no eye");
		MZ_HW_Record (ring, 5, 1.0, e, a);
		MZ_HW_Record (ring, 7, 1.1, e, a);
		Check (MZ_HW_Sent (ring, 5) && MZ_HW_Sent (ring, 5)->time == 1.0, "sequence 5 recorded");
		Check (!MZ_HW_Sent (ring, 6), "sequence 6 never sent");
		Check (!MZ_HW_Sent (ring, 5 + MZ_HW_RING), "a sequence a ring later is not 5's");
		Check (MZ_HW_FiringEye (ring, 6) && MZ_HW_FiringEye (ring, 6)->seq == 5,
		       "ack 6: the newest acknowledged is 5 (6 was choked)");
		Check (MZ_HW_FiringEye (ring, 7)->seq == 7, "ack 7 is 7");
		Check (!MZ_HW_FiringEye (ring, 4), "nothing at or before ack 4");
		Check (!MZ_HW_FiringEye (ring, 7 + MZ_HW_RING), "a ring behind the ack is too old");
	}

	/* a sliding trail follows the drawn missile */
	{
		float	from[3] = {0, 0, 0}, to[3] = {10, 0, 0};
		const float	drawn[3] = {1, 5, 0}, off[3] = {0, 8, -4};

		MZ_TrailOnSlide (1, drawn, off, 0.5f, from, to);
		Check (from[0] == 1 && from[1] == 5 && to[0] == 10 && to[1] == 4 && to[2] == -2,
		       "trail from last frame's drawn origin to this frame's");
		from[0] = 3;
		MZ_TrailOnSlide (0, drawn, off, 0.0f, from, to);
		Check (from[0] == 3 && to[1] == 4, "no drawn origin yet, weight 0: as given");
	}

	/* a full session per flyer and round trip: a tap fires one shot */
	for (t = 0; t < 4; t++)
	{
		for (r = 0; r < 4; r++)
		{
			const double	one[1] = {0};
			mz_verdict_t	v[1];

			snprintf (what, sizeof(what), "session: tap, type %d, rtt %.0f ms", types[t], rtts[r] * 1000);
			Check (Session (types[t], rtts[r], 0.1, 0.03, one, 1, v) == 1, what);
		}
	}

	/* another player's identical shot */
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", 0.15, -1, 0.05);
	c.eye_dist = 150.0f;	/* fired 150 units away; nothing else drawn near it */
	c.front = 140.0f;
	Expect (MZ_Judge (&c), MZ_R_FAR, "another player's shot, far from the eye");
	c = Shot (MZ_CE_BONESHARD, "models/spllbook.mdl", 0.15, -1, 0.05);
	c.eye_dist = 40.0f;	/* fired beside us, from a player standing close */
	c.front = 30.0f;
	c.other_dist = 12.0f;
	Expect (MZ_Judge (&c), MZ_R_THEIRS, "another player's shot, nearer that player");
	c = Shot (MZ_CE_HW_DRILLA, "models/scarabst.mdl", 0.15, -1, 0.05);
	c.front = -5.0f;
	Expect (MZ_Judge (&c), MZ_R_BEHIND, "a shot behind the eye");

	/* no press, an old press, a spike past the clamp */
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", -1, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_NOATTACK, "no attack ever");
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", 3.0, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_NOATTACK, "an attack 3 s ago");
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", 1.2, -1, 2.0);
	Expect (MZ_Judge (&c), MZ_R_NOATTACK, "a 2 s spike does not stretch the window past the clamp");
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", MZ_ATTACK_WINDOW + MZ_HW_MAX_RTT - 0.01, -1, 2.0);
	Expect (MZ_Judge (&c), MZ_ACCEPT, "a spike stretches the window to the clamp");
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", MZ_ATTACK_WINDOW + 0.02, -1, -1);
	Expect (MZ_Judge (&c), MZ_R_NOATTACK, "an unknown round trip adds nothing");

	/* one shot per attack, for the weapons that fire once per attack */
	{
		static const int	once[3] = {MZ_CE_HW_XBOWSHOOT, MZ_CE_HW_DRILLA, MZ_CE_HW_BONEBALL};
		const double		two[2] = {0, 0.05};
		const double		same[2] = {0, 0};
		const double		stream[4] = {0, 0.5, 1.0, 1.5};
		mz_verdict_t		v[4];

		for (r = 0; r < 4; r++)
		{
			for (t = 0; t < 3; t++)
			{
				snprintf (what, sizeof(what), "type %d: second shot off one tap at rtt %.0f ms",
					  once[t], rtts[r] * 1000);
				Check (Session (once[t], rtts[r], 0.1, 0.03, two, 2, v) == 1, what);
				Expect (v[0], MZ_ACCEPT, what);
				Expect (v[1], MZ_R_LATCHED, what);
				snprintf (what, sizeof(what), "type %d: two in one packet off one tap at rtt %.0f ms",
					  once[t], rtts[r] * 1000);
				Check (Session (once[t], rtts[r], 0.1, 0.03, same, 2, v) == 1, what);
				snprintf (what, sizeof(what), "type %d: held 2 s, a shot each 0.5 s, rtt %.0f ms",
					  once[t], rtts[r] * 1000);
				/* every shot of the stream has a newer sample */
				Check (Session (once[t], rtts[r], 0.1, 2.0, stream, 4, v) == 4, what);
			}
			/* the bone shards spell sprays: a tap's shards all slide,
			 * two in one packet too */
			snprintf (what, sizeof(what), "bone shard spray off one tap at rtt %.0f ms", rtts[r] * 1000);
			Check (Session (MZ_CE_BONESHARD, rtts[r], 0.1, 0.03, two, 2, v) == 2, what);
			Check (Session (MZ_CE_BONESHARD, rtts[r], 0.1, 0.03, same, 2, v) == 2, what);
		}
		c = Shot (MZ_CE_HW_DRILLA, "models/scarabst.mdl", 0.15, 0.15, 0.05);
		Expect (MZ_Judge (&c), MZ_R_LATCHED, "an attack time already taken");
		c = Shot (MZ_CE_HW_DRILLA, "models/scarabst.mdl", 0.15, 0.20, 0.05);
		Expect (MZ_Judge (&c), MZ_ACCEPT, "a newer attack than the one taken");
		Check (MZ_HW_AttackFresh (5.0, 900.0, 6.0), "a taken time from before a clock restart blocks nothing");
		Check (!MZ_HW_AttackFresh (-1, -1, 6.0), "no attack is never fresh");
	}

	/* the crossbow volley */
	Check (MZ_HW_VolleyMask (MZ_CE_HW_XBOWSHOOT, 3, 0, 31) == 7, "3 bolts");
	Check (MZ_HW_VolleyMask (MZ_CE_HW_XBOWSHOOT, 5, 0, 31) == 31, "5 bolts tomed");
	Check (MZ_HW_VolleyMask (MZ_CE_HW_XBOWSHOOT, 5, 4, 31) == 27, "a turned bolt does not slide");
	Check (MZ_HW_VolleyMask (MZ_CE_HW_XBOWSHOOT, 3, 0, 5) == 5, "a stopped bolt does not slide");
	Check (MZ_HW_VolleyMask (MZ_CE_HW_XBOWSHOOT, 4, 0, 31) == 0, "4 bolts is no retail volley");
	Check (MZ_HW_VolleyMask (MZ_CE_HW_XBOWSHOOT, 1, 0, 31) == 0, "1 bolt is no retail volley");
	Check (MZ_HW_VolleyMask (MZ_CE_BONESHARD, 0, 0, 0) == 1, "a bone shard is one missile");
	Check (MZ_HW_VolleyMask (MZ_CE_HW_DRILLA, 0, 0, 0) == 1, "a drill is one missile");
	Check (MZ_HW_VolleyMask (70, 0, 0, 0) == 0, "the scarab chain is no shot");
	Check (Volley (3, 0, 7, 1) == 3, "3-bolt volley slides 3");
	Check (Volley (5, 0, 31, 1) == 5, "5-bolt volley slides 5");
	Check (Volley (5, 1, 31, 1) == 4, "5-bolt volley, one turned, slides 4");
	Check (Volley (3, 0, 7, 0) == 0, "a volley whose lead is not ours slides none");

	/* weapon and effect must pair */
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/spllbook.mdl", 0.15, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_WRONGGUN, "crossbow bolts with the spellbook in hand");
	c = Shot (MZ_CE_BONESHARD, "models/crossbow.mdl", 0.15, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_WRONGGUN, "a bone shard with the crossbow in hand");
	c = Shot (MZ_CE_HW_DRILLA, "models/crossbow.mdl", 0.15, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_WRONGGUN, "a drill with the crossbow in hand");
	c = Shot (MZ_CE_HW_BONEBALL, "models/scarabst.mdl", 0.15, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_WRONGGUN, "a bone ball with the scarab staff in hand");
	c = Shot (70, "models/scarabst.mdl", 0.15, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_WRONGGUN, "the scarab chain");
	Check (!MZ_HW_GunMatches (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl2"), "a longer name");
	Check (!MZ_HW_GunMatches (MZ_CE_HW_XBOWSHOOT, "models/crossbow.md"), "a shorter name");
	Check (!MZ_HW_GunMatches (MZ_CE_HW_XBOWSHOOT, 0), "no view model");

	/* a non-retail mesh: cl_muzzle.c reads MZ_RetailMesh into foreign_mesh */
	{
		const float	scale[3] = {0.1716685f, 0.218456432f, 0.0894533321f};
		const float	origin[3] = {0.573655486f, -27.7490005f, -29.3890018f};
		float		modded[3] = {0.1716685f, 0.218456432f, 0.09f};

		Check (MZ_RetailMesh ("models/crossbow.mdl", 182, 34, scale, origin), "the retail crossbow");
		Check (!MZ_RetailMesh ("models/crossbow.mdl", 182, 34, modded, origin), "a modded crossbow");
		c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", 0.15, -1, 0.05);
		c.foreign_mesh = !MZ_RetailMesh ("models/crossbow.mdl", 182, 34, modded, origin);
		c.has_point = 0;
		Expect (MZ_Judge (&c), MZ_R_FOREIGN, "a non-retail crossbow");
	}

	/* a HexenWorld demo carries no input; a stale sv.active */
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", -1, -1, 0.05);
	c.demo = 1;
	Expect (MZ_Judge (&c), MZ_R_NOATTACK, "a HexenWorld demo is not let off the attack");
	c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", 0.15, -1, 0.05);
	c.local = 1;	/* owned 0: the owner rules would say NOTMINE */
	Expect (MZ_Judge (&c), MZ_ACCEPT, "HexenWorld never uses the owner rules");

	/* the round trip estimate */
	{
        extern void acknowledge(int ack, _Bool enabled, double now);
        extern double mz_hw_rtt;
        float zero[3] = {0};
        packet_now = 0.5;
        CL_Muzzle_HWSent(1);
        Check(!MZ_HW_Sent(mz_hw_ring, 1), "disabled send records no camera");
        packet_enabled = 1;
        CL_Muzzle_HWSent(1);
        packet_now = 1;
        packet_origin[0] = 41;
        packet_angles[2] = -17;
        CL_Muzzle_HWSent(1);
        packet_origin[0] = packet_angles[2] = 0;
        const mz_hwsent_t *camera = MZ_HW_Sent(mz_hw_ring, 1);
        Check(camera && camera->time == 1 && camera->eye[0] == 41 && camera->angles[2] == -17,
              "repeated sequence snapshots the latest camera and send time");
        acknowledge(1, 0, 1.125);
        Check(mz_hw_lastack == -1 && mz_hw_rtt == -1, "disabled ack is ignored");
        acknowledge(1, 1, 1.125);
        Check(mz_hw_rtt == 0.125, "the first sample is the estimate");
        Check(CL_Muzzle_PoolClock(1.125) == 1, "pool time uses exact command time");
        acknowledge(1, 1, 2);
        Check(mz_hw_rtt == 0.125, "duplicate ack is ignored");
        acknowledge(1 + MZ_HW_RING, 1, 2);
        Check(mz_hw_lastack == 1 + MZ_HW_RING && mz_hw_rtt == 0.125, "missing exact packet advances ack only");
        const float *eye = zero, *angles = zero;
        CL_Muzzle_FiringEye(&eye, &angles);
        Check(eye == zero && angles == zero && CL_Muzzle_PoolClock(2) == 1.875, "expired ack keeps current camera");
        acknowledge(2, 1, 2);
        CL_Muzzle_FiringEye(&eye, &angles);
        Check(eye[0] == 41 && angles[2] == -17 && CL_Muzzle_PoolClock(3) == 2.875,
              "camera falls back to earlier packet but pool time must match exactly");
        CL_Muzzle_ResetClocks();
        Check(CL_Muzzle_PoolClock(4) == 4, "reset drops both offset and packet history");
        MZ_HW_Record(mz_hw_ring, 1, 1, zero, zero);
        acknowledge(1, 1, 1.125);
        MZ_HW_Record(mz_hw_ring, 66, 3, zero, zero);
        acknowledge(66, 1, 2.5);
        Check(mz_hw_rtt == 0.125, "a negative sample is ignored");
        MZ_HW_Record(mz_hw_ring, 67, 4, zero, zero);
        acknowledge(67, 1, 4.625);
        Check(mz_hw_rtt == 0.1875, "one slow packet moves it by one eighth");
        for (i = 68; i < 128; i++) {
            MZ_HW_Record(mz_hw_ring, i, i, zero, zero);
            acknowledge(i, 1, i + 0.15);
        }
        Check(mz_hw_rtt > 0.149 && mz_hw_rtt < 0.151, "settles on a steady round trip");
		Check (MZ_HW_Rtt (-1) == 0 && MZ_HW_Rtt (9) == MZ_HW_MAX_RTT && MZ_HW_Rtt (0.2) == 0.2,
		       "MZ_HW_Rtt clamps");
	}

	/* single player: the HexenWorld fields are never read */
	{
		static const float	eyes[3] = {20, 30, 60};
		static const float	others[3] = {-1, 10, 80};
		static const double	ages[4] = {-1, 0.1, 0.45, 0.7};
		int			a, b, d, l, dm, own;

		for (a = 0; a < 3; a++)
		for (b = 0; b < 3; b++)
		for (d = 0; d < 4; d++)
		for (l = 0; l < 2; l++)
		for (dm = 0; dm < 2; dm++)
		for (own = 0; own < 2; own++)
		{
			mz_candidate_t	sp = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", ages[d], -1, 0);
			mz_candidate_t	junk;

			sp.eye_dist = eyes[a];
			sp.other_dist = others[b];
			sp.local = l;
			sp.owned = own;
			sp.demo = dm;
			sp.hexenworld = 0;
			sp.hw_enabled = 0;
			sp.gun_matches = 0;
			sp.attack_fresh = 0;
			sp.rtt = 0;
			junk = sp;
			junk.hw_enabled = 1;
			junk.gun_matches = 1;
			junk.attack_fresh = 1;
			junk.follower = 1;
			junk.lead_accepted = 0;
			junk.rtt = 0.4;
			junk.pooled = 1;
			Check (MZ_Judge (&sp) == MZ_Judge (&junk), "single player ignores the HexenWorld fields");
			junk.follower = 0;
			junk.attack_fresh = 0;
			junk.gun_matches = 0;
			junk.hw_enabled = 0;
			Check (MZ_Judge (&sp) == MZ_Judge (&junk), "single player ignores the HexenWorld fields");
		}
		/* and the pre-#574 rules hold there: 0.45 s inside, 0.7 s out */
		c = Shot (MZ_CE_BONESHARD, "models/spllbook.mdl", 0.7, -1, 0.3);
		c.hexenworld = 0;
		Expect (MZ_Judge (&c), MZ_R_NOATTACK, "single player's window is 0.5 s, round trip or not");
		c.demo = 1;
		Expect (MZ_Judge (&c), MZ_ACCEPT, "a single-player demo is let off the attack");
	}

	/* the temp-entity flyers (slice 2) */
	for (t = 0; t < NTE; t++)
	{
		static const float	speeds[3] = {0, 150, 320};
		const double		one[1] = {0}, two[2] = {0, 0.05}, same[2] = {0, 0};
		const double		stream[4] = {0, 0.5, 1.0, 1.5};
		mz_verdict_t		v[4];
		int			sp, dir;

		for (r = 0; r < 4; r++)
		{
			snprintf (what, sizeof(what), "own temp entity %d, standing, rtt %.0f ms",
				  tetypes[t] - MZ_HW_TENT (0), rtts[r] * 1000);
			c = Shot (tetypes[t], teguns[t], 0.1 + rtts[r], -1, rtts[r]);
			Expect (MZ_Judge (&c), MZ_ACCEPT, what);
			c = Shot (tetypes[t], teguns[t], MZ_ATTACK_WINDOW - 0.01 + rtts[r], -1, rtts[r]);
			Expect (MZ_Judge (&c), MZ_ACCEPT, what);
			c = Shot (tetypes[t], teguns[t], MZ_ATTACK_WINDOW + 0.02 + rtts[r], -1, rtts[r]);
			Expect (MZ_Judge (&c), MZ_R_NOATTACK, what);
			c = Shot (tetypes[t], teguns[t], 0.1 + rtts[r], -1, rtts[r]);
			c.hw_enabled = 0;
			Expect (MZ_Judge (&c), MZ_R_HWOFF, what);
			for (sp = 0; sp < 3; sp++)
			for (dir = 0; dir < 2; dir++)
			{
				float	vel[3] = {0, 0, 0};

				vel[dir ? 1 : 0] = dir ? -speeds[sp] : speeds[sp];
				snprintf (what, sizeof(what), "own temp entity %d, %s at %.0f u/s, rtt %.0f ms",
					  tetypes[t] - MZ_HW_TENT (0), dir ? "strafing" : "forward",
					  speeds[sp], rtts[r] * 1000);
				Expect (Moving (tetypes[t], teguns[t], vel, rtts[r], 1, 0), MZ_ACCEPT, what);
				if (speeds[sp] > 0)
					Check (Moving (tetypes[t], teguns[t], vel, rtts[r], 0, 0) != MZ_ACCEPT, what);
			}
			/* a tap fires one; a second off it is not ours, nor two in
			 * one packet; a held button's each are */
			snprintf (what, sizeof(what), "temp entity %d: one per tap, rtt %.0f ms",
				  tetypes[t] - MZ_HW_TENT (0), rtts[r] * 1000);
			Check (Session (tetypes[t], rtts[r], 0.1, 0.03, one, 1, v) == 1, what);
			Check (Session (tetypes[t], rtts[r], 0.1, 0.03, two, 2, v) == 1, what);
			Expect (v[1], MZ_R_LATCHED, what);
			Check (Session (tetypes[t], rtts[r], 0.1, 0.03, same, 2, v) == 1, what);
			Check (Session (tetypes[t], rtts[r], 0.1, 2.0, stream, 4, v) == 4, what);
		}
		snprintf (what, sizeof(what), "temp entity %d", tetypes[t] - MZ_HW_TENT (0));
		/* another player's identical shot */
		c = Shot (tetypes[t], teguns[t], 0.15, -1, 0.05);
		c.eye_dist = 150.0f;
		c.front = 140.0f;
		Expect (MZ_Judge (&c), MZ_R_FAR, what);
		c = Shot (tetypes[t], teguns[t], 0.15, -1, 0.05);
		c.eye_dist = 40.0f;
		c.front = 30.0f;
		c.other_dist = 12.0f;
		Expect (MZ_Judge (&c), MZ_R_THEIRS, what);
		/* the wrong weapon */
		c = Shot (tetypes[t], tewrong[t], 0.15, -1, 0.05);
		Expect (MZ_Judge (&c), MZ_R_WRONGGUN, what);
		Check (MZ_HW_OncePerAttack (tetypes[t]), what);
		/* its parts follow the first, or none slides */
		Check (TEGroup (tetypes[t], 3, 1) == 3 && TEGroup (tetypes[t], 3, 0) == 0, what);
	}
	/* CE and TE numbers overlap; the pairing must not */
	Check (!MZ_HW_GunMatches (MZ_TE_PURIFY2_MISSILE, "models/crossbow.mdl") &&
	       !MZ_HW_GunMatches (MZ_CE_HW_XBOWSHOOT, "models/purifier.mdl") &&
	       !MZ_HW_GunMatches (MZ_TE_ICESHOT, "models/scarabst.mdl") &&
	       !MZ_HW_GunMatches (MZ_CE_HW_DRILLA, "models/icestaff.mdl"),
	       "TE 71 / 73 are not CE 71 / 73");
	/* the streams and beams are no shot */
	c = Shot (MZ_HW_TENT (65), "models/sucwp3.mdl", 0.15, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_WRONGGUN, "TE_FIREWALL");
	c = Shot (MZ_HW_TENT (68), "models/sucwp3.mdl", 0.15, -1, 0.05);
	Expect (MZ_Judge (&c), MZ_R_WRONGGUN, "TE_POWERFLAME");
	Check (!MZ_HW_OncePerAttack (MZ_HW_TENT (65)) && !MZ_HW_OncePerAttack (MZ_CE_BONESHARD),
	       "no latch for what no gun fires, nor the bone shard spray");
	/* which parts make one shot */
	{
		const float	o[3] = {100, 200, 30}, side[3] = {100, 207, 30};
		const float	beside[3] = {100, 200 + MZ_HW_GROUP_RANGE + 1, 30};

		Check (MZ_HW_TEntJoins (MZ_TE_AXE, 5.0, o, MZ_TE_AXE, 5.0, o), "the tail joins its blade");
		Check (MZ_HW_TEntJoins (MZ_TE_BLOODRAIN, 5.0, side, MZ_TE_BLOODRAIN, 5.0, o),
		       "a blood rain side drop joins the first");
		Check (!MZ_HW_TEntJoins (MZ_TE_ICESHOT, 5.0, o, MZ_TE_AXE, 5.0, o), "another type starts a shot");
		Check (!MZ_HW_TEntJoins (MZ_TE_AXE, 5.02, o, MZ_TE_AXE, 5.0, o), "a later frame starts a shot");
		Check (!MZ_HW_TEntJoins (MZ_TE_AXE, 5.0, beside, MZ_TE_AXE, 5.0, o),
		       "another player's blade beside it starts a shot");
		Check (!MZ_HW_TEntJoins (MZ_TE_AXE, 5.0, o, -1, -1, o), "nothing before it");
	}

	/* slice 3: the pooled flyers */
	{
		static const int	pk[3] = {MZ_PM_MAGICMISSILE, MZ_PM_BLIZZARD, MZ_NAIL_RAVENSHOT};
		static const char *const pg[3] = {"models/spllbook.mdl", "models/icestaff.mdl", "models/ravenstf.mdl"};
		static const char *const pw[3] = {"models/icestaff.mdl", "models/spllbook.mdl", "models/crossbow.mdl"};
		static const float	fronts[5] = {12, 60, 120, 190, 205};
		static const float	speeds[3] = {0, 150, 320};
		const double		one[1] = {0}, two[2] = {0, 0.05}, same[2] = {0, 0};
		const double		stream[4] = {0, 0.5, 1.0, 1.5};
		mz_verdict_t		v[4];
		int			sp, dir, f;

		/* the kinds off the wire, and the guns that fire them */
		Check (MZ_HW_PoolKind (0, 1) == MZ_PM_BLIZZARD, "packed type 1 is the blizzard ball");
		Check (MZ_HW_PoolKind (0, 2) == MZ_PM_MAGICMISSILE, "packed type 2 is the magic missile");
		Check (MZ_HW_PoolKind (1, 0) == MZ_NAIL_RAVEN && MZ_HW_PoolKind (1, 1) == MZ_NAIL_RAVENSHOT,
		       "svc_nails groups 0 and 1: the ravens and the raven shot");
		Check (!MZ_HW_EffectGun (MZ_HW_PoolKind (0, 0)) && !MZ_HW_EffectGun (MZ_HW_PoolKind (0, 3)) &&
		       !MZ_HW_EffectGun (MZ_HW_PoolKind (0, 15)), "no other packed type is a shot");
		Check (!MZ_HW_GunMatches (MZ_NAIL_RAVEN, "models/ravenstf.mdl"),
		       "the tomed staff's ravens burst half a second out: not from the gun");
		Check (MZ_HW_GunMatches (MZ_PM_BLIZZARD, "models/icestaff.mdl") &&
		       !MZ_HW_GunMatches (MZ_PM_BLIZZARD, "models/spllbook.mdl") &&
		       MZ_HW_GunMatches (MZ_PM_MAGICMISSILE, "models/spllbook.mdl") &&
		       !MZ_HW_GunMatches (MZ_PM_MAGICMISSILE, "models/icestaff.mdl"),
		       "ball.mdl's two shots: the type and the gun agree");
		for (t = 0; t < 3; t++)
		{
			snprintf (what, sizeof(what), "pooled kind %d", pk[t] - MZ_HW_POOL (0));
			Check (MZ_HW_OncePerAttack (pk[t]), what);
			for (r = 0; r < 4; r++)
			{
				snprintf (what, sizeof(what), "own pooled %d, standing, rtt %.0f ms",
					  pk[t] - MZ_HW_POOL (0), rtts[r] * 1000);
				for (f = 0; f < 5; f++)
				{
					c = Pooled (pk[t], pg[t], 0.1 + rtts[r], rtts[r], fronts[f], 9.0f);
					Expect (MZ_Judge (&c), MZ_ACCEPT, what);
				}
				c = Pooled (pk[t], pg[t], 0.1 + rtts[r], rtts[r], 80.0f, MZ_HW_POOL_LATERAL - 1);
				Expect (MZ_Judge (&c), MZ_ACCEPT, what);
				c = Pooled (pk[t], pg[t], MZ_ATTACK_WINDOW - 0.01 + rtts[r], rtts[r], 80.0f, 9.0f);
				Expect (MZ_Judge (&c), MZ_ACCEPT, what);
				c = Pooled (pk[t], pg[t], MZ_ATTACK_WINDOW + 0.02 + rtts[r], rtts[r], 80.0f, 9.0f);
				Expect (MZ_Judge (&c), MZ_R_NOATTACK, what);
				c = Pooled (pk[t], pg[t], 0.1 + rtts[r], rtts[r], 80.0f, 9.0f);
				c.hw_enabled = 0;
				Expect (MZ_Judge (&c), MZ_R_HWOFF, what);
				for (sp = 0; sp < 3; sp++)
				for (dir = 0; dir < 2; dir++)
				{
					float	vel[3] = {0, 0, 0};

					vel[dir ? 1 : 0] = dir ? -speeds[sp] : speeds[sp];
					snprintf (what, sizeof(what), "own pooled %d, %s at %.0f u/s, rtt %.0f ms",
						  pk[t] - MZ_HW_POOL (0), dir ? "strafing" : "forward", speeds[sp], rtts[r] * 1000);
					Expect (MovingPooled (pk[t], pg[t], vel, rtts[r], 1), MZ_ACCEPT, what);
					if (speeds[sp] > 0)
					{
						snprintf (what, sizeof(what), "another player's pooled %d, %s at %.0f u/s, rtt %.0f ms",
							  pk[t] - MZ_HW_POOL (0), dir ? "strafing" : "forward", speeds[sp], rtts[r] * 1000);
						Check (MovingPooled (pk[t], pg[t], vel, rtts[r], 0) != MZ_ACCEPT, what);
					}
				}
				/* one per tap; a held button's each */
				snprintf (what, sizeof(what), "pooled %d: one per tap, rtt %.0f ms",
					  pk[t] - MZ_HW_POOL (0), rtts[r] * 1000);
				Check (Session (pk[t], rtts[r], 0.1, 0.03, one, 1, v) == 1, what);
				Check (Session (pk[t], rtts[r], 0.1, 0.03, two, 2, v) == 1, what);
				Expect (v[1], MZ_R_LATCHED, what);
				Check (Session (pk[t], rtts[r], 0.1, 0.03, same, 2, v) == 1, what);
				Check (Session (pk[t], rtts[r], 0.1, 2.0, stream, 4, v) == 4, what);
			}
			snprintf (what, sizeof(what), "pooled kind %d", pk[t] - MZ_HW_POOL (0));
			/* another player's: off our axis, too far out, or past someone */
			c = Pooled (pk[t], pg[t], 0.15, 0.05, 80.0f, MZ_HW_POOL_LATERAL + 2);
			Expect (MZ_Judge (&c), MZ_R_FAR, what);
			c = Pooled (pk[t], pg[t], 0.15, 0.05, MZ_HW_POOL_AHEAD + 10, 9.0f);
			Expect (MZ_Judge (&c), MZ_R_FAR, what);
			c = Pooled (pk[t], pg[t], 0.15, 0.05, 80.0f, 9.0f);
			c.other_dist = MZ_HW_POOL_BODY - 4;
			Expect (MZ_Judge (&c), MZ_R_THEIRS, what);
			c = Pooled (pk[t], pg[t], 0.15, 0.05, -5.0f, 9.0f);
			Expect (MZ_Judge (&c), MZ_R_BEHIND, what);
			/* the wrong weapon */
			c = Pooled (pk[t], pw[t], 0.15, 0.05, 80.0f, 9.0f);
			Expect (MZ_Judge (&c), MZ_R_WRONGGUN, what);
			/* a volley follows its first */
			Check (PoolGroup (pk[t], 3, 1) == 3 && PoolGroup (pk[t], 3, 0) == 0, what);
		}
		/* the pooled rules never reach a shot that is not pooled */
		c = Shot (MZ_CE_HW_XBOWSHOOT, "models/crossbow.mdl", 0.15, -1, 0.05);
		c.eye_dist = 40.0f;
		c.front = 38.0f;
		Expect (MZ_Judge (&c), MZ_ACCEPT, "a crossbow bolt 40 out: not held to the pooled axis");
		c.other_dist = MZ_HW_POOL_BODY + 10;
		Expect (MZ_Judge (&c), MZ_ACCEPT, "a crossbow bolt: the pooled body test does not apply");
		/* which new entries make one volley: the tomed magic missile's three
		 * in one update, the last a tick ahead */
		{
			const float	o[3] = {100, 0, 0}, newmis[3] = {150, 4, 0};
			const float	beside[3] = {100, MZ_HW_POOL_GROUP + 1, 0};

			Check (MZ_HW_PoolJoins (MZ_PM_MAGICMISSILE, 5.0, newmis, MZ_PM_MAGICMISSILE, 5.0, o),
			       "the volley's third missile, a tick ahead, joins");
			Check (!MZ_HW_PoolJoins (MZ_PM_MAGICMISSILE, 5.0, beside, MZ_PM_MAGICMISSILE, 5.0, o),
			       "another player's beside it does not");
			Check (!MZ_HW_PoolJoins (MZ_PM_MAGICMISSILE, 5.1, o, MZ_PM_MAGICMISSILE, 5.0, o),
			       "a later update starts a shot");
			Check (!MZ_HW_PoolJoins (MZ_PM_BLIZZARD, 5.0, o, MZ_PM_MAGICMISSILE, 5.0, o),
			       "another kind starts a shot");
			Check (!MZ_HW_TEntJoins (MZ_PM_MAGICMISSILE, 5.0, newmis, MZ_PM_MAGICMISSILE, 5.0, o),
			       "a temp-entity part 50 units off does not join");
		}
		/* the slide length: along the view it may run back to where the
		 * server flew it, across it no more than MZ_MAX_OFFSET */
		{
			const float	fwd[3] = {1, 0, 0}, none[3] = {0, 0, 0}, moved[3] = {0, 30, 0};
			const float	back[3] = {-180, -10, -12}, side[3] = {-150, 45, 0}, ahead[3] = {50, 0, 0};
			const float	toofar[3] = {-(MZ_HW_POOL_AHEAD + MZ_MAX_OFFSET + 5), 0, 0};
			const float	strafed[3] = {-100, 45, 0};

			Check (!MZ_HW_PoolOffsetTooLong (back, none, fwd), "180 back along the view: taken");
			Check (MZ_HW_PoolOffsetTooLong (side, none, fwd), "45 across: too long");
			Check (MZ_HW_PoolOffsetTooLong (ahead, none, fwd), "50 ahead of the shot: too long");
			Check (MZ_HW_PoolOffsetTooLong (toofar, none, fwd), "back past the pooled reach: too long");
			Check (!MZ_HW_PoolOffsetTooLong (strafed, moved, fwd), "45 across after strafing 30: taken");
			Check (MZ_OffsetTooLongShifted (back, none), "the plain check would refuse every pooled shot");
		}
		Check (MZ_HW_OffAxis (13, 5) == 12 && MZ_HW_OffAxis (5, 6) == 0, "MZ_HW_OffAxis");
		Check (MZ_HW_PoolSplits (MZ_NAIL_RAVENSHOT) && !MZ_HW_PoolSplits (MZ_PM_MAGICMISSILE) &&
		       !MZ_HW_PoolSplits (MZ_PM_BLIZZARD), "only the raven staff's shot splits in flight");
		Tracking ();
	}

	/* slice 4: the packet entities */
	{
		static const char *const entguns[NENT] = {"models/warhamer.mdl", "models/v_assgr.mdl",
							   "models/v_assgr.mdl", "models/ravenstf.mdl",
							   "models/scarabst.mdl"};
		static const char *const entwrong[NENT] = {"models/axe.mdl", "models/crossbow.mdl",
							    "models/scarabst.mdl", "models/spllbook.mdl",
							    "models/v_assgr.mdl"};
		static const double	flowns[4] = {0, 0.03, 0.07, 0.1};
		static const float	speeds[3] = {0, 150, 320};
		const double		one[1] = {0}, two[2] = {0, 0.05}, same[2] = {0, 0};
		const double		stream[4] = {0, 0.5, 1.0, 1.5};
		mz_verdict_t		v[4];
		int			e, f, sp, dir;

		/* the kinds by model, and the guns that fire them */
		Check (MZ_HW_EntKind ("models/hamthrow.mdl") == MZ_ENT_HAMMER &&
		       MZ_HW_EntKind ("models/assgren.mdl") == MZ_ENT_GRENADE &&
		       MZ_HW_EntKind ("models/birdmsl2.mdl") == MZ_ENT_SUPERRAVEN &&
		       MZ_HW_EntKind ("models/scrbpbdy.mdl") == MZ_ENT_SCARAB &&
		       MZ_HW_EntKind ("models/scrbpwng.mdl") == MZ_ENT_SCARABWINGS,
		       "the packet-entity shots by model");
		Check (!MZ_HW_EntKind ("models/warhamer.mdl") && !MZ_HW_EntKind ("models/assgren.md") &&
		       !MZ_HW_EntKind ("models/ball.mdl") && !MZ_HW_EntKind ("models/vindsht1.mdl") &&
		       !MZ_HW_EntKind (0), "no other model is a packet-entity shot");
		Check (!MZ_HW_EffectGun (MZ_ENT_SCARABWINGS), "no gun fires the scarab's wings on their own");
		Check (MZ_HW_GunMatches (MZ_ENT_SUPERRAVEN, "models/ravenstf.mdl") &&
		       !MZ_HW_GunMatches (MZ_ENT_HAMMER, "models/vorpal.mdl") &&
		       !MZ_HW_GunMatches (MZ_ENT_SCARAB, "models/crossbow.mdl"),
		       "the packet entities and their guns");
		for (e = 0; e < NENT; e++)
		{
			const float	still[3] = {0, 0, 0};

			snprintf (what, sizeof(what), "packet entity %d", entkinds[e] - MZ_HW_ENT (0));
			Check (MZ_HW_GunMatches (entkinds[e], entguns[e]) && !MZ_HW_GunMatches (entkinds[e], entwrong[e]), what);
			Check (MZ_HW_OncePerAttack (entkinds[e]), what);
			for (r = 0; r < 4; r++)
			{
				for (f = 0; f < 4; f++)
				{
					snprintf (what, sizeof(what), "own packet entity %d, standing, %.0f ms flown, rtt %.0f ms",
						  entkinds[e] - MZ_HW_ENT (0), flowns[f] * 1000, rtts[r] * 1000);
					Expect (MovingEnt (e, entguns[e], still, rtts[r], 0, flowns[f]), MZ_ACCEPT, what);
					snprintf (what, sizeof(what), "packet entity %d off another player a body ahead, %.0f ms flown",
						  entkinds[e] - MZ_HW_ENT (0), flowns[f] * 1000);
					Check (MovingEnt (e, entguns[e], still, rtts[r], 2, flowns[f]) != MZ_ACCEPT, what);
					snprintf (what, sizeof(what), "packet entity %d off another player a body aside, %.0f ms flown",
						  entkinds[e] - MZ_HW_ENT (0), flowns[f] * 1000);
					Check (MovingEnt (e, entguns[e], still, rtts[r], 3, flowns[f]) != MZ_ACCEPT, what);
					snprintf (what, sizeof(what), "packet entity %d, the wrong weapon", entkinds[e] - MZ_HW_ENT (0));
					Expect (MovingEnt (e, entwrong[e], still, rtts[r], 0, flowns[f]), MZ_R_WRONGGUN, what);
				}
				for (sp = 1; sp < 3; sp++)
				for (dir = 0; dir < 2; dir++)
				{
					float	vel[3] = {0, 0, 0};

					vel[dir ? 1 : 0] = dir ? -speeds[sp] : speeds[sp];
					snprintf (what, sizeof(what), "own packet entity %d, %s at %.0f u/s, rtt %.0f ms",
						  entkinds[e] - MZ_HW_ENT (0), dir ? "strafing" : "forward", speeds[sp], rtts[r] * 1000);
					Expect (MovingEnt (e, entguns[e], vel, rtts[r], 0, 0.05), MZ_ACCEPT, what);
					snprintf (what, sizeof(what), "another player's packet entity %d, %s at %.0f u/s, rtt %.0f ms",
						  entkinds[e] - MZ_HW_ENT (0), dir ? "strafing" : "forward", speeds[sp], rtts[r] * 1000);
					Check (MovingEnt (e, entguns[e], vel, rtts[r], 1, 0.05) != MZ_ACCEPT, what);
				}
				/* one per throw; a held button's each */
				snprintf (what, sizeof(what), "packet entity %d: one per tap, rtt %.0f ms",
					  entkinds[e] - MZ_HW_ENT (0), rtts[r] * 1000);
				Check (Session (entkinds[e], rtts[r], 0.1, 0.03, one, 1, v) == 1, what);
				Check (Session (entkinds[e], rtts[r], 0.1, 0.03, two, 2, v) == 1, what);
				Expect (v[1], MZ_R_LATCHED, what);
				Check (Session (entkinds[e], rtts[r], 0.1, 0.03, same, 2, v) == 1, what);
				Check (Session (entkinds[e], rtts[r], 0.1, 2.0, stream, 4, v) == 4, what);
				c = Pooled (entkinds[e], entguns[e], MZ_ATTACK_WINDOW + 0.02 + rtts[r], rtts[r], 40.0f, 6.0f);
				Expect (MZ_Judge (&c), MZ_R_NOATTACK, what);
				c = Pooled (entkinds[e], entguns[e], 0.1 + rtts[r], rtts[r], 40.0f, 6.0f);
				c.hw_enabled = 0;
				Expect (MZ_Judge (&c), MZ_R_HWOFF, what);
			}
		}
		/* the scarab's wings ride their ball, and no other */
		{
			const float	ball[3] = {112, 0, -6}, wings[3] = {109, 0, -1};
			const float	theirs[3] = {112, 40, -6};

			Check (MZ_HW_EntAttaches (MZ_ENT_SCARABWINGS, 5.0, wings, MZ_ENT_SCARAB, 5.0, ball),
			       "the wings ride their ball");
			Check (!MZ_HW_EntAttaches (MZ_ENT_SCARABWINGS, 5.0, wings, MZ_ENT_SCARAB, 5.0, theirs),
			       "not another player's ball beside it");
			Check (!MZ_HW_EntAttaches (MZ_ENT_SCARABWINGS, 5.1, wings, MZ_ENT_SCARAB, 5.0, ball),
			       "not a ball from another message");
			Check (!MZ_HW_EntAttaches (MZ_ENT_SCARABWINGS, 5.0, wings, MZ_ENT_GRENADE, 5.0, ball) &&
			       !MZ_HW_EntAttaches (MZ_ENT_SCARAB, 5.0, wings, MZ_ENT_SCARAB, 5.0, ball),
			       "nothing else rides a slide");
		}
	}

	if (failures)
	{
		printf ("%d failure(s)\n", failures);
		return 1;
	}
	printf ("ok\n");
	return 0;
}
'''


RUNTIME_PRELUDE = r"""
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include "cl_muzzle_math.h"
typedef int qboolean;
#define true 1
#define false 0
typedef float vec3_t[3];
#define H2W_INTEGRATED 1
#define VectorCopy(a, b) ((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorCompare(a, b) ((a)[0] == (b)[0] && (a)[1] == (b)[1] && (a)[2] == (b)[2])
#define VectorSubtract(a, b, c) ((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorMA(a, s, b, c) ((c)[0] = (a)[0] + (s) * (b)[0], (c)[1] = (a)[1] + (s) * (b)[1], (c)[2] = (a)[2] + (s) * (b)[2])
#define DotProduct(a, b) ((a)[0] * (b)[0] + (a)[1] * (b)[1] + (a)[2] * (b)[2])
static float VectorLength (const float *v) { return sqrtf (DotProduct (v, v)); }
static float VectorNormalize (float *v)
{
	float l = VectorLength (v);
	if (l) { v[0] /= l; v[1] /= l; v[2] /= l; }
	return l;
}
typedef struct qmodel_s { char name[64]; int numframes; } qmodel_t;
typedef struct {
	vec3_t origin, angles;
	qmodel_t *model;
	int frame, skinnum, drawflags, abslight, scale;
	unsigned char *colormap;
	/* what cl_hw.c's HWCL_CopyEntity writes */
	vec3_t msg_origins[2], msg_angles[2];
	double msgtime;
	qboolean forcelink;
	int effects;
	void *efrag;
	unsigned char *sourcecolormap, alpha;
	struct { unsigned char flags; vec3_t origin, angles; short modelindex;
		unsigned char frame, colormap, skin, effects, scale, drawflags, abslight, alpha; } baseline;
} entity_t;
#define CE_HW_XBOWSHOOT 71
#define CE_HW_DRILLA 73
#define MZ_MAX_SLIDES 64
#define MZ_MAXBOLTS 5
static struct { int integer; float value; } cl_muzzle = {1, 1}, cl_muzzle_hw = {1, 1},
	cl_muzzle_debug = {0, 0}, cl_muzzle_time = {0, 0.1f}, developer = {0, 0};
static struct { int demoseeking, demoplayback; } cls;
static struct {
	double time, mtime[2];
	qmodel_t *worldmodel;
	qmodel_t *model_precache[2048];
	int viewentity, maxclients, intermission, num_entities;
	struct { float health; } v;
	entity_t viewent;
	/* zero, right below Effects: a temp entity misread as effect -1 reads
	 * a velocity of nothing here, not whatever else lies there */
	float guard[64];
	struct { int type; union { struct { int bolts, turnedbolts, activebolts; vec3_t vel[5]; } Xbow;
		struct { vec3_t velocity; } Missile; } ef; } Effects[8];
} cl;
/* what MZ_Judge_Shot needs that is not a slide's */
static struct { int integer; float value; } chase_active, r_drawviewmodel = {1, 1},
	r_drawentities = {1, 1}, scr_viewsize = {100, 100};
static struct { vec3_t vieworg, viewangles; } r_refdef;
static vec3_t vec3_origin;
#define VectorAdd(a, b, c) ((c)[0] = (a)[0] + (b)[0], (c)[1] = (a)[1] + (b)[1], (c)[2] = (a)[2] + (b)[2])
typedef struct { struct { vec3_t velocity; } v; } edict_t;
#include <stddef.h>
/* what HWCL_UpdateTempEntities needs (cl_hw_tent_fx.inc) */
static double realtime = 50, host_frametime = 0.01;
static struct { unsigned char *colormap; } vid;
#define MAX_VISEDICTS 256
#define MLS_ABSLIGHT 7
static entity_t *cl_visedicts[MAX_VISEDICTS];
static int cl_numvisedicts;
#define HWCL_TENT_LINKED(ent) ((void)0)
static void Con_DPrintf (const char *fmt, ...) { (void) fmt; }
static int tent_empty = 1;	/* 0: every point is in a wall */
static qboolean HWCL_TEntEmpty (vec3_t p) { (void) p; return tent_empty; }
static entity_t fake_ents[8][5];
static int fake_parts[8];
static entity_t *CL_EffectMissileEntity (int idx, int part)
{
	return part < fake_parts[idx] ? &fake_ents[idx][part] : NULL;
}
static void Con_Printf (const char *fmt, ...) { (void) fmt; }
/* the pooled flyers: cl_hw_projectiles.inc's decoder reads this message,
 * and HWCL_LinkPackedProjectiles draws with these models */
#include <stdlib.h>
typedef unsigned char byte;
static byte wire[1024];
struct {
	int allowoverflow, overflowed;
	byte *data;
	int maxsize, cursize;
	const char *name;
} net_message = {0, 0, wire, sizeof(wire), 0, "muzzle"};
extern int msg_badread;
extern void MSG_BeginReading (void);
#define SCALE_TYPE_UNIFORM 0
#define SCALE_ORIGIN_CENTER 2
enum { pt_grav = 2 };
static qmodel_t ball_model = {"models/ball.mdl", 1}, star_model = {"models/newmmis.mdl", 1},
	raven_model = {"models/ravproj.mdl", 1}, ravenshot_model = {"models/vindsht1.mdl", 1};
#define MAX_QPATH 64
static const char hwcl_model_names[2048][MAX_QPATH] = {
	"", "models/ball.mdl", "models/newmmis.mdl", "models/ravproj.mdl", "models/vindsht1.mdl"
};
static int hwcl_model_count = 5;
static int hwcl_packed_models_dirty = true;
static int particles;
static vec3_t particle_at;
static void R_RunParticleEffect4 (vec3_t org, float radius, int color, int effect, int count)
{
	(void) radius; (void) color; (void) effect; (void) count;
	particles++;
	VectorCopy (org, particle_at);
}
"""

# After the slide types: the two cl_muzzle.c functions the slot code calls
# but this harness does not compile from the source.  MZ_GunPoint needs the
# renderer; MZ_Judge_Shot is MZ_Judge's (the fixture above), and here only
# records where it judged and takes the shot.
RUNTIME_STUBS = r"""
static void MZ_Free (mzslide_t *m);
static mzslide_t *MZ_VolleyLead (const mzslide_t *m);
/* the gun's tip, where the renderer would draw it */
static vec3_t gun_tip;
static const float stub_tip[3] = {30, 0, -10};
static qboolean MZ_GunPoint (const float *tip, vec3_t out)
{
	(void) tip;
	VectorCopy (gun_tip, out);
	return true;
}
/* the engine-bound pieces of the judge: HexenWorld, no local server, the
 * retail gun with one muzzle, nothing else near the shot, no wall */
static qboolean MZ_HW (void) { return true; }
static qboolean MZ_Local (void) { return false; }
static edict_t *MZ_ServerEdict (int num) { (void) num; return NULL; }
static qboolean MZ_OwnedByPlayer (int num) { (void) num; return false; }
static qboolean MZ_GunIsForeign (void) { return false; }
static qboolean MZ_WallBetween (vec3_t from, vec3_t to) { (void) from; (void) to; return false; }
static float MZ_OtherDist (const mzslide_t *self, const vec3_t org) { (void) self; (void) org; return -1; }
/* one other entity, when other_on: its centre's distance to the path */
static int other_on;
static vec3_t other_at;
static float MZ_OtherDistPath (const mzslide_t *self, const vec3_t org, const vec3_t to)
{
	(void) self;
	return other_on ? MZ_SegmentDist (org, to, other_at) : -1;
}
static void MZ_Attach (mzslide_t *m, const mzslide_t *parent, const char *why);
static qboolean MZ_Muzzle (const vec3_t org, vec3_t muzzle, int *which, const float **tip)
{
	(void) org;
	VectorCopy (gun_tip, muzzle);
	*which = 0;
	*tip = stub_tip;
	return true;
}
/* MZ_Judge_Shot itself is compiled from cl_muzzle.c as MZ_Judge_Shot_Real;
 * judge_real hands it every shot, else this stand-in records and takes it */
static void MZ_Judge_Shot_Real (mzslide_t *m, const vec3_t org);
static int judged, judge_accept = 1, judge_real;
static vec3_t judged_at;
static void MZ_Judge_Shot (mzslide_t *m, const vec3_t org)
{
	if (judge_real)
	{
		MZ_Judge_Shot_Real (m, org);
		return;
	}
	judged++;
	VectorCopy (org, judged_at);
	if (!judge_accept || (m->follower && !MZ_VolleyLead (m)))	/* MZ_R_NOLEAD */
	{
		MZ_Free (m);
		return;
	}
	m->state = MZ_SLIDING;
	m->tip = NULL;
	VectorCopy (org, m->seen);
	m->offset[0] = -5; m->offset[1] = 4; m->offset[2] = -3;
}
"""

# slice 4: what cl_hw.c's HWCL_CopyEntity and
# cl_muzzle.c's CL_Muzzle_BeginFrame and CL_Muzzle_Clear need, after the
# slide types. The engine archive projects packet poses; only the model
# lookup and player paint are stubbed here.
ENT_STUBS = r"""
#define MAX_EDICTS 64
#define BE_ON 1
static entity_t cl_entities[MAX_EDICTS];
extern void CL_Muzzle_Remember (int num, const qmodel_t *model, double now);
extern void CL_Muzzle_ResetHistory (void);
extern void CL_Muzzle_ResetClocks (void);
static qboolean HWCL_Active (void) { return true; }
static mzslide_t *MZ_Parent (int num) { (void) num; return NULL; }
static void R_RemoveEfrags (entity_t *ent) { ent->efrag = NULL; }
int Host_TryRemoveEfrags (entity_t *ent) { R_RemoveEfrags (ent); return 0; }
int Host_TryAddEfrags (entity_t *ent) { ent->efrag = ent; return 0; }
typedef struct { char skin[64]; int playerclass, topcolor, bottomcolor, translation_dirty; } hwcl_player_presentation_t;
static hwcl_player_presentation_t hwcl_player_presentation[32];
static void Host_Propagate (int status) { if (status) abort(); }
/* This replay runs before scoreboard allocation. No translation callback
 * may run until a scoreboard exists. */
int Host_TryPlayerSkin (int slot) { (void) slot; abort(); }
int Host_TryPacketPrint (const char *text) { (void) text; abort(); }
int Host_PacketError (int kind, const char *text) { (void) kind; (void) text; abort(); }
int q_snprintf (char *out, size_t size, const char *fmt, ...)
{
	(void) out; (void) size; (void) fmt; abort();
}
static qmodel_t *ent_models[2048];
"""
ENT_STUBS_2 = r"""
#define MAX_LIGHTSTYLES 64
typedef int lightstyle_t;
typedef struct sfx_s sfx_t;
typedef struct scoreboard_s scoreboard_t;
typedef struct ex_item_s ex_item_t;
typedef struct ex_inventory_page_s ex_inventory_page_t;
typedef struct client_frames2_s client_frames2_t;
#include "fields.h"
static scoreboard_t *scores;
const parse_fields_t H2_ParseFields = {
	.scores = &scores,
	.models = ent_models, .world = &cl.worldmodel,
	.stride = sizeof(entity_t),
	.offsets = {
		[0] = offsetof(entity_t, baseline), [1] = offsetof(entity_t, forcelink),
		[2] = offsetof(entity_t, msgtime), [3] = offsetof(entity_t, msg_origins),
		[4] = offsetof(entity_t, msg_angles), [7] = offsetof(entity_t, model),
		[5] = offsetof(entity_t, origin), [6] = offsetof(entity_t, angles),
		[8] = offsetof(entity_t, frame),
		[10] = offsetof(entity_t, colormap), [11] = offsetof(entity_t, sourcecolormap),
		[13] = offsetof(entity_t, effects), [14] = offsetof(entity_t, skinnum),
		[15] = offsetof(entity_t, scale), [16] = offsetof(entity_t, drawflags),
		[17] = offsetof(entity_t, abslight), [18] = offsetof(entity_t, alpha),
	}
};
#include "cl_parse_renderer.h"
const cl_parse_renderer_t H2_ParseRenderer = {
	.colors = &vid.colormap, .numframes = offsetof(qmodel_t, numframes)
};
extern int HWCL_TryProjectPacket (entity_t *ent, double msgtime,
		hwcl_player_presentation_t *player, int slot, const hwcl_entity_state_t *state,
		qboolean advance, qboolean *reset);
"""

RUNTIME_MAIN = r"""
static int failures;
static void Check (int ok, const char *what)
{
	if (!ok) { printf ("FAIL %s\n", what); failures++; }
}
static int Count (int idx)
{
	int i, n = 0;
	for (i = 0; i < MZ_MAX_SLIDES; i++)
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].effect == idx)
			n++;
	return n;
}
static mzslide_t *Slot (int idx, int bolt)
{
	int i;
	for (i = 0; i < MZ_MAX_SLIDES; i++)
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].effect == idx && mz_slides[i].bolt == bolt)
			return &mz_slides[i];
	return NULL;
}
static void Xbow (int idx, int bolts)
{
	cl.Effects[idx].type = CE_HW_XBOWSHOOT;
	cl.Effects[idx].ef.Xbow.bolts = bolts;
	cl.Effects[idx].ef.Xbow.turnedbolts = 0;
	cl.Effects[idx].ef.Xbow.activebolts = 31;
	fake_parts[idx] = bolts;
}
/* m slid last frame: drawn where the slide put it, real elsewhere */
static void Slid (mzslide_t *m)
{
	m->state = MZ_SLIDING;
	m->started = true;
	m->drawn_valid = true;
	m->real[0] = 100; m->real[1] = 0; m->real[2] = 0;
	m->drawn[0] = 95; m->drawn[1] = 4; m->drawn[2] = -3;
	VectorCopy (m->drawn, m->ent->origin);
	m->offset[0] = -5; m->offset[1] = 4; m->offset[2] = -3;
}
/* the temp entities */
static qmodel_t tent_model = {"models/axblade.mdl", 5}, world_model = {"maps/test.bsp", 1},
	axe_model = {"models/axe.mdl", 20};
static int trails;
static vec3_t trail_from, trail_to;
static void Trail (hwcl_explosion_t *ex)
{
	trails++;
	VectorCopy (ex->oldorg, trail_from);
	VectorCopy (ex->origin, trail_to);
}
static const vec3_t steal_mark = {7, 7, 7};
/* a think that, with the pool full, takes its own slot for a new flyer */
static void Steal (hwcl_explosion_t *ex)
{
	int slot = (int)(ex - hwcl_explosions);
	memset (ex, 0, sizeof(*ex));
	hwcl_explosion_gen[slot]++;
	ex->model = &tent_model;
	ex->startTime = cl.time;
	ex->endTime = cl.time + 5;
	VectorCopy (steal_mark, ex->origin);
}
extern hwcl_explosion_t *HWCL_AllocExplosionSlot (qmodel_t *model, double now);
static hwcl_explosion_t *Flyer (float x)
{
	hwcl_explosion_t *ex = HWCL_AllocExplosionSlot (&tent_model, cl.time);
	ex->origin[0] = x;
	ex->velocity[0] = 1000;
	ex->startTime = cl.time;
	ex->endTime = cl.time + 1;
	ex->frameFunc = Trail;
	ex->exflags = HWEX_COLLIDE;
	return ex;
}
static int SlotOf (const hwcl_explosion_t *ex) { return (int)(ex - hwcl_explosions); }
static void PublishFlyer (int type, hwcl_explosion_t *ex)
{
	int slot = SlotOf (ex);
	HWCL_TEntMuzzle (type, slot, hwcl_explosion_gen[slot], ex);
}
static mzslide_t *TSlot (int slot)
{
	int i;
	for (i = 0; i < MZ_MAX_SLIDES; i++)
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].tent == slot)
			return &mz_slides[i];
	return NULL;
}
static void TFrame (double dt)
{
	cl.time += dt;
	realtime += dt;
	host_frametime = dt;
	cl_numvisedicts = 0;
	HWCL_UpdateTempEntities ();
}
static int Near (const float *a, float x, float y, float z)
{
	return fabsf (a[0] - x) < 1e-3f && fabsf (a[1] - y) < 1e-3f && fabsf (a[2] - z) < 1e-3f;
}
static void TReset (void)
{
	memset (mz_slides, 0, sizeof(mz_slides));
	mz_count = 0;
	memset (hwcl_explosions, 0, sizeof(hwcl_explosions));
	mz_hw_tetype = -1;
	mz_hw_tetime = -1;
	cl.worldmodel = &world_model;
	cl_muzzle_hw.integer = 1;
	judge_accept = 1;
	tent_empty = 1;
	realtime += 1;
}
/* a temp entity of type te in ex, judged ours and sliding by the next frame */
static mzslide_t *Slide (hwcl_explosion_t *ex, int te)
{
	PublishFlyer (te, ex);
	CL_Muzzle_ApplyEffects ();
	return TSlot (SlotOf (ex));
}

static void TempEntities (void)
{
	hwcl_explosion_t	*ex, *tail, *other, *other_tail, *ice;
	mzslide_t		*m, *mt;
	entity_t		*ent;
	unsigned int		gen;
	int			slot;

	cl.time = 10;

	/* the gate */
	TReset ();
	cl_muzzle_hw.integer = 0;
	ex = Flyer (0);
	slot = SlotOf (ex);
	PublishFlyer (70, ex);
	Check (mz_count == 0, "cl_muzzle_hw 0: a temp entity makes no slide");
	TFrame (0.01);
	Check (Near (hwcl_explosion_ents[slot].origin, 10, 0, 0) && Near (ex->origin, 10, 0, 0),
	       "cl_muzzle_hw 0: drawn where it flies");

	/* create: one slide per part, on its own slot and allocation */
	TReset ();
	ex = Flyer (0);
	slot = SlotOf (ex);
	PublishFlyer (70, ex);
	m = TSlot (slot);
	Check (m && m->state == MZ_PENDING && m->tentgen == hwcl_explosion_gen[slot] &&
	       m->ent == &hwcl_explosion_ents[slot] && m->efftype == MZ_TE_AXE && !m->follower &&
	       m->seen[0] == 0 && m->vel[0] == 1000 && m->effect < 0,
	       "a temp-entity flyer: one pending slide on its explosion slot");
	tail = Flyer (0);
	PublishFlyer (70, tail);
	mt = TSlot (SlotOf (tail));
	Check (mt && mt->follower && mt->group == m->group, "the axe tail follows its blade");
	other = Flyer (300);
	PublishFlyer (70, other);
	other_tail = Flyer (305);
	PublishFlyer (70, other_tail);
	Check (TSlot (SlotOf (other)) && !TSlot (SlotOf (other))->follower &&
	       TSlot (SlotOf (other))->group != m->group,
	       "another player's blade in the same frame is a shot of its own");
	ice = Flyer (0);
	PublishFlyer (73, ice);
	Check (TSlot (SlotOf (ice)) && !TSlot (SlotOf (ice))->follower, "another type is a shot of its own");

	/* judged where the server put it, and slid by the update, not here */
	hwcl_explosion_ents[slot].origin[0] = 99;
	judged = 0;
	CL_Muzzle_ApplyEffects ();
	Check (judged == 5, "every pending temp entity judged");
	Check (m->state == MZ_SLIDING && !m->drawn_valid && hwcl_explosion_ents[slot].origin[0] == 99,
	       "CL_Muzzle_ApplyEffects leaves a temp entity's slide to HWCL_UpdateTempEntities");
	Check (MZ_VolleyLead (mt) == m, "a follower finds its own shot's lead");
	Check (MZ_VolleyLead (TSlot (SlotOf (other_tail))) == TSlot (SlotOf (other)),
	       "another shot's follower finds that shot's lead");
	Check (MZ_VolleyLead (m) == NULL, "a lead has no lead");

	/* a follower the pool put ahead of its lead is still judged after it */
	TReset ();
	ex = Flyer (0);
	tail = Flyer (0);
	PublishFlyer (70, ex);
	PublishFlyer (70, tail);
	{
		mzslide_t	swap = mz_slides[0];

		mz_slides[0] = mz_slides[1];
		mz_slides[1] = swap;
	}
	Check (mz_slides[0].follower && !mz_slides[1].follower, "the follower first in the pool");
	CL_Muzzle_ApplyEffects ();
	Check (mz_count == 2 && mz_slides[0].state == MZ_SLIDING && mz_slides[1].state == MZ_SLIDING,
	       "leads are judged before followers, wherever the pool put them");

	/* judged at the parse origin, not at its entity (the slot's last tenant) */
	TReset ();
	ex = Flyer (3);
	slot = SlotOf (ex);
	hwcl_explosion_ents[slot].origin[0] = 99;
	PublishFlyer (72, ex);
	CL_Muzzle_ApplyEffects ();
	Check (Near (judged_at, 3, 0, 0), "a temp entity is judged where the server put it");

	/* the slide: drawn from the gun, thinks there, real origin kept */
	TReset ();
	ex = Flyer (0);
	slot = SlotOf (ex);
	ent = &hwcl_explosion_ents[slot];
	m = Slide (ex, 70);
	trails = 0;
	TFrame (0.01);
	Check (m->state == MZ_SLIDING && Near (ent->origin, 5, 4, -3), "first frame: drawn at the gun");
	Check (Near (ex->origin, 10, 0, 0), "first frame: the flyer itself flies on from its real origin");
	Check (trails == 1 && Near (trail_from, 5, 4, -3) && Near (trail_to, 5, 4, -3),
	       "first frame: its think trails from the gun, not the eye");
	TFrame (0.05);
	Check (Near (ent->origin, 57.5f, 2, -1.5f) && Near (ex->origin, 60, 0, 0), "half way: half the offset");
	Check (Near (trail_from, 5, 4, -3) && Near (trail_to, 57.5f, 2, -1.5f),
	       "its trail runs from last frame's drawn origin to this one's");
	TFrame (0.06);
	Check (!TSlot (slot) && Near (ent->origin, 120, 0, 0) && Near (ex->origin, 120, 0, 0),
	       "done: the real flyer, and the slide is gone");
	Check (Near (trail_from, 57.5f, 2, -1.5f) && Near (trail_to, 120, 0, 0), "the last trail joins the real path");

	/* cl_muzzle_hw 0 mid-slide: the next frame draws the real flyer */
	TReset ();
	ex = Flyer (0);
	slot = SlotOf (ex);
	m = Slide (ex, 74);
	TFrame (0.01);
	Check (Near (hwcl_explosion_ents[slot].origin, 5, 4, -3), "sliding");
	cl_muzzle_hw.integer = 0;
	TFrame (0.01);
	Check (Near (hwcl_explosion_ents[slot].origin, 20, 0, 0) && Near (ex->origin, 20, 0, 0),
	       "turned off mid-slide: drawn on its real path, which it never left");
	cl_muzzle_hw.integer = 1;

	/* the flyer ends mid-slide (a wall, its time): the slide goes with it */
	TReset ();
	ex = Flyer (0);
	slot = SlotOf (ex);
	m = Slide (ex, 70);
	TFrame (0.01);
	tent_empty = 0;
	TFrame (0.01);
	Check (!ex->model && hwcl_explosion_ents[slot].model && MZ_Stale (m),
	       "a flyer that hit a wall: its slide is stale, whatever its entity still holds");
	tent_empty = 1;
	/* a freed slot reused by the next flyer */
	gen = hwcl_explosion_gen[slot];
	other = Flyer (0);
	Check (other == ex, "the freed slot is reused");
	PublishFlyer (73, other);
	Check (mz_count == 1 && TSlot (slot) && TSlot (slot)->tentgen == hwcl_explosion_gen[slot] &&
	       TSlot (slot)->tentgen != gen && TSlot (slot)->state == MZ_PENDING &&
	       TSlot (slot)->efftype == MZ_TE_ICESHOT,
	       "a reused slot: the old slide goes, the new flyer gets its own");

	/* a slot taken by something else, no flyer of ours: not slid */
	TReset ();
	ex = Flyer (0);
	slot = SlotOf (ex);
	m = Slide (ex, 70);
	TFrame (0.01);
	memset (ex, 0, sizeof(*ex));
	hwcl_explosion_gen[slot]++;
	ex->model = &tent_model;
	ex->origin[0] = 100;
	ex->startTime = cl.time;
	ex->endTime = cl.time + 1;
	Check (MZ_Stale (m), "a slot handed to another explosion: the slide is stale");
	TFrame (0.01);
	Check (Near (hwcl_explosion_ents[slot].origin, 100, 0, 0), "the slot's new tenant is drawn where it is");

	/* its own think hands its slot to a new flyer mid-slide */
	TReset ();
	ex = Flyer (0);
	slot = SlotOf (ex);
	m = Slide (ex, 70);
	TFrame (0.01);
	ex->frameFunc = Steal;
	TFrame (0.01);
	Check (Near (ex->origin, steal_mark[0], steal_mark[1], steal_mark[2]),
	       "the new tenant keeps its own origin, not the old flyer's");
	Check (MZ_Stale (m), "and the old slide is stale");

	/* the real judge: a temp entity brings its velocity, so it is never
	 * provisional, and its first frame is drawn at the gun */
	TReset ();
	judge_real = 1;
	memset (r_refdef.vieworg, 0, sizeof(vec3_t));
	memset (r_refdef.viewangles, 0, sizeof(vec3_t));
	gun_tip[0] = 8; gun_tip[1] = -4; gun_tip[2] = -6;
	cl.viewentity = 1;
	cl.maxclients = 32;
	cl.v.health = 100;
	cl.viewent.model = &axe_model;
	mz_attacktime = cl.time - 0.05;
	mz_hw_consumed = -1;
	ex = Flyer (10);
	slot = SlotOf (ex);
	PublishFlyer (70, ex);
	CL_Muzzle_ApplyEffects ();
	m = TSlot (slot);
	Check (m && m->state == MZ_SLIDING && !m->provisional && m->tip == stub_tip,
	       "the real judge takes our axe blade, motion known");
	TFrame (0.01);
	Check (m->state == MZ_SLIDING && m->started && Near (hwcl_explosion_ents[slot].origin, 8, -4, -6) &&
	       Near (ex->origin, 20, 0, 0), "judged, then its first frame is drawn at the gun");
	/* an unproven (provisional) slide is not drawn slid */
	TReset ();
	ex = Flyer (10);
	slot = SlotOf (ex);
	mz_attacktime = cl.time - 0.05;
	mz_hw_consumed = -1;
	PublishFlyer (70, ex);
	CL_Muzzle_ApplyEffects ();
	m = TSlot (slot);
	m->provisional = true;
	m->seen_mtime = cl.mtime[0];
	{
		vec3_t	org = {20, 0, 0}, old = {10, 0, 0}, real = {0, 0, 0};

		Check (!CL_Muzzle_HWTEntSlide (slot, hwcl_explosion_gen[slot], &hwcl_explosion_ents[slot],
					       org, old, real) && Near (org, 20, 0, 0) && Near (old, 10, 0, 0),
		       "an unproven slide reports not slid and leaves the origins alone");
	}
	judge_real = 0;

	/* rejected: nothing slides */
	TReset ();
	ex = Flyer (0);
	slot = SlotOf (ex);
	judge_accept = 0;
	PublishFlyer (70, ex);
	CL_Muzzle_ApplyEffects ();
	TFrame (0.01);
	Check (mz_count == 0 && Near (hwcl_explosion_ents[slot].origin, 10, 0, 0), "rejected: drawn where it flies");
}

/* the pooled flyers (slice 3), through cl_hw_projectiles.inc's decoder,
 * cl_hw.c's HWCL_LinkPackedProjectiles and cl_muzzle.c's tracker */
static qmodel_t spllbook_model = {"models/spllbook.mdl", 118}, icestaff_model = {"models/icestaff.mdl", 50},
	ravenstf_model = {"models/ravenstf.mdl", 17};
static void PutOrigin (byte *b, const float *o)
{
	int x = (int)(o[0] + 4096) >> 1, y = (int)(o[1] + 4096) >> 1, z = (int)(o[2] + 4096) >> 1;

	b[0] = x;
	b[1] = (x >> 8) | (y << 4);
	b[2] = y >> 4;
	b[3] = z;
	b[4] = (z >> 8) & 15;
}
/* svc_packmissile as hwsv writes it (sv_ents.c, SV_EmitMissileUpdate) */
static void SendMissiles (int n, const float (*o)[3], const int *type)
{
	int i;

	int wire_len = 0;
	wire[wire_len++] = n;
	for (i = 0; i < n; i++)
	{
		PutOrigin (&wire[wire_len], o[i]);
		wire[wire_len + 4] |= type[i] << 4;
		wire_len += 5;
	}
	net_message.cursize = wire_len;
	MSG_BeginReading ();
	HWCL_ReadPackedMissiles (hwcl_packed_missiles, &hwcl_num_packed_missiles);
}
/* svc_nails, overloaded for the ravens (SV_EmitRavenUpdate) */
static void SendNails (int n0, const float (*o0)[3], int n1, const float (*o1)[3])
{
	int i;

	int wire_len = 0;
	wire[wire_len++] = n0;
	for (i = 0; i < n0; i++, wire_len += 6)
	{
		PutOrigin (&wire[wire_len], o0[i]);
		wire[wire_len + 5] = 0;
	}
	wire[wire_len++] = n1;
	for (i = 0; i < n1; i++, wire_len += 6)
	{
		PutOrigin (&wire[wire_len], o1[i]);
		wire[wire_len + 5] = 0;
	}
	net_message.cursize = wire_len;
	MSG_BeginReading ();
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
}
static void Missile (float x, float y, float z, int type)
{
	float o[1][3];

	o[0][0] = x; o[0][1] = y; o[0][2] = z;
	SendMissiles (1, (const float (*)[3]) o, &type);
}
static void PLink (double dt)
{
	cl.time += dt;
	realtime += dt;
	host_frametime = dt;
	cl_numvisedicts = 0;
	HWCL_LinkPackedProjectiles ();
}
/* the nth entity drawn with model mod this frame */
static entity_t *Drawn (const qmodel_t *mod, int nth)
{
	int i;

	for (i = 0; i < cl_numvisedicts; i++)
		if (cl_visedicts[i]->model == mod && !nth--)
			return cl_visedicts[i];
	return NULL;
}
static int PoolSlides (mzstate_t state)
{
	int i, n = 0;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
		if (mz_slides[i].state == state && mz_slides[i].pool >= 0)
			n++;
	return n;
}
static mzslide_t *PoolSlide (int nth)
{
	int i;

	for (i = 0; i < MZ_MAX_SLIDES; i++)
		if (mz_slides[i].state != MZ_FREE && mz_slides[i].pool >= 0 && !nth--)
			return &mz_slides[i];
	return NULL;
}
static void PReset (qmodel_t *gun)
{
	memset (mz_slides, 0, sizeof(mz_slides));
	mz_count = 0;
	memset (mz_pool, 0, sizeof(mz_pool));
	mz_pool_n = 0;
	mz_hw_pmtype = -1;
	mz_hw_pmtime = -1;
	cl_muzzle_hw.integer = 1;
	judge_real = 1;
	other_on = 0;
	realtime += 1;
	cl.time += 1;
	cl.worldmodel = &world_model;
	cl.model_precache[1] = &ball_model;
	cl.model_precache[2] = &star_model;
	cl.model_precache[3] = &raven_model;
	cl.model_precache[4] = &ravenshot_model;
	memset (r_refdef.vieworg, 0, sizeof(vec3_t));
	memset (r_refdef.viewangles, 0, sizeof(vec3_t));
	gun_tip[0] = 8; gun_tip[1] = -4; gun_tip[2] = -6;
	cl.viewentity = 1;
	cl.maxclients = 32;
	cl.v.health = 100;
	cl.viewent.model = gun;
	mz_attacktime = cl.time - 0.05;
	mz_hw_consumed = -1;
}
/* our own magic missile, first seen two ticks out, judged and drawn at the gun */
static mzslide_t *OwnMissile (void)
{
	PReset (&spllbook_model);
	Msg ();
	Missile (80, -6, 4, 2);
	PLink (0.001);
	return PoolSlide (0);
}

static void PooledFlyers (void)
{
	mzslide_t	*m, *f;
	entity_t	*e;
	double		t0;
	int		k, i, seen, n;

	/* the gate: cvar 0 tracks and slides nothing, and draws the decoded pool */
	PReset (&spllbook_model);
	cl_muzzle_hw.integer = 0;
	Msg ();
	Missile (80, -6, 4, 2);
	PLink (0.001);
	e = Drawn (&star_model, 0);
	Check (mz_count == 0 && !mz_pool[0].live && e && Near (e->origin, 80, -6, 4),
	       "cl_muzzle_hw 0: no track, no slide, the missile drawn where it is");

	/* our own magic missile: judged on its first update, drawn at the gun */
	m = OwnMissile ();
	e = Drawn (&star_model, 0);
	Check (m && m->state == MZ_SLIDING && m->tip == stub_tip && !m->provisional && !m->follower &&
	       m->efftype == MZ_PM_MAGICMISSILE, "our own magic missile: a pooled slide, motion known");
	Check (e && Near (e->origin, 8, -4, -6), "its first frame drawn at the gun");
	if (!m)
		return; /* The failed slide check above has no track to follow. */
	k = m->pool;
	t0 = mz_pool[k].time;
	/* no new message: the same pool is not tracked again; half way */
	PLink (0.05);
	e = Drawn (&star_model, 0);
	Check (mz_pool[k].time == t0, "a frame with no new message tracks nothing");
	Check (e && Near (e->origin, 44, -5, -1), "half way: half the offset");
	/* the next message: the same missile, flying out, slides on */
	Msg ();
	Missile (130, -6, 4, 2);
	PLink (0.01);
	Check (m->state == MZ_SLIDING && m->pool == k && m->flown, "the next message: the same track, seen flying out");
	/* particles go where it is drawn */
	for (i = seen = 0; i < 60 && m->state == MZ_SLIDING; i++)
	{
		n = particles;
		PLink (0.0005);
		e = Drawn (&star_model, 0);
		if (particles != n && m->state == MZ_SLIDING)
		{
			seen++;
			Check (e && VectorCompare (particle_at, e->origin) && !Near (e->origin, 130, -6, 4),
			       "its particles where it is drawn, not where it is");
		}
	}
	Check (seen > 0, "a particle during the slide");
	PLink (0.05);
	e = Drawn (&star_model, 0);
	Check (PoolSlides (MZ_SLIDING) == 0 && e && Near (e->origin, 130, -6, 4), "done: the real missile");

	/* a missile that disappears frees its slide */
	m = OwnMissile ();
	Msg ();
	PLink (0.05);
	Check (m->state == MZ_SLIDING, "missing from one message: still sliding");
	Msg ();
	PLink (0.1);
	Check (mz_count == 0, "missing for longer: its track and slide are gone");

	/* not flying out along the view after all: dropped */
	m = OwnMissile ();
	Msg ();
	Missile (82, 60, 4, 2);
	PLink (0.03);
	e = Drawn (&star_model, 0);
	Check (mz_count == 0 && e && Near (e->origin, 82, 60, 4), "flying across the view: dropped, drawn where it is");

	/* another player's: off our axis, too far, or past someone */
	PReset (&spllbook_model);
	Msg ();
	Missile (80, 50, 4, 2);
	PLink (0.001);
	Check (mz_count == 0, "50 units off our view axis: not ours");
	PReset (&spllbook_model);
	Msg ();
	Missile (300, 0, 0, 2);
	PLink (0.001);
	Check (mz_count == 0, "300 out: not ours");
	PReset (&spllbook_model);
	other_on = 1;
	other_at[0] = 40; other_at[1] = -6; other_at[2] = -20;
	Msg ();
	Missile (80, -6, 4, 2);
	PLink (0.001);
	Check (mz_count == 0, "first seen past another player: theirs");

	/* ball.mdl: the type and the gun in hand */
	PReset (&icestaff_model);
	Msg ();
	Missile (80, -6, 4, 2);
	PLink (0.001);
	Check (mz_count == 0, "a magic missile with the ice staff in hand: not ours");
	PReset (&icestaff_model);
	Msg ();
	Missile (80, 0, 6, 1);
	PLink (0.001);
	e = Drawn (&ball_model, 0);
	m = PoolSlide (0);
	Check (m && m->state == MZ_SLIDING && m->efftype == MZ_PM_BLIZZARD && e && Near (e->origin, 8, -4, -6),
	       "the tomed ice staff's blizzard ball: ours, drawn at the gun");

	/* one per attack: a second off the same press is not ours, a new press's is */
	m = OwnMissile ();
	Msg ();
	Missile (94, -6, 4, 2);
	PLink (0.014);
	Msg ();
	{
		const float	o[2][3] = {{130, -6, 4}, {80, -6, 4}};
		const int	ty[2] = {2, 2};

		SendMissiles (2, o, ty);
	}
	PLink (0.036);
	Check (PoolSlides (MZ_SLIDING) == 1 && m->state == MZ_SLIDING && mz_pool[m->pool].org[0] == 130,
	       "a second missile off one press: not ours, and ours keeps its own track");
	/* the second one hits a wall; ours flies on */
	Msg ();
	Missile (180, -6, 4, 2);
	PLink (0.05);
	Msg ();
	Missile (230, -6, 4, 2);
	PLink (0.05);
	mz_attacktime = cl.time;
	Msg ();
	{
		const float	o[2][3] = {{280, -6, 4}, {80, -6, 4}};
		const int	ty[2] = {2, 2};

		SendMissiles (2, o, ty);
	}
	PLink (0.05);
	m = PoolSlide (0);
	Check (PoolSlides (MZ_SLIDING) == 1 && m && mz_pool[m->pool].org[0] == 80 && mz_pool[m->pool].isnew,
	       "a new press's missile is ours");

	/* the tomed volley: three in one message, the last a tick ahead */
	PReset (&spllbook_model);
	Msg ();
	{
		const float	o[3][3] = {{60, -6, 4}, {60, -6, 4}, {110, -4, 4}};
		const int	ty[3] = {2, 2, 2};

		SendMissiles (3, o, ty);
	}
	PLink (0.001);
	m = PoolSlide (0);
	Check (PoolSlides (MZ_SLIDING) == 3 && m && !m->follower && PoolSlide (1)->follower && PoolSlide (2)->follower &&
	       PoolSlide (1)->group == m->group && PoolSlide (2)->group == m->group,
	       "a tomed volley: three slides, the first leading");
	for (i = 0; i < 3; i++)
	{
		e = Drawn (&star_model, i);
		Check (e && Near (e->origin, 8, -4, -6), "each missile of the volley drawn at the gun");
	}
	/* the next message: one volley's missiles may match each other's
	 * entries, and none drops */
	Msg ();
	{
		const float	o[3][3] = {{74, -6, 4}, {74, -6, 4}, {124, -4, 4}};
		const int	ty[3] = {2, 2, 2};

		SendMissiles (3, o, ty);
	}
	PLink (0.014);
	Check (PoolSlides (MZ_SLIDING) == 3, "a volley's next message: all three slide on");

	/* another volley in the same message: its follower does not ride our
	 * lead, though it lies on our axis */
	PReset (&spllbook_model);
	Msg ();
	{
		const float	o[3][3] = {{40, -6, 4}, {150, 40, 4}, {150, 20, 4}};
		const int	ty[3] = {2, 2, 2};

		SendMissiles (3, o, ty);
	}
	PLink (0.001);
	Check (PoolSlides (MZ_SLIDING) == 1 && PoolSlide (0) && !PoolSlide (0)->follower,
	       "another volley's follower: its own lead was not taken, ours is not its");

	/* the raven staff's shot, and the two it splits into, which carry on
	 * its slide; a far magic missile in the same message, listed first */
	PReset (&ravenstf_model);
	Msg ();
	{
		const float	r[1][3] = {{60, 0, 0}};

		SendNails (0, r, 1, r);
	}
	PLink (0.001);
	m = PoolSlide (0);
	e = Drawn (&ravenshot_model, 0);
	Check (m && m->state == MZ_SLIDING && m->efftype == MZ_NAIL_RAVENSHOT && e && Near (e->origin, 8, -4, -6),
	       "our own raven shot: drawn at the gun");
	PLink (0.02);
	m->eyeshift[1] = 45;	/* fired from an eye 45 to the side of the camera now */
	Msg ();
	Missile (1000, 1000, 0, 2);
	{
		const float	r[3][3] = {{84, 0, 0}, {84, 0, 0}, {84, 0, 0}};

		SendNails (0, r, 3, r);
	}
	PLink (0.01);
	Check (PoolSlides (MZ_SLIDING) == 3, "the split: three shots, each sliding");
	for (i = 1; i < 3; i++)
	{
		f = PoolSlide (i);
		Check (f && f->follower && f->parent == (int)(m - mz_slides) && f->start == m->start &&
		       VectorCompare (f->offset, m->offset), "a split shot carries on its parent's slide");
		Check (f && VectorCompare (f->eyeshift, m->eyeshift) && f->eyeshift[1] == 45,
		       "a split shot's slide length held from its parent's firing eye");
	}
	for (i = 0; i < 3; i++)
	{
		e = Drawn (&ravenshot_model, i);
		Check (e && Near (e->origin, m->drawn[0], m->drawn[1], m->drawn[2]) && e->origin[0] < 84 - 1,
		       "the split shots drawn with their parent, on its slide");
	}
	e = Drawn (&star_model, 0);
	Check (e && Near (e->origin, 1000, 1000, 0), "the magic missile in the same message untouched");

	/* the tomed staff's ravens leave from a missile half a second out */
	PReset (&ravenstf_model);
	Msg ();
	{
		const float	r[1][3] = {{60, 0, 0}};

		SendNails (1, r, 0, r);
	}
	PLink (0.001);
	Check (mz_count == 0, "a raven (svc_nails group 0) is never slid");

	/* cvar off mid-slide */
	m = OwnMissile ();
	PLink (0.02);
	cl_muzzle_hw.integer = 0;
	PLink (0.01);
	e = Drawn (&star_model, 0);
	Check (e && Near (e->origin, 80, -6, 4), "cl_muzzle_hw 0 mid-slide: drawn where it is");

	/* the server's clock: each message timed by the command it answers */
	{
		const float	zero[3] = {0, 0, 0};
		double		sent;

		m = OwnMissile ();
		sent = realtime;
		MZ_HW_Record (mz_hw_ring, 1, sent, zero, zero);
		mz_hw_lastack = 1;
		Msg ();
		Missile (90, -6, 4, 2);
		PLink (0.001);
		MZ_HW_Record (mz_hw_ring, 2, sent + 0.05, zero, zero);
		mz_hw_lastack = 2;
		Msg ();
		Missile (140, -6, 4, 2);
		PLink (0.007);	/* bunched */
		Check (m->state == MZ_SLIDING && mz_pool[m->pool].vel[0] > 950 && mz_pool[m->pool].vel[0] < 1050,
		       "bunched messages: the speed on the server's clock");
		MZ_HW_Record (mz_hw_ring, 3, sent + 0.10, zero, zero);
		mz_hw_lastack = 3;
		Msg ();
		Missile (190, -6, 4, 2);
		PLink (0.15);	/* delayed */
		Check (mz_pool[m->pool].vel[0] > 950 && mz_pool[m->pool].vel[0] < 1050,
		       "a delayed message: the speed on the server's clock");
		mz_hw_lastack = 99;	/* not in the ring */
		Msg ();
		Missile (200, -6, 4, 2);
		PLink (0.01);
		Check (fabs (mz_pool[m->pool].time - (sent + 0.11)) < 1e-6,
		       "no ring entry: the clock runs on from the last, no jump");
		MZ_HW_RingClear (mz_hw_ring);
		mz_hw_lastack = -1;
	}

	/* a raven shot first seen on our sliding magic missile's path is not
	 * its split shot */
	m = OwnMissile ();
	Msg ();
	Missile (130, -6, 4, 2);
	{
		const float	r[1][3] = {{128, -6, 4}};

		SendNails (0, r, 1, r);
	}
	PLink (0.05);
	Check (m->state == MZ_SLIDING && PoolSlides (MZ_SLIDING) == 1,
	       "another kind on our path does not take our slide");

	/* another shot's missile comes alongside ours: its slide drops */
	m = OwnMissile ();
	Msg ();
	Missile (94, -6, 4, 2);
	PLink (0.014);
	Msg ();
	{
		const float	o[2][3] = {{130, -6, 4}, {118, 4, 4}};
		const int	ty[2] = {2, 2};

		SendMissiles (2, o, ty);
	}
	PLink (0.036);
	Check (m->state == MZ_SLIDING && PoolSlides (MZ_SLIDING) == 1 && mz_pool[m->pool].org[0] == 130,
	       "a missile beside ours, not ours");
	Msg ();
	{
		const float	o[2][3] = {{144, -6, 4}, {142, -4, 4}};
		const int	ty[2] = {2, 2};

		SendMissiles (2, o, ty);
	}
	PLink (0.014);
	Check (PoolSlides (MZ_SLIDING) == 0, "two shots' missiles that could have swapped: no slide rides either");
	judge_real = 0;
}

/* slice 4: the packet entities, through cl_hw.c's HWCL_CopyEntity,
 * cl_muzzle.c's hooks, CL_Muzzle_BeginFrame and slide,
 * and the real judge */
static qmodel_t hamthrow_model = {"models/hamthrow.mdl", 1}, assgren_model = {"models/assgren.mdl", 1},
	birdmsl2_model = {"models/birdmsl2.mdl", 1}, scrbpbdy_model = {"models/scrbpbdy.mdl", 1},
	scrbpwng_model = {"models/scrbpwng.mdl", 1}, flame_model = {"models/flame.mdl", 1},
	warhamer_model = {"models/warhamer.mdl", 71}, v_assgr_model = {"models/v_assgr.mdl", 19},
	scarabst_model = {"models/scarabst.mdl", 44}, crossbow_model = {"models/crossbow.mdl", 34};
enum { M_HAMMER = 1, M_GRENADE, M_RAVEN, M_BALL, M_WINGS, M_FLAME };
#define NSTATES 48
static hwcl_entity_state_t estates[NSTATES];
static vec3_t lastreal[NSTATES];
static int restore_bad, msgs_bad;
/* One client frame: cl.time on by dt; a server message when msg (the
 * states as they stand); HWCL_ApplyState's pass over them, the hand-over at
 * its end; then the relink: CL_Muzzle_BeginFrame, the lerp (to the latest
 * update), CL_Muzzle_Apply.  Each entity's origin must be back on last
 * frame's real one before the lerp, and its updates never touched. */
static void EFrame (double dt, int msg)
{
	int i;

	cl.time += dt;
	realtime += dt;
	if (msg)
	{
		cl.mtime[1] = cl.mtime[0];
		cl.mtime[0] = cl.time;
	}
	for (i = 33; i < NSTATES; i++)
	{
		if (estates[i].active)
			HWCL_CopyEntity (i, &estates[i], false, msg);
		else if (cl_entities[i].baseline.flags & BE_ON)
			HWCL_CopyEntity (i, NULL, false, msg);
	}
	cl.num_entities = NSTATES;
	CL_Muzzle_HWEntities ();
	CL_Muzzle_BeginFrame ();
	for (i = 33; i < NSTATES; i++)
	{
		entity_t	*ent = &cl_entities[i];
		vec3_t		oldorg;

		if (!ent->model)
			continue;
		if (!ent->forcelink && !VectorCompare (ent->origin, lastreal[i]))
			restore_bad++;
		VectorCopy (ent->origin, oldorg);
		VectorCopy (ent->msg_origins[0], ent->origin);
		VectorCopy (ent->origin, lastreal[i]);
		Check (CL_Muzzle_Apply (ent, oldorg), "a packet-entity slide is never kept undrawn");
		ent->forcelink = false;
		if (!VectorCompare (ent->msg_origins[0], estates[i].origin))
			msgs_bad++;
	}
}
static void EReset (qmodel_t *gun)
{
	CL_Muzzle_Clear ();
	memset (cl_entities, 0, sizeof(cl_entities));
	memset (estates, 0, sizeof(estates));
	ent_models[M_HAMMER] = &hamthrow_model;
	ent_models[M_GRENADE] = &assgren_model;
	ent_models[M_RAVEN] = &birdmsl2_model;
	ent_models[M_BALL] = &scrbpbdy_model;
	ent_models[M_WINGS] = &scrbpwng_model;
	ent_models[M_FLAME] = &flame_model;
	cl_muzzle_hw.integer = 1;
	judge_real = 1;
	other_on = 0;
	restore_bad = msgs_bad = 0;
	cl.time += 1;
	realtime += 1;
	cl.worldmodel = &world_model;
	memset (r_refdef.vieworg, 0, sizeof(vec3_t));
	memset (r_refdef.viewangles, 0, sizeof(vec3_t));
	gun_tip[0] = 8; gun_tip[1] = -4; gun_tip[2] = -6;
	cl.viewentity = 1;
	cl.maxclients = 32;
	cl.v.health = 100;
	cl.viewent.model = gun;
	mz_attacktime = cl.time - 0.05;
	mz_hw_consumed = -1;
}
static void Put (int n, int model, float x, float y, float z)
{
	estates[n].active = true;
	estates[n].modelindex = model;
	estates[n].origin[0] = x;
	estates[n].origin[1] = y;
	estates[n].origin[2] = z;
}
static mzslide_t *ESlide (int n)
{
	return MZ_Find (&cl_entities[n]);
}
/* our own grenade, first seen 40 out, judged and drawn at the gun */
static mzslide_t *OwnGrenade (void)
{
	EReset (&v_assgr_model);
	Put (40, M_GRENADE, 40, -8, -2);
	EFrame (0.01, 1);
	return ESlide (40);
}

static void PacketEntities (void)
{
	mzslide_t	*m, *w;
	hwcl_entity_state_t	pst;

	/* the gate: cvar 0 judges nothing, the entity drawn where it is */
	EReset (&v_assgr_model);
	cl_muzzle_hw.integer = 0;
	Put (40, M_GRENADE, 40, -8, -2);
	EFrame (0.01, 1);
	Check (mz_count == 0 && Near (cl_entities[40].origin, 40, -8, -2),
	       "cl_muzzle_hw 0: no slide, the grenade drawn where it is");

	/* our own grenade: judged for real, drawn at the gun, slid onto its path */
	m = OwnGrenade ();
	Check (m && m->state == MZ_SLIDING && m->hwent && m->tip == stub_tip && !m->provisional &&
	       m->efftype == MZ_ENT_GRENADE && m->num == 40,
	       "our own grenade: judged for real, a packet-entity slide, motion known");
	Check (Near (cl_entities[40].origin, 8, -4, -6), "its first frame drawn at the gun");
	EFrame (0.05, 0);
	Check (Near (cl_entities[40].origin, 24, -6, -4), "half way: half the offset");
	Put (40, M_GRENADE, 75, -8, 6);
	EFrame (0.01, 1);
	Check (m->state == MZ_SLIDING && m->flown, "the next update: flying out along the view, it slides on");
	EFrame (0.05, 0);
	Check (mz_count == 0 && Near (cl_entities[40].origin, 75, -8, 6), "done: the real grenade");
	Check (!restore_bad && !msgs_bad,
	       "every frame: the real origin back before the lerp, the updates never written");

	/* a cooked grenade first seen a tick out: judged off the view axis */
	EReset (&v_assgr_model);
	Put (40, M_GRENADE, 98, -8, 14);
	EFrame (0.01, 1);
	Check (ESlide (40) && ESlide (40)->state == MZ_SLIDING, "a cooked grenade first seen 98 out: ours");

	/* not flying out along the view after all: dropped, the real origin drawn */
	m = OwnGrenade ();
	Put (40, M_GRENADE, 40, 52, -2);
	EFrame (0.01, 1);
	Check (mz_count == 0 && Near (cl_entities[40].origin, 40, 52, -2) && !restore_bad,
	       "flying across the view: dropped, drawn where it is");

	/* another player's: off our axis, too far, or past someone */
	EReset (&v_assgr_model);
	Put (40, M_GRENADE, 40, 50, -2);
	EFrame (0.01, 1);
	Check (mz_count == 0, "a grenade 50 off our view axis: not ours");
	EReset (&v_assgr_model);
	Put (40, M_GRENADE, 300, -8, -2);
	EFrame (0.01, 1);
	Check (mz_count == 0, "a grenade 300 out: not ours");
	EReset (&v_assgr_model);
	other_on = 1;
	other_at[0] = 25; other_at[1] = 0; other_at[2] = -20;
	Put (40, M_GRENADE, 40, -8, -2);
	EFrame (0.01, 1);
	Check (mz_count == 0, "a grenade first seen past another player: theirs");

	/* the wrong weapon */
	EReset (&crossbow_model);
	Put (40, M_GRENADE, 40, -8, -2);
	EFrame (0.01, 1);
	Check (mz_count == 0, "a grenade with the crossbow in hand: not ours");

	/* one per press */
	OwnGrenade ();
	Put (41, M_GRENADE, 40, -8, -2);
	EFrame (0.01, 1);
	Check (ESlide (40) && !ESlide (41), "a second grenade off the same press: not ours");
	mz_attacktime = cl.time;
	Put (42, M_GRENADE, 40, -8, -2);
	EFrame (0.01, 1);
	Check (ESlide (42) && ESlide (42)->state == MZ_SLIDING, "a new press's grenade: ours");

	/* its number reused for another model mid-slide: the slide goes */
	m = OwnGrenade ();
	Put (40, M_FLAME, 60, 30, 0);
	EFrame (0.01, 1);
	Check (!ESlide (40) && mz_count == 0 && Near (cl_entities[40].origin, 60, 30, 0),
	       "its number reused for another model: the slide goes, the new entity drawn where it is");
	m = OwnGrenade ();
	Put (40, M_RAVEN, 40, -8, -2);
	EFrame (0.01, 1);
	Check (!ESlide (40) && Near (cl_entities[40].origin, 40, -8, -2),
	       "reused for another shot: the grenade's slide does not carry on, the new one judged as itself");

	/* removed mid-slide */
	m = OwnGrenade ();
	estates[40].active = false;
	EFrame (0.01, 1);
	Check (mz_count == 0 && !cl_entities[40].model, "removed mid-slide: its slide goes with it");

	/* cvar off mid-slide: the real origin back before the lerp */
	m = OwnGrenade ();
	cl_muzzle_hw.integer = 0;
	EFrame (0.01, 0);
	Check (mz_count == 0 && Near (cl_entities[40].origin, 40, -8, -2) && !restore_bad,
	       "turned off mid-slide: put back on its real origin, then drawn where it is");

	/* the other shots, each with its gun */
	EReset (&warhamer_model);
	Put (40, M_HAMMER, 2, 0, -6);
	EFrame (0.01, 1);
	m = ESlide (40);
	Check (m && m->state == MZ_SLIDING && m->efftype == MZ_ENT_HAMMER, "the thrown warhammer at its spawn: ours");
	EReset (&ravenstf_model);
	Put (40, M_RAVEN, 40, 0, -6);
	EFrame (0.01, 1);
	m = ESlide (40);
	Check (m && m->state == MZ_SLIDING && m->efftype == MZ_ENT_SUPERRAVEN, "the tomed raven staff's shot: ours");

	/* the scarab ball and its wings, the wings numbered first */
	EReset (&scarabst_model);
	Put (40, M_BALL, 42, 0, -6);
	Put (39, M_WINGS, 39, 0, -1);
	EFrame (0.01, 1);
	m = ESlide (40);
	w = ESlide (39);
	Check (m && m->state == MZ_SLIDING && m->efftype == MZ_ENT_SCARAB && w && w->state == MZ_SLIDING &&
	       w->parent == (int)(m - mz_slides) && Near (w->seen, 39, 0, -1),
	       "the scarab ball ours, its wings on its slide");
	Check (Near (cl_entities[40].origin, 8, -4, -6) && Near (cl_entities[39].origin, 5, -4, -1),
	       "the wings drawn where they sit on the ball");
	Put (40, M_BALL, 42, 60, -6);
	Put (39, M_WINGS, 39, 60, -1);
	EFrame (0.01, 1);
	Check (mz_count == 0 && Near (cl_entities[39].origin, 39, 60, -1) && Near (cl_entities[40].origin, 42, 60, -6),
	       "the ball not flying out: dropped, and its wings with it");
	/* strafing: the ball fired from an eye 45 to the side of the camera now.
	 * Its slide (-87, 45, -12) is 46.6 across the view, 12 once the eye's
	 * move is taken off: the ball slides, and its wings must with it */
	EReset (&scarabst_model);
	{
		const float	firing[3] = {0, -45, 0}, flat[3] = {0, 0, 0}, off[3] = {-87, 45, -12};
		const float	fwd[3] = {1, 0, 0}, none[3] = {0, 0, 0}, shift[3] = {0, 45, 0};

		Check (!MZ_HW_PoolOffsetTooLong (off, shift, fwd) && MZ_HW_PoolOffsetTooLong (off, none, fwd),
		       "the strafing ball's slide: taken with its eye shift, too long without");
		MZ_HW_Record (mz_hw_ring, 5, realtime, firing, flat);
		mz_hw_lastack = 5;
	}
	Put (40, M_BALL, 95, -49, 6);
	Put (39, M_WINGS, 92, -49, 11);
	EFrame (0.01, 1);
	m = ESlide (40);
	w = ESlide (39);
	Check (m && m->state == MZ_SLIDING && Near (m->eyeshift, 0, 45, 0) && w && w->state == MZ_SLIDING &&
	       VectorCompare (w->eyeshift, m->eyeshift),
	       "strafing: the wings take their ball's eye shift");
	Check (Near (cl_entities[40].origin, 8, -4, -6) && Near (cl_entities[39].origin, 5, -4, -1),
	       "strafing: the wings slide with their ball, where they sit on it");
	EReset (&scarabst_model);
	Put (41, M_WINGS, 39, 0, -1);
	EFrame (0.01, 1);
	Check (mz_count == 0, "wings with no ball: never slid");

	/* an entity removed between its hand-over and the judge: freed unjudged,
	 * its origin untouched */
	EReset (&v_assgr_model);
	Put (40, M_GRENADE, 40, -8, -2);
	HWCL_CopyEntity (40, &estates[40], false, true);
	HWCL_CopyEntity (40, NULL, false, true);
	CL_Muzzle_HWEntities ();
	Check (mz_count == 0 && !cl_entities[40].model && Near (cl_entities[40].origin, 0, 0, 0),
	       "removed before its judge: freed, never judged, its origin untouched");
	/* and one removed mid-slide is freed by the hand-over, not left to the relink */
	m = OwnGrenade ();
	m->flown = true;
	HWCL_CopyEntity (40, NULL, false, true);
	CL_Muzzle_HWEntities ();
	Check (mz_count == 0, "removed mid-slide: freed at once");
	EReset (&scarabst_model);
	Put (40, M_BALL, 42, 0, -6);
	Put (41, M_WINGS, 40, 40, -1);
	EFrame (0.01, 1);
	Check (ESlide (40) && !ESlide (41), "another ball's wings do not ride ours");

	/* nothing else: another model, a player's slot */
	EReset (&v_assgr_model);
	Put (40, M_FLAME, 40, -8, -2);
	EFrame (0.01, 1);
	Check (mz_count == 0, "a model no gun fires: never judged");
	EReset (&v_assgr_model);
	memset (&pst, 0, sizeof(pst));
	pst.active = true;
	pst.modelindex = M_GRENADE;
	pst.origin[0] = 40;
	pst.skinnum = 7;
	HWCL_CopyEntity (5, &pst, true, true);
	Check (cl_entities[5].skinnum == 7, "player paint before scoreboard allocation");
	CL_Muzzle_HWEntities ();
	Check (mz_count == 0, "a player's slot is never a shot");
	judge_real = 0;
}

static void CheckPackedPool (void)
{
	hwcl_packed_missile_t missiles[32] = {0};
	hwcl_packed_raven_t ravens[32] = {0};
	qmodel_t *mm[] = {&ball_model, &star_model}, *rm[] = {NULL, &ravenshot_model};
	mz_hwpooled_t out[65] = {0};
	vec3_t spin = {0};
	unsigned int handed = 0;
	out[0].type = out[64].type = -1;
	if (HWCL_PreparePackedFrame (spin, 0, 1, &handed, out, missiles, 0, mm, ravens, 0, rm) != 0 ||
		out[0].type != -1)
		exit (1);
	missiles[0].type = 1;
	missiles[31].type = 15;
	missiles[31].origin[2] = -10;
	ravens[31].model = 1;
	ravens[31].origin[0] = 12;
	if (HWCL_PreparePackedFrame (spin, 0, 2, &handed, out, missiles, 32, mm, ravens, 32, rm) != 64 ||
		out[0].nails || out[0].model != &ball_model || out[31].type != 15 ||
		out[31].model != &star_model || out[31].origin[2] != -10 ||
		!out[32].nails || out[32].model || out[63].type != 1 ||
		out[63].model != &ravenshot_model || out[63].origin[0] != 12 || out[64].type != -1)
		exit (1);
}

int main (void)
{
	mzslide_t	*a, *b, *f1, *f2;
	int		n, i;
	vec3_t		from, to;

	CheckPackedPool ();
	/* the gate */
	cl_muzzle_hw.integer = 0;
	Xbow (1, 3);
	CL_Muzzle_NewHWEffect (1);
	Check (mz_count == 0, "cl_muzzle_hw 0: no slide");
	cl_muzzle_hw.integer = 1;

	/* a volley: one slide per bolt, the first the lead */
	CL_Muzzle_NewHWEffect (1);
	Check (Count (1) == 3, "3 bolts, 3 slides");
	Check (Slot (1, 0) && !Slot (1, 0)->follower, "bolt 0 leads");
	Check (Slot (1, 1) && Slot (1, 1)->follower && Slot (1, 2) && Slot (1, 2)->follower,
	       "bolts 1 and 2 follow");
	for (i = 0; i < 3; i++)
		Check (Slot (1, i) && Slot (1, i)->ent == &fake_ents[1][i], "each slide on its bolt");

	/* the same slot started again: the old slides go */
	CL_Muzzle_NewHWEffect (1);
	Check (Count (1) == 3 && mz_count == 3, "a restarted effect replaces its slides");

	/* another volley's followers do not take this one's lead */
	Xbow (2, 3);
	CL_Muzzle_NewHWEffect (2);
	a = Slot (1, 0);
	a->state = MZ_SLIDING;
	f1 = Slot (1, 1);
	f2 = Slot (2, 1);
	Check (MZ_VolleyLead (f1) == a, "a follower finds its own lead");
	Check (MZ_VolleyLead (f2) == NULL, "another volley's lead is not this one's");
	Check (MZ_VolleyLead (a) == NULL, "a lead has no lead");

	/* the server moves a sliding bolt: its drawn origin goes back, it stops */
	b = Slot (1, 2);
	Slid (b);
	n = mz_count;
	CL_Muzzle_HWEffectMoved (1, b->ent);
	Check (fake_ents[1][2].origin[0] == 100 && fake_ents[1][2].origin[1] == 0,
	       "a moved bolt is put back on its real origin");
	Check (mz_count == n - 1 && !Slot (1, 2), "a moved bolt stops sliding");
	CL_Muzzle_HWEffectMoved (2, &fake_ents[1][1]);
	Check (Slot (1, 1) != NULL, "another effect's move leaves this one");

	/* the cvar off mid-slide: drawn origins go back */
	Slid (a);
	MZ_PutBackEffects ();
	Check (fake_ents[1][0].origin[0] == 100 && fake_ents[1][0].origin[2] == 0,
	       "turned off mid-slide, the effect is put back");

	/* the trail while it slides */
	Slid (a);
	a->start = 0;
	cl.time = 0.05;
	from[0] = 90; from[1] = from[2] = 0;
	to[0] = 100; to[1] = to[2] = 0;
	Check (CL_Muzzle_EffectTrail (a->ent, from, to) == 1, "a sliding bolt's trail moves");
	Check (from[0] == 95 && from[1] == 4 && to[0] < 100 && to[1] > 0,
	       "from last frame's drawn origin toward the drawn one now");
	Check (CL_Muzzle_EffectTrail (f2->ent, from, to) == -1, "a bolt not yet judged: no trail this frame");
	cl_muzzle_hw.integer = 0;
	from[0] = 1; to[0] = 2;
	Check (CL_Muzzle_EffectTrail (a->ent, from, to) == 0 && from[0] == 1 && to[0] == 2,
	       "cl_muzzle_hw 0: the trail as given");

	TempEntities ();
	PooledFlyers ();
	PacketEntities ();

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
"""

RUNTIME_FUNCS = ("MZ_Free", "MZ_FarFlyer", "MZ_Find", "MZ_Alloc", "MZ_Name", "MZ_Id", "MZ_Drop", "MZ_VolleyLead",
                 "MZ_Prove", "MZ_Slide",
                 "CL_Muzzle_NewHWEffect", "CL_Muzzle_HWEffectMoved", "CL_Muzzle_NewHWTEnt", "MZ_FindTEnt",
                 "CL_Muzzle_HWTEntSlide", "MZ_TEntLive", "MZ_Stale", "MZ_PutBackEffects",
                 "CL_Muzzle_EffectTrail", "CL_Muzzle_ApplyEffects",
                 "MZ_FindPool", "MZ_PoolParent", "MZ_NewPooled", "CL_Muzzle_HWPool", "CL_Muzzle_HWPoolSlide",
                 "CL_Muzzle_NewHWEntity", "MZ_EntParent", "MZ_DropWithChildren", "CL_Muzzle_HWEntities",
                 "CL_Muzzle_Apply", "MZ_HW_Reset", "CL_Muzzle_Clear", "CL_Muzzle_BeginFrame")
# cl_hw_tent_fx.inc's pool and per-frame update, which the temp-entity slides
# ride on. The Rust archive checks whether the allocation is still live.
TENT_FUNCS = ("HWCL_TEntMuzzle", "HWCL_UpdateTempEntities")
JUDGE_FUNCS = ("MZ_EffectVelocity", "MZ_Inheritor", "MZ_Attach", "MZ_PrintHW", "MZ_Judge_Shot")


def runtime_source(mz, fx, hw, mzh, proj):
    """cl_muzzle.c's slide types and slot functions, the explosion pool and
    update of cl_hw_tent_fx.inc, and cl_hw_projectiles.inc with cl_hw.c's
    HWCL_LinkPackedProjectiles, as the files have them."""
    m1 = re.search(r"^typedef enum\n\{\n\tMZ_FREE,.*?^\} mzstate_t;\n", mz, re.S | re.M)
    m2 = re.search(r"^typedef struct\n\{\n\tmzstate_t\tstate;.*?^\} mzslide_t;\n", mz, re.S | re.M)
    if not m1 or not m2:
        raise ValueError("mzstate_t / mzslide_t not found in cl_muzzle.c")
    t1 = re.search(r"^typedef struct hwcl_explosion_s hwcl_explosion_t;\n.*?^extern int HWCL_FinishExplosion \([^;]+;\n",
                   fx, re.S | re.M)
    if not t1:
        raise ValueError("hwcl_explosion_t and its pool not found in cl_hw_tent_fx.inc")
    t2 = re.search(r"^typedef struct\n\{\n\tvec3_t\t\torigin;\n\tint\t\tnails;.*?^\} mz_hwpooled_t;\n", mzh, re.S | re.M)
    t3 = re.search(r"^static unsigned int hwcl_packed_serial, hwcl_packed_handed;\n", hw, re.M)
    if not t2 or not t3:
        raise ValueError("mz_hwpooled_t (cl_muzzle.h) or hwcl_packed_serial (cl_hw.c) not found")
    out = "".join(re.findall(r"^#define (?:HWCL_MAX_EXPLOSIONS|HWEX_\w+)\b.*\n", fx, re.M))
    out += proj + t2.group(0) + t3.group(0)
    # Run the real per-message setup, including in serial mutations.
    message = function_body(hw, "HWCL_ParseServerMessage")
    setup, dispatch, _ = message.split("{\n", 1)[1].partition("Host_Propagate (HWCL_TryServerMessage")
    if not dispatch:
        raise ValueError("HW server message dispatch not found")
    out += "static void Msg (void)\n{\n" + setup + "}\n"
    out += "".join(re.findall(r"^extern int HWCL_(?:PreparePackedFrame|ProjectFlyers) \([^;]+;\n", hw, re.M))
    out += t1.group(0)
    out += m1.group(0) + m2.group(0)
    out += "static mzslide_t mz_slides[MZ_MAX_SLIDES];\nstatic int mz_count;\n"
    out += "".join(re.findall(r"^(?:static|extern)\s+(?:int|double|vec3_t)\s+mz_hw_\w+\b.*\n|^extern double mz_attacktime,.*\n",
                              mz, re.M))
    out += "".join(re.findall(r"^static\s+(?:int|double|mz_track_t|entity_t)\s+mz_pool\w*\b.*\n", mz, re.M))
    out += RUNTIME_STUBS
    out += ENT_STUBS + (ROOT / "engine/hexen2/cl_hw_entities.h").read_text() + ENT_STUBS_2
    out += "extern qboolean HWCL_TEntLive (int slot, unsigned int gen);\n"
    out += "extern unsigned int hwcl_explosion_gen[HWCL_MAX_EXPLOSIONS];\n"
    out += "extern hwcl_explosion_t hwcl_explosions[HWCL_MAX_EXPLOSIONS];\n"
    out += "static void MZ_Judge_Shot (mzslide_t *m, const vec3_t org);\n"
    for fn in RUNTIME_FUNCS:
        out += function_body(mz, fn) + "\n"
    for fn in TENT_FUNCS:
        out += function_body(fx, fn) + "\n"
    # the judge, for real, with only its engine-bound callees stubbed
    for fn in JUDGE_FUNCS:
        body = function_body(mz, fn)
        if fn == "MZ_Judge_Shot":
            body = body.replace("MZ_Judge_Shot (", "MZ_Judge_Shot_Real (", 1)
        out += body + "\n"
    out += re.search(r"^extern void HWCL_ResolvePackedModels \([^;]+;\n", hw, re.M).group(0)
    for fn in ("HWCL_PackedModels", "HWCL_PrepareFlyer", "HWCL_LinkPackedProjectiles", "HWCL_CopyEntity"):
        out += function_body(hw, fn) + "\n"
    return out


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def first_statement(body):
    """The first line of a function body after its declarations."""
    lines = body.split("\n")
    lines = lines[lines.index("{") + 1:]
    for ln in lines:
        s = ln.strip()
        if not s:
            continue
        # a declaration: a type then names, no parenthesis call, ends in ;
        if re.match(r"^(?:const\s+)?(?:int|float|double|qboolean|entity_t|mzslide_t|vec3_t)\b[^()]*;$", s) \
                or re.match(r"^(?:const\s+)?\w+\s+\*?\w+(?:\[\w+\])?(?:,\s*\*?\w+(?:\[\w+\])?)*;$", s):
            continue
        return s
    return ""


HW_ENTRIES = ("CL_Muzzle_NewHWEffect", "CL_Muzzle_HWEffectMoved",
              "CL_Muzzle_EffectTrail", "CL_Muzzle_NewHWTEnt", "CL_Muzzle_HWTEntSlide",
              "CL_Muzzle_HWPool", "CL_Muzzle_HWPoolSlide", "CL_Muzzle_NewHWEntity", "CL_Muzzle_HWEntities")

# scripts/hw_tent_test.c checks each flyer's actual hand-overs, including
# multipart shots and the signed-speed lightning ball.
TE_SLID = ("BLOODRAIN", "AXE", "PURIFY2_MISSILE", "SWORD_SHOT", "ICESHOT", "METEOR",
           "LIGHTNINGBALL", "MEGAMETEOR", "ACID_BALL_FLY", "ACID_BLOB_FLY")


def source_checks(s):
    errs = []
    mz, ef, cm, hw = s["muzzle"], s["effect"], s["clmain"], s["clhw"]
    try:
        if 'cl_muzzle_hw: CvarC = CvarC::new(c"cl_muzzle_hw", c"0", CVAR_ARCHIVE);' not in s["init"]:
            errs.append("cl_muzzle_hw must be off by default and archived")
        init = s["init"].split("unsafe fn init() {", 1)[-1].split("\n}", 1)[0]
        if "Cvar_RegisterVariable(&raw mut cl_muzzle_hw);" not in init:
            errs.append("client init must register cl_muzzle_hw")
        for fn in HW_ENTRIES:
            first = first_statement(function_body(mz, fn))
            if not first.startswith("if (!cl_muzzle_hw.integer"):
                errs.append("%s must return at once with cl_muzzle_hw 0 (first statement is %r)" % (fn, first))
        bf = function_body(mz, "CL_Muzzle_BeginFrame")
        if "if (HWCL_Active () && !cl_muzzle_hw.integer)" not in bf or "CL_Muzzle_Clear ();" not in bf:
            errs.append("CL_Muzzle_BeginFrame must clear everything in HexenWorld with cl_muzzle_hw 0")
        if "!MZ_HW ()" not in function_body(mz, "MZ_Local"):
            errs.append("MZ_Local must be false in HexenWorld")
        judge = function_body(mz, "MZ_Judge_Shot")
        for need in ("c.hexenworld = true;", "c.hw_enabled = cl_muzzle_hw.integer != 0;",
                     "MZ_HW_GunMatches (m->efftype, cl.viewent.model->name)",
                     "MZ_HW_AttackFresh (mz_attacktime, mz_hw_consumed, cl.time)",
                     "c.rtt = mz_hw_rtt;", "c.efftype = m->efftype;", "c.lead_accepted = m->follower && MZ_VolleyLead (m) != NULL;",
                     "if (c.hexenworld && !c.follower)\n\t\tmz_hw_consumed = mz_attacktime;"):
            if need not in judge:
                errs.append("MZ_Judge_Shot lacks %r" % need)
        for need in ("CL_Muzzle_FiringEye (&eye, &angles);",
                     "MZ_ShotFromEye (org, eye, angles, &c.eye_dist, &c.front, d);",
                     "VectorSubtract (r_refdef.vieworg, eye, m->eyeshift);",
                     "MZ_AngleVectors (angles, fwd, right, up);",
                     "c.has_point = MZ_Muzzle (aim, muzzle, &which, &tip);",
                     "MZ_OffsetTooLongShifted (m->offset, m->eyeshift)"):
            if need not in judge:
                errs.append("MZ_Judge_Shot must judge from the firing eye: lacks %r" % need)
        if "MZ_OffsetTooLong (" in mz or mz.count("MZ_OffsetTooLongShifted (") != 3:
            errs.append("every slide length check must allow for the eye shift (MZ_OffsetTooLongShifted)")
        bfr = function_body(mz, "CL_Muzzle_BeginFrame")
        if "\t\tMZ_PutBackEffects ();\n\t\tCL_Muzzle_Clear ();" not in bfr:
            errs.append("CL_Muzzle_BeginFrame must put the drawn effects back before clearing")
        if ef.count("CL_Muzzle_EffectTrail(ent, &mut old, &mut end) >= 0") != 1:
            errs.append("cl_effect.rs: the drill trail and bone ball particles must follow the slide")
        if "MZ_HW_Reset ();" not in function_body(mz, "CL_Muzzle_Clear"):
            errs.append("CL_Muzzle_Clear must reset the HexenWorld state")
        if "_ if cl.effects[idx as usize].kind == 40 =>" not in ef or "CL_Muzzle_NewEffect(idx, &raw mut EFFECT_ENTITIES[slot as usize]);" not in ef:
            errs.append("only single-player bone shards use the local effect hook")
        if "_ if hw != 0 => CL_Muzzle_NewHWEffect(idx)," not in ef:
            errs.append("cl_effect.rs: begin_effect must hand a started HexenWorld effect to CL_Muzzle_NewHWEffect")
        if ef.count("CL_Muzzle_HWEffectMoved(idx, ent);") != 3:
            errs.append("cl_effect.rs: turns, drill and bolt updates must each drop a slide the server moves")
        hwb = cm[cm.index("if unsafe { HWCL_Active() } != 0 {"):cm.index("advance_time()?")]
        if "crate::cl_muzzle::acknowledge(HWCL_IncomingAcknowledged(), crate::cl_init::cl_muzzle_hw.integer != 0, crate::host_state::realtime);" not in hwb:
            errs.append("CL_ReadFromServer must report the HexenWorld ack to cl_muzzle")
        if not re.search(r"invoke\(CL_UpdateEffects\)\?;\s+invoke\(CL_Muzzle_ApplyEffects\)\?;", cm):
            errs.append("CL_ReadFromServer's HexenWorld branch must run CL_Muzzle_ApplyEffects after CL_UpdateEffects")
        send = function_body(s["hostvm"], "Host_TryHWMove")
        if not re.search(r"CL_Muzzle_HWSent \(HWCL_OutgoingSequence \(\)\);\s+HWCL_SendCmd \(", send):
            errs.append("CL_SendCmd must stamp the outgoing sequence just before HWCL_SendCmd")
        if "return hwcl_netchan.outgoing_sequence;" not in function_body(hw, "HWCL_OutgoingSequence") \
                or "return hwcl_netchan.incoming_acknowledged;" not in function_body(hw, "HWCL_IncomingAcknowledged"):
            errs.append("cl_hw.c's netchan accessors must return the netchan's own sequence numbers")
        # slice 2: the temp entities
        te, mth = s["tent"], s["math"]
        hwte = dict((k, int(v)) for k, v in re.findall(r"\bHWTE_(\w+) = (\d+)", te))
        mzte = dict((k, int(v)) for k, v in re.findall(r"#define MZ_TE_(\w+)\s+MZ_HW_TENT \((\d+)\)", mth))
        if set(mzte) != set(TE_SLID):
            errs.append("cl_muzzle_math.h must name exactly the slid temp entities %s, has %s"
                        % (sorted(TE_SLID), sorted(mzte)))
        for k, v in mzte.items():
            if hwte.get(k) != v:
                errs.append("MZ_TE_%s is %d but cl_hw_tent.inc's HWTE_%s is %r" % (k, v, k, hwte.get(k)))
        # hw_tent_test.c exercises muzzle isolation for every fixed type at runtime.
        if '#include "cl_muzzle.h"' not in hw:
            errs.append("cl_hw.c must include cl_muzzle.h for the temp-entity hooks")
        # slice 3: the pooled flyers
        link = function_body(hw, "HWCL_LinkPackedProjectiles")
        if not 0 <= link.find("CL_Muzzle_HWPool (pooled, n);") < link.find("HWCL_ProjectFlyers ("):
            errs.append("HWCL_LinkPackedProjectiles must hand the pool to cl_muzzle.c before drawing any of it")
        if "MZ_HW_Reset" in mz and "memset (mz_pool, 0, sizeof(mz_pool));" not in function_body(mz, "MZ_HW_Reset"):
            errs.append("MZ_HW_Reset must clear the pooled tracks")
        if mz.count("MZ_HW_PoolOffsetTooLong (") != 3 or mz.count("MZ_FarFlyer (m) ? MZ_HW_PoolOffsetTooLong (") != 3:
            errs.append("every slide length check must use MZ_HW_PoolOffsetTooLong for a pooled flyer or packet entity")
        # slice 4: the packet entities
        cp = function_body(hw, "HWCL_CopyEntity")
        if not cp.endswith("\tif (reset && !player)\n\t\tCL_Muzzle_NewHWEntity (entitynum);\n}\n"):
            errs.append("HWCL_CopyEntity must end by handing a new or re-modelled non-player slot to CL_Muzzle_NewHWEntity")
        ap = function_body(hw, "HWCL_ApplyState")
        if not ap.endswith("\tcl.num_entities = cursor.highest + 1;\n\t/* the new packet entities judged, with the whole message in */\n"
                           "\tCL_Muzzle_HWEntities ();\n}\n"):
            errs.append("HWCL_ApplyState must end with CL_Muzzle_HWEntities, every entity copied")
    except ValueError as e:
        errs.append(str(e))
    return errs


CAMERA = r"""
#define MZ_HW_RING		64

typedef struct
{
	int	seq;		/* netchan outgoing sequence; < 0 empty */
	double	time;		/* realtime it went out */
	float	eye[3];		/* the camera then */
	float	angles[3];
} mz_hwsent_t;

void MZ_HW_RingClear (mz_hwsent_t *ring);
void MZ_HW_Record (mz_hwsent_t *ring, int seq, double time, const float eye[3], const float angles[3]);
const mz_hwsent_t *MZ_HW_Sent (const mz_hwsent_t *ring, int seq);
const mz_hwsent_t *MZ_HW_FiringEye (const mz_hwsent_t *ring, int ack);
extern mz_hwsent_t mz_hw_ring[MZ_HW_RING];
extern int mz_hw_lastack;
void CL_Muzzle_FiringEye(const float **eye, const float **angles);
double CL_Muzzle_PoolClock(double now);
void CL_Muzzle_ResetClocks(void);
static float packet_origin[3], packet_angles[3];
float *const V_ViewOrigin = packet_origin, *const V_ViewAngles = packet_angles;
int packet_enabled;
double packet_now;
void CL_Muzzle_HWSent(int sequence);
"""

def run_fixture(cc, s, td):
    inc = Path(td) / "inc"
    inc.mkdir(exist_ok=True)
    (inc / "cl_muzzle_math.h").write_text(s["math"])
    c = Path(td) / "t.c"
    exe = Path(td) / "t"
    c.write_text(CAMERA + HARNESS)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-I", str(inc), "-o", str(exe), str(c), str(Path(td) / "muzzle.o"), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return r.stdout[-3000:]
    return None


def engine_archive(td, parse_src):
    base = (ROOT / FILES["parse"]).read_text()
    if parse_src == base:
        archive = Path(td) / "release/libengine_rs.a"
        if not archive.exists():
            subprocess.run(["cargo", "build", "--manifest-path", str(ROOT / "engine/rust/Cargo.toml"),
                            "--offline", "--release", "--features", "cl_entities_hw,cl_hw_serverdata",
                            "--target-dir", td], check=True)
        return archive, None
    root = Path(td) / "mut_engine"
    rust = root / "rust"
    src = rust / "src"
    if not src.exists():
        src.mkdir(parents=True)
        (root / "hexenworld").symlink_to(ROOT / "engine/hexenworld")
        for item in (ROOT / "engine/rust").iterdir():
            if item.name not in ("src", "target"):
                (rust / item.name).symlink_to(item)
        for item in (ROOT / "engine/rust/src").iterdir():
            if item.name != "cl_parse_h2.rs":
                (src / item.name).symlink_to(item)
    dest = src / "cl_parse_h2.rs"
    target = Path(td) / "mut_target"
    archive = target / "release/libengine_rs.a"
    if not archive.exists() or not dest.exists() or dest.read_text() != parse_src:
        dest.write_text(parse_src)
        r = subprocess.run(["cargo", "build", "--manifest-path", str(rust / "Cargo.toml"),
                            "--offline", "--release", "--features", "cl_entities_hw,cl_hw_serverdata",
                            "--target-dir", str(target)], capture_output=True, text=True)
        if r.returncode:
            return None, "does not build against the harness:\n" + r.stderr[-3000:]
    return archive, None


def run_runtime(cc, s, td):
    """cl_muzzle.c's own slot code, compiled against stubs."""
    try:
        body = runtime_source(s["muzzle"], s["tentfx"], s["clhw"], s["muzzleh"], s["proj"])
    except ValueError as e:
        return str(e)
    inc = Path(td) / "inc"
    inc.mkdir(exist_ok=True)
    (inc / "cl_muzzle_math.h").write_text(s["math"])
    (inc / "fields.h").write_text((ROOT / "engine/rust/cl_parse_h2/tests/fields.h").read_text())
    (inc / "cl_parse_renderer.h").write_text((ROOT / "engine/hexen2/cl_parse_renderer.h").read_text())
    c = Path(td) / "r.c"
    exe = Path(td) / "r"
    c.write_text(CAMERA + RUNTIME_PRELUDE + body + RUNTIME_MAIN)
    # Use the production packet baseline, pooled projectile and pose helpers.
    archive, err = engine_archive(td, s["parse"])
    if err:
        return err
    gc = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-I", str(inc), "-o", str(exe), str(c), str(Path(td) / "muzzle.o"),
                        str(archive), gc, "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return "runtime: " + r.stdout[-3000:]
    return None


def check(cc, s, td):
    errs = source_checks(s)
    if errs:
        return "\n".join(errs)
    # Only the Rust mutants change this object. Rebuild after them too.
    source = Path(td) / "muzzle.rs"
    if not source.exists() or source.read_text() != s["ring"]:
        source.write_text(s["ring"])
        # Link the same slot history as production, sized for ENT_STUBS.
        size = re.search(r"#define MAX_EDICTS (\d+)", ENT_STUBS)[1]
        layout = "mod server_client_h2 { pub mod map { pub const MAX_EDICTS: i32 = " + size + "; } }\n"
        layout += "mod cl_storage { pub struct Client { pub time: f64 } #[allow(non_upper_case_globals)] pub static mut cl: Client = Client { time: 0.0 }; }\n"
        layout += 'mod host_state { extern "C" { #[link_name="packet_now"] pub static mut realtime: f64; } }\n'
        layout += 'mod cl_init { #[repr(C)] pub struct Cvar { pub integer:i32 } extern "C" { #[link_name="packet_enabled"] pub static cl_muzzle_hw:Cvar; } }\n'
        layout += '#[no_mangle] pub unsafe extern "C" fn acknowledge(ack:i32, enabled:bool, now:f64) { engine::acknowledge(ack,enabled,now); }\n'
        subprocess.run(["rustc", "--cfg=test", "--edition=2021", "--crate-type=lib", "--emit=obj", '--cfg=feature="cl_hw_serverdata"',
                        "-O", "-Cpanic=abort", "-o", str(Path(td) / "muzzle.o"), "-"],
                       input=layout + "mod engine {\n" + s["ring"] + "\n}",
                       text=True, check=True)
    return run_fixture(cc, s, td) or run_runtime(cc, s, td)


# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("loosen the window: a 2 s round-trip clamp", "math",
     "#define MZ_HW_MAX_RTT\t\t0.5\n", "#define MZ_HW_MAX_RTT\t\t2.0\n", 1),
    ("the window ignores the round trip", "math",
     "\treturn MZ_ATTACK_WINDOW + MZ_HW_Rtt (rtt);\n", "\treturn MZ_ATTACK_WINDOW + 0 * rtt;\n", 1),
    ("drop the eye-distance test", "math",
     "\tif (c->eye_dist > MZ_EYE_RANGE)\n\t\treturn MZ_R_FAR;\n", "", 1),
    ("drop the nearer-entity test", "math",
     "\tif (c->other_dist >= 0 && c->other_dist < c->eye_dist)\n\t\treturn MZ_R_THEIRS;\n", "", 1),
    ("drop the once-per-attack latch", "math",
     "\t\telse if (!c->attack_fresh && MZ_HW_OncePerAttack (c->efftype))\n",
     "\t\telse if (0 && !c->attack_fresh && MZ_HW_OncePerAttack (c->efftype))\n", 1),
    ("the latch ignores the weapon (the bone shard spray is latched)", "math",
     "\t\telse if (!c->attack_fresh && MZ_HW_OncePerAttack (c->efftype))\n",
     "\t\telse if (!c->attack_fresh)\n", 1),
    ("the bone shards spell fires once per attack", "math",
     "\treturn efftype == MZ_CE_HW_XBOWSHOOT || efftype == MZ_CE_HW_DRILLA ||\n",
     "\treturn efftype == MZ_CE_BONESHARD || efftype == MZ_CE_HW_XBOWSHOOT || efftype == MZ_CE_HW_DRILLA ||\n", 1),
    ("the crossbow fires a volley per frame", "math",
     "\treturn efftype == MZ_CE_HW_XBOWSHOOT || efftype == MZ_CE_HW_DRILLA ||\n",
     "\treturn efftype == MZ_CE_HW_DRILLA ||\n", 1),
    ("flip the cvar gate", "math",
     "\tif (c->hexenworld && !c->hw_enabled)\n", "\tif (c->hexenworld && c->hw_enabled)\n", 1),
    ("drop the cvar gate", "math",
     "\tif (c->hexenworld && !c->hw_enabled)\n", "\tif (0 && c->hexenworld && !c->hw_enabled)\n", 1),
    ("drop the weapon pairing", "math",
     "\tif (c->hexenworld && !c->gun_matches)\n", "\tif (0 && c->hexenworld && !c->gun_matches)\n", 1),
    ("the crossbow fires from the spellbook", "math",
     '\t\treturn "models/crossbow.mdl";\n', '\t\treturn "models/spllbook.mdl";\n', 1),
    ("a name prefix pairs", "math",
     "\treturn !*a && !*b;\n", "\treturn !*a;\n", 1),
    ("turned bolts slide", "math",
     "\t\treturn ((1 << bolts) - 1) & ~turnedbolts & activebolts;\n",
     "\t\treturn ((1 << bolts) - 1) & ~(turnedbolts & 0) & activebolts;\n", 1),
    ("stopped bolts slide", "math",
     "\t\treturn ((1 << bolts) - 1) & ~turnedbolts & activebolts;\n",
     "\t\treturn ((1 << bolts) - 1) & ~turnedbolts & (activebolts | 31);\n", 1),
    ("any bolt count is a volley", "math",
     "\t\tif (bolts != 3 && bolts != 5)\n\t\t\treturn 0;\n", "", 1),
    ("followers slide without their lead", "math",
     "\t\t\tif (!c->lead_accepted)\n", "\t\t\tif (0 && !c->lead_accepted)\n", 1),
    ("followers are latched like leads", "math",
     "\t\tif (c->follower)\n\t\t{\n", "\t\tif (c->follower && c->attack_fresh)\n\t\t{\n", 1),
    ("a HexenWorld demo is let off the attack", "math",
     "\tif ((!c->demo || c->hexenworld) && !attacked)\n", "\tif (!c->demo && !attacked)\n", 1),
    ("the owner rules run in HexenWorld", "math",
     "\tif (c->local && !c->hexenworld)\n", "\tif (c->local)\n", 1),
    ("the HexenWorld checks leak into single player", "math",
     "\tif (c->hexenworld)\n\t{\n\t\tif (c->follower)", "\tif (1)\n\t{\n\t\tif (c->follower)", 1),
    ("single player's window stretches with a round trip", "math",
     "\tdouble\twindow = c->hexenworld ? MZ_HW_Window (c->rtt) : MZ_ATTACK_WINDOW;\n",
     "\tdouble\twindow = MZ_HW_Window (c->rtt);\n", 1),
    ("a taken time from before a clock restart blocks", "math",
     "\tif (consumed > now)\n", "\tif (consumed > now + 1e9)\n", 1),
    ("the round trip ignores new samples", "ring",
     "estimate + 0.125 * (sample - estimate)", "estimate", 1),
    ("negative round trips count", "ring",
     "if sample < 0.0 {", "if false {", 1),
    ("acknowledge while disabled", "ring", "!enabled || ack ==", "ack ==", 1),
    ("duplicate ack biases RTT", "ring", "!enabled || ack == *last", "!enabled", 1),
    # wiring
    ("cl_muzzle_hw on by default", "init",
     'c"cl_muzzle_hw", c"0", CVAR_ARCHIVE', 'c"cl_muzzle_hw", c"1", CVAR_ARCHIVE', 1),
    ("cl_muzzle_hw not registered", "init",
     "    Cvar_RegisterVariable(&raw mut cl_muzzle_hw);\n", "", 1),
    ("CL_Muzzle_NewHWEffect runs with the cvar 0", "muzzle",
     "\tif (!cl_muzzle_hw.integer)\n\t\treturn;\n\ttype = cl.Effects[idx].type;\n",
     "\ttype = cl.Effects[idx].type;\n", 1),
    ("CL_Muzzle_HWSent records with the cvar 0", "ring",
     "if unsafe { crate::cl_init::cl_muzzle_hw.integer } == 0 {", "if false {", 1),
    ("the packet stores the origin instead of angles", "ring",
     "        V_ViewAngles,", "        V_ViewOrigin,", 1),
    # the audit's runtime mutants, cl_muzzle.c
    ("the cvar-off put-back restores nothing", "muzzle",
     "\t\t    m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))\n\t\t\tVectorCopy (m->real, m->ent->origin);\n\t}\n}",
     "\t\t    m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))\n\t\t\t(void) m;\n\t}\n}", 1),
    ("BeginFrame's cvar-off branch skips the put-back", "muzzle",
     "\t\tMZ_PutBackEffects ();\n", "", 1),
    ("a restarted effect keeps its old slides", "muzzle",
     "\t\tif (m->effect == idx || k < n)\n", "\t\tif (0)\n", 1),
    ("a follower takes any volley's lead", "muzzle",
     "((l->effect >= 0 && l->effect == m->effect) ||", "((l->effect >= 0) ||", 1),
    ("a moved slide is not dropped", "muzzle",
     "\t\tif (m->state == MZ_SLIDING)\n\t\t\tMZ_Drop (m, \"the server moved it\");\n\t\telse\n\t\t\tMZ_Free (m);\n",
     "\t\tcontinue;\n", 1),
    ("every bolt leads", "muzzle",
     "\t\tm->follower = k > 0;\n", "\t\tm->follower = 0;\n", 1),
    ("a slide not yet judged trails from the eye", "muzzle",
     "\tif (m->state == MZ_PENDING)\n\t\treturn -1;\n", "", 1),
    ("the HexenWorld shot is judged from the camera now", "muzzle",
     "\t\tCL_Muzzle_FiringEye (&eye, &angles);\n", "", 1),
    # the firing eye, cl_muzzle.rs
    ("the firing eye ignores the ack (the camera now)", "ring",
     "MZ_HW_Sent(ring, ack - age)", "MZ_HW_Sent(ring, ack + 1 - age)", 1),
    ("the firing eye is the oldest acknowledged", "ring",
     "for age in 0..RING as i32 {", "for age in (0..RING as i32).rev() {", 1),
    ("an exact sequence matches any slot", "ring",
     "seq >= 0 && unsafe { (*slot).seq } == seq", "seq >= 0", 1),
    ("the slide length counts the eye shift", "math",
     "\t\trest[i] = offset[i] - eyeshift[i];\n\treturn MZ_OffsetTooLong (rest);\n",
     "\t\trest[i] = offset[i] + 0 * eyeshift[i];\n\treturn MZ_OffsetTooLong (rest);\n", 1),
    ("the trail ignores the weight", "math",
     "\t\tto[i] += weight * offset[i];\n", "\t\tto[i] += 0 * weight + offset[i];\n", 1),
    ("the trail ignores last frame's drawn origin", "math",
     "\t\tif (drawn_valid)\n\t\t\tfrom[i] = drawn[i];\n", "\t\tif (drawn_valid && 0)\n\t\t\tfrom[i] = drawn[i];\n", 1),
    ("the HexenWorld clear is gone", "muzzle",
     "\tif (HWCL_Active () && !cl_muzzle_hw.integer)\n", "\tif (0)\n", 1),
    ("the latch is never taken", "muzzle",
     "\tif (c.hexenworld && !c.follower)\n\t\tmz_hw_consumed = mz_attacktime;\n", "", 1),
    ("MZ_Local true in HexenWorld", "muzzle",
     " && !MZ_HW ();\n", ";\n", 1),
    ("the single-player bone shard hook runs on shrapnel", "effect",
     "_ if cl.effects[idx as usize].kind == 40 =>",
     "_ if cl.effects[idx as usize].kind == 41 =>", 1),
    ("no HexenWorld effect hook", "effect",
     "_ if hw != 0 => CL_Muzzle_NewHWEffect(idx),", "", 1),
    ("no slide in the HexenWorld frame", "clmain",
     "        invoke(CL_Muzzle_ApplyEffects)?;\n", "", 1),
    ("no ack fed in", "clmain",
     "                crate::cl_muzzle::acknowledge(HWCL_IncomingAcknowledged(), crate::cl_init::cl_muzzle_hw.integer != 0, crate::host_state::realtime);\n", "", 1),
    # slice 2: the temp-entity flyers, cl_muzzle_math.h
    ("the axe blade pairs with the vorpal sword", "math",
     '\tcase MZ_TE_AXE:\n\t\treturn "models/axe.mdl";\n', '\tcase MZ_TE_AXE:\n\t\treturn "models/vorpal.mdl";\n', 1),
    ("the meteors pair with the ice staff", "math",
     '\tcase MZ_TE_MEGAMETEOR:\n\t\treturn "models/meteor.mdl";\n',
     '\tcase MZ_TE_MEGAMETEOR:\n\t\treturn "models/icestaff.mdl";\n', 1),
    ("the acid orbs pair with the blood rain's hand", "math",
     '\tcase MZ_TE_ACID_BLOB_FLY:\n\t\treturn "models/sucwp2.mdl";\n',
     '\tcase MZ_TE_ACID_BLOB_FLY:\n\t\treturn "models/sucwp1.mdl";\n', 1),
    ("the lightning ball pairs with no gun", "math",
     '\tcase MZ_TE_LIGHTNINGBALL:\n\t\treturn "models/sucwp4.mdl";\n', "", 1),
    ("the ice shard pairs with the scarab staff (CE 73's gun)", "math",
     '\tcase MZ_TE_ICESHOT:\n\t\treturn "models/icestaff.mdl";\n',
     '\tcase MZ_TE_ICESHOT:\n\t\treturn "models/scarabst.mdl";\n', 1),
    ("drop the latch for the temp entities", "math",
     "\t       (efftype > MZ_HW_TENT (0) && MZ_HW_EffectGun (efftype));\n",
     "\t       (0 && MZ_HW_EffectGun (efftype));\n", 1),
    ("a temp-entity part of another type joins the shot", "math",
     "\tif (efftype != lasttype || time != lasttime)\n", "\tif ((efftype != lasttype && 0) || time != lasttime)\n", 1),
    ("a temp-entity part of a later frame joins the shot", "math",
     "\tif (efftype != lasttype || time != lasttime)\n", "\tif (efftype != lasttype || (time != lasttime && 0))\n", 1),
    ("a temp-entity part anywhere joins the shot", "math",
     "\treturn d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= range * range;\n",
     "\treturn d[0] * 0 + 1 + 0 * range;\n", 1),
    # slice 2, cl_muzzle.c
    ("a temp-entity follower takes any shot's lead", "muzzle",
     "(l->tent >= 0 && m->tent >= 0 && l->group == m->group)", "(l->tent >= 0 && m->tent >= 0)", 1),
    ("a temp-entity part never follows", "muzzle",
     "\tm->follower = follower;\n", "\tm->follower = 0;\n", 1),
    ("skip the update-drop: a retired flyer's slide lives on", "muzzle",
     "\tif (m->tent >= 0)\n\t\treturn !MZ_TEntLive (m);\n", "", 1),
    ("wrong slot reuse: the slide ignores the allocation", "muzzle",
     " &&\n\t\t    mz_slides[i].tentgen == gen)\n", " &&\n\t\t    (mz_slides[i].tentgen == gen || 1))\n", 1),
    ("a reused slot keeps the old flyer's slide", "muzzle",
     "\t\tif (m->state != MZ_FREE && (m->tent == slot || m->ent == ent))\n",
     "\t\tif (m->state != MZ_FREE && 0)\n", 1),
    ("a temp entity judged at its entity, not where the server put it", "muzzle",
     "m->tent >= 0 ? m->seen : m->ent->origin", "m->ent->origin", 1),
    ("CL_Muzzle_ApplyEffects slides a temp entity too", "muzzle",
     "\t\t\telse if (pass == 2 && m->state == MZ_SLIDING && m->tent < 0)\n",
     "\t\t\telse if (pass == 2 && m->state == MZ_SLIDING)\n", 1),
    ("followers judged in pool order, before their lead", "muzzle",
     " && m->state == MZ_PENDING && m->follower == (pass == 1))\n", " && m->state == MZ_PENDING && pass == 0)\n", 1),
    ("a temp entity's motion is not known: every TE slide provisional", "muzzle",
     "\telse if (m->effect >= 0 || m->tent >= 0)\n", "\telse if (m->effect >= 0)\n", 1),
    ("a temp entity's velocity read from the effect table", "muzzle",
     "\tif (m->tent >= 0)\n\t\treturn m->vel;\n", "", 1),
    ("a temp entity's velocity is not kept", "muzzle",
     "\tVectorCopy (velocity, m->vel);\n", "\t(void) velocity;\n", 1),
    ("an unproven slide is drawn as slid", "muzzle",
     "\tif (!MZ_Slide (m, oldorg))\n\t\treturn false;", "\tif (!MZ_Slide (m, oldorg) && 0)\n\t\treturn false;", 1),
    ("CL_Muzzle_NewHWTEnt runs with the cvar 0", "muzzle",
     "\tif (!cl_muzzle_hw.integer)\n\t\treturn;\n\tefftype = MZ_HW_TENT (type);\n",
     "\tefftype = MZ_HW_TENT (type);\n", 1),
    # slice 2, cl_hw.c and cl_hw_tent_fx.inc
    ("muzzle slide checks the next allocation", "muzzle",
     "\treturn HWCL_TEntLive (m->tent, m->tentgen);\n",
     "\treturn HWCL_TEntLive (m->tent, m->tentgen + 1);\n", 1),
    ("skip the restore: the flyer flies on from where it was drawn", "tentfx",
     "slid ? slide_origin : NULL", "(slid && 0) ? slide_origin : NULL", 1),
    ("the restore writes into the slot's new tenant", "tentfx",
     "HWCL_FinishExplosion (i, gen,", "HWCL_FinishExplosion (i, hwcl_explosion_gen[i],", 1),
    ("the entity drawn at the real origin", "tentfx",
     "\t\tHWCL_TENT_LINKED (ent);", "\t\tVectorCopy (ex->origin, ent->origin);\n\t\tHWCL_TENT_LINKED (ent);", 1),
    ("no slide in the temp-entity update", "tentfx",
     "\t\tslid = CL_Muzzle_HWTEntSlide (", "\t\tslid = 0 && CL_Muzzle_HWTEntSlide (", 1),
    ("the think trails from the real origin", "tentfx",
     "\t\tslid = CL_Muzzle_HWTEntSlide (i, gen, &hwcl_explosion_ents[i],\n\t\t\t\tex->origin, ex->oldorg, slide_origin);\n"
     "\t\tif (ex->frameFunc)\n\t\t\tex->frameFunc (ex);\n",
     "\t\tif (ex->frameFunc)\n\t\t\tex->frameFunc (ex);\n"
     "\t\tslid = CL_Muzzle_HWTEntSlide (i, gen, &hwcl_explosion_ents[i],\n\t\t\t\tex->origin, ex->oldorg, slide_origin);\n", 1),
    ("the hand-over passes the wrong allocation", "tentfx",
     "\tCL_Muzzle_NewHWTEnt (type, slot, gen,", "\tCL_Muzzle_NewHWTEnt (type, slot, gen + 1,", 1),
    # slice 3: the pooled flyers, cl_muzzle_math.h
    ("flip the type guess: type 1 the magic missile", "math",
     "\treturn MZ_HW_POOL (type & 15);\n", "\treturn MZ_HW_POOL (type == 1 ? 2 : type == 2 ? 1 : type & 15);\n", 1),
    ("the blizzard ball pairs with the spellbook", "math",
     '\tcase MZ_PM_BLIZZARD:\n\t\treturn "models/icestaff.mdl";\n', '\tcase MZ_PM_BLIZZARD:\n\t\treturn "models/spllbook.mdl";\n', 1),
    ("the ravens pair with the raven staff", "math",
     "\tcase MZ_NAIL_RAVENSHOT:\n", "\tcase MZ_NAIL_RAVEN:\n\tcase MZ_NAIL_RAVENSHOT:\n", 1),
    ("the nails groups swapped", "math",
     "\t\treturn MZ_HW_POOL (16 + (type & 1));\n", "\t\treturn MZ_HW_POOL (17 - (type & 1));\n", 1),
    ("drop the continuity check: no gate along the path", "math",
     "\tif (along < -MZ_HW_POOL_SLACK ||\n\t    along > MZ_HW_POOL_MAXSPEED * (float)(dtm + MZ_HW_POOL_TIC) + MZ_HW_POOL_SLACK)\n\t\treturn -1.0f;\n",
     "", 1),
    ("drop the continuity check: no gate across the path", "math",
     "\t\tif (side2 > side * side)\n\t\t\treturn -1.0f;\n", "\t\tif (side2 > side * side && 0)\n\t\t\treturn -1.0f;\n", 1),
    ("drop the continuity check: a new track takes anything", "math",
     "\t\treturn dist2 > reach * reach ? -1.0f : (float)sqrt (dist2);\n", "\t\treturn (float)sqrt (dist2) + 0 * reach;\n", 1),
    ("swap on crossing: the prediction ignores the velocity", "math",
     "\t\terr[i] = d[i] - t->vel[i] * (float)dtm;\n", "\t\terr[i] = d[i];\n", 1),
    ("kinds mix in the matching", "math",
     "\t\t\t\tif (assign[i] >= 0 || kinds[i] != tracks[k].kind)\n", "\t\t\t\tif (assign[i] >= 0 || (kinds[i] != tracks[k].kind && 0))\n", 1),
    ("skip free: a missing track lives on", "math",
     "\t\tif (tracks[k].live && ((tracks[k].misses && !(now - tracks[k].time <= MZ_HW_POOL_LOST)) ||\n",
     "\t\tif (tracks[k].live && ((0 && !(now - tracks[k].time <= MZ_HW_POOL_LOST)) ||\n", 1),
    ("a stall retires every track", "math",
     "\t\tif (tracks[k].live && ((tracks[k].misses && !(now - tracks[k].time <= MZ_HW_POOL_LOST)) ||\n",
     "\t\tif (tracks[k].live && ((1 && !(now - tracks[k].time <= MZ_HW_POOL_LOST)) ||\n", 1),
    ("a found track still counts as missing", "math",
     "\t\tt->misses = 0;\n", "", 1),
    ("an ancient track lives on", "math",
     "\t\t\t\t\t!(now - tracks[k].time <= MZ_HW_POOL_STALE)))\n", "\t\t\t\t\t0))\n", 1),
    ("the speed never learnt", "math",
     "\t\t\tt->hasvel = 1;\n", "", 1),
    ("never ambiguous", "math",
     "\t\tif (ab + ba <= aa + bb + MZ_HW_POOL_MARGIN)\n", "\t\tif (ab + ba <= aa + bb + MZ_HW_POOL_MARGIN && 0)\n", 1),
    ("one volley's missiles ambiguous with each other", "math",
     "\t\tif (a->kind != b->kind || (a->group && a->group == b->group))\n", "\t\tif (a->kind != b->kind)\n", 1),
    ("a new track reuses an id", "math",
     "\t\tt->id = ++*nextid;\n", "\t\tt->id = 1 + 0 * ++*nextid;\n", 1),
    ("drop the off-axis test", "math",
     "\t    (c->eye_dist > MZ_HW_POOL_LATERAL || c->front > MZ_HW_POOL_AHEAD))\n",
     "\t    (c->front > MZ_HW_POOL_AHEAD))\n", 1),
    ("drop the pooled reach", "math",
     "\t    (c->eye_dist > MZ_HW_POOL_LATERAL || c->front > MZ_HW_POOL_AHEAD))\n",
     "\t    (c->eye_dist > MZ_HW_POOL_LATERAL))\n", 1),
    ("drop the pooled path test", "math",
     "\tif (c->hexenworld && c->pooled && c->other_dist >= 0 && c->other_dist < MZ_HW_POOL_BODY)\n",
     "\tif (0 && c->hexenworld && c->pooled && c->other_dist >= 0 && c->other_dist < MZ_HW_POOL_BODY)\n", 1),
    ("the pooled rules reach every HexenWorld shot", "math",
     "\tif (c->hexenworld && c->pooled &&\n", "\tif (c->hexenworld &&\n", 1),
    ("a pooled slide sideways is not held", "math",
     "\treturn side2 > MZ_MAX_OFFSET * MZ_MAX_OFFSET || along > MZ_MAX_OFFSET ||\n",
     "\treturn (side2 > MZ_MAX_OFFSET * MZ_MAX_OFFSET && 0) || along > MZ_MAX_OFFSET ||\n", 1),
    ("a pooled slide ignores the eye shift", "math",
     "\t\trest[i] = offset[i] - eyeshift[i];\n\talong", "\t\trest[i] = offset[i] + 0 * eyeshift[i];\n\talong", 1),
    ("a pooled volley joins within a temp entity's range", "math",
     "lastorg, MZ_HW_POOL_GROUP);", "lastorg, MZ_HW_GROUP_RANGE);", 1),
    ("every pooled kind splits", "math",
     "\treturn kind == MZ_NAIL_RAVENSHOT;\n", "\treturn kind >= MZ_HW_POOL (0);\n", 1),
    ("the raven shot never splits", "math",
     "\treturn kind == MZ_NAIL_RAVENSHOT;\n", "\treturn 0 && kind;\n", 1),
    # slice 3, cl_muzzle.c
    ("CL_Muzzle_HWPool runs with the cvar 0", "muzzle",
     "\tif (!cl_muzzle_hw.integer)\n\t\treturn;\n\tif (count > MZ_HW_POOL_ENTRIES)\n",
     "\tif (count > MZ_HW_POOL_ENTRIES)\n", 1),
    ("the pool's entries are not mapped", "muzzle",
     "\tmz_pool_n = count;\n", "\tmz_pool_n = 0 * count;\n", 1),
    ("a pooled slide outlives its track", "muzzle",
     "\tif (m->pool >= 0)\n\t\treturn !mz_pool[m->pool].live || mz_pool[m->pool].id != m->poolid;\n", "", 1),
    ("no fly-out check", "muzzle",
     "\t\t\telse\n\t\t\t\tMZ_Drop (m, mz_verdict_names[MZ_R_NOTOUT]);\n", "\t\t\telse\n\t\t\t\tm->flown = true;\n", 1),
    ("no drop when another shot's track crossed", "muzzle",
     "\t\tif (t->ambiguous)\n\t\t\tMZ_Drop", "\t\tif (0 && t->ambiguous)\n\t\t\tMZ_Drop", 1),
    ("split shots do not inherit", "muzzle",
     "\tif ((parent = MZ_PoolParent (m, t->org)) != NULL)\n", "\tif (0 && (parent = MZ_PoolParent (m, t->org)) != NULL)\n", 1),
    ("a pooled volley never follows", "muzzle",
     "\tm->follower = MZ_HW_PoolJoins (", "\tm->follower = 0 && MZ_HW_PoolJoins (", 1),
    ("a pooled follower takes any shot's lead", "muzzle",
     "(l->pool >= 0 && m->pool >= 0 && l->group == m->group)", "(l->pool >= 0 && m->pool >= 0)", 1),
    ("a pooled shot judged off the eye, not the view axis", "muzzle",
     "\t\t\tc.eye_dist = MZ_HW_OffAxis (c.eye_dist, c.front);\n", "", 1),
    ("a pooled shot's theirs test at the shot, not its path", "muzzle",
     "MZ_OtherDistPath (m, from, org)", "MZ_OtherDistPath (m, from[0] != from[0] ? from : org, org)", 1),
    ("a pooled slide held to the plain length", "muzzle",
     "\t\tif (MZ_FarFlyer (m) ? MZ_HW_PoolOffsetTooLong (m->offset, m->eyeshift, fwd) :\n\t\t    MZ_OffsetTooLongShifted (m->offset, m->eyeshift))\n\t\t\tv = MZ_R_OFFSET;",
     "\t\tif (MZ_OffsetTooLongShifted (m->offset, m->eyeshift))\n\t\t\tv = MZ_R_OFFSET;", 1),
    ("a pooled shot provisional, kept undrawn", "muzzle",
     "\t\tc.motion_known = true;\n\t\tc.moving = true;\n", "\t\tc.moving = true;\n", 1),
    ("the pooled slide writes its first entity, not the drawn one", "muzzle",
     "\tm->ent = ent;\n\tMZ_Slide (m, NULL);\n", "\t(void) ent;\n\tMZ_Slide (m, NULL);\n", 1),
    ("a judged pooled shot gives its track no group", "muzzle",
     "\t\tif (m->state == MZ_SLIDING)\n\t\t\tmz_pool[m->pool].group = m->group;\n", "", 1),
    # slice 3, cl_hw.c
    ("the pool handed over every frame", "clhw",
     "host_frametime, hwcl_packed_serial, &hwcl_packed_handed,",
     "host_frametime, ++hwcl_packed_serial, &hwcl_packed_handed,", 1),
    ("the ravens slid as the missiles' entries", "clhw",
     "CL_Muzzle_HWPoolSlide (entry, ent);",
     "CL_Muzzle_HWPoolSlide (entry < hwcl_num_packed_missiles ? entry : entry - hwcl_num_packed_missiles, ent);", 1),
    ("no slide for the packed missiles", "clhw",
     "CL_Muzzle_HWPoolSlide (entry, ent);", "if (entry >= hwcl_num_packed_missiles) CL_Muzzle_HWPoolSlide (entry, ent);", 1),
    ("particles at the decoded origin", "clhw",
     "\t\tR_RunParticleEffect4 (ent->origin, 7,", "\t\tR_RunParticleEffect4 (hwcl_packed_missiles[entry].origin, 7,", 1),
    ("no new pool per message", "clhw",
     "&hwcl_num_packed_missiles, &hwcl_packed_serial);",
     "&hwcl_num_packed_missiles, &(unsigned int){0});", 1),
    ("the missiles handed over as nails", "clhw",
     "\t\tCL_Muzzle_HWPool (pooled, n);",
     "\t{\n\t\tfor (int i = 0; i < hwcl_num_packed_missiles; i++) pooled[i].nails = 1;\n\t\tCL_Muzzle_HWPool (pooled, n);\n\t}", 1),
    # the audit: timing, the speed clamp, contested tracks
    ("the pool timed on the client's clock", "muzzle",
     "CL_Muzzle_PoolClock (realtime)", "realtime", 1),
    ("the pool clock jumps on a ring miss", "ring",
     "now - *offset", "now", 1),
    ("drop the speed clamp", "math",
     "\t\t\t\tsample[k] = len2 > cap * cap ? d[k] * cap / (float)sqrt (len2) : d[k];\n",
     "\t\t\t\tsample[k] = d[k] + 0 * cap * len2;\n", 1),
    ("the gate trusts the sampled speed", "math",
     "\t    along > MZ_HW_POOL_MAXSPEED * (float)(dtm + MZ_HW_POOL_TIC) + MZ_HW_POOL_SLACK)\n",
     "\t    along > speed * (float)(dtm + MZ_HW_POOL_TIC) + MZ_HW_POOL_SLACK)\n", 1),
    ("drop the unmatched-entry ambiguity", "math",
     "\t\tif (aj >= 0 && aj <= MZ_HW_TrackCost (a, orgs[i], now) + MZ_HW_POOL_MARGIN)\n",
     "\t\tif (aj >= 0 && 0)\n", 1),
    ("a raven shot's split contests its track", "math",
     "\t\tif (a->kind != kinds[j] || MZ_HW_PoolSplits (a->kind))\n", "\t\tif (a->kind != kinds[j])\n", 1),
    ("drop the speed smoothing", "math",
     "\t\t\t\tt->vel[k] = t->hasvel ? t->vel[k] + 0.5f * (sample[k] - t->vel[k]) : sample[k];\n",
     "\t\t\t\tt->vel[k] = sample[k];\n", 1),
    ("a split shot takes another kind's slide", "muzzle",
     " ||\n\t\t    l->efftype != self->efftype)\n", ")\n", 1),
    # slice 4: the packet entities, cl_muzzle_math.h
    ("the grenade pairs with the crossbow", "math",
     '\tcase MZ_ENT_GRENADE:\n\t\treturn "models/v_assgr.mdl";\n', '\tcase MZ_ENT_GRENADE:\n\t\treturn "models/crossbow.mdl";\n', 1),
    ("the warhammer throw pairs with the axe", "math",
     '\tcase MZ_ENT_HAMMER:\n\t\treturn "models/warhamer.mdl";\n', '\tcase MZ_ENT_HAMMER:\n\t\treturn "models/axe.mdl";\n', 1),
    ("the tomed raven staff's shot pairs with the spellbook", "math",
     '\tcase MZ_ENT_SUPERRAVEN:\n\t\treturn "models/ravenstf.mdl";\n', '\tcase MZ_ENT_SUPERRAVEN:\n\t\treturn "models/spllbook.mdl";\n', 1),
    ("the scarab ball pairs with the grenades", "math",
     '\tcase MZ_ENT_SCARAB:\n\t\treturn "models/scarabst.mdl";\n', '\tcase MZ_ENT_SCARAB:\n\t\treturn "models/v_assgr.mdl";\n', 1),
    ("the scarab's wings slide on their own", "math",
     '\tcase MZ_ENT_SCARAB:\n\t\treturn "models/scarabst.mdl";\n', '\tcase MZ_ENT_SCARAB:\n\tcase MZ_ENT_SCARABWINGS:\n\t\treturn "models/scarabst.mdl";\n', 1),
    ("drop the latch for the packet entities", "math",
     "\t       (efftype > MZ_HW_TENT (0) && MZ_HW_EffectGun (efftype));\n",
     "\t       (efftype > MZ_HW_TENT (0) && efftype < MZ_HW_ENT (0) && MZ_HW_EffectGun (efftype));\n", 1),
    ("the wings ride any ball", "math",
     "parentorg,\n\t\t\t\t  MZ_HW_GROUP_RANGE);", "parentorg,\n\t\t\t\t  1e9f);", 1),
    ("the grenade model is not a shot", "math",
     '\tif (!strcmp (model, "models/assgren.mdl"))\n\t\treturn MZ_ENT_GRENADE;\n', "", 1),
    # slice 4, cl_muzzle.c
    ("CL_Muzzle_NewHWEntity runs with the cvar 0", "muzzle",
     "\tif (!cl_muzzle_hw.integer || num <= 0 || num >= MAX_EDICTS)\n", "\tif (num <= 0 || num >= MAX_EDICTS)\n", 1),
    ("CL_Muzzle_HWEntities runs with the cvar 0", "muzzle",
     "\tif (!cl_muzzle_hw.integer || !mz_count)\n\t\treturn;\n\t/* the slides on packet entities",
     "\tif (!mz_count)\n\t\treturn;\n\t/* the slides on packet entities", 1),
    ("skip the reuse check: a reused slot keeps the old shot's slide", "muzzle",
     "\tif ((m = MZ_Find (ent)) != NULL)\n\t{\n\t\tif (m->state == MZ_SLIDING)\n\t\t\tMZ_Drop (m, \"its slot holds another entity\");",
     "\tif (0 && (m = MZ_Find (ent)) != NULL)\n\t{\n\t\tif (m->state == MZ_SLIDING)\n\t\t\tMZ_Drop (m, \"its slot holds another entity\");", 1),
    ("no fly-out check for a packet entity", "muzzle",
     "\t\tif (MZ_FliesOut (moved, cl.mtime[0] - m->seen_mtime, m->fwd))\n",
     "\t\tif (1 || MZ_FliesOut (moved, cl.mtime[0] - m->seen_mtime, m->fwd))\n", 1),
    ("a packet entity judged off the eye, not the view axis", "muzzle",
     "\treturn m->pool >= 0 || m->hwent;\n", "\treturn m->pool >= 0;\n", 1),
    ("a dropped ball leaves its wings sliding", "muzzle",
     "\t\t\tMZ_Drop (&mz_slides[i], \"its shot was dropped\");\n", "\t\t\t(void) 0;\n", 1),
    ("the wings never ride their ball", "muzzle",
     "\t\t\telse if ((parent = MZ_EntParent (m)) != NULL)\n", "\t\t\telse if (0 && (parent = MZ_EntParent (m)) != NULL)\n", 1),
    ("the cvar-off put-back skips the packet entities", "muzzle",
     "(m->effect >= 0 || m->hwent) && !MZ_Stale (m)", "m->effect >= 0 && !MZ_Stale (m)", 1),
    ("the real origin is not put back before the lerp", "muzzle",
     "\t\tif (m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))\n\t\t\tVectorCopy (m->real, m->ent->origin);\n\t\tif (!cl_muzzle.integer)",
     "\t\tif (!cl_muzzle.integer)", 1),
    ("the slide overwrites the real origin (the update)", "muzzle",
     "\t\tVectorCopy (now, ent->origin);\n\t}\n", "\t\tVectorCopy (now, ent->origin);\n\t\tVectorCopy (now, ent->msg_origins[0]);\n\t}\n", 1),
    ("an attached slide keeps no eye shift (the wings, the raven's split shots)", "muzzle",
     "\tVectorCopy (parent->eyeshift, m->eyeshift);\n", "", 1),
    ("a removed packet entity judged anyway", "muzzle",
     "\t\tif (MZ_Stale (m))\n\t\t{\n\t\t\tMZ_Free (m);\n\t\t\tcontinue;\n\t\t}\n\t\tif (m->state != MZ_SLIDING || m->parent >= 0 || m->flown ||",
     "\t\tif (m->state != MZ_SLIDING || m->parent >= 0 || m->flown ||", 1),
    ("the wings keep the entity's stale origin as first seen", "muzzle",
     "\t\t\t\tVectorCopy (seen, m->seen);\n", "\t\t\t\t(void) seen;\n", 1),
    # slice 4, cl_parse_h2.rs and cl_hw.c
    ("a model change is not a new entity", "parse",
     "        let reset = base.flags & BE_ON == 0 || model_changed;\n",
     "        let reset = base.flags & BE_ON == 0;\n", 1),
    ("a player's slot is judged as a shot", "clhw",
     "\tif (reset && !player)\n\t\tCL_Muzzle_NewHWEntity (entitynum);", "\tif (reset)\n\t\tCL_Muzzle_NewHWEntity (entitynum);", 1),
    ("no packet entity handed over", "clhw",
     "\tif (reset && !player)\n\t\tCL_Muzzle_NewHWEntity (entitynum);\n", "", 1),
    ("the packet entities never judged", "clhw",
     "\tCL_Muzzle_HWEntities ();\n", "", 1),
]

CONTROLS = [
    ("a comment in MZ_Judge", "math",
     "\tif (c->hexenworld && !c->gun_matches)\n",
     "\t/* control */\n\tif (c->hexenworld && !c->gun_matches)\n", 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:60], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    srcs = {k: (ROOT / v).read_text() for k, v in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL: cl_muzzle in HexenWorld (#574):\n" + err)
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            err = check(cc, m, td)
            if err is None or err.startswith("does not build"):
                blind.append(name + ("" if err is None else " (does not build)"))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            err = check(cc, m, td)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print("PASS cl_muzzle_hw attributes HexenWorld's client-effect, temp-entity, pooled and packet-entity shots (#574): "
          "%d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()

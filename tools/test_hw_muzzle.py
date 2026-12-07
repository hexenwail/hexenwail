#!/usr/bin/env python3
"""cl_muzzle in HexenWorld, under cl_muzzle_hw (GitHub #574, first slice).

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

It also compiles cl_muzzle.c's own slot code (MZ_Alloc, the volley lead,
CL_Muzzle_NewHWEffect, CL_Muzzle_HWEffectMoved, MZ_PutBackEffects,
CL_Muzzle_EffectTrail) against stubs and a fake effect table, and checks
the gate, one slide per bolt with bolt 0 leading, a restarted effect
replacing its slides, a follower never taking another volley's lead, a
moved bolt put back and dropped, the cvar-off put-back, and the trail.

It pins the wiring in cl_muzzle.c, cl_effect.c, cl_main.c and cl_hw.c:
the cvar's default and registration, every HexenWorld entry point returning
at once with the cvar 0, the HexenWorld clear in CL_Muzzle_BeginFrame, the
latch being taken, the hooks at the four effect paths and the round trip.

Every run also applies a list of mutations in memory and requires each to
be caught (a mutant that no longer compiles counts as missed), plus a
control that must still pass, so a check that has gone blind fails here.

Stock python3 and a C compiler; lint.yml.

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
    "effect": "engine/hexen2/cl_effect.c",
    "clmain": "engine/hexen2/cl_main.c",
    "clhw": "engine/hexen2/cl_hw.c",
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
		c = Shot (type, guns[type == MZ_CE_HW_XBOWSHOOT ? 2 :
				     type == MZ_CE_HW_DRILLA ? 3 : 0], now - last, -1, rtt);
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
		double	s = -1;

		for (i = 0; i < 60; i++)
			s = MZ_HW_RttSample (s, 0.15);
		Check (s > 0.149 && s < 0.151, "settles on a steady round trip");
		s = MZ_HW_RttSample (-1, 0.08);
		Check (s == 0.08, "the first sample is the estimate");
		Check (MZ_HW_RttSample (0.1, -0.5) == 0.1, "a negative sample is ignored");
		s = MZ_HW_RttSample (0.1, 0.9);
		Check (s > 0.1 && s < 0.25, "one slow packet moves it a little");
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
#include "cl_muzzle_math.h"
typedef int qboolean;
#define true 1
#define false 0
typedef float vec3_t[3];
#define VectorCopy(a, b) ((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorCompare(a, b) ((a)[0] == (b)[0] && (a)[1] == (b)[1] && (a)[2] == (b)[2])
typedef struct qmodel_s { char name[64]; } qmodel_t;
typedef struct { vec3_t origin; qmodel_t *model; } entity_t;
#define CE_HW_XBOWSHOOT 71
#define CE_HW_DRILLA 73
#define MZ_MAX_SLIDES 64
#define MZ_MAXBOLTS 5
static struct { int integer; float value; } cl_muzzle = {1, 1}, cl_muzzle_hw = {1, 1},
	cl_muzzle_debug = {0, 0}, cl_muzzle_time = {0, 0.1f};
static struct { int demoseeking; } cls;
static struct {
	double time;
	struct { int type; union { struct { int bolts, turnedbolts, activebolts; } Xbow; } ef; } Effects[8];
} cl;
static entity_t fake_ents[8][5];
static int fake_parts[8];
static entity_t *CL_EffectMissileEntity (int idx, int part)
{
	return part < fake_parts[idx] ? &fake_ents[idx][part] : NULL;
}
static void Con_Printf (const char *fmt, ...) { (void) fmt; }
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
int main (void)
{
	mzslide_t	*a, *b, *f1, *f2;
	int		n, i;
	vec3_t		from, to;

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

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
"""

RUNTIME_FUNCS = ("MZ_Free", "MZ_Find", "MZ_Alloc", "MZ_Name", "MZ_Id", "MZ_Drop", "MZ_VolleyLead",
                 "CL_Muzzle_NewHWEffect", "CL_Muzzle_HWEffectMoved", "MZ_Stale", "MZ_PutBackEffects",
                 "CL_Muzzle_EffectTrail")


def runtime_source(mz):
    """cl_muzzle.c's slide types and slot functions, as the file has them."""
    m1 = re.search(r"^typedef enum\n\{\n\tMZ_FREE,.*?^\} mzstate_t;\n", mz, re.S | re.M)
    m2 = re.search(r"^typedef struct\n\{\n\tmzstate_t\tstate;.*?^\} mzslide_t;\n", mz, re.S | re.M)
    if not m1 or not m2:
        raise ValueError("mzstate_t / mzslide_t not found in cl_muzzle.c")
    out = m1.group(0) + m2.group(0)
    out += "static mzslide_t mz_slides[MZ_MAX_SLIDES];\nstatic int mz_count;\n"
    for fn in RUNTIME_FUNCS:
        out += function_body(mz, fn) + "\n"
    return out


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def first_statement(body):
    """The first line of a function body after its declarations."""
    lines = body.split("\n")[2:]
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


HW_ENTRIES = ("CL_Muzzle_NewHWEffect", "CL_Muzzle_HWEffectMoved", "CL_Muzzle_HWSent", "CL_Muzzle_HWAck",
              "CL_Muzzle_EffectTrail")


def source_checks(s):
    errs = []
    mz, ef, cm, hw = s["muzzle"], s["effect"], s["clmain"], s["clhw"]
    try:
        if 'cvar_t\tcl_muzzle_hw = {"cl_muzzle_hw", "0", CVAR_ARCHIVE};' not in mz:
            errs.append('cl_muzzle_hw must be {"cl_muzzle_hw", "0", CVAR_ARCHIVE}: off by default, archived')
        if "Cvar_RegisterVariable (&cl_muzzle_hw);" not in function_body(mz, "CL_Muzzle_Init"):
            errs.append("CL_Muzzle_Init must register cl_muzzle_hw")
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
        if "mz_hw_rtt = MZ_HW_RttSample (mz_hw_rtt, realtime - s->time);" not in function_body(mz, "CL_Muzzle_HWAck") \
                or "!(s = MZ_HW_Sent (mz_hw_ring, ack))" not in function_body(mz, "CL_Muzzle_HWAck"):
            errs.append("CL_Muzzle_HWAck must feed the measured round trip to MZ_HW_RttSample")
        if "MZ_HW_Record (mz_hw_ring, sequence, realtime, r_refdef.vieworg, r_refdef.viewangles);" \
                not in function_body(mz, "CL_Muzzle_HWSent"):
            errs.append("CL_Muzzle_HWSent must record the camera with the sequence")
        for need in ("MZ_HW_FiringEye (mz_hw_ring, mz_hw_lastack)", "eye = s->eye;", "angles = s->angles;",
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
        if ef.count("CL_Muzzle_EffectTrail (ent, org, org2) >= 0") != 1:
            errs.append("cl_effect.c: the drill trail and bone ball particles must follow the slide")
        if "MZ_HW_Reset ();" not in function_body(mz, "CL_Muzzle_Clear"):
            errs.append("CL_Muzzle_Clear must reset the HexenWorld state")
        if not re.search(r"\tif \(!hexenworld\)\n\t+CL_Muzzle_NewEffect \(idx, ent\);", ef):
            errs.append("cl_effect.c: the single-player bone shard hook must stay gated on !hexenworld")
        if "\tif (ImmediateFree)\n\t\tCL_FreeEffect (idx);\n\telse if (hexenworld)\n\t\tCL_Muzzle_NewHWEffect (idx);" not in ef:
            errs.append("cl_effect.c: CL_ParseEffectInternal must hand a started HexenWorld effect to CL_Muzzle_NewHWEffect")
        if ef.count("CL_Muzzle_HWEffectMoved (idx, ent);") != 3:
            errs.append("cl_effect.c: CL_TurnHWEffect, the drill's and the bolt's update must each drop a slide the server moves")
        rd = function_body(cm, "CL_ReadFromServer")
        hwb = rd[rd.index("if (HWCL_Active ())"):rd.index("return 0;")]
        if "CL_Muzzle_HWAck (HWCL_IncomingAcknowledged ());" not in hwb:
            errs.append("CL_ReadFromServer must report the HexenWorld ack to cl_muzzle")
        if not re.search(r"CL_UpdateEffects \(\);\n\t\tCL_Muzzle_ApplyEffects \(\);", hwb):
            errs.append("CL_ReadFromServer's HexenWorld branch must run CL_Muzzle_ApplyEffects after CL_UpdateEffects")
        send = function_body(cm, "CL_SendCmd")
        if not re.search(r"CL_Muzzle_HWSent \(HWCL_OutgoingSequence \(\)\);\n\t\tHWCL_SendCmd \(", send):
            errs.append("CL_SendCmd must stamp the outgoing sequence just before HWCL_SendCmd")
        if "return hwcl_netchan.outgoing_sequence;" not in function_body(hw, "HWCL_OutgoingSequence") \
                or "return hwcl_netchan.incoming_acknowledged;" not in function_body(hw, "HWCL_IncomingAcknowledged"):
            errs.append("cl_hw.c's netchan accessors must return the netchan's own sequence numbers")
    except ValueError as e:
        errs.append(str(e))
    return errs


def run_fixture(cc, s, td):
    inc = Path(td) / "inc"
    inc.mkdir(exist_ok=True)
    (inc / "cl_muzzle_math.h").write_text(s["math"])
    c = Path(td) / "t.c"
    exe = Path(td) / "t"
    c.write_text(HARNESS)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-I", str(inc), "-o", str(exe), str(c), "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return r.stdout[-3000:]
    return None


def run_runtime(cc, s, td):
    """cl_muzzle.c's own slot code, compiled against stubs."""
    try:
        body = runtime_source(s["muzzle"])
    except ValueError as e:
        return str(e)
    inc = Path(td) / "inc"
    inc.mkdir(exist_ok=True)
    (inc / "cl_muzzle_math.h").write_text(s["math"])
    c = Path(td) / "r.c"
    exe = Path(td) / "r"
    c.write_text(RUNTIME_PRELUDE + body + RUNTIME_MAIN)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-I", str(inc), "-o", str(exe), str(c), "-lm"],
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
    ("the round trip ignores new samples", "math",
     "\treturn srtt + MZ_HW_RTT_GAIN * (sample - srtt);\n", "\treturn srtt;\n", 1),
    ("negative round trips count", "math",
     "\tif (sample < 0)\n\t\treturn srtt;\n", "", 1),
    # wiring
    ("cl_muzzle_hw on by default", "muzzle",
     '{"cl_muzzle_hw", "0", CVAR_ARCHIVE}', '{"cl_muzzle_hw", "1", CVAR_ARCHIVE}', 1),
    ("cl_muzzle_hw not registered", "muzzle",
     "\tCvar_RegisterVariable (&cl_muzzle_hw);\n", "", 1),
    ("CL_Muzzle_NewHWEffect runs with the cvar 0", "muzzle",
     "\tif (!cl_muzzle_hw.integer)\n\t\treturn;\n\ttype = cl.Effects[idx].type;\n",
     "\ttype = cl.Effects[idx].type;\n", 1),
    ("CL_Muzzle_HWSent records with the cvar 0", "muzzle",
     "\tif (!cl_muzzle_hw.integer)\n\t\treturn;\n\tMZ_HW_Record", "\tMZ_HW_Record", 1),
    # the audit's runtime mutants, cl_muzzle.c
    ("the cvar-off put-back restores nothing", "muzzle",
     "\t\t    m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))\n\t\t\tVectorCopy (m->real, m->ent->origin);\n\t}\n}",
     "\t\t    m->drawn_valid && VectorCompare (m->ent->origin, m->drawn))\n\t\t\t(void) m;\n\t}\n}", 1),
    ("BeginFrame's cvar-off branch skips the put-back", "muzzle",
     "\t\tMZ_PutBackEffects ();\n", "", 1),
    ("a restarted effect keeps its old slides", "muzzle",
     "\t\tif (m->effect == idx || k < n)\n", "\t\tif (0)\n", 1),
    ("a follower takes any volley's lead", "muzzle",
     "\t\t    l->effect >= 0 && l->effect == m->effect)\n", "\t\t    l->effect >= 0)\n", 1),
    ("a moved slide is not dropped", "muzzle",
     "\t\tif (m->state == MZ_SLIDING)\n\t\t\tMZ_Drop (m, \"the server moved it\");\n\t\telse\n\t\t\tMZ_Free (m);\n",
     "\t\tcontinue;\n", 1),
    ("every bolt leads", "muzzle",
     "\t\tm->follower = k > 0;\n", "\t\tm->follower = 0;\n", 1),
    ("a slide not yet judged trails from the eye", "muzzle",
     "\tif (m->state == MZ_PENDING)\n\t\treturn -1;\n", "", 1),
    ("the HexenWorld shot is judged from the camera now", "muzzle",
     "\t\t\t\teye = s->eye;\n", "", 1),
    # the firing eye, cl_muzzle_math.h
    ("the firing eye ignores the ack (the camera now)", "math",
     "\t\tif (s->seq < 0 || s->seq > ack || ack - s->seq >= MZ_HW_RING)\n",
     "\t\tif (s->seq < 0 || ack < 0)\n", 1),
    ("the firing eye is the oldest acknowledged", "math",
     "\t\tif (!best || s->seq > best->seq)\n", "\t\tif (!best || s->seq < best->seq)\n", 1),
    ("an exact sequence matches any slot", "math",
     "\treturn (seq >= 0 && s->seq == seq) ? s : 0;\n",
     "\treturn (seq >= 0) ? s : 0;\n", 1),
    ("the slide length counts the eye shift", "math",
     "\t\trest[i] = offset[i] - eyeshift[i];\n", "\t\trest[i] = offset[i] + 0 * eyeshift[i];\n", 1),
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
    ("the single-player bone shard hook runs in HexenWorld", "effect",
     "\t\t\t\tif (!hexenworld)\n\t\t\t\t\tCL_Muzzle_NewEffect (idx, ent);",
     "\t\t\t\tCL_Muzzle_NewEffect (idx, ent);", 1),
    ("no HexenWorld effect hook", "effect",
     "\telse if (hexenworld)\n\t\tCL_Muzzle_NewHWEffect (idx);", "", 1),
    ("no slide in the HexenWorld frame", "clmain",
     "\t\tCL_Muzzle_ApplyEffects ();\t/* idle unless cl_muzzle_hw slid one */\n", "", 1),
    ("no ack fed in", "clmain",
     "\t\tCL_Muzzle_HWAck (HWCL_IncomingAcknowledged ());\n", "", 1),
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
    print("PASS cl_muzzle_hw attributes HexenWorld's client-effect shots (#574): %d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()

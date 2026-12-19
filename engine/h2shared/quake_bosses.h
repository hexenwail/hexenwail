/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * quake_bosses.h -- Quake's Chthon and Shub-Niggurath, frame by frame (#1275)
 *
 * The Quake maps mode runs Hexen II's gamecode on Quake's maps, and swaps
 * Quake's monsters for Hexen II's.  The two bosses are set pieces, so they
 * stay Quake's: Quake's models and sounds, and boss.qc's and oldone.qc's
 * behaviour, which the engine plays without Quake's progs (pr_edict.c,
 * ED_QuakeBossEnter).
 *
 * Each QuakeC frame function "void() f = [$frame, next] { body };" is a
 * step here.  Entering one sets the frame, makes "next" the step to come
 * and its time 0.1 seconds on, then runs the body, which may change both.
 * A step is a sequence and a place in it.  The frame numbers are those
 * of Quake 1.06's progs.dat, read off its OP_STATE statements.
 *
 * Header-only and engine-free, so tools/test_quake_fixtures.py can read
 * the tables against boss.qc and oldone.qc.
 */
#ifndef QUAKE_BOSSES_H
#define QUAKE_BOSSES_H

enum
{
	QB_NONE,
	/* boss.qc, progs/boss.mdl */
	QB_RISE,	/* boss_rise1..17, then boss_missile1 */
	QB_IDLE,	/* boss_idle1..31, looping */
	QB_MISSILE,	/* boss_missile1..23, looping */
	QB_SHOCKA,	/* boss_shocka1..10, then boss_missile1 */
	QB_SHOCKB,	/* boss_shockb1..10, then boss_missile1 */
	QB_SHOCKC,	/* boss_shockc1..10, then boss_death1 */
	QB_DEATH,	/* boss_death1..10; death10 removes him */
	/* oldone.qc, progs/oldone.mdl */
	QB_OLD_IDLE,	/* old_idle1..46, looping */
	QB_OLD_THRASH,	/* old_thrash1..20; 15 loops back twice, 20 is finale_4 */
	QB_NUMSEQS
};

/* A step as one number, so it fits a float field of a savegame. */
#define	QB_SEQ_STEPS		64
#define	QuakeBoss_Step(seq, step)	((seq) * QB_SEQ_STEPS + (step))
#define	QuakeBoss_Seq(s)	((s) / QB_SEQ_STEPS)
#define	QuakeBoss_Index(s)	((s) % QB_SEQ_STEPS)

/* The steps in each sequence */
static const unsigned char qb_length[QB_NUMSEQS] =
{
	0,
	17, 31, 23, 10, 10, 10, 10,
	46, 20
};

/* The model frame a step shows: its [$frame] */
static inline int QuakeBoss_Frame (int seq, int i)
{
	switch (seq)
	{
	case QB_RISE:		return i;		/* $rise1 = 0 */
	case QB_IDLE:		return 17 + i;		/* $walk1 */
	case QB_MISSILE:	return 57 + i;		/* $attack1 */
	case QB_SHOCKA:		return 80 + i;		/* $shocka1 */
	/* boss_shockb7..10 show $shockb1..4 again */
	case QB_SHOCKB:		return 90 + i % 6;	/* $shockb1 */
	case QB_SHOCKC:		return 96 + i;		/* $shockc1 */
	/* boss_death10 holds $death9 */
	case QB_DEATH:		return 48 + (i < 8 ? i : 8);	/* $death1 */
	case QB_OLD_IDLE:	return i;		/* $old1 = 0 */
	/* oldone.qc lists $shake12 twice.  old_thrash12 got the first, 57;
	 * qcc numbered the second 58, and $shake13..20 are 59..66. */
	case QB_OLD_THRASH:	return 46 + i + (i >= 12);	/* $shake1 */
	}
	return 0;
}

/* The step a step's [next] names */
static inline int QuakeBoss_Next (int seq, int i)
{
	if (i + 1 < qb_length[seq])
	{
		/* boss_death10 and old_thrash20 name themselves */
		return QuakeBoss_Step (seq, i + 1);
	}
	switch (seq)
	{
	case QB_RISE:
	case QB_MISSILE:
	case QB_SHOCKA:
	case QB_SHOCKB:		return QuakeBoss_Step (QB_MISSILE, 0);
	case QB_SHOCKC:		return QuakeBoss_Step (QB_DEATH, 0);
	case QB_IDLE:		return QuakeBoss_Step (QB_IDLE, 0);
	case QB_OLD_IDLE:	return QuakeBoss_Step (QB_OLD_IDLE, 0);
	}
	return QuakeBoss_Step (seq, i);
}

/* A step that can be entered, for one read back from a savegame */
static inline int QuakeBoss_Valid (int s)
{
	int seq = QuakeBoss_Seq (s);

	return s >= 0 && seq > QB_NONE && seq < QB_NUMSEQS &&
	       QuakeBoss_Index (s) < qb_length[seq];
}

/* old_thrash1..19's lightstyle (0, ...): the room's light as she dies */
static const char *const qb_thrash_light[19] =
{
	"m", "k", "k", "i", "g", "e", "c", "a", "c", "e",
	"g", "i", "k", "m", "m", "g", "c", "b", "a"
};

/* Quake's finale text, finale_4 */
#define	QB_FINALE_TEXT	"Congratulations and well done! You have\nbeaten the hideous " \
			"Shub-Niggurath, and\nher hundreds of ugly changelings and\n" \
			"monsters. You have proven that your\nskill and your cunning " \
			"are greater than\nall the powers of Quake. You are the\n" \
			"master now. Id Software salutes you."

#endif	/* QUAKE_BOSSES_H */

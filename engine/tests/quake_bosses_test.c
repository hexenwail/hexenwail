/*
 * quake_bosses_test.c -- Quake's Chthon and Shub-Niggurath, frame by frame
 * (#1275)
 *
 * The Quake maps mode plays boss.qc's and oldone.qc's frame functions in
 * the engine (pr_edict.c ED_QuakeBossEnter), from the tables in
 * quake_bosses.h.  The reference below is Quake 1.06's progs.dat (CRC 5927,
 * the shareware PAK0's, which carries oldone.qc too): every frame function
 * of the two bosses, read off its OP_STATE statement, with the frame it
 * shows and the function it makes the next think.  This pins:
 *
 * 1. every step's frame and next against the reference, including the
 *    irregular ones: boss_shockb7..10 replay $shockb1..4, boss_death10 and
 *    old_thrash20 name themselves, and old_thrash12 shows frame 57 where
 *    qcc numbered the second $shake12 58, so $shake13..20 are 59..66;
 * 2. that the tables have no step the reference lacks;
 * 3. old_thrash1..19's light styles, and the finale text.
 *
 * Usage: ./quake_bosses_test
 */
#include <stdio.h>
#include <string.h>

#include "quake_bosses.h"

static int failures;

#define CHECK(cond, what) do { if (!(cond)) { printf ("FAIL: %s\n", what); failures++; } } while (0)

/* function, $frame, next: Quake 1.06 progs.dat */
static const struct { const char *name; int frame; const char *next; } ref[] =
{
	{ "boss_death1", 48, "boss_death2" },
	{ "boss_death2", 49, "boss_death3" },
	{ "boss_death3", 50, "boss_death4" },
	{ "boss_death4", 51, "boss_death5" },
	{ "boss_death5", 52, "boss_death6" },
	{ "boss_death6", 53, "boss_death7" },
	{ "boss_death7", 54, "boss_death8" },
	{ "boss_death8", 55, "boss_death9" },
	{ "boss_death9", 56, "boss_death10" },
	{ "boss_death10", 56, "boss_death10" },
	{ "boss_idle1", 17, "boss_idle2" },
	{ "boss_idle2", 18, "boss_idle3" },
	{ "boss_idle3", 19, "boss_idle4" },
	{ "boss_idle4", 20, "boss_idle5" },
	{ "boss_idle5", 21, "boss_idle6" },
	{ "boss_idle6", 22, "boss_idle7" },
	{ "boss_idle7", 23, "boss_idle8" },
	{ "boss_idle8", 24, "boss_idle9" },
	{ "boss_idle9", 25, "boss_idle10" },
	{ "boss_idle10", 26, "boss_idle11" },
	{ "boss_idle11", 27, "boss_idle12" },
	{ "boss_idle12", 28, "boss_idle13" },
	{ "boss_idle13", 29, "boss_idle14" },
	{ "boss_idle14", 30, "boss_idle15" },
	{ "boss_idle15", 31, "boss_idle16" },
	{ "boss_idle16", 32, "boss_idle17" },
	{ "boss_idle17", 33, "boss_idle18" },
	{ "boss_idle18", 34, "boss_idle19" },
	{ "boss_idle19", 35, "boss_idle20" },
	{ "boss_idle20", 36, "boss_idle21" },
	{ "boss_idle21", 37, "boss_idle22" },
	{ "boss_idle22", 38, "boss_idle23" },
	{ "boss_idle23", 39, "boss_idle24" },
	{ "boss_idle24", 40, "boss_idle25" },
	{ "boss_idle25", 41, "boss_idle26" },
	{ "boss_idle26", 42, "boss_idle27" },
	{ "boss_idle27", 43, "boss_idle28" },
	{ "boss_idle28", 44, "boss_idle29" },
	{ "boss_idle29", 45, "boss_idle30" },
	{ "boss_idle30", 46, "boss_idle31" },
	{ "boss_idle31", 47, "boss_idle1" },
	{ "boss_missile1", 57, "boss_missile2" },
	{ "boss_missile2", 58, "boss_missile3" },
	{ "boss_missile3", 59, "boss_missile4" },
	{ "boss_missile4", 60, "boss_missile5" },
	{ "boss_missile5", 61, "boss_missile6" },
	{ "boss_missile6", 62, "boss_missile7" },
	{ "boss_missile7", 63, "boss_missile8" },
	{ "boss_missile8", 64, "boss_missile9" },
	{ "boss_missile9", 65, "boss_missile10" },
	{ "boss_missile10", 66, "boss_missile11" },
	{ "boss_missile11", 67, "boss_missile12" },
	{ "boss_missile12", 68, "boss_missile13" },
	{ "boss_missile13", 69, "boss_missile14" },
	{ "boss_missile14", 70, "boss_missile15" },
	{ "boss_missile15", 71, "boss_missile16" },
	{ "boss_missile16", 72, "boss_missile17" },
	{ "boss_missile17", 73, "boss_missile18" },
	{ "boss_missile18", 74, "boss_missile19" },
	{ "boss_missile19", 75, "boss_missile20" },
	{ "boss_missile20", 76, "boss_missile21" },
	{ "boss_missile21", 77, "boss_missile22" },
	{ "boss_missile22", 78, "boss_missile23" },
	{ "boss_missile23", 79, "boss_missile1" },
	{ "boss_rise1", 0, "boss_rise2" },
	{ "boss_rise2", 1, "boss_rise3" },
	{ "boss_rise3", 2, "boss_rise4" },
	{ "boss_rise4", 3, "boss_rise5" },
	{ "boss_rise5", 4, "boss_rise6" },
	{ "boss_rise6", 5, "boss_rise7" },
	{ "boss_rise7", 6, "boss_rise8" },
	{ "boss_rise8", 7, "boss_rise9" },
	{ "boss_rise9", 8, "boss_rise10" },
	{ "boss_rise10", 9, "boss_rise11" },
	{ "boss_rise11", 10, "boss_rise12" },
	{ "boss_rise12", 11, "boss_rise13" },
	{ "boss_rise13", 12, "boss_rise14" },
	{ "boss_rise14", 13, "boss_rise15" },
	{ "boss_rise15", 14, "boss_rise16" },
	{ "boss_rise16", 15, "boss_rise17" },
	{ "boss_rise17", 16, "boss_missile1" },
	{ "boss_shocka1", 80, "boss_shocka2" },
	{ "boss_shocka2", 81, "boss_shocka3" },
	{ "boss_shocka3", 82, "boss_shocka4" },
	{ "boss_shocka4", 83, "boss_shocka5" },
	{ "boss_shocka5", 84, "boss_shocka6" },
	{ "boss_shocka6", 85, "boss_shocka7" },
	{ "boss_shocka7", 86, "boss_shocka8" },
	{ "boss_shocka8", 87, "boss_shocka9" },
	{ "boss_shocka9", 88, "boss_shocka10" },
	{ "boss_shocka10", 89, "boss_missile1" },
	{ "boss_shockb1", 90, "boss_shockb2" },
	{ "boss_shockb2", 91, "boss_shockb3" },
	{ "boss_shockb3", 92, "boss_shockb4" },
	{ "boss_shockb4", 93, "boss_shockb5" },
	{ "boss_shockb5", 94, "boss_shockb6" },
	{ "boss_shockb6", 95, "boss_shockb7" },
	{ "boss_shockb7", 90, "boss_shockb8" },
	{ "boss_shockb8", 91, "boss_shockb9" },
	{ "boss_shockb9", 92, "boss_shockb10" },
	{ "boss_shockb10", 93, "boss_missile1" },
	{ "boss_shockc1", 96, "boss_shockc2" },
	{ "boss_shockc2", 97, "boss_shockc3" },
	{ "boss_shockc3", 98, "boss_shockc4" },
	{ "boss_shockc4", 99, "boss_shockc5" },
	{ "boss_shockc5", 100, "boss_shockc6" },
	{ "boss_shockc6", 101, "boss_shockc7" },
	{ "boss_shockc7", 102, "boss_shockc8" },
	{ "boss_shockc8", 103, "boss_shockc9" },
	{ "boss_shockc9", 104, "boss_shockc10" },
	{ "boss_shockc10", 105, "boss_death1" },
	{ "old_idle1", 0, "old_idle2" },
	{ "old_idle2", 1, "old_idle3" },
	{ "old_idle3", 2, "old_idle4" },
	{ "old_idle4", 3, "old_idle5" },
	{ "old_idle5", 4, "old_idle6" },
	{ "old_idle6", 5, "old_idle7" },
	{ "old_idle7", 6, "old_idle8" },
	{ "old_idle8", 7, "old_idle9" },
	{ "old_idle9", 8, "old_idle10" },
	{ "old_idle10", 9, "old_idle11" },
	{ "old_idle11", 10, "old_idle12" },
	{ "old_idle12", 11, "old_idle13" },
	{ "old_idle13", 12, "old_idle14" },
	{ "old_idle14", 13, "old_idle15" },
	{ "old_idle15", 14, "old_idle16" },
	{ "old_idle16", 15, "old_idle17" },
	{ "old_idle17", 16, "old_idle18" },
	{ "old_idle18", 17, "old_idle19" },
	{ "old_idle19", 18, "old_idle20" },
	{ "old_idle20", 19, "old_idle21" },
	{ "old_idle21", 20, "old_idle22" },
	{ "old_idle22", 21, "old_idle23" },
	{ "old_idle23", 22, "old_idle24" },
	{ "old_idle24", 23, "old_idle25" },
	{ "old_idle25", 24, "old_idle26" },
	{ "old_idle26", 25, "old_idle27" },
	{ "old_idle27", 26, "old_idle28" },
	{ "old_idle28", 27, "old_idle29" },
	{ "old_idle29", 28, "old_idle30" },
	{ "old_idle30", 29, "old_idle31" },
	{ "old_idle31", 30, "old_idle32" },
	{ "old_idle32", 31, "old_idle33" },
	{ "old_idle33", 32, "old_idle34" },
	{ "old_idle34", 33, "old_idle35" },
	{ "old_idle35", 34, "old_idle36" },
	{ "old_idle36", 35, "old_idle37" },
	{ "old_idle37", 36, "old_idle38" },
	{ "old_idle38", 37, "old_idle39" },
	{ "old_idle39", 38, "old_idle40" },
	{ "old_idle40", 39, "old_idle41" },
	{ "old_idle41", 40, "old_idle42" },
	{ "old_idle42", 41, "old_idle43" },
	{ "old_idle43", 42, "old_idle44" },
	{ "old_idle44", 43, "old_idle45" },
	{ "old_idle45", 44, "old_idle46" },
	{ "old_idle46", 45, "old_idle1" },
	{ "old_thrash1", 46, "old_thrash2" },
	{ "old_thrash2", 47, "old_thrash3" },
	{ "old_thrash3", 48, "old_thrash4" },
	{ "old_thrash4", 49, "old_thrash5" },
	{ "old_thrash5", 50, "old_thrash6" },
	{ "old_thrash6", 51, "old_thrash7" },
	{ "old_thrash7", 52, "old_thrash8" },
	{ "old_thrash8", 53, "old_thrash9" },
	{ "old_thrash9", 54, "old_thrash10" },
	{ "old_thrash10", 55, "old_thrash11" },
	{ "old_thrash11", 56, "old_thrash12" },
	{ "old_thrash12", 57, "old_thrash13" },
	{ "old_thrash13", 59, "old_thrash14" },
	{ "old_thrash14", 60, "old_thrash15" },
	{ "old_thrash15", 61, "old_thrash16" },
	{ "old_thrash16", 62, "old_thrash17" },
	{ "old_thrash17", 63, "old_thrash18" },
	{ "old_thrash18", 64, "old_thrash19" },
	{ "old_thrash19", 65, "old_thrash20" },
	{ "old_thrash20", 66, "old_thrash20" },
};

static const struct { const char *prefix; int seq; } seqs[] =
{
	{ "boss_rise", QB_RISE }, { "boss_idle", QB_IDLE }, { "boss_missile", QB_MISSILE },
	{ "boss_shocka", QB_SHOCKA }, { "boss_shockb", QB_SHOCKB }, { "boss_shockc", QB_SHOCKC },
	{ "boss_death", QB_DEATH }, { "old_idle", QB_OLD_IDLE }, { "old_thrash", QB_OLD_THRASH }
};

/* A QuakeC frame function's step, or -1 */
static int Step (const char *name)
{
	size_t	k, len;
	int	n;

	for (k = 0; k < sizeof(seqs) / sizeof(seqs[0]); k++)
	{
		len = strlen (seqs[k].prefix);
		if (!strncmp (name, seqs[k].prefix, len) && sscanf (name + len, "%d", &n) == 1 && n >= 1)
			return QuakeBoss_Step (seqs[k].seq, n - 1);
	}
	return -1;
}

int main (void)
{
	static const char *const light[19] =
	{
		"m", "k", "k", "i", "g", "e", "c", "a", "c", "e",
		"g", "i", "k", "m", "m", "g", "c", "b", "a"
	};
	char	what[256];
	size_t	k;
	int	seq, i, total = 0;

	CHECK (sizeof(ref) / sizeof(ref[0]) == 177, "the reference has every frame function of both bosses");
	for (k = 0; k < sizeof(ref) / sizeof(ref[0]); k++)
	{
		int s = Step (ref[k].name), n = Step (ref[k].next);

		snprintf (what, sizeof(what), "%s is a step", ref[k].name);
		CHECK (s >= 0 && QuakeBoss_Valid (s), what);
		if (s < 0)
			continue;
		seq = QuakeBoss_Seq (s);
		i = QuakeBoss_Index (s);
		snprintf (what, sizeof(what), "%s shows frame %d, not %d", ref[k].name,
			  ref[k].frame, QuakeBoss_Frame (seq, i));
		CHECK (QuakeBoss_Frame (seq, i) == ref[k].frame, what);
		snprintf (what, sizeof(what), "%s thinks %s next", ref[k].name, ref[k].next);
		CHECK (n >= 0 && QuakeBoss_Next (seq, i) == n, what);
	}

	/* no step the reference lacks */
	for (seq = QB_NONE + 1; seq < QB_NUMSEQS; seq++)
		total += qb_length[seq];
	CHECK (total == 177, "the tables have a step Quake's progs does not");
	CHECK (!QuakeBoss_Valid (0) && !QuakeBoss_Valid (-1) &&
	       !QuakeBoss_Valid (QuakeBoss_Step (QB_RISE, 17)) &&
	       !QuakeBoss_Valid (QuakeBoss_Step (QB_NUMSEQS, 0)),
	       "a step outside the tables, as a bad savegame would hold, is entered");

	for (i = 0; i < 19; i++)
	{
		snprintf (what, sizeof(what), "old_thrash%d sets light style 0 to \"%s\"", i + 1, light[i]);
		CHECK (!strcmp (qb_thrash_light[i], light[i]), what);
	}
	CHECK (!strcmp (QB_FINALE_TEXT,
			"Congratulations and well done! You have\nbeaten the hideous Shub-Niggurath, and\n"
			"her hundreds of ugly changelings and\nmonsters. You have proven that your\n"
			"skill and your cunning are greater than\nall the powers of Quake. You are the\n"
			"master now. Id Software salutes you."),
	       "the finale text is not Quake's");

	if (failures)
	{
		printf ("%d failure(s)\n", failures);
		return 1;
	}
	printf ("PASS Quake's bosses: %d frame functions against Quake 1.06's progs, light styles, "
		"finale text (#1275)\n", (int)(sizeof(ref) / sizeof(ref[0])));
	return 0;
}

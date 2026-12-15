/*
 * Gate test for engine/h2shared/texteff.c: the jsHexen2 TextEff/ naming,
 * sequence loading and the blood screen's timing (#808).
 *
 * The loader is a fake that records every name it is asked for and "finds"
 * only the names a case plants, so the exact probe sequence is asserted:
 * jsHexen2 looks up "TextEff/caust%02i" and then "TextEff/caust%i", and a
 * sequence ends at the first frame found under neither.  Which file each name
 * resolves to (png, tga, jpg, pcx; any case) is img_load.c's, covered by
 * engine/tests/img_load/imgcheck.c's TextEff case.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "texteff.h"

static int	failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) \
		{ \
			fprintf(stderr, "texteff: " __VA_ARGS__); \
			fputc('\n', stderr); \
			failures++; \
		} \
	} while (0)

/* --- the fake loader ---------------------------------------------------- */

#define MAX_NAMES	256

typedef struct
{
	const char	*present[MAX_NAMES];	/* NULL-terminated */
	char		asked[MAX_NAMES][64];
	int		numasked;
} fakefs_t;

static unsigned int FakeLoad (const char *name, void *vctx)
{
	fakefs_t	*fs = (fakefs_t *) vctx;
	int		i;

	if (fs->numasked < MAX_NAMES)
		snprintf (fs->asked[fs->numasked], sizeof(fs->asked[0]), "%s", name);
	fs->numasked++;
	for (i = 0; fs->present[i]; i++)
	{
		if (!strcmp (fs->present[i], name))
			return 1000 + (unsigned int) i;	/* a handle that says which name won */
	}
	return 0;
}

static void FakeReset (fakefs_t *fs, const char **present)
{
	int	i;

	memset (fs, 0, sizeof(*fs));
	for (i = 0; present[i] && i < MAX_NAMES - 1; i++)
		fs->present[i] = present[i];
}

/* --- cases ------------------------------------------------------------- */

static void TestFrameNames (void)
{
	char	buf[64];

	CHECK (TextEff_FrameName (buf, sizeof(buf), "caust", 5, 0) == 1 &&
	       !strcmp (buf, "TextEff/caust05"), "variant 0 of 5 is %s", buf);
	CHECK (TextEff_FrameName (buf, sizeof(buf), "caust", 5, 1) == 1 &&
	       !strcmp (buf, "TextEff/caust5"), "variant 1 of 5 is %s", buf);
	CHECK (TextEff_FrameName (buf, sizeof(buf), "cross", 0, 1) == 1 &&
	       !strcmp (buf, "TextEff/cross0"), "variant 1 of 0 is %s", buf);
	/* From 10 up the two spellings are one name: variant 1 says so. */
	CHECK (TextEff_FrameName (buf, sizeof(buf), "blood", 12, 0) == 1 &&
	       !strcmp (buf, "TextEff/blood12"), "variant 0 of 12 is %s", buf);
	CHECK (TextEff_FrameName (buf, sizeof(buf), "blood", 12, 1) == 0,
	       "variant 1 of 12 must report a repeat");
	/* Truncation still terminates. */
	CHECK (TextEff_FrameName (buf, 6, "caust", 1, 0) == 1 && strlen (buf) == 5,
	       "a short buffer is not terminated: '%s'", buf);
}

/* The order jsHexen2 probes in: padded first, plain second, per frame. */
static void TestProbeOrder (void)
{
	static const char *present[] = { "TextEff/caust00", "TextEff/caust1", NULL };
	fakefs_t	fs;
	unsigned int	out[8];
	int		n;

	FakeReset (&fs, present);
	n = TextEff_LoadSequence ("caust", out, 8, FakeLoad, &fs);
	CHECK (n == 2, "caust00 + caust1 loaded %d frames, want 2", n);
	CHECK (out[0] == 1000 && out[1] == 1001, "frame handles %u %u", out[0], out[1]);
	/* caust00 (hit); caust01 (miss), caust1 (hit); caust02, caust2 (miss) */
	CHECK (fs.numasked == 5, "%d probes, want 5", fs.numasked);
	if (fs.numasked == 5)
	{
		CHECK (!strcmp (fs.asked[0], "TextEff/caust00"), "probe 0 %s", fs.asked[0]);
		CHECK (!strcmp (fs.asked[1], "TextEff/caust01"), "probe 1 %s", fs.asked[1]);
		CHECK (!strcmp (fs.asked[2], "TextEff/caust1"), "probe 2 %s", fs.asked[2]);
		CHECK (!strcmp (fs.asked[3], "TextEff/caust02"), "probe 3 %s", fs.asked[3]);
		CHECK (!strcmp (fs.asked[4], "TextEff/caust2"), "probe 4 %s", fs.asked[4]);
	}
}

/* A padded name wins over a plain one for the same frame, and the plain one
 * is then never asked for. */
static void TestPaddedWins (void)
{
	static const char *present[] = { "TextEff/cross03", "TextEff/cross3", NULL };
	fakefs_t	fs;

	FakeReset (&fs, present);
	CHECK (TextEff_LoadFrame ("cross", 3, FakeLoad, &fs) == 1000, "cross03 did not win");
	CHECK (fs.numasked == 1, "%d probes for a padded hit, want 1", fs.numasked);
}

/* The v38 pack: caust00-31, every one padded; the sequence stops at 32 and
 * asks for "caust32" once (no plain twin from 10 up). */
static void TestFullSet (void)
{
	static char	names[32][32];
	static const char *present[33];
	fakefs_t	fs;
	unsigned int	out[TEXTEFF_MAX_CAUSTICS];
	int		i, n;

	for (i = 0; i < 32; i++)
	{
		snprintf (names[i], sizeof(names[i]), "TextEff/caust%02i", i);
		present[i] = names[i];
	}
	present[32] = NULL;
	FakeReset (&fs, present);
	n = TextEff_LoadSequence ("caust", out, TEXTEFF_MAX_CAUSTICS, FakeLoad, &fs);
	CHECK (n == 32, "the v38 set loaded %d frames, want 32", n);
	CHECK (fs.numasked == 33, "%d probes for 32 frames, want 33", fs.numasked);
	CHECK (fs.numasked == 33 && !strcmp (fs.asked[32], "TextEff/caust32"),
	       "last probe %s", fs.asked[32]);
	/* A cap below the set stops at the cap without probing past it. */
	FakeReset (&fs, present);
	n = TextEff_LoadSequence ("caust", out, 8, FakeLoad, &fs);
	CHECK (n == 8 && fs.numasked == 8, "cap 8: %d frames, %d probes", n, fs.numasked);
}

/* No pack: nothing loads, frame 0 is probed under both names, and nothing
 * else.  This is the fallback: count 0 keeps every effect at its built-in
 * behaviour. */
static void TestAbsent (void)
{
	static const char *present[] = { NULL };
	fakefs_t	fs;
	unsigned int	out[4];

	FakeReset (&fs, present);
	CHECK (TextEff_LoadSequence ("blood", out, 4, FakeLoad, &fs) == 0, "an empty dir loaded frames");
	CHECK (fs.numasked == 2 && !strcmp (fs.asked[0], "TextEff/blood00") &&
	       !strcmp (fs.asked[1], "TextEff/blood0"), "absent probes: %d", fs.numasked);
	/* A gap ends the set: blood01 alone is not a sequence. */
	{
		static const char *gap[] = { "TextEff/blood01", NULL };

		FakeReset (&fs, gap);
		CHECK (TextEff_LoadSequence ("blood", out, 4, FakeLoad, &fs) == 0,
		       "a set with no frame 0 loaded frames");
	}
}

static void TestCausticFrame (void)
{
	CHECK (TextEff_CausticFrame (0.0, 32) == 0, "t=0");
	CHECK (TextEff_CausticFrame (1.0 / TEXTEFF_CAUSTIC_FPS + 1e-6, 32) == 1, "one frame in");
	CHECK (TextEff_CausticFrame (2.0, 32) == 0, "32 frames at 16 fps wrap at 2 s");
	CHECK (TextEff_CausticFrame (2.5, 32) == 8, "2.5 s is frame 8, got %d", TextEff_CausticFrame (2.5, 32));
	CHECK (TextEff_CausticFrame (1000.3, 7) >= 0 && TextEff_CausticFrame (1000.3, 7) < 7, "range");
	CHECK (TextEff_CausticFrame (5.0, 0) == 0, "no frames");
	CHECK (TextEff_CausticFrame (-1.0, 32) == 0, "negative time");
}

static int Near (float a, float b)
{
	return a - b < 1e-4f && b - a < 1e-4f;
}

static void TestBlood (void)
{
	texteff_blood_t	b;

	/* Amounts. */
	CHECK (TextEff_BloodAmount (20, 0) == 0.0f, "armor-only hit draws blood");
	CHECK (Near (TextEff_BloodAmount (0, 1), 0.525f), "smallest hit");
	CHECK (Near (TextEff_BloodAmount (0, 10), 0.75f), "10 health");
	CHECK (Near (TextEff_BloodAmount (0, 20), 1.0f), "20 health is full");
	CHECK (Near (TextEff_BloodAmount (5, 400), 1.0f), "a huge hit is capped");

	/* Fresh state: nothing shows. */
	TextEff_BloodReset (&b);
	CHECK (TextEff_BloodStrength (&b, 10.0, 1.0f) == 0.0f, "reset state shows");

	/* A hit fades linearly over the duration. */
	TextEff_BloodHit (&b, 10.0, 0.8f, 2.0f, 5);
	CHECK (b.pick == 5, "first hit took pick %d", b.pick);
	CHECK (Near (TextEff_BloodStrength (&b, 10.0, 2.0f), 0.8f), "at the hit");
	CHECK (Near (TextEff_BloodStrength (&b, 11.0, 2.0f), 0.4f), "halfway");
	CHECK (TextEff_BloodStrength (&b, 12.0, 2.0f) == 0.0f, "gone after the duration");
	CHECK (TextEff_BloodStrength (&b, 9.0, 2.0f) == 0.0f, "a hit in the future (last map) shows");
	CHECK (TextEff_BloodStrength (&b, 10.5, 0.0f) == 0.0f, "zero duration shows");

	/* A second hit while the first is still above half keeps its image, and
	 * strength is the larger of what was left and the new amount. */
	TextEff_BloodHit (&b, 10.4, 0.25f, 2.0f, 9);
	CHECK (b.pick == 5, "a hit while the image was still strong changed it to %d", b.pick);
	CHECK (Near (b.strength, 0.64f), "strength %f, want 0.64 (left)", b.strength);
	/* One after it has faded below half takes the new image. */
	TextEff_BloodHit (&b, 11.5, 0.5f, 2.0f, 9);
	CHECK (b.pick == 9, "a hit after the fade kept pick %d", b.pick);
	CHECK (Near (b.strength, 0.5f), "strength %f, want 0.5 (new)", b.strength);
	/* A zero amount (armor only) changes nothing. */
	TextEff_BloodHit (&b, 11.6, 0.0f, 2.0f, 3);
	CHECK (b.pick == 9 && b.start == 11.5, "an armor-only hit restarted the fade");
}

/* The caustic frames are re-centred so their mean luminance lands on 128
 * (the shader's 0.5), with the spread kept and clamped at the ends. */
static void TestCenterOnMean (void)
{
	unsigned char	a[4 * 4], b[4 * 4];
	double		sum = 0.0, count = 0.0, s2 = 0.0, c2 = 0.0;
	int		i;

	for (i = 0; i < 4; i++)
	{
		a[i * 4 + 0] = a[i * 4 + 1] = a[i * 4 + 2] = (unsigned char) (150 + 20 * i);	/* 150..210 */
		b[i * 4 + 0] = b[i * 4 + 1] = b[i * 4 + 2] = (unsigned char) (160 + 20 * i);	/* 160..220 */
		a[i * 4 + 3] = b[i * 4 + 3] = 255;
	}
	/* the mean is the whole set's: (180 + 190) / 2 = 185 */
	TextEff_MeanLuma (a, 4, &sum, &count);
	TextEff_MeanLuma (b, 4, &sum, &count);
	CHECK (count == 8.0 && sum / count > 184.99 && sum / count < 185.01, "set mean %f", sum / count);
	TextEff_CenterOnMean (a, 4, sum / count);
	TextEff_CenterOnMean (b, 4, sum / count);
	CHECK (a[0] == 93 && a[12] == 153 && b[0] == 103 && b[12] == 163, "shift by -57: %d %d %d %d",
	       a[0], a[12], b[0], b[12]);
	CHECK (a[3] == 255, "alpha is not shifted");
	TextEff_MeanLuma (a, 4, &s2, &c2);
	TextEff_MeanLuma (b, 4, &s2, &c2);
	CHECK (s2 / c2 > 127.99 && s2 / c2 < 128.01, "re-centred mean %f", s2 / c2);
	/* clamped, not wrapped */
	a[0] = 250;
	TextEff_CenterOnMean (a, 1, 10.0);
	CHECK (a[0] == 255, "a texel past 255 wrapped to %d", a[0]);
	a[0] = 5;
	TextEff_CenterOnMean (a, 1, 250.0);
	CHECK (a[0] == 0, "a texel below 0 wrapped to %d", a[0]);
	/* a nonsense mean leaves the frame alone */
	a[0] = 77;
	TextEff_CenterOnMean (a, 1, 0.0 / 0.0);
	CHECK (a[0] == 77, "a NaN mean moved the texel");
}

/* The client's generator: deterministic, never stuck at 0, and not libc's. */
static void TestRand (void)
{
	unsigned int	s = 1, t = 1, z = 0, v, w;
	int		i, same = 1;

	srand (12345);
	v = (unsigned int) rand ();
	srand (12345);
	for (i = 0; i < 100; i++)
	{
		if (TextEff_Rand (&s) != TextEff_Rand (&t))
			same = 0;
	}
	w = (unsigned int) rand ();
	CHECK (same, "two generators from one seed disagree");
	CHECK (v == w, "TextEff_Rand moved libc's rand () stream");
	CHECK (TextEff_Rand (&z) != 0 && z != 0, "a zero state stays zero");
	CHECK (s != 1, "the state did not advance");
}

int main (void)
{
	TestFrameNames ();
	TestProbeOrder ();
	TestPaddedWins ();
	TestFullSet ();
	TestAbsent ();
	TestCausticFrame ();
	TestBlood ();
	TestCenterOnMean ();
	TestRand ();

	if (failures)
	{
		fprintf (stderr, "texteff: %d failure(s)\n", failures);
		return 1;
	}
	printf ("texteff: all checks passed\n");
	return 0;
}

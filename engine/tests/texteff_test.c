/*
 * Gate test for engine/rust/src/texteff.rs: the jsHexen2 TextEff/ naming,
 * sequence loading and the blood screen's timing (#808).
 *
 * The fake loader distinguishes a missing frame, a failed load and a
 * working alternative spelling.  Which file each name resolves to
 * (raw dds, png, tga, jpg, pcx; any case) is img_load.c's, covered by
 * engine/tests/img_load/imgcheck.c's TextEff case.
 */
#include <limits.h>
#include <math.h>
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
	const char	*unreadable;
} fakefs_t;

static unsigned int FakeLoad (const char *name, void *vctx)
{
	fakefs_t	*fs = (fakefs_t *) vctx;
	int		i;

	if (fs->unreadable && !strcmp (fs->unreadable, name))
		return 0;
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
	       !strcmp (buf, "TextEff/caust5"), "variant 0 of 5 is %s", buf);
	CHECK (TextEff_FrameName (buf, sizeof(buf), "caust", 5, 1) == 1 &&
	       !strcmp (buf, "TextEff/caust05"), "variant 1 of 5 is %s", buf);
	CHECK (TextEff_FrameName (buf, sizeof(buf), "cross", 0, 1) == 1 &&
	       !strcmp (buf, "TextEff/cross00"), "variant 1 of 0 is %s", buf);
	/* From 10 up the two spellings are one name: variant 1 says so. */
	CHECK (TextEff_FrameName (buf, sizeof(buf), "blood", 12, 0) == 1 &&
	       !strcmp (buf, "TextEff/blood12"), "variant 0 of 12 is %s", buf);
	CHECK (TextEff_FrameName (buf, sizeof(buf), "blood", 12, 1) == 0,
	       "variant 1 of 12 must report a repeat");
	CHECK (TextEff_FrameName (buf, sizeof(buf), "blood", INT_MIN, 1) == 0 &&
	       !strcmp (buf, "TextEff/blood-2147483648"), "negative repeat is %s", buf);
	/* Truncation still terminates. */
	CHECK (TextEff_FrameName (buf, 6, "caust", 1, 0) == 1 && strlen (buf) == 5,
	       "a short buffer is not terminated: '%s'", buf);
	CHECK (TextEff_FrameName (buf, sizeof("TextEff/caust0"), "caust", 5, 1) == 1 &&
	       !strcmp (buf, "TextEff/caust0"), "truncated padded suffix is %s", buf);
	CHECK (TextEff_FrameName (NULL, 0, "cross", 0, 0) == 0, "zero capacity reports no name");
}

static void TestSequence (const char *base, int pack_count, int max)
{
	char		names[MAX_NAMES][32];
	const char	*present[MAX_NAMES];
	unsigned int	out[MAX_NAMES];
	fakefs_t	fs;
	int		i, n;

	/* The complete v38 pack, then a set filling the extended range. */
	for (i = 0; i <= max; i++)
		snprintf (names[i], sizeof(names[i]), "TextEff/%s%02i", base, i);
	for (i = 0; i < pack_count; i++)
		present[i] = names[i];
	present[i] = NULL;
	FakeReset (&fs, present);
	n = TextEff_LoadSequence (base, out, max, FakeLoad, &fs);
	CHECK (n == pack_count, "v38 %s loaded %d, want %d", base, n, pack_count);
	for (i = pack_count; i <= max; i++)
		present[i] = names[i];
	present[max+1] = NULL;
	FakeReset (&fs, present);
	n = TextEff_LoadSequence (base, out, max, FakeLoad, &fs);
	CHECK (n == max, "%s cap: loaded %d, want %d", base, n, max);
	for (i = 0; i < n; i++)
		CHECK (out[i] == 1000u + i, "%s frame %d duplicated or reordered", base, i);

	/* 0 + 2, a broken frame, the final slot and a name just out of range.
	 * Put both spellings of 2 in the pack, padded first on disk. */
	snprintf (names[1], sizeof(names[1]), "TextEff/%s2", base);
	present[0] = names[max-1];
	present[1] = names[2];
	present[2] = names[0];
	present[3] = names[1];
	present[4] = names[3];
	present[5] = names[max];
	present[6] = NULL;
	FakeReset (&fs, present);
	fs.unreadable = names[3];
	n = TextEff_LoadSequence (base, out, max, FakeLoad, &fs);
	CHECK (n == 3 && out[0] == 1002 && out[1] == 1003 && out[2] == 1000,
	       "%s: gaps, plain precedence or cap", base);
	/* No 0. A broken plain image falls through to the padded image. */
	present[2] = names[1];
	present[3] = NULL;
	FakeReset (&fs, present);
	fs.unreadable = names[1];
	n = TextEff_LoadSequence (base, out, max, FakeLoad, &fs);
	CHECK (n == 2 && out[0] == 1001 && out[1] == 1000, "%s: missing 0 or fallback", base);
	CHECK (TextEff_LoadSequence (base, NULL, max, FakeLoad, &fs) == 2,
	       "%s: deferred loader count", base);
	present[0] = NULL;
	FakeReset (&fs, present);
	CHECK (!TextEff_LoadSequence (base, out, max, FakeLoad, &fs), "%s: empty pack", base);
}

static void TestCausticFrame (void)
{
	int js = TEXTEFF_CAUSTIC_JS;

	CHECK (TextEff_CausticFrame (0.0, 32, 1) == 0, "t=0");
	CHECK (TextEff_CausticFrame (1.0 / 16 + 1e-6, 32, 1) == 1, "one frame in");
	CHECK (TextEff_CausticFrame (2.0, 32, 1) == 0, "32 frames at 16 fps wrap at 2 s");
	CHECK (TextEff_CausticFrame (2.5, 32, 1) == 8, "2.5 s at 16 fps");
	CHECK (TextEff_CausticFrame (1000.3, 7, 1) == 2, "native 7-frame loop");
	CHECK (TextEff_CausticFrame (0.25, 32, 0) == 0, "procedural mode");
	CHECK (TextEff_CausticFrame (0.25, 8, js) == 2, "8 frames over one second");
	CHECK (TextEff_CausticFrame (2.5, 32, js) == 16, "32 frames over one second");
	CHECK (TextEff_CausticFrame (0.999, 32, js) == 31 &&
	       TextEff_CausticFrame (1.0, 32, js) == 0, "last frame and one-second wrap");
	CHECK (TextEff_CausticFrame (9.5, 3, js) == 1, "three loaded frames in a sparse set");
	CHECK (TextEff_CausticFrame (5.0, 0, js) == 0, "no frames");
	CHECK (TextEff_CausticFrame (-1.0, 32, js) == 0, "negative time");
}

static void TestTileDetail (void)
{
	CHECK (TextEff_DetailRepeats (-5) == 1 && TextEff_DetailRepeats (0) == 1 &&
	       TextEff_DetailRepeats (NAN) == 1, "minimum repeats");
	CHECK (TextEff_DetailRepeats (3.99f) == 3 && TextEff_DetailRepeats (1e30f) == 64,
	       "truncate and bound repeat count before converting to int");
	CHECK (!TextEff_DetailMaterial (TextEff_SurfaceClass ("RTEX083b")) &&
	       !TextEff_DetailMaterial (TextEff_SurfaceClass ("evilTex")) &&
	       !TextEff_DetailMaterial (TextEff_SurfaceClass ("rtex099")) &&
	       !TextEff_DetailMaterial (TextEff_SurfaceClass ("ttex247")),
	       "glass, polished and both rusted metals stay smooth without shine maps");
	CHECK (TextEff_DetailMaterial (TextEff_SurfaceClass ("wood")) &&
	       TextEff_DetailMaterial (TextEff_AnimSurfaceClass ("+3wat")) &&
	       TextEff_DetailMaterial (TextEff_SurfaceClass ("marble")) &&
	       TextEff_DetailMaterial (TextEff_SurfaceClass ("rtex126")),
	       "ordinary and second-chain materials retain grain");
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
	TextEff_BloodHit (&b, 1, 10.0, 0, 12, 2.0f, 5);
	CHECK (b.pick == 5, "first hit took pick %d", b.pick);
	CHECK (Near (TextEff_BloodStrength (&b, 10.0, 2.0f), 0.8f), "at the hit");
	CHECK (Near (TextEff_BloodStrength (&b, 11.0, 2.0f), 0.4f), "halfway");
	CHECK (TextEff_BloodStrength (&b, 12.0, 2.0f) == 0.0f, "gone after the duration");
	CHECK (TextEff_BloodStrength (&b, 9.0, 2.0f) == 0.0f, "a hit in the future (last map) shows");
	CHECK (TextEff_BloodStrength (&b, 10.5, 0.0f) == 0.0f, "zero duration shows");

	/* A second hit while the first is still above half keeps its image, and
	 * strength is the larger of what was left and the new amount. */
	TextEff_BloodHit (&b, 1, 10.4, 0, 1, 2.0f, 9);
	CHECK (b.pick == 5, "a hit while the image was still strong changed it to %d", b.pick);
	CHECK (Near (b.strength, 0.64f), "strength %f, want 0.64 (left)", b.strength);
	/* One after it has faded below half takes the new image. */
	TextEff_BloodHit (&b, 1, 11.5, 0, 1, 2.0f, 9);
	CHECK (b.pick == 9, "a hit after the fade kept pick %d", b.pick);
	CHECK (Near (b.strength, 0.525f), "strength %f, want 0.525 (new)", b.strength);
	/* A zero amount (armor only) changes nothing. */
	TextEff_BloodHit (&b, 1, 11.6, 20, 0, 2.0f, 3);
	CHECK (b.pick == 9 && b.start == 11.5, "an armor-only hit restarted the fade");
	CHECK (Near (TextEff_BloodFrame (&b, 1, 11.5, 0.5, 2, 0.5f), 0.2625f),
	       "native opacity is a multiplier");
	CHECK (Near (TextEff_BloodFrame (&b, 1, 11.5, 0.5, 2, 0.5f), 0.2625f),
	       "native fade moved with a paused game clock");
}

static void TestJsBlood (void)
{
	texteff_blood_t	b;
	int		js = TEXTEFF_BLOOD_JS;

	TextEff_BloodReset (&b);
	TextEff_BloodHit (&b, js, 10, 20, 0, 4, 5);
	CHECK (b.pick == 5 && Near (TextEff_BloodFrame (&b, js, 10, 1, 4, 0.9f), 0.9f),
	       "armour-only damage must start a capped splatter before the first decay");
	CHECK (Near (TextEff_BloodFrame (&b, js, 10, 1, 2, 0.9f), 0.75f),
	       "paused draw must advance; duration is sampled on hit");
	CHECK (!TextEff_BloodFrame (&b, 0, 10, 1, 2, 1), "off switch drew blood");
	CHECK (Near (TextEff_BloodFrame (&b, js, 90, 1, 4, 1), 0.5f),
	       "disabled draw or game clock jump consumed time");
	CHECK (!TextEff_BloodFrame (&b, js, 90, 1, 4, 0), "zero cap drew blood");
	CHECK (!TextEff_BloodFrame (&b, js, 90, 1, 4, 1), "expired splatter reappeared");

	TextEff_BloodHit (&b, js, 91, 0, 40, 2, 7);
	CHECK (b.pick == 7 && Near (TextEff_BloodFrame (&b, js, 91, 0.1, 2, 1), 0.5f),
	       "a two-second hit starts at half opacity");
	TextEff_BloodHit (&b, js, 91, 0, 1, 2, 3);
	CHECK (b.pick == 3 && Near (TextEff_BloodFrame (&b, js, 91, 0.1, 2, 1), 0.5f),
	       "rapid light hit must reroll and restart like a heavy hit");
	TextEff_BloodHit (&b, js, 91, 0, 0, 4, 9);
	CHECK (b.pick == 9 && Near (TextEff_BloodFrame (&b, js, 91, 0.1, 4, 1), 1),
	       "every damage message rerolls");
	TextEff_BloodReset (&b);
	CHECK (!TextEff_BloodFrame (&b, js, 0, 0.1, 4, 1), "old map's splatter survived");
	TextEff_BloodHit (&b, js, 1, 0, 10, 0, 3);
	CHECK (!TextEff_BloodFrame (&b, js, 1, 0.1, 4, 1), "zero duration drew blood");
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

/* --- #809: surface classes, rules, uv maths, chrome ----------------------- */

/* Every name jsHexen2.exe's Mod_LoadFaces compares, with the class the
 * disassembly gives it (the match's jump target's store to surf+0x58). */
static const struct { const char *name; int cls; } surf_cases[] = {
	{ "rtex199", 1 }, { "rtex018", 2 }, { "rtex083", 3 }, { "rtex467", 3 },
	{ "rtex105", 4 }, { "eviltex", 4 }, { "rtex386", 4 }, { "rtex201", 4 },
	{ "rtex099", 5 }, { "rtex054", 5 }, { "rtex120", 5 }, { "rtex121", 5 },
	{ "rtex011", 5 }, { "rtex012", 5 }, { "rtex072", 5 }, { "rtex104", 5 },
	{ "rtex073", 6 }, { "rtex075", 6 }, { "rtex094", 6 }, { "rtex096", 6 },
	{ "rtex102", 6 }, { "rtex103", 6 }, { "rtex100", 6 }, { "rtex119", 6 },
	{ "ttex247", 6 },
	{ "+0air", 7 }, { "+0fire", 7 }, { "+0steam", 7 }, { "+0tria", 7 }, { "+0wat", 7 },
	{ "+aair", 7 }, { "+afire", 7 }, { "+asteam", 7 }, { "+atria", 7 }, { "+awat", 7 },
	{ "mtex481", 7 }, { "mtex482", 7 }, { "rtex015", 7 }, { "rtex047", 7 },
	{ "rtex085", 7 }, { "rtex518", 7 },
	{ "ttex376", 8 }, { "ttex386", 8 }, { "ttex387", 8 }, { "ttex388", 8 },
	{ "ttex389", 8 }, { "ttex390", 8 }, { "ttex391", 8 }, { "ttex392", 8 },
	{ "marble", 9 }, { "rpal316", 9 }, { "rpal317", 9 }, { "rpal318", 9 },
	{ "rpal319", 9 }, { "rpal320", 9 }, { "rtex010", 9 }, { "rtex074", 9 },
	{ "rtex095", 9 }, { "rtex097", 9 }, { "rtex122", 9 },
	{ "celtbrown", 10 }, { "mtex510", 10 }, { "rpal239", 10 },
	{ "rpal281", 10 }, { "rpal282", 10 }, { "rpal314", 10 }, { "rpal315", 10 },
	{ "rtex123", 10 }, { "rtex126", 10 }, { "rtex129", 10 }, { "rtex130", 10 },
	{ "rtex131", 10 }, { "rtex348", 10 }, { "rtex466", 10 }, { "rtex513", 10 },
	{ "rtex514", 10 }, { "rtex520", 10 }, { "thronetex1", 10 },
	/* the prefix rule's consequences */
	{ "marbleseam", 9 },	/* "marble" is compared first */
	{ "RTEX126", 10 },	/* any case */
	{ "rtex1261", 10 },	/* a prefix, not a whole name */
	{ "+0water", 7 },
	{ "rtex12", 0 }, { "rtex999", 0 }, { "", 0 },
	{ "sky4", 0 }, { "skyrtex126", 0 },	/* sky names never shine */
	{ "*rtex078", 0 }, { "*lowlight", 0 },	/* nor liquids */
	{ NULL, 0 }
};

static void TestSurfaceClass (void)
{
	int	i;

	for (i = 0; surf_cases[i].name; i++)
		CHECK (TextEff_SurfaceClass (surf_cases[i].name) == surf_cases[i].cls,
		       "class of \"%s\" is %d, want %d", surf_cases[i].name,
		       TextEff_SurfaceClass (surf_cases[i].name), surf_cases[i].cls);
	CHECK (TextEff_SurfaceClass (NULL) == 0, "NULL name must have no class");

	/* Animation frames take their sequence's first frame's class. */
	CHECK (TextEff_SurfaceClass ("+3wat") == 0, "jsHexen2 itself gives \"+3wat\" no class");
	CHECK (TextEff_AnimSurfaceClass ("+3wat") == 7, "frame 3 of +0wat must keep class 7");
	CHECK (TextEff_AnimSurfaceClass ("+cwat") == 7, "alternate frame c of +awat must keep class 7");
	CHECK (TextEff_AnimSurfaceClass ("+5tria") == 7, "frame 5 of +0tria must keep class 7");
	CHECK (TextEff_AnimSurfaceClass ("+3misc") == 0, "an unlisted sequence has no class");
	CHECK (TextEff_AnimSurfaceClass ("rtex126") == 10, "a plain name is classified as itself");
	/* a texture_t name may fill its 16 bytes with no terminator */
	{
		char	full[17] = "+9wat56789abcdef";

		full[16] = 'X';		/* must not be read */
		CHECK (TextEff_AnimSurfaceClass (full) == 7, "a 16-byte +9wat... name must be class 7");
	}
}

static void TestSurfaceRules (void)
{
	const texeff_surfrule_t	*r;
	unsigned int		all = (1u << TEXEFF_MAP_COUNT) - 1;
	int			c;

	CHECK (TextEff_SurfaceRule (0) == NULL, "class 0 has no rule");
	CHECK (TextEff_SurfaceRule (TEXEFF_SURF_COUNT) == NULL, "out of range has no rule");
	for (c = 1; c < TEXEFF_SURF_COUNT; c++)
		CHECK (TextEff_SurfaceRule (c) != NULL, "class %d has no rule", c);

	/* shine groups and first maps, the shiny pass's switch */
	r = TextEff_SurfaceRule (1);
	CHECK (r->shiny_group == TEXEFF_SHINY_GLASS && r->shiny_maps[0] == TEXEFF_MAP_SHINY &&
	       r->shiny_maps[1] == TEXEFF_MAP_NONE && r->rusty_group == TEXEFF_RUSTY_NONE,
	       "class 1: glass alpha/scale, TextEff/shiny alone, no overlay");
	r = TextEff_SurfaceRule (3);
	CHECK (r->rusty_group == TEXEFF_RUSTY_GLASS && r->overlay_maps[0] == TEXEFF_MAP_SCRATCHGLASS2,
	       "class 3: scratchglass2 at gl_rustyglassscale");
	r = TextEff_SurfaceRule (4);
	CHECK (r->shiny_group == TEXEFF_SHINY_METAL && r->shiny_maps[0] == TEXEFF_MAP_SHINY2 &&
	       r->shiny_maps[1] == TEXEFF_MAP_SHINY3 && r->rusty_group == TEXEFF_RUSTY_NONE,
	       "class 4: metal, shiny2 then shiny3, no overlay");
	for (c = 5; c <= 6; c++)
	{
		r = TextEff_SurfaceRule (c);
		CHECK (r->shiny_group == TEXEFF_SHINY_RUSTED && r->rusty_group == TEXEFF_RUSTY_METAL,
		       "class %d: rusted metal shine, gl_rustymetalscale overlay", c);
	}
	CHECK (TextEff_SurfaceRule (5)->overlay_maps[0] == TEXEFF_MAP_RUSTMETAL &&
	       TextEff_SurfaceRule (6)->overlay_maps[0] == TEXEFF_MAP_RUSTMETAL2,
	       "class 5 starts at rustmetal, 6 at rustmetal2");
	r = TextEff_SurfaceRule (7);
	CHECK (r->shiny_group == TEXEFF_SHINY_STONE && r->shiny_maps[0] == TEXEFF_MAP_SHINY3 &&
	       r->rusty_group == TEXEFF_RUSTY_NONE, "class 7: gl_shinyalpha, shiny3, no overlay");
	for (c = 8; c <= 9; c++)
		CHECK (TextEff_SurfaceRule (c)->shiny_group == TEXEFF_SHINY_CRACKED &&
		       TextEff_SurfaceRule (c)->rusty_group == TEXEFF_RUSTY_STONE,
		       "class %d: cracked shine, gl_rustyscale overlay", c);
	r = TextEff_SurfaceRule (10);
	CHECK (r->shiny_group == TEXEFF_SHINY_STONE && r->overlay_maps[0] == TEXEFF_MAP_CRACKSTONE3 &&
	       r->overlay_maps[1] == TEXEFF_MAP_CRACKSTONE2 && r->overlay_maps[2] == TEXEFF_MAP_CRACKSTONE,
	       "class 10: crackstone3, then 2, then crackstone");

	/* fallbacks, as the exe's tests of each handle */
	CHECK (TextEff_PickMap (TextEff_SurfaceRule (4)->shiny_maps, 2, all) == TEXEFF_MAP_SHINY2,
	       "metal prefers shiny2");
	CHECK (TextEff_PickMap (TextEff_SurfaceRule (4)->shiny_maps, 2, 1u << TEXEFF_MAP_SHINY3) == TEXEFF_MAP_SHINY3,
	       "metal falls back to shiny3");
	CHECK (TextEff_PickMap (TextEff_SurfaceRule (1)->shiny_maps, 2, all & ~(1u << TEXEFF_MAP_SHINY)) == TEXEFF_MAP_NONE,
	       "glass has no fallback for a missing TextEff/shiny");
	CHECK (TextEff_PickMap (TextEff_SurfaceRule (6)->overlay_maps, 3, 1u << TEXEFF_MAP_RUSTMETAL) == TEXEFF_MAP_RUSTMETAL,
	       "class 6 falls back to rustmetal");
	CHECK (TextEff_PickMap (TextEff_SurfaceRule (10)->overlay_maps, 3, 1u << TEXEFF_MAP_CRACKSTONE) == TEXEFF_MAP_CRACKSTONE,
	       "class 10 falls back to crackstone");
	CHECK (TextEff_PickMap (TextEff_SurfaceRule (2)->overlay_maps, 3, all & ~(1u << TEXEFF_MAP_SCRATCHGLASS)) == TEXEFF_MAP_NONE,
	       "class 2 has nothing but scratchglass (the v38 pack ships only scratchglass2)");
	CHECK (TextEff_PickMap (TextEff_SurfaceRule (10)->overlay_maps, 3, 0) == TEXEFF_MAP_NONE,
	       "no pack, no overlay");

	CHECK (!strcmp (TextEff_MapName (TEXEFF_MAP_SHINY), "shiny") &&
	       !strcmp (TextEff_MapName (TEXEFF_MAP_SCRATCHGLASS2), "scratchglass2") &&
	       !strcmp (TextEff_MapName (TEXEFF_MAP_SHINYMODEL2), "shinymodel2") &&
	       !strcmp (TextEff_MapName (TEXEFF_MAP_SHINYWATER), "shinywater") &&
	       TextEff_MapName (TEXEFF_MAP_COUNT) == NULL && TextEff_MapName (-1) == NULL,
	       "map names are jsHexen2's TextEff/ lookups");
}

static void TestClamps (void)
{
	float	nan = 0.0f / 0.0f;

	CHECK (Near (TextEff_ShinyAlpha (0.6f), 0.6f), "alpha 0.6 stays");
	CHECK (Near (TextEff_ShinyAlpha (0.1f), 0.1f), "alpha 0.1 stays");
	CHECK (Near (TextEff_ShinyAlpha (0.0f), 0.1f), "alpha floors at 0.1");
	CHECK (Near (TextEff_ShinyAlpha (-3.0f), 0.1f), "a negative alpha floors at 0.1");
	CHECK (Near (TextEff_ShinyAlpha (nan), 0.1f), "a NaN alpha floors at 0.1");
	CHECK (Near (TextEff_RustyScale (0.5f), 0.5f), "scale 0.5 stays");
	CHECK (Near (TextEff_RustyScale (0.01f), 0.1f), "scale clamps up to 0.1");
	CHECK (Near (TextEff_RustyScale (40.0f), 16.0f), "scale clamps down to 16");
	CHECK (Near (TextEff_RustyScale (nan), 0.1f), "a NaN scale is 0.1");
}

static void TestShinyUV (void)
{
	const float	up[3] = { 0.0f, 0.0f, 1.0f };
	float		uv[2];

	/* straight down at a floor: r along N, both terms (1 - f) */
	{
		const float	view[3] = { 0.0f, 0.0f, 5.0f };

		TextEff_ShinyUV (view, up, 0.5f, 1, 2.0f, uv);
		CHECK (Near (uv[0], 1.0f) && Near (uv[1], 1.0f),
		       "floor seen from above: (%g, %g), want (1, 1)", uv[0], uv[1]);
	}
	/* 45 degrees off +x, unnormalized: r = (-0.2 v.x, 0, 2 d - 0.2 v.z),
	 * s reads r.y (0), t reads r.x through |round (N)|.zxy */
	{
		const float	view[3] = { 1.0f, 0.0f, 1.0f };
		float		vx = 0.70710678f;

		TextEff_ShinyUV (view, up, 0.5f, 0, 1.0f, uv);
		CHECK (Near (uv[0], 0.5f) && Near (uv[1], 0.5f + 0.2f * vx * 0.5f),
		       "floor at 45 degrees: (%g, %g), want (0.5, %g)", uv[0], uv[1], 0.5f + 0.2f * vx * 0.5f);
	}
	/* a wall facing +x: s reads r.z (N.yzx), t reads r.y (a.zxy = (0, 1, 0)) */
	{
		const float	east[3] = { 1.0f, 0.0f, 0.0f };
		const float	view[3] = { 1.0f, 0.0f, 1.0f };
		float		vz = 0.70710678f, d = 0.70710678f;

		TextEff_ShinyUV (view, east, 0.0f, 0, 3.0f, uv);
		CHECK (Near (uv[0], 3.0f) && Near (uv[1], 3.0f), "f 0 leaves only (1 - f) * scale");
		TextEff_ShinyUV (view, east, 1.0f, 0, 1.0f, uv);
		CHECK (Near (uv[0], 2.0f * d * 0.0f - 0.2f * vz) && Near (uv[1], 0.0f),
		       "east wall, f 1: (%g, %g), want (%g, 0)", uv[0], uv[1], -0.2f * vz);
	}
	/* round to nearest EVEN, as the exe's FISTP: a 0.5 component selects
	 * no axis.  N = (0.5, 0.5, 0.70710678): a = (0, 0, 1). */
	{
		const float	n[3] = { 0.5f, 0.5f, 0.70710678f };
		const float	view[3] = { 0.0f, 1.0f, 0.0f };
		float		d = 0.5f, rx = 2.0f * d * 0.5f;

		TextEff_ShinyUV (view, n, 1.0f, 0, 1.0f, uv);
		/* t = -(r . a.zxy) = -(r.x * a.z) = -rx with a = (0, 0, 1) */
		CHECK (Near (uv[1], -rx), "a 0.5 normal component must round to 0: t %g, want %g", uv[1], -rx);
	}
}

static const struct { const char *name; unsigned int bits; } chrome_cases[] = {
	{ "models/imp.mdl", TEXEFF_CHROME_MONSTER },
	{ "models/archer.mdl", TEXEFF_CHROME_MONSTER },
	{ "models/necro.mdl", TEXEFF_CHROME_MONSTER },
	{ "models/spider.mdl", TEXEFF_CHROME_MONSTERTOXIC },
	{ "models/golem_b.mdl", TEXEFF_CHROME_MONSTERSHINED },
	{ "models/g-head.mdl", TEXEFF_CHROME_MONSTERSHINED },
	{ "models/hydra.mdl", TEXEFF_CHROME_MONSTERWATER },
	{ "models/medusa2.mdl", TEXEFF_CHROME_MONSTERWATER },
	{ "models/athena.mdl", TEXEFF_CHROME_STATUE },
	{ "models/bellring.mdl", TEXEFF_CHROME_ARCYELLOW },
	{ "models/chest1.mdl", TEXEFF_CHROME_INTERIOR },
	{ "models/snowleopard.mdl", TEXEFF_CHROME_INTERIOR },	/* "models/snow" */
	{ "models/pot3.mdl", TEXEFF_CHROME_INTERIOR },
	{ "models/vorpal.mdl", TEXEFF_CHROME_PLAYERWPN },
	{ "models/sucwp2.mdl", TEXEFF_CHROME_PLAYERWPN },
	{ "models/crossbow.mdl", TEXEFF_CHROME_PLAYERWPN | TEXEFF_CHROME_ARCYELLOW },
	{ "models/gauntlet.mdl", 0 },
	{ "models/spllbook.mdl", 0 },
	{ "models/puzzle/keep1.mdl", TEXEFF_CHROME_PUZZLE },
	{ "models/puzzle.mdl", 0 },
	{ "models/i_hboost.mdl", TEXEFF_CHROME_HEALTH },
	{ "models/a_hboost.mdl", TEXEFF_CHROME_HEALTH },
	{ "models/i_bmana.mdl", TEXEFF_CHROME_BLUMANA },
	{ "models/i_gmana.mdl", TEXEFF_CHROME_GRNMANA },
	{ "models/i_btmana.mdl", TEXEFF_CHROME_REDMANA },
	{ "models/i_amulet.mdl", TEXEFF_CHROME_POWERUP },
	{ "models/a_glyph.mdl", TEXEFF_CHROME_POWERUP },
	{ "models/w_l2_c1.mdl", TEXEFF_CHROME_WEAPON },
	{ "MODELS/IMP.MDL", TEXEFF_CHROME_MONSTER },
	{ "progs/imp.mdl", 0 },
	{ "models/player.mdl", 0 },
	{ NULL, 0 }
};

static void TestModelChrome (void)
{
	const texeff_chromerule_t	*r;
	int	i;

	for (i = 0; chrome_cases[i].name; i++)
		CHECK (TextEff_ModelChrome (chrome_cases[i].name) == chrome_cases[i].bits,
		       "chrome bits of %s are 0x%x, want 0x%x", chrome_cases[i].name,
		       TextEff_ModelChrome (chrome_cases[i].name), chrome_cases[i].bits);
	CHECK (TextEff_ModelChrome (NULL) == 0, "NULL model has no chrome");

	CHECK (TextEff_ChromeRule (0) == NULL, "no bits, no rule");
	/* the crossbow: arcyellow is tested before the player's weapon bit */
	r = TextEff_ChromeRule (TextEff_ModelChrome ("models/crossbow.mdl"));
	CHECK (r && r->bit == TEXEFF_CHROME_ARCYELLOW && r->group == TEXEFF_CHROMEGROUP_INTERIOR &&
	       !strcmp (TextEff_ChromeScaleName (r->scale), "arcyellow"),
	       "the crossbow draws as arcyellow under gl_interior_chrome");
	r = TextEff_ChromeRule (TEXEFF_CHROME_PLAYERWPN);
	CHECK (r && r->group == TEXEFF_CHROMEGROUP_PLAYER && !strcmp (TextEff_ChromeScaleName (r->scale), "playerwpn"),
	       "player weapons: gl_player_chrome, gl_playerwpn_chromescale");
	r = TextEff_ChromeRule (TEXEFF_CHROME_MONSTERTOXIC);
	CHECK (r && r->map2 && Near (r->spin, 0.1f) && r->group == TEXEFF_CHROMEGROUP_MONSTER,
	       "toxic monsters: Shinymodel2, drifting at 0.1");
	r = TextEff_ChromeRule (TEXEFF_CHROME_MONSTERWATER);
	CHECK (r && r->map2 && Near (r->spin, 0.2f), "water monsters: Shinymodel2, drifting at 0.2");
	r = TextEff_ChromeRule (TEXEFF_CHROME_HEALTH);
	CHECK (r && r->map2 && r->spin == 0.0f && r->group == TEXEFF_CHROMEGROUP_BONUS, "health: Shinymodel2, still");
	r = TextEff_ChromeRule (TEXEFF_CHROME_PUZZLE);
	CHECK (r && r->group == TEXEFF_CHROMEGROUP_POWER && !strcmp (TextEff_ChromeScaleName (r->scale), "pazzles"),
	       "puzzle pieces: gl_power_chrome, gl_pazzles_chromescale");
	r = TextEff_ChromeRule (TEXEFF_CHROME_POWERUP | TEXEFF_CHROME_MONSTER);
	CHECK (r && r->bit == TEXEFF_CHROME_POWERUP, "the lowest tested bit decides");
	CHECK (TextEff_ChromeScaleName (TEXEFF_CHROME_SCALES) == NULL, "scale names stop at 16");
}

static void TestChromeUV (void)
{
	const float	zero[2] = { 0.0f, 0.0f };
	float		uv[2], drift[2];

	/* seen along its own normal (+x): r has no y or z, the map's centre */
	{
		const float	eye[3] = { 100.0f, 0.0f, 0.0f }, pos[3] = { 0.0f, 0.0f, 0.0f };
		const float	n[3] = { 1.0f, 0.0f, 0.0f };

		TextEff_ChromeUV (eye, pos, n, 2.0f, zero, uv);
		CHECK (Near (uv[0], 1.0f) && Near (uv[1], 1.0f), "head-on: (%g, %g), want (1, 1)", uv[0], uv[1]);
	}
	/* a top face seen from above: rz = 2 - 0.2 */
	{
		const float	eye[3] = { 0.0f, 0.0f, 10.0f }, pos[3] = { 0.0f, 0.0f, 0.0f };
		const float	n[3] = { 0.0f, 0.0f, 1.0f };
		const float	d2[2] = { 0.25f, 0.5f };

		TextEff_ChromeUV (eye, pos, n, 1.0f, d2, uv);
		CHECK (Near (uv[0], 0.5f + 0.25f) && Near (uv[1], 0.5f - 0.9f + 0.5f),
		       "top face: (%g, %g), want (0.75, 0.1)", uv[0], uv[1]);
	}
	TextEff_ChromeDrift (0.0f, 12.0, drift);
	CHECK (drift[0] == 0.0f && drift[1] == 0.0f, "no spin, no drift");
	TextEff_ChromeDrift (0.1f, 0.0, drift);
	CHECK (Near (drift[0], 0.5f) && Near (drift[1], 1.0f), "spin at t 0: (0.5, 1)");
	TextEff_ChromeDrift (0.2f, 5.0, drift);
	CHECK (Near (drift[0], (float) ((sin (1.0) + 1.0) * 0.5)) && Near (drift[1], (float) ((cos (1.0) + 1.0) * 0.5)),
	       "spin 0.2 at t 5");
}

int main (void)
{
	TestFrameNames ();
	TestSequence ("caust", 32, TEXTEFF_MAX_CAUSTICS);
	TestSequence ("cross", 18, TEXTEFF_MAX_CROSSHAIRS);
	TestSequence ("blood", 8, TEXTEFF_MAX_BLOOD);
	TestCausticFrame ();
	TestTileDetail ();
	TestBlood ();
	TestJsBlood ();
	TestCenterOnMean ();
	TestRand ();
	TestSurfaceClass ();
	TestSurfaceRules ();
	TestClamps ();
	TestShinyUV ();
	TestModelChrome ();
	TestChromeUV ();

	if (failures)
	{
		fprintf (stderr, "texteff: %d failure(s)\n", failures);
		return 1;
	}
	printf ("texteff: all checks passed\n");
	return 0;
}

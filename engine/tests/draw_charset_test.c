/*
 * Gate test for engine/rust/src/draw_charset.rs: the per-glyph swap behind
 * scr_conchars_yellow.
 *
 * The stock red glyphs are Raven's art and do not ship in the tree (only
 * their hashes do), so the swap rules are exercised with Charset_Remap on a
 * synthetic atlas, and the real tables are checked for what can be checked
 * without retail data: the hash agrees with tools/gen_conchars_yellow.py, and
 * a charset that already carries the yellow art (Storm over Thyrion, Wheel
 * of Karma) comes through untouched.
 *
 * With HEXEN2_CONCHARS set to a stock 32768-byte conchars.lmp (extracted from
 * retail pak0.pak), the test also proves the real thing: every redrawn glyph
 * is swapped and the upper half comes out byte-for-byte Inky's.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "draw_charset.h"
#include "conchars_yellow.h"

static int	failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) \
		{ \
			fprintf(stderr, "draw_charset: " __VA_ARGS__); \
			fputc('\n', stderr); \
			failures++; \
		} \
	} while (0)

/* Glyphs the yellow art redraws; the rest are identical to the stock red. */
#define YELLOW_REDRAWN	169

static int GlyphOfs (int g)
{
	return ((g >> 5) << 11) + ((g & 31) << 3);
}

static int GlyphEqual (const unsigned char *a, const unsigned char *b, int g)
{
	int	y, o = GlyphOfs (g);

	for (y = 0; y < 8; y++)
		if (memcmp (a + o + y * CHARSET_W, b + o + y * CHARSET_W, 8))
			return 0;
	return 1;
}

/* A deterministic "stock" atlas and a replacement that differs from it in
 * every third highlight glyph. */
static void MakeAtlases (unsigned char *stock, unsigned char *repl,
			 unsigned long long *match)
{
	unsigned int	seed = 12345u;
	int		i, g, y;

	for (i = 0; i < CHARSET_BYTES; i++)
	{
		seed = seed * 1103515245u + 12345u;
		stock[i] = (unsigned char)(seed >> 16);
	}
	memcpy (repl, stock, CHARSET_BYTES);
	for (g = CHARSET_HI_FIRST; g < CHARSET_HI_FIRST + CHARSET_HI_GLYPHS; g += 3)
		for (y = 0; y < 8; y++)
			repl[GlyphOfs (g) + y * CHARSET_W + (y & 7)] ^= 0x5a;
	for (g = 0; g < CHARSET_HI_GLYPHS; g++)
		match[g] = Charset_GlyphHash (stock, CHARSET_BYTES, CHARSET_HI_FIRST + g);
}

static int ReplacedCount (void)
{
	int	g, n = 0;

	for (g = CHARSET_HI_FIRST; g < CHARSET_HI_FIRST + CHARSET_HI_GLYPHS; g += 3)
		n++;
	return n;
}

static void TestHashMatchesGenerator (void)
{
	unsigned char	*a = calloc (CHARSET_BYTES, 1);
	int		y, x;

	/* Pinned from the Python generator's glyph_hash: a mismatch here means
	 * no stock glyph would ever match and the option would do nothing. */
	CHECK(Charset_GlyphHash (a, CHARSET_BYTES, 300) == 0xb9b23f3a46fd0825ULL,
	      "hash of a blank glyph");
	for (y = 0; y < 8; y++)
		for (x = 0; x < 8; x++)
			a[GlyphOfs (300) + y * CHARSET_W + x] = (unsigned char)(y * 8 + x);
	CHECK(Charset_GlyphHash (a, CHARSET_BYTES, 300) == 0x8368214f77995ee5ULL,
	      "hash reads rows top to bottom, left to right");
	CHECK(Charset_GlyphHash (a, CHARSET_BYTES, 512) == 0, "glyph 512 is out of range");
	CHECK(Charset_GlyphHash (a, CHARSET_BYTES, -1) == 0, "glyph -1 is out of range");
	CHECK(Charset_GlyphHash (NULL, CHARSET_BYTES, 300) == 0, "NULL atlas");
	free (a);
}

static void TestStockGlyphsSwap (void)
{
	unsigned char		*stock = malloc (CHARSET_BYTES), *repl = malloc (CHARSET_BYTES);
	unsigned char		*out = malloc (CHARSET_BYTES);
	unsigned long long	match[CHARSET_HI_GLYPHS];
	int			n, g;

	MakeAtlases (stock, repl, match);
	n = Charset_Remap (out, stock, CHARSET_BYTES, match, repl + CHARSET_HI_OFS);
	CHECK(n == ReplacedCount (), "swapped %d glyphs, expected %d", n, ReplacedCount ());
	CHECK(!memcmp (out, stock, CHARSET_HI_OFS), "lower half must never change");
	CHECK(!memcmp (out + CHARSET_HI_OFS, repl + CHARSET_HI_OFS, CHARSET_HI_OFS),
	      "every stock highlight glyph takes the replacement");
	for (g = 0; g < CHARSET_HI_FIRST; g++)
		CHECK(GlyphEqual (out, stock, g), "low glyph %d changed", g);

	/* in place: the loaders' software path */
	memcpy (out, stock, CHARSET_BYTES);
	n = Charset_Remap (out, out, CHARSET_BYTES, match, repl + CHARSET_HI_OFS);
	CHECK(n == ReplacedCount (), "in place swapped %d", n);
	CHECK(!memcmp (out + CHARSET_HI_OFS, repl + CHARSET_HI_OFS, CHARSET_HI_OFS),
	      "in place result");
	free (stock); free (repl); free (out);
}

static void TestModArtKept (void)
{
	unsigned char		*stock = malloc (CHARSET_BYTES), *repl = malloc (CHARSET_BYTES);
	unsigned char		*modded = malloc (CHARSET_BYTES), *out = malloc (CHARSET_BYTES);
	unsigned long long	match[CHARSET_HI_GLYPHS];
	int			n, g;

	MakeAtlases (stock, repl, match);
	memcpy (modded, stock, CHARSET_BYTES);
	/* a mod redraws glyphs 258 (would be replaced) and 259 (would not) by
	 * one pixel each */
	modded[GlyphOfs (258) + 7 * CHARSET_W + 7] ^= 1;
	modded[GlyphOfs (259) + 3 * CHARSET_W + 4] ^= 1;

	n = Charset_Remap (out, modded, CHARSET_BYTES, match, repl + CHARSET_HI_OFS);
	CHECK(GlyphEqual (out, modded, 258), "a mod's redrawn glyph 258 must be kept");
	CHECK(GlyphEqual (out, modded, 259), "a mod's redrawn glyph 259 must be kept");
	CHECK(n == ReplacedCount () - 1, "swapped %d, expected %d", n, ReplacedCount () - 1);
	for (g = CHARSET_HI_FIRST; g < CHARSET_HI_FIRST + CHARSET_HI_GLYPHS; g++)
		if (g != 258 && g != 259)
			CHECK(GlyphEqual (out, repl, g), "stock glyph %d not swapped", g);
	free (stock); free (repl); free (modded); free (out);
}

static void TestOriginalRestores (void)
{
	unsigned char		*stock = malloc (CHARSET_BYTES), *repl = malloc (CHARSET_BYTES);
	unsigned char		*out = malloc (CHARSET_BYTES);
	unsigned long long	match[CHARSET_HI_GLYPHS];
	int			n;

	MakeAtlases (stock, repl, match);
	Charset_Remap (out, stock, CHARSET_BYTES, match, repl + CHARSET_HI_OFS);
	n = Draw_ApplyCharsetVariant (out, stock, CHARSET_BYTES, CHARSET_VARIANT_ORIGINAL);
	CHECK(n == 0, "variant 0 reports %d swaps", n);
	CHECK(!memcmp (out, stock, CHARSET_BYTES), "variant 0 must restore the original bytes");

	Charset_Remap (out, stock, CHARSET_BYTES, match, repl + CHARSET_HI_OFS);
	Draw_ApplyCharsetVariant (out, stock, CHARSET_BYTES, 99);
	CHECK(!memcmp (out, stock, CHARSET_BYTES), "an unknown variant is the original");
	free (stock); free (repl); free (out);
}

static void TestShortAndPadded (void)
{
	unsigned char		*stock = malloc (CHARSET_BYTES), *repl = malloc (CHARSET_BYTES);
	unsigned long long	match[CHARSET_HI_GLYPHS];
	unsigned char		*shortbuf, *shortout, *padded, *padout;
	int			n, g, size, expect;

	MakeAtlases (stock, repl, match);

	/* Short: allocated at exactly its size, so a read or write past it is
	 * caught by ASan / valgrind.  Glyph row 9 (glyphs 288-319) is cut in
	 * half; only rows 8 (256-287) can swap. */
	size = 9 * 2048 + 4 * CHARSET_W;
	shortbuf = malloc (size);
	shortout = malloc (size);
	memcpy (shortbuf, stock, size);
	n = Charset_Remap (shortout, shortbuf, size, match, repl + CHARSET_HI_OFS);
	for (g = 256, expect = 0; g < 288; g++)
		if ((g - CHARSET_HI_FIRST) % 3 == 0)
			expect++;
	CHECK(n == expect, "short buffer swapped %d, expected %d", n, expect);
	CHECK(!memcmp (shortout + 9 * 2048, stock + 9 * 2048, 4 * CHARSET_W),
	      "a glyph cut off by the end of the buffer is copied, not swapped");
	for (g = 256; g < 288; g++)
		CHECK(GlyphEqual (shortout, repl, g), "short buffer glyph %d", g);

	CHECK(Charset_Remap (shortout, shortbuf, 0, match, repl + CHARSET_HI_OFS) == 0, "size 0");
	CHECK(Charset_Remap (shortout, shortbuf, -5, match, repl + CHARSET_HI_OFS) == 0, "negative size");
	CHECK(Charset_Remap (NULL, shortbuf, size, match, repl + CHARSET_HI_OFS) == 0, "NULL out");
	CHECK(Charset_Remap (shortout, NULL, size, match, repl + CHARSET_HI_OFS) == 0, "NULL orig");
	CHECK(Draw_ApplyCharsetVariant (shortout, shortbuf, 100, CHARSET_VARIANT_YELLOW) == 0,
	      "a 100-byte charset has no highlight glyphs to swap");

	/* Padded: the 32776-byte SoT / karma2 shape keeps its trailing bytes. */
	padded = malloc (CHARSET_BYTES + 8);
	padout = malloc (CHARSET_BYTES + 8);
	memcpy (padded, stock, CHARSET_BYTES);
	memcpy (padded + CHARSET_BYTES, "TRAILING", 8);
	n = Charset_Remap (padout, padded, CHARSET_BYTES + 8, match, repl + CHARSET_HI_OFS);
	CHECK(n == ReplacedCount (), "padded swapped %d", n);
	CHECK(!memcmp (padout + CHARSET_BYTES, "TRAILING", 8), "trailing bytes kept");

	free (stock); free (repl); free (shortbuf); free (shortout); free (padded); free (padout);
}

/* The real tables, no retail data needed. */
static void TestYellowTables (void)
{
	unsigned char	*sot = calloc (CHARSET_BYTES, 1), *out = malloc (CHARSET_BYTES);
	int		g, redrawn = 0, n;

	memcpy (sot + CHARSET_HI_OFS, conchars_yellow_hi, CHARSET_HI_OFS);
	for (g = CHARSET_HI_FIRST; g < CHARSET_HI_FIRST + CHARSET_HI_GLYPHS; g++)
		if (Charset_GlyphHash (sot, CHARSET_BYTES, g) != conchars_red_hash[g - CHARSET_HI_FIRST])
			redrawn++;
	CHECK(redrawn == YELLOW_REDRAWN, "%d glyphs differ from stock red, header says %d",
	      redrawn, YELLOW_REDRAWN);

	/* A charset that already ships the yellow art comes through unchanged:
	 * its redrawn glyphs do not hash to the stock red, the rest swap with
	 * identical bytes. */
	n = Draw_ApplyCharsetVariant (out, sot, CHARSET_BYTES, CHARSET_VARIANT_YELLOW);
	CHECK(n == 0, "the yellow charset itself changed %d glyphs", n);
	CHECK(!memcmp (out, sot, CHARSET_BYTES), "the yellow charset itself must be untouched");
	free (sot); free (out);
}

/* Optional: the retail stock charset, when the caller points at one. */
static void TestRetailCharset (void)
{
	const char	*path = getenv ("HEXEN2_CONCHARS");
	unsigned char	*stock, *out;
	FILE		*f;
	long		len;
	int		n;

	if (!path || !path[0])
	{
		printf ("draw_charset: HEXEN2_CONCHARS unset, retail check skipped\n");
		return;
	}
	f = fopen (path, "rb");
	CHECK(f != NULL, "cannot open %s", path);
	if (!f)
		return;
	stock = malloc (CHARSET_BYTES);
	out = malloc (CHARSET_BYTES);
	len = (long)fread (stock, 1, CHARSET_BYTES, f);
	fclose (f);
	CHECK(len == CHARSET_BYTES, "%s: read %ld bytes", path, len);

	n = Draw_ApplyCharsetVariant (out, stock, CHARSET_BYTES, CHARSET_VARIANT_YELLOW);
	CHECK(n == YELLOW_REDRAWN, "retail: swapped %d glyphs, expected %d", n, YELLOW_REDRAWN);
	CHECK(!memcmp (out, stock, CHARSET_HI_OFS), "retail: lower half unchanged");
	CHECK(!memcmp (out + CHARSET_HI_OFS, conchars_yellow_hi, CHARSET_HI_OFS),
	      "retail: upper half is Inky's yellow");
	n = Draw_ApplyCharsetVariant (out, stock, CHARSET_BYTES, CHARSET_VARIANT_ORIGINAL);
	CHECK(!memcmp (out, stock, CHARSET_BYTES), "retail: variant 0 restores");
	printf ("draw_charset: retail charset %s checked\n", path);
	free (stock); free (out);
}

int main (void)
{
	TestHashMatchesGenerator ();
	TestStockGlyphsSwap ();
	TestModArtKept ();
	TestOriginalRestores ();
	TestShortAndPadded ();
	TestYellowTables ();
	TestRetailCharset ();

	if (failures)
	{
		fprintf (stderr, "draw_charset: %d failure(s)\n", failures);
		return 1;
	}
	printf ("draw_charset: all checks passed\n");
	return 0;
}

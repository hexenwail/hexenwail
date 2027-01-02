/* diff_harness.c -- bit-for-bit C vs Rust differential oracle for rtlights_parse.
 *
 * Compiles engine/h2shared/r_rtlights_parse.c under C_RTL_* renamed symbols
 * and links directly against engine_rs (--features rtlights_parse), verifying
 * exact struct layout, bit-for-bit output parity on hand cases, malformed /
 * overflow / hex numbers, .rtlights sidecars, RTL_Contribution, RTL_BrushCasts,
 * and seeded random lumps.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "r_rtlights.h"

/* Compile the C reference oracle under C_* names in the same translation unit. */
#define RTL_ParseEntities	C_RTL_ParseEntities
#define RTL_ImportLights	C_RTL_ImportLights
#define RTL_Contribution	C_RTL_Contribution
#define RTL_BrushCasts		C_RTL_BrushCasts

#include "../../../h2shared/r_rtlights_parse.c"

#undef RTL_ParseEntities
#undef RTL_ImportLights
#undef RTL_Contribution
#undef RTL_BrushCasts

static uint32_t fbits (float f)
{
	uint32_t u;
	memcpy (&u, &f, sizeof(u));
	return u;
}

static void fail_diff (const char *label, const char *detail)
{
	fprintf (stderr, "DIFF FAIL [%s]: %s\n", label, detail);
	exit (1);
}

static void check_world_eq (const char *label, const rtworld_t *c, const rtworld_t *r)
{
	if (memcmp (c, r, sizeof(rtworld_t)) != 0)
	{
		fprintf (stderr,
			"DIFF FAIL [%s]: rtworld_t mismatch\n"
			"  C: n=%d ents=%d over=%d bad=%d first=%d flags=%d suns=%d min=%08x sun=%08x sas=%08x casters=%d\n"
			"  R: n=%d ents=%d over=%d bad=%d first=%d flags=%d suns=%d min=%08x sun=%08x sas=%08x casters=%d\n",
			label,
			c->numlights, c->numentities, c->overflow, c->badrows, c->firstbad,
			c->flags, c->numsuns, fbits(c->minlight), fbits(c->sunlight),
			fbits(c->sun_anglescale), c->numcasters,
			r->numlights, r->numentities, r->overflow, r->badrows, r->firstbad,
			r->flags, r->numsuns, fbits(r->minlight), fbits(r->sunlight),
			fbits(r->sun_anglescale), r->numcasters);
		exit (1);
	}
}

static void check_light_eq (const char *label, int idx, const rtlight_t *c, const rtlight_t *r)
{
	if (memcmp (c, r, sizeof(rtlight_t)) != 0)
	{
		fprintf (stderr,
			"DIFF FAIL [%s] light[%d]: rtlight_t mismatch\n"
			"  C: class='%s' ent=%d light=%08x rad=%08x style=%d flags=%d form=%d atten=%08x as=%08x spotcos=%08x cor=%08x csz=%08x fmin=%08x fmax=%08x\n"
			"  R: class='%s' ent=%d light=%08x rad=%08x style=%d flags=%d form=%d atten=%08x as=%08x spotcos=%08x cor=%08x csz=%08x fmin=%08x fmax=%08x\n"
			"  C orig=(%08x,%08x,%08x) col=(%08x,%08x,%08x) sdir=(%08x,%08x,%08x)\n"
			"  R orig=(%08x,%08x,%08x) col=(%08x,%08x,%08x) sdir=(%08x,%08x,%08x)\n",
			label, idx,
			c->classname, c->entnum, fbits(c->light), fbits(c->radius),
			c->style, c->flags, c->formula, fbits(c->atten), fbits(c->anglescale),
			fbits(c->spotcos), fbits(c->corona), fbits(c->coronasize),
			fbits(c->fademin), fbits(c->fademax),
			r->classname, r->entnum, fbits(r->light), fbits(r->radius),
			r->style, r->flags, r->formula, fbits(r->atten), fbits(r->anglescale),
			fbits(r->spotcos), fbits(r->corona), fbits(r->coronasize),
			fbits(r->fademin), fbits(r->fademax),
			fbits(c->origin[0]), fbits(c->origin[1]), fbits(c->origin[2]),
			fbits(c->color[0]), fbits(c->color[1]), fbits(c->color[2]),
			fbits(c->spotdir[0]), fbits(c->spotdir[1]), fbits(c->spotdir[2]),
			fbits(r->origin[0]), fbits(r->origin[1]), fbits(r->origin[2]),
			fbits(r->color[0]), fbits(r->color[1]), fbits(r->color[2]),
			fbits(r->spotdir[0]), fbits(r->spotdir[1]), fbits(r->spotdir[2]));
		exit (1);
	}
}

static rtlight_t c_lights[RTL_MAX_LIGHTS];
static rtlight_t r_lights[RTL_MAX_LIGHTS];

static void diff_parse (const char *label, const char *ents, int lit, int maxl)
{
	rtworld_t cw, rw;
	int cn, rn, i;

	memset (&cw, 0xA5, sizeof(cw));
	memset (&rw, 0xA5, sizeof(rw));
	memset (c_lights, 0x5A, sizeof(c_lights));
	memset (r_lights, 0x5A, sizeof(r_lights));

	cn = C_RTL_ParseEntities (ents, lit, maxl > 0 ? c_lights : NULL, maxl, &cw);
	rn = RTL_ParseEntities (ents, lit, maxl > 0 ? r_lights : NULL, maxl, &rw);

	if (cn != rn)
	{
		char buf[128];
		snprintf (buf, sizeof(buf), "return count C=%d vs R=%d", cn, rn);
		fail_diff (label, buf);
	}
	check_world_eq (label, &cw, &rw);
	for (i = 0; i < cn; i++)
		check_light_eq (label, i, &c_lights[i], &r_lights[i]);
	if (maxl > 0 && cn < maxl)
	{
		/* Ensure neither implementation touched past out[cn]. */
		if (memcmp (&c_lights[cn], &r_lights[cn], sizeof(rtlight_t)) != 0)
			fail_diff (label, "sentinel slot after numlights differs");
	}
}

static void diff_import (const char *label, const char *seed_ents, const char *sidecar, int maxl)
{
	rtworld_t cw, rw;
	size_t len = strlen (sidecar);
	char *cbuf = (char *)malloc (len + 1);
	char *rbuf = (char *)malloc (len + 1);
	int cv, rv, i;

	memcpy (cbuf, sidecar, len + 1);
	memcpy (rbuf, sidecar, len + 1);
	memset (c_lights, 0x3C, sizeof(c_lights));
	memset (r_lights, 0x3C, sizeof(r_lights));

	C_RTL_ParseEntities (seed_ents, 0, maxl > 0 ? c_lights : NULL, maxl, &cw);
	RTL_ParseEntities (seed_ents, 0, maxl > 0 ? r_lights : NULL, maxl, &rw);

	cv = C_RTL_ImportLights (cbuf, maxl > 0 ? c_lights : NULL, maxl, &cw);
	rv = RTL_ImportLights (rbuf, maxl > 0 ? r_lights : NULL, maxl, &rw);

	if (cv != rv)
	{
		char buf[128];
		snprintf (buf, sizeof(buf), "import return C=%d vs R=%d", cv, rv);
		fail_diff (label, buf);
	}
	check_world_eq (label, &cw, &rw);
	for (i = 0; i < cw.numlights; i++)
		check_light_eq (label, i, &c_lights[i], &r_lights[i]);
	if (memcmp (cbuf, rbuf, len + 1) != 0)
		fail_diff (label, "in-place buffer mutation differs");

	free (cbuf);
	free (rbuf);
}

static void diff_contrib (const char *label, const rtlight_t *l, const float p[3], const float n[3])
{
	float cf = C_RTL_Contribution (l, p, n);
	float rf = RTL_Contribution (l, p, n);

	if (fbits (cf) != fbits (rf))
	{
		char buf[128];
		snprintf (buf, sizeof(buf), "contrib C=%.9g (%08x) vs R=%.9g (%08x)",
			  cf, fbits(cf), rf, fbits(rf));
		fail_diff (label, buf);
	}
}

static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;

static uint32_t rng_u32 (void)
{
	uint64_t x = rng_state;
	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	rng_state = x;
	return (uint32_t)((x * 2685821657736338717ULL) >> 32);
}

static int rng_range (int lo, int hi)
{
	return lo + (int)(rng_u32 () % (uint32_t)(hi - lo + 1));
}

static void test_hand_cases (void)
{
	static const char *const parse_cases[] = {
		"",
		"\xEF\xBB\xBF",
		"{ \"classname\" \"worldspawn\" }",
		"{ \"classname\" \"worldspawn\" \"_sunlight\" \"nan\" \"_minlight\" \"1e50\" \"_bounce\" \"inf\" }"
		"{ \"classname\" \"light\" \"origin\" \"1 2 3\" \"origin\" \"4 inf 6\" \"_color\" \"nan 0 1\" \"light\" \"-inf\" \"_corona\" \"1e50\" \"mangle\" \"0 0 nan\" \"wait\" \"inf\" }",
		"{ \"classname\" \"worldspawn\" }"
		"{ \"classname\" \"light\" \"_light\" \"300\" \"style\" \"4294967297\" \"delay\" \"-4294967294\" \"pflags\" \"4294967298\" }",
		"{ \"classname\" \"worldspawn\" \"light\" \"20\" }"
		"{ \"classname\" \"light_thunderstorm\" \"lightvalue1\" \"12\" \"light\" \"500\" \"wait\" \"100\" }"
		"{ \"classname\" \"light\" \"lightvalue1\" \"7\" \"lightvalue2\" \"11\" }"
		"{ \"classname\" \"light_torch_castle\" \"origin\" \"10 -20 30\" }",
		"{ \"classname\" \"worldspawn\" \"_anglescale\" \"0.3\" \"_sunlight\" \"80\" \"_sun_mangle\" \"45 -60 0\" \"_sunlight_color\" \"255 128 0\" \"_minlight\" \"12\" \"_minlight_color\" \"0 0.5 1\" \"_sunlight2\" \"50\" }"
		"{ \"classname\" \"func_wall\" \"model\" \"*1\" \"_shadow\" \"1\" }"
		"{ \"classname\" \"func_wall\" \"model\" \"*4095\" \"_shadow\" \"1\" }"
		"{ \"classname\" \"func_wall\" \"model\" \"*4096\" \"_shadow\" \"1\" }"
		"{ \"classname\" \"func_wall\" \"model\" \"*01\" \"_shadow\" \"1\" }"
		"{ \"classname\" \"light\" \"_sun\" \"1\" \"light\" \"150\" \"mangle\" \"90 -30 0\" \"_color\" \"0 255 0\" \"_anglescale\" \"0.9\" }"
		"{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"1\" \"wait\" \"0.5\" }"
		"{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"2\" \"wait\" \"2\" }"
		"{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"3\" }"
		"{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"4\" }"
		"{ \"classname\" \"light\" \"light\" \"300\" \"delay\" \"5\" }"
		"{ \"classname\" \"light\" \"light\" \"1.5\" \"delay\" \"5\" }"
		"{ \"classname\" \"light\" \"light\" \"200\" \"_falloff\" \"400\" }"
		"{ \"classname\" \"light\" \"light\" \"-250\" \"pflags\" \"3\" \"_corona\" \"0\" \"_coronasize\" \"0.4\" }"
		"{ \"classname\" \"light\" \"_surface\" \"*lava1\" }",
		/* Hex floats, negative zeros, odd whitespace, edge prefixes */
		"{ \"classname\" \"worldspawn\" \"_minlight\" \"0x1.8p+4\" }"
		"{ \"classname\" \"light\" \"origin\" \"0x1p+3 -0.0 0x.8p+2\" \"light\" \"0x1.2cp+8\" \"angle\" \"0x1.ep+5\" \"mangle\" \"0x1p+6 -0x1.ep+4 0\" \"_color\" \"0x1p+0 0x.8p+0 0x.4p+0\" }"
		"{ \"classname\" \"light\" \"origin\" \"1e+ 2 3\" \"light\" \"0xZ\" \"_anglescale\" \"-0.0\" \"_corona\" \"-0.0\" }",
		/* Comments, quotes, unclosed records, coincident targets, float extremes */
		"// leading\r{ \"classname\" \"worldspawn\" \"message\" \"a } b {\" }\r\n"
		"/* { \"classname\" \"light\" } */\n"
		"{ \"classname\" \"info_null\" \"targetname\" \"aim\" \"origin\" \"2e38 0 0\" \"style\" \"7\" }\n"
		"{ \"classname\" \"light\" \"target\" \"aim\" \"origin\" \"-2e38 0 0\" }\n"
		"{ \"classname\" \"info_null\" \"targetname\" \"same\" \"origin\" \"1 2 3\" \"style\" \"5\" }\n"
		"{ \"classname\" \"light\" \"target\" \"same\" \"origin\" \"1 2 3\" \"mangle\" \"90 0 0\" }\n"
		"{ \"classname\" \"light\" \"_light\" \"500\"",
		"{ \"classname\" \"worldspawn\" \"_sunlight\" \"120\" \"_anglescale\" \"1\"",
	};
	size_t i;

	diff_parse ("null-ents", NULL, 0, RTL_MAX_LIGHTS);
	diff_parse ("null-ents-max0", NULL, 1, 0);

	for (i = 0; i < sizeof(parse_cases) / sizeof(parse_cases[0]); i++)
	{
		char label[64];
		snprintf (label, sizeof(label), "hand-parse-%zu-lit0", i);
		diff_parse (label, parse_cases[i], 0, RTL_MAX_LIGHTS);
		snprintf (label, sizeof(label), "hand-parse-%zu-lit1", i);
		diff_parse (label, parse_cases[i], 1, RTL_MAX_LIGHTS);
		snprintf (label, sizeof(label), "hand-parse-%zu-cap2", i);
		diff_parse (label, parse_cases[i], 0, 2);
		snprintf (label, sizeof(label), "hand-parse-%zu-cap0", i);
		diff_parse (label, parse_cases[i], 0, 0);
	}

	/* Long targetname (> 1024 bytes) & 225 switch styles & 8193 entities */
	{
		char *buf = (char *)malloc (128 * 1024);
		char *p = buf;
		int k;

		p += sprintf (p, "{ \"classname\" \"worldspawn\" }\n");
		for (k = 0; k < 226; k++)
			p += sprintf (p, "{ \"classname\" \"light\" \"targetname\" \"sw_%d\" }\n", k);
		p += sprintf (p, "{ \"classname\" \"light\" \"targetname\" \"sw_0\" }\n");
		diff_parse ("switch-overflow", buf, 0, RTL_MAX_LIGHTS);

		p = buf;
		p += sprintf (p, "{ \"classname\" \"worldspawn\" }\n{ \"classname\" \"light\" \"targetname\" \"");
		memset (p, 'a', 1100); p += 1100;
		p += sprintf (p, "1\" \"origin\" \"10 0 0\" }\n{ \"classname\" \"light\" \"targetname\" \"");
		memset (p, 'a', 1100); p += 1100;
		p += sprintf (p, "2\" \"origin\" \"0 10 0\" }\n{ \"classname\" \"light\" \"target\" \"");
		memset (p, 'a', 1100); p += 1100;
		p += sprintf (p, "2\" \"origin\" \"0 0 0\" }\n");
		diff_parse ("long-targetname", buf, 0, RTL_MAX_LIGHTS);

		p = buf;
		for (k = 0; k < RTL_MAX_ENTITIES + 1; k++)
			p += sprintf (p, "{ }\n");
		diff_parse ("truncated-8193", buf, 0, RTL_MAX_LIGHTS);

		free (buf);
	}

	/* Sidecar .rtlights cases */
	{
		const char *seed = "{ \"classname\" \"worldspawn\" \"light\" \"42\" }\n{ \"classname\" \"light\" \"light\" \"99\" }";
		static const char *const sidecars[] = {
			"",
			"\xEF\xBB\xBF",
			"\xEF\xBB\xBF!1 2 3 420\r\ninvalid",
			"# directive\r\n// comment\n1 2\n !1 2 3 420 .2 .4 .8 7 \"cube name\" .6 0 0 0 .3 0 1 1 2\r\n"
			"1 2 3 nan\n0 0 0 12 1 1 1 256\ninf 0 0 100\n4 5 6 120",
			"1 2 3 40 /* disabled\r\n4 5 6 90\r\n*/ 7 8 9 60\n"
			"// /* ignored\n1 2 3 70 1 1 1 0 \"/*\" .5\n"
			"/* same row */ invalid\n/*\n1 2 3 80",
			"1 2 3 80 # wall light\n"
			"1 2 3 90 1 1 1 0 \"#cube\" .5 # fov=60\n"
			"1 2 3 100 1 1 1 0 fov=45 # fov=0\n",
			"1 2 3 42 1 1 1 0 \"\" 0 0 0 0 1 0 1 1 1\n",
			"1 2 3 42 1 1 1 255.000001\n1 2 3 42 1 1 1 255.0 \"\" 0 0 0 0 1 0 1 1 2e0\n",
			"1 2 3 420 1 .5 .25 3 \"env=a\" .6 30 90 0 \"fademin=50\" \"fademax=200\"\n"
			"1 2 3 420 1 .5 .25 3 \"fov=60\" \"fademin=50\" \"fademax=200\"\n"
			"1 2 3 420 1 .5 .25 3 nostencil=1 crepuscular=1 ortho=1 rotx=2 roty=3 rotz=4 \"stylestring=abc\" fov=60\n",
			"\x0b\n\x0b!1 2 3 80\x0b# lamp\n\x0c!4 5 6 90\x0c// lamp\n",
			"1 2 3 42 1 1 1 0 \"unfinished\n4 5 6 120 // \"ignored\n",
			"1 2 3 0x1.4p+8 0x1p+0 0x.8p+0 0x.4p+0 0 \"\" -0.0 0 0 0 -0.0 0 1 1 2 fov=0x1.ep+5 fademin=0x1p+4 fademax=0x1p+8\n",
		};
		for (i = 0; i < sizeof(sidecars) / sizeof(sidecars[0]); i++)
		{
			char label[64];
			snprintf (label, sizeof(label), "sidecar-%zu", i);
			diff_import (label, seed, sidecars[i], RTL_MAX_LIGHTS);
			snprintf (label, sizeof(label), "sidecar-%zu-cap1", i);
			diff_import (label, seed, sidecars[i], 1);
			snprintf (label, sizeof(label), "sidecar-%zu-nullseed", i);
			diff_import (label, NULL, sidecars[i], RTL_MAX_LIGHTS);
		}
		/* Oversized token >= 1024 bytes */
		{
			char bigrow[2400];
			char *p = bigrow;
			p += sprintf (p, "1 2 3 ");
			memset (p, '0', 1021); p += 1021;
			p += sprintf (p, "80\n1 2 3 ");
			memset (p, '0', 1021); p += 1021;
			p += sprintf (p, "80x\n");
			diff_import ("sidecar-1024-boundary", seed, bigrow, RTL_MAX_LIGHTS);
		}
	}

	/* RTL_BrushCasts edge cases */
	{
		rtworld_t cw, rw;
		const char *lump = "{ \"classname\" \"worldspawn\" }\n"
				   "{ \"classname\" \"func_door\" \"model\" \"*1\" \"_shadow\" \"1\" }\n"
				   "{ \"classname\" \"func_door\" \"model\" \"*7\" \"_shadow\" \"1\" }\n"
				   "{ \"classname\" \"func_door\" \"model\" \"*4095\" \"_shadow\" \"1\" }\n"
				   "{ \"classname\" \"func_door\" \"model\" \"*4096\" \"_shadow\" \"1\" }\n";
		static const char *const names[] = {
			NULL, "", "*", "*0", "*01", "*1", "*2", "*7", "*8", "*4095", "*4096", "*1a", "1", "*1 ", "-1"
		};
		C_RTL_ParseEntities (lump, 0, c_lights, RTL_MAX_LIGHTS, &cw);
		RTL_ParseEntities (lump, 0, r_lights, RTL_MAX_LIGHTS, &rw);
		check_world_eq ("brushcasts-world", &cw, &rw);
		for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		{
			int cb = C_RTL_BrushCasts (&cw, names[i]);
			int rb = RTL_BrushCasts (&rw, names[i]);
			if (cb != rb)
				fail_diff ("brushcasts", "C vs R mismatch");
		}
	}
}

static void test_random_lumps (void)
{
	static const char *const classes[] = {
		"light", "light", "light_torch_castle", "light_flame_small_yellow",
		"light_gem", "light_globe", "light_newfire", "light_candle",
		"light_lantern", "lightning", "info_null", "func_door", "Light"
	};
	static const char *const tnames[] = { "a", "b", "c", "dd", "e e", "zz" };
	char *buf = (char *)malloc (65536);
	int trial;

	for (trial = 0; trial < 500; trial++)
	{
		char *p = buf;
		int legacy = (trial % 3) == 0;
		int nents = rng_range (0, 35);
		int e;
		char label[64];

		p += sprintf (p, "{ \"classname\" \"worldspawn\"");
		if (rng_range (0, 2) == 0)
			p += sprintf (p, " \"light\" \"%d\"", rng_range (0, 40));
		if (!legacy && rng_range (0, 2) == 0)
			p += sprintf (p, " \"_sunlight\" \"%d\"", rng_range (0, 300));
		if (!legacy && rng_range (0, 2) == 0)
			p += sprintf (p, " \"_sun_mangle\" \"%d %d 0\"", rng_range (0, 359), rng_range (-90, 0));
		if (!legacy && rng_range (0, 2) == 0)
			p += sprintf (p, " \"_anglescale\" \"%.2f\"", rng_range (-10, 150) / 100.0);
		if (!legacy && rng_range (0, 2) == 0)
			p += sprintf (p, " \"_bounce\" \"%d\"", rng_range (0, 1));
		p += sprintf (p, " }\n");

		for (e = 0; e < nents; e++)
		{
			const char *cls = classes[rng_u32 () % (sizeof(classes) / sizeof(classes[0]))];
			p += sprintf (p, "{ \"classname\" \"%s\" \"origin\" \"%d %d %d\"",
				      cls, rng_range (-512, 512), rng_range (-512, 512), rng_range (-512, 512));
			if (rng_range (0, 1))
				p += sprintf (p, " \"light\" \"%d\"", rng_range (-300, 600));
			if (rng_range (0, 2) == 0)
				p += sprintf (p, " \"lightvalue1\" \"%d\"", rng_range (0, 40));
			if (!legacy && rng_range (0, 2) == 0)
				p += sprintf (p, " \"_light\" \"%d\"", rng_range (-200, 500));
			if (rng_range (0, 2) == 0)
				p += sprintf (p, " \"targetname\" \"%s\"", tnames[rng_u32 () % 5]);
			if (rng_range (0, 2) == 0)
				p += sprintf (p, " \"target\" \"%s\"", tnames[rng_u32 () % 6]);
			if (rng_range (0, 2) == 0)
				p += sprintf (p, " \"style\" \"%d\"", rng_range (-2, 260));
			if (rng_range (0, 2) == 0)
				p += sprintf (p, " \"angle\" \"%d\"", rng_range (0, 180));
			if (rng_range (0, 2) == 0)
				p += sprintf (p, " \"mangle\" \"%d %d 0\"", rng_range (0, 359), rng_range (-90, 90));
			if (rng_range (0, 2) == 0)
				p += sprintf (p, " \"pflags\" \"%d\"", rng_range (0, 7));
			if (!legacy && rng_range (0, 2) == 0)
				p += sprintf (p, " \"_color\" \"%.2f %.2f %.2f\"",
					      rng_range (0, 300) / 100.0,
					      rng_range (0, 300) / 100.0,
					      rng_range (0, 300) / 100.0);
			if (!legacy && rng_range (0, 2) == 0)
				p += sprintf (p, " \"delay\" \"%d\" \"wait\" \"%.2f\"",
					      rng_range (-1, 6), rng_range (-10, 300) / 100.0);
			if (!legacy && rng_range (0, 4) == 0)
				p += sprintf (p, " \"_falloff\" \"%d\"", rng_range (-50, 500));
			if (!legacy && rng_range (0, 8) == 0)
				p += sprintf (p, " \"_sun\" \"1\"");
			if (!legacy && rng_range (0, 3) == 0)
				p += sprintf (p, " \"_corona\" \"%.2f\" \"_coronasize\" \"%.2f\"",
					      rng_range (-50, 200) / 100.0, rng_range (-20, 100) / 100.0);
			if (!legacy && rng_range (0, 5) == 0)
				p += sprintf (p, " \"model\" \"*%d\" \"_shadow\" \"%d\"",
					      rng_range (0, 4100), rng_range (0, 1));
			p += sprintf (p, " }\n");
		}
		snprintf (label, sizeof(label), "fuzz-lump-%d", trial);
		diff_parse (label, buf, trial & 1, RTL_MAX_LIGHTS);
	}
	free (buf);
}

static void test_random_contrib (void)
{
	static const int formulas[] = {
		RTL_FORMULA_LINEAR, RTL_FORMULA_INVERSE, RTL_FORMULA_INVERSE2,
		RTL_FORMULA_NONE, RTL_FORMULA_INVERSE2B, 99
	};
	int i;

	for (i = 0; i < 500; i++)
	{
		rtlight_t l;
		float p[3], n[3], len;
		char label[64];

		memset (&l, 0, sizeof(l));
		l.origin[0] = (float)rng_range (-500, 500) * 0.5f;
		l.origin[1] = (float)rng_range (-500, 500) * 0.5f;
		l.origin[2] = (float)rng_range (-500, 500) * 0.5f;
		l.light = (float)rng_range (-400, 600);
		if (l.light == 0.0f) l.light = 100.0f;
		l.radius = (float)rng_range (10, 4096);
		l.anglescale = (float)rng_range (0, 100) / 100.0f;
		l.atten = (float)rng_range (10, 300) / 100.0f;
		l.formula = formulas[rng_u32 () % 6];
		l.flags = (rng_u32 () & 1) ? RTL_SPOT : 0;
		l.spotdir[0] = (float)rng_range (-100, 100);
		l.spotdir[1] = (float)rng_range (-100, 100);
		l.spotdir[2] = (float)rng_range (-100, 100);
		len = sqrtf (l.spotdir[0]*l.spotdir[0] + l.spotdir[1]*l.spotdir[1] + l.spotdir[2]*l.spotdir[2]);
		if (len > 0.0f) { l.spotdir[0] /= len; l.spotdir[1] /= len; l.spotdir[2] /= len; }
		else { l.spotdir[2] = -1.0f; }
		l.spotcos = (float)rng_range (-100, 100) / 100.0f;

		p[0] = (float)rng_range (-500, 500) * 0.5f;
		p[1] = (float)rng_range (-500, 500) * 0.5f;
		p[2] = (float)rng_range (-500, 500) * 0.5f;
		n[0] = (float)rng_range (-100, 100);
		n[1] = (float)rng_range (-100, 100);
		n[2] = (float)rng_range (-100, 100);
		len = sqrtf (n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
		if (len > 0.0f) { n[0] /= len; n[1] /= len; n[2] /= len; }
		else { n[2] = 1.0f; }

		snprintf (label, sizeof(label), "fuzz-contrib-%d", i);
		diff_contrib (label, &l, p, n);
	}
}

int main (void)
{
	test_hand_cases ();
	test_random_lumps ();
	test_random_contrib ();
	printf ("PASS: rtlights_parse C-vs-Rust differential oracle (hand cases + 500 random lumps + 500 contrib queries)\n");
	return 0;
}

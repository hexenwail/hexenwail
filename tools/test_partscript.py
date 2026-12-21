#!/usr/bin/env python3
"""FTEQW r_part and DarkPlaces effectinfo parser and simulation (#1304 R1).

Compile the engine-free C core directly. Exercise real spawns, trails and
updates, then fuzz both readers with ASan/UBSan and exact-length buffers.
Pass an h2part.cfg path or set FTEQW_DIR to also parse FTEQW's Hexen II config.

    python3 tools/test_partscript.py [h2part.cfg]
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CORE_C = "engine/h2shared/partscript.c"
DEMO = "docs/particles/hexenwail-demo.cfg"


class Fail(Exception):
    pass


DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "partscript.h"

static unsigned char pal[768];
static ps_config_t cfg;

static char *slurp (const char *path, size_t *len)
{
	FILE	*f = fopen (path, "rb");
	char	*b;
	long	n;

	if (!f) { perror (path); exit (2); }
	fseek (f, 0, SEEK_END);
	n = ftell (f);
	fseek (f, 0, SEEK_SET);
	b = malloc (n ? n : 1);		/* exactly len: ASan sees any overread */
	if (n && fread (b, 1, n, f) != (size_t) n) exit (2);
	fclose (f);
	*len = (size_t) n;
	return b;
}

static int load (const char *path, const char *fontpath)
{
	size_t	len;
	char	*b = slurp (path, &len);
	int	blocks;

	if (fontpath)
	{
		size_t	fontlen;
		char	*font = slurp (fontpath, &fontlen);
		blocks = PS_ParseEffectInfo (&cfg, b, len, font, fontlen, NULL, NULL);
		free (font);
	}
	else
		blocks = PS_Parse (&cfg, b, len, NULL, NULL);
	free (b);
	return blocks;
}

static void dump (void)
{
	int	i, k;

	printf ("COUNTS effects=%d unknown=%d ignored=%d dropped=%d unterminated=%d\n",
		cfg.numeffects, cfg.unknown_keywords, cfg.ignored_keywords,
		cfg.dropped_effects, cfg.unterminated);
	for (i = 0; i < cfg.numeffects; i++)
	{
		const ps_effect_t *e = &cfg.effects[i];

		if (!(e->flags & PS_F_LOADED))
			continue;
		printf ("E %d\tname=%s\ttex=%s\tchain=%d\ttype=%d\tblend=%d\tpremul=%d\tspawnmode=%d"
			"\tcount=%g\tcountrand=%g\tcountextra=%g\tcountspacing=%g"
			"\tscale=%g\tscalerand=%g\tscalefactor=%g\tscaledelta=%g\tstretch=%g\tminstretch=%g"
			"\talpha=%g\talpharand=%g\talphachange=%g\tdie=%g\tranddie=%g"
			"\tveladd=%g\torgadd=%g\tspread=%g\tspreadvert=%g\tspawnvel=%g\tspawnvelvert=%g"
			"\tsp1=%g\tsp2=%g\tchance=%g\tgravity=%g\tfriction=%g,%g,%g"
			"\tvelwrand=%g,%g,%g\tvelbias=%g,%g,%g\torgwrand=%g,%g,%g"
			"\trgb=%g,%g,%g\trgbrand=%g,%g,%g\trgbchange=%g,%g,%g\trgbtime=%g"
			"\tcolorindex=%d\tcolorrand=%d\tramp=%d/%d\ts=%g,%g,%g,%g\trandsmax=%d\tstride=%g"
			"\trotstart=%g,%g\trot=%g,%g\tassoc=%s\tvelocity=%d\twsrand=%d\tfrictionflag=%d\n",
			i, e->name, e->texname, !!(e->flags & PS_F_CHAINLINK), e->type, e->blend, e->premul, e->spawnmode,
			e->count, e->countrand, e->countextra, e->countspacing,
			e->scale, e->scalerand, e->scalefactor, e->scaledelta, e->stretch, e->minstretch,
			e->alpha, e->alpharand, e->alphachange, e->die, e->randdie,
			e->veladd, e->orgadd, e->areaspread, e->areaspreadvert, e->spawnvel, e->spawnvelvert,
			e->spawnparam1, e->spawnparam2, e->spawnchance, e->gravity,
			e->friction[0], e->friction[1], e->friction[2],
			e->velwrand[0], e->velwrand[1], e->velwrand[2],
			e->velbias[0], e->velbias[1], e->velbias[2],
			e->orgwrand[0], e->orgwrand[1], e->orgwrand[2],
			e->rgb[0], e->rgb[1], e->rgb[2], e->rgbrand[0], e->rgbrand[1], e->rgbrand[2],
			e->rgbchange[0], e->rgbchange[1], e->rgbchange[2], e->rgbchangetime,
			e->colorindex, e->colorrand, e->nramp, e->rampmode,
			e->s1, e->t1, e->s2, e->t2, e->randsmax, e->texsstride,
			e->rotationstartmin, e->rotationstartrand, e->rotationmin, e->rotationrand,
			e->assoc >= 0 ? cfg.effects[e->assoc].name : "-",
			!!(e->flags & PS_F_VELOCITY), !!(e->flags & PS_F_WORLDSPACERAND),
			!!(e->flags & PS_F_FRICTION));
		for (k = 0; k < e->nramp; k++)
			printf ("R %d %d\t%g,%g,%g\t%g\t%g\n", i, k, e->ramp[k].rgb[0], e->ramp[k].rgb[1],
				e->ramp[k].rgb[2], e->ramp[k].alpha, e->ramp[k].scale);
	}
}

static ps_particle_t	pool[4096];
static ps_state_t	st;

static int alive (int effect)
{
	int	n = 0, k;

	for (k = cfg.effects[effect].first; k >= 0; k = pool[k].next)
		n++;
	return n;
}

static const ps_particle_t *firstp (int effect)
{
	return &pool[cfg.effects[effect].first];
}

static int below_surface (const float org[3])
{
	return org[2] < 0;
}

static int sim (const char *what, int argc, char **argv)
{
	float	org[3] = {0, 0, 0}, end[3] = {40, 0, 0}, zero[3] = {0, 0, 0};
	int	e = PS_Find (&cfg, argc > 0 ? argv[0] : "a"), n, k;

	PS_StateInit (&st, &cfg, pool, !strcmp (what, "pool") ? 8 : 4096, 7);
	st.inwater = below_surface;
	if (!strcmp (what, "submerged"))
		org[2] = -1;
	if (e < 0) { printf ("NOEFFECT\n"); return 0; }
	if (!strcmp (what, "count") || !strcmp (what, "submerged"))
	{
		n = PS_RunEffect (&st, e, org, NULL, (float) atof (argv[1]), -1);
		printf ("SPAWNED %d ALIVE %d\n", n, st.active);
	}
	else if (!strcmp (what, "trail"))
	{
		n = PS_RunTrail (&st, e, org, end, argc > 1 ? (float) atof (argv[1]) : 0, -1);
		printf ("SPAWNED %d\n", n);
		for (k = cfg.effects[e].first; k >= 0; k = pool[k].next)
			printf ("X %g\n", pool[k].org[0]);
	}
	else if (!strcmp (what, "step"))
	{
		/* spawn at t=0, then the listed steps "now:dt" */
		n = PS_RunEffect (&st, e, org, NULL, 1, -1);
		printf ("SPAWNED %d\n", n);
		for (k = 1; k < argc; k++)
		{
			float	now, dt;
			const ps_particle_t *p;

			sscanf (argv[k], "%f:%f", &now, &dt);
			PS_Update (&st, now, dt);
			if (cfg.effects[e].first < 0) { printf ("T %g ALIVE 0\n", now); continue; }
			p = firstp (e);
			printf ("T %g ALIVE %d org=%g,%g,%g vel=%g,%g,%g rgba=%g,%g,%g,%g scale=%g\n", now, alive (e),
				p->org[0], p->org[1], p->org[2], p->vel[0], p->vel[1], p->vel[2],
				p->rgba[0], p->rgba[1], p->rgba[2], p->rgba[3], p->scale);
		}
	}
	else if (!strcmp (what, "tint"))
	{
		int	c = atoi (argv[1]), i;

		PS_RunEffect (&st, e, org, zero, 1, c);
		for (i = 0; i < cfg.numeffects; i++)
			if (cfg.effects[i].first >= 0)
			{
				const ps_particle_t *p = firstp (i);
				printf ("C %s rgba=%g,%g,%g,%g\n", cfg.effects[i].name, p->rgba[0], p->rgba[1], p->rgba[2], p->rgba[3]);
			}
	}
	else if (!strcmp (what, "beam"))
	{
		int	links = 0;

		n = PS_RunEffect (&st, e, org, NULL, 1, -1);
		for (k = cfg.effects[e].first; k >= 0; k = pool[k].next)
			if (pool[k].prev >= 0 && pool[pool[k].prev].serial == pool[k].prevserial && pool[pool[k].prev].effect == e)
				links++;
		printf ("SPAWNED %d LINKS %d\n", n, links);
	}
	else if (!strcmp (what, "pool"))
	{
		n = PS_RunEffect (&st, e, org, NULL, 1, -1);
		printf ("SPAWNED %d REFUSED %u ACTIVE %d\n", n, st.spawn_refused, st.active);
		PS_Update (&st, 100, 0.1f);	/* all dead: the free list must hold all 8 again */
		n = PS_RunEffect (&st, e, org, NULL, 1, -1);
		printf ("AGAIN %d ACTIVE %d\n", n, st.active);
	}
	else if (!strcmp (what, "chain"))
	{
		int	i, total = 0;

		n = PS_RunEffect (&st, e, org, NULL, 1, -1);
		for (i = 0; i < cfg.numeffects; i++)
			total += (cfg.effects[i].first >= 0) ? alive (i) : 0;
		printf ("SPAWNED %d TOTAL %d\n", n, total);
	}
	return 0;
}

/* xorshift for the fuzz; the core's generator is separate */
static unsigned int fz = 1;
static unsigned int frnd (void) { fz ^= fz << 13; fz ^= fz >> 17; fz ^= fz << 5; return fz; }

/* Both renderers must visit each live particle list exactly once, in
 * definition order, even if effects spawn between simulation ticks. */
static void check_draw_order (const ps_state_t *s)
{
	int slot = 0;
	for (int j = 0; j < s->cfg->numeffects; j++)
		if (s->cfg->effects[j].first >= 0)
		{
			if (slot >= s->numactiveeffects || s->activeeffects[slot] != j)
				abort ();
			slot++;
		}
	if (slot != s->numactiveeffects)
		abort ();
}

static void exercise (const char *buf, size_t len)
{
	static ps_config_t	c;
	static ps_particle_t	p[512];
	ps_state_t		s;
	float			o[3] = {1, 2, 3}, d[3] = {0, 0, 50}, e2[3] = {90, -40, 7};
	int			i;
	char			*copy = malloc (len ? len : 1);

	memcpy (copy, buf, len);
	PS_Init (&c, pal);
	PS_Parse (&c, copy, len, NULL, NULL);
	PS_ParseEffectInfo (&c, copy, len, copy, len, NULL, NULL);
	free (copy);
	PS_Finish (&c);
	PS_StateInit (&s, &c, p, 512, frnd ());
	for (i = 0; i < c.numeffects && i < 64; i++)
	{
		PS_RunEffect (&s, i, o, (i & 1) ? d : NULL, 1 + (frnd () % 3), (i & 2) ? (int) (frnd () % 512) : -1);
		PS_RunTrail (&s, i, o, e2, 0.02f, -1);
		check_draw_order (&s);
		PS_Update (&s, 0.05f * i, 0.05f);
		check_draw_order (&s);
	}
	PS_Update (&s, 1000, 0.1f);
	check_draw_order (&s);
	PS_Clear (&s);
	check_draw_order (&s);
	(void) PS_Find (&c, "pe_default");
}

static int fuzz (const char *corpus, int iters)
{
	size_t	len, i;
	char	*base = slurp (corpus, &len);
	int	n;

	for (i = 0; i < 768; i++)
		pal[i] = (unsigned char) i;
	/* every truncation, so a read past a cut statement shows */
	for (i = 0; i <= len; i++)
		exercise (base, i);
	for (n = 0; n < iters; n++)
	{
		size_t	ml = len + (frnd () % 64);
		char	*m = malloc (ml ? ml : 1);
		int	k, edits = 1 + frnd () % 8;
		static const char special[] = "{}\";/*\n\t r_part+-.0123456789e";

		memcpy (m, base, len < ml ? len : ml);
		for (k = (int) len; k < (int) ml; k++)
			m[k] = (char) frnd ();
		for (k = 0; k < edits && ml; k++)
		{
			size_t at = frnd () % ml;
			switch (frnd () % 4)
			{
			case 0: m[at] = (char) frnd (); break;
			case 1: m[at] = special[frnd () % (sizeof(special) - 1)]; break;
			case 2: memset (m + at, (frnd () & 1) ? '"' : '{', (ml - at) < 8 ? ml - at : 8); break;
			case 3: ml = at; break;	/* cut short */
			}
		}
		exercise (m, ml);
		free (m);
	}
	for (n = 0; n < 200; n++)	/* noise */
	{
		size_t	ml = frnd () % 4096, k;
		char	*m = malloc (ml ? ml : 1);

		for (k = 0; k < ml; k++)
			m[k] = (char) frnd ();
		exercise (m, ml);
		free (m);
	}
	free (base);
	printf ("FUZZ OK\n");
	return 0;
}

int main (int argc, char **argv)
{
	int	i, blocks, firstarg = 3;

	if (argc < 3)
		return 2;
	if (!strcmp (argv[1], "fuzz"))
		return fuzz (argv[2], argc > 3 ? atoi (argv[3]) : 20000);
	for (i = 0; i < 768; i++)
		pal[i] = (unsigned char) (i / 3);	/* index i is grey i/255 */
	PS_Init (&cfg, pal);
	if (argc >= 7 && !strcmp (argv[2], "-dp"))
	{
		load (argv[3], NULL);
		blocks = load (argv[4], argv[5]);
		load (argv[6], NULL);
		firstarg = 7;
	}
	else
		blocks = load (argv[2], NULL);
	PS_Finish (&cfg);
	printf ("BLOCKS %d\n", blocks);
	if (!strcmp (argv[1], "parse"))
	{
		dump ();
		for (i = firstarg; i < argc; i++)
			printf ("FIND %s %d\n", argv[i], PS_Find (&cfg, argv[i]));
		return 0;
	}
	return sim (argv[1], argc - firstarg, argv + firstarg);
}
"""


def read(rel):
    return (ROOT / rel).read_text()


def build(cc, td, sanitize=False):
    d = Path(td)
    (d / "driver.c").write_text(DRIVER)
    exe = d / ("drv_san" if sanitize else "drv")
    flags = ["-std=gnu99", "-O1", "-g", "-Wall", "-Wextra", "-Werror"]
    if sanitize:
        flags += ["-fsanitize=address,undefined,float-cast-overflow", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    r = subprocess.run([cc] + flags + ["-I", str((ROOT / CORE_C).parent), str(ROOT / CORE_C), str(d / "driver.c"),
                                       "-lm", "-o", str(exe)], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build:\n" + r.stderr[-3000:])
    return exe


def run(exe, args, td, cfgtext=None):
    if isinstance(cfgtext, tuple):
        paths = []
        for name, text in zip(("before.cfg", "effectinfo.txt", "particlefont.txt", "after.cfg"), cfgtext):
            p = Path(td) / name
            p.write_bytes(text.encode("latin-1"))
            paths.append(str(p))
        args = [args[0], "-dp", *paths] + args[1:]
    elif cfgtext is not None:
        p = Path(td) / "t.cfg"
        p.write_bytes(cfgtext.encode("latin-1"))
        args = [args[0], str(p)] + args[1:]
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0:abort_on_error=0", UBSAN_OPTIONS="halt_on_error=1")
    r = subprocess.run([str(exe)] + args, capture_output=True, text=True, timeout=60, env=env)
    if r.returncode:
        raise Fail("driver %s exited %d:\n%s%s" % (args[0], r.returncode, r.stdout[-2000:], r.stderr[-3000:]))
    return r.stdout


def parse(exe, td, text, *finds):
    out = run(exe, ["parse"] + list(finds), td, text)
    effects, counts, found, ramps = {}, {}, {}, {}
    for line in out.splitlines():
        if line.startswith("COUNTS"):
            counts = dict(kv.split("=") for kv in line.split()[1:])
            counts = {k: int(v) for k, v in counts.items()}
        elif line.startswith("E "):
            parts = line.split("\t")
            d = dict(kv.split("=", 1) for kv in parts[1:])
            effects.setdefault(d["name"], []).append(d)
        elif line.startswith("R "):
            idx, rgb, a, s = line[2:].split("\t")
            ramps.setdefault(idx.split()[0], []).append((rgb, a, s))
        elif line.startswith("FIND"):
            _, n, i = line.split()
            found[n] = int(i)
    return effects, counts, found, out


def one(effects, name):
    if name not in effects:
        raise Fail("effect %s not loaded; have %s" % (name, sorted(effects)))
    if len(effects[name]) != 1:
        raise Fail("effect %s loaded %d times" % (name, len(effects[name])))
    return effects[name][0]


def near(a, b, eps=1e-4):
    return abs(float(a) - float(b)) <= eps * max(1.0, abs(float(b)))


def same(a, b):
    try:
        return near(float(a), float(b))
    except ValueError:
        return a == b


def expect(e, name, **want):
    for k, v in want.items():
        got = e.get(k)
        if got is None:
            raise Fail("%s: no field %s" % (name, k))
        gv, wv = got.split(","), str(v).split(",")
        ok = len(gv) == len(wv) and all(same(a, b) for a, b in zip(gv, wv))
        if not ok:
            raise Fail("%s: %s is %s, want %s" % (name, k, got, v))


def check_rules(exe, td):
    # 1. FTEQW's arithmetic, keyword by keyword
    eff, cnt, _, _ = parse(exe, td, """
r_part a
{
	texture "particles/font.tga"
	tcoords 1 1 63 63 256 2 64
	count 20 3 1
	scale 4 10
	alpha 0.6 0.9
	die 2 0.5
	randomvel 256
	rgb 160 160 240
	veladd 1 3
	orgadd 2
	spawnorg 8 4
	spawnvel 5
	gravity 200
	friction 1 2
	rotationspeed 360
	rotationstart 0 360
	blend add
	spawnmode ball 3 4
	scalefactor 0.8
	spawnchance 0.5
}
""")
    e = one(eff, "a")
    expect(e, "a", tex="particles/font.tga", s="0.00390625,0.00390625,0.246094,0.246094",
           randsmax=2, stride=0.25, count=20, countrand=3, countextra=1, countspacing=0,
           scale=4, scalerand=6, alpha=0.6, alpharand=0.3, die=2, randdie=1.5,
           velwrand="256,256,256", velbias="0,0,0", rgb="0.627451,0.627451,0.941176",
           veladd=1, orgadd=2, spread=8, spreadvert=4, spawnvel=5, spawnvelvert=5,
           gravity=200, friction="1,1,2", rot="6.28319,0", rotstart="0,6.28319",
           blend=2, spawnmode=2, sp1=3, sp2=4, scalefactor=0.8, chance=0.5,
           velocity=1, wsrand=1, frictionflag=1, type=0)
    # the old alphachange form: alpha lost over die
    expect(e, "a", alphachange=-0.3)

    # 2. randomvel's two- and three-word forms, step, rgbf, alphadelta, colorindex
    eff, _, _, _ = parse(exe, td, """
r_part b { randomvel 10 20 ; texture x ; die 1 ; alphadelta -2 ; step 4 2 1 ; colorindex 0x10 4 }
r_part c
{
	texture x
	randomvel 10 -20 60
	rgbf 0.5 0.25 1
	die 3
	rgbdelta 255 0 -255
	alpha 1 1 -0.5
}
""")
    expect(one(eff, "b"), "b", velwrand="10,10,20", velbias="0,0,0", alphachange=-2,
           countspacing=4, count=0.25, countrand=0.5, countextra=1, colorindex=16, colorrand=4)
    expect(one(eff, "c"), "c", velwrand="10,10,40", velbias="0,0,20", rgb="0.5,0.25,1",
           rgbchange="1,0,-1", rgbtime=3, alphachange=-0.5)

    # 3. no texture: a normal effect is a spark, or a sparkfan with a scale;
    #    an explicit type is kept
    eff, _, _, _ = parse(exe, td, """
r_part s1 { count 1 }
r_part s2 { count 1 ; scale 3 }
r_part s3 { type normal ; count 1 }
r_part s4 { type texturedspark ; texture t }
r_part s5 { type beam ; texture t }
r_part s6 { type decal }
""")
    expect(one(eff, "s1"), "s1", type=1)
    expect(one(eff, "s2"), "s2", type=2)
    expect(one(eff, "s3"), "s3", type=0)
    expect(one(eff, "s4"), "s4", type=3, stretch=0.05)
    expect(one(eff, "s5"), "s5", type=4, rotstart="0.0078125,0")
    expect(one(eff, "s6"), "s6", type=5)

    # 4. statement forms: comments, quotes, ';', braces on any line
    eff, cnt, found, _ = parse(exe, td, """// a comment { r_part fake { } }
/* r_part blocked
{ count 9 } */
r_part q1 {
	texture "particles/with space.tga" // trailing
	count 3 /* inline */ ; scale 2
}
r_part Q2 { count 7 }
r_part "q3"
// between name and block
{
	count 8
}
gl_blendsprites 1
r_part namespace h2part
r_effect foo bar
""", "q1", "q2", "Q3", "fake", "blocked")
    if found["fake"] != -1 or found["blocked"] != -1:
        raise Fail("commented-out blocks were read: %r" % found)
    expect(one(eff, "q1"), "q1", tex="particles/with space.tga", count=3, scale=2)
    if found["q2"] < 0 or found["Q3"] < 0:
        raise Fail("names are not found case-insensitively: %r" % found)
    expect(one(eff, "q3"), "q3", count=8)
    if cnt["effects"] != 3:
        raise Fail("non-r_part lines made effects: %r" % cnt)

    # 5. redefinition replaces; '+' chains; assoc by name; '+x' with no x
    eff, cnt, found, _ = parse(exe, td, """
r_part r { count 1 ; scale 9 }
r_part +r { count 2 }
r_part +r { count 3 }
r_part r { count 4 }
r_part +r { count 5 }
r_part head { count 1 ; assoc tail }
r_part tail { count 6 }
r_part +lonely { count 7 }
""", "r", "+r", "lonely", "tail")
    r = one(eff, "r")
    expect(r, "r", count=4, scale=0, assoc="+r")
    plus = eff.get("+r", [])
    if len(plus) != 1 or not near(plus[0]["count"], 5):
        raise Fail("redefining r did not drop its old '+' chain: %r" % plus)
    if found["+r"] != -1:
        raise Fail("a '+' chain link is findable by name")
    expect(one(eff, "head"), "head", assoc="tail")
    expect(one(eff, "lonely"), "lonely", count=7, chain=0)

    # 6. an assoc loop is cut, not followed
    eff, _, _, _ = parse(exe, td, """
r_part l1 { count 1 ; assoc l2 }
r_part l2 { count 1 ; assoc l3 }
r_part l3 { count 1 ; assoc l1 }
r_part self { count 1 ; assoc self }
""")
    loops = [one(eff, n)["assoc"] for n in ("l1", "l2", "l3")]
    if loops.count("-") != 1:
        raise Fail("assoc loop l1>l2>l3>l1 not cut exactly once: %r" % loops)
    expect(one(eff, "self"), "self", assoc="-")

    # 7. unknown vs unsupported keywords, an unclosed block, the cap
    _, cnt, _, _ = parse(exe, td, "r_part k { count 1 ; lightradius 50 ; model x ; bogus 1 ; colour 3 }\n")
    if cnt["ignored"] != 2 or cnt["unknown"] != 2:
        raise Fail("keyword counts: %r, want ignored 2 unknown 2" % cnt)
    eff, cnt, _, _ = parse(exe, td, "r_part open\n{\n\tcount 5\n\tscale 2\n")
    if cnt["unterminated"] != 1:
        raise Fail("unclosed block not counted: %r" % cnt)
    expect(one(eff, "open"), "open", count=5, scale=2)
    many = "".join("r_part e%d { count 1 }\n" % i for i in range(600))
    _, cnt, found, _ = parse(exe, td, many, "e0", "e511", "e512", "e599")
    if cnt["effects"] != 512 or cnt["dropped"] != 88:
        raise Fail("effect cap: %r, want 512 loaded, 88 dropped" % cnt)
    if found["e511"] < 0 or found["e512"] != -1:
        raise Fail("effect cap kept the wrong ones: %r" % found)

    # 8. r_part with no block: warned, and the next statement still read
    eff, _, found, _ = parse(exe, td, "r_part orphan\nr_part next { count 2 }\n", "orphan", "next")
    if found["orphan"] != -1 or found["next"] < 0:
        raise Fail("an r_part with no block swallowed the next one: %r" % found)

    # 9. long words are cut, extra words dropped, ramps capped at 16
    long_tex = "t" * 400
    eff, _, _, _ = parse(exe, td, "r_part w { texture %s ; tcoords %s ; %s }\n" % (
        long_tex, " ".join(["1"] * 40), " ; ".join(["ramp 1 2 3"] * 20)))
    w = one(eff, "w")
    if len(w["tex"]) != 63:
        raise Fail("texture name not cut to 63: %d" % len(w["tex"]))
    if w["ramp"] != "16/0":     # rampmode unset: 16 ramps kept, rampmode none
        raise Fail("ramp entries not capped at 16: %s" % w["ramp"])
    # a word is cut at 127 characters: 150 zeros then a 5 reads as 0
    eff, _, _, _ = parse(exe, td, "r_part z { scale %s5 }\n" % ("0" * 150))
    expect(one(eff, "z"), "z", scale=0)


def sim(exe, td, what, text, *args):
    return run(exe, [what] + list(args), td, text)


def nums(line, key):
    m = re.search(key + r"=([-\d.e,+]+)", line)
    return [float(x) for x in m.group(1).split(",")]


def check_sim(exe, td):
    out = sim(exe, td, "count", "r_part a { count 10 ; die 1 }", "a", "1")
    if "SPAWNED 10 " not in out:
        raise Fail("count 10 spawned: " + out)
    out = sim(exe, td, "count", "r_part a { count 10 ; die 1 }", "a", "2.5")
    if "SPAWNED 25 " not in out:
        raise Fail("count 10 x 2.5 spawned: " + out)
    out = sim(exe, td, "count", "r_part a { count 0 0 2 ; die 1 }", "a", "1")
    if "SPAWNED 2 " not in out:
        raise Fail("countextra 2 spawned: " + out)
    out = sim(exe, td, "count", "r_part a { count 1 }", "a", "0")
    if "SPAWNED 1 " not in out:
        raise Fail("FTEQW's count-1 die-0 rounds up to one: " + out)
    out = sim(exe, td, "count", "r_part a { count 50 ; die 1 ; spawnchance 0 }", "a", "1")
    if "SPAWNED 0 " not in out:
        raise Fail("spawnchance 0 spawned: " + out)

    out = sim(exe, td, "trail", "r_part a { step 4 ; die 1 }", "a", "4")
    xs = sorted(float(l.split()[1]) for l in out.splitlines() if l.startswith("X "))
    if xs != [float(4 * i) for i in range(10)]:
        raise Fail("step 4 over 40 units: %r" % xs)
    out = sim(exe, td, "trail", "r_part a { count 12 ; die 1 }", "a", "0.25")
    if "SPAWNED 3\n" not in out:
        raise Fail("12 per second over a quarter second: " + out)

    out = sim(exe, td, "step", "r_part a { count 1 ; die 10 ; gravity 100 }", "a", "0.5:0.5", "1:0.5")
    l1, l2 = [l for l in out.splitlines() if l.startswith("T ")]
    if not (near(nums(l1, "vel")[2], -50) and near(nums(l1, "org")[2], 0) and near(nums(l2, "org")[2], -25)
            and near(nums(l2, "vel")[2], -100)):
        raise Fail("gravity 100, two half-second steps:\n" + out)

    out = sim(exe, td, "step", "r_part a { count 1 ; die 10 ; velbias 100 0 0 ; friction 1 }", "a", "0.5:0.5")
    l1 = [l for l in out.splitlines() if l.startswith("T ")][0]
    if not (near(nums(l1, "org")[0], 50) and near(nums(l1, "vel")[0], 50)):
        raise Fail("friction 1 for half a second:\n" + out)

    out = sim(exe, td, "step", "r_part a { count 3 ; die 1 }", "a", "0.5:0.5", "1.5:1")
    if "T 0.5 ALIVE 3" not in out or "T 1.5 ALIVE 0" not in out:
        raise Fail("die 1:\n" + out)

    out = sim(exe, td, "step", "r_part a { count 1 ; die 2 ; alpha 1 }", "a", "1:1")
    if not near(nums([l for l in out.splitlines() if l.startswith("T ")][0], "rgba")[3], 0.5):
        raise Fail("alpha 1 over die 2, one second:\n" + out)

    out = sim(exe, td, "step", "r_part a { count 1 ; die 1 ; rampmode lerp ; ramp 0 0 0 1 2 ; ramp 255 255 255 0 4 }",
              "a", "0.25:0.25")
    rgba = nums([l for l in out.splitlines() if l.startswith("T ")][0], "rgba")
    sc = nums([l for l in out.splitlines() if l.startswith("T ")][0], "scale")[0]
    if not (near(rgba[0], 0.5) and near(rgba[3], 0.5) and near(sc, 3)):
        raise Fail("lerp ramp at a quarter of die:\n" + out)

    # the generic fallback's tint: the head only, Hexen II's halved alpha past 255
    out = sim(exe, td, "tint", "r_part p { count 1 ; die 1 ; rgb 0 0 255 ; assoc c }\nr_part c { count 1 ; die 1 ; rgb 0 255 0 }",
              "p", "37")
    got = {l.split()[1]: nums(l, "rgba") for l in out.splitlines() if l.startswith("C ")}
    if not (near(got["p"][0], 37 / 255.0) and near(got["p"][3], 1) and near(got["c"][1], 1) and near(got["c"][0], 0)):
        raise Fail("palette tint 37:\n" + out)
    out = sim(exe, td, "tint", "r_part p { count 1 ; die 1 }", "p", "300")
    got = {l.split()[1]: nums(l, "rgba") for l in out.splitlines() if l.startswith("C ")}
    if not (near(got["p"][0], 44 / 255.0) and near(got["p"][3], 0.5)):
        raise Fail("palette tint 300 (translucent 44):\n" + out)

    out = sim(exe, td, "beam", "r_part b { type beam ; count 4 ; die 1 }", "b")
    if "SPAWNED 4 LINKS 3" not in out:
        raise Fail("4 beam particles, 3 links: " + out)

    out = sim(exe, td, "chain", "r_part x { count 2 ; die 1 }\nr_part +x { count 3 ; die 1 }", "x")
    if "SPAWNED 5 TOTAL 5" not in out:
        raise Fail("x and its '+' chain: " + out)

    out = sim(exe, td, "pool", "r_part a { count 20 ; die 1 }", "a")
    if "SPAWNED 8 REFUSED 1 ACTIVE 8" not in out or "AGAIN 8 ACTIVE 8" not in out:
        raise Fail("a pool of 8 asked for 20:\n" + out)


INFO = """// DarkPlaces uses a new effect line instead of braces.
effect TE_EXPLOSION
type smoke
count 4
countabsolute 2
tex 8 12
size 2 5
sizeincrease 1
color 0xFF0000 0x00FFFF
alpha 256 128 64
time 3 1
originoffset 1 2 3
velocityoffset 4 5 6
gravity 0.5
airfriction 0.25
rotate 0 90 -180 180
notunderwater
effect TR_ROCKET
type spark
stretchfactor 2
trailspacing 5
originjitter 1 2 3
velocityjitter 4 5 6
velocitymultiplier 2
effect te_explosion
type bubble
count 3
underwater
effect TE_EXPLOSION
countabsolute 1
type alphastatic
alpha 256 256 128
"""  # all three explosion layers are part of the same effect


def dp(text, font="", before="", after=""):
    return before, text, font, after


def check_effectinfo(exe, td):
    cfg = dp(INFO.rstrip(), before="r_part te_explosion {count 91} r_part +te_explosion {count 77}")
    eff, cnt, found, _ = parse(exe, td, cfg, "te_explosion", "tr_rocket")
    if min(found.values()) < 0 or cnt["unknown"] or cnt["ignored"]:
        raise Fail(f"effectinfo: {found}, {cnt}")
    expect(one(eff, "TE_EXPLOSION"), "smoke", count=4, countextra=2, type=0,
           tex="particles/particlefont", s="0,0.25,0.125,0.125", randsmax=4, stride=0.125,
           scale=8, scalerand=12, scaledelta=4, rgb="1,0,0", rgbrand="-1,1,1",
           alpha=0.5, alpharand=0.5, alphachange=-0.25, die=3, randdie=2,
           velbias="4,5,6", gravity=400, friction="0.25,0.25,0.25",
           rotstart="0.785398,1.570796", rot="-3.14159,6.28319", premul=2)
    expect(one(eff, "TR_ROCKET"), "spark", type=3, stretch=0.08, countspacing=5,
           velwrand="4,5,6", orgwrand="1,2,3", veladd=2)
    for mode, want in (("count", 11), ("submerged", 7)):
        out = sim(exe, td, mode, cfg, "te_explosion", "2")
        if f"SPAWNED {want} " not in out:
            raise Fail(f"effectinfo layered {mode}: {out}")
    out = sim(exe, td, "count", dp(INFO, after="r_part TE_EXPLOSION { count 7 }"), "te_explosion", "1")
    if "SPAWNED 7 " not in out:
        raise Fail("r_part did not replace every effectinfo layer: " + out)

    # Explicit lifetime does not pre-age alpha. Without time, fade determines expiry.
    motion = dp("""effect p
count 1
originoffset 1 2 3
velocityoffset 4 5 6
gravity 0.5
alpha 256 256 128
color 0xff0000 0x00ffff
time 1 4""")
    out = sim(exe, td, "step", motion, "p", "0.5:0.5")
    line = out.splitlines()[-1]
    rgba = nums(line, "rgba")
    if (nums(line, "org") != [3, 4.5, 6] or nums(line, "vel") != [4, 5, -194] or
            not near(rgba[3], 0.75) or not near(rgba[0] + rgba[1], 1) or not near(rgba[1], rgba[2])):
        raise Fail("effectinfo motion, correlated color or alpha: " + out)
    out = sim(exe, td, "step", dp("effect p\ncount 1\nalpha 256 256 128"), "p", "1:1", "2.1:1.1")
    if "T 1 ALIVE 1" not in out or "T 2.1 ALIVE 0" not in out:
        raise Fail("effectinfo fade-derived lifetime: " + out)
    for text, effect, xs in (("effect TR_ROCKET\ntrailspacing 5", "tr_rocket", range(0, 40, 5)),
                             ("effect b\ntype beam\ntex 60 60", "b", [0, 40])):
        out = sim(exe, td, "trail", dp(text), effect)
        if sorted(float(l.split()[1]) for l in out.splitlines() if l.startswith("X ")) != list(xs):
            raise Fail("effectinfo trail: " + out)

    cfg = dp("""effect a
tex 255 256
tex -1 2
tex 256 260
alpha 1
staincolor 0 0
effect
count 99
effect b
tex 0 1
orientation spark
blend alpha
effect c
tex 60 60
type blood""", font='-1 x\n256 y\n255 "particles/fog"\n0 0.25 0 0.5 0.5 particles/custom')
    eff, cnt, _, _ = parse(exe, td, cfg)
    if cnt["unknown"] != 3 or cnt["ignored"] != 1 or cnt["dropped"] != 1:
        raise Fail(f"effectinfo malformed statements: {cnt}")
    expect(one(eff, "a"), "custom sprite", count=0, tex="particles/fog", s="0,0,1,1")
    expect(one(eff, "b"), "custom atlas", tex="particles/custom", s="0.25,0.5,0.5,0", type=3, premul=1)
    expect(one(eff, "c"), "blood", tex="particles/nexbeam", gravity=800, blend=6)


def corpus_text():
    kw = """
r_part all
{
	texture "particles/x.tga"
	tcoords 0 0 32 32 64 4 0.25
	atlas 4 2 7
	rotation 0 360 -90 90
	beamtexstep 64
	beamtexspeed 2
	scale 1 9
	scalerand 2
	scalefactor 2
	scaledelta -3
	stretchfactor -4 2
	count 4 2 1
	alpha 1 0.5 -0.2
	alpharand 0.1
	alphadelta -1
	die 0.5 2
	randomvel 50 -20 90
	veladd 1 2
	orgadd -3 3
	orgbias 1 2 3
	velbias 4 5 6
	orgwrand 7 8 9
	velwrand 1 1 1
	friction 0.5 1 2
	gravity -100
	assoc second
	colorindex 300 8
	colorrand 3
	citracer
	red 255
	green 128
	blue 0
	rgb 1 2 3
	rgbf 0.1 0.2 0.3
	reddelta 1
	greendelta 2
	bluedelta 3
	rgbdelta 1 2 3
	rgbdeltaf 0.1 0.2 0.3
	rgbdeltatime 0.4
	redrand 1
	greenrand 2
	bluerand 3
	rgbrand 1 2 3
	rgbrandf 0.1 0.2 0.3
	rgbrandsync 0.5
	redrandsync 0.1
	greenrandsync 0.2
	bluerandsync 0.3
	blend premul_add
	spawnmode telebox 0.5 4
	type texturedspark
	spawnorg 16 8
	spawnvel 30 10
	spawnchance 0.9
	rampmode lerp
	rampindexlist 1 2 300 4
	rampindex 300 0.5 2
	ramp 1 2 3 0.5 2
	ramp 9
	lightradius 50
	model foo.mdl
}
r_part second { type beam ; count 6 ; spawnmode uniformcircle 2 ; spawnorg 20 ; die 1 }
r_part +second { type spark ; step 2 ; spawnmode spiral 64 90 ; die 1 }
r_part tr { step 3 ; spawnmode tracer ; spawnvel 30 ; die 1 }
r_part ci { step 3 ; spawnmode circle ; spawnorg 4 ; die 1 }
r_part ba { count 8 ; spawnmode ball ; spawnorg 4 ; die 1 }
r_part db { count 8 ; spawnmode distball 1 2 ; spawnorg 4 4 ; die 1 }
r_part ls { count 64 ; spawnmode lavasplash ; spawnorg 32 64 ; die 1 }
r_part sf { count 8 ; spawnmode syncfield ; die 1 }
r_part rn { count 8 ; rampmode nearest ; rampindex 3 ; rampindex 7 ; die 1 }
r_part rd { count 8 ; rampmode delta ; ramp 1 1 1 1 1 ; die 1 }
r_part zero { count 3 ; die 0 ; spawnmode lavasplash 0 0 ; spawnorg 0 }
r_part huge { count 1e30 ; die 1e30 ; scale nan ; spawnorg inf }
r_part tok { tcoords 1 2 3 4 5 6 7 8 9 10 11 12 13 14 999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999 }
r_part neg { count -5 ; step 0 ; tcoords 0 0 1 1 0 0 0 ; atlas 0 -9 -99 }
"""
    return kw


def check_fuzz(cc, td, iters):
    exe = build(cc, td, sanitize=True)
    p = Path(td) / "corpus.cfg"
    p.write_text(corpus_text() + INFO + "tex 256 256\n0 0 0 1 1 particles/atlas\n")
    out = run(exe, ["fuzz", str(p), str(iters)], td)
    if "FUZZ OK" not in out:
        raise Fail("fuzz did not finish: " + out[-500:])
    # the demo config this tree ships must load clean
    _, cnt, found, _ = parse(exe, td, read(DEMO), "te_explosion", "pe4_2", "tr_rocket", "tr_blood")
    if cnt["unknown"] or cnt["ignored"] or cnt["unterminated"] or any(v < 0 for v in found.values()):
        raise Fail("%s does not load clean: %r %r" % (DEMO, cnt, found))


def check_oracle(exe, td):
    if len(sys.argv) > 1:
        path = Path(sys.argv[1])
    elif "FTEQW_DIR" in os.environ:
        path = Path(os.environ["FTEQW_DIR"]) / "engine/partcfgs/h2part.cfg"
    else:
        return "optional h2part.cfg not supplied"
    text = path.read_text()
    names = [m.group(1) for m in re.finditer(r"^r_part\s+(\S+)\s*(?://.*)?$", text, re.M)
             if m.group(1) != "namespace"]
    plain = sorted(set(n for n in names if not n.startswith("+")))
    _, cnt, found, out = parse(exe, td, text, *plain)
    blocks = int(re.search(r"BLOCKS (\d+)", out).group(1))
    if blocks != len(names):
        raise Fail("h2part.cfg: %d r_part blocks, %d read" % (len(names), blocks))
    missing = [n for n in plain if found.get(n, -1) < 0]
    if missing:
        raise Fail("h2part.cfg effects not found: %r" % missing[:10])
    if cnt["unknown"] or cnt["unterminated"]:
        raise Fail("h2part.cfg: unknown keywords %d, unclosed blocks %d" % (cnt["unknown"], cnt["unterminated"]))
    return "FTEQW h2part.cfg: %d blocks, %d effects found, %d unsupported keywords" % (
        blocks, len(plain), cnt["ignored"])


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    with tempfile.TemporaryDirectory() as td:
        try:
            exe = build(cc, td)
            check_rules(exe, td)
            check_sim(exe, td)
            check_effectinfo(exe, td)
            note = check_oracle(exe, td)
            check_fuzz(cc, td, 20000)
        except Fail as f:
            sys.exit("FAIL: scripted particles (#1304 R1):\n" + str(f))
    print("PASS scripted particles (#1304 R1): r_part, effectinfo, simulation, "
          "ASan/UBSan exact-buffer fuzz; " + note)


if __name__ == "__main__":
    main()

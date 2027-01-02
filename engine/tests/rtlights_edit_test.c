/* Standalone C99 test for engine/h2shared/r_rtlights_edit.h (#1304 L2):
 * round-trip serialization against r_rtlights_parse.c, crosshair picking,
 * grid snapping, clipboard copy, and property editing.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "r_rtlights.h"
#include "r_rtlights_edit.h"

static int failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) { \
			fprintf (stderr, "rtlights_edit: " __VA_ARGS__); \
			fputc ('\n', stderr); \
			failures++; \
		} \
	} while (0)

static int Near (float a, float b, float eps)
{
	return fabsf (a - b) <= eps;
}

static void TestSnap (void)
{
	float in[3] = { 13.8f, -14.2f, 0.0f }, out[3];

	RTL_SnapOrigin (out, in, 0.0f);
	CHECK (Near (out[0], 13.8f, 1e-5f) && Near (out[1], -14.2f, 1e-5f), "grid 0 leaves origin intact");

	RTL_SnapOrigin (out, in, 4.0f);
	CHECK (Near (out[0], 12.0f, 1e-5f) && Near (out[1], -16.0f, 1e-5f) && Near (out[2], 0.0f, 1e-5f),
	       "grid 4 snaps to nearest multiple: got %.2f %.2f %.2f", out[0], out[1], out[2]);
}

static void TestRoundTrip (void)
{
	rtlight_t	src[3], dst[4];
	rtworld_t	world;
	char		buf[1024];
	size_t		off = 0;
	int		n;
	float		org0[3] = { 128.0f, -64.0f, 32.0f };
	float		org1[3] = { -256.5f, 512.25f, 96.0f };
	float		org2[3] = { 0.0f, 0.0f, 160.0f };

	/* 0: shadow-casting colored light with corona and fade */
	RTL_InitDefaultLight (&src[0], org0);
	src[0].radius = src[0].light = 320.0f;
	src[0].color[0] = 1.0f; src[0].color[1] = 0.5f; src[0].color[2] = 0.25f;
	src[0].style = 5;
	src[0].corona = 1.25f;
	src[0].coronasize = 0.4f;
	src[0].fademin = 256.0f;
	src[0].fademax = 1024.0f;

	/* 1: noshadow spotlight */
	RTL_InitDefaultLight (&src[1], org1);
	src[1].flags |= RTL_NOSHADOW | RTL_SPOT;
	src[1].radius = src[1].light = 450.0f;
	RTL_PitchYawToDir (35.0f, -120.0f, src[1].spotdir);
	src[1].spotcos = (float)cos (60.0 * (M_PI / 360.0));

	/* 2: plain white default light */
	RTL_InitDefaultLight (&src[2], org2);

	for (n = 0; n < 3; n++)
	{
		size_t w = RTL_FormatLight (&src[n], buf + off, sizeof(buf) - off);
		CHECK (w > 0, "format light %d succeeded", n);
		off += w;
	}
	CHECK (strstr (buf, "\n!") != NULL, "noshadow light serialized with ! prefix");
	CHECK (strstr (buf, "fov=60") != NULL, "spotlight serialized with fov=60");
	CHECK (strstr (buf, "fademin=256") != NULL && strstr (buf, "fademax=1024") != NULL,
	       "fade distances serialized");

	memset (&world, 0, sizeof(world));
	n = RTL_ImportLights (buf, dst, 4, &world);
	CHECK (n == 1 && world.numlights == 3 && world.badrows == 0,
	       "RTL_ImportLights parsed all 3 rows cleanly (ret %d, numlights %d, bad %d)",
	       n, world.numlights, world.badrows);

	for (n = 0; n < 3; n++)
	{
		CHECK (Near (dst[n].origin[0], src[n].origin[0], 0.1f) &&
		       Near (dst[n].origin[1], src[n].origin[1], 0.1f) &&
		       Near (dst[n].origin[2], src[n].origin[2], 0.1f),
		       "origin round-trip light %d", n);
		CHECK (Near (dst[n].radius, src[n].radius, 0.5f), "radius round-trip light %d", n);
		CHECK (Near (dst[n].color[0], src[n].color[0], 0.01f) &&
		       Near (dst[n].color[1], src[n].color[1], 0.01f) &&
		       Near (dst[n].color[2], src[n].color[2], 0.01f),
		       "color round-trip light %d", n);
		CHECK (dst[n].style == src[n].style, "style round-trip light %d", n);
		CHECK ((dst[n].flags & RTL_NOSHADOW) == (src[n].flags & RTL_NOSHADOW),
		       "noshadow round-trip light %d", n);
		CHECK ((dst[n].flags & RTL_SPOT) == (src[n].flags & RTL_SPOT),
		       "spot flag round-trip light %d", n);
		CHECK (Near (dst[n].corona, src[n].corona, 0.01f), "corona round-trip light %d", n);
		CHECK (Near (dst[n].coronasize, src[n].coronasize, 0.01f), "coronasize round-trip light %d", n);
		CHECK (Near (dst[n].fademin, src[n].fademin, 0.5f) &&
		       Near (dst[n].fademax, src[n].fademax, 0.5f),
		       "fade round-trip light %d", n);
	}
	CHECK (Near (dst[1].spotdir[0], src[1].spotdir[0], 0.01f) &&
	       Near (dst[1].spotdir[1], src[1].spotdir[1], 0.01f) &&
	       Near (dst[1].spotdir[2], src[1].spotdir[2], 0.01f),
	       "spotlight direction round-trip");
	CHECK (Near (dst[1].spotcos, src[1].spotcos, 0.01f), "spotlight cone round-trip");
}

static void TestPick (void)
{
	rtlight_t	lights[3];
	float		o0[3] = { 100.0f, 0.0f, 0.0f };
	float		o1[3] = { 200.0f, 5.0f, 0.0f };
	float		o2[3] = { -100.0f, 0.0f, 0.0f };
	float		eye[3] = { 0.0f, 0.0f, 0.0f };
	float		dir[3] = { 1.0f, 0.0f, 0.0f };
	float		offdir[3] = { 0.0f, 1.0f, 0.0f };

	RTL_InitDefaultLight (&lights[0], o0);
	RTL_InitDefaultLight (&lights[1], o1);
	RTL_InitDefaultLight (&lights[2], o2);

	CHECK (RTL_PickLight (lights, 3, eye, dir, 512.0f) == 0, "picks center light directly on ray");
	CHECK (RTL_PickLight (lights, 3, eye, dir, 50.0f) == -1, "respects maxdist");
	CHECK (RTL_PickLight (lights, 3, eye, offdir, 512.0f) == -1, "rejects lights outside cone");
	CHECK (RTL_PickLight (lights + 2, 1, eye, dir, 512.0f) == -1, "ignores light behind camera");
}

static void TestCopyAndProperties (void)
{
	rtlight_t	a, b;
	float		oa[3] = { 10, 20, 30 }, ob[3] = { 90, 80, 70 };
	int		spatial = 0;
	char		err[128];
	const char	*args3[3];

	RTL_InitDefaultLight (&a, oa);
	RTL_InitDefaultLight (&b, ob);
	b.entnum = 42;
	b.leaf = 7;

	args3[0] = "350";
	CHECK (RTL_ApplyProperty (&a, "radius", 1, args3, &spatial, err, sizeof(err)) && spatial == 1 && Near (a.radius, 350.0f, 1e-4f),
	       "radius edit");
	args3[0] = "0.5";
	CHECK (RTL_ApplyProperty (&a, "radiusscale", 1, args3, &spatial, err, sizeof(err)) && spatial == 1 && Near (a.radius, 175.0f, 1e-4f),
	       "radiusscale edit");
	args3[0] = "0.8"; args3[1] = "0.4"; args3[2] = "0.2";
	CHECK (RTL_ApplyProperty (&a, "color", 3, args3, &spatial, err, sizeof(err)) && spatial == 0 && Near (a.color[1], 0.4f, 1e-4f),
	       "color edit");
	args3[0] = "0.5";
	CHECK (RTL_ApplyProperty (&a, "colorscale", 1, args3, &spatial, err, sizeof(err)) && Near (a.color[0], 0.4f, 1e-4f),
	       "uniform colorscale edit");
	args3[0] = "11";
	CHECK (RTL_ApplyProperty (&a, "style", 1, args3, &spatial, err, sizeof(err)) && a.style == 11, "style edit");
	args3[0] = "0";
	CHECK (RTL_ApplyProperty (&a, "shadows", 1, args3, &spatial, err, sizeof(err)) && (a.flags & RTL_NOSHADOW), "shadows 0");
	args3[0] = "1";
	CHECK (RTL_ApplyProperty (&a, "shadows", 1, args3, &spatial, err, sizeof(err)) && !(a.flags & RTL_NOSHADOW), "shadows 1");
	args3[0] = "1.5";
	CHECK (RTL_ApplyProperty (&a, "corona", 1, args3, &spatial, err, sizeof(err)) && Near (a.corona, 1.5f, 1e-4f), "corona edit");
	args3[0] = "0.3";
	CHECK (RTL_ApplyProperty (&a, "coronasize", 1, args3, &spatial, err, sizeof(err)) && Near (a.coronasize, 0.3f, 1e-4f), "coronasize edit");
	args3[0] = "45";
	CHECK (RTL_ApplyProperty (&a, "fov", 1, args3, &spatial, err, sizeof(err)) && (a.flags & RTL_SPOT), "fov enables spot");
	args3[0] = "20"; args3[1] = "90";
	CHECK (RTL_ApplyProperty (&a, "angles", 2, args3, &spatial, err, sizeof(err)) && a.spotdir[1] > 0.8f, "angles edit");
	args3[0] = "0";
	CHECK (RTL_ApplyProperty (&a, "fov", 1, args3, &spatial, err, sizeof(err)) && !(a.flags & RTL_SPOT), "fov 0 clears spot");
	args3[0] = "50"; args3[1] = "-10"; args3[2] = "5";
	CHECK (RTL_ApplyProperty (&a, "move", 3, args3, &spatial, err, sizeof(err)) && spatial == 1 && Near (a.origin[0], 60.0f, 1e-4f),
	       "move edit");

	/* Invalid inputs rejected cleanly */
	args3[0] = "-5";
	CHECK (!RTL_ApplyProperty (&a, "radius", 1, args3, &spatial, err, sizeof(err)), "negative radius rejected");
	args3[0] = "999";
	CHECK (!RTL_ApplyProperty (&a, "style", 1, args3, &spatial, err, sizeof(err)), "out-of-range style rejected");
	args3[0] = "180";
	CHECK (!RTL_ApplyProperty (&a, "fov", 1, args3, &spatial, err, sizeof(err)), "fov >= 180 rejected");
	CHECK (!RTL_ApplyProperty (&a, "bogus", 1, args3, &spatial, err, sizeof(err)), "unknown property rejected");

	RTL_CopyLightInfo (&b, &a);
	CHECK (Near (b.origin[0], 90.0f, 1e-4f) && b.entnum == 42 && b.leaf == 7,
	       "copy preserves destination origin, entnum and leaf");
	CHECK (Near (b.radius, a.radius, 1e-4f) && b.style == a.style && Near (b.corona, a.corona, 1e-4f),
	       "copy transfers light attributes");
}

int main (void)
{
	TestSnap ();
	TestRoundTrip ();
	TestPick ();
	TestCopyAndProperties ();

	if (failures)
	{
		fprintf (stderr, "rtlights_edit: %d failure(s)\n", failures);
		return 1;
	}
	puts ("PASS rtlights_edit_test");
	return 0;
}

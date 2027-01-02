/*
 * postprocshader_test.c -- unit tests for gl_postprocshader.h (#1304 P3).
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gl_postprocshader.h"

static int failures;

static void check (int cond, const char *msg)
{
	if (!cond)
	{
		fprintf (stderr, "FAIL: %s\n", msg);
		failures++;
	}
}

static void test_lookup_and_names (void)
{
	int i;

	check (PP_ShaderLookup ("") == PP_SHADER_NONE, "empty -> NONE");
	check (PP_ShaderLookup (NULL) == PP_SHADER_NONE, "NULL -> NONE");
	check (PP_ShaderLookup ("none") == PP_SHADER_NONE, "none -> NONE");
	check (PP_ShaderLookup ("OFF") == PP_SHADER_NONE, "OFF -> NONE");
	check (PP_ShaderLookup ("0") == PP_SHADER_NONE, "0 -> NONE");
	check (PP_ShaderIsExplicitOff ("  \"none\"  "), "quoted/spaced none is explicit off");
	check (!PP_ShaderIsExplicitOff ("sepia"), "sepia is not explicit off");
	check (!PP_ShaderIsExplicitOff ("my_custom"), "unknown name is not explicit off");

	check (PP_ShaderLookup ("grayscale") == PP_SHADER_GRAYSCALE, "grayscale");
	check (PP_ShaderLookup ("GreyScale") == PP_SHADER_GRAYSCALE, "GreyScale alias");
	check (PP_ShaderLookup ("mono") == PP_SHADER_GRAYSCALE, "mono alias");
	check (PP_ShaderLookup ("1") == PP_SHADER_GRAYSCALE, "1 -> grayscale");

	check (PP_ShaderLookup ("  \"SEPIA\" ") == PP_SHADER_SEPIA, "quoted/spaced SEPIA");
	check (PP_ShaderLookup ("invert") == PP_SHADER_INVERT, "invert");
	check (PP_ShaderLookup ("negative") == PP_SHADER_INVERT, "negative alias");
	check (PP_ShaderLookup ("crt") == PP_SHADER_CRT, "crt");
	check (PP_ShaderLookup ("scanlines") == PP_SHADER_CRT, "scanlines alias");
	check (PP_ShaderLookup ("vignette") == PP_SHADER_VIGNETTE, "vignette");
	check (PP_ShaderLookup ("sharpen") == PP_SHADER_SHARPEN, "sharpen");
	check (PP_ShaderLookup ("unsharp") == PP_SHADER_SHARPEN, "unsharp alias");
	check (PP_ShaderLookup ("posterize") == PP_SHADER_POSTERIZE, "posterize");
	check (PP_ShaderLookup ("chromatic") == PP_SHADER_CHROMATIC, "chromatic");
	check (PP_ShaderLookup ("ca") == PP_SHADER_CHROMATIC, "ca alias");
	check (PP_ShaderLookup ("edge") == PP_SHADER_EDGE, "edge");
	check (PP_ShaderLookup ("sobel") == PP_SHADER_EDGE, "sobel alias");
	check (PP_ShaderLookup ("outline") == PP_SHADER_EDGE, "outline alias");
	check (PP_ShaderLookup ("nightvision") == PP_SHADER_NIGHTVISION, "nightvision");
	check (PP_ShaderLookup ("nvg") == PP_SHADER_NIGHTVISION, "nvg alias");
	check (PP_ShaderLookup ("10") == PP_SHADER_NIGHTVISION, "10 -> nightvision");
	check (PP_ShaderLookup ("11") == PP_SHADER_NONE, "out-of-range 11 -> NONE");
	check (PP_ShaderLookup ("doesnotexist") == PP_SHADER_NONE, "unknown -> NONE");

	/* Every canonical name round-trips to its own enum id */
	for (i = 0; i < PP_SHADER_COUNT; i++)
	{
		const char *nm = PP_ShaderCanonicalName ((pp_shader_id_t)i);
		check (nm != NULL && nm[0] != '\0', "canonical name non-empty");
		check ((int)PP_ShaderLookup (nm) == i, "canonical name round-trips");
	}
}

static void test_rel_name_validation (void)
{
	check (PP_ShaderValidRelName ("warm_retro"), "underscore allowed");
	check (PP_ShaderValidRelName ("my-filter.v1"), "dash and single dot allowed");
	check (PP_ShaderValidRelName ("  \"clean\" "), "trimmed quoted name allowed");
	check (!PP_ShaderValidRelName (""), "empty rejected");
	check (!PP_ShaderValidRelName (".hidden"), "leading dot rejected");
	check (!PP_ShaderValidRelName ("../evil"), "path traversal rejected");
	check (!PP_ShaderValidRelName ("a..b"), "double dot rejected");
	check (!PP_ShaderValidRelName ("sub/dir"), "slash rejected");
	check (!PP_ShaderValidRelName ("sub\\dir"), "backslash rejected");
	check (!PP_ShaderValidRelName ("bad space"), "embedded space rejected");
}

static void test_strength_and_presets (void)
{
	pp_shader_preset_t p;
	float nan_v = 0.0f / 0.0f;

	check (PP_ShaderPackStrength (0.0f) == 0, "strength 0 -> 0");
	check (PP_ShaderPackStrength (-1.0f) == 0, "negative -> 0");
	check (PP_ShaderPackStrength (nan_v) == 0, "NaN -> 0");
	check (PP_ShaderPackStrength (1.0f) == 1000, "1.0 -> 1000");
	check (PP_ShaderPackStrength (0.75f) == 750, "0.75 -> 750");
	check (PP_ShaderPackStrength (5.0f) == 2000, "5.0 clamps to 2000");

	check (PP_ShaderParsePreset ("# comment\n// another\nshader sepia\nstrength = 0.65\n", &p) == 1,
	       "valid preset parses");
	check (p.mode == PP_SHADER_SEPIA && p.has_strength == 1 && fabsf (p.strength - 0.65f) < 1e-5f,
	       "preset sepia + 0.65");

	check (PP_ShaderParsePreset ("base crt\n", &p) == 1, "base alias without strength");
	check (p.mode == PP_SHADER_CRT && p.has_strength == 0, "has_strength == 0 when omitted");

	check (PP_ShaderParsePreset ("shader unknown_fx\nstrength 1.0\n", &p) == 0,
	       "unknown shader in preset rejected");
	check (PP_ShaderParsePreset ("# empty preset\n", &p) == 0, "empty preset rejected");
}

int main (void)
{
	test_lookup_and_names ();
	test_rel_name_validation ();
	test_strength_and_presets ();

	if (failures)
	{
		fprintf (stderr, "postprocshader_test: %d failure(s)\n", failures);
		return 1;
	}
	printf ("postprocshader_test: all 10 presets and parser checks passed\n");
	return 0;
}

/* diff_harness.c -- bit-for-bit C vs Rust differential oracle for mod_placeholder.
 *
 * Compiles engine/h2shared/mod_placeholder.c under C_* renamed symbols and links
 * directly against engine_rs (--features mod_placeholder), comparing every output
 * byte and returned size across NULL, Quake/Hexen2-like, uniform, all-255, and
 * tie-heavy palettes as well as repeated cached calls in isolated child processes.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mod_placeholder.h"

typedef unsigned char byte;
typedef int qboolean;
typedef float vec3_t[3];
#ifndef true
#define true 1
#endif
#ifndef false
#define false 0
#endif

#include "genmodel.h"

/* Global palette read by the linked Rust mod_placeholder module. */
byte *host_basepal = NULL;

/* Separate palette and renamed entry point for the C reference oracle. */
static byte *c_host_basepal = NULL;

static int32_t c_little_long (int32_t v)
{
	const uint16_t probe = 1;
	if (*(const uint8_t *)&probe == 1)
		return v;
	return (int32_t)(
		(((uint32_t)v & 0x000000FFu) << 24) |
		(((uint32_t)v & 0x0000FF00u) << 8) |
		(((uint32_t)v & 0x00FF0000u) >> 8) |
		(((uint32_t)v & 0xFF000000u) >> 24));
}

static float c_little_float (float f)
{
	int32_t bits;
	float out;
	memcpy (&bits, &f, sizeof(bits));
	bits = c_little_long (bits);
	memcpy (&out, &bits, sizeof(out));
	return out;
}

static size_t c_strlcpy (char *dst, const char *src, size_t siz)
{
	size_t srclen = strlen (src);
	if (siz != 0)
	{
		size_t copy = (srclen >= siz) ? (siz - 1) : srclen;
		memcpy (dst, src, copy);
		dst[copy] = '\0';
	}
	return srclen;
}

#define LittleLong		c_little_long
#define LittleFloat		c_little_float
#define q_strlcpy		c_strlcpy
#define host_basepal		c_host_basepal
#define Mod_SynthPlaceholderMDL	C_Mod_SynthPlaceholderMDL

#include "../../../h2shared/mod_placeholder.c"

#undef LittleLong
#undef LittleFloat
#undef q_strlcpy
#undef host_basepal
#undef Mod_SynthPlaceholderMDL

static uint32_t rng_state = 0xC0FFEE42u;

static uint32_t next_u32 (void)
{
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return x;
}

static void compare_case_in_child (const char *name, byte *pal1, byte *pal2)
{
	pid_t pid;
	int status = 0;

	fflush (NULL);
	pid = fork ();
	if (pid < 0)
	{
		perror ("fork");
		exit (2);
	}
	if (pid == 0)
	{
		size_t c_sz1 = 0, r_sz1 = 0;
		size_t c_sz2 = 0, r_sz2 = 0;
		const byte *c_p1, *r_p1, *c_p2, *r_p2;
		size_t i;

		c_host_basepal = pal1;
		host_basepal = pal1;

		c_p1 = (const byte *)C_Mod_SynthPlaceholderMDL (&c_sz1);
		r_p1 = (const byte *)Mod_SynthPlaceholderMDL (&r_sz1);

		if (!c_p1 || !r_p1)
		{
			fprintf (stderr, "FAIL %s: null return pointer (c=%p r=%p)\n",
				name, (const void *)c_p1, (const void *)r_p1);
			_exit (1);
		}
		if (c_sz1 != r_sz1 || c_sz1 != PH_BUFSIZE)
		{
			fprintf (stderr, "FAIL %s: size mismatch c=%zu r=%zu expected=%zu\n",
				name, c_sz1, r_sz1, (size_t)PH_BUFSIZE);
			_exit (1);
		}
		for (i = 0; i < c_sz1; i++)
		{
			if (c_p1[i] != r_p1[i])
			{
				fprintf (stderr,
					"FAIL %s: byte[%zu] C=0x%02x != Rust=0x%02x\n",
					name, i, c_p1[i], r_p1[i]);
				_exit (1);
			}
		}

		/* Mutate palette and verify both C and Rust return the cached buffer unchanged. */
		c_host_basepal = pal2;
		host_basepal = pal2;

		c_p2 = (const byte *)C_Mod_SynthPlaceholderMDL (&c_sz2);
		r_p2 = (const byte *)Mod_SynthPlaceholderMDL (&r_sz2);

		if (c_p2 != c_p1 || r_p2 != r_p1)
		{
			fprintf (stderr, "FAIL %s: cached pointer changed\n", name);
			_exit (1);
		}
		if (c_sz2 != c_sz1 || r_sz2 != r_sz1)
		{
			fprintf (stderr, "FAIL %s: cached size changed\n", name);
			_exit (1);
		}
		if (memcmp (c_p2, r_p2, c_sz2) != 0)
		{
			fprintf (stderr, "FAIL %s: cached bytes diverged\n", name);
			_exit (1);
		}
		_exit (0);
	}

	if (waitpid (pid, &status, 0) < 0)
	{
		perror ("waitpid");
		exit (2);
	}
	if (!WIFEXITED (status) || WEXITSTATUS (status) != 0)
	{
		fprintf (stderr, "FAIL %s: child exited with status %d\n", name, status);
		exit (1);
	}
}

int main (void)
{
	byte pal_uniform[256 * 3];
	byte pal_all255[256 * 3];
	byte pal_h2like[256 * 3];
	byte pal_ties[256 * 3];
	byte pal_index255_exact[256 * 3];
	byte pal_index254_exact[256 * 3];
	byte pal_rand[256 * 3];
	int i, trial;

	/* 1. Uniform gray palette */
	memset (pal_uniform, 128, sizeof(pal_uniform));

	/* 2. All-255 white palette */
	memset (pal_all255, 255, sizeof(pal_all255));

	/* 3. Quake/Hexen2-like 16-ramp palette */
	for (i = 0; i < 256; i++)
	{
		int ramp = i / 16;
		int shade = i % 16;
		pal_h2like[i * 3 + 0] = (byte)(((ramp & 3) * 64 + shade * 4) & 255);
		pal_h2like[i * 3 + 1] = (byte)((((ramp >> 2) & 3) * 60 + shade * 5) & 255);
		pal_h2like[i * 3 + 2] = (byte)(((ramp * 15) + shade * 6) & 255);
	}

	/* 4. Tie-heavy palette with symmetric distances around pink and black */
	for (i = 0; i < 256; i++)
	{
		pal_ties[i * 3 + 0] = 200;
		pal_ties[i * 3 + 1] = 200;
		pal_ties[i * 3 + 2] = 200;
	}
	pal_ties[10 * 3 + 0] = 160; pal_ties[10 * 3 + 1] = 91; pal_ties[10 * 3 + 2] = 83;
	pal_ties[20 * 3 + 0] = 158; pal_ties[20 * 3 + 1] = 91; pal_ties[20 * 3 + 2] = 83;
	pal_ties[30 * 3 + 0] = 159; pal_ties[30 * 3 + 1] = 92; pal_ties[30 * 3 + 2] = 83;
	pal_ties[50 * 3 + 0] = 3;   pal_ties[50 * 3 + 1] = 4;  pal_ties[50 * 3 + 2] = 0;
	pal_ties[60 * 3 + 0] = 0;   pal_ties[60 * 3 + 1] = 5;  pal_ties[60 * 3 + 2] = 0;

	/* 5. Exact pink and black placed ONLY at excluded transparent index 255 */
	memset (pal_index255_exact, 250, sizeof(pal_index255_exact));
	pal_index255_exact[255 * 3 + 0] = PH_PINK_R;
	pal_index255_exact[255 * 3 + 1] = PH_PINK_G;
	pal_index255_exact[255 * 3 + 2] = PH_PINK_B;

	/* 6. Exact pink at last opaque index 254, exact black at index 255 */
	memset (pal_index254_exact, 240, sizeof(pal_index254_exact));
	pal_index254_exact[254 * 3 + 0] = PH_PINK_R;
	pal_index254_exact[254 * 3 + 1] = PH_PINK_G;
	pal_index254_exact[254 * 3 + 2] = PH_PINK_B;
	pal_index254_exact[255 * 3 + 0] = 0;
	pal_index254_exact[255 * 3 + 1] = 0;
	pal_index254_exact[255 * 3 + 2] = 0;

	compare_case_in_child ("null_palette", NULL, pal_h2like);
	compare_case_in_child ("uniform_palette", pal_uniform, NULL);
	compare_case_in_child ("all255_palette", pal_all255, pal_h2like);
	compare_case_in_child ("h2like_palette", pal_h2like, pal_ties);
	compare_case_in_child ("tie_heavy_palette", pal_ties, pal_uniform);
	compare_case_in_child ("index255_excluded", pal_index255_exact, pal_h2like);
	compare_case_in_child ("index254_included", pal_index254_exact, pal_uniform);

	for (trial = 0; trial < 32; trial++)
	{
		char label[64];
		for (i = 0; i < 256 * 3; i++)
			pal_rand[i] = (byte)(next_u32 () & 0xFFu);
		snprintf (label, sizeof(label), "random_palette_%d", trial);
		compare_case_in_child (label, pal_rand, (trial & 1) ? NULL : pal_h2like);
	}

	printf ("PASS: mod_placeholder C vs Rust differential oracle (39 palette/cache scenarios, %zu bytes each)\n",
		(size_t)PH_BUFSIZE);
	return 0;
}

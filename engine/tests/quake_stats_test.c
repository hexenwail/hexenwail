/*
 * quake_stats_test.c -- the Quake player's HUD stats (#997)
 *
 * quake_stats.h maps a Quake player entity's fields onto the cl.stats[]
 * indices Quake's status bar reads, cut to the widths Quake's protocol 15
 * gave them.  This pins three things:
 *
 * 1. The indices are Quake's (Ironwail Quake/quakedef.h) and STAT_ITEMS is
 *    QuakeWorld's 15 -- the same index engine/hexenworld/shared/quakedef.h
 *    uses -- and none of them lands on an index Hexen II's own client fills
 *    (STAT_FRAGS 1, STAT_WEAPON 2, STAT_ARMOR 4, STAT_WEAPONFRAME 5 and the
 *    level totals 11..14), so a Quake stat can never overwrite one.
 * 2. The wire widths: health a signed short, ammo a byte, items a full
 *    long with serverflags' episode sigils in bits 28..31.
 * 3. Values QuakeC can produce that C cannot convert (NaN, out of range)
 *    come out defined.
 *
 * The send/parse sites live in TUs that cannot link without the engine, so
 * -- the bmodel_vbo_test.c pattern -- they are pinned against the source
 * text: the server sends at spawn and every frame, the client hands every
 * svc_updatestat to the Quake HUD and reads Quake's svc_intermission without
 * a payload only when the server said so, and the map change's texture
 * purge tells the HUD its art is gone (without that, e1m2 drew e1m1's dead
 * texture names).
 *
 * Usage: ./quake_stats_test [engine source dir]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quake_stats.h"

static int failures;

#define CHECK(cond, what) do { if (!(cond)) { printf ("FAIL: %s\n", what); failures++; } } while (0)

static const char *EngineSourceDir (int argc, char **argv)
{
#ifdef QUAKE_STATS_TEST_ENGINE_SOURCE_DIR
	(void)argc; (void)argv;
	return QUAKE_STATS_TEST_ENGINE_SOURCE_DIR;
#else
	static char	dir[1024];
	const char	*self = __FILE__;
	const char	*tail = strstr (self, "tests/");
	size_t		len;

	if (argc > 1)
		return argv[1];
	if (!tail || tail == self)
		return ".";
	len = (size_t)(tail - self) - 1;
	if (len >= sizeof(dir))
		return ".";
	memcpy (dir, self, len);
	dir[len] = '\0';
	return dir;
#endif
}

static char *ReadSource (const char *dir, const char *relative)
{
	char	path[2048];
	FILE	*f;
	long	size;
	char	*buf;

	snprintf (path, sizeof(path), "%s/%s", dir, relative);
	f = fopen (path, "rb");
	if (!f)
	{
		printf ("FAIL: cannot open %s\n", path);
		failures++;
		return NULL;
	}
	fseek (f, 0, SEEK_END);
	size = ftell (f);
	fseek (f, 0, SEEK_SET);
	buf = (char *) malloc (size + 1);
	if (!buf || fread (buf, 1, size, f) != (size_t) size)
	{
		printf ("FAIL: cannot read %s\n", path);
		failures++;
		fclose (f);
		free (buf);
		return NULL;
	}
	buf[size] = 0;
	fclose (f);
	return buf;
}

/* needle appears in src, and after `after' if that is given. */
static int Contains (const char *src, const char *after, const char *needle)
{
	if (!src)
		return 0;
	if (after)
	{
		src = strstr (src, after);
		if (!src)
			return 0;
	}
	return strstr (src, needle) != NULL;
}

static void TestIndices (void)
{
	static const int hexen2_owned[] = { 1, 2, 4, 5, 11, 12, 13, 14 };
	int	i, j;

	CHECK (STAT_HEALTH == 0, "STAT_HEALTH is Quake's 0");
	CHECK (STAT_AMMO == 3, "STAT_AMMO is Quake's 3");
	CHECK (STAT_SHELLS == 6 && STAT_NAILS == 7 && STAT_ROCKETS == 8 && STAT_CELLS == 9,
	       "ammo stats are Quake's 6..9, in Sbar_DrawInventory's STAT_SHELLS+i order");
	CHECK (STAT_ACTIVEWEAPON == 10, "STAT_ACTIVEWEAPON is Quake's 10");
	CHECK (STAT_ITEMS == 15, "STAT_ITEMS is QuakeWorld's 15");
	CHECK (STAT_QUAKEHUD == 31, "STAT_QUAKEHUD is the last of MAX_CL_STATS (32)");
	CHECK (QStat_Index (0) == STAT_QUAKEHUD, "the HUD switch is sent first");
	CHECK (QStat_Index (-1) == -1 && QStat_Index (QSTAT_COUNT) == -1, "QStat_Index bounds");

	for (i = 0; i < QSTAT_COUNT; i++)
	{
		int idx = QStat_Index (i);

		CHECK (idx >= 0 && idx < 32, "every stat fits cl.stats[MAX_CL_STATS]");
		for (j = 0; j < (int)(sizeof(hexen2_owned) / sizeof(hexen2_owned[0])); j++)
			CHECK (idx != hexen2_owned[j], "no Quake stat lands on a Hexen II client stat");
		for (j = 0; j < i; j++)
			CHECK (idx != QStat_Index (j), "no two Quake stats share an index");
	}
}

static void Compute (const qstat_source_t *s, int out[QSTAT_COUNT])
{
	memset (out, 0x55, sizeof(int) * QSTAT_COUNT);
	QStat_Compute (s, out);
}

static void TestValues (void)
{
	qstat_source_t	s;
	int		out[QSTAT_COUNT];

	/* A Quake player at E1M1's start: 100 health, the shotgun, 25 shells. */
	memset (&s, 0, sizeof(s));
	s.health = 100;
	s.currentammo = 25;
	s.ammo_shells = 25;
	s.weapon = 1;		/* IT_SHOTGUN */
	s.items = 1 | 256 | 4096;	/* IT_SHOTGUN | IT_SHELLS | IT_AXE */
	Compute (&s, out);
	CHECK (out[0] == QHUD_QUAKE && QHUD_QUAKE == 1, "STAT_QUAKEHUD is 1 for Quake's maps");
	CHECK (out[1] == 100, "health");
	CHECK (out[2] == 25, "currentammo");
	CHECK (out[3] == 25 && out[4] == 0 && out[5] == 0 && out[6] == 0, "shells, nails, rockets, cells");
	CHECK (out[7] == 1, "active weapon");
	CHECK (out[8] == (1 | 256 | 4096), "items");

	/* Every weapon, full ammo (impulse 9), the axe in hand. */
	s.ammo_shells = 100;
	s.ammo_nails = 200;
	s.ammo_rockets = 100;
	s.ammo_cells = 200;
	s.weapon = 4096;
	Compute (&s, out);
	CHECK (out[3] == 100 && out[4] == 200 && out[5] == 100 && out[6] == 200, "full ammo fits a byte");
	CHECK (out[7] == 4096, "the axe is not cut to Quake's byte");

	/* Ammo past a byte wraps as Quake's MSG_WriteByte did. */
	s.ammo_nails = 300;
	Compute (&s, out);
	CHECK (out[4] == 300 - 256, "ammo is a byte on the wire");

	/* Health: a gib takes it far below zero; a short keeps the sign. */
	s.health = -40;
	Compute (&s, out);
	CHECK (out[1] == -40, "negative health survives");
	s.health = 99.9f;
	Compute (&s, out);
	CHECK (out[1] == 99, "health truncates toward zero, as C's conversion");
	s.health = 40000;
	Compute (&s, out);
	CHECK (out[1] == 40000 - 65536, "health is a signed short on the wire");

	/* Sigils: serverflags 1..15 become items bits 28..31. */
	s.items = 4096;
	s.serverflags = 15;
	Compute (&s, out);
	CHECK ((unsigned int) out[8] == (4096u | 0xf0000000u), "sigils in bits 28..31");
	s.serverflags = 2;
	Compute (&s, out);
	CHECK ((unsigned int) out[8] == (4096u | (2u << 28)), "the second sigil alone");

	/* Nothing undefined from QuakeC's floats. */
	s.health = NAN;
	s.currentammo = 1e30f;
	s.ammo_shells = -1e30f;
	s.items = NAN;
	s.serverflags = 0;
	Compute (&s, out);
	CHECK (out[1] == 0, "NaN health is 0");
	CHECK (out[2] == 255, "an enormous count saturates before the byte cut");
	CHECK (out[3] == 0, "an enormous negative count saturates before the byte cut");
	CHECK (out[8] == 0, "NaN items is 0");
	CHECK (QStat_Int (2147483648.0f) == 2147483647, "QStat_Int saturates high");
	CHECK (QStat_Int (2147483520.0f) == 2147483520, "last float below 2^31 survives");
	CHECK (QStat_Int (INFINITY) == INT32_MAX, "positive infinity saturates high");
	CHECK (QStat_Int (-INFINITY) == INT32_MIN, "negative infinity saturates low");

	s.weapon = -NAN;
	s.serverflags = 2;
	Compute (&s, out);
	CHECK (out[7] == 0, "negative NaN weapon is 0");
	CHECK (out[8] == (2 << 28), "NaN items preserve the episode sigil");

	/* The Quake player on Hexen II's maps (#1174): the same bar, Hexen
	 * II's intermission. */
	s.hexen2_world = 1;
	Compute (&s, out);
	CHECK (out[0] == QHUD_HEXEN2_WORLD && QHUD_HEXEN2_WORLD != QHUD_QUAKE && QHUD_HEXEN2_WORLD != 0,
	       "STAT_QUAKEHUD says Hexen II's world");
	CHECK (QStat_Int (-3e9f) == (-2147483647 - 1), "QStat_Int saturates low");
}

static void TestSites (const char *dir)
{
	char	*sv = ReadSource (dir, "hexen2/sv_quakestats.c");
	char	*frame = ReadSource (dir, "hexen2/host_serverframe.h");
	char	*host = ReadSource (dir, "hexen2/host.c");
	char	*dhost = ReadSource (dir, "hexen2/server/host.c");
	char	*cmd = ReadSource (dir, "hexen2/host_cmd.c");
	char	*dcmd = ReadSource (dir, "hexen2/server/host_cmd.c");
	char	*signon = ReadSource (dir, "hexen2/host_signon.inc");
	char	*parse = ReadSource (dir, "hexen2/cl_parse.c");
	char	*sbar = ReadSource (dir, "hexen2/sbar.c");
	char	*rmisc = ReadSource (dir, "hexen2/gl_rmisc.c");
	char	*glscr = ReadSource (dir, "h2shared/gl_screen.c");
	char	*swscr = ReadSource (dir, "h2shared/screen.c");
	char	*overlays = ReadSource (dir, "h2shared/scr_overlays.inc");

	CHECK (Contains (sv, NULL, "progs->crc == 5927"),
	       "the server sends Quake stats only for Quake's v6 player code");
	CHECK (Contains (sv, "SV_WriteQuakeStats", "svc_updatestat"), "stats travel as svc_updatestat");
	CHECK (Contains (sv, "SV_WriteQuakeStats", "&client->message"), "on the reliable channel");
	CHECK (Contains (host, NULL, "host_serverframe.h") && Contains (dhost, NULL, "host_serverframe.h") &&
	       Contains (frame, NULL, "SV_UpdateQuakeStats ();\n\tSV_SendClientMessagesQuake ();"),
	       "both H2 hosts send changes before flushing");
	CHECK (Contains (cmd, NULL, "host_signon.inc") && Contains (dcmd, NULL, "host_signon.inc") &&
	       Contains (signon, "STAT_MONSTERS", "SV_SpawnQuakeStats (host_client);"),
	       "both H2 hosts send every stat at spawn");
	CHECK (Contains (parse, "case svc_updatestat:", "SbarQ_StatChanged (i, old, cl.stats[i]);"),
	       "the client tells the Quake HUD about each stat");
	CHECK (Contains (sv, NULL, "progs == pr_qplayer_image"),
	       "the Quake player on Hexen II's maps gets Quake's HUD too (#1174)");
	CHECK (Contains (sv, "SV_QuakeField", "va(\"qc.%s\", name)"),
	       "there, Quake's private fields are read under their qc. names");
	CHECK (Contains (sv, "SV_WriteQuakeStats", "src.hexen2_world = (progs == pr_qplayer_image);"),
	       "and the client is told the world is Hexen II's");
	CHECK (Contains (parse, "case svc_finale:", "if (cl.stats[STAT_QUAKEHUD] != QHUD_QUAKE)"),
	       "svc_finale only from Quake's world");
	CHECK (Contains (glscr, "else if (cl.intermission &&", "SCR_DrawIntermission ();") &&
	       Contains (swscr, "else if (cl.intermission)", "SCR_DrawIntermission ();") &&
	       Contains (overlays, "static void SCR_DrawIntermission", "if (SbarQ_Screens ())\n\t\tSbarQ_IntermissionScreen ();\n\telse\n\t\tSB_IntermissionOverlay ();"),
	       "Hexen II's intermission screen on Hexen II's maps, GL/GLES and software");
	CHECK (Contains (glscr, NULL, "if (!cl.intermission || SbarQ_Screens ())") &&
	       Contains (swscr, NULL, "if (!cl.intermission || SbarQ_Screens ())"),
	       "and no 3D view under it, as in Hexen II");
	CHECK (Contains (parse, "case svc_intermission:", "if (cl.stats[STAT_QUAKEHUD] == QHUD_QUAKE)"),
	       "Quake's payload-less svc_intermission only when the server said so");
	CHECK (Contains (sbar, "int Sbar_Draw(void)", "if (SbarQ_Active ())\n\t\treturn SbarQ_Draw ();"),
	       "Sbar_Draw hands over to the Quake HUD");
	CHECK (Contains (rmisc, "void D_ClearOpenGLTextures", "SbarQ_TexturesPurged ();"),
	       "a map change's texture purge drops the Quake HUD's late-loaded art");

	free (sv);
	free (frame);
	free (host);
	free (dhost);
	free (cmd);
	free (dcmd);
	free (signon);
	free (parse);
	free (sbar);
	free (rmisc);
	free (glscr);
	free (swscr);
	free (overlays);
}

int main (int argc, char **argv)
{
	TestIndices ();
	TestValues ();
	TestSites (EngineSourceDir (argc, argv));

	if (failures)
	{
		printf ("%d failure(s)\n", failures);
		return 1;
	}
	printf ("quake_stats_test: all checks passed\n");
	return 0;
}

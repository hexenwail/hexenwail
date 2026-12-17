/*
 * Gate test for engine/h2shared/cfgshare.h: Portal of Praevus shares the base
 * game's config.cfg instead of keeping its own.
 *
 * The bug: switching from the base game to Portals ran unbindall and then
 * exec'd <userdir>/portals/config.cfg, a stale file from an older session, so
 * every bind made in the base game was lost -- in the reported case Portals
 * came up with no keyboard movement at all.  The end-to-end check that a bind
 * survives "game portals" is tools/test_portals_shared_config.py; this pins
 * the rules it rests on.
 */
#include <stdio.h>

#include "cfgshare.h"

static int	failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) \
		{ \
			fprintf(stderr, "cfgshare: " __VA_ARGS__); \
			fputc('\n', stderr); \
			failures++; \
		} \
	} while (0)

static void test_which_gamedirs_share (void)
{
	CHECK(CfgShare_GamedirUsesBase ("portals"), "portals must share data1's config");
	CHECK(CfgShare_GamedirUsesBase ("PORTALS"), "gamedir match must ignore case (Windows installs)");
	CHECK(CfgShare_GamedirUsesBase ("Portals"), "gamedir match must ignore case");
	CHECK(!CfgShare_GamedirUsesBase ("data1"), "data1 is the base, nothing to redirect");
	CHECK(!CfgShare_GamedirUsesBase ("sot"), "a real mod keeps its own config");
	CHECK(!CfgShare_GamedirUsesBase ("portalsx"), "prefix must not match");
	CHECK(!CfgShare_GamedirUsesBase ("portal"), "a shorter name must not match");
	CHECK(!CfgShare_GamedirUsesBase (""), "empty gamedir");
	CHECK(!CfgShare_GamedirUsesBase (NULL), "NULL gamedir");
}

static void test_which_files_share (void)
{
	CHECK(CfgShare_IsConfigName ("config.cfg"), "config.cfg is the shared file");
	CHECK(CfgShare_IsConfigName ("CONFIG.CFG"), "name match must ignore case");
	CHECK(!CfgShare_IsConfigName ("autoexec.cfg"), "autoexec.cfg stays per gamedir");
	CHECK(!CfgShare_IsConfigName ("default.cfg"), "default.cfg is the game's, never redirected");
	CHECK(!CfgShare_IsConfigName ("config.cfg.bak"), "suffix must not match");
	CHECK(!CfgShare_IsConfigName ("myconfig.cfg"), "writeconfig myconfig stays in the gamedir");
	CHECK(!CfgShare_IsConfigName (NULL), "NULL name");
}

static void test_path_in_portals (void)
{
	CHECK(CfgShare_PathInPortals ("/home/u/.hexen2/portals/config.cfg"), "userdir portals");
	CHECK(CfgShare_PathInPortals ("/opt/hexen2/Portals/config.cfg"), "case-insensitive dir");
	CHECK(CfgShare_PathInPortals ("C:\\Games\\Hexen2\\portals\\config.cfg"), "Windows separators");
	CHECK(CfgShare_PathInPortals ("C:/Games/Hexen2\\PORTALS/config.cfg"), "mixed separators");
	CHECK(CfgShare_PathInPortals ("portals/config.cfg"), "relative path");
	CHECK(!CfgShare_PathInPortals ("/home/u/.hexen2/data1/config.cfg"), "data1");
	CHECK(!CfgShare_PathInPortals ("/home/u/.hexen2/mymod/config.cfg"), "a mod");
	CHECK(!CfgShare_PathInPortals ("/home/u/portalsx/config.cfg"), "longer dir name");
	CHECK(!CfgShare_PathInPortals ("/home/u/xportals/config.cfg"), "suffix match");
	CHECK(!CfgShare_PathInPortals ("/portals/sub/config.cfg"), "only the parent directory counts");
	CHECK(!CfgShare_PathInPortals ("config.cfg"), "no directory part");
	CHECK(!CfgShare_PathInPortals (""), "empty path");
	CHECK(!CfgShare_PathInPortals (NULL), "NULL path");
}

static void test_read_choice (void)
{
	const char *uportals = "/u/.hexen2/portals/config.cfg";
	const char *bportals = "/opt/hexen2/portals/config.cfg";
	const char *udata1 = "/u/.hexen2/data1/config.cfg";
	const char *umod = "/u/.hexen2/mymod/config.cfg";

	/* The reported case: Portals with a stale portals/config.cfg.  Must read
	 * data1's, whatever the two files' ages: mtimes are not trusted (the web
	 * launcher stamps every restored file with the restore time). */
	CHECK(CfgShare_ReadBase ("portals", 1, uportals) == 1,
	      "stale userdir portals config must not shadow data1's");
	CHECK(CfgShare_ReadBase ("portals", 1, bportals) == 1,
	      "a loose basedir portals config must not shadow data1's");
	CHECK(CfgShare_ReadBase ("Portals", 1, uportals) == 1, "gamedir case");

	/* The lookup found data1's own file, or nothing, or a pak member. */
	CHECK(CfgShare_ReadBase ("portals", 1, udata1) == 1, "portals, only data1's exists");
	CHECK(CfgShare_ReadBase ("portals", 1, NULL) == 1, "portals, lookup found a pak copy");

	/* Fresh install: no data1 config yet.  Ordinary lookup everywhere. */
	CHECK(CfgShare_ReadBase ("portals", 0, uportals) == 0, "no base file: ordinary lookup");
	CHECK(CfgShare_ReadBase ("portals", 0, NULL) == 0, "nothing anywhere: ordinary lookup");
	CHECK(CfgShare_ReadBase ("mymod", 0, uportals) == 0, "mod, no base file: ordinary lookup");

	/* A mod on top of portals with no config of its own would inherit
	 * portals' frozen file: give it data1's instead. */
	CHECK(CfgShare_ReadBase ("mymod", 1, uportals) == 1,
	      "a mod must not inherit the frozen portals config");
	CHECK(CfgShare_ReadBase ("mymod", 1, bportals) == 1,
	      "nor a loose basedir portals one");

	/* Everything else is the ordinary lookup, unchanged. */
	CHECK(CfgShare_ReadBase ("mymod", 1, umod) == 0, "a mod reads its own config");
	CHECK(CfgShare_ReadBase ("mymod", 1, udata1) == 0, "a mod falling through to data1's");
	CHECK(CfgShare_ReadBase ("mymod", 1, NULL) == 0, "a mod's pak copy");
	CHECK(CfgShare_ReadBase ("data1", 1, udata1) == 0, "the base game");
}

int main (void)
{
	test_which_gamedirs_share ();
	test_which_files_share ();
	test_path_in_portals ();
	test_read_choice ();

	if (failures)
	{
		fprintf (stderr, "cfgshare: %d failure(s)\n", failures);
		return 1;
	}
	printf ("cfgshare: all checks passed\n");
	return 0;
}

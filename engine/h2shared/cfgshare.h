/* cfgshare.h -- which config.cfg a gamedir reads and writes.
 *
 * Every gamedir used to keep its own config.cfg, the mission pack included.
 * "game portals" (the Mods menu, or -portals) runs unbindall and then execs
 * hexen.rc -> default.cfg -> config.cfg, and the config.cfg it found was
 * <userdir>/portals/config.cfg -- left over from whenever Portals was last
 * played, starting with its own unbindall.  Every bind made in the base game
 * was gone, and a stale file from an older build could leave Portals with no
 * keyboard movement at all while the base game played fine.
 *
 * Portal of Praevus is Raven's own expansion, played with the same hands, so
 * it now shares the base game's file: <userdir>/data1/config.cfg.  Real mods
 * (-game sot, karma2, ...) keep their own, as they do in QuakeSpasm and
 * Ironwail, because a mod can genuinely want different settings.
 *
 * Header-only and free of engine types so engine/tests/cfgshare_test.c can
 * pin the rules without linking the filesystem.
 */

#ifndef HX2_CFGSHARE_H
#define HX2_CFGSHARE_H

#include <ctype.h>
#include <stddef.h>
#include <string.h>

/* Nonzero with buf set to the OS path to read or write when `name' is
 * redirected in the current gamedir; 0 means use the gamedir and searchpath as
 * usual.  Defined in engine/rust/quakefs_target.c, which every target
 * compiles; a constant 0 in h2ded and hwsv.  Declared here rather than in
 * quakefs.h, whose every prototype the Rust quakefs port must define. */
int FS_SharedConfigPath (const char *name, int for_write, char *buf, size_t size);

/* Case-insensitive ASCII compare, local so the header needs no q_stdinc. */
static inline int CfgShare_StrEqNoCase (const char *a, const char *b)
{
	for ( ; *a && *b; a++, b++)
	{
		if (tolower ((unsigned char)*a) != tolower ((unsigned char)*b))
			return 0;
	}
	return *a == *b;
}

/* Does `gamedir' keep its config.cfg in data1's directory instead of its own?
 * Only the mission pack.  A mod launched on top of portals (game mymod 1)
 * writes its own, like any other mod. */
static inline int CfgShare_GamedirUsesBase (const char *gamedir)
{
	return gamedir && CfgShare_StrEqNoCase (gamedir, "portals");
}

/* Is `name' the file this applies to?  Only config.cfg: autoexec.cfg and
 * anything else a player execs by name are read through the searchpath as
 * always, so a portals/autoexec.cfg still works. */
static inline int CfgShare_IsConfigName (const char *name)
{
	return name && CfgShare_StrEqNoCase (name, "config.cfg");
}

/* Is `ospath' a file directly inside a directory named portals (any case)?
 * That is where the searchpath finds the mission pack's own config.cfg:
 * <userdir>/portals/config.cfg, or a loose <basedir>/portals/config.cfg.
 * Both separators, because Windows paths can carry either. */
static inline int CfgShare_PathInPortals (const char *ospath)
{
	const char	*end, *dir;
	char		name[8];
	size_t		len;

	if (!ospath)
		return 0;
	end = ospath + strlen (ospath);
	while (end > ospath && end[-1] != '/' && end[-1] != '\\')
		end--;
	if (end == ospath)
		return 0;		/* no directory part */
	end--;				/* the separator before the file name */
	dir = end;
	while (dir > ospath && dir[-1] != '/' && dir[-1] != '\\')
		dir--;
	len = (size_t)(end - dir);
	if (len != 7)
		return 0;
	memcpy (name, dir, 7);
	name[7] = '\0';
	return CfgShare_StrEqNoCase (name, "portals");
}

/* Which config.cfg to READ.  Returns 1 to read data1's file by its OS path,
 * 0 to fall back to the ordinary searchpath lookup.
 *
 *   gamedir    the current gamedir (fs_gamedir_nopath)
 *   have_base  data1 has a config.cfg (the userdir copy, else a basedir one)
 *   own_path   the OS path the ordinary lookup would read, or NULL when it
 *              finds nothing or finds a pak member
 *
 * The rule: once data1 has a config.cfg, a portals/config.cfg is never read
 * again -- not in the mission pack, and not in a mod launched on top of it
 * (-game mymod -portals) that has no config.cfg of its own and would
 * otherwise inherit portals' file, which nothing writes any more.  With no
 * data1 file yet, the ordinary lookup stands, so a first launch still gets
 * whatever config.cfg the install has.
 *
 * Deliberately no "newer file wins" migration: mtimes are not trustworthy.
 * The web launcher restores every file from IndexedDB at launch, stamping
 * each with the restore time in key order (portals/ after data1/), and clock
 * skew or a copy that resets mtimes does the same on a desktop.  Each of
 * those made a stale portals file beat data1's on every launch and then get
 * written over data1's.  The cost of the simple rule is that a player who
 * only ever played Portals, but has a data1 config.cfg, starts from data1's
 * binds once; their old file stays on disk, untouched. */
static inline int CfgShare_ReadBase (const char *gamedir, int have_base, const char *own_path)
{
	if (!have_base)
		return 0;
	if (CfgShare_GamedirUsesBase (gamedir))
		return 1;
	return CfgShare_PathInPortals (own_path);
}

#endif	/* HX2_CFGSHARE_H */

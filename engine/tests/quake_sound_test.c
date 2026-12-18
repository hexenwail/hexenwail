/*
 * quake_sound_test.c -- every sound from the game its source belongs to
 * (#997, #1168)
 *
 * Quake and Hexen II ship 24 sounds under the same names (misc/secret.wav,
 * plats/plat1.wav, ambience/drip1.wav, ...), and a crossover map can need
 * both copies at once: Quake's secret door and Hexen II's player.  The
 * server keeps them apart by name -- a Quake-side sound is precached as
 * "quake:<name>" -- and the client reads that one from the Quake PAKs only.
 *
 * This pins:
 * 1. quake_sound.h's rule: which requests take the private name, what file
 *    a private name stands for, and that misc/null.wav (the server's "stop
 *    the channel") never changes;
 * 2. the sites that apply it, against the source text (the
 *    bmodel_vbo_test.c pattern; they cannot link without the engine):
 *    Quake's gamecode precaches and plays under the private name, Hexen II's
 *    plays the copy it precached, a Quake map's fixtures and the Quake
 *    splash are Quake's files, the client loads a private name from path_id
 *    0, ambient_drip is a crossover spawn again, and HexenWorld is untouched;
 * 3. the other Quake-gamecode pieces of the same PR: cvar("registered")
 *    answers from Quake's data, the powerup tints, centerprint line breaks.
 *
 * Usage: ./quake_sound_test [engine source dir]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quake_sound.h"

static int failures;

#define CHECK(cond, what) do { if (!(cond)) { printf ("FAIL: %s\n", what); failures++; } } while (0)

static const char *EngineSourceDir (int argc, char **argv)
{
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

/* The text of the function whose definition starts with signature: from the
 * signature to the first line that is a lone closing brace. */
static char *Function (const char *src, const char *signature)
{
	const char	*start, *end;
	char		*out;

	if (!src || !(start = strstr (src, signature)))
		return NULL;
	end = strstr (start, "\n}\n");
	if (!end)
		return NULL;
	out = (char *) malloc (end - start + 3);
	memcpy (out, start, end - start + 2);
	out[end - start + 2] = 0;
	return out;
}

static int Has (const char *text, const char *needle)
{
	return text && strstr (text, needle) != NULL;
}

static void TestRule (void)
{
	char	buf[64];

	CHECK (!strcmp (QUAKE_SOUND_PREFIX, "quake:") && QUAKE_SOUND_PREFIX_LEN == 6,
	       "the private prefix is quake: (a colon is in no pak or file name)");
	CHECK (QuakeSound_IsQuake ("quake:misc/secret.wav"), "a private name is Quake's");
	CHECK (!QuakeSound_IsQuake ("misc/secret.wav"), "a plain name is not");
	CHECK (!QuakeSound_IsQuake ("quake/misc/secret.wav"), "quake/ is not the prefix");
	CHECK (!strcmp (QuakeSound_FileName ("quake:misc/secret.wav"), "misc/secret.wav"),
	       "a private name loads the file under sound/ of the same name");
	CHECK (!strcmp (QuakeSound_FileName ("misc/secret.wav"), "misc/secret.wav"),
	       "a plain name loads itself");

	CHECK (QuakeSound_Wants (1, 1, "misc/secret.wav"),
	       "Quake's side with a Quake PAK mounted takes the private name");
	CHECK (!QuakeSound_Wants (0, 1, "misc/secret.wav"),
	       "Hexen II's side keeps the plain name on a Quake map");
	CHECK (!QuakeSound_Wants (1, 0, "misc/secret.wav"),
	       "nothing changes with no Quake PAK mounted (plain Hexen II)");
	CHECK (!QuakeSound_Wants (1, 1, "misc/null.wav"),
	       "misc/null.wav stays plain: the server reads it as stop");
	CHECK (!QuakeSound_Wants (1, 1, "quake:misc/secret.wav"), "a private name is never prefixed twice");
	CHECK (!QuakeSound_Wants (1, 1, ""), "an empty name is left for the caller's error");

	CHECK (QuakeSound_Name (buf, sizeof(buf), "plats/plat1.wav") && !strcmp (buf, "quake:plats/plat1.wav"),
	       "QuakeSound_Name builds quake:<name>");
	CHECK (!QuakeSound_Name (buf, 10, "plats/plat1.wav"), "QuakeSound_Name refuses what does not fit");
	CHECK (QuakeSound_Name (buf, 7, "") && !strcmp (buf, "quake:"), "QuakeSound_Name fits exactly");
}

static void TestServer (const char *dir)
{
	char	*cmds = ReadSource (dir, "h2shared/pr_cmds.c");
	char	*edict = ReadSource (dir, "h2shared/pr_edict.c");
	char	*phys = ReadSource (dir, "rust/phys_target.c");
	char	*f;

	f = Function (cmds, "static qboolean PR_QuakeSideSound (const char *samp)");
	CHECK (Has (f, "QuakeSound_Wants (PR_InQuakeCode (), FS_QuakeMode () != FS_QUAKE_NONE, samp)"),
	       "the side is the running code (PR_InQuakeCode), never the mode or argv");
	free (f);

	f = Function (cmds, "static void PF_precache_sound (void)");
	CHECK (Has (f, "PR_PrecacheSoundFromSide (G_STRING(OFS_PARM0));"), "precache_sound goes by side");
	free (f);
	f = Function (cmds, "static void PR_PrecacheSoundSide (const char *s, qboolean quake_side)");
	CHECK (Has (f, "QuakeSound_Wants (quake_side, FS_QuakeMode () != FS_QUAKE_NONE, s)") &&
	       Has (f, "PR_PrecacheSound (Hunk_Strdup (quake, \"qsound\"));"),
	       "Quake's side precaches the private name, a copy that lives with the level");
	free (f);
	CHECK (Has (cmds, "#define PR_PrecacheSoundFromSide(s)\tPR_PrecacheSoundSide (s, PR_InQuakeCode ())"),
	       "precache_sound's side is the running code");
	f = Function (cmds, "void PR_QuakePlayerPrecache (func_t worldspawn)");
	CHECK (Has (f, "PR_PrecacheSoundSide (s, true);"),
	       "mode 2: the Quake player's worldspawn sounds are Quake's files");
	free (f);

	f = Function (cmds, "static void PF_sound (void)");
	CHECK (Has (f, "sample = PR_SoundToPlay (G_STRING(OFS_PARM2));"), "sound() plays by side");
	free (f);
	f = Function (cmds, "static void PF_ambientsound (void)");
	CHECK (Has (f, "samp = PR_SoundToPlay (G_STRING(OFS_PARM1));"), "ambientsound() plays by side");
	free (f);
	f = Function (cmds, "static const char *PR_SoundToPlay (const char *samp)");
	CHECK (Has (f, "if (PR_SoundPrecached (quake) || !PR_SoundPrecached (samp))"),
	       "Quake's side plays its own copy, or the plain one when only that was precached");
	CHECK (Has (f, "if (!PR_SoundPrecached (samp) && PR_SoundPrecached (quake))"),
	       "Hexen II's side plays its own copy, or Quake's when only that was precached");
	free (f);

	f = Function (cmds, "void PR_CrossPrecache (void)");
	CHECK (Has (f, "PR_PrecacheSound (QUAKE_SOUND_PREFIX \"misc/r_tele1.wav\");") &&
	       Has (f, "PR_PrecacheSound (QUAKE_SOUND_PREFIX \"weapons/r_exp3.wav\");") &&
	       !Has (f, "PR_PrecacheSound (\""),
	       "the sounds crossover precaches for Quake's code are Quake's files");
	free (f);

	f = Function (cmds, "static void PF_cvar (void)");
	CHECK (Has (f, "if (PR_InQuakeCode () && !strcmp (str, \"registered\"))") &&
	       Has (f, "G_FLOAT(OFS_RETURN) = FS_QuakeRegistered ();"),
	       "Quake's gamecode reads registered from Quake's data, not Hexen II's cvar");
	free (f);

	f = Function (edict, "static void ED_CrossSounds (edict_t *ent, const char *spawnname)");
	CHECK (Has (f, "{ Q \"misc/secret.wav\" }") && Has (f, "Q \"plats/plat1.wav\"") &&
	       Has (f, "Q \"doors/drclos4.wav\""),
	       "a Quake map's movers and triggers sound as Quake's files");
	CHECK (Has (f, "{ NULL, \"misc/null.wav\", \"misc/null.wav\" }"), "their silence stays misc/null.wav");
	free (f);
	CHECK (Has (edict, "#define\tQ\tQUAKE_SOUND_PREFIX\nstatic void ED_CrossSounds"),
	       "Q is the private prefix");
	f = Function (edict, "static qboolean ED_IsCrossSpawn (const char *classname)");
	CHECK (Has (f, "\"ambient_drip\""), "ambient_drip is a crossover spawn again (#1168)");
	free (f);

	f = Function (phys, "const char *Phys_WaterSound (void)");
	CHECK (Has (f, "return QUAKE_SOUND_PREFIX \"misc/h2ohit1.wav\";") && Has (f, "progs->crc == 5927") &&
	       Has (f, "return \"misc/hith2o.wav\";"),
	       "the splash is Quake's own under Quake's gamecode, Hexen II's otherwise");
	free (f);

	CHECK (Has (cmds, "#else\n#define PR_SoundToPlay(samp)\t(samp)\n#endif") &&
	       Has (cmds, "#else\n#define PR_PrecacheSoundFromSide(s)\tPR_PrecacheSound (s)\n#endif"),
	       "HexenWorld's server keeps plain names: stock clients never see a private one");

	free (cmds);
	free (edict);
	free (phys);
}

static void TestClient (const char *dir)
{
	char	*mem = ReadSource (dir, "h2shared/snd_mem.c");
	char	*parse = ReadSource (dir, "hexen2/cl_parse.c");
	char	*view = ReadSource (dir, "hexen2/view.c");
	char	*f;

	f = Function (mem, "sfxcache_t *S_LoadSound (sfx_t *s)");
	CHECK (Has (f, "QuakeSound_FileName (s->name)"), "the file is the name without the prefix");
	CHECK (Has (f, "data = QuakeSound_IsQuake (s->name) ? S_LoadQuakeSound (namebuffer) : NULL;"),
	       "a private name is read from the Quake PAKs first");
	free (f);
	f = Function (mem, "static byte *S_LoadQuakeSound (const char *path)");
	CHECK (Has (f, "FS_OpenPakFileFromPathID (path, &f, 0)"), "Quake's PAKs are path_id 0");
	free (f);

	f = Function (parse, "static void CL_QuakeCenterPrint (const char *str)");
	CHECK (Has (f, "if (*p == '\\n')\n\t\t\t*p = '@';"), "Quake's centerprint newlines become line breaks");
	free (f);
	CHECK (Has (parse, "if (cl.stats[STAT_QUAKEHUD])\n\t\t\t\tCL_QuakeCenterPrint (str);"),
	       "only for Quake's player code");

	f = Function (view, "static void V_CalcQuakePowerupCshift (void)");
	CHECK (Has (f, "if (cl.items & IT_QUAD)") && Has (f, "cs->percent = 30;") &&
	       Has (f, "else if (cl.items & IT_SUIT)") && Has (f, "cs->percent = 20;") &&
	       Has (f, "else if (cl.items & IT_INVISIBILITY)") && Has (f, "cs->percent = 100;") &&
	       Has (f, "else if (cl.items & IT_INVULNERABILITY)"),
	       "Quake's powerup tints, in Ironwail's order");
	free (f);
	CHECK (Has (view, "if (cl.stats[STAT_QUAKEHUD])\n\t{\n\t\tV_CalcQuakePowerupCshift ();"),
	       "the Quake tints are used only for Quake's player code");

	free (mem);
	free (parse);
	free (view);
}

int main (int argc, char **argv)
{
	const char *dir = EngineSourceDir (argc, argv);

	TestRule ();
	TestServer (dir);
	TestClient (dir);

	if (failures)
	{
		printf ("%d failure(s)\n", failures);
		return 1;
	}
	printf ("quake_sound_test: all checks passed\n");
	return 0;
}

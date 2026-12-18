/*
 * quake_tent_test.c -- temp-entity sounds from the game that raised them
 * (#1213, the per-source rule of #1168)
 *
 * The client plays a temp entity's sound itself, so it has to be told which
 * game's code raised it.  The server sends the type of a temp entity
 * Quake's code wrote as QUAKE_TENT_BASE + type (quake_tent.h) and the client
 * plays Quake's copy ("quake:" name) for those.  This pins:
 *
 * 1. the mapping: exactly the sounding types (spike, superspike, explosion,
 *    tarbaby, scrag and death knight spikes) move, they move above every id
 *    Hexen II's client already parses, and the client maps them back;
 * 2. the server: only a byte that directly follows svc_temp_entity written
 *    by Quake's code in a Quake mode is rewritten, and HexenWorld's server
 *    is untouched;
 * 3. the client: it unmaps first, picks Quake's copy only for Quake's
 *    temp entities, precaches Quake's copies only with a Quake PAK mounted,
 *    and parses the tarbaby's coordinates (an unknown type used to leave
 *    them unread).
 *
 * Usage: ./quake_tent_test [engine source dir]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quake_tent.h"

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

static void TestMapping (void)
{
	static const int sounding[] = { 0, 1, 3, 4, 7, 8 };
	int	type, i, quake, moved;

	for (type = 0; type < 256; type++)
	{
		moved = 0;
		for (i = 0; i < (int)(sizeof(sounding) / sizeof(sounding[0])); i++)
			moved |= (type == sounding[i]);
		if (moved)
		{
			CHECK (QuakeTEnt_ToWire (type) == QUAKE_TENT_BASE + type, "a sounding type moves up");
			CHECK (QuakeTEnt_FromWire (QuakeTEnt_ToWire (type), &quake) == type && quake,
			       "the client maps a moved type back and knows it is Quake's");
		}
		else
			CHECK (QuakeTEnt_ToWire (type) == type, "every other type is sent as it is");
		if (type < QUAKE_TENT_BASE)
			CHECK (QuakeTEnt_FromWire (type, &quake) == type && !quake,
			       "every type Hexen II's code sends reads as Hexen II's");
	}
	CHECK (QUAKE_TENT_BASE > 33, "the moved ids are above every id Hexen II's client parses (TE_LIGHT_PULSE 33)");
	CHECK (QUAKE_TENT_BASE + 8 < 256, "the moved ids fit the type byte");
	CHECK (QuakeTEnt_FromWire (QUAKE_TENT_BASE + 2, &quake) == QUAKE_TENT_BASE + 2 && !quake,
	       "only the moved ids are unmapped");
	CHECK (QTE_SPIKE == 0 && QTE_SUPERSPIKE == 1 && QTE_EXPLOSION == 3 && QTE_TAREXPLOSION == 4 &&
	       QTE_WIZSPIKE == 7 && QTE_KNIGHTSPIKE == 8, "Quake's ids (Ironwail Quake/protocol.h)");
}

static void TestServer (const char *dir)
{
	char	*cmds = ReadSource (dir, "h2shared/pr_cmds.c");
	char	*f;

	f = Function (cmds, "static void PF_WriteByte (void)");
	CHECK (Has (f, "#ifndef H2W\n\tvalue = PR_QuakeTEntByte (buf, value);\n\tMSG_WriteByte (buf, value);\n"
		       "\tPR_QuakeTEntNote (buf, value);\n#else\n\tMSG_WriteByte (buf, value);\n#endif"),
	       "WriteByte rewrites in Hexen II's server only; HexenWorld writes as before");
	free (f);
	f = Function (cmds, "static int PR_QuakeTEntByte (sizebuf_t *buf, int value)");
	CHECK (Has (f, "if (buf == pr_qtent_buf && buf->cursize == pr_qtent_at)\n\t\tvalue = QuakeTEnt_ToWire (value);") &&
	       Has (f, "pr_qtent_buf = NULL;"),
	       "only the byte right after the svc_temp_entity, in the same buffer, is the type");
	free (f);
	f = Function (cmds, "static void PR_QuakeTEntNote (sizebuf_t *buf, int value)");
	CHECK (Has (f, "if (value == svc_temp_entity && PR_InQuakeCode () && FS_QuakeMode () != FS_QUAKE_NONE)"),
	       "only Quake's code, with a Quake PAK mounted, marks a temp entity");
	free (f);
	free (cmds);
}

static void TestClient (const char *dir)
{
	char	*tent = ReadSource (dir, "hexen2/cl_tent.c");
	char	*f;

	f = Function (tent, "void CL_ParseTEntType(int type)");
	CHECK (Has (f, "type = QuakeTEnt_FromWire (type, &quake);\n\tswitch (type)"), "the client unmaps before parsing");
	CHECK (Has (f, "S_StartSound (-1, 0, TEntSfx(tink1), pos, 1, 1);") &&
	       Has (f, "S_StartSound (-1, 0, TEntSfx(ric1), pos, 1, 1);") &&
	       Has (f, "S_StartSound (-1, 0, TEntSfx(ric2), pos, 1, 1);") &&
	       Has (f, "S_StartSound (-1, 0, TEntSfx(ric3), pos, 1, 1);") &&
	       Has (f, "S_StartSound (-1, 0, TEntSfx(r_exp3), pos, 1, 1);") &&
	       !Has (f, "cl_sfx_tink1, pos") && !Has (f, "cl_sfx_r_exp3, pos"),
	       "every temp-entity sound goes through the source's choice");
	CHECK (Has (f, "if (quake && type == TE_WIZSPIKE && cl_qsfx.wizhit)") &&
	       Has (f, "if (quake && type == TE_KNIGHTSPIKE && cl_qsfx.knighthit)"),
	       "Quake's scrag and death knight hits sound, Hexen II's stay silent");
	CHECK (Has (f, "case TE_TAREXPLOSION:") && Has (f, "R_BlobExplosion (pos);"),
	       "the tarbaby is parsed, coordinates and all");
	free (f);
	CHECK (Has (tent, "#define TEntSfx(name)\t(quake && cl_qsfx.name ? cl_qsfx.name : cl_sfx_##name)"),
	       "Quake's copy only for Quake's temp entities, Hexen II's when Quake's is missing");
	f = Function (tent, "static sfx_t *CL_PrecacheQuakeTEntSound (const char *name)");
	CHECK (Has (f, "if (FS_QuakeMode () == FS_QUAKE_NONE)\n\t\treturn NULL;") &&
	       Has (f, "\"%s%s\", QUAKE_SOUND_PREFIX, name"),
	       "Quake's copies are precached under the private name, only with a Quake PAK");
	free (f);
	free (tent);
}

int main (int argc, char **argv)
{
	const char *dir = EngineSourceDir (argc, argv);

	TestMapping ();
	TestServer (dir);
	TestClient (dir);
	if (failures)
	{
		printf ("%d failure(s)\n", failures);
		return 1;
	}
	printf ("quake_tent_test: all checks passed\n");
	return 0;
}

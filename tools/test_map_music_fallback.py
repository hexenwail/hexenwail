#!/usr/bin/env python3
"""Map music falls back between named music and the CD track (GitHub #819).

A map names its music twice: worldspawn "MIDI" (svc_midi_name) and "CD"
(svc_cdtrack).  Music Type used to honour exactly one of them, so a mod that
ships only named oggs (Storm Over Thyrion) was silent under CD ONLY, and a
mod that ships only music/trackNN rips was silent under ALL CODECS.  Worse,
under CD ONLY the svc_midi_name that follows svc_cdtrack called BGM_Stop and
closed the trackNN stream that had just opened.

Three checks, stock python3 and a C compiler ($CC, default cc):

1. BGM_PlayMapMusic is lifted out of engine/h2shared/bgmusic.c and compiled
   against fakes of the sources it chains: BGM_PlayTrack (disc, bgm_remap,
   trackNN rip; rips need bgm_extmusic) and BGM_PlayMIDIorMusic (named music;
   the .mid needs no bgm_extmusic, oggs do).  Every Music Type is run over
   every install shape and must play the source the table below names.
2. S_MusicCfgMigrate_f is lifted out of engine/h2shared/snd_dma.c: a
   config.cfg saved before bgm_cfgversion existed (reads 0) moves CD ONLY to
   ALL CODECS once; version 1 keeps every choice.
3. engine/hexen2/cl_parse.c: svc_cdtrack starts and stops nothing, and
   svc_midi_name hands both names to BGM_PlayMapMusic.

An optional path checks another tree, e.g. master before #819, which fails.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
BGMUSIC = ROOT / "engine/h2shared/bgmusic.c"
SND_DMA = ROOT / "engine/h2shared/snd_dma.c"
CL_PARSE = ROOT / "engine/hexen2/cl_parse.c"

failures = []


def fail(msg):
    failures.append(msg)
    print("FAIL:", msg)


def lift(text, signature, path):
    """The function whose definition starts with `signature`, to its closing brace."""
    at = text.find(signature)
    if at < 0:
        fail("%s: no %s" % (path.name, signature.strip()))
        return None
    brace = text.index("{", at)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[at:i + 1]
    fail("%s: unbalanced %s" % (path.name, signature.strip()))
    return None


PRELUDE = r'''
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
#define q_strcasecmp strcasecmp
typedef struct { const char *name; char string[32]; float value; int integer; } cvar_t;
static cvar_t bgmtype = {"bgmtype", "", 0, 0};
static cvar_t bgm_extmusic = {"bgm_extmusic", "", 0, 0};
static cvar_t bgm_cfgversion = {"bgm_cfgversion", "", 0, 0};
static cvar_t *f_cvars[] = {&bgmtype, &bgm_extmusic, &bgm_cfgversion};
static void Cvar_Set (const char *name, const char *s)
{
	size_t i;
	for (i = 0; i < sizeof(f_cvars) / sizeof(f_cvars[0]); i++)
		if (!strcmp(f_cvars[i]->name, name))
		{
			snprintf (f_cvars[i]->string, sizeof(f_cvars[i]->string), "%s", s);
			f_cvars[i]->value = (float) atof (s);
			f_cvars[i]->integer = (int) f_cvars[i]->value;
			return;
		}
	printf ("unknown cvar %s\n", name);
	exit (2);
}
static void Cvar_SetValue (const char *name, float v)
{
	char s[32];
	snprintf (s, sizeof(s), "%g", v);
	Cvar_Set (name, s);
}
static void *Cvar_FindVar (const char *name)
{
	size_t i;
	for (i = 0; i < sizeof(f_cvars) / sizeof(f_cvars[0]); i++)
		if (!strcmp(f_cvars[i]->name, name))
			return f_cvars[i];
	return NULL;
}
static int con_lines;
static void Con_Printf (const char *fmt, ...) { (void) fmt; con_lines++; }
static void Con_DPrintf (const char *fmt, ...) { (void) fmt; }
#define BGM_CFGVERSION 1

/* The install: what exists on disk and in the drive. */
static int have_disc, have_rip, have_named_ogg, have_named_mid, have_remap;
static qboolean no_extmusic, bgm_quiet;
/* The two players are separate, as in the engine: the CD drive and the
 * stream/MIDI player.  Both sounding at once is a bug in its own right. */
static int disc_on;
static char stream[32];		/* "" = silent */
static int disc_stops;		/* a disc that was playing got stopped */

static const char *now (void)
{
	if (disc_on && stream[0])
		return "BOTH";
	return stream[0] ? stream : disc_on ? "disc" : "";
}
static void set_stale (void) { strcpy (stream, "stale"); disc_on = 0; }
static void set_disc (void) { stream[0] = 0; disc_on = 1; }

static qboolean bgmloop;
static void BGM_Stop (void) { stream[0] = 0; }
static void CDAudio_Stop (void) { if (disc_on) { disc_on = 0; disc_stops++; } }

static qboolean BGM_PlayMIDIorMusic (const char *name)
{
	BGM_Stop ();
	if (have_named_ogg && bgm_extmusic.integer && !no_extmusic)
		{ strcpy (stream, "named-ogg"); return true; }
	if (have_named_mid)
		{ strcpy (stream, "named-mid"); return true; }
	return false;
}

static qboolean BGM_PlayTrack (byte track, qboolean looping, qboolean allow_disc)
{
	BGM_Stop ();
	if (have_remap)
	{
		CDAudio_Stop ();
		return BGM_PlayMIDIorMusic ("remap");
	}
	/* cd_linux.c: asking for the track that is already playing keeps it */
	if (allow_disc && have_disc)
		{ disc_on = 1; return true; }
	if (!bgm_extmusic.integer || no_extmusic)
		return false;
	if (have_rip)
		{ strcpy (stream, "rip"); return true; }
	return false;
}
'''

CASES = r'''
struct mtype { const char *label, *type, *ext; };
static const struct mtype types[] = {
	{"ALL CODECS", "midi", "1"}, {"MIDI ONLY", "midi", "0"},
	{"CD ONLY", "cd", "1"}, {"None", "none", "1"},
};

int main (void)
{
	/* columns: disc rip ogg mid, then the source each type must play:
	 * ALL CODECS, MIDI ONLY, CD ONLY, None. */
	static const struct { int disc, rip, ogg, mid; const char *want[4]; } rows[] = {
		/* Storm Over Thyrion: named oggs only (#819's report) */
		{0, 0, 1, 0, {"named-ogg", "", "named-ogg", ""}},
		/* Raven's game with its MIDIs and nothing else */
		{0, 0, 0, 1, {"named-mid", "named-mid", "named-mid", ""}},
		/* a mod that ships only music/trackNN rips */
		{0, 1, 0, 0, {"rip", "", "rip", ""}},
		/* rips and MIDIs: each type keeps its own first choice */
		{0, 1, 0, 1, {"named-mid", "named-mid", "rip", ""}},
		/* a real disc in the drive: only CD ONLY spins it */
		{1, 0, 0, 1, {"named-mid", "named-mid", "disc", ""}},
		{1, 0, 0, 0, {"", "", "disc", ""}},
		/* nothing installed */
		{0, 0, 0, 0, {"", "", "", ""}},
	};
	int r, t, bad = 0;

	for (r = 0; r < (int)(sizeof(rows) / sizeof(rows[0])); r++)
	for (t = 0; t < 4; t++)
	{
		have_disc = rows[r].disc; have_rip = rows[r].rip;
		have_named_ogg = rows[r].ogg; have_named_mid = rows[r].mid;
		have_remap = 0;
		Cvar_Set ("bgmtype", types[t].type);
		Cvar_Set ("bgm_extmusic", types[t].ext);
		set_stale ();	/* the previous map's music */
		con_lines = 0;
		BGM_PlayMapMusic ("court", 2, true);
		if (strcmp (now (), rows[r].want[t]))
		{
			printf ("row %d (disc %d rip %d ogg %d mid %d) %s: played \"%s\", want \"%s\"\n",
				r, rows[r].disc, rows[r].rip, rows[r].ogg, rows[r].mid,
				types[t].label, now (), rows[r].want[t]);
			bad++;
		}
		/* a miss says so once; music that plays says nothing */
		if (con_lines != (rows[r].want[t][0] || t == 3 ? 0 : 1))
		{
			printf ("row %d %s: %d console line(s)\n", r, types[t].label, con_lines);
			bad++;
		}
	}

	/* A map with no music at all stops the last map's and says nothing. */
	Cvar_Set ("bgmtype", "midi"); Cvar_Set ("bgm_extmusic", "1");
	set_stale (); con_lines = 0;
	BGM_PlayMapMusic ("", 0, true);
	if (now ()[0] || con_lines)
		{ printf ("no-music map: playing \"%s\", %d line(s)\n", now (), con_lines); bad++; }

	/* A disc already on the track keeps playing across a changelevel or a
	 * save load under CD ONLY: no stop, so no restart from the top. */
	have_disc = 1; have_rip = 0; have_named_ogg = 0; have_named_mid = 1; have_remap = 0;
	Cvar_Set ("bgmtype", "cd"); Cvar_Set ("bgm_extmusic", "1");
	set_disc (); disc_stops = 0;
	BGM_PlayMapMusic ("court", 2, true);
	if (strcmp (now (), "disc") || disc_stops)
		{ printf ("CD ONLY, disc on the track: playing \"%s\", %d stop(s)\n", now (), disc_stops); bad++; }

	/* The disc went away: the last map's track stops, the MIDI plays. */
	have_disc = 0;
	set_disc ();
	BGM_PlayMapMusic ("court", 2, true);
	if (strcmp (now (), "named-mid"))
		{ printf ("CD ONLY, disc gone: playing \"%s\"\n", now ()); bad++; }

	/* Every other type stops a disc. */
	have_disc = 1;
	Cvar_Set ("bgmtype", "midi");
	set_disc ();
	BGM_PlayMapMusic ("court", 2, true);
	if (strcmp (now (), "named-mid"))
		{ printf ("ALL CODECS over a playing disc: playing \"%s\"\n", now ()); bad++; }

	/* Map music loops whichever source plays it, even after a one-shot
	 * track (the Portal of Praevus credits) left bgmloop off. */
	bgmloop = false;
	BGM_PlayMapMusic ("court", 2, true);
	if (!bgmloop)
		{ printf ("map music left bgmloop off\n"); bad++; }

	/* bgm_remap still routes a CD track to a named file under CD ONLY. */
	have_disc = 1; have_rip = 1; have_named_ogg = 1; have_named_mid = 0; have_remap = 1;
	Cvar_Set ("bgmtype", "cd");
	BGM_PlayMapMusic ("court", 2, true);
	if (strcmp (now (), "named-ogg"))
		{ printf ("bgm_remap under CD ONLY: played \"%s\"\n", now ()); bad++; }

	/* The config.cfg migration. */
	{
		static const struct { const char *type, *ext; int ver; const char *wtype, *wext; } mig[] = {
			{"cd", "1", 0, "midi", "1"},	/* saved before #819: moved once */
			{"cd", "0", 0, "midi", "1"},
			{"cd", "1", 1, "cd", "1"},	/* chosen after #819: kept */
			{"midi", "0", 0, "midi", "0"},	/* MIDI ONLY is a choice, kept */
			{"none", "1", 0, "none", "1"},
		};
		int i;
		for (i = 0; i < (int)(sizeof(mig) / sizeof(mig[0])); i++)
		{
			Cvar_Set ("bgmtype", mig[i].type);
			Cvar_Set ("bgm_extmusic", mig[i].ext);
			Cvar_SetValue ("bgm_cfgversion", mig[i].ver);
			S_MusicCfgMigrate_f ();
			if (strcmp (bgmtype.string, mig[i].wtype) || strcmp (bgm_extmusic.string, mig[i].wext)
			    || bgm_cfgversion.integer != BGM_CFGVERSION)
			{
				printf ("migrate %s %s v%d -> %s %s v%d, want %s %s v%d\n",
					mig[i].type, mig[i].ext, mig[i].ver, bgmtype.string,
					bgm_extmusic.string, bgm_cfgversion.integer,
					mig[i].wtype, mig[i].wext, BGM_CFGVERSION);
				bad++;
			}
		}
	}

	printf ("%d mismatch(es)\n", bad);
	return bad ? 1 : 0;
}
'''


def check_c():
    bg = BGMUSIC.read_text(encoding="latin-1")
    sd = SND_DMA.read_text(encoding="latin-1")
    play = lift(bg, "void BGM_PlayMapMusic (", BGMUSIC)
    mig = lift(sd, "static void S_MusicCfgMigrate_f (", SND_DMA)
    if not play or not mig:
        return
    src = PRELUDE + play + "\n" + mig + "\n" + CASES
    cc = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / "t.c"
        exe = Path(tmp) / "t"
        c.write_text(src)
        r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Wno-unused-function",
                            "-Wno-unused-variable", "-Wno-unused-parameter",
                            "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            fail("compile:\n" + r.stderr)
            return
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode:
            fail("BGM_PlayMapMusic / S_MusicCfgMigrate_f cases")


def case_body(text, label):
    m = re.search(r"case\s+%s\s*:(.*?)(?=\n\t\tcase\s+svc_)" % label, text, re.S)
    return m.group(1) if m else None


def check_cl_parse():
    text = CL_PARSE.read_text(encoding="latin-1")
    cd = case_body(text, "svc_cdtrack")
    midi = case_body(text, "svc_midi_name")
    if cd is None or midi is None:
        fail("cl_parse.c: svc_cdtrack or svc_midi_name case not found")
        return
    # svc_cdtrack: in the serverinfo it only stores the track (svc_midi_name
    # follows and decides); mid-level it may hand off to BGM_PlayMapMusic,
    # behind the serverinfo flag, and never stops or starts music directly.
    code = re.sub(r"/\*.*?\*/", "", cd, flags=re.S)
    direct = [c for c in re.findall(r"\b(BGM_\w+|CDAudio_\w+)\s*\(", code)
              if c != "BGM_PlayMapMusic"]
    if direct:
        fail("cl_parse.c: svc_cdtrack calls %s; svc_midi_name follows it in the "
             "same serverinfo and decides with both names" % ", ".join(direct))
    if "BGM_PlayMapMusic" in code:
        guard = code.index("cl_music_from_serverinfo") if "cl_music_from_serverinfo" in code else -1
        if guard < 0 or guard > code.index("BGM_PlayMapMusic"):
            fail("cl_parse.c: svc_cdtrack plays music without first skipping the "
                 "serverinfo's own svc_cdtrack (cl_music_from_serverinfo)")
    code = re.sub(r"/\*.*?\*/", "", midi, flags=re.S)
    if "BGM_PlayMapMusic" not in code or re.search(r"\bBGM_Stop\s*\(", code):
        fail("cl_parse.c: svc_midi_name must hand both names to BGM_PlayMapMusic, "
             "not stop the CD track's stream")
    if "cl_music_from_serverinfo = false" not in code:
        fail("cl_parse.c: svc_midi_name must end the serverinfo's music window")
    serverinfo = re.search(r"static void CL_ParseServerInfo \(void\)\s*\{(.*?)\n\}", text, re.S)
    if not serverinfo or "cl_music_from_serverinfo = true" not in serverinfo.group(1):
        fail("cl_parse.c: CL_ParseServerInfo must open the serverinfo's music window")


check_c()
check_cl_parse()
if failures:
    print("%d check(s) failed" % len(failures))
    sys.exit(1)
print("ok: map music fallback, config.cfg migration, cl_parse hand-off")

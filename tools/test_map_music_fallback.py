#!/usr/bin/env python3
"""Map music fallback, campaign music packs and startup music (#819, #904).

A map names its music twice: worldspawn "MIDI" (svc_midi_name) and "CD"
(svc_cdtrack).  Music Type used to honour exactly one of them, so a mod that
ships only named oggs (Storm Over Thyrion) was silent under CD ONLY, and a
mod that ships only music/trackNN rips was silent under ALL CODECS.  Worse,
under CD ONLY the svc_midi_name that follows svc_cdtrack called BGM_Stop and
closed the trackNN stream that had just opened.

Three checks, stock python3 and a C compiler ($CC, default cc):

1. Compile the actual map, track and startup selection against a virtual
   filesystem, drive, named player and stream decoder. Archive entries are
   visible only by exact path, not through the loose directory listing.
2. S_MusicCfgMigrate_f is lifted out of engine/h2shared/snd_dma.c: a
   config.cfg saved before bgm_cfgversion existed (reads 0) moves CD ONLY to
   ALL CODECS once; version 1 keeps every choice.  One saved before version
   2 with Music Volume 0 gets 0.7 once, as every launch gave it before #916,
   unless the mute command or +bgmvolume set the 0.
3. Run the client music message handlers across signon, mid-level changes,
   demo override, rewind and a campaign change with both packs mounted.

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
#define q_snprintf snprintf
#define q_strlcpy(d,s,n) snprintf(d,n,"%s",s)
#define MAX_QPATH 64
#define MUSIC_DIRNAME "music"
#define CODECTYPE_VORBIS 1
#define CODECTYPE_MP3 2
#define CDRIPTYPE(t) ((t) & (CODECTYPE_VORBIS | CODECTYPE_MP3))
enum { ca_disconnected, ca_connected, STREAM_NONE, svc_cdtrack, svc_midi_name };
static struct { unsigned int path_id; } world;
static struct {
	typeof(world) *worldmodel;
	int cdtrack, looptrack;
	char midi_name[MAX_QPATH];
} cl = {.worldmodel = &world};
static struct { int state, demoplayback, demorecording, demoseeking, forcetrack; } cls;
static qboolean cl_music_from_serverinfo;
static int incoming;
static int MSG_ReadByte (void) { return incoming; }
static const char *MSG_ReadString (void) { return "court"; }
typedef struct { const char *name; char string[32]; float value; int integer; int flags; } cvar_t;
#define CVAR_LOCKED (1 << 8)
static cvar_t bgmtype = {"bgmtype", "", 0, 0};
static cvar_t bgm_extmusic = {"bgm_extmusic", "", 0, 0};
static cvar_t bgmvolume = {"bgmvolume", "1", 1, 1};
static cvar_t bgm_cfgversion = {"bgm_cfgversion", "", 0, 0};
static cvar_t bgm_mutedvol = {"bgm_mutedvol", "0", 0, 0};
static cvar_t *f_cvars[] = {&bgmtype, &bgm_extmusic, &bgm_cfgversion, &bgmvolume, &bgm_mutedvol};
static int cmdline_bgmvolume;	/* +bgmvolume on the command line */
static int COM_CheckParm (const char *parm) { return !strcmp (parm, "+bgmvolume") && cmdline_bgmvolume; }
static void Cvar_LockVar (const char *name);
static void Cvar_UnlockVar (const char *name);
static void Cvar_Set (const char *name, const char *s)
{
	size_t i;
	for (i = 0; i < sizeof(f_cvars) / sizeof(f_cvars[0]); i++)
		if (!strcmp(f_cvars[i]->name, name))
		{
			if (f_cvars[i]->flags & CVAR_LOCKED)
				return;	/* as Cvar_Set refuses a locked cvar */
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
static void Cvar_LockVar (const char *name) { ((cvar_t *) Cvar_FindVar (name))->flags |= CVAR_LOCKED; }
static void Cvar_UnlockVar (const char *name) { ((cvar_t *) Cvar_FindVar (name))->flags &= ~CVAR_LOCKED; }
static int con_lines;
static void Con_Printf (const char *fmt, ...) { (void) fmt; con_lines++; }
static void Con_DPrintf (const char *fmt, ...) { (void) fmt; }
#define BGM_CFGVERSION @BGM_CFGVERSION@

/* The install: what exists on disk and in the drive. */
static int have_disc, have_rip, have_named_ogg, have_named_mid;
static char bgm_remap_names[256][32];
static enum { STARTUP_PENDING, STARTUP_PLAYING, STARTUP_DONE } startup_music;
static qboolean no_extmusic, bgm_quiet;
/* The two players are separate, as in the engine: the CD drive and the
 * stream/MIDI player.  Both sounding at once is a bug in its own right. */
static int disc_on;
static char stream[MAX_QPATH];	/* "" = silent */
static struct { int status; } player, *bgmstream;
static struct { void (*mididrv_close) (void **); } *driver;
static struct { void *handle; typeof(driver) driver; } midi_handle;
static int s_rawend;
static int opens, looped, no_vorbis, loose;
static const char *damaged;
static struct file { const char *path; unsigned id; } *files;
typedef struct handler {
	unsigned type; const char *ext; int is_available; struct handler *next;
} music_handler_t;
static music_handler_t mp3 = {CODECTYPE_MP3, "mp3", 1, NULL};
static music_handler_t ogg = {CODECTYPE_VORBIS, "ogg", 1, &mp3}, *music_handlers = &ogg;
static int S_CodecIsAvailable (unsigned type) { return type != CODECTYPE_VORBIS || !no_vorbis; }
static unsigned FS_GetPortalsPathID (void) { return 4; }
/* No Quake PAK is mounted: Quake maps take BGM_PlayQuakeTrack (#1212,
 * tools/test_quake_music.py), never reached here. */
#define FS_QUAKE_NONE 0
static int FS_QuakeMode (void) { return FS_QUAKE_NONE; }
static qboolean BGM_PlayQuakeTrack (byte t, qboolean l, qboolean d) { (void) t; (void) l; (void) d; return false; }
static int FS_ListSearchSubdirs (const char *dir, char subdirs[][64], int max)
{
	if (!loose) return 0;
	strcpy (subdirs[0], "portal");
	strcpy (subdirs[1], "hexen2");
	return 2;
}
static int FS_FileExists (const char *path, unsigned *id)
{
	struct file *f;
	if (have_rip && !strcmp (path, "music/track02.ogg")) { *id = 1; return 1; }
	for (f = files; f && f->path; f++)
		if (!strcmp (path, f->path)) { *id = f->id; return 1; }
	return 0;
}
static void *S_CodecOpenStreamType (const char *path, unsigned type, int loop)
{
	unsigned id;
	opens++;
	if (!FS_FileExists (path, &id) || !S_CodecIsAvailable (type) ||
	    (damaged && !strcmp (damaged, path))) return NULL;
	looped = loop;
	strcpy (stream, !strcmp (path, "music/track02.ogg") ? "rip" : path);
	return &player;
}
static void S_CodecCloseStream (void *s) { stream[0] = 0; }
static void BGM_Warn (const char *fmt, ...) { if (!bgm_quiet) con_lines++; }
static int disc_stops;		/* a disc that was playing got stopped */

static const char *now (void)
{
	if (disc_on && stream[0])
		return "BOTH";
	return stream[0] ? stream : disc_on ? "disc" : "";
}
static void set_stale (void) { strcpy (stream, "stale"); bgmstream = &player; disc_on = 0; }
static void set_disc (void) { stream[0] = 0; disc_on = 1; }

static qboolean bgmloop;
void BGM_Stop (void);
static int CDAudio_Play (byte track, int loop)
{
	if (!have_disc) return -1;
	disc_on = 1;
	return 0;
}
static void CDAudio_Stop (void) { if (disc_on) { disc_on = 0; disc_stops++; } }

static qboolean BGM_PlayMIDIorMusic (const char *name)
{
	BGM_Stop ();
	if (have_named_ogg && bgm_extmusic.value && !no_extmusic)
		{ strcpy (stream, "named-ogg"); bgmstream = &player; return true; }
	if (have_named_mid)
		{ strcpy (stream, "named-mid"); bgmstream = &player; return true; }
	return false;
}
'''

CASES = r'''
static int failures;
static void expect (const char *what, const char *want)
{
	if (strcmp (now (), want))
	{
		printf ("%s: played \"%s\", want \"%s\"\n", what, now (), want);
		failures++;
	}
}

static void check_packs (void)
{
	static struct file pack[] = {
		{"music/hexen2/track02.ogg", 1}, {"music/hexen2/track02.mp3", 1},
		{"music/portal/track02.ogg", 4}, {"music/portal/track03.mp3", 4},
		{"music/hexen2/track04.mp3", 1}, {NULL}
	};
	static struct file menu[] = {{"music/menu.ogg", 1}, {"music/menu.mp3", 1}, {NULL}};
	int before, i;

	Cvar_Set ("bgmtype", "midi"); Cvar_Set ("bgm_extmusic", "1");
	opens = con_lines = 0;
	BGM_PlayStartupMusic ();
	if (opens || con_lines || bgmloop) { puts ("missing menu changed playback"); failures++; }
	files = menu;
	for (i = 0; i < 4; i++)
	{
		startup_music = STARTUP_PENDING;
		bgmvolume.value = i != 0;
		no_extmusic = i == 1;
		Cvar_Set ("bgmtype", i == 2 ? "none" : "mp3");
		Cvar_Set ("bgm_extmusic", i == 3 ? "0" : "1");
		BGM_PlayStartupMusic ();
		expect ("disabled menu", "");
	}
	Cvar_Set ("bgm_extmusic", "1");
	startup_music = STARTUP_PENDING;
	bgmloop = false;
	BGM_PlayStartupMusic ();
	BGM_PlayStartupMusic ();
	expect ("startup", "music/menu.ogg");
	if (opens != 1 || !looped) { puts ("menu not looped exactly once"); failures++; }
	BGM_Stop ();
	BGM_PlayStartupMusic ();
	expect ("explicit stop", "");
	startup_music = STARTUP_PENDING;
	no_vorbis = 1;
	BGM_PlayStartupMusic ();
	expect ("MP3-only build", "music/menu.mp3");
	no_vorbis = 0;
	files = pack;
	cls.state = ca_connected;
	world.path_id = 1;
	have_disc = have_named_mid = 1;
	before = opens;
	signon (2);
	expect ("remote Hexen II, both archives", pack[0].path);
	if (opens != before + 1 || !looped) { puts ("signon stream restarted or not looped"); failures++; }
	damaged = pack[0].path;
	CL_PlayMapMusic ();
	expect ("damaged Ogg", pack[1].path);
	damaged = NULL;
	pack[1].id = 8;
	CL_PlayMapMusic ();
	expect ("mod MP3 over base Ogg", pack[1].path);
	world.path_id = 4;
	loose = 1;
	signon (2);
	expect ("remote Portal, loose duplicate", pack[2].path);
	message (svc_cdtrack, 3);
	expect ("mid-level", pack[3].path);
	message (svc_cdtrack, 4);
	expect ("other disc only", "named-mid");
	strcpy (bgm_remap_names[2], "override");
	message (svc_cdtrack, 2);
	expect ("remap over pack", "named-mid");
	bgm_remap_names[2][0] = 0;
	no_extmusic = 1;
	CL_PlayMapMusic ();
	expect ("-noextmusic", "named-mid");
	no_extmusic = 0;
	Cvar_Set ("bgmtype", "cd");
	have_disc = 0;
	signon (4);
	expect ("CD fallback ignores other campaign", "named-mid");
	Cvar_Set ("bgmtype", "mp3");
	for (i = 0; i < 2; i++)
	{
		cls.demoplayback = !i;
		cls.demorecording = i;
		cls.forcetrack = 3;
		signon (2);
		expect ("forced demo", pack[3].path);
		before = opens;
		message (svc_cdtrack, 2);
		if (opens != before) { puts ("forced demo restarted"); failures++; }
		CL_PlayMapMusic ();
		expect ("forced demo after menu", pack[3].path);
	}
	cls.forcetrack = -1;
	cls.demorecording = 0;
	cls.demoplayback = cls.demoseeking = 1;
	signon (2);
	message (svc_cdtrack, 2);
	expect ("seeking", pack[3].path);
	cls.demoseeking = 0;
	message (svc_cdtrack, 2);
	expect ("normal demo", pack[2].path);
	Cvar_Set ("bgmtype", "none");
	signon (2);
	expect ("None", "");
}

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
	check_packs ();
	files = NULL;

	for (r = 0; r < (int)(sizeof(rows) / sizeof(rows[0])); r++)
	for (t = 0; t < 4; t++)
	{
		have_disc = rows[r].disc; have_rip = rows[r].rip;
		have_named_ogg = rows[r].ogg; have_named_mid = rows[r].mid;
		bgm_remap_names[2][0] = 0;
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
	have_disc = 1; have_rip = 0; have_named_ogg = 0; have_named_mid = 1;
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
	have_disc = 1; have_rip = 1; have_named_ogg = 1; have_named_mid = 0;
	strcpy (bgm_remap_names[2], "remap");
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
			{"mp3", "1", 0, "mp3", "1"},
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

	/* The bgmvolume migration (version 2): until #916 S_Init raised a
	 * saved 0 to 0.7 at every launch, so such a config.cfg had music. */
	{
		static const struct { const char *vol, *muted; int ver, plus, locked; const char *want; } vm[] = {
			{"0", "0", 1, 0, 1, "0.7"},	/* saved before #916: raised once, even while locked */
			{"0", "0", 0, 0, 0, "0.7"},	/* older still */
			{"-1", "0", 1, 0, 0, "0.7"},
			{"0", "0.6", 1, 0, 0, "0"},	/* muted with the mute command: stays muted */
			{"0", "0", 1, 1, 0, "0"},	/* +bgmvolume 0 on the command line wins */
			{"0", "0", 2, 0, 0, "0"},	/* chosen after the migration: kept, as Ironwail */
			{"0.3", "0", 1, 0, 0, "0.3"},
		};
		int i;
		Cvar_Set ("bgmtype", "midi");
		for (i = 0; i < (int)(sizeof(vm) / sizeof(vm[0])); i++)
		{
			bgmvolume.flags = 0;
			Cvar_Set ("bgmvolume", vm[i].vol);
			Cvar_Set ("bgm_mutedvol", vm[i].muted);
			Cvar_SetValue ("bgm_cfgversion", vm[i].ver);
			cmdline_bgmvolume = vm[i].plus;
			if (vm[i].locked)
				bgmvolume.flags |= CVAR_LOCKED;
			S_MusicCfgMigrate_f ();
			if (strcmp (bgmvolume.string, vm[i].want) || bgm_cfgversion.integer != BGM_CFGVERSION
			    || (bgmvolume.flags & CVAR_LOCKED) != (vm[i].locked ? CVAR_LOCKED : 0))
			{
				printf ("migrate bgmvolume %s muted %s v%d plus %d -> %s v%d, want %s v%d\n",
					vm[i].vol, vm[i].muted, vm[i].ver, vm[i].plus, bgmvolume.string,
					bgm_cfgversion.integer, vm[i].want, BGM_CFGVERSION);
				bad++;
			}
		}
		bgmvolume.flags = 0;
		cmdline_bgmvolume = 0;
		Cvar_Set ("bgmvolume", "1");
	}

	bad += failures;
	printf ("%d mismatch(es)\n", bad);
	return bad ? 1 : 0;
}
'''


def check_c():
    bg = BGMUSIC.read_text(encoding="latin-1")
    sd = SND_DMA.read_text(encoding="latin-1")
    cl = CL_PARSE.read_text(encoding="latin-1")
    parts = [lift(bg, signature + " (", BGMUSIC) for signature in (
        "void BGM_Stop", "static qboolean BGM_PlayPackFile", "static qboolean BGM_AllowStartupMusic",
        "void BGM_PlayStartupMusic", "static qboolean BGM_PlayTrack", "void BGM_PlayMapMusic")]
    parts += [lift(cl, signature + " (", CL_PARSE) for signature in (
        "static qboolean CL_ForcedMusicTrack", "void CL_PlayMapMusic")]
    parts.append(lift(sd, "static void S_MusicCfgMigrate_f (", SND_DMA))
    if not all(parts):
        return
    parser = r'''
static void message (int code, int track)
{
    incoming = track;
    switch (code) {
    case svc_cdtrack: %s
    case svc_midi_name: %s
    }
}
static void signon (int track)
{
    %s
    message (svc_cdtrack, track);
    message (svc_midi_name, 0);
}
''' % (case_body(cl, "svc_cdtrack"), case_body(cl, "svc_midi_name"),
       re.search(r"cl_music_from_serverinfo\s*=\s*\w+;",
                 lift(cl, "static void CL_ParseServerInfo (", CL_PARSE)).group())
    ver = re.search(r"#define\s+BGM_CFGVERSION\s+(\d+)", sd)
    if not ver:
        fail("snd_dma.c: no BGM_CFGVERSION")
        return
    src = "\n".join([PRELUDE.replace("@BGM_CFGVERSION@", ver.group(1)), *parts, parser, CASES])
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


check_c()
if failures:
    print("%d check(s) failed" % len(failures))
    sys.exit(1)
print("ok: map music fallback, config migration, campaign packs, demo tracks and startup music")

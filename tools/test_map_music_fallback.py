#!/usr/bin/env python3
"""Map music fallback, campaign music packs and startup music (#819, #904).

A map names its music twice: worldspawn "MIDI" (svc_midi_name) and "CD"
(svc_cdtrack).  Music Type used to honour exactly one of them, so a mod that
ships only named oggs (Storm Over Thyrion) was silent under CD ONLY, and a
mod that ships only music/trackNN rips was silent under ALL CODECS.  Worse,
under CD ONLY the svc_midi_name that follows svc_cdtrack called BGM_Stop and
closed the trackNN stream that had just opened.

Three checks, using Python 3, Rust and a C compiler ($CC, default cc):

1. Link the client playback code against a virtual filesystem, drive and
   stream decoder. Archive entries are visible only by exact path, not
   through the loose directory listing.
2. Run the config migration: a config.cfg saved before bgm_cfgversion existed
   (reads 0) moves CD ONLY to ALL CODECS once; version 1 keeps every choice.
3. Run the client music message handlers across signon, mid-level changes,
   demo override, rewind and a campaign change with both packs mounted.

An optional path checks another tree.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
ENGINE = ROOT / "engine"

HARNESS = r'''
#include "quakedef.h"
#include "bgmusic.h"
#include "cdaudio.h"
#include "snd_codec.h"
#include <assert.h>

extern void music_packet(int code, int track);
extern void S_MusicCfgMigrate_f(void);
extern cvar_t bgm_cfgversion;
#define BGM_CFGVERSION 1

cvar_t developer;
static cvar_t *vars[] = {&bgmtype, &bgm_extmusic, &bgm_cfgversion, &bgmvolume};
static char values[sizeof(vars) / sizeof(vars[0])][32];

cvar_t *Cvar_FindVar (const char *name)
{
	for (size_t i = 0; i < sizeof(vars) / sizeof(vars[0]); i++)
		if (!strcmp(vars[i]->name, name)) return vars[i];
	return NULL;
}

void Cvar_Set (const char *name, const char *s)
{
	for (size_t i = 0; i < sizeof(vars) / sizeof(vars[0]); i++)
		if (!strcmp(vars[i]->name, name))
		{
			q_strlcpy (values[i], s, sizeof(values[i]));
			vars[i]->string = values[i];
			vars[i]->value = (float) atof (s);
			vars[i]->integer = (int) vars[i]->value;
			return;
		}
	abort ();
}

void Cvar_SetValue (const char *name, float value)
{
	char s[32];
	snprintf (s, sizeof(s), "%g", value);
	Cvar_Set (name, s);
}

void Cvar_RegisterVariable (cvar_t *var)
{
	assert (var == &bgm_extmusic);
	Cvar_Set (var->name, var->string);
}

static int con_lines;
void CON_Printf (unsigned flags, const char *fmt, ...)
{
	if (flags == _PRINT_NORMAL) con_lines++;
}

static xcommand_t remap_command;
static const char *args[] = {"bgm_remap", "2", NULL};
void Cmd_AddCommand (const char *name, xcommand_t fn)
{
	if (!strcmp(name, args[0])) remap_command = fn;
}
int Cmd_Argc (void) { return 3; }
const char *Cmd_Argv (int n) { return args[n]; }
static void remap (const char *name)
{
	args[2] = name;
	assert (remap_command);
	remap_command ();
}

/* The install: what exists on disk and in the drive. */
static int have_disc, have_rip, have_named_ogg, have_named_mid;
static int no_extmusic;
int COM_CheckParm (const char *s) { return no_extmusic && !strcmp (s, "-noextmusic"); }
const char *COM_FileGetExtension (const char *s)
{
	const char *dot = strrchr (s, '.');
	return dot ? dot + 1 : "";
}

/* The two players are separate, as in the engine: the CD drive and the
 * stream/MIDI player.  Both sounding at once is a bug in its own right. */
static int disc_on;
static char stream[MAX_QPATH];	/* "" = silent */
static snd_stream_t player;
static int opens, looped, no_vorbis, loose;
static const char *damaged;
static struct file { const char *path; unsigned id; } *files;

int S_CodecIsAvailable (unsigned type)
{
	if (type == CODECTYPE_VORBIS) return !no_vorbis;
	return type == CODECTYPE_MP3 || type == CODECTYPE_MID ? 1 : -1;
}
unsigned FS_GetPortalsPathID (void) { return 4; }
int FS_ListSearchSubdirs (const char *dir, char subdirs[][64], int max)
{
	if (!loose) return 0;
	assert (!strcmp (dir, "music") && max >= 2);
	strcpy (subdirs[0], "portal");
	strcpy (subdirs[1], "hexen2");
	return 2;
}
qboolean FS_FileExists (const char *path, unsigned *id)
{
	unsigned found = 0;
	if (!strcmp (path, "music/stale.ogg") ||
	    (have_rip && !strcmp (path, "music/track02.ogg")) ||
	    (have_named_ogg && (!strcmp (path, "music/court.ogg") || !strcmp (path, "music/remap.ogg"))) ||
	    (have_named_mid && (!strcmp (path, "midi/court.mid") || !strcmp (path, "midi/override.mid"))))
		found = 1;
	for (struct file *f = files; f && f->path; f++)
		if (!strcmp (path, f->path)) found = f->id;
	if (id) *id = found;
	return found != 0;
}
snd_stream_t *S_CodecOpenStreamType (const char *path, unsigned type, qboolean loop)
{
	const char *ext = COM_FileGetExtension (path);
	opens++;
	if (!FS_FileExists (path, NULL) || S_CodecIsAvailable (type) != 1 ||
	    (damaged && !strcmp (damaged, path))) return NULL;
	assert (!stream[0]);
	assert (!strcmp (ext, type == CODECTYPE_VORBIS ? "ogg" : type == CODECTYPE_MP3 ? "mp3" : "mid"));
	player.status = STREAM_PLAY;
	looped = player.loop = loop;
	q_strlcpy (stream, path, sizeof(stream));
	return &player;
}
void S_CodecCloseStream (snd_stream_t *s)
{
	assert (s == &player && stream[0]);
	stream[0] = 0;
}
int S_CodecJumpToOrder (snd_stream_t *s, int to) { abort (); }
static int disc_stops;		/* a disc that was playing got stopped */

static const char *now (void)
{
	if (disc_on && stream[0])
		return "BOTH";
	return stream[0] ? stream : disc_on ? "disc" : "";
}
static void set_stale (void) { CDAudio_Stop (); assert (BGM_Play ("stale.ogg")); }
static void set_disc (void) { BGM_Stop (); disc_on = 1; }

int CDAudio_Play (byte track, qboolean loop)
{
	if (!have_disc) return -1;
	disc_on = 1;
	return 0;
}
void CDAudio_Stop (void) { if (disc_on) { disc_on = 0; disc_stops++; } }

static void signon (int track, unsigned campaign)
{
	music_packet (svc_serverinfo, 0);
	assert (cl.worldmodel);
	cl.worldmodel->path_id = campaign;
	music_packet (svc_cdtrack, track);
	music_packet (svc_midi_name, 0);
}

static int failures;
static void expect (const char *what, const char *want)
{
	if (strcmp (now (), want))
	{
		printf ("%s: played \"%s\", want \"%s\"\n", what, now (), want);
		failures++;
	}
}

static void check_startup (const char *mode)
{
	static struct file menu[] = {{"music/menu.ogg", 1}, {"music/menu.mp3", 1}, {NULL}};
	if (strcmp (mode, "missing")) files = menu;
	Cvar_Set ("bgmtype", !strcmp (mode, "none") ? "none" : !files ? "midi" : "mp3");
	Cvar_Set ("bgm_extmusic", !strcmp (mode, "disabled") ? "0" : "1");
	Cvar_Set ("bgmvolume", !strcmp (mode, "muted") ? "0" : "1");
	con_lines = 0;
	bgmloop = false;
	BGM_PlayStartupMusic ();
	BGM_PlayStartupMusic ();
	if (!strcmp (mode, "normal") || no_vorbis)
	{
		expect (mode, no_vorbis ? "music/menu.mp3" : "music/menu.ogg");
		if (opens != 1 || !looped || !bgmloop) { puts ("menu not looped exactly once"); failures++; }
		BGM_Stop ();
		BGM_PlayStartupMusic ();
		expect ("explicit stop", "");
	}
	else
	{
		expect (mode, "");
		if (opens || con_lines || bgmloop) { printf ("%s menu changed playback\n", mode); failures++; }
	}
}

static void check_packs (void)
{
	static struct file pack[] = {
		{"music/hexen2/track02.ogg", 1}, {"music/hexen2/track02.mp3", 1},
		{"music/portal/track02.ogg", 4}, {"music/portal/track03.mp3", 4},
		{"music/hexen2/track04.mp3", 1}, {NULL}
	};
	int before, i;
	files = pack;
	cls.state = ca_connected;
	if (no_extmusic)
	{
		have_named_mid = 1;
		signon (2, 4);
		CL_PlayMapMusic ();
		expect ("-noextmusic", "midi/court.mid");
		return;
	}
	have_disc = have_named_mid = 1;
	before = opens;
	signon (2, 1);
	expect ("remote Hexen II, both archives", pack[0].path);
	if (opens != before + 1 || !looped) { puts ("signon stream restarted or not looped"); failures++; }
	damaged = pack[0].path;
	CL_PlayMapMusic ();
	expect ("damaged Ogg", pack[1].path);
	damaged = NULL;
	pack[1].id = 8;
	CL_PlayMapMusic ();
	expect ("mod MP3 over base Ogg", pack[1].path);
	loose = 1;
	signon (2, 4);
	expect ("remote Portal, loose duplicate", pack[2].path);
	music_packet (svc_cdtrack, 3);
	expect ("mid-level", pack[3].path);
	music_packet (svc_cdtrack, 4);
	expect ("other disc only", "midi/court.mid");
	remap ("override");
	music_packet (svc_cdtrack, 2);
	expect ("remap over pack", "midi/override.mid");
	remap ("-");
	Cvar_Set ("bgmtype", "cd");
	have_disc = 0;
	signon (4, 4);
	expect ("CD fallback ignores other campaign", "midi/court.mid");
	Cvar_Set ("bgmtype", "mp3");
	for (i = 0; i < 2; i++)
	{
		cls.demoplayback = !i;
		cls.demorecording = i;
		cls.forcetrack = 3;
		signon (2, 4);
		expect ("forced demo", pack[3].path);
		before = opens;
		music_packet (svc_cdtrack, 2);
		if (opens != before) { puts ("forced demo restarted"); failures++; }
		CL_PlayMapMusic ();
		expect ("forced demo after menu", pack[3].path);
	}
	cls.forcetrack = -1;
	cls.demorecording = 0;
	cls.demoplayback = cls.demoseeking = 1;
	signon (2, 4);
	music_packet (svc_cdtrack, 2);
	expect ("seeking", pack[3].path);
	cls.demoseeking = 0;
	music_packet (svc_cdtrack, 2);
	expect ("normal demo", pack[2].path);
	Cvar_Set ("bgmtype", "none");
	signon (2, 4);
	expect ("None", "");
}

struct mtype { const char *label, *type, *ext; };
static const struct mtype types[] = {
	{"ALL CODECS", "midi", "1"}, {"MIDI ONLY", "midi", "0"},
	{"CD ONLY", "cd", "1"}, {"None", "none", "1"},
};

int main (int argc, char **argv)
{
	/* columns: disc rip ogg mid, then the source each type must play:
	 * ALL CODECS, MIDI ONLY, CD ONLY, None. */
	static const struct { int disc, rip, ogg, mid; const char *want[4]; } rows[] = {
		/* Storm Over Thyrion: named oggs only (#819's report) */
		{0, 0, 1, 0, {"music/court.ogg", "", "music/court.ogg", ""}},
		/* Raven's game with its MIDIs and nothing else */
		{0, 0, 0, 1, {"midi/court.mid", "midi/court.mid", "midi/court.mid", ""}},
		/* a mod that ships only music/trackNN rips */
		{0, 1, 0, 0, {"music/track02.ogg", "", "music/track02.ogg", ""}},
		/* rips and MIDIs: each type keeps its own first choice */
		{0, 1, 0, 1, {"midi/court.mid", "midi/court.mid", "music/track02.ogg", ""}},
		/* a real disc in the drive: only CD ONLY spins it */
		{1, 0, 0, 1, {"midi/court.mid", "midi/court.mid", "disc", ""}},
		{1, 0, 0, 0, {"", "", "disc", ""}},
		/* nothing installed */
		{0, 0, 0, 0, {"", "", "", ""}},
	};
	int r, t, bad = 0;
	assert (argc == 2);
	no_vorbis = !strcmp (argv[1], "mp3-only");
	no_extmusic = !strcmp (argv[1], "-noextmusic");
	assert (BGM_Init ());
	check_startup (argv[1]);
	if (no_extmusic || !strcmp (argv[1], "normal")) check_packs ();
	if (strcmp (argv[1], "normal")) return failures != 0;
	files = NULL;

	for (r = 0; r < (int)(sizeof(rows) / sizeof(rows[0])); r++)
	for (t = 0; t < 4; t++)
	{
		have_disc = rows[r].disc; have_rip = rows[r].rip;
		have_named_ogg = rows[r].ogg; have_named_mid = rows[r].mid;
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
	if (strcmp (now (), "midi/court.mid"))
		{ printf ("CD ONLY, disc gone: playing \"%s\"\n", now ()); bad++; }

	/* Every other type stops a disc. */
	have_disc = 1;
	Cvar_Set ("bgmtype", "midi");
	set_disc ();
	BGM_PlayMapMusic ("court", 2, true);
	if (strcmp (now (), "midi/court.mid"))
		{ printf ("ALL CODECS over a playing disc: playing \"%s\"\n", now ()); bad++; }

	/* Map music loops whichever source plays it, even after a one-shot
	 * track (the Portal of Praevus credits) left bgmloop off. */
	bgmloop = false;
	BGM_PlayMapMusic ("court", 2, true);
	if (!bgmloop)
		{ printf ("map music left bgmloop off\n"); bad++; }

	/* bgm_remap still routes a CD track to a named file under CD ONLY. */
	have_disc = 1; have_rip = 1; have_named_ogg = 1; have_named_mid = 0;
	remap ("remap");
	Cvar_Set ("bgmtype", "cd");
	BGM_PlayMapMusic ("court", 2, true);
	if (strcmp (now (), "music/remap.ogg"))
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

	bad += failures;
	printf ("%d mismatch(es)\n", bad);
	return bad ? 1 : 0;
}
'''


def check_c():
    rust = ENGINE / "rust"
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        c = tmp / "music.c"
        exe = tmp / "music"
        c.write_text(HARNESS)
        subprocess.run(["cargo", "build", "--release", "--offline", "--quiet",
                        "--manifest-path", rust / "Cargo.toml", "--target-dir", tmp,
                        "--features", "cl_parse_h2,playback_client,strlcpy,strlcat"], check=True)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-Wall",
                        "-ffunction-sections", "-fdata-sections", "-DTEST_MUSIC", "-DWEBSOFT",
                        "-I", ROOT / "common", "-I", ENGINE / "hexen2", "-I", ENGINE / "h2shared",
                        "-I", rust, rust / "cl_parse_h2/tests/callbacks.c", rust / "snd_playback_target.c",
                        c, tmp / "release/libengine_rs.a", "-Wl,--gc-sections", "-lm", "-o", exe],
                       check=True)
        # The startup decision is once per process, including a missing menu.
        for mode in ("missing", "muted", "-noextmusic", "none", "disabled", "mp3-only", "normal"):
            subprocess.run([exe, mode], check=True)


check_c()
print("ok: map music fallback, config migration, campaign packs, demo tracks and startup music")

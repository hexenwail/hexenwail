#!/usr/bin/env python3
"""Options > Sound > Music Type: one fixed cvar pair per state (GitHub #789).

Music Type cycles ALL CODECS -> CD ONLY -> MUSIC PACK -> None -> MIDI ONLY with Right and
back with Left.  Each state used to be reached by flipping only the cvar that
differed from the state it came from, so stepping Left from ALL CODECS through
MIDI ONLY and None into CD ONLY carried MIDI ONLY's bgm_extmusic 0 along.
CD ONLY's music/trackNN fallback (BGM_PlayCDtrack) and bgm_remap rips then
refused to play, while the same state reached with Right kept bgm_extmusic 1.

The real M_Sound_AdjustSliders, plus the m_musictypes table and the
M_MusicType_* helpers when present, are lifted out of engine/hexen2/menu.c,
compiled with the host C compiler ($CC, default cc) against fake cvars, and
stepped from every state, and from the off-menu values a console can leave
(bgmtype cd or none with bgm_extmusic 0; midi with bgm_extmusic 0.5, which
plays external music because bgmusic.c reads .value, so it is ALL CODECS),
in both directions.  Every step must
land on the state's own pair:

  ALL CODECS  midi 1    CD ONLY  cd 1    MUSIC PACK  mp3 1    None  none 1    MIDI ONLY  midi 0

and one lap each way must visit the states in the menu's order.  An optional
path checks another copy of menu.c, e.g. master's before the fix, which fails.
Stock python3 and a C compiler; extended.yml.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MENU = ROOT / "engine/hexen2/menu.c"

# Right steps through the menu in this order.
STATES = [
    ("ALL CODECS", "midi", "1"),
    ("CD ONLY", "cd", "1"),
    ("MUSIC PACK", "mp3", "1"),
    ("None", "none", "1"),
    ("MIDI ONLY", "midi", "0"),
]
PAIR = {name: (t, e) for name, t, e in STATES}
# What a console or an old config.cfg can leave behind; each draws as the
# named state, so a step from it must behave like a step from that state.
STRAYS = [("cd", "0", "CD ONLY"), ("none", "0", "None"),
          ("MP3", "0", "MUSIC PACK"),
          ("midi", "0.5", "ALL CODECS")]

PRELUDE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#define q_strcasecmp strcasecmp
typedef struct { const char *name; char string[32]; float value; int integer; } cvar_t;
static cvar_t bgmtype = {"bgmtype", "", 0, 0}, bgm_extmusic = {"bgm_extmusic", "", 0, 0},
	bgmvolume = {"bgmvolume", "", 0, 0}, sfxvolume = {"volume", "", 0, 0},
	midi_volume = {"midi_volume", "", 0, 0}, snd_mixspeed = {"snd_mixspeed", "", 0, 0},
	snd_waterfx = {"snd_waterfx", "", 0, 0};
static cvar_t *f_cvars[] = {&bgmtype, &bgm_extmusic, &bgmvolume, &midi_volume,
	&snd_mixspeed, &sfxvolume, &snd_waterfx};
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
static void S_LocalSound (const char *s) { (void) s; }
static int sound_cursor;
'''

MAIN = r'''
/* argv: bgmtype bgm_extmusic, then one step per argument (L or R); prints the
 * cvar pair after each step. */
int main (int argc, char **argv)
{
	int i;
	Cvar_Set ("bgmvolume", "0.5");
	Cvar_Set ("midi_volume", "-1");
	sound_cursor = SND_MIDIVOL;
	M_Sound_AdjustSliders (1);
	if (midi_volume.value != 0 || bgmvolume.value != 0.5f) return 3;
	M_Sound_AdjustSliders (-1);
	if (midi_volume.value != -1) return 4;
	M_Sound_AdjustSliders (-1);
	if (midi_volume.value != 100) return 5;
	Cvar_Set ("snd_mixspeed", "32000");
	sound_cursor = SND_RATE;
	M_Sound_AdjustSliders (1);
	if (snd_mixspeed.integer != 44100) return 6;
	M_Sound_AdjustSliders (-1);
	if (snd_mixspeed.integer != 22050) return 7;
	Cvar_Set ("bgmtype", argv[1]);
	Cvar_Set ("bgm_extmusic", argv[2]);
	sound_cursor = SND_MUSICTYPE;
	for (i = 3; i < argc; i++)
	{
		M_Sound_AdjustSliders (argv[i][0] == 'L' ? -1 : 1);
		printf ("%s %s\n", bgmtype.string, bgm_extmusic.string);
	}
	return 0;
}
'''


def block(text, start):
    """From `start` through its matching closing brace (and a trailing ';')."""
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    if text[end:end + 1] == ";":
        end += 1
    return text[start:end]


def lift(text):
    parts = [re.search(r"^enum\s*\{[^}]*SND_MUSICTYPE[^}]*\};", text, re.M).group(0)]
    table = re.search(r"^static const struct\s*\{[^}]*\}\s*m_musictypes\[\]", text, re.M)
    if table:
        parts.append(text[table.start():text.index("};", table.end()) + 2])
        enum = re.search(r"^enum\s*\{[^}]*MUSICTYPE_COUNT[^}]*\};", text, re.M)
        if enum:
            parts.insert(0, enum.group(0))
    for m in re.finditer(r"^static [^;{(]*\bM_MusicType_\w+\s*\([^)]*\)\s*$", text, re.M):
        parts.append(block(text, m.start()))
    parts.append(block(text, text.index("static void M_Sound_AdjustSliders (int dir)")))
    return "\n\n".join(parts)


def main():
    text = (Path(sys.argv[1]) if len(sys.argv) > 1 else MENU).read_text()
    program = PRELUDE + lift(text) + MAIN

    with tempfile.TemporaryDirectory() as work:
        src = Path(work) / "musictype.c"
        exe = Path(work) / "musictype"
        src.write_text(program)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-Wall",
                        "-Wextra", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(src)], check=True)

        def walk(start, steps):
            out = subprocess.run([str(exe), start[0], start[1]] + list(steps),
                                 check=True, capture_output=True, text=True).stdout
            return [tuple(line.split()) for line in out.splitlines()]

        errors = []
        names = [s[0] for s in STATES]
        starts = [(PAIR[n], n) for n in names] + [((t, e), n) for t, e, n in STRAYS]
        for (pair, name) in starts:
            here = names.index(name)
            for key, delta in (("R", 1), ("L", -1)):
                got = walk(pair, key * len(names))
                want = [PAIR[names[(here + delta * (k + 1)) % len(names)]]
                        for k in range(len(names))]
                print("%-10s %-3s %s x%d: %s" % (name, " ".join(pair), key, len(names),
                      " -> ".join(" ".join(g) for g in got)))
                if len(got) != len(want):
                    errors.append(f"from {name}, {key}: expected {len(want)} steps, got {len(got)}")
                    continue
                for k, (g, w) in enumerate(zip(got, want)):
                    if g != w:
                        dest = names[(here + delta * (k + 1)) % len(names)]
                        errors.append("from %s (%s), %s step %d into %s: got "
                                      "bgmtype %s bgm_extmusic %s, want %s %s"
                                      % (name, " ".join(pair), key, k + 1, dest,
                                         g[0], g[1], w[0], w[1]))

    for e in errors:
        print("FAIL: " + e)
    if errors:
        sys.exit(1)
    print("PASS every Music Type state maps to one (bgmtype, bgm_extmusic) pair (#789)")


if __name__ == "__main__":
    main()

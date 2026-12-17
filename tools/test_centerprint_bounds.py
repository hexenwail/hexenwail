#!/usr/bin/env python3
"""Centerprint and plaque text never overflows the client's line buffers.

FindTextBreaks (engine/h2shared/gl_screen.c, and screen.c for the software
and WEBSOFT renderers) splits a message into lines for SCR_DrawCenterString,
the plaques and the intermission text, and every one of those copies a line
into a `char temp[80]`.  The lettering codes \\1..\\4 (M_Print's charset
selects) take no width, so FindTextBreaks gave each one back two columns and
a line made of them never broke: an svc_centerprint of "Hi " and 300 codes
made a 603-byte line and the copy overflowed the stack.  Any server, or a
demo, sends svc_centerprint, so it was remote memory corruption on the
client.  FindTextBreaks also wrote CorrectionC[MAXLINES], one past the end,
when a message reached 27 lines, and screen.c's copy never reset
CorrectionC[0], so on the software renderers a code on the first line took
two more columns off it every frame until that line overflowed too.  And
SB_IntermissionOverlay's typing counter, which indexes the same buffer, went
negative when svc_time stepped back past the intermission's start (temp[-60])
and was an out-of-range float-to-int conversion for a huge svc_time.

This compiles the real FindTextBreaks, SCR_TextLine, SCR_DrawCenterString,
Plaque_Draw, Info_Plaque_Draw, Bottom_Plaque_Draw, I_Print and
SB_IntermissionOverlay out of gl_screen.c and out of screen.c (plain and
-DWEBSOFT) with -fsanitize=address,undefined,float-cast-overflow against
stubs that record every M_Print, M_DrawTextBox and Draw_Character call, runs
each case in its own process, and checks:

  * hostile text runs clean under ASan/UBSan: "Hi " + 300 codes, a 5000-byte
    centerprint (plain and all codes), 40 one-word lines, the 80-byte line
    that 21 codes and 38 letters make, the 79-byte line ending in a space,
    the same 303-byte line through every plaque and the intermission, 26
    lines and then a cut one (MAXLINES reached in the cut), 300 frames of a
    code on the first line, and an intermission whose clock runs backwards
    or past INT_MAX;
  * no drawn line is longer than 79 bytes, no code pair is split across two
    lines, and nothing is dropped (every code and letter is drawn, up to
    MAXLINES lines);
  * an over-long line is cut at its last space within 79 bytes (else at 79,
    never inside a code pair), and every cut line is centred on its visible
    glyphs;
  * the same text draws the same on every frame;
  * normal text draws exactly as master did: the same characters at the
    same positions, call for call (GOLDEN below, captured from master
    155530cca's gl_screen.c), on all three builds, including lines at the
    78/79/80-byte boundary with and without codes.  On master the software
    builds already fail here: the level-up's first line drew 8 pixels right
    of the GL one on the first frame.

Every run also applies a list of mutations in memory and requires each to
be caught, plus a control that must still pass.

Needs python3 and a C compiler with ASan/UBSan (gcc or clang); compatibility.yml.

  python3 tools/test_centerprint_bounds.py
  python3 tools/test_centerprint_bounds.py --root DIR   # another tree
  python3 tools/test_centerprint_bounds.py --dump       # print the draw logs
"""
from pathlib import Path
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "gl": "engine/h2shared/gl_screen.c",
    "soft": "engine/h2shared/screen.c",
    "screenh": "engine/h2shared/screen.h",
}
# (build name, source key, extra flags)
BUILDS = [("gl", "gl", []), ("soft", "soft", []), ("websoft", "soft", ["-DWEBSOFT"])]

PRELUDE = r'''
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define __thisfunc__ __func__

static struct { int width, height; } vid = { 320, 200 };
typedef struct { int integer; float value; } cvar_t;
static cvar_t scr_centerprintbg = { 2, 2 };	/* the background path runs too */
static int scr_con_current, info_string_count = 1;
static qboolean scr_needfull;
static int scr_copyeverything, scr_fullupdate;
static void Con_DPrintf (const char *fmt, ...) { (void)fmt; }

/* GL and WEBSOFT background stubs */
#define GL_QUADS 7
static int gl_shader_flat;
static void Draw_FlushCharBatch (void) {}
static void R_SetBlend (qboolean b) { (void)b; }
static void GL_ImmBegin (void) {}
static void GL_ImmColor4f (float r, float g, float b, float a) { (void)r; (void)g; (void)b; (void)a; }
static void GL_ImmVertex2f (float x, float y) { (void)x; (void)y; }
static void GL_ImmEnd (int mode, int *shader) { (void)mode; (void)shader; }
static void Draw_FillAlpha (int x, int y, int w, int h, float r, float g, float b, float a)
{ (void)x; (void)y; (void)w; (void)h; (void)r; (void)g; (void)b; (void)a; }

/* the recorder: every text draw, as the engine would put it on screen */
static void put_text (const char *s, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++)
	{
		unsigned char c = (unsigned char)s[i];
		if (c < 32 || c > 126 || c == '%')
			printf ("%%%02x", c);
		else
			putchar (c);
	}
}
static void M_Print (int cx, int cy, const char *str)
{
	printf ("P %d %d ", cx, cy);
	put_text (str, strlen (str));
	puts ("|");	/* keeps trailing spaces visible */
}
static void M_DrawTextBox (int x, int y, int width, int lines)
{
	printf ("B %d %d %d %d\n", x, y, width, lines);
}
/* Draw_Character runs (I_Print) come out as one line per run */
static int dc_x = -1000, dc_y = -1000, dc_open;
static void Draw_Character (int x, int y, unsigned int num)
{
	if (!dc_open || y != dc_y || x != dc_x)
	{
		if (dc_open)
			putchar ('\n');
		printf ("C %d %d ", x, y);
		dc_open = 1;
	}
	printf ("%03x", num);
	dc_x = x + 8;
	dc_y = y;
}
static void dc_end (void) { if (dc_open) putchar ('\n'); dc_open = 0; }

/* intermission */
#define GAME_DEATHMATCH 2
#define INTERMISSION_NOT_CONNECTED	(1<<0)
#define INTERMISSION_NO_MESSAGE		(1<<2)
#define INTERMISSION_PRINT_TOP		(1<<3)
#define INTERMISSION_PRINT_TOPMOST	(1<<4)
#define INTERMISSION_PRINT_WHITE	(1<<5)
#define INTERMISSION_PRINT_DELAY	(1<<6)
typedef struct { int width; } qpic_t;
static qpic_t a_pic;
static struct {
	int gametype;
	const char *intermission_pic;
	int message_index, intermission_flags;
	double completed_time, time;
	int lasting_time, intermission_next;
} cl;
static double realtime;
static const char *host_strings[1];
static int host_string_count = 1;
static const char *Host_GetString (int i) { return host_strings[i]; }
static void Host_Error (const char *fmt, ...) { printf ("Host_Error %s\n", fmt); exit (3); }
static void Sbar_DeathmatchOverlay (void) {}
static void CL_SetupIntermission (int n) { (void)n; }
#define Load_IntermissionPic_FN(X,Y,Z)	(&a_pic)
#define Draw_IntermissionPic_FN(X,Y,Z)	((void)(Z))
'''

HARNESS = r'''
static char big[6000];

/* as SCR_CenterPrint: the bounded copy, then the line count */
static void center (const char *str)
{
	memset (scr_centerstring, 0, sizeof(scr_centerstring));
	strncpy (scr_centerstring, str, sizeof(scr_centerstring)-1);
	FindTextBreaks(scr_centerstring[0] == '_' ? scr_centerstring + 1 : scr_centerstring, 38);
}
static void frames (int n)
{
	int i;
	for (i = 0; i < n; i++)
	{
		printf ("F %d\n", i);
		SCR_DrawCenterString ();
	}
}
static const char *rep (const char *head, const char *unit, int n, const char *tail)
{
	big[0] = 0;
	strcat (big, head);
	while (n-- > 0)
		strcat (big, unit);
	strcat (big, tail);
	return big;
}
static void intermission (const char *msg, int flags, double elapsed_s)
{
	host_strings[0] = msg;
	cl.gametype = 0;
	cl.intermission_pic = "gfx/meso.lmp";
	cl.message_index = 0;
	cl.intermission_flags = flags;
	cl.completed_time = 0;
	cl.time = elapsed_s;
	SB_IntermissionOverlay ();
	dc_end ();
}

#define PARAGRAPH "The Book of the Dead lies open before you, and the words " \
	"crawl across the page like living things. You have seen enough of " \
	"Thysis to know that nothing here is what it seems, and the Shadow " \
	"of Eidolon reaches even this far."
#define WELCOME "Welcome to Hexen II: Shadows of Chaos@@Damage & abilities " \
	"improve as you level@@@Default bindings (autoexec.cfg):@Altfire: " \
	"right mouse@Use inventory: enter"

int main (int argc, char **argv)
{
	const char *c = argc > 1 ? argv[1] : "";

	/* normal text: must draw exactly as master did */
	if (!strcmp (c, "n_welcome"))		{ center (WELCOME); frames (1); }
	else if (!strcmp (c, "n_levelup"))	{ center ("\\3Paladin is now level 3@\\1+13 health, +9 mana@\\1You can no longer drown"); frames (3); }
	else if (!strcmp (c, "n_baglist"))	{ center ("Backpack@\x0f Torch x2           @\x0f Blue Mana 40       @\\1\x0f Helmet (full)      "); frames (1); }
	else if (!strcmp (c, "n_paragraph"))	{ center (PARAGRAPH); frames (1); }
	else if (!strcmp (c, "n_codewords"))	{ center (rep ("", "\\1ab\\4c ", 30, "")); frames (1); }
	else if (!strcmp (c, "n_plain79"))	{ center (rep ("", "x", 79, "")); frames (1); }
	else if (!strcmp (c, "n_plain80"))	{ center (rep ("", "x", 80, "")); frames (1); }
	else if (!strcmp (c, "n_codes78"))	{ center (rep ("", "\\1", 20, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx tail")); frames (1); }
	else if (!strcmp (c, "n_codes78b"))	{ center (rep ("", "\\2", 19, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx@next")); frames (1); }
	else if (!strcmp (c, "n_underscore"))	{ center ("_Press jump to read the scroll"); Bottom_Plaque_Draw (scr_centerstring + 1); }
	else if (!strcmp (c, "n_plaque"))	Plaque_Draw ("The door is locked.@You need the@\\2Key of the Temple@" PARAGRAPH, false);
	else if (!strcmp (c, "n_info"))		Info_Plaque_Draw ("Objectives:@@Find the four keys of the temple@@Destroy Eidolon");
	else if (!strcmp (c, "n_inter"))	intermission (WELCOME "@" PARAGRAPH, 0, 1000);
	else if (!strcmp (c, "n_inter_part"))	intermission (PARAGRAPH, INTERMISSION_PRINT_WHITE | INTERMISSION_PRINT_TOP, 3.3);
	/* hostile text: must run clean, bounded, nothing dropped */
	else if (!strcmp (c, "h_codes303"))	{ center (rep ("Hi ", "\\1", 300, "")); frames (2); }
	else if (!strcmp (c, "h_5000x"))	{ center (rep ("", "xxxxxxxxxx", 500, "")); frames (1); }
	else if (!strcmp (c, "h_5000codes"))	{ center (rep ("", "\\1", 2500, "")); frames (1); }
	else if (!strcmp (c, "h_40lines"))	{ center (rep ("", "word@", 40, "")); frames (1); }
	else if (!strcmp (c, "h_codes80"))	{ center (rep ("", "\\1", 21, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx@end")); frames (1); }
	else if (!strcmp (c, "h_codes79sp"))	{ center (rep ("", "\\1", 21, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx yyyyyyyyyy")); frames (1); }
	else if (!strcmp (c, "h_codeswords"))	{ center (rep ("", "\\1\\2\\3\\4ab ", 60, "")); frames (1); }
	else if (!strcmp (c, "h_drift"))	{ center (rep ("\\1", "word ", 60, "")); frames (300); }
	else if (!strcmp (c, "h_chunkmax"))	{ static char m[700]; int k; for (k = 0; k < 26; k++) strcat (m, "w@"); for (k = 0; k < 300; k++) strcat (m, "\\1"); center (m); frames (1); }
	else if (!strcmp (c, "h_plaque"))	Plaque_Draw (rep ("Hi ", "\\1", 300, ""), false);
	else if (!strcmp (c, "h_underscore"))	{ center (rep ("_Hi ", "\\1", 300, "")); Bottom_Plaque_Draw (scr_centerstring + 1); }
	else if (!strcmp (c, "h_info"))		Info_Plaque_Draw (rep ("Hi ", "\\1", 300, ""));
	else if (!strcmp (c, "h_inter"))	intermission (rep ("Hi ", "\\1", 300, ""), 0, 1000);
	else if (!strcmp (c, "h_inter_back"))	intermission ("Hi there@second line", 0, -3.0);
	else if (!strcmp (c, "h_inter_huge"))	intermission ("Hi there@second line", 0, 1e30);
	else if (!strcmp (c, "h_textline"))
	{
#ifdef HAVE_TEXTLINE
		char temp[80];
		memset (big, 'x', 1023);
		big[1023] = 0;
		int n;
		StartC[0] = 0;
		EndC[0] = 600;
		n = SCR_TextLine (temp, sizeof(temp), big, 0);
		printf ("T %d %d\n", n, (int)strlen (temp));
		StartC[0] = 5;
		EndC[0] = 2;
		n = SCR_TextLine (temp, sizeof(temp), big, 0);
		printf ("T %d %d\n", n, (int)strlen (temp));
#else
		printf ("no SCR_TextLine\n");
		return 4;
#endif
	}
	else
	{
		printf ("unknown case %s\n", c);
		return 2;
	}
	printf ("ok\n");
	return 0;
}
'''

NORMAL = ["n_welcome", "n_levelup", "n_baglist", "n_paragraph", "n_codewords",
          "n_plain79", "n_plain80", "n_codes78", "n_codes78b", "n_underscore",
          "n_plaque", "n_info", "n_inter", "n_inter_part"]
# case -> (codes in the text, letters that must all be drawn, lines or None)
# case -> (codes in the text, letters that must all be drawn, lines or None,
#          the first lines exactly)
C39 = "\\1" * 39		# 78 bytes: the 40th code would make 80
HOSTILE = {
    "h_codes303": (300, "Hi", None, ("Hi", C39, C39)),
    "h_5000x": (0, "x" * 1023, 27, ()),
    "h_5000codes": (511, "", 14, (C39,)),
    "h_40lines": (0, "word" * 27, 27, ()),
    # 21 codes + 38 letters is 80 bytes: cut at 79, never inside a code
    "h_codes80": (21, "x" * 38 + "end", 3, ("\\1" * 21 + "x" * 37, "x", "end")),
    # 79 bytes and then a space: the line ends at the space, as it did
    "h_codes79sp": (21, "x" * 37 + "y" * 10, 2, ("\\1" * 21 + "x" * 37, "y" * 10)),
    "h_codeswords": (240, "ab" * 60, None, ()),
    "h_drift": (1, "word" * 60, None, ()),
    # 26 lines, then a cut line is the 27th: MAXLINES reached in the cut
    "h_chunkmax": (39, "w" * 26, 27, ()),
    "h_plaque": (300, "Hi", None, ("Hi", C39)),
    "h_underscore": (300, "Hi", None, ("Hi", C39)),
    "h_info": (300, "Hi", None, ("Hi", C39)),
    "h_inter": (300, "Hi", None, ("Hi", C39)),
    # svc_time stepped back past the intermission start: nothing typed yet
    "h_inter_back": (0, "", 0, ()),
    # a time no int holds: all of it typed
    "h_inter_huge": (0, "Hitheresecondline", 2, ("Hi there", "second line")),
}

# Captured from master 155530cca (gl_screen.c), tools/test_centerprint_bounds.py --dump.
GOLDEN_TEXT = r'''
== n_welcome
F 0
P 12 64 Welcome to Hexen II: Shadows of Chaos|
P 160 72 |
P 28 80 Damage & abilities improve as you|
P 140 88 level|
P 160 96 |
P 160 104 |
P 32 112 Default bindings (autoexec.cfg):|
P 80 120 Altfire: right mouse|
P 80 128 Use inventory: enter|
ok
== n_levelup
F 0
P 72 88 \3Paladin is now level 3|
P 84 96 \1+13 health, +9 mana|
P 68 104 \1You can no longer drown|
F 1
P 72 88 \3Paladin is now level 3|
P 84 96 \1+13 health, +9 mana|
P 68 104 \1You can no longer drown|
F 2
P 72 88 \3Paladin is now level 3|
P 84 96 \1+13 health, +9 mana|
P 68 104 \1You can no longer drown|
ok
== n_baglist
F 0
P 128 84 Backpack|
P 76 92 %0f Torch x2           |
P 76 100 %0f Blue Mana 40       |
P 76 108 \1%0f Helmet (full)      |
ok
== n_paragraph
F 0
P 12 72 The Book of the Dead lies open before|
P 20 80 you, and the words crawl across the|
P 28 88 page like living things. You have|
P 24 96 seen enough of Thysis to know that|
P 24 104 nothing here is what it seems, and|
P 24 112 the Shadow of Eidolon reaches even|
P 124 120 this far.|
ok
== n_codewords
F 0
P 36 84 \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c|
P 36 92 \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c|
P 36 100 \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c|
P 64 108 \1ab\4c \1ab\4c \1ab\4c \1ab\4c \1ab\4c |
ok
== n_plain79
F 0
P 8 88 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx|
P 8 96 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx|
P 148 104 xxx|
ok
== n_plain80
F 0
P 8 88 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx|
P 8 96 xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx|
P 144 104 xxxx|
ok
== n_codes78
F 0
P 8 92 \1\1\1\1\1\1\1\1\1\1\1\1\1\1\1\1\1\1\1\1xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx|
P 140 100  tail|
ok
== n_codes78b
F 0
P 8 88 \2\2\2\2\2\2\2\2\2\2\2\2\2\2\2\2\2\2\2xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx|
P 152 96 xx|
P 144 104 next|
ok
== n_underscore
B 32 152 30 4
P 72 168 Press jump to read the|
P 136 176 scroll|
ok
== n_plaque
B 32 32 30 15
P 84 48 The door is locked.|
P 112 56 You need the|
P 92 64 \2Key of the Temple|
P 60 72 The Book of the Dead lies|
P 64 80 open before you, and the|
P 72 88 words crawl across the|
P 64 96 page like living things.|
P 68 104 You have seen enough of|
P 84 112 Thysis to know that|
P 68 120 nothing here is what it|
P 64 128 seems, and the Shadow of|
P 60 136 Eidolon reaches even this|
P 144 144 far.|
ok
== n_info
B 15 60 34 8
P 116 76 Objectives:|
P 160 84 |
P 60 92 Find the four keys of the|
P 136 100 temple|
P 160 108 |
P 100 116 Destroy Eidolon|
ok
== n_inter
C 12 36 15716516c16316f16d16512017416f12014816517816516e12014914913a12015316816116416f17717312016f16612014316816116f173
C 28 52 14416116d16116716512012612016116216916c16917416916517312016916d17017216f17616512016117312017916f175
C 140 60 16c16517616516c
C 32 84 14416516616117516c17412016216916e16416916e16717312012816117517416f16517816516312e16316616712913a
C 80 92 14116c17416616917216513a12017216916716817412016d16f175173165
C 80 100 15517316512016916e17616516e17416f17217913a12016516e174165172
C 12 108 15416816512014216f16f16b12016f16612017416816512014416516116412016c16916517312016f17016516e12016216516616f172165
C 20 116 17916f17512c12016116e16412017416816512017716f17216417312016317216117716c12016116317216f173173120174168165
C 28 124 17016116716512016c16916b16512016c16917616916e16712017416816916e16717312e12015916f175120168161176165
C 24 132 17316516516e12016516e16f17516716812016f16612015416817917316917312017416f12016b16e16f177120174168161174
C 24 140 16e16f17416816916e16712016816517216512016917312017716816117412016917412017316516516d17312c12016116e164
C 24 148 17416816512015316816116416f17712016f16612014516916416f16c16f16e12017216516116316816517312016517616516e
C 124 156 17416816917312016616117212e
ok
== n_inter_part
C 12 72 05406806502004206f06f06b02006f06602007406806502004406506106402006c06906507302006f07006506e02006206506606f072065
C 44 80 07906f07502c02006106e06402007406806502007706f07206407302006307206107706c02006106307206f
ok
'''
GOLDEN = {m.group(1): m.group(2) for m in re.finditer(r"^== (\w+)\n(.*?)(?=^== |\Z)", GOLDEN_TEXT, re.S | re.M)}


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def line_of(src, pattern, what):
    m = re.search(pattern, src, re.M)
    if not m:
        raise ValueError("%s not found" % what)
    return m.group(0) + "\n"


def harness_source(s, key):
    src = s[key]
    parts = [PRELUDE,
             line_of(s["screenh"], r"^#define\s+PLAQUE_WIDTH\b.*$", "PLAQUE_WIDTH"),
             line_of(src, r"^static char\s+scr_centerstring\[\d+\];$", "scr_centerstring"),
             line_of(src, r"^#define\s+MAXLINES\s+\d+$", "MAXLINES"),
             line_of(src, r"^static int\s+lines;$", "lines"),
             line_of(src, r"^static int\s+StartC\[MAXLINES\], EndC\[MAXLINES\], CorrectionC\[MAXLINES\];$",
                     "StartC/EndC/CorrectionC"),
             function_body(src, "FindTextBreaks")]
    try:
        parts.append("#define HAVE_TEXTLINE 1\n" + function_body(src, "SCR_TextLine"))
    except ValueError:
        pass		# master copies with strncpy
    for name in ("SCR_DrawCenterString", "Plaque_Draw", "Info_Plaque_Draw",
                 "Bottom_Plaque_Draw", "I_Print", "SB_IntermissionOverlay"):
        parts.append(function_body(src, name))
    parts.append(HARNESS)
    return "".join(parts)


def build(cc, s, key, flags, td, tag):
    c = Path(td) / ("%s.c" % tag)
    exe = Path(td) / tag
    c.write_text(harness_source(s, key), encoding="latin-1")
    r = subprocess.run([cc, "-std=gnu99", "-g", "-O1", "-fno-omit-frame-pointer",
                        "-fsanitize=address,undefined,float-cast-overflow", "-fno-sanitize-recover=all",
                        "-Wall", "-Wno-unused-function", "-Wno-unused-variable",
                        "-Wno-unused-but-set-variable", "-Wno-pointer-sign",
                        "-Wno-format-truncation"] + flags + ["-o", str(exe), str(c)],
                       capture_output=True, text=True)
    if r.returncode:
        raise ValueError("does not build against the harness:\n" + r.stderr[-3000:])
    return exe


def run_case(exe, case):
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0:abort_on_error=0",
               UBSAN_OPTIONS="print_stacktrace=1")
    r = subprocess.run([str(exe), case], capture_output=True, env=env)
    out = r.stdout.decode("latin-1")
    err = r.stderr.decode("latin-1")
    return r.returncode, out, err


def decode(t):
    return re.sub(r"%([0-9a-f]{2})", lambda m: chr(int(m.group(1), 16)), t)


def draws(out):
    """(kind, x, y, text) for every text draw; C runs are decoded from glyph numbers."""
    res = []
    for ln in out.splitlines():
        p = ln.split(" ", 3)
        if p[0] == "P":
            res.append(("P", int(p[1]), int(p[2]), decode(p[3][:-1])))
        elif p[0] == "C":
            g = p[3]
            res.append(("C", int(p[1]), int(p[2]),
                        "".join(chr(int(g[i:i + 3], 16) & 0xff) for i in range(0, len(g), 3))))
    return res


def glyphs(text):
    """What M_Print draws: \\1..\\4 consumed, everything else one glyph."""
    n = i = 0
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text) and text[i + 1] in "1234":
            i += 2
        else:
            n += 1
            i += 1
    return n


def asan_excerpt(err):
    keep = [l for l in err.splitlines()
            if "ERROR: AddressSanitizer" in l or "runtime error" in l or re.match(r"\s+#[0-3] ", l)
            or l.startswith("WRITE of") or l.startswith("READ of") or "is located" in l
            or "SUMMARY" in l]
    return "\n".join(keep[:12])


def check_hostile(case, out):
    codes, letters, nlines, first = HOSTILE[case]
    d = draws(out)
    frames = out.split("F ")
    if case == "h_drift":
        # same text, same draw, every frame
        firsts = [f.split("\n", 1)[1].replace("ok\n", "") for f in frames[1:]]
        if len(set(firsts)) != 1:
            return "frame 1 and frame %d draw differently" % (next(i for i, f in enumerate(firsts) if f != firsts[0]) + 1)
    if len(frames) > 2:
        d = draws(frames[1])	# one frame's draws
    errs = []
    for kind, x, y, t in d:
        if len(t.encode("latin-1")) > 79:
            errs.append("a %d-byte line was drawn" % len(t))
    texts = [t for _, _, _, t in d]
    for a, b in zip(texts, texts[1:]):
        if a.endswith("\\") and not a.endswith("\\\\") and b[:1] in "1234" and b:
            errs.append("a code pair was split across two lines")
    joined = "".join(texts)
    if joined.count("\\1") + joined.count("\\2") + joined.count("\\3") + joined.count("\\4") != codes:
        errs.append("%d codes drawn, %d sent" % (sum(joined.count("\\%d" % k) for k in range(1, 5)), codes))
    letters_drawn = re.sub(r"\\[1-4]| ", "", joined)
    if letters and letters_drawn != letters:
        errs.append("letters dropped or added: %d drawn, %d sent" % (len(letters_drawn), len(letters)))
    if nlines is not None and len(d) != nlines:
        errs.append("%d lines drawn, expected %d" % (len(d), nlines))
    if tuple(texts[:len(first)]) != first:
        errs.append("first lines %r, expected %r" % (tuple(t[:24] for t in texts[:len(first)]),
                                                     tuple(t[:24] for t in first)))
    if case.startswith("h_codes") or case in ("h_5000codes", "h_chunkmax"):
        for kind, x, y, t in d:
            if kind == "P" and x != (40 - glyphs(t)) * 8 // 2:
                errs.append("line %r is not centred (x %d, %d glyphs)" % (t[:20], x, glyphs(t)))
                break
    return "; ".join(errs) or None


def run_all(cc, s, td, dump=False, verbose=False):
    """None if every case passes on every build, else the failures."""
    fails = []
    for bname, key, flags in BUILDS:
        try:
            exe = build(cc, s, key, flags, td, bname)
        except ValueError as e:
            return "%s: %s" % (bname, e)
        for case in NORMAL + list(HOSTILE) + ["h_textline"]:
            rc, out, err = run_case(exe, case)
            if dump:
                print("== %s %s rc=%d\n%s" % (bname, case, rc, out), end="")
            if rc or not out.endswith("ok\n"):
                if case == "h_textline" and rc == 4:
                    fails.append("%s %s: no SCR_TextLine (copies are unbounded)" % (bname, case))
                    continue
                ex = asan_excerpt(err) or (out + err)[-600:]
                fails.append("%s %s: exit %d\n%s" % (bname, case, rc, ex))
                continue
            if case in GOLDEN and out != GOLDEN[case]:
                g = GOLDEN[case].splitlines()
                o = out.splitlines()
                i = next((k for k in range(max(len(g), len(o)))
                          if k >= len(g) or k >= len(o) or g[k] != o[k]), 0)
                fails.append("%s %s: draws differ from master at call %d:\n  master: %s\n  now:    %s"
                             % (bname, case, i, g[i] if i < len(g) else "(none)",
                                o[i] if i < len(o) else "(none)"))
            elif case in HOSTILE:
                e = check_hostile(case, out)
                if e:
                    fails.append("%s %s: %s" % (bname, case, e))
            elif case == "h_textline" and out != "T 79 79\nT 0 0\nok\n":
                fails.append("%s h_textline: SCR_TextLine is not bounded: %r" % (bname, out))
    return "\n".join(fails) or None


# (name, file, old, new, count): each must make run_all() fail.
MUTANTS = [
    ("no byte cap", "gl",
     "\t\t\tif (lastspace - start > maxbytes)\n", "\t\t\tif (0)\n", 1),
    ("cap one byte late", "gl",
     "\tconst int\tmaxbytes = 79;\n", "\tconst int\tmaxbytes = 80;\n", 1),
    ("a code pair split at the cut", "gl",
     "\t\t\t\t\tif (message[end - 1] == '\\\\' && message[end] >= '1' && message[end] <= '4')\n\t\t\t\t\t\tend--;\n",
     "", 1),
    ("the cut ignores spaces", "gl",
     "end > start && message[end] != 32; end--)", "0; end--)", 1),
    ("the cut line's codes not counted", "gl",
     "\t\t\t\t\t\tCorrectionC[lines] -= 2;\n", "\t\t\t\t\t\t;\n", 1),
    ("CorrectionC[MAXLINES] written", "gl",
     "\t\t\tif (lines == MAXLINES)\n\t\t\t\treturn;\n\t\t\tCorrectionC[lines] = 0;\n",
     "\t\t\tCorrectionC[lines] = 0;\n\t\t\tif (lines == MAXLINES)\n\t\t\t\treturn;\n", 1),
    ("CorrectionC[MAXLINES] written by the cut", "gl",
     "\t\t\t\tif (lines == MAXLINES)\n\t\t\t\t\treturn;\n\t\t\t\tCorrectionC[lines] = 0;\n",
     "\t\t\t\tCorrectionC[lines] = 0;\n\t\t\t\tif (lines == MAXLINES)\n\t\t\t\t\treturn;\n", 1),
    ("intermission time not clamped below", "gl",
     "\tif (!(t > 0))\n\t\telapsed = 0;\n", "\tif (0)\n\t\telapsed = 0;\n", 1),
    ("intermission time not clamped above", "gl",
     "\telse if (t > 16777216)\n", "\telse if (0)\n", 1),
    ("SCR_TextLine unbounded", "gl",
     "\tif (cnt > (int)size - 1)\n\t\tcnt = (int)size - 1;\n", "", 1),
    ("software: CorrectionC[0] never reset", "soft",
     "\tlastspace = -1;\n\tCorrectionC[lines] = 0;\n", "\tlastspace = -1;\n", 1),
    ("software: no byte cap", "soft",
     "\t\t\tif (lastspace - start > maxbytes)\n", "\t\t\tif (0)\n", 1),
    ("software: CorrectionC[MAXLINES] written", "soft",
     "\t\t\tif (lines == MAXLINES)\n\t\t\t\treturn;\n\t\t\tCorrectionC[lines] = 0;\n",
     "\t\t\tCorrectionC[lines] = 0;\n\t\t\tif (lines == MAXLINES)\n\t\t\t\treturn;\n", 1),
    ("software: intermission time not clamped below", "soft",
     "\tif (!(t > 0))\n\t\telapsed = 0;\n", "\tif (0)\n\t\telapsed = 0;\n", 1),
    ("software: SCR_TextLine unbounded", "soft",
     "\tif (cnt > (int)size - 1)\n\t\tcnt = (int)size - 1;\n", "", 1),
]
CONTROLS = [
    ("a comment in FindTextBreaks", "gl",
     "\tlastspace = -1;\n\tCorrectionC[lines] = 0;\n",
     "\tlastspace = -1;\n\t/* control */\n\tCorrectionC[lines] = 0;\n", 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:60], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=str(ROOT), help="tree to check (default: this one)")
    ap.add_argument("--dump", action="store_true", help="print every case's draw log")
    ap.add_argument("--no-mutants", action="store_true")
    a = ap.parse_args()
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    root = Path(a.root)
    srcs = {k: (root / p).read_text(encoding="latin-1") for k, p in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = run_all(cc, srcs, td, dump=a.dump)
        if err:
            sys.exit("FAIL: centerprint/plaque line bounds:\n" + err)
        if a.no_mutants or a.root != str(ROOT):
            print("PASS centerprint/plaque line bounds (%s)" % root)
            return
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            e = run_all(cc, m, td)
            if e is None or "does not build" in e:
                blind.append(name + ("" if e is None else " (does not build)"))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            e = run_all(cc, m, td)
            if e:
                sys.exit("FAIL: control %s fails:\n%s" % (name, e))
    print("PASS centerprint/plaque line bounds: %d cases x %d builds, %d mutants caught, %d controls pass"
          % (len(NORMAL) + len(HOSTILE) + 1, len(BUILDS), len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()

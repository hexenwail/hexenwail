#!/usr/bin/env python3
"""Pure Quake has Quake's menus, the other Quake modes Hexen II's (#1227).

Quake modes use Ironwail's Quake menu system, behind a per-mode flag: pure
Quake (quake-pure) turns it on, crossover, Quake maps and reverse crossover
keep Hexen II's menus until theirs is turned on.  This pins, without game
data:

  - the flag in menu.c's mode table: on for quake-pure, off for the rest;
  - M_QuakeMenus, compiled from menu.c and run: Quake's menus only in a
    gamedir whose flag is on, with that mode's PAK mounted and its art
    loaded, and Hexen II's everywhere else (data1, a mod, `-game
    quake-pure' with no PAK, a PAK without its palette or conchars);
  - M_QuakeStyleState: which screens draw as Quake's (main, single player,
    load, save, options, help, quit, and a question one of them asked) and
    which stay Hexen II's (Options' submenus, Mods, the class menu);
  - M_LocalSound: Hexen II's three menu sounds become Quake's misc/menuN.wav,
    as quake: names (#1208), only while Quake's menus are up;
  - M_QuakeGlyph: Hexen II's menu face is Quake's coloured half, a high-bit
    character comes out white (the quit prompt's Yes/No), and the slider
    pieces line up;
  - menu_quake.c, compiled against an in-memory PAK: art is read from the
    Quake PAK only (path_id 0), never Hexen II's file of the same name; a
    band of rows is cut and clipped right; the big MODS text is conchars at
    twice the size with 0 transparent; a missing picture is looked for once;
    a different Quake mount, or a purge, drops every picture;
  - the wiring: each screen hands over to its Quake version, M_Draw sets the
    style per dispatch level and clears it after, the art is dropped with
    the textures (D_ClearOpenGLTextures, Sbar_Init), the file is built into
    every client, the Quake main menu has no Multiplayer and does have Mods.

Every check is run against mutants of the sources too, and each mutant must
be caught.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "menu": ROOT / "engine/hexen2/menu.c",
    "mq": ROOT / "engine/hexen2/menu_quake.c",
    "mqh": ROOT / "engine/hexen2/menu_quake.h",
    "rmisc": ROOT / "engine/hexen2/gl_rmisc.c",
    "sbar": ROOT / "engine/hexen2/sbar.c",
    "cmake": ROOT / "engine/CMakeLists.txt",
    "menuh": ROOT / "engine/hexen2/menu.h",
    "console": ROOT / "engine/hexen2/console.c",
}


def function(text, signature):
    """The definition, not a forward declaration: its brace follows."""
    m = re.search(re.escape(signature) + r"[^{;]*\{", text)
    if not m:
        raise ValueError("no definition of %s" % signature)
    start = m.start()
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def menu_modes(menu):
    m = re.search(r"static const quakemode_t quake_modes\[\] =\s*\{(.*?)\n\};", menu, re.S)
    if not m:
        return None
    return [[f.strip() for f in re.findall(r'"[^"]*"|NULL|true|false', row)]
            for row in re.findall(r"\{([^{}]*)\}", m.group(1))]


# ---------------------------------------------------------------------------
# M_QuakeMenus, M_QuakeStyleState, M_LocalSound and M_QuakeGlyph, run

SWITCH_PRELUDE = r"""
#include <stdio.h>
#include <string.h>
#include <strings.h>
typedef int qboolean;
#define true 1
#define false 0
#define q_strcasecmp strcasecmp
%(enum)s
static enum m_state_e m_confirm_prevstate;
#define FS_QUAKE_NONE 0
#define FS_QUAKE_MAPS 1
#define FS_QUAKE_PROGS 2
#define FS_QUAKE_CROSS 3
#define FS_QUAKE_PLAYER 4
static char fs_gamedir_nopath[64];
static int mounted, art_ok;
static int FS_QuakeMode (void) { return mounted; }
static int FS_QuakeModeForGame (const char *dir)
{
    if (!strcasecmp (dir, "quake-pure")) return FS_QUAKE_PROGS;
    if (!strcasecmp (dir, "quake-cross")) return FS_QUAKE_CROSS;
    if (!strcasecmp (dir, "quake-maps")) return FS_QUAKE_MAPS;
    if (!strcasecmp (dir, "quake-player")) return FS_QUAKE_PLAYER;
    return FS_QUAKE_NONE;
}
static qboolean MQ_Ready (void) { return art_ok; }
static char played[64];
static void S_LocalSound (const char *s) { snprintf (played, sizeof(played), "%%s", s); }
static void M_LocalSound (const char *sample);
"""

SWITCH_TEST = r"""
static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf ("FAIL: %s\n", msg); fails++; } } while (0)

static void at (const char *dir, int mode, int art)
{
    snprintf (fs_gamedir_nopath, sizeof(fs_gamedir_nopath), "%s", dir);
    mounted = mode;
    art_ok = art;
}

static const char *sound (const char *s) { played[0] = 0; M_LocalSound (s); return played; }

int main (void)
{
    at ("quake-pure", FS_QUAKE_PROGS, 1);
    CHECK (M_QuakeMenus (), "pure Quake has Quake's menus");
    CHECK (M_QuakeStyleState (m_main) && M_QuakeStyleState (m_singleplayer) &&
           M_QuakeStyleState (m_load) && M_QuakeStyleState (m_save) &&
           M_QuakeStyleState (m_options) && M_QuakeStyleState (m_help) &&
           M_QuakeStyleState (m_quit), "a Quake screen draws as Hexen II's");
    CHECK (!M_QuakeStyleState (m_display) && !M_QuakeStyleState (m_sound) &&
           !M_QuakeStyleState (m_keys) && !M_QuakeStyleState (m_mods) &&
           !M_QuakeStyleState (m_quakemodes) && !M_QuakeStyleState (m_class) &&
           !M_QuakeStyleState (m_multiplayer) && !M_QuakeStyleState (m_none),
           "a Hexen II submenu draws in Quake's font");
    m_confirm_prevstate = m_load;
    CHECK (M_QuakeStyleState (m_confirm), "Load's erase question is not Quake's");
    m_confirm_prevstate = m_display;
    CHECK (!M_QuakeStyleState (m_confirm), "a Hexen II screen's question is Quake's");
    CHECK (!strcmp (sound ("raven/menu1.wav"), "quake:misc/menu1.wav"), "menu1 is Hexen II's in pure Quake");
    CHECK (!strcmp (sound ("raven/menu2.wav"), "quake:misc/menu2.wav"), "menu2 is Hexen II's in pure Quake");
    CHECK (!strcmp (sound ("raven/menu3.wav"), "quake:misc/menu3.wav"), "menu3 is Hexen II's in pure Quake");
    CHECK (!strcmp (sound ("rj/steve.wav"), "rj/steve.wav"), "another sound is renamed");

    at ("QUAKE-PURE", FS_QUAKE_PROGS, 1);
    CHECK (M_QuakeMenus (), "the gamedir's case matters");

    at ("quake-pure", FS_QUAKE_NONE, 1);
    CHECK (!M_QuakeMenus (), "-game quake-pure with no PAK has Quake's menus");
    CHECK (!M_QuakeStyleState (m_main), "-game quake-pure with no PAK draws Quake's main menu");
    at ("quake-pure", FS_QUAKE_MAPS, 1);
    CHECK (!M_QuakeMenus (), "another mode's PAK gives pure Quake's menus");
    at ("quake-pure", FS_QUAKE_PROGS, 0);
    CHECK (!M_QuakeMenus (), "a PAK without palette or conchars has Quake's menus");

    at ("quake-cross", FS_QUAKE_CROSS, 1);
    CHECK (!M_QuakeMenus (), "crossover has Quake's menus");
    at ("quake-maps", FS_QUAKE_MAPS, 1);
    CHECK (!M_QuakeMenus (), "Quake maps has Quake's menus");
    at ("quake-player", FS_QUAKE_PLAYER, 1);
    CHECK (!M_QuakeMenus (), "reverse crossover has Quake's menus");
    at ("data1", FS_QUAKE_NONE, 1);
    CHECK (!M_QuakeMenus (), "Hexen II has Quake's menus");
    CHECK (!strcmp (sound ("raven/menu1.wav"), "raven/menu1.wav"), "Hexen II plays Quake's menu sound");
    at ("portals", FS_QUAKE_PROGS, 1);
    CHECK (!M_QuakeMenus (), "a mod has Quake's menus");

    CHECK (M_QuakeGlyph (256 + 'A') == ('A' | 128), "M_Print's face is not Quake's coloured half");
    CHECK (M_QuakeGlyph ('A') == 'A', "white text is not white");
    CHECK (M_QuakeGlyph (256 + 0xD9) == 'Y', "the quit prompt's Y is not white");
    CHECK (M_QuakeGlyph (12) == 12 && M_QuakeGlyph (13) == 13, "the arrow cursor moved");
    CHECK (M_QuakeGlyph (256) == 128 && M_QuakeGlyph (259) == 131, "the slider pieces moved");

    if (fails)
        return 1;
    printf ("ok\n");
    return 0;
}
"""


def menu_enum():
    text = FILES["menuh"].read_text()
    m = re.search(r"enum m_state_e\s*\{.*?\};", text, re.S)
    return m.group(0)


def switch_source(menu, mqh):
    glyph = re.search(r"^#define\s+MQ_GLYPH\(num\).*$", mqh, re.M)
    if not glyph:
        raise ValueError("menu_quake.h has no MQ_GLYPH")
    start = menu.index("typedef struct\n{\n\tconst char\t*label;")
    table = menu[start:menu.index("#define\tQUAKE_MODES", start)]
    table += "#define\tQUAKE_MODES\t((int)(sizeof(quake_modes) / sizeof(quake_modes[0])))\n"
    parts = [
        glyph.group(0) + "\n" + table,
        function(menu, "static const quakemode_t *M_QuakeModeForGame (const char *dir)"),
        function(menu, "static qboolean M_QuakeMenus (void)"),
        function(menu, "static qboolean M_QuakeStyleState (enum m_state_e state)"),
        function(menu, "static void M_LocalSound (const char *sample)"),
        function(menu, "static int M_QuakeGlyph (int num)"),
    ]
    return SWITCH_PRELUDE % {"enum": menu_enum()} + "\n".join(parts) + SWITCH_TEST


# ---------------------------------------------------------------------------
# menu_quake.c, run against an in-memory PAK

ART_PRELUDE = r"""
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
#define MAX_QPATH 64
#define CMP_NONE 0
#define LittleLong(x) (x)
#define q_strncasecmp strncasecmp
typedef struct { int width, height; byte data[4]; } qpic_t;
typedef struct { char identification[4]; int numlumps; int infotableofs; } wadinfo_t;
typedef struct { int filepos, disksize, size; char type, compression, pad1, pad2; char name[16]; } lumpinfo_t;
static size_t q_strlcpy (char *d, const char *s, size_t n)
{ size_t l = strlen (s); if (n) { size_t c = l < n - 1 ? l : n - 1; memcpy (d, s, c); d[c] = 0; } return l; }
static int q_snprintf (char *b, size_t n, const char *f, ...)
{ va_list a; int r; va_start (a, f); r = vsnprintf (b, n, f, a); va_end (a); return r; }
static char *va (const char *f, ...)
{ static char b[4][256]; static int i; va_list a; i = (i + 1) & 3; va_start (a, f); vsnprintf (b[i], 256, f, a); va_end (a); return b[i]; }

/* The filesystem: each file has the path_id it is found under. */
typedef struct { const char *path; unsigned int id; byte *data; long size; } file_t;
static file_t files[16];
static int nfiles, loads;
long fs_filesize;
static unsigned int generation = 1;
static unsigned int FS_QuakeGeneration (void) { return generation; }
static void add (const char *path, unsigned int id, const byte *data, long size)
{
    files[nfiles].path = path; files[nfiles].id = id;
    files[nfiles].data = malloc (size); memcpy (files[nfiles].data, data, size);
    files[nfiles].size = size; nfiles++;
}
static byte *FS_LoadMallocFile (const char *path, unsigned int *path_id)
{
    int i;
    loads++;
    for (i = nfiles - 1; i >= 0; i--)	/* the last added is searched first */
        if (!strcmp (files[i].path, path))
        {
            byte *b = malloc (files[i].size);
            memcpy (b, files[i].data, files[i].size);
            fs_filesize = files[i].size;
            *path_id = files[i].id;
            return b;
        }
    return NULL;
}
/* Drawable = the source, with the palette's red for pixel 1 noted. */
static int made;
static byte last_pal_1;
static qpic_t *Draw_MakeQuakePic (const char *name, const qpic_t *src, const byte *pal)
{
    qpic_t *p = malloc (sizeof(qpic_t) + src->width * src->height);
    (void)name;
    p->width = src->width; p->height = src->height;
    memcpy (p->data, src->data, src->width * src->height);
    last_pal_1 = pal[3];
    made++;
    return p;
}
"""

ART_TEST = r"""
static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf ("FAIL: %s\n", msg); fails++; } } while (0)
/* A picture's pixels, read through the struct base: the engine's qpic_t ends
 * in data[4] and is allocated sizeof(qpic_t) + w*h, and a constant index past
 * 3 into data[] trips gcc 16's -Warray-bounds though the buffer holds it. */
#define PX(p, i) (((const byte *) (p) + offsetof (qpic_t, data))[i])

static byte *lmp (int w, int h, long *size)
{
    byte *b = malloc (8 + w * h);
    int i;
    memcpy (b, &w, 4); memcpy (b + 4, &h, 4);
    for (i = 0; i < w * h; i++) b[8 + i] = (byte)(i / w);	/* each row its own index */
    *size = 8 + w * h;
    return b;
}

int main (void)
{
    byte pal[768], hpal[768], wad[12 + 128 * 128 + 32];
    wadinfo_t hdr;
    lumpinfo_t lump;
    long size;
    byte *b;
    qpic_t *p, *q;
    int i, before;

    memset (pal, 0, sizeof(pal)); pal[3] = 200;	/* Quake's colour 1 */
    memset (hpal, 0, sizeof(hpal)); hpal[3] = 7;	/* Hexen II's */
    memset (wad, 0, sizeof(wad));
    memcpy (hdr.identification, "WAD2", 4); hdr.numlumps = 1; hdr.infotableofs = 12 + 128 * 128;
    memcpy (wad, &hdr, 12);
    for (i = 0; i < 128 * 128; i++) wad[12 + i] = (byte)(i % 3);	/* 0, 1, 2, ... */
    memset (&lump, 0, sizeof(lump));
    lump.filepos = 12; lump.disksize = lump.size = 128 * 128; lump.compression = CMP_NONE;
    strcpy (lump.name, "conchars");
    memcpy (wad + 12 + 128 * 128, &lump, sizeof(lump));

    /* A palette by that name from anywhere but the Quake PAK is not Quake's. */
    add ("quake/gfx.wad", 0, wad, sizeof(wad));
    add ("gfx/quakepal.lmp", 1, hpal, 768);
    CHECK (!MQ_Ready (), "a palette from Hexen II's files makes the Quake menus ready");

    add ("gfx/quakepal.lmp", 0, pal, 768);
    b = lmp (240, 112, &size); add ("quake/gfx/mainmenu.lmp", 0, b, size); free (b);
    b = lmp (32, 144, &size); add ("quake/gfx/qplaque.lmp", 1, b, size); free (b);	/* Hexen II's */
    generation++;
    CHECK (MQ_Ready (), "the Quake PAK's palette and conchars do not make it ready");
    CHECK (last_pal_1 == 200, "the art is not in Quake's palette");
    p = MQ_Conchars ();
    CHECK (p && p->width == 128 && p->height == 128, "conchars is not 128x128");
    CHECK (p && PX (p, 0) == 255 && PX (p, 1) == 1 && PX (p, 2) == 2, "conchars' 0 is not transparent");

    CHECK (MQ_CachePic ("gfx/qplaque.lmp") == NULL, "a picture from Hexen II's files is drawn as Quake's");

    p = MQ_CachePic ("gfx/mainmenu.lmp");
    CHECK (p && p->width == 240 && p->height == 112, "the whole picture is not whole");
    p = MQ_CachePicRows ("gfx/mainmenu.lmp", 40, 20);
    CHECK (p && p->height == 20 && PX (p, 0) == 40 && PX (p, 19 * 240) == 59, "rows 40-59 are not Options");
    p = MQ_CachePicRows ("gfx/mainmenu.lmp", 60, 52);
    CHECK (p && p->height == 52 && PX (p, 0) == 60 && PX (p, 51 * 240) == 111, "rows 60-111 are not Help and Quit");
    p = MQ_CachePicRows ("gfx/mainmenu.lmp", 100, 52);
    CHECK (p && p->height == 12 && PX (p, 11 * 240) == 111, "a band past the bottom is not clipped");
    CHECK (MQ_CachePicRows ("gfx/mainmenu.lmp", 112, 20) == NULL, "a band below the picture is drawn");
    q = MQ_CachePicRows ("gfx/mainmenu.lmp", 40, 20);
    CHECK (q == MQ_CachePicRows ("gfx/mainmenu.lmp", 40, 20), "a band is not cached");
    CHECK (q != MQ_CachePicRows ("gfx/mainmenu.lmp", 0, 20), "two bands share an entry");

    before = loads;
    CHECK (MQ_CachePic ("gfx/nothere.lmp") == NULL, "a missing picture is drawn");
    MQ_CachePic ("gfx/nothere.lmp");
    CHECK (loads == before + 1, "a missing picture is looked for every frame");

    p = MQ_BigText ("\x01\x02");
    CHECK (p && p->width == 32 && p->height == 16, "the big text is not twice the size");
    /* glyph 1 is the second cell of the first row: columns 8-15 of the lump */
    CHECK (p && PX (p, 0) == mq_charsrc[8] && PX (p, 1) == mq_charsrc[8] &&
           PX (p, 2) == mq_charsrc[9] && PX (p, 32) == mq_charsrc[8],
           "the big text is not each conchars pixel doubled");
    CHECK (p && PX (p, 16) == mq_charsrc[16], "the second big glyph is not the next cell");

    before = made;
    generation++;
    MQ_CachePic ("gfx/mainmenu.lmp");
    CHECK (made == before + 2, "a new Quake mount keeps the old art");	/* conchars + the picture */
    before = made;
    MQ_ArtPurged ();
    MQ_CachePic ("gfx/mainmenu.lmp");
    CHECK (made == before + 2, "a purge keeps the old art");

    if (fails)
        return 1;
    printf ("ok\n");
    return 0;
}
"""


def art_source(mq):
    body = mq[mq.index('#include "menu_quake.h"') + len('#include "menu_quake.h"'):]
    return ART_PRELUDE + body + ART_TEST


def run_c(cc, src, td, name):
    path = Path(td) / (name + ".c")
    exe = Path(td) / name
    path.write_text(src)
    r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(path)], capture_output=True, text=True)
    if r.returncode:
        return "%s does not compile:\n%s" % (name, r.stderr[-2000:])
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
    if r.returncode or r.stdout.strip() != "ok":
        return "%s:\n%s" % (name, (r.stdout + r.stderr).strip())
    return None


# ---------------------------------------------------------------------------
# wiring

def source_checks(src):
    errs = []
    menu = src["menu"]

    rows = menu_modes(menu)
    if not rows:
        return ["the Quake mode table is not found"]
    flags = {r[2].strip('"'): r[6] if len(r) == 7 else None for r in rows}
    want = {"quake-pure": "true", "quake-cross": "false", "quake-maps": "false", "quake-player": "false"}
    if flags != want:
        errs.append("per-mode Quake menus flag is %s, want %s" % (flags, want))

    def body(sig):
        try:
            return function(menu, sig)
        except ValueError as e:
            errs.append(str(e))
            return ""

    # Each screen hands over: the draw on the style M_Draw set, the keys on
    # the mode (they arrive outside M_Draw).
    for sig, call in (("static void M_Main_Draw (void)", "M_QMain_Draw ();"),
                      ("static void M_SinglePlayer_Draw (void)", "M_QSinglePlayer_Draw ();"),
                      ("static void M_Load_Draw (void)", 'M_QLoadSave_Draw ("gfx/p_load.lmp");'),
                      ("static void M_Save_Draw (void)", 'M_QLoadSave_Draw ("gfx/p_save.lmp");'),
                      ("static void M_Options_Draw (void)", "M_QOptions_Draw ();"),
                      ("static void M_Quit_Draw (void)", "M_QQuit_Draw ();")):
        if not re.search(r"if \(m_quakestyle\)\s*\{\s*" + re.escape(call) + r"\s*return;", body(sig)):
            errs.append("%s does not hand over to %s" % (sig, call))
    for sig, call in (("static void M_SinglePlayer_Key (int key)", "M_QSinglePlayer_Key (key);"),
                      ("static void M_Options_Key (int k)", "M_QOptions_Key (k);"),
                      ("static void M_Help_Key (int key)", "M_QHelp_Key (key);")):
        if not re.search(r"if \(M_QuakeMenus \(\)\)\s*\{\s*" + re.escape(call) + r"\s*return;", body(sig)):
            errs.append("%s does not hand over to %s" % (sig, call))
    if not re.search(r"if \(key != K_ESCAPE && M_QuakeMenus \(\)\)\s*\{\s*M_QMain_Key \(key\);\s*return;",
                     body("static void M_Main_Key (int key)")):
        errs.append("the main menu's keys do not hand over (Escape stays shared)")

    draw = body("void M_Draw (void)")
    if "M_TextBg_Begin ((int)m_state);\n\tm_quakestyle = M_QuakeStyleState (m_state);" not in draw:
        errs.append("M_Draw does not set the style for its dispatch level")
    if "M_TextBg_End ();\n\tm_quakestyle = false;" not in draw:
        errs.append("M_Draw leaves the Quake style on for text drawn outside it")
    if not re.search(r"if \(!M_QuakeBackdrop \(\)\)\s*Draw_MenuBackdrop \(\);", draw):
        errs.append("the Quake menus have Hexen II's backdrop")
    if not re.search(r"case m_help:\s*if \(m_quakestyle\)\s*\{\s*M_QHelp_Draw \(\);", draw):
        errs.append("help draws Hexen II's pages in pure Quake")
    if "m_quakestyle = true;" not in body("static void M_QQuit_Draw (void)"):
        errs.append("the quit box over a menu loses the Quake style")
    if "M_QuakeChooseQuitMessage ();" not in body("void M_Menu_Quit_f (void)"):
        errs.append("the Quake quit message is never chosen")

    ch = body("void M_DrawCharacter (int cx, int line, int num)")
    if not re.search(r"if \(m_quakestyle\)\s*M_QuakeCharacter \(", ch):
        errs.append("menu text is not Quake's conchars in the Quake menus")
    box = body("void M_DrawTextBox (int x, int y, int width, int lines)")
    if "qpic_t\t*p = m_quakestyle ? MQ_CachePic (name) : NULL;" not in body("static qpic_t *M_BoxPic (const char *name)"):
        errs.append("M_BoxPic does not take Quake's box pieces in the Quake menus")
    if box.count('M_BoxPic ("gfx/box_') != 10 or "Draw_CachePic" in box:
        errs.append("the text box is not Quake's in the Quake menus")

    # The sounds: the macro is in force before the first menu sound.
    macro = menu.find("#define\tS_LocalSound(sample)\tM_LocalSound (sample)")
    first = menu.find('S_LocalSound ("raven/')
    if macro < 0 or first < macro:
        errs.append("menu sounds bypass M_LocalSound")
    if "(S_LocalSound) (sample);" not in body("static void M_LocalSound (const char *sample)"):
        errs.append("M_LocalSound does not reach the real S_LocalSound")

    qmain = body("static void M_QMain_Draw (void)") + body("static void M_QMain_Key (int key)")
    if "M_Menu_MultiPlayer_f" in qmain:
        errs.append("the Quake main menu offers Hexen II's multiplayer")
    if 'MQ_CachePicRows ("gfx/mainmenu.lmp", 20,' in qmain:
        errs.append("the Quake main menu draws the Multiplayer row")
    if "case QMAIN_MODS:\n\t\t\tM_Menu_Mods_f ();" not in qmain:
        errs.append("the Quake main menu has no way back to Hexen II")
    if "return M_QuakeMenus () ? M_QMain_MousePress () : M_MainHover (MAIN_FIRST_ROW) < 0;" not in \
            body("static qboolean M_MousePress (void)"):
        errs.append("a click on Quake's main menu picks a row by Hexen II's layout")
    sp = body("static void M_QSinglePlayer_Key (int key)")
    if "M_ConfirmAction (CONFIRM_NEWGAME);" not in sp or "M_Confirm (CONFIRM_NEWGAME," not in sp:
        errs.append("Quake's New Game is not Hexen II's (start.bsp, no skill menu)")

    # The console (#1227 follow-up): every glyph through Con_Char, which takes
    # Quake's conchars while pure Quake's menus are up.
    con = src["console"]
    con_char = re.search(r"static void Con_Char \(int x, int y, int num\)\s*\{(.*?)\n\}", con, re.S)
    if not con_char or not re.search(
            r"if \(con_quakechars\)\s*Draw_PicCharacter \(x, y, con_quakechars, MQ_GLYPH \(num & 511\)\);"
            r"\s*else\s*Draw_Character \(x, y, num\);", con_char.group(1)):
        errs.append("Con_Char does not draw Quake's conchars in pure Quake")
    if re.findall(r"\bDraw_(?:Character|String) \(", con) != ["Draw_Character ("]:
        errs.append("console text bypasses Con_Char")
    for sig in ("void Con_DrawNotify (void)", "void Con_DrawConsole (int lines)"):
        try:
            if "con_quakechars = M_QuakeConchars ();" not in function(con, sig):
                errs.append("%s does not look up the console's font" % sig)
        except ValueError as e:
            errs.append(str(e))
    if "return M_QuakeMenus () ? MQ_Conchars () : NULL;" not in body("qpic_t *M_QuakeConchars (void)"):
        errs.append("the console's font is not pure Quake's alone")

    # The Options page: each slider is on the row whose label it sets, with
    # the clamps the keys use.
    rows = re.search(r"static const qoption_t\s+qoptions\[\]\s*=\s*\{(.*?)\n\};", menu, re.S)
    labels = re.findall(r'\{ "([^"]*)",\s+(\w+|\(-?\d+\)|-?\d+) \}', rows.group(1)) if rows else []
    want_rows = {"QOPT_GAMMA": "Brightness", "QOPT_CONTRAST": "Contrast", "QOPT_MOUSESPEED": "Mouse Speed",
                 "QOPT_INVMOUSE": "Invert Mouse", "QOPT_SNDVOL": "Sound Volume", "QOPT_MUSICVOL": "Music Volume"}
    for name, label in want_rows.items():
        m = re.search(r"^#define\s+%s\s+(\d+)" % name, menu, re.M)
        if not m or int(m.group(1)) >= len(labels) or labels[int(m.group(1))] != (label, "QOPT_SETTING"):
            errs.append("%s is not the %s row" % (name, label))
    if sum(1 for _, opt in labels if opt == "QOPT_SETTING") != len(want_rows):
        errs.append("a settings row has no value")
    sl = re.search(r"static const menuslider_t\s+qopt_sliders\[\]\s*=\s*\{(.*?)\n\};", menu, re.S)
    sliders = re.findall(r'\{ (QOPT_\w+),\s+"(\w+)",\s+([\d.]+)f, ([\d.]+)f,\s+([\d.]+)f, ([\d.]+)f,\s+([\d.]+)f, NULL \}',
                         sl.group(1)) if sl else []
    adjust = body("static void M_QOptions_Adjust (int row, int dir)")
    want_sl = {"QOPT_GAMMA": "gamma", "QOPT_CONTRAST": "contrast", "QOPT_MOUSESPEED": "sensitivity",
               "QOPT_SNDVOL": "volume", "QOPT_MUSICVOL": "bgmvolume"}
    if {r[0]: r[1] for r in sliders} != want_sl:
        errs.append("the Quake Options sliders are not on their rows: %s" % [r[:2] for r in sliders])
    for row, cvar, v0, v1, lo, hi, step in sliders:
        case = re.search(r"case %s:\s*f = CLAMP \(([\d.]+)f, [^;]*?([\d.]+)f, ([\d.]+)f\);\s*"
                         r'Cvar_SetValue \("%s", f\);' % (row, cvar), adjust)
        if not case or (float(case.group(1)), float(case.group(2)), float(case.group(3))) != \
                (float(lo), float(step), float(hi)):
            errs.append("%s's slider and keys disagree on its range" % row)
    if not re.search(r"case m_options:\s+return M_QuakeMenus \(\) \? &qopt_sliderset : NULL;",
                     body("static const menusliderset_t *M_SliderSetForState (enum m_state_e state)")):
        errs.append("the Quake Options sliders do not take the mouse")
    if not re.search(r"case m_options:\s+return M_QuakeMenus \(\) \? QOPT_TOP : 92;",
                     body("static int M_OptionsFirstRow (enum m_state_e state)")):
        errs.append("a click on the Quake Options page picks a row by Hexen II's layout")

    # The quit prompt: its answers are a click target on one row.
    qa = body("static void M_QQuit_DrawAnswers (int y)")
    if "m_confirm_hint_inline = true;" not in qa or "m_confirm_hint_y = y;" not in qa:
        errs.append("Quake's quit answers are not a click target")
    if "M_QQuit_DrawAnswers (inline_answers ? 88 + 3 * 8 : 88 + 4 * 8);" not in body("static void M_QQuit_Draw (void)"):
        errs.append("Quake's quit answers are not drawn")
    if "m_confirm_hint_inline = false;" not in body(
            "static void M_Prompt_DrawAnswers (int x0, int x1, int y, const char *yes, const char *no)"):
        errs.append("Hexen II's prompts keep Quake's one-row answers")

    # The browser: the Quake modes are offered, from an imported id1.
    if "M_QuakeModesAvailable" in menu or '"(desktop)"' in menu:
        errs.append("the browser still shows the Quake modes as desktop-only")

    mq = src["mq"]
    if not re.search(r"if \(data && path_id != 0\)\s*\{\s*free \(data\);\s*return NULL;", mq):
        errs.append("menu_quake.c reads files from outside the Quake PAK")
    if "MQ_ArtPurged ();" not in src["rmisc"][src["rmisc"].index("void D_ClearOpenGLTextures"):]:
        errs.append("a map change's purge keeps the Quake menus' dead textures")
    sbar_init = src["sbar"][src["sbar"].index("void Sbar_Init(void)"):]
    if "MQ_ArtPurged ();" not in sbar_init[:sbar_init.index("if (draw_reinit)")]:
        errs.append("vid_restart and a game change keep the Quake menus' dead textures")
    if "${ENGINE_TOP}/hexen2/menu_quake.c" not in src["cmake"]:
        errs.append("menu_quake.c is not built into the client")
    return errs


def check(cc, src, td):
    errs = source_checks(src)
    if errs:
        return "\n".join(errs)
    try:
        switch = switch_source(src["menu"], src["mqh"])
    except ValueError as e:
        return str(e)
    return run_c(cc, switch, td, "switch") or run_c(cc, art_source(src["mq"]), td, "art")


MUTANTS = [
    ("pure Quake loses Quake's menus", "menu",
     '"quake-pure",\t"start",\tfalse,\tfalse,\ttrue }', '"quake-pure",\t"start",\tfalse,\tfalse,\tfalse }', 1),
    ("crossover gets Quake's menus", "menu",
     '"quake-cross",\t"e1m1",\t\ttrue,\tfalse,\tfalse }', '"quake-cross",\t"e1m1",\t\ttrue,\tfalse,\ttrue }', 1),
    ("reverse crossover gets Quake's menus", "menu",
     '"quake-player",\t"demo1",\tfalse,\ttrue,\tfalse }', '"quake-player",\t"demo1",\tfalse,\ttrue,\ttrue }', 1),
    ("Quake maps gets Quake's menus", "menu",
     '"quake-maps",\t"e1m1",\t\ttrue,\tfalse,\tfalse }', '"quake-maps",\t"e1m1",\t\ttrue,\tfalse,\ttrue }', 1),
    ("the switch ignores the flag", "menu",
     "return m && m->quakemenus && FS_QuakeMode ()", "return m && FS_QuakeMode ()", 1),
    ("the switch ignores the mount", "menu",
     "m->quakemenus && FS_QuakeMode () == FS_QuakeModeForGame (m->game) &&\n\t\tMQ_Ready ();",
     "m->quakemenus &&\n\t\tMQ_Ready ();", 1),
    ("the switch ignores missing art", "menu",
     "FS_QuakeMode () == FS_QuakeModeForGame (m->game) &&\n\t\tMQ_Ready ();",
     "FS_QuakeMode () == FS_QuakeModeForGame (m->game);", 1),
    ("Options' submenus draw as Quake's", "menu",
     "\tcase m_options:\n\tcase m_help:\n\tcase m_quit:\n\t\treturn M_QuakeMenus ();",
     "\tcase m_options:\n\tcase m_display:\n\tcase m_help:\n\tcase m_quit:\n\t\treturn M_QuakeMenus ();", 1),
    ("the quit box is Hexen II's", "menu",
     "\tcase m_help:\n\tcase m_quit:\n\t\treturn M_QuakeMenus ();", "\tcase m_help:\n\t\treturn M_QuakeMenus ();", 1),
    ("a question takes no screen's style", "menu",
     "\tif (state == m_confirm)\n\t\tstate = m_confirm_prevstate;\n", "", 1),
    ("Quake's menus play Hexen II's sounds", "menu",
     "\t\t\tif (!strcmp (sample, sounds[i][0]))", "\t\t\tif (0)", 1),
    ("menu sounds go straight to S_LocalSound", "menu",
     "#define\tS_LocalSound(sample)\tM_LocalSound (sample)\n", "", 1),
    ("Hexen II plays Quake's sounds", "menu",
     "\tif (M_QuakeMenus ())\n\t{\n\t\tfor (i = 0;", "\t{\n\t\tfor (i = 0;", 1),
    ("the coloured half is not swapped", "mqh",
     "(((num) & 255) ^ (((num) >> 1) & 128))", "((num) & 255)", 1),
    # the follow-ups: console font, Options sliders, quit click, the browser
    ("the console stays Hexen II's", "console",
     "\tif (con_quakechars)\n\t\tDraw_PicCharacter (x, y, con_quakechars, MQ_GLYPH (num & 511));\n\telse\n\t\t", "\t", 1),
    ("the console input line bypasses Con_Char", "console",
     "Con_Char ((i + 1)<<3, y, text[i]);", "Draw_Character ((i + 1)<<3, y, text[i]);", 1),
    ("the notify lines keep the last frame's font", "console",
     "\tcon_quakechars = M_QuakeConchars ();\n", "", 2),
    ("the console is Quake's in every Quake mode", "menu",
     "return M_QuakeMenus () ? MQ_Conchars () : NULL;", "return MQ_Conchars ();", 1),
    ("Brightness's slider sets Contrast", "menu",
     '\t{ QOPT_GAMMA,\t\t"gamma",', '\t{ QOPT_CONTRAST,\t"gamma",', 1),
    ("Mouse Speed's slider is wider than its keys", "menu",
     '{ QOPT_MOUSESPEED,\t"sensitivity",\t1.0f, 11.0f,\t1.0f, 11.0f,',
     '{ QOPT_MOUSESPEED,\t"sensitivity",\t1.0f, 11.0f,\t1.0f, 20.0f,', 1),
    ("a row moves off its slider", "menu",
     "#define\tQOPT_SNDVOL\t9", "#define\tQOPT_SNDVOL\t8", 1),
    ("the Quake Options sliders ignore the mouse", "menu",
     "case m_options:\t\treturn M_QuakeMenus () ? &qopt_sliderset : NULL;", "case m_options:\t\treturn NULL;", 1),
    ("a click on the Quake Options page uses Hexen II's rows", "menu",
     "case m_options:\t\treturn M_QuakeMenus () ? QOPT_TOP : 92;", "case m_options:\t\treturn 92;", 1),
    ("Quake's quit answers take no click", "menu",
     "\tm_confirm_hint_inline = true;\n", "", 1),
    ("Hexen II's prompts keep the one-row answers", "menu",
     "\tm_confirm_hint_inline = false;\n", "", 1),
    ("M_Draw leaves the style on", "menu", "\tM_TextBg_End ();\n\tm_quakestyle = false;\n", "\tM_TextBg_End ();\n", 1),
    ("M_Draw never sets the style", "menu",
     "\tm_quakestyle = M_QuakeStyleState (m_state);\n", "", 1),
    ("the Quake main menu is not drawn", "menu",
     "\tif (m_quakestyle)\n\t{\n\t\tM_QMain_Draw ();\n\t\treturn;\n\t}\n", "", 1),
    ("Quake's Load is Hexen II's", "menu",
     '\t\tM_QLoadSave_Draw ("gfx/p_load.lmp");\n', '\t\tM_QLoadSave_Draw ("gfx/p_save.lmp");\n', 1),
    ("the Quake options keys are Hexen II's", "menu",
     "\tif (M_QuakeMenus ())\n\t{\n\t\tM_QOptions_Key (k);\n\t\treturn;\n\t}\n", "", 1),
    ("help keys count Hexen II's pages", "menu",
     "\tif (M_QuakeMenus ())\n\t{\n\t\tM_QHelp_Key (key);\n\t\treturn;\n\t}\n", "", 1),
    ("Escape is the Quake main menu's own", "menu",
     "if (key != K_ESCAPE && M_QuakeMenus ())", "if (M_QuakeMenus ())", 1),
    ("the text box is Hexen II's", "menu",
     "\tqpic_t\t*p = m_quakestyle ? MQ_CachePic (name) : NULL;", "\tqpic_t\t*p = NULL;", 1),
    ("the Quake main menu shows Multiplayer", "menu",
     'MQ_CachePicRows ("gfx/mainmenu.lmp", 40, 20)', 'MQ_CachePicRows ("gfx/mainmenu.lmp", 20, 20)', 1),
    ("Mods is gone from the Quake main menu", "menu",
     "\t\tcase QMAIN_MODS:\n\t\t\tM_Menu_Mods_f ();\n", "\t\tcase QMAIN_MODS:\n", 1),
    ("a click on Quake's main menu uses Hexen II's rows", "menu",
     "return M_QuakeMenus () ? M_QMain_MousePress () : M_MainHover (MAIN_FIRST_ROW) < 0;",
     "return M_MainHover (MAIN_FIRST_ROW) < 0;", 1),
    ("Hexen II's backdrop behind Quake's menus", "menu",
     "\t\t\tif (!M_QuakeBackdrop ())\n\t\t\t\tDraw_MenuBackdrop ();", "\t\t\tDraw_MenuBackdrop ();", 1),
    ("menu text stays Hexen II's", "menu",
     "\tif (m_quakestyle)\n\t\tM_QuakeCharacter (cx + M_CenterOfs(), line, num);\n\telse\n\t\t", "\t", 1),
    # menu_quake.c
    ("Hexen II's art is drawn as Quake's", "mq",
     "\tif (data && path_id != 0)\n", "\tif (0)\n", 1),
    ("a new mount keeps the old art", "mq",
     "\tif (mq_generation != FS_QuakeGeneration ())", "\tif (0)", 1),
    ("a purge keeps the art", "mq", "\t\tfree (mq_pics[i].pic);\n\tmq_numpics = 0;\n", "\t\tfree (mq_pics[i].pic);\n", 1),
    ("a band starts a row late", "mq",
     "memcpy (rows->data, src->data + top * src->width,", "memcpy (rows->data, src->data + (top + 1) * src->width,", 1),
    ("a band runs past the picture", "mq",
     "\t\telse if (top + height > src->height)\n\t\t\theight = src->height - top;\n", "", 1),
    ("a missing picture is looked for every frame", "mq",
     "\tif (mq_numpics == MQ_MAXPICS)\n\t\treturn NULL;\n\te = &mq_pics[mq_numpics++];",
     "\tif (!src || mq_numpics == MQ_MAXPICS)\n\t\treturn NULL;\n\te = &mq_pics[mq_numpics++];", 1),
    ("conchars' 0 is drawn", "mq",
     "mq_charsrc[j] = wad[pos + j] ? wad[pos + j] : 255;", "mq_charsrc[j] = wad[pos + j];", 1),
    ("the big text is not doubled", "mq",
     "glyph[(y >> 1) * 128 + (x >> 1)]", "glyph[y * 128 + x]", 1),
    ("the palette is read from Hexen II", "mq",
     '\tpal = MQ_LoadQuakeFile ("gfx/quakepal.lmp");',
     '\t{ unsigned int id; pal = FS_LoadMallocFile ("gfx/quakepal.lmp", &id); }', 1),
    # the hooks
    ("the map-change purge keeps the art", "rmisc", "\tMQ_ArtPurged ();\n", "", 1),
    ("Sbar_Init keeps the art", "sbar", "\tMQ_ArtPurged ();", "", 1),
    ("menu_quake.c is not built", "cmake", "    ${ENGINE_TOP}/hexen2/menu_quake.c\n", "", 1),
]


def apply(srcs, which, old, new, count):
    if srcs[which].count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d"
                         % (old[:60], srcs[which].count(old), count))
    out = dict(srcs)
    out[which] = srcs[which].replace(old, new)
    return out


def main():
    cc = os.environ.get("CC", "cc")
    srcs = {k: p.read_text() for k, p in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL:\n" + err)
        missed = []
        for name, which, old, new, count in MUTANTS:
            if not check(cc, apply(srcs, which, old, new, count), td):
                missed.append(name)
        if missed:
            sys.exit("FAIL: mutants not caught: " + "; ".join(missed))
    print("PASS pure Quake has Quake's menus, the other modes Hexen II's (#1227): %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()

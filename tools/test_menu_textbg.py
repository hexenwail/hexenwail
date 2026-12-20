#!/usr/bin/env python3
"""The dark backdrop behind the menus' small text (scr_menubg, scr_menubgstyle 3; #769).

The menus' 8x8 text (M_Print, M_PrintWhite, every M_DrawCharacter) used to sit
straight on the world, hard to read over a bright or busy view.  menu.c now
records where that text lands during M_Draw's dispatch and, the next frame,
lays black at 0.7 * scr_menubgalpha under it before the menu draws anything:
one strip per block of rows (scr_menubg), or, with scr_menubgstyle 3 (Panel,
the default), one panel bounding all of them instead.  What can go wrong, and
is checked here:

  * double-dark seams: two rectangles overlapping where rows meet.  The rows
    are padded and merged top to bottom into blocks, so no two rectangles a
    frame draws may share a pixel;
  * patchy rows: a label and its value on one row getting two strips, or rows
    of one panel getting different widths.  One block is one rectangle;
  * text left uncovered: every recorded glyph must lie inside a rectangle;
  * backdrops where there should be none: text inside an M_DrawTextBox box,
    text printed outside M_Draw (centerprint calls M_Print), a frame whose
    record is for another menu, spaces, scr_menubg 0, scr_menubgalpha 0;
  * the quit screen's nested M_Draw mixing its record with the outer one's;
  * the Panel style: one rectangle around every block, drawn whatever
    scr_menubg says, never stacked on strips; out-of-range styles clamp;
  * strips on top of what M_Draw's background already dimmed (Dark's whole
    screen, Raven + Box's box): they are cut out of that area, so no text
    sits on a double-dark block;
  * Display presets switching the backdrop off (they used to write
    scr_menubgstyle 0), the Backdrop Dim slider hidden while strips still
    use it, and the backdrop rows hidden on the software renderer.

Part one compiles the engine's own M_TextBg_* functions, M_DrawCharacter,
M_Print and M_PrintWhite out of menu.c against recording stubs and drives
them through menu-shaped frames, plus a seeded fuzz of random layouts for the
coverage and no-overlap properties.  Then it re-runs the same harness on
mutated copies of that code, each a plausible regression, and requires every
one to fail.

Part two reads the source for the wiring the harness cannot reach: the glyph
hook in M_DrawCharacter, the box hook at the end of M_DrawTextBox, Begin and
End around M_Draw's dispatch, the cvar's registration and its Options row.
"""
import os
import re
import subprocess
import sys
import tempfile

from test_multiplayer_transparency import ROOT, function

MENU = "engine/hexen2/menu.c"

PRELUDE = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define CLAMP(lo, v, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define q_min(a, b) (((a) < (b)) ? (a) : (b))
#define q_max(a, b) (((a) > (b)) ? (a) : (b))
#define CVAR_ARCHIVE 1
typedef struct { const char *name; const char *string; int flags; float value; int integer; } cvar_t;
static cvar_t scr_menubgalpha = { "scr_menubgalpha", "1", 1, 1.0f, 1 };
static cvar_t scr_menubgstyle = { "scr_menubgstyle", "1", 1, 1.0f, 1 };
static qboolean m_canvas_active;
static int M_CenterOfs (void) { return m_canvas_active ? 0 : 160; }

/* What reached the screen, recorded instead of drawn. */
typedef struct { int x, y, w, h; float a; } fill_t;
static fill_t fills[512];
static int nfills;
static void Draw_FillAlpha (int x, int y, int w, int h, float r, float g, float b, float a)
{
    assert (r == 0.0f && g == 0.0f && b == 0.0f);
    assert (nfills < 512);
    fills[nfills].x = x; fills[nfills].y = y; fills[nfills].w = w; fills[nfills].h = h;
    fills[nfills].a = a;
    nfills++;
}
typedef struct { int x, y; } glyph_t;
static glyph_t glyphs[4096];
static int nglyphs;
static void Draw_Character (int x, int y, unsigned int num)
{
    (void)num;
    glyphs[nglyphs].x = x; glyphs[nglyphs].y = y;
    nglyphs++;
}
/* The Quake menus' font (#1227): drawn like any glyph here. */
typedef struct qpic_s qpic_t;
static qpic_t *MQ_Conchars (void) { return NULL; }
static void Draw_PicCharacter (int x, int y, qpic_t *charset, unsigned int num)
{
    (void)charset;
    Draw_Character (x, y, num);
}
"""

TEST = r"""
enum { m_none, m_main, m_options, m_graphics, m_quit };

/* One frame of M_Draw: the dispatch level opens, the menu prints, it closes. */
static void begin (int state) { nfills = 0; nglyphs = 0; m_canvas_active = true; M_TextBg_Begin (state); }
static void end (void) { M_TextBg_End (); m_canvas_active = false; }

static int overlaps (const fill_t *a, const fill_t *b)
{
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}
static void no_overlap (void)
{
    int i, j;
    for (i = 0; i < nfills; i++)
    {
        assert (fills[i].w > 0 && fills[i].h > 0);
        for (j = i + 1; j < nfills; j++)
            if (overlaps (&fills[i], &fills[j]))
            {
                printf ("overlap: %d,%d %dx%d and %d,%d %dx%d\n", fills[i].x, fills[i].y, fills[i].w,
                        fills[i].h, fills[j].x, fills[j].y, fills[j].w, fills[j].h);
                assert (!"two backdrop rectangles overlap: a double-dark seam");
            }
    }
}
static int covered (int x, int y)
{
    int i, n = 0;
    for (i = 0; i < nfills; i++)
        if (x >= fills[i].x && x + 8 <= fills[i].x + fills[i].w &&
            y >= fills[i].y && y + 8 <= fills[i].y + fills[i].h)
            n++;
    return n;
}

static void options_menu (void)
{
    M_Print (76, 92, "Key Setup");
    M_Print (76, 100, "Display");
    M_Print (76, 108, "Sound");
    M_PrintWhite (220, 108, "on");
    M_DrawCharacter (64, 100, 12);	/* the spinning cursor */
}

static void test_options (void)
{
    /* First frame of a menu: nothing recorded for it yet, nothing drawn. */
    begin (m_options); options_menu (); end ();
    assert (nfills == 0);
    /* From then on: one block for the three rows, 8 wide either side of the
     * text and 4 above and below, at 0.7. */
    begin (m_options); options_menu (); end ();
    assert (nfills == 1);
    assert (fills[0].x == 64 - 8 && fills[0].y == 92 - 4);
    assert (fills[0].x + fills[0].w == 220 + 16 + 8);
    assert (fills[0].y + fills[0].h == 108 + 8 + 4);
    assert (fills[0].a > 0.6999f && fills[0].a < 0.7001f);
    /* scr_menubgalpha scales it, as it scales the fade behind the menu. */
    scr_menubgalpha.value = 0.4f;
    begin (m_options); options_menu (); end ();
    assert (nfills == 1 && fills[0].a > 0.2799f && fills[0].a < 0.2801f);
    scr_menubgalpha.value = 0.0f;
    begin (m_options); options_menu (); end ();
    assert (nfills == 0);
    scr_menubgalpha.value = 1.0f;
    /* scr_menubg 0 is off. */
    scr_menubg.integer = 0;
    begin (m_options); options_menu (); end ();
    assert (nfills == 0);
    scr_menubg.integer = 1;
}

static void test_rows (void)
{
    /* A label and its value on one row: one strip, not two. */
    begin (m_graphics); M_Print (76, 92, "HUD Scale :"); M_PrintWhite (220, 92, "Auto"); end ();
    begin (m_graphics); M_Print (76, 92, "HUD Scale :"); M_PrintWhite (220, 92, "Auto"); end ();
    assert (nfills == 1 && fills[0].h == 16);
    /* A header, then the list 20 units further down (Graphics: "Misc / HUD"
     * at 72, rows from 92).  More than 8 between padded rows keeps two
     * panels, and they do not touch. */
    begin (m_graphics); M_PrintWhite (96, 72, "Misc / HUD"); M_Print (76, 92, "A"); M_Print (76, 100, "B"); end ();
    begin (m_graphics); M_PrintWhite (96, 72, "Misc / HUD"); M_Print (76, 92, "A"); M_Print (76, 100, "B"); end ();
    assert (nfills == 2);
    no_overlap ();
    /* Rows 16 apart touch and merge: one panel, no seam. */
    begin (m_graphics); M_Print (76, 92, "A"); M_Print (76, 108, "B"); end ();
    begin (m_graphics); M_Print (76, 92, "A"); M_Print (76, 108, "B"); end ();
    assert (nfills == 1);
    /* Rows printed bottom up merge the same way. */
    begin (m_graphics); M_Print (76, 108, "B"); M_Print (200, 100, "x"); M_Print (76, 92, "A"); end ();
    begin (m_graphics); M_Print (76, 108, "B"); M_Print (200, 100, "x"); M_Print (76, 92, "A"); end ();
    assert (nfills == 1);
    /* Spaces are not text: a blank string draws nothing, padding does not
     * widen a row. */
    begin (m_graphics); M_Print (76, 92, "    "); M_Print (76, 120, "  B  "); end ();
    begin (m_graphics); M_Print (76, 92, "    "); M_Print (76, 120, "  B  "); end ();
    assert (nfills == 1 && fills[0].x == 76 + 16 - 8 && fills[0].w == 8 + 16 && fills[0].y == 116);
    /* \1..\4 charset switches are not glyphs. */
    begin (m_graphics); M_Print (76, 92, "\\1AB"); end ();
    begin (m_graphics); M_Print (76, 92, "\\1AB"); end ();
    assert (nfills == 1 && fills[0].w == 16 + 16);
}

static void test_menu_changes (void)
{
    /* Last frame drew another menu: its layout is not this one's. */
    begin (m_options); options_menu (); end ();
    begin (m_graphics); M_Print (0, 0, "X"); end ();
    assert (nfills == 0);
    begin (m_options); end ();
    assert (nfills == 0);
}

static void test_outside_m_draw (void)
{
    /* Centerprint prints with M_Print outside M_Draw: never recorded. */
    begin (m_options); end ();
    M_Print (40, 40, "centerprint");
    m_canvas_active = true;
    M_Print (40, 40, "centerprint");
    m_canvas_active = false;
    begin (m_options); end ();
    assert (nfills == 0);
    /* Nor text drawn inside the dispatch but outside the menu canvas
     * (M_Help_Draw's CANVAS_DEFAULT): its coordinates are another canvas's. */
    begin (m_options); m_canvas_active = false; M_Print (40, 40, "help"); m_canvas_active = true; end ();
    begin (m_options); end ();
    assert (nfills == 0);
}

static void test_text_box (void)
{
    /* A box's text has the box behind it; text outside the box does not. */
    begin (m_main);
    M_TextBg_Box (100, 50, 100 + 16 + 64, 50 + 16 + 16);
    M_Print (108, 58, "in box");
    M_Print (108, 120, "outside");
    end ();
    begin (m_main); end ();
    assert (nfills == 1 && fills[0].y == 116);
    /* Boxes are per frame: last frame's box does not hide this frame's text. */
    begin (m_main); M_Print (108, 58, "in box"); end ();
    begin (m_main); end ();
    assert (nfills == 1 && fills[0].y == 54);
}

static void test_nested (void)
{
    /* The quit screen: M_Draw draws the menu under it at a second level, then
     * prints its own text in a box.  Each level keeps its own record. */
    int pass;
    for (pass = 0; pass < 2; pass++)
    {
        begin (m_quit);
        assert (nfills == 0);	/* the quit text is all in its box */
        M_TextBg_Begin (m_options);
        if (pass)
            assert (nfills == 1 && fills[0].y == 92 - 4);
        options_menu ();
        M_TextBg_End ();
        M_TextBg_Box (0, 0, 320, 200);
        M_Print (40, 12, "Hexenwail");
        end ();
    }
    /* Leaving the quit screen: the options menu at level 0 has no record
     * there yet (level 0 held m_quit), so one bare frame, then its panel. */
    begin (m_options); options_menu (); end ();
    assert (nfills == 0);
    begin (m_options); options_menu (); end ();
    assert (nfills == 1);
}

static void graphics_menu (void)
{
    M_PrintWhite (96, 72, "Misc / HUD");
    M_Print (76, 92, "Message Backdrop:");
    M_PrintWhite (220, 92, "Menu Box");
    M_Print (76, 100, "A");
    M_Print (40, 140, "a centred row note");
}

static void test_panel (void)
{
    int i;
    /* Strips first: the header, the list and the note are three blocks. */
    begin (m_graphics); graphics_menu (); end ();
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills == 3);
    /* Panel: one rectangle bounding all three, never stacked on strips. */
    scr_menubgstyle.integer = 3;
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills == 1);
    assert (fills[0].x == 40 - 8 && fills[0].y == 72 - 4);
    assert (fills[0].x + fills[0].w == 220 + 64 + 8 && fills[0].y + fills[0].h == 140 + 8 + 4);
    assert (fills[0].a > 0.6999f && fills[0].a < 0.7001f);
    for (i = 0; i < nglyphs; i++)
        assert (covered (glyphs[i].x, glyphs[i].y) == 1);
    /* The panel is the style's, not scr_menubg's. */
    scr_menubg.integer = 0;
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills == 1);
    /* ...but scr_menubgalpha 0 turns it off like every other backdrop. */
    scr_menubgalpha.value = 0.0f;
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills == 0);
    scr_menubgalpha.value = 1.0f;
    /* Other styles: strips, and only with scr_menubg on. */
    for (i = -2; i < 9; i++)
    {
        int want_panel = (i == 3);
        scr_menubgstyle.integer = i;
        scr_menubg.integer = 0;
        begin (m_graphics); graphics_menu (); end ();
        assert (nfills == want_panel);
        scr_menubg.integer = 1;
        begin (m_graphics); graphics_menu (); end ();
        assert (nfills == (want_panel ? 1 : 3));
    }
    /* Out-of-range styles clamp to the ends, as Ironwail's do. */
    scr_menubgstyle.integer = -5; assert (M_MenuBgStyle () == MENUBG_STYLE_OFF);
    scr_menubgstyle.integer = 99; assert (M_MenuBgStyle () == MENUBG_STYLE_DARK);
    scr_menubgstyle.integer = 3; assert (M_MenuBgStyle () == MENUBG_STYLE_PANEL);
    assert (MENUBG_STYLE_OFF == 0 && MENUBG_STYLE_RAVEN == 1 && MENUBG_STYLE_RAVENBOX == 2 &&
            MENUBG_STYLE_PANEL == 3 && MENUBG_STYLE_DARK == 4 && MENUBG_STYLE_COUNT == 5);
    scr_menubgstyle.integer = 1;
}

/* Is pixel (x, y) under exactly one backdrop: one fill, or the dimmed area? */
static int px_cover (int x, int y, int dx0, int dy0, int dx1, int dy1, int dimmed)
{
    int i, n = 0;
    for (i = 0; i < nfills; i++)
        if (x >= fills[i].x && x < fills[i].x + fills[i].w && y >= fills[i].y && y < fills[i].y + fills[i].h)
            n++;
    if (dimmed && x >= dx0 && x < dx1 && y >= dy0 && y < dy1)
        n++;
    return n;
}

static void test_dimmed (void)
{
    int i;
    /* Raven + Box: the 0.5 box over 32..288 x 80..168 was drawn this frame.
     * A block straddling it is cut into pieces around it. */
    begin (m_graphics); graphics_menu (); end ();
    M_TextBg_Dimmed (32, 80, 288, 168);
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills > 0);
    no_overlap ();
    for (i = 0; i < nfills; i++)
    {
        fill_t box = { 32, 80, 256, 88, 0 };
        assert (!overlaps (&fills[i], &box));
    }
    for (i = 0; i < nglyphs; i++)
    {
        int x = glyphs[i].x, y = glyphs[i].y, u, v;
        for (v = 0; v < 8; v++)
            for (u = 0; u < 8; u++)
                assert (px_cover (x + u, y + v, 32, 80, 288, 168, 1) == 1);
    }
    /* Dark: everything dimmed, no strips at all. */
    M_TextBg_Dimmed (-0x7fff, -0x7fff, 0x7fff, 0x7fff);
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills == 0);
    /* Live preview skips the fade: nothing dimmed, the strips come back. */
    M_TextBg_ClearDimmed ();
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills == 3);
    /* A dimmed area clear of the text changes nothing. */
    M_TextBg_Dimmed (0, 190, 320, 200);
    begin (m_graphics); graphics_menu (); end ();
    assert (nfills == 3);
    M_TextBg_ClearDimmed ();
}

static void test_fuzz (void)
{
    /* Random layouts on random rows: every glyph covered exactly once, and no
     * two rectangles overlapping. */
    int round, i;
    unsigned seed = 769;
    for (round = 0; round < 3000; round++)
    {
        int n = 1 + (int)((seed = seed * 1103515245u + 12345u) >> 16) % 24;
        int xs[24], ys[24], ls[24];
        char buf[48];
        for (i = 0; i < n; i++)
        {
            seed = seed * 1103515245u + 12345u;
            xs[i] = (int)((seed >> 8) % 280);
            seed = seed * 1103515245u + 12345u;
            ys[i] = (round & 1) ? 60 + 8 * (int)((seed >> 8) % 20) : (int)((seed >> 8) % 200);
            seed = seed * 1103515245u + 12345u;
            ls[i] = 1 + (int)((seed >> 8) % 30);
        }
        for (int frame = 0; frame < 2; frame++)
        {
            begin (m_options);
            for (i = 0; i < n; i++)
            {
                memset (buf, 'x', ls[i]); buf[ls[i]] = 0;
                M_Print (xs[i], ys[i], buf);
            }
            end ();
        }
        no_overlap ();
        for (i = 0; i < nglyphs; i++)
            assert (covered (glyphs[i].x, glyphs[i].y) == 1);
        assert (nfills >= 1);
        /* The same layout over a random dimmed area: strips and that area
         * together cover each glyph pixel exactly once. */
        {
            int dx0, dy0, dx1, dy1, k;
            seed = seed * 1103515245u + 12345u; dx0 = (int)((seed >> 8) % 300) - 10;
            seed = seed * 1103515245u + 12345u; dy0 = (int)((seed >> 8) % 210) - 10;
            seed = seed * 1103515245u + 12345u; dx1 = dx0 + 1 + (int)((seed >> 8) % 200);
            seed = seed * 1103515245u + 12345u; dy1 = dy0 + 1 + (int)((seed >> 8) % 120);
            M_TextBg_Dimmed (dx0, dy0, dx1, dy1);
            begin (m_options);
            for (k = 0; k < n; k++)
            {
                memset (buf, 'x', ls[k]); buf[ls[k]] = 0;
                M_Print (xs[k], ys[k], buf);
            }
            end ();
            M_TextBg_ClearDimmed ();
            no_overlap ();
            for (i = 0; i < nglyphs; i++)
            {
                int cx[5] = { 0, 7, 0, 7, 3 }, cy[5] = { 0, 0, 7, 7, 4 };
                for (k = 0; k < 5; k++)
                    assert (px_cover (glyphs[i].x + cx[k], glyphs[i].y + cy[k], dx0, dy0, dx1, dy1, 1) == 1);
            }
        }
        /* The same layout as a panel: one rectangle covering every glyph. */
        scr_menubgstyle.integer = 3;
        begin (m_options); end ();
        assert (nfills == 1);
        for (i = 0; i < nglyphs; i++)
            assert (covered (glyphs[i].x, glyphs[i].y) == 1);
        scr_menubgstyle.integer = 1;
        begin (m_options); end ();	/* that frame recorded nothing: re-prime */
    }
}

static void test_row_notes (void)
{
    const char *notes[] = { NULL, "Short", "Dark is Ironwail's, Raven the original", NULL };
    int style, i;
    fill_t initial = {0};

    scr_menubg.integer = 1;
    scr_menubgalpha.value = 1;
    M_TextBg_ClearDimmed ();
    for (style = 1; style <= MENUBG_STYLE_PANEL; style += 2)
    {
        scr_menubgstyle.integer = style;
        begin (m_options); options_menu (); M_DrawRowNote (116, NULL); end ();
        for (i = 0; i < 4; i++)
        {
            begin (m_options); options_menu (); M_DrawRowNote (116, notes[i]); end ();
            assert (nfills == 1);
            if (!i)
                initial = fills[0];
            assert (fills[0].x == initial.x && fills[0].y == initial.y &&
                    fills[0].w == initial.w && fills[0].h == initial.h);
            assert (covered (8, 116) && covered (304, 116));
        }
    }
}

int main (void)
{
    scr_menubg.integer = 1;
    test_options ();
    test_rows ();
    test_menu_changes ();
    test_outside_m_draw ();
    test_text_box ();
    test_nested ();
    test_panel ();
    test_dimmed ();
    test_fuzz ();
    test_row_notes ();
    puts ("ok");
    return 0;
}
"""

# Plausible regressions, each of which the harness must reject.
MUTANTS = [
    ("merge only overlapping strips, not touching ones",
     "if (b && t.y0 <= b->y1)", "if (b && t.y0 < b->y1)"),
    ("never merge rows into blocks",
     "if (b && t.y0 <= b->y1)", "if (0)"),
    ("block keeps its first row's width",
     "if (t.x1 > b->x1) b->x1 = t.x1;", ";"),
    ("rows left unsorted",
     "sorted[j - 1].y0 > t.y0", "0"),
    ("no vertical padding",
     "t.y0 = sorted[i].y0 - MENUBG_PADY;", "t.y0 = sorted[i].y0;"),
    ("text in a text box gets a backdrop too",
     "y + 8 <= r->y1)\n\t\t\treturn;", "y + 8 <= r->y1)\n\t\t\t;"),
    ("another menu's record is drawn",
     "&& last->state == state)", ")"),
    ("scr_menubgalpha ignored",
     "MENUBG_ALPHA * CLAMP(0.0f, scr_menubgalpha.value, 1.0f)", "MENUBG_ALPHA"),
    ("strips at the old 0.5",
     "#define\tMENUBG_ALPHA\t0.70f", "#define\tMENUBG_ALPHA\t0.50f"),
    ("panel draws the blocks instead of their bounding box",
     "if (panel && n > 1)", "if (0)"),
    ("panel bound misses a side",
     "if (blocks[i].y1 > blocks[0].y1) blocks[0].y1 = blocks[i].y1;", ";"),
    ("panel gated by scr_menubg",
     "if ((panel || scr_menubg.integer) &&", "if (scr_menubg.integer &&"),
    ("panel stacked on the strips",
     "\t\t\tn = 1;\n", "\t\t\tn = n;\n"),
    ("styles above the last do not clamp",
     "return MENUBG_STYLE_COUNT - 1;", "return style;"),
    ("negative styles do not clamp",
     "return MENUBG_STYLE_OFF;", "return style;"),
    ("strips drawn over the dimmed area",
     "if (!menubg_dimmed || d->x0", "if (1 || d->x0"),
    ("band below the dimmed area dropped",
     "M_TextBg_FillRect (b->x0, y1, b->x1, b->y1);", ";"),
    ("piece right of the dimmed area dropped",
     "M_TextBg_FillRect (q_max (b->x0, d->x1), y0, b->x1, y1);", ";"),
    ("side pieces span the whole block height",
     "M_TextBg_FillRect (b->x0, y0, q_min (b->x1, d->x0), y1);",
     "M_TextBg_FillRect (b->x0, b->y0, q_min (b->x1, d->x0), b->y1);"),
    ("dimmed area never cleared",
     "\tmenubg_dimmed = false;", "\t;"),
    ("nested level records into the outer one",
     "return &menubg_cur[menubg_level];", "return &menubg_cur[0];"),
    ("recorded outside the menu canvas",
     "|| !m_canvas_active)", ")"),
    ("spaces recorded",
     "if ((num & 127) != ' ')", "if (1)"),
    ("one record shared by both levels",
     "menubg_last[menubg_level] = menubg_cur[menubg_level];",
     "menubg_last[0] = menubg_cur[menubg_level];"),
    ("record never reset",
     "menubg_cur[menubg_level].nrects = 0;", ";"),
]


def code():
    menu = (ROOT / MENU).read_text()
    start = menu.index("static cvar_t\tscr_menubg =")
    block = menu[start:menu.index("\n/*\n================\nM_DrawCharacter", start)]
    # M_QuakeGlyph, inside the block, is menu_quake.h's MQ_GLYPH
    glyph = re.search(r"^#define\s+MQ_GLYPH\(num\).*$",
                      (ROOT / "engine/hexen2/menu_quake.h").read_text(), re.M)
    assert glyph, "menu_quake.h has no MQ_GLYPH"
    return "\n".join([
        glyph.group(0),
        block,
        function(MENU, "void M_DrawCharacter (int cx, int line, int num)"),
        function(MENU, "void M_Print (int cx, int cy, const char *str)"),
        function(MENU, "void M_PrintWhite (int cx, int cy, const char *str)"),
        menu[menu.index("#define\tM_ROWNOTE_MAX"):menu.index("static void M_Display_Draw (void)\n{")],
    ])


def run(src, tmp, name):
    c = os.path.join(tmp, name + ".c")
    exe = os.path.join(tmp, name)
    with open(c, "w") as fh:
        fh.write(PRELUDE + src + TEST)
    cc = subprocess.run(["cc", "-std=gnu99", "-O1", "-Wall", "-Werror", "-Wno-unused-function",
                         "-o", exe, c], capture_output=True, text=True)
    if cc.returncode:
        return "compile", cc.stderr
    r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    return ("ok" if r.returncode == 0 and r.stdout.strip() == "ok" else "fail"), r.stdout + r.stderr


def check_wiring():
    menu = (ROOT / MENU).read_text()
    box = function(MENU, "void M_DrawTextBox (int x, int y, int width, int lines)")
    assert box.rstrip().endswith("M_TextBg_Box (x + M_CenterOfs(), y, cx + 8 + M_CenterOfs(), cy + 16);\n}"), \
        "M_DrawTextBox must record the box it drew, last, so the text after it is excluded"
    draw = function(MENU, "void M_Draw (void)\n{")
    begin = draw.index("M_TextBg_Begin ((int)m_state);")
    assert draw.rindex("GL_SetCanvas (CANVAS_MENU);\n\tm_canvas_active = true;\n", 0, begin) \
        == begin - len("GL_SetCanvas (CANVAS_MENU);\n\tm_canvas_active = true;\n\t"), \
        "the backdrop is drawn in the menu canvas, right before the dispatch"
    switch = draw.index("switch (m_state)", begin)
    end = draw.index("M_TextBg_End ();", switch)
    assert draw.count("M_TextBg_Begin") == 1 and draw.count("M_TextBg_End") == 1
    assert "menu_mouse_moved = false;" in draw[end:], "M_TextBg_End closes the dispatch, before the tail"
    assert 'static cvar_t\tscr_menubg = {"scr_menubg", "1", CVAR_ARCHIVE};' in menu
    assert "Cvar_RegisterVariable (&scr_menubg);" in menu
    assert re.search(r'case GFX_MENUTEXTBG:\s*Cvar_SetValue \("scr_menubg", !scr_menubg\.integer\);', menu), \
        "the Graphics row toggles scr_menubg"
    # The style switch in M_Draw: no world dim for Off and Panel, Ironwail's
    # black fade for Dark, the box for Raven + Box only.
    assert ("else if (M_MenuBgStyle () != MENUBG_STYLE_OFF\n\t\t\t && M_MenuBgStyle () != MENUBG_STYLE_PANEL)"
            in draw), "M_Draw dims the world for every style but Off and Panel"
    dark = draw.index("if (M_MenuBgStyle () == MENUBG_STYLE_DARK)")
    assert re.match(r"if \(M_MenuBgStyle \(\) == MENUBG_STYLE_DARK\)\s*\{\s*Draw_FillAlpha \(0, 0, vid\.width, vid\.height,"
                    r"\s*0\.0f, 0\.0f, 0\.0f,\s*MENUBG_ALPHA \* CLAMP\(0\.0f, scr_menubgalpha\.value, 1\.0f\)\);"
                    r"\s*M_TextBg_Dimmed \(-0x7fff, -0x7fff, 0x7fff, 0x7fff\);\s*\}"
                    r"\s*else\s*Draw_FadeScreen \(\);", draw[dark:]), \
        "Dark is a full-screen black fill at 0.7 * scr_menubgalpha that marks everything dimmed; Raven keeps Draw_FadeScreen"
    assert re.search(r"Draw_FillAlpha \(bg_x0, bg_y0,[^;]*;\s*M_TextBg_Dimmed \(bg_x0, bg_y0, bg_x1, bg_y1\);", draw), \
        "Raven + Box marks its box dimmed right after drawing it"
    assert re.search(r"if \(!m_recursiveDraw\)\s*\{\s*scr_copyeverything = 1;\s*M_TextBg_ClearDimmed \(\);", draw), \
        "each frame's background starts with nothing dimmed (not the nested quit-screen draw)"
    assert draw.count("M_TextBg_Dimmed") == 2 and draw.count("M_TextBg_ClearDimmed") == 1
    # Neither the GL settings nor the software preset may change the backdrop.
    adjust_d = function(MENU, "static void M_Display_AdjustSliders (int dir)\n{")
    preset = menu[menu.index("static display_setting_t display_settings"):menu.index("static float M_Display_Contrast")]
    preset += adjust_d[adjust_d.index("case DISP_PRESET:"):adjust_d.index("case DISP_GAMMA:")]
    assert "scr_menubgstyle" not in preset and "scr_menubg\"" not in preset, \
        "a Display preset writes the menu backdrop"
    # The Backdrop Dim slider hides only when nothing it scales is drawn.
    skip = function(MENU, "static qboolean M_Display_IsSkip (int cursor)\n{")
    assert ("if (cursor == DISP_MENUFADEALPHA && M_MenuBgStyle () == MENUBG_STYLE_OFF\n"
            "\t    && !scr_menubg.integer)\n\t\treturn true;") in skip, \
        "Backdrop Dim hides only with style Off and scr_menubg 0"
    # Both backdrop rows exist on the software renderer.
    start = skip.index("#if defined(WEBSOFT)")
    soft = skip[start:skip.index("#endif", start)]
    # The software block may have no hidden rows at all. Ignore its list
    # of visible rows in the parity annotations.
    code = re.sub(r"/\*.*?\*/", "", soft, flags=re.S)
    assert "DISP_MENUFADE" not in code, "the backdrop rows are hidden on WEBSOFT"
    disp = function(MENU, "static void M_Display_Draw (void)\n{")
    tail = disp[disp.rindex("#endif"):]
    assert "M_MenuBgStyleName (M_MenuBgStyle ())" in tail and "DISP_MENUFADEALPHA" in tail, \
        "the backdrop rows are drawn outside the GL-only video block"
    adj_tail = adjust_d[adjust_d.rindex("#endif"):]
    assert "case DISP_MENUFADE:" in adj_tail and "case DISP_MENUFADEALPHA:" in adj_tail, \
        "the backdrop rows adjust outside the GL-only video block"
    assert "if (M_MenuBgStyle () == MENUBG_STYLE_RAVENBOX)" in draw, "only Raven + Box draws the box"
    assert draw.index("ui_live_preview.integer") < dark, "the live-preview skip still guards both fades"
    assert "scr_menubgstyle.integer" not in draw, "M_Draw reads the style through the clamp"
    adjust = function(MENU, "static void M_Display_AdjustSliders (int dir)\n{")
    assert ("int val = M_MenuBgStyle () + dir;\n\t\tif (val >= MENUBG_STYLE_COUNT) val = 0;\n"
            "\t\tif (val < 0) val = MENUBG_STYLE_COUNT - 1;") in adjust, "the row cycles through every style"
    names = function(MENU, "static const char *M_MenuBgStyleName (int style)")
    for style, name in (("RAVEN", "Raven"), ("RAVENBOX", "Raven + Box"), ("PANEL", "Panel"), ("DARK", "Dark")):
        assert re.search(r'case MENUBG_STYLE_%s:\s*return "%s";' % (style, re.escape(name)), names), \
            f"the row names style {style}"
    # A fresh install gets the Panel; both renderers agree.  An archived value
    # is not touched by anything here: the default string is the only change.
    for path in ("engine/h2shared/screen.c", "engine/h2shared/gl_screen.c"):
        assert 'cvar_t\t\tscr_menubgstyle = {"scr_menubgstyle", "3", CVAR_ARCHIVE};' in (ROOT / path).read_text(), \
            f"{path}: scr_menubgstyle must default to 3 (Panel)"
    for path in ("engine/h2shared/screen.c", "engine/h2shared/gl_screen.c",
                 "engine/h2shared/gl_draw.c", "engine/h2shared/draw_soft_web.c"):
        assert '"scr_menubg"' not in (ROOT / path).read_text(), f"{path} defines scr_menubg twice"
    # Every renderer draws the Backdrop Dim row, so its drag entry must not sit
    # behind a renderer #if: on WEBSOFT a tap would otherwise only step it up.
    sliders = menu[menu.index("static const menuslider_t\tdisp_sliders[] =") :]
    sliders = sliders[: sliders.index("};") + 2]
    entry = sliders.index("DISP_MENUFADEALPHA")
    depth = 0
    for line in sliders[:entry].splitlines():
        if line.startswith("#if"):
            depth += 1
        elif line.startswith("#endif"):
            depth -= 1
    assert depth == 0, "disp_sliders' DISP_MENUFADEALPHA entry must not be inside an #if"


def main():
    check_wiring()
    src = code()
    with tempfile.TemporaryDirectory() as tmp:
        try:
            status, out = run(src, tmp, "textbg")
        except FileNotFoundError:
            sys.exit("FAIL: no C compiler")
        if status != "ok":
            sys.exit(f"FAIL: harness on menu.c as it stands ({status}):\n{out}")
        survivors = []
        for i, (what, old, new) in enumerate(MUTANTS):
            if src.count(old) != 1:
                sys.exit(f"FAIL: mutant '{what}' no longer applies: {old!r} occurs {src.count(old)} times")
            status, out = run(src.replace(old, new), tmp, f"mutant{i}")
            if status == "ok":
                survivors.append(what)
        if survivors:
            sys.exit("FAIL: the harness accepts these regressions:\n  " + "\n  ".join(survivors))
    print(f"PASS menu text backdrop: layouts, fuzz, wiring; {len(MUTANTS)} mutants caught (#769)")


if __name__ == "__main__":
    main()

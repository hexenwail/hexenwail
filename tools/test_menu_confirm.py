#!/usr/bin/env python3
"""Regression test for the menu's yes/no prompts (#316, #343 and its follow-up).

The menus used to ask y/n through SCR_ModalMessage, which waits for a key by
blocking.  A browser delivers keys only between frames, so the wait spun inside
one wasm frame forever.  The prompts are a menu state now (m_confirm), answered
by M_ConfirmKey -- and that put them behind M_Keydown, which turns every left
click into K_ENTER.  M_ConfirmKey takes K_ENTER as yes, so one click anywhere
on the screen started a new game over the running one, or deleted a save.  The
quit prompt (m_quit, M_Quit_Key) had the same hole.

A click on either prompt now answers only when it lands on an answer row, only
once the pointer has moved since the prompt went up, and the click after an
answer is swallowed for CLICK_LOCKOUT seconds.

The harness compiles the engine's own M_Confirm, M_ConfirmDraw, M_ConfirmKey,
M_Quit_Draw, M_Quit_Key, the M_Prompt_* and M_Confirm_*Key helpers and the
click block of M_Keydown out of menu.c, with the draw calls recorded instead of
drawn, and sweeps every point of the menu canvas:

  * between a prompt going up and its first draw no point answers, whatever
    rows the previous prompt left behind;
  * once drawn, a pointer click is yes exactly on the row where the yes hint
    was printed, no exactly on the row where the no hint was, across the width
    the prompt gives them, and nothing anywhere else;
  * a prompt raised under a resting pointer does not highlight or answer there
    until the pointer has moved, and then it does;
  * a click with no pointer (ui_mouse off) answers nowhere;
  * the web touch overlay's K_MOUSE1 is yes, as gamepad A is;
  * the row under the pointer, and only that row, changes face;
  * after a pointer answer the next pointer clicks are dropped until
    CLICK_LOCKOUT has passed; touch and ui_mouse-off clicks are not;
  * y, Y and K_ENTER are yes; n, N and K_ESCAPE are no; no other key answers.
"""
import os
import re
import subprocess
import tempfile

from test_multiplayer_transparency import ROOT, function

MENU = "engine/hexen2/menu.c"

PRELUDE = r"""
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define K_ENTER 13
#define K_ESCAPE 27
#define K_MOUSE1 200
#define MENU_MOUSE_LEFT 1
#define HW_VERSION "0.0"
#define GAME_PORTALS 1
#define MAX_LINES2 1
#define MAX_LINES2_MP 1
typedef enum { CONFIRM_NONE = 0, CONFIRM_DELETE_S } confirm_action_t;
enum m_state_e { m_none, m_load, m_confirm, m_quit };
enum { key_game };
typedef struct { int unused; } qpic_t;
static confirm_action_t m_confirm_action;
static enum m_state_e m_confirm_prevstate, m_quit_prevstate, m_state;
static qboolean m_entersound, m_recursiveDraw, wasInMenus, LineTxt2, SoundPlayed;
static qboolean menu_touch_key;
static int load_cursor, m_confirm_cursor;
static int menu_mouse_buttons, menu_mouse_x, menu_mouse_y;
static const char *m_confirm_text;
static int m_confirm_hint_x0, m_confirm_hint_x1, m_confirm_hint_y = -1;
static qboolean m_confirm_hint_inline;
static int m_confirm_hint_xmid;
static unsigned int menu_mouse_motions, m_prompt_motions;
static double realtime, m_click_lockout, host_frametime;
static float LinePos;
static int LineTimes, MaxLines;
static unsigned gameflags;
static const char *no_lines[1] = { "" };
static const char **LineText = no_lines;
static const char *Credit2Text[MAX_LINES2] = { "" };
static const char *Credit2TextMP[MAX_LINES2_MP] = { "" };
static struct { int integer; } ui_mouse = { 1 };

static int deleted, quits, to_game, press_claims;
static void M_ConfirmAction (confirm_action_t action) { if (action == CONFIRM_DELETE_S) deleted++; }
static void Host_Quit_f (void) { quits++; }
static void Key_SetDest (int dest) { assert (dest == key_game); to_game++; }
static void Sbar_Changed (void) {}
/* The canvas the draw calls land in.  A click is tested in menu canvas units,
 * so every prompt draw must be in the menu canvas.  M_Draw here is the menu
 * under the quit prompt being drawn. */
enum { CANVAS_DEFAULT, CANVAS_MENU };
static int canvas;
static qboolean m_canvas_active;
static void GL_SetCanvas (int c) { canvas = c; }
static void M_Draw (void) { m_canvas_active = false; GL_SetCanvas (CANVAS_DEFAULT); }
static void BGM_PlayCDtrack (int track, qboolean looping) { (void)track; (void)looping; }
static void S_LocalSound (const char *name) { (void)name; }
static qpic_t a_pic;
static qpic_t *Draw_CachePic (const char *name) { (void)name; return &a_pic; }
static void M_DrawPic (int x, int y, qpic_t *pic) { (void)x; (void)y; (void)pic; }
/* The pointer layer (slider bars, scrollbars) is offered every pointer press. */
static qboolean M_MousePress (void) { return press_claims; }

/* The harness canvas is the framebuffer: one unit, one pixel. */
static int M_PointerCanvasX (void) { return menu_mouse_x; }
static int M_PointerCanvasY (void) { return menu_mouse_y; }
/* What the prompt put on screen, recorded instead of drawn. */
static int box_n, box_x, box_y, box_w, box_lines;
static void M_DrawTextBox (int x, int y, int width, int lines)
{
    assert (canvas == CANVAS_MENU && m_canvas_active);
    box_n++; box_x = x; box_y = y; box_w = width; box_lines = lines;
}
static struct { int white, x, y; char text[80]; } printed[16];
static int nprinted;
static void record (int white, int cx, int cy, const char *str)
{
    assert (canvas == CANVAS_MENU && m_canvas_active);
    assert (nprinted < 16 && strlen (str) < 80);
    printed[nprinted].white = white; printed[nprinted].x = cx; printed[nprinted].y = cy;
    strcpy (printed[nprinted].text, str);
    nprinted++;
}
static void M_Print (int cx, int cy, const char *str) { record (0, cx, cy, str); }
static void M_PrintWhite (int cx, int cy, const char *str) { record (1, cx, cy, str); }
/* Hexen II's prompt: the Quake menus' quit box (#1227) is not drawn here. */
static qboolean m_quakestyle;
static void M_QQuit_Draw (void) {}
"""

# M_Keydown's click block, lifted out whole: `return;` leaves out_key at 0,
# falling off the end hands the key on.
CLICK_BLOCK = r"""
static int out_key;
static void click_block (int key, qboolean repeat)
{
    out_key = 0;
%s
    out_key = key;
}
"""

TEST = r"""
/* One K_MOUSE1 as M_Keydown sees it.  Returns the key it hands on, 0 if it
 * drops the click. */
static int mouse1 (qboolean touch, qboolean pointer)
{
    menu_touch_key = touch;
    menu_mouse_buttons = pointer ? MENU_MOUSE_LEFT : 0;
    click_block (K_MOUSE1, false);
    menu_touch_key = false;
    menu_mouse_buttons = 0;
    return out_key;
}

enum { DELETE, QUIT };
static int kind;

/* The pointer as in_sdl.c feeds it. A motion
 * event while the menu owns input moves it and is counted, if it went
 * anywhere.  A motion event while the game owns input, or a click, sets the
 * position and is not counted: the pointer is merely found there. */
static void move (int x, int y)
{
    if (x != menu_mouse_x || y != menu_mouse_y)
    {
        menu_mouse_x = x; menu_mouse_y = y;
        menu_mouse_motions++;
    }
}
static void found (int x, int y) { menu_mouse_x = x; menu_mouse_y = y; }

static void redraw (void)
{
    box_n = nprinted = 0;
    /* as M_Draw does before it dispatches on m_state */
    GL_SetCanvas (CANVAS_MENU);
    m_canvas_active = true;
    if (kind == DELETE) M_ConfirmDraw (); else M_Quit_Draw ();
    assert (box_n == 1);
    assert (canvas == CANVAS_MENU && m_canvas_active);
}

static void draw (int px, int py)
{
    move (px, py);
    redraw ();
}

/* Put the prompt back up without reopening it (so the aim is kept), and hand
 * it one key.  Returns 1 if the answer was yes (save deleted, or quit), 0 if
 * the prompt is still up, -1 if it was cancelled. */
static int answer (int key)
{
    deleted = quits = to_game = 0;
    if (kind == DELETE)
    {
        m_confirm_action = CONFIRM_DELETE_S;
        m_confirm_prevstate = m_load;
        m_state = m_confirm;
        if (key) M_ConfirmKey (key);
        assert (!quits && !to_game);
        if (deleted) { assert (deleted == 1 && m_state == m_load); return 1; }
        if (m_state == m_confirm) return 0;
        assert (m_state == m_load);
        return -1;
    }
    m_quit_prevstate = m_load;
    m_state = m_quit;
    if (key) M_Quit_Key (key);
    assert (!deleted);
    if (quits) { assert (quits == 1); return 1; }
    if (m_state == m_quit) { assert (!to_game); return 0; }
    /* cancelled: back to the menu it came from, or to the game */
    if (wasInMenus) assert (m_state == m_load && !to_game);
    else            assert (m_state == m_none && to_game == 1);
    /* the quit prompt takes its rows with it; put them back for the caller */
    assert (m_confirm_hint_y < 0);
    redraw ();
    return -1;
}

/* The pointer moved to (vx, vy), then one K_MOUSE1 against the prompt, long
 * after any earlier click. */
static int click (qboolean touch, qboolean pointer, int vx, int vy)
{
    int key;
    m_state = (kind == DELETE) ? m_confirm : m_quit;
    move (vx, vy);
    realtime += 1.0;
    key = mouse1 (touch, pointer);
    return answer (key);
}

/* One pointer K_MOUSE1 that finds the pointer at (vx, vy) without the menu
 * having seen it get there. */
static int click_found (int vx, int vy)
{
    int key;
    m_state = (kind == DELETE) ? m_confirm : m_quit;
    found (vx, vy);
    realtime += 1.0;
    key = mouse1 (false, true);
    return answer (key);
}

static void open (int px, int py, const char *question)
{
    found (px, py);
    /* as if pure Quake's quit prompt, whose answers share one row, drew
     * last: these prompts stack theirs and must say so as they draw */
    m_confirm_hint_inline = true;
    m_confirm_hint_xmid = 160;
    m_state = m_load;
    if (kind == DELETE)
    {
        M_Confirm (CONFIRM_DELETE_S, question);
        assert (m_state == m_confirm && m_confirm_prevstate == m_load);
    }
    else
    {   /* what M_Menu_Quit_f does */
        m_quit_prevstate = m_state;
        M_Prompt_Open ();
        m_state = m_quit;
    }
}

static int find (const char *text)
{
    int i, hit = -1;
    for (i = 0; i < nprinted; i++)
        if (!strcmp (printed[i].text, text)) { assert (hit < 0); hit = i; }
    assert (hit >= 0);
    return hit;
}

/* Every point of the menu canvas and a margin round it. */
#define SWEEP(x, y) for (y = -16; y < 216; y++) for (x = -16; x < 336; x++)
#define FAR -100    /* off the sweep, so every swept point is a move */

static void prompt (int k, const char *question)
{
    const char *hint1 = (k == DELETE) ? CONFIRM_HINT1 : QUIT_HINT1;
    const char *hint2 = (k == DELETE) ? CONFIRM_HINT2 : QUIT_HINT2;
    int x, y, x0, x1, top, bottom, yes, no, yx, nx, yy, ny, i, want, c;
    int corner[4][2];

    kind = k;

    /* Raised, not yet drawn: nothing on the canvas is an answer, whatever the
     * prompt before this one left behind. */
    open (FAR, FAR, question);
    SWEEP (x, y)
    {
        assert (m_confirm_hint_y < 0);
        m_state = (kind == DELETE) ? m_confirm : m_quit;
        menu_mouse_x = x; menu_mouse_y = y;
        realtime += 1.0;
        assert (mouse1 (false, true) == 0);
    }

    /* Drawn.  The answer rows are wherever the two hints were actually
     * printed.  A confirmation's run across the inside of the box
     * M_DrawTextBox was asked for (an 8-unit border either side of `width`
     * 8-unit columns); the quit prompt's box is the whole screen, so its rows
     * are as wide as the longer hint and a column either side. */
    draw (0, 0);
    top = box_y + 8;
    bottom = box_y + 8 + box_lines * 8;
    yes = find (hint1);
    no = find (hint2);
    yx = printed[yes].x;
    nx = printed[no].x;
    yy = printed[yes].y;
    ny = printed[no].y;
/* hovered or not, each hint is drawn in the one place */
#define PLACED() assert (printed[find (hint1)].x == yx && printed[find (hint1)].y == yy \
                      && printed[find (hint2)].x == nx && printed[find (hint2)].y == ny)
    if (kind == DELETE)
    {
        x0 = box_x + 8;
        x1 = box_x + 8 + box_w * 8;
    }
    else
    {
        assert (box_x == 0 && box_y == 0 && box_w == 38 && box_lines == 23);
        assert (strlen (hint2) >= strlen (hint1));
        x0 = printed[no].x - 8;
        x1 = printed[no].x + 8 * (int)strlen (hint2) + 8;
    }
    assert (ny == yy + 8);
    assert (x0 >= 0 && x1 <= 320 && top >= 0 && bottom <= 200);
    /* both hints centred on the same axis as the rows */
    assert (2 * printed[yes].x + 8 * (int)strlen (hint1) == x0 + x1);
    assert (2 * printed[no].x + 8 * (int)strlen (hint2) == x0 + x1);
    for (i = 0; i < nprinted; i++)
    {   /* all of it inside the box, and nothing else is on an answer row */
        assert (printed[i].x >= box_x + 8 && printed[i].x + 8 * (int)strlen (printed[i].text) <= box_x + 8 + box_w * 8);
        assert (printed[i].y >= top && printed[i].y + 8 <= bottom);
        if (i != yes && i != no)
            assert (printed[i].y + 8 <= yy);
    }
    assert (printed[yes].white && printed[no].white);   /* pointer at 0,0 */

    /* The whole canvas: a click answers on those two rows and nowhere else. */
    SWEEP (x, y)
    {
        want = (x < x0 || x >= x1) ? 0
             : (y >= yy && y < yy + 8) ? 1
             : (y >= ny && y < ny + 8) ? -1 : 0;
        assert (click (false, true, x, y) == want);
        /* ui_mouse off: the click has no position, so it is never an answer. */
        assert (click (false, false, x, y) == 0);
    }

    /* The touch overlay's attack button accepts wherever the pointer was last
     * left, held mouse button or not. */
    assert (click (true, false, 0, 0) == 1);
    assert (click (true, true, x0, ny) == 1);

    /* The row under the pointer is drawn in the question's face, and only
     * with a pointer to aim. */
    draw (x0, yy);
    PLACED ();
    assert (!printed[find (hint1)].white && printed[find (hint2)].white);
    draw (x1 - 1, ny + 7);
    PLACED ();
    assert (printed[find (hint1)].white && !printed[find (hint2)].white);
    draw (x0 - 1, yy);
    PLACED ();
    assert (printed[find (hint1)].white && printed[find (hint2)].white);
    ui_mouse.integer = 0;
    draw (x0, yy);
    PLACED ();
    assert (printed[find (hint1)].white && printed[find (hint2)].white);
    ui_mouse.integer = 1;

    /* Raised under a resting pointer: the row it happens to be on is not a
     * target and not an answer until the pointer has been moved.  Then it is,
     * and stays one when the pointer comes back to the same spot. */
    corner[0][0] = x0;     corner[0][1] = yy;
    corner[1][0] = x1 - 1; corner[1][1] = yy + 7;
    corner[2][0] = x0;     corner[2][1] = ny;
    corner[3][0] = x1 - 1; corner[3][1] = ny + 7;
    for (c = 0; c < 4; c++)
    {
        x = corner[c][0]; y = corner[c][1];
        want = (c < 2) ? 1 : -1;
        open (x, y, question);
        draw (x, y);
        assert (printed[find (hint1)].white && printed[find (hint2)].white);
        assert (click (false, true, x, y) == 0);
        assert (click (false, true, x, y) == 0);
        assert (click (true, false, x, y) == 1);     /* touch needs no aim */
        assert (click (false, true, x, y) == 0);     /* and gives none */
        redraw ();
        assert (printed[find (hint1)].white && printed[find (hint2)].white);
        if (c & 1)
            assert (click (false, true, x, y - 16) == 0);  /* a missed click is a move */
        else if (c == 0)
            draw (x + 1, y);                         /* one unit is a move */
        else
            draw (x, y + 1);
        draw (x, y);
        PLACED ();
        assert (printed[find (hint1)].white == (want != 1));
        assert (printed[find (hint2)].white == (want != -1));
        assert (click (false, true, x, y) == want);
        assert (click (false, true, x, y) == want);

        /* The pointer was put on the row while the game owned input, so the
         * menu never saw it move.  The click that finds it there refreshes
         * the position; that is not a move, and it is not an answer. */
        open (FAR, FAR, question);
        redraw ();
        assert (click_found (x, y) == 0);
        assert (click_found (x, y) == 0);
        redraw ();
        PLACED ();
        assert (printed[find (hint1)].white && printed[find (hint2)].white);
        move (x, y);                                 /* already there: no move */
        assert (click_found (x, y) == 0);
        move (x + 1, y);
        move (x, y);
        redraw ();
        assert (printed[find (hint1)].white == (want != 1));
        assert (click_found (x, y) == want);

        /* in_sdl.c follows the pointer while the game owns input too, so the
         * motion event SDL sends by itself on leaving relative mouse mode
         * finds the pointer where it was last seen.  That is no move. */
        open (x, y, question);
        redraw ();
        move (x, y);
        redraw ();
        PLACED ();
        assert (printed[find (hint1)].white && printed[find (hint2)].white);
        assert (click_found (x, y) == 0);
        assert (click_found (x, y) == 0);

        /* One move is enough: straight onto the row from somewhere else. */
        open (FAR, FAR, question);
        redraw ();
        move (x, y);
        redraw ();
        assert (printed[find (hint1)].white == (want != 1));
        assert (printed[find (hint2)].white == (want != -1));
        assert (click_found (x, y) == want);
    }
#undef PLACED
}

/* After a pointer click answers a prompt, the menu under it must not take the
 * second click of a double click as Enter. */
static void lockout (int k, int vx, int vy, int want)
{
    double t0, was;

    kind = k;
    open (FAR, FAR, "Sure?\n");
    draw (0, 0);
    press_claims = 0;

    /* touch, ui_mouse-off and missed clicks start no lockout */
    was = m_click_lockout;
    assert (click (false, true, FAR + 1, FAR) == 0);
    assert (click (false, false, vx, vy) == 0);
    assert (click (true, false, vx, vy) == 1);
    assert (m_click_lockout == was);

    t0 = realtime + 1.0;
    assert (click (false, true, vx, vy) == want);
    assert (realtime == t0 && m_click_lockout == t0 + CLICK_LOCKOUT);
    assert (CLICK_LOCKOUT >= 0.25 && CLICK_LOCKOUT <= 0.5);

    /* the menu underneath, pointer where the answer row was */
    m_state = m_load;
    assert (mouse1 (false, true) == 0);
    realtime = t0 + CLICK_LOCKOUT - 0.001;
    assert (mouse1 (false, true) == 0);
    assert (mouse1 (true, false) == K_ENTER);   /* touch is never locked out */
    assert (mouse1 (false, false) == K_ENTER);  /* nor a click with ui_mouse off */
    /* nor does the pointer layer get the press */
    press_claims = 2;
    assert (mouse1 (false, true) == 0);
    press_claims = 0;
    /* a prompt raised again in that time is locked too */
    m_state = (kind == DELETE) ? m_confirm : m_quit;
    assert (mouse1 (false, true) == 0);
    assert (m_click_lockout == t0 + CLICK_LOCKOUT);

    realtime = t0 + CLICK_LOCKOUT;
    m_state = m_load;
    assert (mouse1 (false, true) == K_ENTER);
    assert (m_click_lockout == t0 + CLICK_LOCKOUT);
    realtime += 1.0;

    /* Outside a prompt and outside the lockout: the pointer layer is offered
     * a pointer press and may claim it; nothing else is offered to it. */
    press_claims = 1;
    assert (mouse1 (false, true) == 0);
    assert (mouse1 (false, false) == K_ENTER);
    assert (mouse1 (true, false) == K_ENTER);
    press_claims = 0;
    assert (mouse1 (false, true) == K_ENTER);
}

int main (void)
{
    int k, w;

    /* The shipped questions, then one wider and one taller than the hints so
     * the box, and the rows with it, land somewhere else each time; the quit
     * prompt between them leaves its own rows behind for the next. */
    prompt (DELETE, "Are you sure you want to\nstart a new game?\n");
    wasInMenus = true;      /* over a menu, which M_Quit_Draw draws first */
    prompt (QUIT, NULL);
    prompt (DELETE, "Are you sure you want to\ndelete this saved game?\n");
    prompt (DELETE, "A question wider than both hints\n");
    wasInMenus = false;     /* straight from the game */
    prompt (QUIT, NULL);
    prompt (DELETE, "One\ntwo\nthree\nfour\nfive\nsix\n");
    prompt (DELETE, "Are you sure you want to\nstart a new game?\n");

    /* Rows as drawn for "Sure?" are at y 96 and 104, the quit prompt's at
     * y 176 and 184; lockout() fails on its first answer if they move. */
    lockout (DELETE, 100, 100, 1);
    lockout (DELETE, 100, 108, -1);
    wasInMenus = true;
    lockout (QUIT, 160, 176, 1);
    lockout (QUIT, 160, 184, -1);

    /* Keys: exactly these answer, on both prompts, from a menu or the game. */
    for (w = 0; w < 2; w++)
        for (kind = DELETE; kind <= QUIT; kind++)
        {
            wasInMenus = w;
            open (FAR, FAR, "Sure?\n");
            redraw ();
            for (k = 0; k < 512; k++)
            {
                int want = (k == 'y' || k == 'Y' || k == K_ENTER) ? 1
                         : (k == 'n' || k == 'N' || k == K_ESCAPE) ? -1 : 0;
                assert (answer (k) == want);
            }
        }

    /* Pure Quake's quit prompt (#1227): "Yes   No" on one row, yes left of
     * the mid-gap, no right of it, nothing off the row or past its ends. */
    {
        int x, y;
        m_confirm_hint_inline = true;
        m_confirm_hint_x0 = 112;
        m_confirm_hint_xmid = 156;
        m_confirm_hint_x1 = 200;
        m_confirm_hint_y = 112;
        SWEEP (x, y)
        {
            int want = 0;
            if (y >= 112 && y < 120 && x >= 112 && x < 200)
                want = x < 156 ? 'y' : 'n';
            assert (M_Confirm_HitKey (x, y) == want);
        }
        m_confirm_hint_y = -1;
        SWEEP (x, y)
            assert (M_Confirm_HitKey (x, y) == 0);
    }

    puts ("PASS: a click answers a prompt only on its answer rows as drawn, only "
          "once aimed, and not twice; touch, y/Y/Enter confirm and n/N/Escape cancel");
    return 0;
}
"""


def defines(names):
    text = (ROOT / MENU).read_text()
    out = []
    for name in names:
        found = re.findall(r"^#define[ \t]+%s[ \t]+[^\n/]*" % name, text, re.M)
        assert len(found) == 1, f"{name} not defined exactly once in menu.c"
        out.append(found[0].rstrip())
    return out


KEYDOWN = "void M_Keydown (int key, qboolean repeat)\n{"


def click_block():
    """M_Keydown from its first statement to the end of the click block."""
    keydown = function(MENU, KEYDOWN)
    start = keydown.index("\tif (key == K_MOUSE1)\n")
    return keydown[start:keydown.index("\telse if (key == K_MWHEELUP)\n")]


def run_harness():
    source = PRELUDE + "\n".join(defines((
        "CONFIRM_HINT1", "CONFIRM_HINT2", "QUIT_HINT1", "QUIT_HINT2",
        "QUIT_SIZE", "CLICK_LOCKOUT"))) + "\n" + "\n".join(function(MENU, sig) for sig in (
        "static void M_Prompt_Open (void)\n{",
        "static qboolean M_Prompt_Aimed (void)\n{",
        "static int M_Confirm_HitKey (int vx, int vy)\n{",
        "static int M_Confirm_ClickKey (qboolean touch, qboolean pointer, int vx, int vy)\n{",
        "static void M_Prompt_DrawAnswers (int x0, int x1, int y, const char *yes, const char *no)\n{",
        "static void M_ConfirmKey (int key)\n{",
        "static void M_Confirm (confirm_action_t action, const char *question)\n{",
        "static void M_ConfirmDraw (void)\n{",
        "static void M_Quit_Key (int key)\n{",
        "static void M_Quit_Draw (void)\n{",
    )) + CLICK_BLOCK % click_block() + TEST
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "confirm.c")
        exe = os.path.join(tmp, "confirm")
        with open(src, "w") as f:
            f.write(source)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-O1", "-Wall", "-Wextra",
                        "-Werror", src, "-o", exe, "-lm"], check=True)
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    run_harness()

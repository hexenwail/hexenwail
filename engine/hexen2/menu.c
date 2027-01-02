/*
 * menu.c
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"
#include "game_rules.h"
#include "q_ctype.h"
#include "bgmusic.h"
#include "cdaudio.h"
#include "cl_hw.h"
#if defined(GLQUAKE)
#include "gl_postprocess.h"
#include "gl_vbo.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_lightcluster.h"
#include "gl_texteff.h"
#include "gl_envmap.h"
#ifdef GLQUAKE
#include "gl_waterreflect.h"	/* r_water_planar (#30) */
#endif
float Fog_GetDensity (void);
#endif
#include "sbar.h"
#include "menu_pointer.h"
#include "menu_quake.h"
#include "sdl_inc.h"
#include <sys/stat.h>
#include <time.h>

void (*vid_menudrawfn)(void);

void (*vid_menukeyfn)(int key);

enum m_state_e	m_state;

/* -------------------------------------------------------------------------
 * ui_* menu interaction cvars (Ironwail parity, uhexen2-a5nn.14)
 *
 * Names, defaults and archive flags are Ironwail's (Quake/menu.c:31-34)
 * verbatim, so a config.cfg written by either engine means the same thing in
 * both.  What each one governs here is documented at its use site.
 * ------------------------------------------------------------------------- */
/* Mouse-driven menus, on by default because that is what this engine has always
 * done.  0 turns the pointer off in menus entirely -- no hover, no click -- for
 * anyone playing on a pad or a couch, or whose trackpad keeps moving the
 * selection out from under them.  in_sdl.c reads it at both entry points, which
 * is where the menu's mouse state comes from.  uhexen2-a5nn.36 */
cvar_t		ui_mouse          = {"ui_mouse",          "1",   CVAR_ARCHIVE};
static cvar_t	ui_live_preview   = {"ui_live_preview",   "1",   CVAR_ARCHIVE};
static cvar_t	ui_mouse_sound    = {"ui_mouse_sound",    "0",   CVAR_ARCHIVE};
static cvar_t	ui_sound_throttle = {"ui_sound_throttle", "0.1", CVAR_ARCHIVE};
static cvar_t	ui_search_timeout = {"ui_search_timeout", "1",   CVAR_ARCHIVE};
/* Modern (WASD + mouselook) or classic (the game's shipped default.cfg)
 * default key bindings. Reset to Defaults and defaultcontrols retail apply
 * it; a saved config.cfg keeps the player's actual bindings. */
static cvar_t	cl_keylayout      = {"cl_keylayout",      "modern", CVAR_ARCHIVE};

void M_Menu_Main_f (void);
static void M_Menu_SinglePlayer_f (void);
static void M_Menu_Load_f (void);
static void M_Menu_Save_f (void);
static void M_Menu_MultiPlayer_f (void);
static void M_Menu_Setup_f (void);
static void M_Menu_Net_f (void);
void M_Menu_Options_f (void);
static void M_Menu_Keys_f (void);
static void M_Menu_Video_f (void);
static void M_Menu_Help_f (void);
void M_Menu_Quit_f (void);
static void M_Menu_LanConfig_f (void);
static void M_Menu_GameOptions_f (void);
static void M_Menu_Mods_f (void);
static void M_Menu_QuakeModes_f (void);
static qboolean M_QuakeMenus (void);
static qboolean M_QuakeStyleState (enum m_state_e state);
static qboolean M_QuakeBackdrop (void);
static void M_QMain_Draw (void);
static void M_QMain_Key (int key);
static void M_QSinglePlayer_Draw (void);
static void M_QSinglePlayer_Key (int key);
static void M_QLoadSave_Draw (const char *title);
static void M_QOptions_Draw (void);
static void M_QOptions_Key (int key);
static void M_QHelp_Draw (void);
static void M_QHelp_Key (int key);
static void M_QQuit_Draw (void);
static void M_QuakeChooseQuitMessage (void);
static const char *M_QuakeStartMap (qboolean *classes);
static qboolean M_QuakeSkillStep (void);
static qboolean M_QuakeModes_MousePress (void);
static void M_Menu_Maps_f (void);
static void M_Menu_Search_f (void);
static void M_Menu_ServerList_f (void);

static void M_Main_Draw (void);
static void M_SinglePlayer_Draw (void);
static void M_Load_Draw (void);
static void M_Save_Draw (void);
static void M_MultiPlayer_Draw (void);
static void M_Setup_Draw (void);
static void M_Net_Draw (void);
static void M_Options_Draw (void);
static void M_Keys_Draw (void);
static void M_Video_Draw (void);
static void M_Mods_Draw (void);
static void M_QuakeModes_Draw (void);
static void M_Maps_Draw (void);
static void M_Help_Draw (void);
static void M_Quit_Draw (void);
static void M_LanConfig_Draw (void);
static void M_GameOptions_Draw (void);
static void M_Search_Draw (void);
static void M_ServerList_Draw (void);

static void M_Main_Key (int key);
static void M_SinglePlayer_Key (int key);
static void M_Load_Key (int key);
static void M_Save_Key (int key);
static void M_MultiPlayer_Key (int key);
static void M_Setup_Key (int key);
static void M_Net_Key (int key);
static void M_Options_Key (int key);
static void M_Keys_Key (int key);
static void M_Video_Key (int key);
static void M_Mods_Key (int key);
static void M_QuakeModes_Key (int key);
static void M_Maps_Key (int key);
static void M_Help_Key (int key);
static void M_Quit_Key (int key);
static void M_LanConfig_Key (int key);
static void M_GameOptions_Key (int key);
static void M_Search_Key (int key);
static void M_ServerList_Key (int key);

#if defined(H2W_INTEGRATED)
static void M_Menu_HWServers_f (void);
static void M_Menu_HWConnect_f (void);
static void M_HWServers_Draw (void);
static void M_HWConnect_Draw (void);
static void M_HWServers_Key (int key);
static void M_HWConnect_Key (int key);
#endif


/* The Quake menus (#1227) sound like Quake's, as Ironwail's do: while they are
 * up every menu sound plays Quake's misc/menuN.wav for Hexen II's
 * raven/menuN.wav, the same three roles (move, enter, adjust) in both games.
 * A macro, so every call site and the tests that compile them against their
 * own S_LocalSound stub read as they always did. */
static void M_LocalSound (const char *sample);
#define	S_LocalSound(sample)	M_LocalSound (sample)

static qboolean	m_entersound;		// play after drawing a frame, so caching
					// won't disrupt the sound
static qboolean	m_recursiveDraw;

enum m_state_e	m_return_state;
qboolean	m_return_onerror;
char		m_return_reason [32];

qboolean	menu_disabled_mouse = false;

static float	TitlePercent = 0;
static float	TitleTargetPercent = 1;
static float	LogoPercent = 0;
static float	LogoTargetPercent = 1;

static int	setup_class;

static const char	*msave_message, *msave_message2;
static double	message_time;


static void M_ConfigureNetSubsystem(void);

#define StartingGame	(m_multiplayer_cursor == 1)
#define JoiningGame		(m_multiplayer_cursor == 0)

#define	_item_net_tcp		0	/* order of TCP menu entry */
#define	_item_net_hw		1	/* HexenWorld: join only, no listen server */

#define	TCPIPConfig		(m_net_cursor == _item_net_tcp)


static void M_Menu_Class_f (void);

/* ---- confirmation -------------------------------------------------------
 *
 * A yes/no prompt drawn as a menu state, the way M_Menu_Quit_f draws its own,
 * rather than through SCR_ModalMessage.  The blocking prompt cannot work where
 * a keypress is delivered only between frames: the wait spins inside a single
 * wasm frame, control never returns to the JavaScript event loop, the keypress
 * is therefore never delivered, and with no timeout it hangs the tab with no
 * way out.  A menu state has no such problem on any target, so this is not a
 * platform special case -- the same path runs everywhere.
 *
 * The pending work is named by an enum because a menu key handler's
 * continuation is a few lines of menu code that cannot be resumed
 * mid-switch.  The setting that continuation needs -- which save slot -- is
 * captured when the question is asked. */
typedef enum
{
	CONFIRM_NONE = 0,
	CONFIRM_NEWGAME,	/* Single Player -> New Game */
	CONFIRM_DELETE_S,	/* Load/Save -> delete s<i> */
	CONFIRM_DELETE_MS	/* Multiplayer Load/Save -> delete ms<i> */
} confirm_action_t;

static confirm_action_t	m_confirm_action = CONFIRM_NONE;
static int		m_confirm_cursor;	/* load_cursor at the time of the ask */
static const char	*m_confirm_text;	/* the question, borrowed */
static enum m_state_e	m_confirm_prevstate;	/* where to go on cancel */
/* Where the prompt on screen (a confirmation, or the quit prompt) last drew
 * its two answer rows, in menu canvas units, so a click can be tested against
 * them.  y < 0 until the prompt has been drawn: a click cannot land on a row
 * nobody has seen. */
static int		m_confirm_hint_x0, m_confirm_hint_x1, m_confirm_hint_y = -1;
/* Quake's quit prompt has its answers side by side on one row, yes left of
 * m_confirm_hint_xmid and no right of it (#1227); Hexen II's prompts stack
 * them. */
static qboolean		m_confirm_hint_inline;
static int		m_confirm_hint_xmid;
/* menu_mouse_motions as the prompt went up.  See M_Prompt_Aimed. */
static unsigned int	m_prompt_motions;
/* Pointer clicks are dropped until realtime passes this.  See M_Keydown. */
static double		m_click_lockout;
#define	CLICK_LOCKOUT	0.5	/* seconds; the usual limit for a double click */

static void M_Confirm (confirm_action_t action, const char *question);
static void M_Prompt_Open (void);
static void M_Prompt_DrawAnswers (int x0, int x1, int y, const char *yes, const char *no);
static void M_ConfirmKey (int key);
static void M_ConfirmDraw (void);
static void M_ConfirmAction (confirm_action_t action);

/* Quake's four skills, as its start map's halls name them, for a Quake
 * player starting on a map with no such hall (#1174). */
static const char *QuakeSkillNames[NUM_DIFFLEVELS] =
{
	"EASY",
	"NORMAL",
	"HARD",
	"NIGHTMARE"
};


//=============================================================================
/* Mouse cursor support for menus */

extern int	menu_mouse_x, menu_mouse_y;
extern qboolean	menu_mouse_moved;
extern unsigned int	menu_mouse_motions;	/* in_sdl.c; pointer moves seen by the menu */
extern int	menu_mouse_buttons;	/* in_sdl.c; MENU_MOUSE_BUTTON bits */
extern qboolean	menu_touch_key;		/* in_sdl.c; key came from the touch overlay */

/* Framebuffer pixel Y -> CANVAS_MENU Y (MenuPointer_CanvasY). */
static int M_ScreenYToCanvasY (int screen_y);

/* The pointer in menu-canvas units, whether or not the canvas is set up yet:
 * press handling runs from M_Keydown, outside M_Draw. */
static int M_PointerCanvasX (void);
static int M_PointerCanvasY (void);

/* A press-drag in progress (issue #137).  While one is live the hover tests
 * stand down, so the row being dragged keeps the cursor even when the pointer
 * drifts off it vertically.  Released by M_Pointer_Think the first frame the
 * button is up or the menu has changed underneath it. */
typedef enum
{
	MGRAB_NONE,
	MGRAB_SLIDER,
	MGRAB_SCROLLBAR
} menugrab_t;

static menugrab_t	m_grab;
static enum m_state_e	m_grab_state;
static void M_Pointer_Think (void);

/* ui_sound_throttle -- rate-limit a *repeated* menu sound.  Keyed on the
 * sample name, as upstream is (Ironwail Quake/menu.c:226): two different
 * sounds back to back are both wanted (a move followed by a confirm), but the
 * same one fired frame after frame is a pointer being dragged down a list,
 * and that machine-guns the channel.  0 disables the throttle. */
static char	m_lastsound[MAX_QPATH];
static double	m_lastsoundtime;

static void M_ThrottledSound (const char *sample)
{
	if (m_lastsoundtime > realtime)
		m_lastsoundtime = 0.0;	/* realtime restarted; re-arm */

	if (!strcmp (m_lastsound, sample) &&
	    realtime - m_lastsoundtime < ui_sound_throttle.value)
		return;

	q_strlcpy (m_lastsound, sample, sizeof(m_lastsound));
	m_lastsoundtime = realtime;
	S_LocalSound (sample);
}

/* ui_mouse_sound -- audible feedback as the pointer crosses rows.  Off by
 * default, which is both upstream's default and the right one for a menu
 * that is driven with the mouse and the arrow keys interchangeably. */
static void M_MouseSound (const char *sample)
{
	if (!ui_mouse_sound.integer)
		return;
	M_ThrottledSound (sample);
}

/* Sound once per row the pointer *enters*, not once per frame it rests there.
 * Keyed on (m_state, row) so that the same row index in a different menu still
 * counts as a new row, and so that leaving the rows entirely (item < 0) re-arms
 * without sounding.  Every caller is already gated on menu_mouse_moved, so a
 * stationary pointer cannot retrigger this. */
static void M_HoverSound (int item)
{
	static int	last_state = -1;
	static int	last_item = -1;

	if (item == last_item && (int)m_state == last_state)
		return;
	last_item = item;
	last_state = (int)m_state;

	if (item >= 0)
		M_MouseSound ("raven/menu1.wav");
}

/* The canvas is 320 units wide but its height varies with the scale.
 * first_y includes the layout's offset, if any. */
static int M_MouseToMenuItem (int screen_y, int first_y, int item_height, int num_items)
{
	int vy, idx;

	/* Only answer when the pointer actually moved (or was clicked) this
	 * frame.  Every caller does `h = M_MouseToMenuItem(...); if (h >= 0)
	 * cursor = h;` unconditionally, so answering on a stationary mouse
	 * re-pins the cursor to whatever row the pointer happens to rest on,
	 * every frame -- the arrow keys then appear to do nothing at all.
	 * Gating here rather than at the fifteen call sites keeps the two
	 * input devices from fighting in one place.  uhexen2-u4iz. */
	if (!menu_mouse_moved || m_grab != MGRAB_NONE)
		return -1;

	vy = M_ScreenYToCanvasY (screen_y);
	idx = vy < first_y ? -1 : (vy - first_y) / item_height;
	if (idx >= num_items) idx = -1;

	M_HoverSound (idx);
	return idx;
}

/* Ironwail M_UpdateCursorWithTable equivalent (#3942): hover over an
 * unevenly-spaced row table with the same stationary-pointer and grab guard. */
static int M_MouseToTableItem (int screen_y, const int *table, int count, int offset, int height)
{
	int	idx;

	if (!menu_mouse_moved || m_grab != MGRAB_NONE)
		return -1;
	idx = MenuPointer_HitTable (M_ScreenYToCanvasY (screen_y), table, count, offset, height);
	M_HoverSound (idx);
	return idx;
}

//=============================================================================
/* Support Routines */

/* CANVAS_MENU already centres the 320-wide viewport horizontally. */
static qboolean m_canvas_active;
static int M_CenterOfs (void)
{
	return m_canvas_active ? 0 : ((vid.width - 320) >> 1);
}

/* menu_mouse_x/y arrive in framebuffer pixels (in_sdl.c converts from SDL's
 * window points).  The canvas inverse itself is MenuPointer_CanvasX/Y, which
 * mirrors CANVAS_MENU in GL_SetCanvas line for line -- hover and press both go
 * through it, so what the pointer highlights is what a click hits. */
static void M_MenuCanvas (menu_canvas_t *c)
{
	c->glwidth = glwidth;
	c->glheight = glheight;
	SCR_GuiSize (&c->gw, &c->gh);
	c->scale = SCR_CalcUIScale (&scr_menuscale);
}

static int M_ScreenYToCanvasY (int screen_y)
{
	menu_canvas_t	c;

	M_MenuCanvas (&c);
	return MenuPointer_CanvasY (&c, (float)screen_y);
}

static int M_PointerCanvasY (void)
{
	return M_ScreenYToCanvasY (menu_mouse_y);
}

static int M_PointerCanvasX (void)
{
	menu_canvas_t	c;

	M_MenuCanvas (&c);
	return MenuPointer_CanvasX (&c, (float)menu_mouse_x);
}

/*
================
Menu text backdrop (scr_menubg, scr_menubgstyle 3)

A dark backdrop behind the menus' small 8x8 text, so the red and white
labels stay readable over a bright or busy world.  Plain black, drawn with
Draw_FillAlpha, which blends on GL, GLES and -gpu and stipples on the 8bpp
software renderer.  Two shapes, from one record:

  * scr_menubgstyle 3 (Panel, the default): one rectangle, the bounding box
    of every text block below, so the menu's content area sits on one
    panel and the world stays visible around it.  It replaces the strips.
  * any other style, with scr_menubg 1: one strip per block of rows.

Text is drawn as it is printed, so a row's extent is not known until the
row is finished, and a strip laid down then would cover whatever the menu
drew on that row before it.  So the backdrop is drawn from the previous
frame's layout: every glyph printed during a dispatch level of M_Draw is
recorded, and the next frame lays the panels down before the menu draws
anything.  A menu's layout is the same frame to frame; when it is not (a
different menu, the first frame of one) the record is for another m_state
and nothing is drawn, which costs one frame without a backdrop.

The glyph rows are padded and merged top to bottom: rows whose padded
strips touch or overlap become one block, as wide as the widest row in it.
One rectangle per block means a label and its value share one strip, rows
are all the same width, and no two rectangles overlap, so there is no
double-dark seam anywhere.  Text inside an M_DrawTextBox box (the quit
screen, the y/n prompts, input fields) is left alone: the box is its own
background.  Big letters (M_DrawBigString) and pics are never recorded.
================
*/
/* scr_menubg: the per-row strips, 0 off, 1 on.  Drawn black at alpha
 *   MENUBG_ALPHA * clamp(scr_menubgalpha, 0, 1) = 0.7 * scr_menubgalpha,
 * which is 0.7 at the default scr_menubgalpha 1, Ironwail's menu fade
 * (Draw_FadeScreen(1) * its scr_menubgalpha default 0.7).  The Panel style
 * uses the same alpha, and draws instead of the strips whatever this says. */
static cvar_t	scr_menubg = {"scr_menubg", "1", CVAR_ARCHIVE};

/* scr_menubgstyle's values.  The cvar is defined by the renderer's screen
 * file (gl_screen.c, screen.c), default 3; a config that archived another
 * value keeps it. */
enum
{
	MENUBG_STYLE_OFF,	/* no backdrop behind the world */
	MENUBG_STYLE_RAVEN,	/* Raven's amber wash and specks (Draw_FadeScreen) */
	MENUBG_STYLE_RAVENBOX,	/* the amber fade plus a 0.5 box over y 80..168 */
	MENUBG_STYLE_PANEL,	/* one 0.7 panel around the menu's text */
	MENUBG_STYLE_DARK,	/* Ironwail's: the whole screen black at 0.7 */
	MENUBG_STYLE_COUNT
};

static const char *M_MenuBgStyleName (int style)
{
	switch (style)
	{
	case MENUBG_STYLE_RAVEN:	return "Raven";
	case MENUBG_STYLE_RAVENBOX:	return "Raven + Box";
	case MENUBG_STYLE_PANEL:	return "Panel";
	case MENUBG_STYLE_DARK:		return "Dark";
	default:			return "Off";
	}
}

static int M_MenuBgStyle (void)
{
	int	style = scr_menubgstyle.integer;

	/* Ironwail clamps its style the same way. */
	if (style < MENUBG_STYLE_OFF)
		return MENUBG_STYLE_OFF;
	if (style >= MENUBG_STYLE_COUNT)
		return MENUBG_STYLE_COUNT - 1;
	return style;
}

/* The padding is Ironwail's text band's (gl_screen.c, scr_centerprintbg 2):
 * one character either side, 4 units above and below.  Rows 8 or 16 apart
 * merge into one block; a gap of more than 8 between rows keeps them apart. */
#define	MENUBG_ALPHA	0.70f
#define	MENUBG_PADX	8
#define	MENUBG_PADY	4
#define	MENUBG_MAXRECTS	256
#define	MENUBG_MAXBOXES	8
#define	MENUBG_LEVELS	2	/* M_Quit_Draw draws the menu under it: one nested M_Draw */

typedef struct
{
	int	x0, y0, x1, y1;
} menubg_rect_t;

typedef struct
{
	int		state;	/* the m_state recorded, -1 for none */
	int		nrects;
	menubg_rect_t	rects[MENUBG_MAXRECTS];
	int		nboxes;
	menubg_rect_t	boxes[MENUBG_MAXBOXES];
} menubg_frame_t;

/* What M_Draw's background already dimmed this frame, in CANVAS_MENU units:
 * the Raven + Box box, or everything under Dark.  Strips are cut out of it,
 * not drawn on top of it, so no text sits on a double-dark block. */
static qboolean		menubg_dimmed;
static menubg_rect_t	menubg_dimmed_rect;

static menubg_frame_t	menubg_last[MENUBG_LEVELS] = { { -1 }, { -1 } };
static menubg_frame_t	menubg_cur[MENUBG_LEVELS];
static int		menubg_level = -1;	/* outside M_Draw's dispatch: record nothing */

static menubg_frame_t *M_TextBg_Recording (void)
{
	if (menubg_level < 0 || menubg_level >= MENUBG_LEVELS || !m_canvas_active)
		return NULL;
	return &menubg_cur[menubg_level];
}

static void M_TextBg_Span (int x, int y, int width)
{
	menubg_frame_t	*f = M_TextBg_Recording ();
	menubg_rect_t	*r;
	int		i;

	if (!f)
		return;
	for (i = 0; i < f->nboxes; i++)
	{
		r = &f->boxes[i];
		if (x >= r->x0 && x + width <= r->x1 && y >= r->y0 && y + 8 <= r->y1)
			return;
	}
	/* Same row as the last span: widen it.  Blocks take the union of
	 * their rows anyway, so this loses nothing and keeps the list short. */
	if (f->nrects > 0 && f->rects[f->nrects - 1].y0 == y)
	{
		r = &f->rects[f->nrects - 1];
		if (x < r->x0)
			r->x0 = x;
		if (x + width > r->x1)
			r->x1 = x + width;
		return;
	}
	if (f->nrects >= MENUBG_MAXRECTS)
		return;
	r = &f->rects[f->nrects++];
	r->x0 = x;
	r->y0 = y;
	r->x1 = x + width;
	r->y1 = y + 8;
}

static void M_TextBg_Box (int x0, int y0, int x1, int y1)
{
	menubg_frame_t	*f = M_TextBg_Recording ();
	menubg_rect_t	*r;

	if (!f || f->nboxes >= MENUBG_MAXBOXES)
		return;
	r = &f->boxes[f->nboxes++];
	r->x0 = x0;
	r->y0 = y0;
	r->x1 = x1;
	r->y1 = y1;
}

/* The glyph rows, padded and merged into blocks that do not overlap.
 * Returns the number of blocks written to out. */
static int M_TextBg_Blocks (const menubg_rect_t *in, int n, menubg_rect_t *out, int maxout)
{
	menubg_rect_t	sorted[MENUBG_MAXRECTS], t, *b;
	int		i, j, nout = 0;

	if (n > MENUBG_MAXRECTS)
		n = MENUBG_MAXRECTS;
	for (i = 0; i < n; i++)
	{
		t = in[i];
		for (j = i; j > 0 && sorted[j - 1].y0 > t.y0; j--)
			sorted[j] = sorted[j - 1];
		sorted[j] = t;
	}
	for (i = 0; i < n; i++)
	{
		t.x0 = sorted[i].x0 - MENUBG_PADX;
		t.y0 = sorted[i].y0 - MENUBG_PADY;
		t.x1 = sorted[i].x1 + MENUBG_PADX;
		t.y1 = sorted[i].y1 + MENUBG_PADY;
		b = nout ? &out[nout - 1] : NULL;
		if (b && t.y0 <= b->y1)
		{
			if (t.x0 < b->x0) b->x0 = t.x0;
			if (t.x1 > b->x1) b->x1 = t.x1;
			if (t.y1 > b->y1) b->y1 = t.y1;
			continue;
		}
		if (nout >= maxout)
			break;
		out[nout++] = t;
	}
	return nout;
}

static void M_TextBg_ClearDimmed (void)
{
	menubg_dimmed = false;
}

static void M_TextBg_Dimmed (int x0, int y0, int x1, int y1)
{
	menubg_dimmed = true;
	menubg_dimmed_rect.x0 = x0;
	menubg_dimmed_rect.y0 = y0;
	menubg_dimmed_rect.x1 = x1;
	menubg_dimmed_rect.y1 = y1;
}

static void M_TextBg_FillRect (int x0, int y0, int x1, int y1)
{
	if (x1 > x0 && y1 > y0)
		Draw_FillAlpha (x0, y0, x1 - x0, y1 - y0, 0.0f, 0.0f, 0.0f,
				MENUBG_ALPHA * CLAMP(0.0f, scr_menubgalpha.value, 1.0f));
}

/* b minus the dimmed area: up to four pieces that do not overlap each other
 * or it -- the full-width bands above and below, then left and right of it
 * between them. */
static void M_TextBg_Fill (const menubg_rect_t *b)
{
	const menubg_rect_t	*d = &menubg_dimmed_rect;
	int			y0, y1;

	if (!menubg_dimmed || d->x0 >= b->x1 || d->x1 <= b->x0 || d->y0 >= b->y1 || d->y1 <= b->y0)
	{
		M_TextBg_FillRect (b->x0, b->y0, b->x1, b->y1);
		return;
	}
	y0 = q_max (b->y0, d->y0);
	y1 = q_min (b->y1, d->y1);
	M_TextBg_FillRect (b->x0, b->y0, b->x1, y0);
	M_TextBg_FillRect (b->x0, y1, b->x1, b->y1);
	M_TextBg_FillRect (b->x0, y0, q_min (b->x1, d->x0), y1);
	M_TextBg_FillRect (q_max (b->x0, d->x1), y0, b->x1, y1);
}

/* Start of one dispatch level of M_Draw, in CANVAS_MENU: lay down the
 * panels this level recorded last frame, if it was drawing the same menu,
 * and start recording this frame's. */
static void M_TextBg_Begin (int state)
{
	menubg_rect_t	blocks[MENUBG_MAXRECTS];
	menubg_frame_t	*last;
	qboolean	panel = (M_MenuBgStyle () == MENUBG_STYLE_PANEL);
	int		i, n;

	menubg_level++;
	if (menubg_level >= MENUBG_LEVELS)
		return;
	last = &menubg_last[menubg_level];
	if ((panel || scr_menubg.integer) && scr_menubgalpha.value > 0.0f && last->state == state)
	{
		n = M_TextBg_Blocks (last->rects, last->nrects, blocks, MENUBG_MAXRECTS);
		if (panel && n > 1)
		{
			/* One rectangle: blocks never overlap, so their bounding
			 * box covers each exactly once. */
			for (i = 1; i < n; i++)
			{
				if (blocks[i].x0 < blocks[0].x0) blocks[0].x0 = blocks[i].x0;
				if (blocks[i].y0 < blocks[0].y0) blocks[0].y0 = blocks[i].y0;
				if (blocks[i].x1 > blocks[0].x1) blocks[0].x1 = blocks[i].x1;
				if (blocks[i].y1 > blocks[0].y1) blocks[0].y1 = blocks[i].y1;
			}
			n = 1;
		}
		for (i = 0; i < n; i++)
			M_TextBg_Fill (&blocks[i]);
	}
	menubg_cur[menubg_level].state = state;
	menubg_cur[menubg_level].nrects = 0;
	menubg_cur[menubg_level].nboxes = 0;
}

static void M_TextBg_End (void)
{
	if (menubg_level >= 0 && menubg_level < MENUBG_LEVELS)
		menubg_last[menubg_level] = menubg_cur[menubg_level];
	menubg_level--;
}

/* What M_Draw is drawing is one of the Quake menus (#1227): the text and
 * the box come from Quake's conchars and box art.  Set per dispatch level in
 * M_Draw and false outside it, so text printed elsewhere stays Hexen II's. */
static qboolean	m_quakestyle;

/* A Hexen II menu glyph as Quake's conchars numbers it.  Hexen II's second
 * 256 glyphs are its menu face (M_Print's default), Quake's top 128 its
 * coloured one, and a character M_Print was handed with the high bit set
 * comes out the other way round, as in Quake's own M_Print ((*str)+128):
 * the quit prompt's "Yes" and "No" lead with a white letter that way.  The
 * slider pieces line up too, 256-259 there and 128-131 here. */
static int M_QuakeGlyph (int num)
{
	return MQ_GLYPH (num);
}

static void M_QuakeCharacter (int x, int y, int num)
{
	qpic_t	*conchars = MQ_Conchars ();

	if (conchars)
		Draw_PicCharacter (x, y, conchars, M_QuakeGlyph (num));
	else
		Draw_Character (x, y, num);
}

/*
================
M_DrawCharacter

Draws one solid graphics character, centered, on line
================
*/
void M_DrawCharacter (int cx, int line, int num)
{
	if ((num & 127) != ' ')
		M_TextBg_Span (cx + M_CenterOfs(), line, 8);
	if (m_quakestyle)
		M_QuakeCharacter (cx + M_CenterOfs(), line, num);
	else
		Draw_Character (cx + M_CenterOfs(), line, num);
}

void M_Print (int cx, int cy, const char *str)
{
	int charset_offset = 256; 
	
	while (*str)
	{
		if (str[0] == '\\' && str[1] == '1')
		{
			charset_offset = 0;
			str += 2;
		}
		else if (str[0] == '\\' && str[1] == '2')
		{
			charset_offset = 128;
			str += 2;
		}
		else if (str[0] == '\\' && str[1] == '3')
		{
			charset_offset = 256;
			str += 2;
		}
		else if (str[0] == '\\' && str[1] == '4')
		{
			charset_offset = 384;
			str += 2;
		}
		else
		{
			M_DrawCharacter(cx, cy, ((unsigned char)(*str)) + charset_offset);
			str++;
			cx += 8;
		}
	}
}

void M_PrintWhite (int cx, int cy, const char *str)
{
	while (*str)
	{
		M_DrawCharacter (cx, cy, (unsigned char)*str);
		str++;
		cx += 8;
	}
}

void M_DrawTransPic (int x, int y, qpic_t *pic)
{
	Draw_TransPic (x + M_CenterOfs(), y, pic);
}

void M_DrawPic (int x, int y, qpic_t *pic)
{
	Draw_Pic (x + M_CenterOfs(), y, pic);
}

static void M_DrawTransPicCropped (int x, int y, qpic_t *pic)
{
	Draw_TransPicCropped (x + M_CenterOfs(), y, pic);
}

static byte translationTable[256];


/* Quake's box in the Quake menus (#1227): the pieces have the same names and
 * sizes in both games. */
static qpic_t *M_BoxPic (const char *name)
{
	qpic_t	*p = m_quakestyle ? MQ_CachePic (name) : NULL;

	return p ? p : Draw_CachePic (name);
}

void M_DrawTextBox (int x, int y, int width, int lines)
{
	qpic_t	*p, *tm, *bm;
	int		cx, cy;
	int		n;

	// draw left side
	cx = x;
	cy = y;
	p = M_BoxPic ("gfx/box_tl.lmp");
	M_DrawTransPic (cx, cy, p);
	p = M_BoxPic ("gfx/box_ml.lmp");
	for (n = 0; n < lines; n++)
	{
		cy += 8;
		M_DrawTransPic (cx, cy, p);
	}
	p = M_BoxPic ("gfx/box_bl.lmp");
	M_DrawTransPic (cx, cy+8, p);

	// draw middle
	cx += 8;
	tm = M_BoxPic ("gfx/box_tm.lmp");
	bm = M_BoxPic ("gfx/box_bm.lmp");
	while (width > 0)
	{
		cy = y;
		M_DrawTransPic (cx, cy, tm);
		p = M_BoxPic ("gfx/box_mm.lmp");
		for (n = 0; n < lines; n++)
		{
			cy += 8;
			if (n == 1)
				p = M_BoxPic ("gfx/box_mm2.lmp");
			M_DrawTransPic (cx, cy, p);
		}
		M_DrawTransPic (cx, cy+8, bm);
		width -= 2;
		cx += 16;
	}

	// draw right side
	cy = y;
	p = M_BoxPic ("gfx/box_tr.lmp");
	M_DrawTransPic (cx, cy, p);
	p = M_BoxPic ("gfx/box_mr.lmp");
	for (n = 0; n < lines; n++)
	{
		cy += 8;
		M_DrawTransPic (cx, cy, p);
	}
	p = M_BoxPic ("gfx/box_br.lmp");
	M_DrawTransPic (cx, cy+8, p);

	M_TextBg_Box (x + M_CenterOfs(), y, cx + 8 + M_CenterOfs(), cy + 16);
}

//=============================================================================

static int m_save_demonum;

/*
================
M_ToggleMenu_f
================
*/
void M_ToggleMenu_f (void)
{
	keydest_t dest = Key_GetDest();

	m_entersound = true;

	if (dest & key_menu)
	{
		if (m_state != m_main)
		{
			LogoTargetPercent = TitleTargetPercent = 1;
			LogoPercent = TitlePercent = 0;
			M_Menu_Main_f ();
			return;
		}
		/* Nothing to go back to: no world (the console would be forced
		 * up, which is all "the game" is then) and no demo.  Stay on the
		 * menu, so the console key and Esc stop bouncing the player
		 * between the menu and a console that cannot close (GitHub #92:
		 * after a failed map load).  At startup the attract demo is the
		 * thing to go back to, and it still is. */
		if (con_forcedup && !cls.demoplayback)
			return;
		Key_SetDest (key_game);
		m_state = m_none;
		Sbar_Changed ();
		return;
	}
	if (dest == key_console)
	{
		Con_ToggleConsole_f ();
	}
	else
	{
		LogoTargetPercent = TitleTargetPercent = 1;
		/* Only reset scroll if menu wasn't already showing —
		 * avoids a one-frame flash when title is already visible
		 * (e.g., pressing escape during boot demo). */
		if (m_state == m_none)
		{
			LogoPercent = TitlePercent = 0;
		}
		M_Menu_Main_f ();
	}
}

// Note: old version of demo has bigfont.lmp, not bigfont2.lmp
#define	BIGCHAR_FONT_FILE0	"gfx/menu/bigfont.lmp"
#define	BIGCHAR_FONT_FILE	"gfx/menu/bigfont2.lmp"
#define	BIGCHAR_WIDTH_FILE	"gfx/menu/fontsize.lmp"

static char	BigCharWidth[27][27];

static void M_BuildBigCharWidth (void)
{
	qpic_t		*p;
	byte		*source;
	int	ypos, xpos;
	int	numA, numB;
	int	biggestX, adjustment;
	char	After[20], Before[20];

	p = (qpic_t *)FS_LoadTempFile (BIGCHAR_FONT_FILE, NULL);
	if (!p) p = (qpic_t *)FS_LoadTempFile (BIGCHAR_FONT_FILE0, NULL);
	if (!p)
		Sys_Error ("Failed to load %s", BIGCHAR_FONT_FILE);
	SwapPic(p);

	for (numA = 0; numA < 27; numA++)
	{
		memset (After, 20, sizeof(After));
		source = p->data + ((numA % 8) * 20) + (numA / 8 * p->width * 20);
		biggestX = 0;

		for (ypos = 0; ypos < 19; ypos++)
		{
			for (xpos = 0; xpos < 19; xpos++, source++)
			{
				if (*source)
				{
					After[ypos] = xpos;
					if (xpos > biggestX)
						biggestX = xpos;
				}
			}
			source += (p->width - 19);
		}
		biggestX++;

		for (numB = 0; numB < 27; numB++)
		{
			memset (Before, 0, sizeof(Before));
			source = p->data + ((numB % 8) * 20) + (numB / 8 * p->width * 20);
			adjustment = 0;

			for (ypos = 0; ypos < 19; ypos++)
			{
				for (xpos = 0; xpos < 19; xpos++, source++)
				{
					if (!(*source))
					{
						Before[ypos]++;
					}
					else
						break;
				}
				source += (p->width - xpos);
			}

			while (1)
			{
				for (ypos = 0; ypos < 19; ypos++)
				{
					if (After[ypos] - Before[ypos] >= 15)
						break;
					Before[ypos]--;
				}
				if (ypos < 19)
					break;
				adjustment--;
			}
			BigCharWidth[numA][numB] = adjustment + biggestX;
		}
	}

	FS_CreatePath(FS_MakePath(FS_USERDIR, NULL, BIGCHAR_WIDTH_FILE));
	FS_WriteFile (BIGCHAR_WIDTH_FILE, BigCharWidth, sizeof(BigCharWidth));
}

static int M_DrawBigCharacter (int x, int y, int num, int numNext)
{
	int		add;

	if (num == ' ')
		return 32;

	if (num == '/')
		num = 26;
	else
		num -= 65;

	if (num < 0 || num >= 27)	// only a-z and /
		return 0;

	if (numNext == '/')
		numNext = 26;
	else
		numNext -= 65;

	Draw_BigCharacter (x, y, num);

	if (numNext < 0 || numNext >= 27)
		return 0;

	add = 0;
	if (num == (int)'C'-65 && numNext == (int)'P'-65)
		add = 3;

	return BigCharWidth[num][numNext] + add;
}

static void M_DrawBigString(int x, int y, const char *string)
{
	x += M_CenterOfs();

	while (*string)
	{
		x += M_DrawBigCharacter(x, y, string[0], string[1]);
		++string;
	}
}


static void M_ScrollTitleAt (const char *name, int top)
{
	qpic_t			*p;
	float		delta;
	int		finaly;
	static const char	*LastName = "";
	static qboolean		CanSwitch = true;

	if (TitlePercent < TitleTargetPercent)
	{
		delta = ((TitleTargetPercent-TitlePercent)/0.5)*host_frametime;
		if (delta < 0.004)
			delta = 0.004;
		TitlePercent += delta;
		if (TitlePercent > TitleTargetPercent)
		{
			TitlePercent = TitleTargetPercent;
		}
	}
	else if (TitlePercent > TitleTargetPercent)
	{
		delta = ((TitlePercent-TitleTargetPercent)/0.15)*host_frametime;
		if (delta < 0.02)
			delta = 0.02;
		TitlePercent -= delta;
		if (TitlePercent <= TitleTargetPercent)
		{
			TitlePercent = TitleTargetPercent;
			CanSwitch = true;
		}
	}

	if (LogoPercent < LogoTargetPercent)
	{
		/*
		delta = ((LogoTargetPercent-LogoPercent)/1.1)*host_frametime;
		if (delta < 0.0015)
			delta = 0.0015;
		*/
		delta = ((LogoTargetPercent-LogoPercent)/.15)*host_frametime;
		if (delta < 0.02)
			delta = 0.02;
		LogoPercent += delta;
		if (LogoPercent > LogoTargetPercent)
			LogoPercent = LogoTargetPercent;
	}

	if (q_strcasecmp(LastName,name) != 0 && TitleTargetPercent != 0)
		TitleTargetPercent = 0;

	if (CanSwitch)
	{
		LastName = name;
		CanSwitch = false;
		TitleTargetPercent = 1;
	}

	p = Draw_CachePic(LastName);
	finaly = ((float)(top + p->height) * TitlePercent) - p->height;
	M_DrawTransPicCropped( (320-p->width)/2, finaly , p);

	if (m_state != m_keys && m_state != m_advanced)
	{
		p = Draw_CachePic("gfx/menu/hplaque.lmp");
		finaly = ((float)(top + p->height) * LogoPercent) - p->height;
		M_DrawTransPicCropped(10, finaly, p);
	}
}

void ScrollTitle (const char *name)
{
	M_ScrollTitleAt (name, 0);
}


//=============================================================================
/* MAIN MENU */

static int	m_main_cursor;
#define	MAIN_ITEMS	7

static char	old_bgmtype[20];	// S.A
/* Snapshotted alongside old_bgmtype: the MIDI ONLY <-> ALL CODECS menu item
 * only flips bgm_extmusic and leaves bgmtype at "midi", so watching the
 * bgmtype string alone never noticed that change and the music was not
 * refreshed until the next level load.  The snapshot is the boolean the music
 * code reads (bgm_extmusic.value != 0), not .integer: a console-set 0.5 plays
 * external music but truncates to 0.  -1 = nothing snapshotted, matching
 * old_bgmtype[0] == 0.  uhexen2-3j53. */
static int	old_extmusic = -1;


/* The `menu_main' command.  Ironwail's cl_startmenu 0 means "do not start at
 * the menu", and in Hexen II it is hexen.rc that starts there, so the command
 * stands down while the startup script runs.  GitHub #273. */
static void M_Menu_Main_Cmd_f (void)
{
	if (host_startup_script && !cl_startmenu.integer)
		return;
	M_Menu_Main_f ();
}

void M_Menu_Main_f (void)
{
	// Deactivate the mouse when the menus are drawn
	menu_disabled_mouse = true;
	/* Reached from a submenu too, where no Key_SetDest transition fires;
	 * with ui_mouse off the menus leave the mouse captured (#91). */
	if (IN_MenuOwnsPointer ())
		IN_DeactivateMouse ();

	if (!(Key_GetDest() & key_menu))
	{
		m_save_demonum = cls.demonum;
		cls.demonum = -1;
	}
	Key_SetDest (key_menu);
	m_state = m_main;
	m_entersound = true;
}


/*
================
M_RendererName

The renderer this build actually runs, for the main-menu footer.  Keyed off the
same macros quakeinc.h keys its header set off, because gl_renderer_caps only
exists on the GLQUAKE side of that split.
================
*/
static const char *M_RendererName (void)
{
#if defined(WEBSOFT)
	return "Software 8bpp";
#elif defined(GLQUAKE)
	return gl_renderer_caps.profile_name ? gl_renderer_caps.profile_name
					     : "OpenGL";
#else
	return "Unknown renderer";
#endif
}


/* Mods run only on the full game (FS_Init's -game gate, Host_Game_f's). */
static qboolean M_ModsAvailable (void)
{
	return (gameflags & (GAME_REGISTERED|GAME_REGISTERED_OLD)) != 0;
}

enum { MAIN_FIRST_ROW = 60 };

static int M_MainHover (int first)
{
	int	row = M_MouseToMenuItem (menu_mouse_y, first, 20, MAIN_ITEMS);

	if (row >= 0)
		m_main_cursor = row;
	return row;
}

static void M_Main_Draw (void)
{
	int		f;
	const int	first = MAIN_FIRST_ROW;

	if (m_quakestyle)
	{
		M_QMain_Draw ();
		return;
	}

	ScrollTitle ("gfx/menu/title0.lmp");
	M_DrawBigString (72, first, "SINGLE PLAYER");
	M_DrawBigString (72, first + 20, "MULTIPLAYER");
	M_DrawBigString (72, first + 40, "OPTIONS");
	/* The demo cannot run mods: FS_Init refuses -game and Host_Game_f the
	 * game command without the full game.  Show the row dimmed and say why
	 * beside it, rather than offer a menu whose every choice fails.
	 * GitHub #171. */
	if (!M_ModsAvailable ())
		Draw_SetCharacterAlpha (0.35f);
	M_DrawBigString (72, first + 60, "MODS");
	if (!M_ModsAvailable ())
	{
		Draw_SetCharacterAlpha (1.0f);
		M_Print (164, first + 66, "needs full game");
	}
	M_DrawBigString (72, first + 80, "HELP");
	M_DrawBigString (72, first + 100, "INTRO");
	M_DrawBigString (72, first + 120, "QUIT");

	M_MainHover (first);

	f = (int)(realtime * 10)%8;
	M_DrawTransPicCropped (43, first - 6 + m_main_cursor * 20, Draw_CachePic( va("gfx/menu/menudot%i.lmp", f+1 ) ) );

	/* Which renderer this binary is.  The three client configurations are
	 * indistinguishable on screen until something is wrong, and a bug report
	 * that says "the water looks flat" is a different bug on each of them.
	 *
	 * Mirrors the version watermark Draw_ConsoleVersionInfo pins to the
	 * bottom-right (gl_draw.c), so the two boot-time identifiers sit at
	 * opposite ends of the same baseline.  That means the console canvas,
	 * not CANVAS_MENU: the menu canvas is only 320 wide and centred, so
	 * drawing here would land the label mid-screen on anything widescreen.
	 * Same 11px inset and 14px lift off the bottom as the watermark, and
	 * the same |0x100 charset. */
	{
		const char *r = M_RendererName();
		int i, y = vid.height - 14;	/* CANVAS_DEFAULT extent (a5nn.37) */

		/* The watermark at the other end of this line starts here (its
		 * own x, clamped like Draw_ConsoleVersionInfo clamps it).  On a
		 * narrow framebuffer -- the software renderer's 320 -- the two
		 * met in the middle and printed over each other; the watermark
		 * names the build, so the renderer tag is the one that yields.
		 * GitHub #441. */
		int wm_x = vid.width - ((int)strlen (ENGINE_WATERMARK) * 8 + 11);
		if (wm_x < 11)
			wm_x = 11;

		/* At 320x200 the menu canvas is the whole screen and this would
		 * print over QUIT: the menu wins.  GitHub #135. */
		if (!Draw_MenuReachesLine (y) && 11 + (int)strlen (r) * 8 + 8 <= wm_x)
		{
			GL_SetCanvas (CANVAS_DEFAULT);
			for (i = 0; r[i]; i++)
				Draw_Character (11 + i*8, y, r[i] | 0x100);
			GL_SetCanvas (CANVAS_MENU);
		}
	}
}


static void M_Main_Key (int key)
{
	/* Leaving the menu is the same in Quake's (#1227). */
	if (key != K_ESCAPE && M_QuakeMenus ())
	{
		M_QMain_Key (key);
		return;
	}

	switch (key)
	{
	case K_ESCAPE:
		/* Nothing to leave the menu for: no world, so the console would be
		 * forced up and that is all "the game" is, and no demo to restart.
		 * Stay here, so Esc and the console key stop bouncing the player
		 * between this menu and a console that cannot close (GitHub #92,
		 * after a failed map load).  At startup the demo loop is queued
		 * (m_save_demonum), and Esc still goes back to it. */
		if (con_forcedup && !cls.demoplayback && m_save_demonum == -1)
			break;
		// leaving the main menu, reactivate mouse - S.A.
		menu_disabled_mouse = false;
		IN_ActivateMouse ();
		// and check we haven't changed the music type
		if (old_bgmtype[0] != 0 &&
		    (strcmp(old_bgmtype,bgmtype.string) != 0 ||
		     old_extmusic != (bgm_extmusic.value != 0)))
			CL_PlayMapMusic ();
		old_bgmtype[0] = 0;
		old_extmusic = -1;
		Key_SetDest (key_game);
		m_state = m_none;
		Sbar_Changed ();
		cls.demonum = m_save_demonum;
		if (cls.demonum != -1 && !cls.demoplayback && cls.state != ca_connected)
			CL_NextDemo ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		if (++m_main_cursor >= MAIN_ITEMS)
			m_main_cursor = 0;
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		if (--m_main_cursor < 0)
			m_main_cursor = MAIN_ITEMS - 1;
		break;

	case K_ENTER:
		m_entersound = true;

		switch (m_main_cursor)
		{
		case 0:
			M_Menu_SinglePlayer_f ();
			break;

		case 1:
			M_Menu_MultiPlayer_f ();
			break;

		case 2:
			M_Menu_Options_f ();
			break;

		case 3:
			if (!M_ModsAvailable ())
			{
				/* Dimmed, with the reason drawn under it; Enter does
				 * nothing rather than open a menu that cannot work. */
				m_entersound = false;
				break;
			}
			M_Menu_Mods_f ();
			break;

		case 4:
			M_Menu_Help_f ();
			break;

		case 5:
			SDL_MinimizeWindow (VID_GetWindow());
			Sys_OpenURL ("https://www.youtube.com/watch?v=3bJcIeH5r38&t=141s");
			break;

		case 6:
			M_Menu_Quit_f ();
			break;
		}
	}
}


//=============================================================================
/* DIFFICULTY MENU */

static void M_Menu_Difficulty_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_difficulty;
}

static int	m_diff_cursor;
static int	m_enter_portals = 0;
static qboolean	m_diff_quake;	/* Quake's skill names, no class first */
#define	DIFF_ITEMS	NUM_DIFFLEVELS

static void M_Difficulty_Draw (void)
{
	int	f, i;

	ScrollTitle("gfx/menu/title5.lmp");

	if (m_diff_quake)
	{
		for (i = 0; i < NUM_DIFFLEVELS; ++i)
			M_DrawBigString (72, 60 + (i * 20), QuakeSkillNames[i]);
		goto cursor;
	}

	setup_class = Game_SetupClass (cl_playerclass.integer) - 1;

	for (i = 0; i < NUM_DIFFLEVELS; ++i)
		M_DrawBigString (72, 60 + (i * 20), game_classes[setup_class].difficulty[i]);

cursor:
	{ int h = M_MouseToMenuItem(menu_mouse_y, 60, 20, DIFF_ITEMS); if (h >= 0) m_diff_cursor = h; }
	f = (int)(realtime * 10)%8;
	M_DrawTransPic (43, 54 + m_diff_cursor * 20, Draw_CachePic(va("gfx/menu/menudot%i.lmp", f+1)) );
}

static void M_NewMissionPackGame (void)
{
/* running a new single player mission pack game through
 * the menu system starts intermission screen #12, first.
 * when the user hits a key, Key_Event () gets us out of
 * the intermission by running the keep1 map.
 */
	Key_SetDest (key_game);
	cls.demonum = m_save_demonum;
	CL_SetupIntermission (12);
/* make sure the mouse is active, so that pressing a mouse
 * button can be captured by Key_Event (see above.) */
	menu_disabled_mouse = false;
	IN_ActivateMouse ();
}

static void M_Difficulty_Key (int key)
{
	switch (key)
	{
	case K_LEFTARROW:
	case K_RIGHTARROW:
		break;
	case K_ESCAPE:
		if (m_diff_quake)
			M_Menu_SinglePlayer_f ();
		else
			M_Menu_Class_f ();
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		if (++m_diff_cursor >= DIFF_ITEMS)
			m_diff_cursor = 0;
		break;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		if (--m_diff_cursor < 0)
			m_diff_cursor = DIFF_ITEMS - 1;
		break;
	case K_ENTER:
		Cvar_SetValue ("skill", m_diff_cursor);
		m_entersound = true;
		m_state = m_none;
		if (m_enter_portals)
		{
			M_NewMissionPackGame ();
			return;
		}
		Cbuf_AddText ("wait\n"); /* make m_none to really work */

		//Launch the old mission (on a custom map if so specificied in the command line)
		int i = COM_CheckParm("-startold");
		const char *map = Game_StartMap (false, i && i < com_argc - 1 ? com_argv[i + 1] : NULL,
						 M_QuakeStartMap (NULL), startmap.string);
		Cbuf_AddText (va("map %s\n", map));

		break;
	default:
		Key_SetDest (key_game);
		m_state = m_none;
		break;
	}
}


//=============================================================================
/* CLASS CHOICE MENU */

static int	class_flag;

static void M_Menu_Class_f (void)
{
	class_flag = 0;
	m_diff_quake = false;
	Key_SetDest (key_menu);
	m_state = m_class;
}

static void M_Menu_Class2_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_class;
	class_flag = 1;
}

static int	m_class_cursor;

static int M_ClassLimit (void)
{
	return Game_ClassLimit (!DISALLOW_DEMONESS_IN_OLD_GAME || m_enter_portals);
}

static void M_Class_Draw (void)
{
	int	i, f = M_ClassLimit ();

	if (m_class_cursor >= f)
		m_class_cursor = 0;

	ScrollTitle("gfx/menu/title2.lmp");
	for (i = 0; i < f; ++i)
		M_DrawBigString (72, 60 + (i * 20), game_classes[i].title);

	{ int h = M_MouseToMenuItem(menu_mouse_y, 60, 20, f); if (h >= 0) m_class_cursor = h; }
	f = (int)(realtime * 10)%8;
	M_DrawTransPic (43, 54 + m_class_cursor * 20, Draw_CachePic(va("gfx/menu/menudot%i.lmp", f+1)) );

	M_DrawPic (251, 54 + 21, Draw_CachePicNoTrans (va("gfx/cport%d.lmp", m_class_cursor + 1)));
	M_DrawTransPic (242, 54, Draw_CachePic ("gfx/menu/frame.lmp"));
}

static void M_Class_Key (int key)
{
	int	f = M_ClassLimit ();

	switch (key)
	{
	case K_LEFTARROW:
	case K_RIGHTARROW:
		break;
	case K_ESCAPE:
		M_Menu_SinglePlayer_f ();
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		m_class_cursor = Game_NextClass (m_class_cursor + 1, 1, f) - 1;
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		m_class_cursor = Game_NextClass (m_class_cursor + 1, -1, f) - 1;
		break;

	case K_ENTER:
		Cbuf_AddText ( va ("playerclass %d\n", m_class_cursor+1) );
		m_entersound = true;
		if (!class_flag)
		{
			M_Menu_Difficulty_f();
		}
		else
		{
			Key_SetDest (key_game);
			m_state = m_none;
		}
		break;
	default:
		Key_SetDest (key_game);
		m_state = m_none;
		break;
	}
}


//=============================================================================
/* SINGLE PLAYER MENU */

#define SINGLEPLAYER_ITEMS	3
#define	SP_PORTALS_ITEMS	2

static int	m_singleplayer_cursor;

/* Rows in the menu: NEW, LOAD, SAVE, the two Portals rows when it is
 * loaded, then LEVELS, the maps browser (Ironwail's Single Player "Levels"
 * entry; uhexen2-4hpt).  LEVELS is always the last row. */
static int M_SinglePlayer_Items (void)
{
	return SINGLEPLAYER_ITEMS + (Game_HasPortals () ? SP_PORTALS_ITEMS : 0) + 1;
}
#define SP_LEVELS_ROW	(M_SinglePlayer_Items () - 1)

static void M_Menu_SinglePlayer_f (void)
{
	/* The row count follows GAME_PORTALS, which a gamedir change flips. */
	if (m_singleplayer_cursor >= M_SinglePlayer_Items ())
		m_singleplayer_cursor = 0;
	Key_SetDest (key_menu);
	m_state = m_singleplayer;
	m_entersound = true;
	Cvar_Set ("timelimit", "0");		//put this here to help play single after dm
}

static void M_SinglePlayer_Draw (void)
{
	int	f;
	qboolean mod = Game_PortalsMod ();

	if (m_quakestyle)
	{
		M_QSinglePlayer_Draw ();
		return;
	}

	ScrollTitle("gfx/menu/title1.lmp");

	if (mod)
		M_DrawBigString (72, 60 + (0 * 20), "START W/ INTRO");
	else if (Game_HasPortals ())
		M_DrawBigString (72, 60 + (0 * 20), "NEW MISSION");
	else
		M_DrawBigString (72, 60 + (0 * 20), "NEW GAME");

	M_DrawBigString (72, 60 + (1 * 20), "LOAD");
	M_DrawBigString (72, 60 + (2 * 20), "SAVE");

	if (Game_HasPortals ())
	{
		M_DrawBigString (72, 60 + (3 * 20), mod ? "START" : "OLD MISSION");
		M_DrawBigString (72, 60 + (4 * 20), mod ? "MOD INTRO" : "PORTALS INTRO");
	}
	M_DrawBigString (72, 60 + (SP_LEVELS_ROW * 20), "LEVELS");

	/* Mouse hover */
	{
		int hover = M_MouseToMenuItem(menu_mouse_y, 60, 20, M_SinglePlayer_Items ());
		if (hover >= 0)
			m_singleplayer_cursor = hover;
	}

	f = (int)(realtime * 10)%8;
	M_DrawTransPic (43, 54 + m_singleplayer_cursor * 20, Draw_CachePic(va("gfx/menu/menudot%i.lmp", f+1)) );
}


static void M_SinglePlayer_Key (int key)
{
	if (M_QuakeMenus ())
	{
		M_QSinglePlayer_Key (key);
		return;
	}

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		if (++m_singleplayer_cursor >= M_SinglePlayer_Items ())
			m_singleplayer_cursor = 0;
		break;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		if (--m_singleplayer_cursor < 0)
			m_singleplayer_cursor = M_SinglePlayer_Items () - 1;
		break;
	case K_ENTER:
		m_entersound = true;
		m_enter_portals = 0;
		/* Before the switch: without Portals LEVELS is row 3, which the
		 * switch treats as OLD MISSION. */
		if (m_singleplayer_cursor == SP_LEVELS_ROW)
		{
			M_Menu_Maps_f ();
			break;
		}
		switch (m_singleplayer_cursor)
		{
		case 0:
			if (Game_HasPortals ())
				m_enter_portals = 1;
		case 3:
			if (sv.active)
			{
				M_Confirm (CONFIRM_NEWGAME,
					   "Are you sure you want to\nstart a new game?\n");
				break;
			}
			M_ConfirmAction (CONFIRM_NEWGAME);
			break;

		case 1:
			M_Menu_Load_f ();
			break;

		case 2:
			M_Menu_Save_f ();
			break;
		case 4:
			if (Game_HasPortals ())
			{
				Key_SetDest (key_game);
				Cbuf_AddText("playdemo t9\n");
			}
			break;
		}
	}
}

//=============================================================================
/* LOAD/SAVE MENU */

static int		load_cursor;		// 0 < load_cursor < MAX_SAVEGAMES

static char	m_filenames[MAX_SAVEGAMES][SAVEGAME_COMMENT_LENGTH+1];
static char	savefile[MAX_OSPATH];
static int		loadable[MAX_SAVEGAMES];

/*
==================
M_Prompt_Open

Every prompt with answer rows calls this as it goes up.  The rows are not
drawn yet, and the pointer is wherever the last menu left it.
==================
*/
static void M_Prompt_Open (void)
{
	m_confirm_hint_y = -1;
	m_prompt_motions = menu_mouse_motions;
}

/*
==================
M_Prompt_Aimed

True once the pointer has moved since the prompt went up.  A prompt can appear
under a resting pointer: the sixth save slot is drawn exactly where "Press y to
confirm" lands, so Delete on a hovered save puts yes under the pointer.  A
click that was never aimed at an answer must not give one, so until the
pointer moves the rows neither highlight nor answer.

Moves are counted, not inferred from menu_mouse_x/y: that position is only as
fresh as the last event the menu saw, and a click refreshes it.  After the
pointer moved while the game owned input, the click itself would look like a
move and answer.
==================
*/
static qboolean M_Prompt_Aimed (void)
{
	return menu_mouse_motions != m_prompt_motions;
}

/*
==================
M_Confirm

Put a yes/no question on screen as the m_confirm menu state.  The caller
returns at once; M_ConfirmKey runs the action through M_ConfirmAction if the
answer is yes, on whatever later frame it arrives.
==================
*/
static void M_Confirm (confirm_action_t action, const char *question)
{
	m_confirm_action = action;
	m_confirm_cursor = load_cursor;
	m_confirm_text = question;
	m_confirm_prevstate = m_state;
	M_Prompt_Open ();
	m_state = m_confirm;
	m_entersound = true;
}

/*
==================
M_Confirm_HitKey

The answer a pointer at (vx, vy) in menu canvas units is resting on: 'y' on the
confirm row, 'n' on the cancel row, 0 anywhere else.
==================
*/
static int M_Confirm_HitKey (int vx, int vy)
{
	if (m_confirm_hint_y < 0 || vx < m_confirm_hint_x0 || vx >= m_confirm_hint_x1)
		return 0;
	if (m_confirm_hint_inline)
	{
		if (vy < m_confirm_hint_y || vy >= m_confirm_hint_y + 8)
			return 0;
		return vx < m_confirm_hint_xmid ? 'y' : 'n';
	}
	if (vy >= m_confirm_hint_y && vy < m_confirm_hint_y + 8)
		return 'y';
	if (vy >= m_confirm_hint_y + 8 && vy < m_confirm_hint_y + 16)
		return 'n';
	return 0;
}

/*
==================
M_Confirm_ClickKey

What a K_MOUSE1 means while a prompt is up, as the key to hand M_ConfirmKey
or M_Quit_Key, or 0 to drop it.  Everywhere else in the menus a click is Enter;
here Enter is yes, so a stray click would delete a save, end the game or quit.

  touch    the web overlay's attack button: a deliberate accept, like gamepad A
  pointer  a real click with a known position: it answers only if it is on an
	   answer row, and only once the pointer has been moved there
  neither  a click with ui_mouse off: there is no pointer to aim, so it is not
	   an answer
==================
*/
static int M_Confirm_ClickKey (qboolean touch, qboolean pointer, int vx, int vy)
{
	if (touch)
		return K_ENTER;
	if (!pointer || !M_Prompt_Aimed ())
		return 0;
	return M_Confirm_HitKey (vx, vy);
}

/*
==================
M_Prompt_DrawAnswers

Draw a prompt's two answer rows at y and y + 8, centred between x0 and x1, and
record that rectangle as the click target.  The row under an aimed pointer is
drawn in the question's face instead of white so it reads as a target.
ui_mouse off means no pointer, so neither row changes.
==================
*/
static void M_Prompt_DrawAnswers (int x0, int x1, int y, const char *yes, const char *no)
{
	int	hover;

	m_confirm_hint_inline = false;
	m_confirm_hint_x0 = x0;
	m_confirm_hint_x1 = x1;
	m_confirm_hint_y = y;
	hover = (ui_mouse.integer && M_Prompt_Aimed ()) ?
			M_Confirm_HitKey (M_PointerCanvasX (), M_PointerCanvasY ()) : 0;
	if (hover == 'y')
		M_Print (x0 + (x1 - x0 - (int)strlen(yes) * 8) / 2, y, yes);
	else
		M_PrintWhite (x0 + (x1 - x0 - (int)strlen(yes) * 8) / 2, y, yes);
	if (hover == 'n')
		M_Print (x0 + (x1 - x0 - (int)strlen(no) * 8) / 2, y + 8, no);
	else
		M_PrintWhite (x0 + (x1 - x0 - (int)strlen(no) * 8) / 2, y + 8, no);
}

/*
==================
M_ConfirmKey

The answer keys are the ones the quit prompt takes, K_ENTER included: M_Keydown
maps a gamepad A press to K_ENTER and B to K_ESCAPE, so a controller-only player
must be able to answer both ways.  Without K_ENTER they could cancel but never
confirm -- see uhexen2-4364 on M_Quit_Key, which had exactly that bug.
==================
*/
static void M_ConfirmKey (int key)
{
	switch (key)
	{
	case 'y':
	case 'Y':
	case K_ENTER:
	{
		confirm_action_t	action = m_confirm_action;

		m_confirm_action = CONFIRM_NONE;
		m_state = m_confirm_prevstate;	/* the action may set its own */
		M_ConfirmAction (action);
		break;
	}

	case 'n':
	case 'N':
	case K_ESCAPE:
		m_confirm_action = CONFIRM_NONE;
		m_state = m_confirm_prevstate;
		m_entersound = true;
		break;

	default:
		break;
	}
}

/* Both are wider than any question, so the box starts wide enough for these and
 * only grows if a question line is longer. */
#define	CONFIRM_HINT1	"Press y to confirm"
#define	CONFIRM_HINT2	"Press n to cancel"

/*
==================
M_ConfirmDraw

The question and the keys that answer it, in the same box the quit prompt uses.
Sized from the text, so a longer question gets a taller box rather than a
clipped one.  M_DrawTextBox counts its width in units of 8 pixels and its
height in 8-pixel rows, and adds the borders itself.
==================
*/
static void M_ConfirmDraw (void)
{
	const char	*p, *start;
	char		line[80];
	int		len, maxlen, rows;
	int		bx, by, bw, bh;

	maxlen = (int)strlen (CONFIRM_HINT1);
	if ((int)strlen (CONFIRM_HINT2) > maxlen)
		maxlen = (int)strlen (CONFIRM_HINT2);

	rows = 0;
	len = 0;
	for (p = m_confirm_text; ; p++)
	{
		if (*p != '\n' && *p != '\0')
		{
			len++;
			continue;
		}
		if (len > maxlen)
			maxlen = len;
		if (len > 0)
			rows++;
		len = 0;
		if (*p == '\0')
			break;
	}
	rows += 3;			/* a blank row, then the two hint rows */

	/* M_DrawTextBox puts an 8-pixel border either side of `width` units of 8
	 * pixels, so the box is 16 + width*8 across and 8*lines + 16 tall, not
	 * width*8 by lines*8.  M_Quit_Draw is the proof: its (0, 0, 38, 23) gives
	 * 16 + 304 = 320 across, exactly the menu screen.  Sizing the box without
	 * those borders leaves it 16 pixels off centre while the text stays centred
	 * on the screen, which reads as text that is not centred in its own box. */
	bw = 16 + (maxlen + 2) * 8;
	bh = (rows + 3) * 8;
	bx = (320 - bw) / 2;
	by = (200 - bh) / 2;
	M_DrawTextBox (bx, by, maxlen + 2, rows + 1);

	/* Centred in the box rather than on the screen: the two agree while the box
	 * is centred, and this stays right if it ever is not. */
	by += 8;
	start = m_confirm_text;
	for (p = m_confirm_text; ; p++)
	{
		if (*p != '\n' && *p != '\0')
			continue;
		len = (int)(p - start);
		if (len > 0 && len < (int)sizeof(line))
		{
			memcpy (line, start, len);
			line[len] = 0;
			M_Print (bx + (bw - len * 8) / 2, by, line);
			by += 8;
		}
		start = p + 1;
		if (*p == '\0')
			break;
	}

	/* The two answer rows are click targets across the inside of the box. */
	M_Prompt_DrawAnswers (bx + 8, bx + bw - 8, by + 8, CONFIRM_HINT1, CONFIRM_HINT2);
}

static void M_ScanSaveSlots (const char *prefix)
{
	int	i;
	char	name[MAX_OSPATH];
	FILE	*f;

	for (i = 0; i < MAX_SAVEGAMES; i++)
	{
		q_strlcpy (m_filenames[i], "--- UNUSED SLOT ---", SAVEGAME_COMMENT_LENGTH+1);
		loadable[i] = false;
		FS_MakePath_BUF (FS_USERDIR, NULL, name, sizeof(name), va("%s%i/info.dat", prefix, i));
		f = Sys_fopen (name, "r");
		if (!f)
			continue;
		loadable[i] = Host_ReadSaveTitle (f, m_filenames[i], name);
		fclose (f);
	}
}

static void M_ScanSaves (void)
{
	M_ScanSaveSlots ("s");
}

static void M_Menu_Load_f (void)
{
	m_entersound = true;
	m_state = m_load;
	Key_SetDest (key_menu);
	M_ScanSaves ();
}


static void M_Menu_Save_f (void)
{
	if (!sv.active)
		return;
	if (cl.intermission)
		return;
	if (svs.maxclients != 1)
		return;
	m_entersound = true;
	m_state = m_save;
	Key_SetDest (key_menu);
	M_ScanSaves ();
}


static void M_Load_Draw (void)
{
	int		i;

	if (m_quakestyle)
	{
		M_QLoadSave_Draw ("gfx/p_load.lmp");
		return;
	}
	ScrollTitle("gfx/menu/load.lmp");

	for (i = 0; i < MAX_SAVEGAMES; i++)
		M_Print (16, 60 + 8*i, m_filenames[i]);

	{ int h = M_MouseToMenuItem(menu_mouse_y, 60, 8, MAX_SAVEGAMES); if (h >= 0) load_cursor = h; }
// line cursor
	M_DrawCharacter (8, 60 + load_cursor*8, 12+((int)(realtime*4)&1));

	/* The delete binding is otherwise undiscoverable: nothing else on this
	 * screen mentions it, so a save could not be removed by anyone who had not
	 * been told.  Backspace is named because a keyboard with no forward-delete
	 * key -- Apple's -- has no other way to reach it.  One blank row below the
	 * list, which ends at 60 + 8*MAX_SAVEGAMES. */
	M_Print (16, 60 + 8*MAX_SAVEGAMES + 8, "Del or Backspace erases this save");
}


static void M_Save_Draw (void)
{
	int		i;

	if (m_quakestyle)
	{
		M_QLoadSave_Draw ("gfx/p_save.lmp");
		return;
	}
	ScrollTitle("gfx/menu/save.lmp");

	for (i = 0; i < MAX_SAVEGAMES; i++)
		M_Print (16, 60 + 8*i, m_filenames[i]);

	{ int h = M_MouseToMenuItem(menu_mouse_y, 60, 8, MAX_SAVEGAMES); if (h >= 0) load_cursor = h; }
// line cursor
	M_DrawCharacter (8, 60 + load_cursor*8, 12+((int)(realtime*4)&1));

	/* The delete binding is otherwise undiscoverable: nothing else on this
	 * screen mentions it, so a save could not be removed by anyone who had not
	 * been told.  Backspace is named because a keyboard with no forward-delete
	 * key -- Apple's -- has no other way to reach it.  One blank row below the
	 * list, which ends at 60 + 8*MAX_SAVEGAMES. */
	M_Print (16, 60 + 8*MAX_SAVEGAMES + 8, "Del or Backspace erases this save");
}


static void M_Load_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_SinglePlayer_f ();
		break;

	case K_DEL:
	case K_BACKSPACE:	/* Apple keyboards have no forward-delete key */
		S_LocalSound ("raven/menu2.wav");
		if (!loadable[load_cursor])
			return;
		M_Confirm (CONFIRM_DELETE_S,
			   "Are you sure you want to\ndelete this saved game?\n");
		break;

	case K_ENTER:
		S_LocalSound ("raven/menu2.wav");
		if (!loadable[load_cursor])
			return;
		m_state = m_none;
		Sbar_Changed ();
		Key_SetDest (key_game);

	// Host_Loadgame_f can't bring up the loading plaque because too much
	// stack space has been used, so do it now
		SCR_BeginLoadingPlaque ();

	// issue the load command
		Cbuf_AddText (va ("load s%i\n", load_cursor) );
		return;

	case K_UPARROW:
	case K_LEFTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor--;
		if (load_cursor < 0)
			load_cursor = MAX_SAVEGAMES-1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor++;
		if (load_cursor >= MAX_SAVEGAMES)
			load_cursor = 0;
		break;
	}
}


static void M_Save_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_SinglePlayer_f ();
		break;

	case K_DEL:
	case K_BACKSPACE:	/* Apple keyboards have no forward-delete key */
		S_LocalSound ("raven/menu2.wav");
		if (!loadable[load_cursor])
			return;
		M_Confirm (CONFIRM_DELETE_S,
			   "Are you sure you want to\ndelete this saved game?\n");
		break;

	case K_ENTER:
		m_state = m_none;
		Sbar_Changed ();
		Key_SetDest (key_game);
		Cbuf_AddText (va("save s%i\n", load_cursor));
		menu_disabled_mouse = false;
		IN_ActivateMouse ();
		return;

	case K_UPARROW:
	case K_LEFTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor--;
		if (load_cursor < 0)
			load_cursor = MAX_SAVEGAMES-1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor++;
		if (load_cursor >= MAX_SAVEGAMES)
			load_cursor = 0;
		break;
	}
}


//=============================================================================
/* MULTIPLAYER LOAD/SAVE MENU */

static void M_ScanMSaves (void)
{
	M_ScanSaveSlots ("ms");
}

static void M_Menu_MLoad_f (void)
{
	m_entersound = true;
	m_state = m_mload;
	Key_SetDest (key_menu);
	M_ScanMSaves ();
}


static void M_Menu_MSave_f (void)
{
	if (!sv.active || cl.intermission || svs.maxclients == 1)
	{
		msave_message = "Only a network server";
		msave_message2 = "can save a multiplayer game";
		message_time = realtime;
		return;
	}
	m_entersound = true;
	m_state = m_msave;
	Key_SetDest (key_menu);
	M_ScanMSaves ();
}


/*
==================
M_ConfirmAction

Run the work a confirmation was asked about.  Called inline by the caller when
the answer was known immediately, or from M_ConfirmKey when it arrived on a
later frame.
==================
*/
static void M_ConfirmAction (confirm_action_t action)
{
	switch (action)
	{
	case CONFIRM_NEWGAME:
		Key_SetDest (key_game);
		if (sv.active)
			Cbuf_AddText ("disconnect\n");
		Host_RemoveGIPFiles(NULL);
		Cbuf_AddText ("maxplayers 1\n");
		Cbuf_AddText ("coop 0\n");
		Cbuf_AddText ("deathmatch 0\n");
		{
			/* Quake's own New Game: its start map picks the skill (#997) */
			qboolean	classes;
			const char	*map = M_QuakeStartMap (&classes);

			if (map && !classes && M_QuakeSkillStep ())
			{
				m_diff_quake = true;
				m_enter_portals = 0;	/* demo1, not the mission pack's start */
				M_Menu_Difficulty_f ();
				break;
			}
			if (map && !classes)
			{
				m_state = m_none;
				Cbuf_AddText (va("map %s\n", map));
				break;
			}
		}
		M_Menu_Class_f ();
		break;

	case CONFIRM_DELETE_S:
		FS_MakePath_BUF (FS_USERDIR, NULL, savefile, sizeof(savefile), va("s%i", m_confirm_cursor));
		Host_DeleteSave (savefile);
		M_ScanSaves ();
		break;

	case CONFIRM_DELETE_MS:
		FS_MakePath_BUF (FS_USERDIR, NULL, savefile, sizeof(savefile), va("ms%i", m_confirm_cursor));
		Host_DeleteSave (savefile);
		M_ScanMSaves ();
		break;

	case CONFIRM_NONE:
		break;
	}
}


static void M_MLoad_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_MultiPlayer_f ();
		break;

	case K_DEL:
	case K_BACKSPACE:	/* Apple keyboards have no forward-delete key */
		S_LocalSound ("raven/menu2.wav");
		if (!loadable[load_cursor])
			return;
		M_Confirm (CONFIRM_DELETE_MS,
			   "Are you sure you want to\ndelete this saved game?\n");
		break;

	case K_ENTER:
		S_LocalSound ("raven/menu2.wav");
		if (!loadable[load_cursor])
			return;
		m_state = m_none;
		Sbar_Changed ();
		Key_SetDest (key_game);

		if (sv.active)
			Cbuf_AddText ("disconnect\n");
		Cbuf_AddText ("listen 1\n");	// so host_netport will be re-examined

	// Host_Loadgame_f can't bring up the loading plaque because too much
	// stack space has been used, so do it now
		SCR_BeginLoadingPlaque ();

	// issue the load command
		Cbuf_AddText (va ("load ms%i\n", load_cursor) );
		return;

	case K_UPARROW:
	case K_LEFTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor--;
		if (load_cursor < 0)
			load_cursor = MAX_SAVEGAMES-1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor++;
		if (load_cursor >= MAX_SAVEGAMES)
			load_cursor = 0;
		break;
	}
}


static void M_MSave_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_MultiPlayer_f ();
		break;

	case K_DEL:
	case K_BACKSPACE:	/* Apple keyboards have no forward-delete key */
		S_LocalSound ("raven/menu2.wav");
		if (!loadable[load_cursor])
			return;
		M_Confirm (CONFIRM_DELETE_MS,
			   "Are you sure you want to\ndelete this saved game?\n");
		break;

	case K_ENTER:
		m_state = m_none;
		Sbar_Changed ();
		Key_SetDest (key_game);
		Cbuf_AddText (va("save ms%i\n", load_cursor));
		menu_disabled_mouse = false;
		IN_ActivateMouse ();
		return;

	case K_UPARROW:
	case K_LEFTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor--;
		if (load_cursor < 0)
			load_cursor = MAX_SAVEGAMES-1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("raven/menu1.wav");
		load_cursor++;
		if (load_cursor >= MAX_SAVEGAMES)
			load_cursor = 0;
		break;
	}
}

//=============================================================================
/* MULTIPLAYER MENU */

static int	m_multiplayer_cursor;
#define	MULTIPLAYER_ITEMS	5

static void M_Menu_MultiPlayer_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_multiplayer;
	m_entersound = true;

	msave_message = NULL;
}


static void M_MultiPlayer_Draw (void)
{
	int	f;

	ScrollTitle("gfx/menu/title4.lmp");
//	M_DrawTransPic (72, 32, Draw_CachePic ("gfx/mp_menu.lmp") );

	M_DrawBigString (72, 60 + (0 * 20), "JOIN A GAME");
	M_DrawBigString (72, 60 + (1 * 20), "NEW GAME");
	M_DrawBigString (72, 60 + (2 * 20), "SETUP");
	M_DrawBigString (72, 60 + (3 * 20), "LOAD");
	M_DrawBigString (72, 60 + (4 * 20), "SAVE");

	{ int h = M_MouseToMenuItem(menu_mouse_y, 60, 20, MULTIPLAYER_ITEMS); if (h >= 0) m_multiplayer_cursor = h; }
	f = (int)(realtime * 10)%8;
	M_DrawTransPic (43, 54 + m_multiplayer_cursor * 20,Draw_CachePic( va("gfx/menu/menudot%i.lmp", f+1 ) ) );

	if (msave_message)
	{
		M_PrintWhite ((320/2) - ((27*8)/2), 168, msave_message);
		M_PrintWhite ((320/2) - ((27*8)/2), 176, msave_message2);
		if (realtime - 5 > message_time)
			msave_message = NULL;
	}

	if (tcpipAvailable)
		return;
	M_PrintWhite ((320/2) - ((27*8)/2), 160, "No Communications Available");
}


static int M_NetworkRow (int row, int key, int count)
{
	if (key == K_UPARROW || key == K_LEFTARROW)
		return row > 0 ? row - 1 : count - 1;
	return row + 1 < count ? row + 1 : 0;
}

static void M_MultiPlayer_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_DOWNARROW:
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		m_multiplayer_cursor = M_NetworkRow (m_multiplayer_cursor, key, MULTIPLAYER_ITEMS);
		break;

	case K_ENTER:
		m_entersound = true;
		switch (m_multiplayer_cursor)
		{
		case 0:
		case 1:
			if (tcpipAvailable)
				M_Menu_Net_f ();
			break;

		case 2:
			M_Menu_Setup_f ();
			break;

		case 3:
			M_Menu_MLoad_f ();
			break;

		case 4:
			M_Menu_MSave_f ();
			break;
		}
	}
}

//=============================================================================
/* SETUP MENU */

static int		setup_cursor = 5;
static const int	setup_cursor_table[] = {40, 56, 80, 104, 128, 156};

static char	setup_hostname[16];
static char	setup_myname[16];
static int		setup_oldtop;
static int		setup_oldbottom;
static int		setup_top;
static int		setup_bottom;
/* Entered from the HexenWorld server list: the Hostname row (a listen-server
 * setting) becomes the Spectator flag, and the screen returns there. */
static qboolean	setup_hw;
static qboolean	setup_spectator;
#if defined(H2W_INTEGRATED)
static qboolean	setup_oldspectator;
#endif

#define	NUM_SETUP_CMDS	6

static void M_Menu_Setup_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_setup;
	m_entersound = true;
	setup_hw = false;
	q_strlcpy(setup_myname, cl_name.string, sizeof(setup_myname));
	q_strlcpy(setup_hostname, hostname.string, sizeof(setup_hostname));
	setup_top = setup_oldtop = (cl_color.integer >> 4) & 15;
	setup_bottom = setup_oldbottom = cl_color.integer & 15;
	setup_class = Game_SetupClass (cl_playerclass.integer);
}

#if defined(H2W_INTEGRATED)
/* Name, class and colours are the same _cl_* cvars both protocols read; the
 * name/color/playerclass commands relay them to a HexenWorld server as
 * setinfo when one is connected. */
static void M_Menu_HWSetup_f (void)
{
	M_Menu_Setup_f ();
	setup_hw = true;
	setup_spectator = setup_oldspectator =
		(hw_spectator.string[0] && strcmp (hw_spectator.string, "0"));
}
#endif

static void M_Setup_Return (void)
{
#if defined(H2W_INTEGRATED)
	if (setup_hw)
	{
		M_Menu_HWServers_f ();
		return;
	}
#endif
	M_Menu_MultiPlayer_f ();
}


static void M_DrawTransPicTranslate (int x, int y, qpic_t *pic, int p_class)
{
	Draw_TransPicTranslate (x + M_CenterOfs(), y, pic, translationTable, p_class);
}

static void M_Setup_Draw (void)
{
	qpic_t	*p;

	ScrollTitle("gfx/menu/title4.lmp");

	if (setup_hw)
	{
		M_Print (64, 40, "Spectator");
		M_Print (168, 40, setup_spectator ? "Yes" : "No");
		/* Below the class picture, which reaches y=186. */
		M_PrintWhite ((320 - 33*8) / 2, 192, "Spectator takes effect on connect");
	}
	else
	{
		M_Print (64, 40, "Hostname");
		M_DrawTextBox (160, 32, 16, 1);
		M_Print (168, 40, setup_hostname);
	}

	M_Print (64, 56, "Your name");
	M_DrawTextBox (160, 48, 16, 1);
	M_Print (168, 56, setup_myname);

	M_Print (64, 80, "Current Class: ");
	M_Print (88, 88, game_classes[setup_class-1].name);

	M_Print (64, 104, "First color patch");
	M_Print (64, 128, "Second color patch");

	M_DrawTextBox (64, 156-8, 14, 1);
	M_Print (72, 156, "Accept Changes");

	p = Draw_CachePic (va("gfx/menu/netp%i.lmp",setup_class));
	CL_PlayerTranslationIndices (translationTable, playerTranslation + 256 + color_offsets[setup_class-1],
				     (setup_top << 4) | setup_bottom);

	/* garymct */
	M_DrawTransPicTranslate (220, 72, p, setup_class);

	{
		int h = M_MouseToTableItem (menu_mouse_y, setup_cursor_table, NUM_SETUP_CMDS, 0, 8);
		if (h >= 0)
			setup_cursor = h;
	}

	M_DrawCharacter (56, setup_cursor_table [setup_cursor], 12+((int)(realtime*4)&1));

	if (setup_cursor == 0 && !setup_hw)
		M_DrawCharacter (168 + 8*strlen(setup_hostname), setup_cursor_table [setup_cursor], 10+((int)(realtime*4)&1));

	if (setup_cursor == 1)
		M_DrawCharacter (168 + 8*strlen(setup_myname), setup_cursor_table [setup_cursor], 10+((int)(realtime*4)&1));
}


/* Callers filter field-specific characters. A valid edit key is consumed
 * even at either limit, so it still clears the HW address warning. */
static qboolean M_EditNetworkField (char *text, size_t capacity, int key)
{
	size_t len;

	if (key != K_BACKSPACE && (key < 32 || key > 126))
		return false;
	len = strlen (text);
	if (key == K_BACKSPACE)
	{
		if (len)
			text[len - 1] = 0;
	}
	else if (len + 1 < capacity)
	{
		text[len] = (char)key;
		text[len + 1] = 0;
	}
	return true;
}

static void M_Setup_Key (int k)
{
	int direction;

	/* Enter advances adjustable rows, leaves text fields alone and
	 * commits only on the final row. */
	if (k == K_ENTER && setup_cursor != NUM_SETUP_CMDS - 1)
		k = K_RIGHTARROW;

	switch (k)
	{
	case K_ESCAPE:
		M_Setup_Return ();
		break;

	case K_ENTER:
		if (strcmp(cl_name.string, setup_myname) != 0)
			Cbuf_AddText ( va ("name \"%s\"\n", setup_myname) );
		if (!setup_hw && strcmp(hostname.string, setup_hostname) != 0)
			Cvar_Set("hostname", setup_hostname);
		if (setup_top != setup_oldtop || setup_bottom != setup_oldbottom)
			Cbuf_AddText( va ("color %i %i\n", setup_top, setup_bottom) );
		Cbuf_AddText ( va ("playerclass %d\n", setup_class) );
#if defined(H2W_INTEGRATED)
		/* Only on a change: a typed spectator password is kept otherwise. */
		if (setup_hw && setup_spectator != setup_oldspectator)
			Cvar_Set ("hw_spectator", setup_spectator ? "1" : "0");
#endif
		m_entersound = true;
		M_Setup_Return ();
		break;

	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		setup_cursor = M_NetworkRow (setup_cursor, k, NUM_SETUP_CMDS);
		break;

	case K_LEFTARROW:
	case K_RIGHTARROW:
		if (setup_cursor == 1 || (setup_cursor == 0 && !setup_hw))
			return;
		direction = (k == K_LEFTARROW) ? -1 : 1;
		S_LocalSound ("raven/menu3.wav");
		if (setup_cursor == 0)
			setup_spectator = !setup_spectator;
		else if (setup_cursor == 2)
			setup_class = Game_NextClass (setup_class, direction, Game_ClassLimit (true));
		else if (setup_cursor == 3)
			setup_top += direction;
		else if (setup_cursor == 4)
			setup_bottom += direction;
		break;

	default:
		if (setup_cursor == 0 && !setup_hw)
			M_EditNetworkField (setup_hostname, sizeof(setup_hostname), k);
		else if (setup_cursor == 1)
			M_EditNetworkField (setup_myname, sizeof(setup_myname), k);
		break;
	}

	if (setup_top > 10)
		setup_top = 0;
	else if (setup_top < 0)
		setup_top = 10;
	if (setup_bottom > 10)
		setup_bottom = 0;
	else if (setup_bottom < 0)
		setup_bottom = 10;
}

//=============================================================================
/* NET MENU */

#if defined(H2W_INTEGRATED)
#define NET_ITEMS	2
#else
#define NET_ITEMS	1
#endif

static int	m_net_cursor = 0;

static const char *net_helpMessage[] =
{
/* .........1.........2.... */
  " Commonly used to play  ",
  " over the Internet, but ",
  " also used on a Local   ",
  " Area Network.          ",
#if defined(H2W_INTEGRATED)
  " Join a HexenWorld      ",
  " server: Raven's        ",
  " QuakeWorld-style       ",
  " multiplayer.           "
#endif
};

static void M_Menu_Net_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_net;
	m_entersound = true;

	if (m_net_cursor >= NET_ITEMS)
		m_net_cursor = 0;
	m_net_cursor--;
	M_Net_Key (K_DOWNARROW);
}


static void M_Net_Draw (void)
{
	int	f;

	ScrollTitle("gfx/menu/title4.lmp");

	M_DrawBigString (72, 72 + (_item_net_tcp * 20), "TCP/IP");
#if defined(H2W_INTEGRATED)
	if (!StartingGame)
		M_DrawBigString (72, 72 + (_item_net_hw * 20), "HEXENWORLD");
#endif

	{
		int items = StartingGame ? 1 : NET_ITEMS;
		int h = M_MouseToMenuItem (menu_mouse_y, 72, 20, items);
		if (h >= 0)
			m_net_cursor = h;
	}

	f = (320 - 26*8) / 2;
	M_DrawTextBox (f, 142, 24, 4);
	f += 8;
	M_Print (f, (142 + 1*8), net_helpMessage[m_net_cursor*4 + 0]);
	M_Print (f, (142 + 2*8), net_helpMessage[m_net_cursor*4 + 1]);
	M_Print (f, (142 + 3*8), net_helpMessage[m_net_cursor*4 + 2]);
	M_Print (f, (142 + 4*8), net_helpMessage[m_net_cursor*4 + 3]);

	f = (int)(realtime * 10)%8;
	M_DrawTransPic (43, 64 + m_net_cursor * 20, Draw_CachePic(va("gfx/menu/menudot%i.lmp", f+1)) );
}

static void M_Net_Key (int k)
{
again:
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_MultiPlayer_f ();
		break;

	case K_DOWNARROW:
	case K_UPARROW:
		m_net_cursor = M_NetworkRow (m_net_cursor, k, NET_ITEMS);
		break;

	case K_ENTER:
		m_entersound = true;
		switch (m_net_cursor)
		{
		case _item_net_tcp:
			M_Menu_LanConfig_f ();
			break;
#if defined(H2W_INTEGRATED)
		case _item_net_hw:
			if (!StartingGame)
				M_Menu_HWServers_f ();
			break;
#endif
		default:
		// multiprotocol
			break;
		}
		break;
	}

	if (TCPIPConfig && !tcpipAvailable)
		goto again;
#if defined(H2W_INTEGRATED)
	/* There is no HexenWorld listen server to start, so New Game steps
	 * over the entry. */
	if (m_net_cursor == _item_net_hw && StartingGame &&
	    (k == K_DOWNARROW || k == K_UPARROW))
		goto again;
#endif

	/* Sound can redraw the menu. Wait until the initial -1 cursor and
	 * any unavailable transports have been skipped. */
	if (k == K_DOWNARROW || k == K_UPARROW)
		S_LocalSound ("raven/menu1.wav");
}


//=============================================================================
/* OPTIONS MENU */

#define	SLIDER_RANGE	MENU_SLIDER_CELLS	/* menu_pointer.h maps the pointer onto it */

enum
{
	OPT_CUSTOMIZE = 0,
	OPT_DISPLAY,
	OPT_SOUND,
	OPT_GAME,
	OPT_GAMEPAD,
	OPT_CONSOLE,
	OPT_DEFAULTS,
	OPTIONS_ITEMS
};

// prototypes for submenus
static void M_Menu_Display_f (void);
static void M_Display_Draw (void);
static void M_Display_Key (int k);
static qboolean M_Display_IsSkip (int cursor);
static void M_Menu_Sound_f (void);
static void M_Sound_Draw (void);
static void M_Sound_Key (int k);
static void M_Menu_Game_f (void);
static void M_Game_Draw (void);
static void M_Game_Key (int k);
static void M_Menu_Jsp_f (void);
static void M_Jsp_Draw (void);
static void M_Jsp_Key (int k);

static int M_OptionsFirstRow (enum m_state_e state);

// prototypes for the rendering and graphics submenus
static void M_Menu_Rendering_f (void);
static void M_Rendering_Draw (void);
static void M_Rendering_Key (int k);
static void M_Menu_Graphics_f (void);
static void M_Graphics_Draw (void);
static void M_Graphics_Key (int k);
#ifdef GLQUAKE
static void M_Menu_Advanced_f (void);
static qboolean M_Advanced_HasMatch (void);
#endif

// prototypes for the gamepad menu
static void M_Menu_Gamepad_f (void);
static void M_Gamepad_Draw (void);
static void M_Gamepad_Key (int k);

/* -------------------------------------------------------------------------
 * Menu search/filter (uhexen2-rawq)
 *
 * Shared substring filter for long option submenus.  Each integrating menu
 * provides a `const char *labels[ITEMS]` table; while m_search_len > 0
 * the menu's IsSkip helper hides rows whose label doesn't contain the
 * (case-insensitive) search buffer.  Initial integration: Rendering
 * submenu (REND_ITEMS, the biggest list).  Pattern propagates to other
 * submenus by adding a labels table + IsSkip + search hooks in *_Key.
 * ------------------------------------------------------------------------- */
#define M_SEARCH_BUFLEN	24
static char m_search_buf[M_SEARCH_BUFLEN];
static int  m_search_len = 0;
static double m_search_time = 0.0;	/* realtime of the last edit; see M_Filter_Think */

static qboolean M_Filter_Active (void)
{
	return m_search_len > 0;
}

static void M_Filter_Clear (void)
{
	m_search_buf[0] = 0;
	m_search_len = 0;
	m_search_time = 0.0;
}

/* Case-insensitive substring match.  Always-true when search inactive
 * so callers can use a single gating predicate. */
static qboolean M_Filter_Matches (const char *label)
{
	const char *p;
	int n = m_search_len;
	int i;

	if (n <= 0 || !label)
		return true;

	for (p = label; *p; ++p)
	{
		for (i = 0; i < n; ++i)
		{
			char a = p[i];
			char b = m_search_buf[i];
			if (!a)
				return false;
			if (q_tolower((unsigned char)a) != q_tolower((unsigned char)b))
				break;
		}
		if (i == n)
			return true;
	}
	return false;
}

/* Returns true if the key was consumed by the search input.  Callers
 * should treat this as "buffer changed — re-snap cursor to first match". */
static qboolean M_Filter_HandleKey (int k)
{
	if (k == K_BACKSPACE)
	{
		if (m_search_len <= 0)
			return false;	/* let ESC/etc. propagate when buffer empty */
		m_search_buf[--m_search_len] = 0;
		m_search_time = realtime;
		S_LocalSound ("raven/menu2.wav");
		return true;
	}
	if (k >= 32 && k < K_BACKSPACE)
	{
		if (m_search_len < M_SEARCH_BUFLEN - 1)
		{
			m_search_buf[m_search_len++] = (char)k;
			m_search_buf[m_search_len] = 0;
			m_search_time = realtime;
			S_LocalSound ("raven/menu2.wav");
		}
		return true;
	}
	return false;
}

static void M_OptionsSelectVisible (int *cursor, int count, qboolean (*skip)(int))
{
	int i;

	if (!skip (*cursor))
		return;
	for (i = 0; i < count; i++)
	{
		if (!skip (i))
		{
			*cursor = i;
			return;
		}
	}
}

/* With no matches, remember the last selection for Escape or Backspace
 * but don't let a key change a hidden setting or open its submenu. */
static qboolean M_OptionsFilterKey (int k, int *cursor, int count, qboolean (*skip)(int))
{
	if (k == K_ENTER || k == K_LEFTARROW || k == K_RIGHTARROW)
		return skip (*cursor);
	if (!M_Filter_HandleKey (k))
		return false;
	M_OptionsSelectVisible (cursor, count, skip);
	return true;
}

/* Render "Search: foo_" prompt — call at bottom of host menu draw. */
static void M_Filter_Draw (int x, int y)
{
	if (!M_Filter_Active())
		return;
	M_Print (x, y, "Search:");
	M_PrintWhite (x + 8*8, y, m_search_buf);
	if (((int)(realtime * 4) & 1) == 0)
		M_DrawCharacter (x + 8*8 + 8 * m_search_len, y, 11);
}

static int	options_cursor;

void M_Menu_Options_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_options;
	m_entersound = true;
}


static void M_DrawSlider (int x, int y, float range)
{
	int	i;

	if (range < 0)
		range = 0;
	else if (range > 1)
		range = 1;
	M_DrawCharacter (x-8, y, 256);
	for (i = 0; i < SLIDER_RANGE; i++)
		M_DrawCharacter (x + i*8, y, 257);
	M_DrawCharacter (x + i*8, y, 258);
	M_DrawCharacter (x + (SLIDER_RANGE-1)*8 * range, y, 259);
}

static void M_DrawSliderValue (int x, int y, float range, const char *fmt, float value)
{
	char	buf[32];

	M_DrawSlider (x, y, range);
	snprintf(buf, sizeof(buf), fmt, value);
	M_PrintWhite (x + 100, y, buf);
}

void M_DrawCheckbox (int x, int y, int on)
{
	if (on)
		M_Print (x, y, "on");
	else
		M_Print (x, y, "off");
}

static void M_Options_Draw (void)
{
	/* This used to take the mouse back every frame (menu_disabled_mouse =
	 * false; IN_ActivateMouse), from uHexen2's single Options page, where
	 * the mouse speed slider sat beside the mouse you were tuning.  Options
	 * is a hub of submenus now, and relative mode stops the pointer hover
	 * the menus read, so it left Options and every submenu reached from it
	 * with dead hover.  The main menu released the mouse; leaving the menus
	 * takes it back.  GitHub #91. */
	if (m_quakestyle)
	{
		M_QOptions_Draw ();
		return;
	}
	ScrollTitle("gfx/menu/title3.lmp");

	M_Print (76, 92 + 8*OPT_CUSTOMIZE,	"Key Setup");
	M_Print (76, 92 + 8*OPT_DISPLAY,	"Display");
	M_Print (76, 92 + 8*OPT_SOUND,		"Sound");
	M_Print (76, 92 + 8*OPT_GAME,		"Game");
	M_Print (76, 92 + 8*OPT_GAMEPAD,	"Controller");
	M_Print (76, 92 + 8*OPT_CONSOLE,	"Go to Console");
	M_Print (76, 92 + 8*OPT_DEFAULTS,	"Reset to Defaults");

	/* Mouse hover */
	{
		int hover = M_MouseToMenuItem(menu_mouse_y, 92, 8, OPTIONS_ITEMS);
		if (hover >= 0)
			options_cursor = hover;
	}

	// cursor
	M_DrawCharacter (64, 92 + 8*options_cursor, 12 + ((int)(realtime*4) & 1));
}


static void M_SnapshotMusic (void)
{
	if (!old_bgmtype[0])
	{
		q_strlcpy (old_bgmtype, bgmtype.string, sizeof(old_bgmtype));
		old_extmusic = (bgm_extmusic.value != 0);
	}
}

/* Reset owns these settings, not everything a legacy default.cfg happens
 * to contain. Use the same list for the engine baseline and mod overrides. */
static const char *const reset_settings[] =
{
	"sensitivity", "m_pitch", "m_yaw", "m_forward", "m_side",
	"lookspring", "lookstrafe", "freelook", "m_filter", "m_accel",
	"viewsize", "volume", "bgmvolume", "midi_volume", "bgmtype", "bgm_extmusic"
};

typedef enum { RESET_BINDS, RESET_SETTINGS, SAVED_PROFILE } bindscript_t;

static qboolean M_KeepBindingCommand (const char *name, bindscript_t mode)
{
	size_t i;

	if (!q_strcasecmp (name, "bind") || !q_strcasecmp (name, "bind2") ||
	    !q_strcasecmp (name, "unbind") || !q_strcasecmp (name, "unbind2"))
		return true;
	if (mode == SAVED_PROFILE)
	{
		cvar_t *var;

		if (!q_strcasecmp (name, "unbindall"))
			return true;
		/* A mod's shipped autoexec runs after config.cfg and often
		 * sets graphics cvars (SoT sets gl_texturemode and friends).
		 * Re-apply every archived setting the player's config.cfg
		 * saved so a chosen display preset is not lost each launch;
		 * the mod's own non-archived settings and commands stay. */
		var = Cvar_FindVar (name);
		if (var && (var->flags & CVAR_ARCHIVE))
			return true;
	}
	if (mode != RESET_BINDS)
		for (i = 0; i < sizeof(reset_settings) / sizeof(reset_settings[0]); i++)
			if (!q_strcasecmp (name, reset_settings[i]))
				return true;
	return false;
}

/* Compact a temporary script in place. Never replay startup commands,
 * player identity, video mode or device selection on a menu reset.  In
 * SAVED_PROFILE mode it keeps the player's bindings and archived settings so
 * they can be re-applied after a mod's shipped autoexec.cfg. */
static char *M_FilterBindings (char *text, bindscript_t mode, qboolean *music)
{
	char *cmd = text, *out = text, *end;

	while (*cmd)
	{
		qboolean quoted = false;
		char *sep, saved;
		qboolean keep;

		/* Match Cbuf_Execute: a quoted binding can itself contain ';'. */
		for (end = cmd; *end && *end != '\n' && (*end != ';' || quoted); end++)
			if (*end == '"')
				quoted = !quoted;
		if (*end)
			*end++ = '\0';
		while (*cmd == ' ' || *cmd == '\t')
			cmd++;
		sep = cmd + strcspn (cmd, " \t\r");
		saved = *sep;
		*sep = '\0';
		keep = M_KeepBindingCommand (cmd, mode);
		if (music && !q_strcasecmp (cmd, "bgmtype"))
			*music = true;
		*sep = saved;
		if (keep)
		{
			size_t len = strlen (cmd);
			if (out != cmd)
				memmove (out, cmd, len);
			out += len;
			if (*end)
				*out++ = '\n';
		}
		cmd = end;
	}
	*out = '\0';
	return text;
}

static unsigned int M_ProfileHash (const char *text)
{
	unsigned int hash = 2166136261u;
	while (*text)
		hash = (hash ^ (unsigned char)*text++) * 16777619u;
	return hash;
}

/* Only the mod's shipped autoexec belongs to its defaults. A loose file
 * in a shared install/save directory can be the player's own script;
 * there, recognise only unmodified releases, just as for config.cfg. */
static char *M_ShippedAutoexec (void)
{
	unsigned int source;
	char *text;
	size_t len;

	if (FS_GetGamedirPathID () == 1U || FS_GetGamedirPathID () == FS_GetPortalsPathID () ||
	    FS_UserdirHasFile (fs_gamedir_nopath, "autoexec.cfg"))
		return NULL;
	text = (char *) FS_LoadTempFile ("autoexec.cfg", &source);
	if (!text || source != FS_GetGamedirPathID ())
		return NULL;
	if (file_from_pak || strcmp (FS_GetBasedir (), FS_GetUserbase ()))
		return text;
	len = strlen (text);
	if ((len == 918 && M_ProfileHash (text) == 0x9677f758u) || /* SoT */
	    (len == 500 && M_ProfileHash (text) == 0x71ecb0f1u) || /* SoC */
	    (len == 99 && M_ProfileHash (text) == 0xe587904au))   /* Game of Tomes */
		return text;
	return NULL;
}

static void M_ResetSettings (void)
{
	size_t i;

	for (i = 0; i < sizeof(reset_settings) / sizeof(reset_settings[0]); i++)
		if (Cvar_FindVar (reset_settings[i]))
			Cvar_Reset (reset_settings[i]);
#ifndef _NO_SOUND
	/* Don't let the next mute toggle restore pre-reset volumes. */
	Cvar_Reset ("sfx_mutedvol");
	Cvar_Reset ("bgm_mutedvol");
	Cvar_Reset ("midi_mutedvol");
#endif
}

static void M_InsertBindings (const char *text)
{
	if (text && *text)
		Cbuf_InsertText (text);
}

/* Rebuild just the settings and bindings, never restart a mod's demo or
 * execute its video setup. Insert in reverse so these finish before the
 * next startup command, including any +commands on the command line. */
static void M_ApplyDefaults (qboolean include_autoexec)
{
	unsigned int source;
	qboolean modern = Cvar_VariableValue ("cfg_enginedefaults") != 0;
	qboolean base;
	char *text;

	Key_ResetBindings ();
	M_ResetSettings ();

	if (include_autoexec && (text = M_ShippedAutoexec ()) != NULL)
		M_InsertBindings (M_FilterBindings (text, RESET_SETTINGS, NULL));

	/* Modern controls override Raven's layout, not a mod's own choices.
	 * Classic keeps the shipped default.cfg without the modern table. */
	text = (char *) FS_LoadTempFile ("default.cfg", &source);
	base = !text || source == 1U || source == FS_GetPortalsPathID ();
	if (!text)
		modern = Cvar_VariableValue ("cfg_enginedefaults") != 0;
	else
		modern = modern && q_strcasecmp (cl_keylayout.string, "classic") != 0;
	if (modern && base)
		Cbuf_InsertText ("defaultcontrols\n");
	if (text)
		M_InsertBindings (M_FilterBindings (text, modern && base ? RESET_BINDS : RESET_SETTINGS, NULL));
	if (modern && !base)
		Cbuf_InsertText ("defaultcontrols\n");
}

static void M_ResetDefaults (void)
{
	M_SnapshotMusic ();
	M_ApplyDefaults (true);
	vid.recalc_refdef = 1;
}

/* What Enter on an Options row does; the Quake options page (#1227) runs
 * the same actions. */
static void M_Options_Enter (int opt)
{
	switch (opt)
	{
	case OPT_CUSTOMIZE:
		M_Menu_Keys_f ();
		break;
	case OPT_DISPLAY:
		M_Menu_Display_f ();
		break;
	case OPT_SOUND:
		M_Menu_Sound_f ();
		break;
	case OPT_GAME:
		M_Menu_Game_f ();
		break;
	case OPT_GAMEPAD:
		M_Menu_Gamepad_f ();
		break;
	case OPT_CONSOLE:
		m_state = m_none;
		Con_ToggleConsole_f ();
		break;
	case OPT_DEFAULTS:
		M_ResetDefaults ();
		break;
	}
}

static void M_Options_Key (int k)
{
	if (M_QuakeMenus ())
	{
		M_QOptions_Key (k);
		return;
	}

	switch (k)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_ENTER:
		m_entersound = true;
		M_Options_Enter (options_cursor);
		return;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		options_cursor--;
		if (options_cursor < 0)
			options_cursor = OPTIONS_ITEMS-1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		options_cursor++;
		if (options_cursor >= OPTIONS_ITEMS)
			options_cursor = 0;
		break;
	}
}


//=============================================================================
/* DYNAMIC-LIGHT OCCLUSION (GitHub #97) -- the Display presets and the Misc row */

/* What r_dlight_occlusion can reach on this tier: 2, the cube shadow maps,
 * on desktop GL only (gl_shadow.c); the ES tier and the software renderer
 * render a 2 as 1, so neither the row nor a preset offers it there. */
#if defined(GLQUAKE) && !defined(USE_GLES)
#define	M_DLOCCLUSION_MAX	2
#else
#define	M_DLOCCLUSION_MAX	1
#endif

/* What r_dlight_occlusion reaches right now: the cube maps light only the
 * clustered path's receivers (gl_shadow.c), so with r_lightclusters 0 -- or a
 * driver without compute -- a desktop 2 renders as 1 too.  The presets still
 * store the tier's M_DLOCCLUSION_MAX, which comes alive with the clusters;
 * the row shows and steps through what renders. */
static int M_DlightOcclusionMax (void)
{
#if defined(GLQUAKE) && !defined(USE_GLES)
	if (!R_LightCluster_ShadesWorld ())
		return 1;
#endif
	return M_DLOCCLUSION_MAX;
}

static int M_DlightOcclusion (void)
{
	int v = (int)Cvar_VariableValue ("r_dlight_occlusion");
	int max = M_DlightOcclusionMax ();
	return v < 0 ? 0 : v > max ? max : v;
}

//=============================================================================
/* DISPLAY MENU */

enum
{
	DISP_PRESET = 0,
	DISP_GAMMA,
	DISP_CONTRAST,
#ifdef GLQUAKE
	DISP_CONSCALE,
	DISP_PIXELASPECT,
#endif
	DISP_SCRSIZE,
	DISP_RENDERING,	/* enters rendering submenu */
	DISP_GRAPHICS,		/* enters graphics/misc submenu */
#ifdef GLQUAKE
	DISP_ADVANCED,
#endif
#ifdef WEBSOFT
	DISP_SEP,
#endif
#ifdef GLQUAKE
	DISP_FULLSCREEN,
#endif
#ifdef WEBSOFT
	DISP_CANVASASPECT,
#endif
	DISP_RESOLUTION,
#ifdef WEBSOFT
	DISP_SCALEFILTER,
#endif
#ifdef GLQUAKE
	DISP_MSAA,
	DISP_VSYNC,
#endif
	DISP_MAXFPS,
	DISP_SHOWFPS,
	DISP_MENUFADE,
	DISP_MENUFADEALPHA,
	DISP_TEXTCOLOR,
#ifdef GLQUAKE
	DISP_SEP2,		/* separator before apply */
	DISP_APPLY,
#endif
	DISP_ITEMS
};

static int	display_cursor;

/* Label table for substring search (uhexen2-rawq).  Mirrors DISP_* enum.
 * Separators / dynamic-skip rows get NULL; they're already filtered out
 * by the existing M_Display_IsSkip logic. */
static const char *disp_labels[DISP_ITEMS] = {
	"Preset        :",	/* DISP_PRESET */
	"Brightness    :",	/* DISP_GAMMA */
	"Contrast      :",	/* DISP_CONTRAST */
#ifdef GLQUAKE
	"Console Scale :",	/* DISP_CONSCALE */
	"2D Aspect     :",	/* DISP_PIXELASPECT */
#endif
	"HUD Layout    :",	/* DISP_SCRSIZE */
	"Rendering",		/* DISP_RENDERING */
	"Misc",			/* DISP_GRAPHICS */
#ifdef GLQUAKE
	"Advanced Graphics",	/* DISP_ADVANCED */
#endif
#ifdef WEBSOFT
	NULL,			/* DISP_SEP */
#endif
#ifdef GLQUAKE
	"Window Mode   :",	/* DISP_FULLSCREEN */
#endif
#ifdef WEBSOFT
	"Canvas Aspect :",	/* DISP_CANVASASPECT */
#endif
	"Resolution    :",	/* DISP_RESOLUTION */
#ifdef WEBSOFT
	"Scale Filter  :",	/* DISP_SCALEFILTER */
#endif
#ifdef GLQUAKE
	"Antialiasing  :",	/* DISP_MSAA */
	"VSync         :",	/* DISP_VSYNC */
#endif
	"FPS Limit     :",	/* DISP_MAXFPS */
	"Show FPS      :",	/* DISP_SHOWFPS */
	"Menu Backdrop :",	/* DISP_MENUFADE */
	"Backdrop Dim  :",	/* DISP_MENUFADEALPHA */
	"Text Color    :",	/* DISP_TEXTCOLOR */
#ifdef GLQUAKE
	NULL,			/* DISP_SEP2 */
	"APPLY CHANGES",	/* DISP_APPLY */
#endif
};

static void M_Menu_Display_f (void)
{
#ifdef GLQUAKE
	/* Returning from a Display subpage must not discard a staged mode. */
	if (m_state != m_rendering && m_state != m_graphics && m_state != m_advanced)
		VID_MenuInit ();
#endif
	Key_SetDest (key_menu);
	m_state = m_display;
	m_entersound = true;
	M_Filter_Clear ();
}

#if defined(WEBSOFT)
/* vid_soft_mode 1 pins the bottom rung; 0 follows the canvas. Compare
 * the setting, not the framebuffer: Auto can also choose 320x240. */
static const struct
{
	const char *name;
	int mode, filter, round_particles, soft_sprites;
} soft_presets[] = {
	{"Classic", 1, 0, 0, 0},
	{"Sharp",   0, 0, 1, 0},
	{"Smooth",  0, 1, 1, 1}
};
#define NUM_SOFT_PRESETS ((int)(sizeof(soft_presets) / sizeof(soft_presets[0])))

static int M_Display_SoftPreset (void)
{
	int i, mode = (int)Cvar_VariableValue ("vid_soft_mode");
	int filter = VID_MenuGetTexFilter ();

	if (M_DlightOcclusion () != M_DLOCCLUSION_MAX)
		return -1;
	for (i = 0; i < NUM_SOFT_PRESETS; i++)
		if (mode == soft_presets[i].mode && filter == soft_presets[i].filter &&
		    !!gl_particles.integer == soft_presets[i].round_particles &&
		    !!r_softparticles.integer == soft_presets[i].soft_sprites)
			return i;
	return -1;
}
#else
/* Display presets own quality settings, not motion blur, depth of field,
 * texture packs or the user's display mode. Apply and match the same rows. */
static const char *const display_preset_names[] = {
	"Crunchy", "Retro", "Authentic", "Faithful", "Clean", "Modern", "Ultra"
};
#define NUM_DISPLAY_PRESETS ((int)(sizeof(display_preset_names) / sizeof(display_preset_names[0])))

enum { DISPLAY_CLEAN = 4 };
static const int display_filters[NUM_DISPLAY_PRESETS] = {1, 1, 1, 1, 2, 5, 5};

typedef struct
{
	const char *name;
	float values[NUM_DISPLAY_PRESETS];
	cvar_t *var;
} display_setting_t;

#define ALL_LEVELS(v) {v, v, v, v, v, v, v}
#define MAX_ANISO (-1)
static display_setting_t display_settings[] = {
	/*                            Crunchy Retro Auth Faith Clean Modern Ultra */
	{"r_scale",                    {0.25f, 0.5f, 0.5f, 1, 1, 1, 1}},
	{"r_softemu",                  {1, 2, 3, 0, 0, 0, 0}},
	{"r_dither",                   {1, 0.5f, 0.5f, 0, 0, 0, 0}},
	{"gl_texture_anisotropy",      {1, 1, 1, 1, 1, MAX_ANISO, MAX_ANISO}},
	{"gl_fullbrights",             ALL_LEVELS(1)},
	{"gl_fxaa",                    {0, 0, 0, 0, 0, 1, 1}},
	{"r_lightmap_bicubic",         {0, 0, 0, 0, 0, 1, 1}},
	{"r_lerpmodels",               {0, 0, 0, 0, 1, 1, 1}},
	{"r_watercolor",               {0, 0, 0, 0, 0, 1, 1}},
	{"r_waterwarp",                {0, 1, 1, 0, 1, 1, 1}},
	/* World-only planar reflections (1) remain a manual option. */
	{"r_water_planar",             {0, 0, 0, 0, 2, 2, 3}},
	{"r_water_refract",            {0, 0, 0, 0, 0, 1, 1}},
	{"r_caustics",                 {0, 0, 0, 0, 1, 1, 1}},
	{"r_offsetmapping",            {0, 0, 0, 0, 0, 1, 2}},
	{"r_detail",                   {0, 0, 0, 0, 0, 1, 1}},
	{"r_skychrome",                {0, 0, 0, 0, 0, 1, 1}},
	{"r_softparticles",            {0, 0, 0, 0, 0, 1, 1}},
	{"r_bloom",                    {0, 0, 0, 0, 0, 1, 1}},
	{"r_bloom_intensity",          {1, 1, 1, 1, 1, 0.5f, 0.75f}},
	{"r_hdr",                      {0, 0, 0, 0, 0, 0, 1}},
	{"r_hdr_irisadaptation",       {0, 0, 0, 0, 0, 0, 1}},
	{"gl_glows",                   {0, 0, 0, 1, 1, 1, 1}},
	{"gl_missile_glows",           {0, 0, 0, 1, 1, 1, 1}},
	{"gl_other_glows",             {0, 0, 0, 1, 1, 1, 1}},
	{"gl_glow_intensity",          {0.4f, 0.4f, 0.4f, 0.2f, 0.4f, 0.6f, 1}},
	{"r_coronas",                  {0, 0, 0, 0, 0, 1, 1}},
	{"r_coronas_intensity",        {1, 1, 1, 1, 1, 0.5f, 0.75f}},
	{"gl_flashblend",              ALL_LEVELS(0)},
	{"gl_torch_dlight",            ALL_LEVELS(1)},
	{"r_dynamic",                  ALL_LEVELS(1)},
	{"r_dlight_occlusion",         ALL_LEVELS(M_DLOCCLUSION_MAX)},
	{"r_shadow_resolution",        {64, 64, 64, 128, 128, 256, 512}},
	{"r_shadow_maxlights",         {8, 8, 8, 16, 16, 16, 16}},
	{"r_shadow_filter",            {0, 0, 0, 1, 1, 1, 1}},
	{"r_shadow_updates",           {2, 2, 2, 4, 4, 8, 16}},
	{"r_shadow_casters",           {1, 1, 1, 1, 2, 2, 2}},
#ifndef USE_GLES
	{"r_lightclusters",            ALL_LEVELS(1)},
	{"r_lightclusters_models",     ALL_LEVELS(1)},
	{"r_ssao",                     {0, 0, 0, 0, 0, 1, 2}},
	{"r_rtworld_shadows",          ALL_LEVELS(1)},
	{"r_rtworld_shadow_maps",      ALL_LEVELS(56)},
	{"r_rtworld_shadow_updates",   ALL_LEVELS(16)},
	{"r_rtsun_cascades",           ALL_LEVELS(4)},
	{"r_rtsun_resolution",         ALL_LEVELS(1024)},
	{"r_rtworld",                  ALL_LEVELS(0)},
#endif
};
#undef ALL_LEVELS

static float M_Display_Setting (display_setting_t *setting, int preset)
{
	float value = setting->values[preset];
	/* Renderer cvars outlive video restarts. Avoid a linked-list search
	 * for every setting on every frame the menu is drawn. */
	if (!setting->var)
		setting->var = Cvar_FindVar (setting->name);
	return value == MAX_ANISO ? gl_max_anisotropy : value;
}
#undef MAX_ANISO

static int M_Display_DetectPreset (void)
{
	int preset;
	size_t i;
	for (preset = 0; preset < NUM_DISPLAY_PRESETS; preset++)
	{
		if (gl_filter_idx != display_filters[preset])
			continue;
		for (i = 0; i < sizeof(display_settings) / sizeof(display_settings[0]); i++)
		{
			display_setting_t *setting = &display_settings[i];
			float value = M_Display_Setting (setting, preset);
			if (setting->var->value != value)
				break;
		}
		if (i == sizeof(display_settings) / sizeof(display_settings[0]))
			return preset;
	}
	return -1;
}

static void M_Display_ApplyPreset (int preset)
{
	size_t i;

	Cvar_Set ("gl_texturemode", gl_texmodes[display_filters[preset]].name);
	for (i = 0; i < sizeof(display_settings) / sizeof(display_settings[0]); i++)
	{
		display_setting_t *setting = &display_settings[i];
		float value = M_Display_Setting (setting, preset);
		Cvar_SetValueQuick (setting->var, value);
	}
}

void M_Display_DefaultPreset (void)
{
	M_Display_ApplyPreset (DISPLAY_CLEAN);
}

static void M_Display_StepPreset (int dir)
{
	static int preset = DISPLAY_CLEAN;
	int detected = M_Display_DetectPreset ();

	if (detected >= 0)
		preset = detected;
	preset = (preset + dir + NUM_DISPLAY_PRESETS) % NUM_DISPLAY_PRESETS;
	M_Display_ApplyPreset (preset);
}
#endif

/* Display and step from the effective gain, even after a console override. */
static float M_Display_Contrast (void)
{
	return v_contrast.value > 1 ? q_min (v_contrast.value, 2.0f) : 1.0f;
}

static void M_Display_AdjustSliders (int dir)
{
	float	f;

	S_LocalSound ("raven/menu3.wav");

	switch (display_cursor)
	{
	case DISP_PRESET:
	{
#if defined(WEBSOFT)
		int i = M_Display_SoftPreset ();
		if (i < 0)
			i = dir > 0 ? 0 : NUM_SOFT_PRESETS - 1;
		else
			i = (i + dir + NUM_SOFT_PRESETS) % NUM_SOFT_PRESETS;
		Cvar_SetValue ("vid_soft_mode", soft_presets[i].mode);
		Cvar_SetValue ("vid_soft_filter", soft_presets[i].filter);
		Cvar_SetValue ("gl_particles", soft_presets[i].round_particles);
		Cvar_SetValue ("r_softparticles", soft_presets[i].soft_sprites);
		Cvar_SetValue ("r_dlight_occlusion", M_DLOCCLUSION_MAX);
		VID_MenuApply ();
#else
		M_Display_StepPreset (dir);
#endif
		break;
	}
	case DISP_GAMMA:
		f = v_gamma.value - dir * 0.05;
		if (f < 0.3)	f = 0.3;
		else if (f > 1)	f = 1;
		Cvar_SetValue ("gamma", f);
		break;
	case DISP_CONTRAST:
		f = CLAMP (1.0f, M_Display_Contrast () + dir * 0.05f, 2.0f);
		Cvar_SetValue ("contrast", f);
		break;
#ifdef GLQUAKE
	case DISP_CONSCALE:
		VID_ChangeConsize(dir);
		break;
	case DISP_PIXELASPECT:
		/* Upstream's two values and its toggle, not a slider: the point of
		 * the setting is the 320x200-over-4:3 look, and the values between
		 * are a way to get neither.  uhexen2-a5nn.37 */
		Cvar_Set ("scr_pixelaspect", vid.guipixelaspect == 1.0f ? "5:6" : "1");
		break;
#endif
	case DISP_SCRSIZE:
	{
		/* cycle between Full(110), Mini(120), Off(130), Clean(140) */
		static const int hud_sizes[] = { 110, 120, 130, 140 };
		int cur = 0, j;
		for (j = 0; j < 4; j++)
			if (scr_viewsize.integer >= hud_sizes[j])
				cur = j;
		cur += dir;
		if (cur < 0) cur = 3;
		if (cur > 3) cur = 0;
		Cvar_SetValue ("viewsize", hud_sizes[cur]);
		break;
	}
#ifdef GLQUAKE
	case DISP_FULLSCREEN:
		VID_MenuAdjustWindowMode (dir);
		break;
#elif defined(WEBSOFT)
	case DISP_CANVASASPECT:
		VID_MenuAdjustAspect (dir);
		break;
#endif
	case DISP_RESOLUTION:
		VID_MenuAdjustResolution (dir);
		break;
#ifdef WEBSOFT
	case DISP_SCALEFILTER:
		VID_MenuAdjustTexFilter ();
		break;
#elif defined(GLQUAKE)
	case DISP_MSAA:
		/* "Antialiasing" now toggles FXAA (post-process) rather than
		 * window MSAA.  Window MSAA was removed because it screen-doored
		 * translucent surfaces (uhexen2-zroc); FXAA is instant (no video
		 * restart) and needs no multisampled framebuffer. */
		Cvar_SetValue ("gl_fxaa", Cvar_VariableValue("gl_fxaa") > 0 ? 0 : 1);
		break;
	case DISP_VSYNC:
		VID_MenuAdjustVSync (dir);
		break;
#endif
	case DISP_MAXFPS:
	{
		static const int fps_steps[] = { 24, 30, 60, 72, 90, 120, 144, 0 };
		int i, cur = (int)host_maxfps.value;
		int num_steps = sizeof(fps_steps) / sizeof(fps_steps[0]);

		/* find current position */
		for (i = 0; i < num_steps; i++)
		{
			if (fps_steps[i] >= cur || fps_steps[i] == 0)
				break;
		}
		i += dir;
		if (i < 0) i = 0;
		if (i >= num_steps) i = num_steps - 1;
		Cvar_SetValue ("host_maxfps", fps_steps[i]);
		break;
	}
	case DISP_SHOWFPS:
		Cvar_Set ("showfps", Cvar_VariableValue("showfps") ? "0" : "1");
		break;
	/* Every style draws on the software renderer too: Raven's fade is
	 * draw.c's palette translation, the rest Draw_FillAlpha's stipple. */
	case DISP_MENUFADE:
	{
		int val = M_MenuBgStyle () + dir;
		if (val >= MENUBG_STYLE_COUNT) val = 0;
		if (val < 0) val = MENUBG_STYLE_COUNT - 1;
		Cvar_SetValue ("scr_menubgstyle", val);
		break;
	}
	case DISP_MENUFADEALPHA:
	{
		float val = scr_menubgalpha.value + dir * 0.1f;
		if (val < 0.0f) val = 0.0f;
		if (val > 1.0f) val = 1.0f;
		Cvar_SetValue ("scr_menubgalpha", val);
		break;
	}
	case DISP_TEXTCOLOR:
		Cvar_Set ("scr_conchars_yellow", scr_conchars_yellow.integer ? "0" : "1");
		break;
	}
}

#ifdef GLQUAKE
static qboolean M_DisplayNeedsApply (void)
{
	return VID_MenuNeedApply () || (R_TextureSettingsCanRestart () && R_TextureSettingsPending ());
}

static const char *M_TextureApplyNote (void)
{
	return R_TextureSettingsCanRestart () ? "* Video restart: Display > Apply"
					     : "* Textures update on next map load";
}
#endif

/* The notes.  Each says what the cvar behind the row does, read off the
 * code that consumes it, not off the label. */
static const char *M_Display_Note (int row)
{
	switch (row)
	{
#ifdef GLQUAKE
	case DISP_PRESET:
		return (R_TextureSettingsPending () & R_TEX_PENDING_FULLBRIGHTS) ? M_TextureApplyNote ()
						: "Resolution, textures, lighting, water";
	case DISP_FULLSCREEN:
#ifdef __EMSCRIPTEN__
		return "Switch browser fullscreen";
#else
		return VID_MenuWindowModePending () ? "* Video restart: select Apply Changes"
						    : "Exclusive fullscreen needs Apply";
#endif
	case DISP_RESOLUTION:	return "Select Apply Changes to restart video";
	case DISP_APPLY:	return "Restart video, not the game";
	case DISP_PIXELASPECT:	return "5:6 is 320x200 pixels on a 4:3 screen";	/* scr_pixelaspect */
#elif defined(WEBSOFT)
	case DISP_PRESET:	return "Resolution, filter, particles, lights";
	case DISP_RESOLUTION:	return va ("Rendering at %d x %d", vid.width, vid.height);
	case DISP_SCALEFILTER:	return "Filters the whole image when scaled";
#endif
	case DISP_MENUFADE:	return "Dark is Ironwail's, Raven the original";	/* scr_menubgstyle */
	case DISP_TEXTCOLOR:	return "Highlighted text in yellow, not red";	/* scr_conchars_yellow */
	default:		return NULL;
	}
}



/*
================
M_DrawRowNote

One line under a submenu, for the highlighted row when its name does not say
what it does.  GitHub #98, decided as Ironwail-shaped: Ironwail itself has no
per-row descriptions (only submenu subtitles, which these menus already
print), so a note is written only where a row's effect is not obvious, and
each one says what the cvar behind it actually does.  Drawn centred in the
row each menu leaves free at y = 92 + 8*ITEMS; the search prompt has the row
below.  At most M_ROWNOTE_MAX characters, which tools/test_menu_row_notes.py
holds them to, so a note fits the 320-unit canvas.
================
*/
#define	M_ROWNOTE_MAX	38

static void M_DrawRowNote (int y, const char *note)
{
	/* Reserve the whole help line, even for items without a note.
	 * Moving the cursor must not resize the panel or row strip. */
	M_TextBg_Span ((320 - 8 * M_ROWNOTE_MAX) / 2 + M_CenterOfs(), y, 8 * M_ROWNOTE_MAX);
	if (note && note[0])
		M_Print ((320 - 8 * (int)strlen (note)) / 2, y, note);
}

static void M_Display_Draw (void)
{
	float	r;

	ScrollTitle("gfx/menu/title3.lmp");
	M_PrintWhite (96, 72, "Display Options");

	if (!M_Display_IsSkip(DISP_PRESET))
	{
#if defined(WEBSOFT)
		int i = M_Display_SoftPreset ();
		const char *name = i < 0 ? "User" : soft_presets[i].name;
#else
		int i = M_Display_DetectPreset ();
		const char *name = i < 0 ? "User" : display_preset_names[i];
#endif
#ifdef GLQUAKE
		if (R_TextureSettingsPending () & R_TEX_PENDING_FULLBRIGHTS)
			M_PrintWhite (204, 92 + 8*DISP_PRESET, "*");
#endif
		M_Print (76, 92 + 8*DISP_PRESET, disp_labels[DISP_PRESET]);
		M_PrintWhite (220, 92 + 8*DISP_PRESET, name);
	}

	if (!M_Display_IsSkip(DISP_GAMMA))
	{
		M_Print (76, 92 + 8*DISP_GAMMA, disp_labels[DISP_GAMMA]);
		r = (1.0 - v_gamma.value) / 0.7;
		M_DrawSliderValue (220, 92 + 8*DISP_GAMMA, r, "%.2f", v_gamma.value);
	}

	if (!M_Display_IsSkip(DISP_CONTRAST))
	{
		M_Print (76, 92 + 8*DISP_CONTRAST, disp_labels[DISP_CONTRAST]);
		r = M_Display_Contrast ();
		M_DrawSliderValue (220, 92 + 8*DISP_CONTRAST, r - 1, "%.2f", r);
	}

#ifdef GLQUAKE
	if (!M_Display_IsSkip(DISP_CONSCALE))
	{
		M_Print (76, 92 + 8*DISP_CONSCALE, disp_labels[DISP_CONSCALE]);
		r = VID_ReportConsize();
		M_DrawSliderValue (220, 92 + 8*DISP_CONSCALE, (r-1)/2, "%.2fx", r);
	}

	if (!M_Display_IsSkip(DISP_PIXELASPECT))
	{
		M_Print (76, 92 + 8*DISP_PIXELASPECT, disp_labels[DISP_PIXELASPECT]);
		M_Print (220, 92 + 8*DISP_PIXELASPECT,
			 vid.guipixelaspect == 1.0f ? "Square" : "Stretched");
	}
#endif

	if (!M_Display_IsSkip(DISP_SCRSIZE))
	{
		M_Print (76, 92 + 8*DISP_SCRSIZE, disp_labels[DISP_SCRSIZE]);
		if (scr_viewsize.integer >= 140)
			M_PrintWhite (220, 92 + 8*DISP_SCRSIZE, "Clean");
		else if (scr_viewsize.integer >= 130)
			M_PrintWhite (220, 92 + 8*DISP_SCRSIZE, "Off");
		else if (scr_viewsize.integer >= 120)
			M_PrintWhite (220, 92 + 8*DISP_SCRSIZE, "Mini");
		else
			M_PrintWhite (220, 92 + 8*DISP_SCRSIZE, "Full");
	}

	if (!M_Display_IsSkip(DISP_RENDERING))
		M_Print (76, 92 + 8*DISP_RENDERING, "Rendering...");
	if (!M_Display_IsSkip(DISP_GRAPHICS))
		M_Print (76, 92 + 8*DISP_GRAPHICS, "Misc...");
#ifdef GLQUAKE
	if (!M_Display_IsSkip (DISP_ADVANCED))
		M_Print (76, 92 + 8*DISP_ADVANCED, "Advanced Graphics...");
#endif

	{
#ifdef GLQUAKE
		if (!M_Display_IsSkip(DISP_FULLSCREEN))
		{
			int wmode = VID_MenuGetWindowMode ();
			M_Print (76, 92 + 8*DISP_FULLSCREEN, disp_labels[DISP_FULLSCREEN]);
			if (VID_MenuWindowModePending ())
				M_PrintWhite (204, 92 + 8*DISP_FULLSCREEN, "*");
			M_PrintWhite (220, 92 + 8*DISP_FULLSCREEN,
				wmode == 2 ? "Fullscreen" : wmode == 1 ? "Borderless" : "Windowed");
		}
#elif defined(WEBSOFT)
		if (!M_Display_IsSkip(DISP_CANVASASPECT))
		{
			M_Print (76, 92 + 8*DISP_CANVASASPECT, disp_labels[DISP_CANVASASPECT]);
			M_PrintWhite (220, 92 + 8*DISP_CANVASASPECT, VID_MenuGetAspect ());
		}
#endif

		if (!M_Display_IsSkip(DISP_RESOLUTION))
		{
			qboolean is_current;
			const char *s = VID_MenuGetResolution (&is_current);
			M_Print (76, 92 + 8*DISP_RESOLUTION, disp_labels[DISP_RESOLUTION]);
#ifdef GLQUAKE
			if (!is_current)
				M_PrintWhite (204, 92 + 8*DISP_RESOLUTION, "*");
#endif
			if (is_current)
				M_PrintWhite (220, 92 + 8*DISP_RESOLUTION, s);
			else
				M_Print (220, 92 + 8*DISP_RESOLUTION, s);
		}

#ifdef WEBSOFT
		if (!M_Display_IsSkip(DISP_SCALEFILTER))
		{
			M_Print (76, 92 + 8*DISP_SCALEFILTER, disp_labels[DISP_SCALEFILTER]);
			M_PrintWhite (220, 92 + 8*DISP_SCALEFILTER,
				VID_MenuGetTexFilter () ? "Pixel Art" : "Nearest");
		}
#elif defined(GLQUAKE)
		if (!M_Display_IsSkip(DISP_MSAA))
		{
			/* "Antialiasing" drives FXAA now (see M_Display_AdjustSliders);
			 * window MSAA was removed for uhexen2-zroc. */
			M_Print (76, 92 + 8*DISP_MSAA, disp_labels[DISP_MSAA]);
			M_PrintWhite (220, 92 + 8*DISP_MSAA,
				      Cvar_VariableValue("gl_fxaa") > 0 ? "FXAA" : "Off");
		}

		if (!M_Display_IsSkip(DISP_VSYNC))
		{
			int vsync = VID_MenuGetVSync ();
			M_Print (76, 92 + 8*DISP_VSYNC, disp_labels[DISP_VSYNC]);
			M_PrintWhite (220, 92 + 8*DISP_VSYNC,
				vsync == -1 ? "Adaptive" : vsync ? "On" : "Off");
		}
#endif

		if (!M_Display_IsSkip(DISP_MAXFPS))
		{
			M_Print (76, 92 + 8*DISP_MAXFPS, disp_labels[DISP_MAXFPS]);
			if ((int)host_maxfps.value <= 0)
				M_PrintWhite (220, 92 + 8*DISP_MAXFPS, "Unlimited");
			else
				M_PrintWhite (220, 92 + 8*DISP_MAXFPS, va("%d", (int)host_maxfps.value));
		}

		if (!M_Display_IsSkip(DISP_SHOWFPS))
		{
			M_Print (76, 92 + 8*DISP_SHOWFPS, disp_labels[DISP_SHOWFPS]);
			M_DrawCheckbox (220, 92 + 8*DISP_SHOWFPS, (int)Cvar_VariableValue("showfps"));
		}

#ifdef GLQUAKE
		if (!M_Display_IsSkip(DISP_APPLY))
			M_Print (76, 92 + 8*DISP_APPLY, disp_labels[DISP_APPLY]);
#endif
	}

	if (!M_Display_IsSkip(DISP_MENUFADE))
	{
		M_Print (76, 92 + 8*DISP_MENUFADE, disp_labels[DISP_MENUFADE]);
		M_PrintWhite (220, 92 + 8*DISP_MENUFADE,
			M_MenuBgStyleName (M_MenuBgStyle ()));
	}
	if (!M_Display_IsSkip(DISP_MENUFADEALPHA))
	{
		M_Print (76, 92 + 8*DISP_MENUFADEALPHA, disp_labels[DISP_MENUFADEALPHA]);
		M_DrawSliderValue (220, 92 + 8*DISP_MENUFADEALPHA,
			scr_menubgalpha.value, "%.1f", scr_menubgalpha.value);
	}
	if (!M_Display_IsSkip(DISP_TEXTCOLOR))
	{
		M_Print (76, 92 + 8*DISP_TEXTCOLOR, disp_labels[DISP_TEXTCOLOR]);
		M_PrintWhite (220, 92 + 8*DISP_TEXTCOLOR,
			scr_conchars_yellow.integer ? "Yellow" : "Red");
	}

	/* Mouse hover */
	{
		int hover = M_MouseToMenuItem(menu_mouse_y, 92, 8, DISP_ITEMS);
		if (hover >= 0 && !M_Display_IsSkip(hover))
			display_cursor = hover;
	}

	if (!M_Display_IsSkip(display_cursor))
	{
		M_DrawCharacter (64, 92 + display_cursor*8, 12+((int)(realtime*4)&1));
		M_DrawRowNote (92 + 8*DISP_ITEMS, M_Display_Note (display_cursor));
	}
	else
		M_DrawRowNote (92 + 8*DISP_ITEMS, M_Filter_Active () ? "No matches" : NULL);
	if (M_Filter_Active ())
	{
		int y = 92 + 8*(DISP_ITEMS + 1);
		/* Use the gap below the title on a short canvas. */
		M_Filter_Draw (64, y + 8 <= M_ScreenYToCanvasY (glheight) ? y : 82);
	}
}

static qboolean M_Display_IsSkip (int cursor)
{
	if (cursor < 0 || cursor >= DISP_ITEMS)
		return true;
#ifdef GLQUAKE
	/* Searching Display for an effect also finds the page it lives on. */
	if (cursor == DISP_ADVANCED && M_Filter_Active ())
		return !M_Filter_Matches (disp_labels[cursor]) && !M_Advanced_HasMatch ();
#else
	if (cursor == DISP_SEP)
		return true;
#endif
#if defined(WEBSOFT)
	/* What stays, checked by tools/menu_soft_parity.py against the cvars
	 * each row writes and the sources CMake compiles into the build.
	 *
	 * soft-ok: DISP_PRESET, DISP_GAMMA, DISP_CONTRAST, DISP_SCRSIZE,
	 *          DISP_CANVASASPECT, DISP_RESOLUTION, DISP_SCALEFILTER,
	 *          DISP_MAXFPS, DISP_SHOWFPS, DISP_MENUFADE, DISP_MENUFADEALPHA,
	 *          DISP_TEXTCOLOR
	 *
	 * DISP_MENUFADE, DISP_MENUFADEALPHA: menu.c draws every backdrop style
	 * itself, Raven's through draw.c's Draw_FadeScreen and the rest through
	 * draw_soft_web.c's stippled Draw_FillAlpha.
	 *
	 * DISP_TEXTCOLOR: draw.c's Draw_RefreshCharset swaps the glyphs. */
	/* Separators and submenu links: no cvar to check.
	 *
	 * soft-nav: DISP_RENDERING, DISP_GRAPHICS, DISP_SEP */
#endif
#ifdef GLQUAKE
	if (cursor == DISP_SEP2 || (cursor == DISP_APPLY && !M_DisplayNeedsApply ()))
		return true;
#endif
	/* Nothing to dim when there is no backdrop at all -- style Off and no
	 * text strips (scr_menubg) either; the strips are scaled by it too.  A
	 * slider that visibly does nothing is worse than an absent one. */
	if (cursor == DISP_MENUFADEALPHA && M_MenuBgStyle () == MENUBG_STYLE_OFF
	    && !scr_menubg.integer)
		return true;
	if (M_Filter_Active() && !M_Filter_Matches(disp_labels[cursor]))
		return true;
	return false;
}

static void M_Display_Key (int k)
{
	if (M_OptionsFilterKey (k, &display_cursor, DISP_ITEMS, M_Display_IsSkip))
		return;

	switch (k)
	{
	case K_ESCAPE:
		if (M_Filter_Active ())
		{
			M_Filter_Clear ();
			return;
		}
		M_Menu_Options_f ();
		break;
	case K_ENTER:
		m_entersound = true;
		if (display_cursor == DISP_RENDERING)
		{
			M_Menu_Rendering_f ();
			return;
		}
		if (display_cursor == DISP_GRAPHICS)
		{
			M_Menu_Graphics_f ();
			return;
		}
#ifdef GLQUAKE
		if (display_cursor == DISP_ADVANCED)
		{
			M_Menu_Advanced_f ();
			return;
		}
		if (display_cursor == DISP_APPLY)
		{
			VID_MenuApply ();
			/* Reset cursor to first valid item after apply, since some items may now be skipped */
			display_cursor = 0;
			while (display_cursor < DISP_ITEMS && M_Display_IsSkip(display_cursor))
				display_cursor++;
			if (display_cursor >= DISP_ITEMS)
				display_cursor = 0;
			return;
		}
#endif
		M_Display_AdjustSliders (1);
		return;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = DISP_ITEMS;
			do {
				display_cursor--;
				if (display_cursor < 0)
					display_cursor = DISP_ITEMS-1;
			} while (M_Display_IsSkip (display_cursor) && --guard > 0);
		}
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = DISP_ITEMS;
			do {
				display_cursor++;
				if (display_cursor >= DISP_ITEMS)
					display_cursor = 0;
			} while (M_Display_IsSkip (display_cursor) && --guard > 0);
		}
		break;
	case K_LEFTARROW:
		M_Display_AdjustSliders (-1);
		break;
	case K_RIGHTARROW:
		M_Display_AdjustSliders (1);
		break;
	}
}


#ifdef GLQUAKE
//=============================================================================
/* ADVANCED GRAPHICS */

enum
{
	ADV_CROSSHAIR, ADV_SIZE, ADV_OPACITY, ADV_BLOOD, ADV_DETAIL, ADV_FOG,
	ADV_BLOOM, ADV_CAUSTICS, ADV_REFLECTIONS, ADV_PLANAR, ADV_REFRACT, ADV_SHADOWS, ADV_RUST,
	ADV_SHINE, ADV_CHROME, ADV_ENVMAP, ADV_PARALLAX, ADV_AUTOEXPOSURE, ADV_ITEMS
};

static int advanced_cursor;
static const struct
{
	const char *label;
	cvar_t *var;
	const char *note;
} advanced_rows[ADV_ITEMS] =
{
	{"Crosshair Image", &crosshair_image, "Off, two built-ins, then loaded images"},
	{"Image Size", &crosshair_image_pixels, "Native or 16-64 screen pixels"},
	{"Image Opacity", &crosshair_image_alpha, "Only affects image crosshairs"},
	{"Blood Screen", &r_bloodscreen, "Armour includes fully absorbed hits"},
	{"Detail Texture", &r_detail, "Adds grain to walls and floors"},
	{"Fog Density", NULL, "Current map only; keeps the fog colour"},
	{"Bloom", &r_bloom, "Glow around bright areas"},
	{"Caustics", &r_caustics, "Underwater light patterns"},
	{"Reflections", &r_water_reflection, "Needs TextEff/Shinywater"},
	{"Planar Water", &r_water_planar, NULL},	/* M_Advanced_Note, per level */
	{"Refraction", &r_water_refract, "Ripples what is under clear water"},
	{"Shadows", &r_shadows, "Projected model shadows; session only"},
	{"Rust", &r_rusty, "Needs TextEff surface maps"},
	{"Shine", &r_shiny, "Needs TextEff surface maps"},
	{"Chrome", &r_chrome, "Needs TextEff model maps"},
	{"Sky Chrome", &r_skychrome, "Skybox on _reflect skins and pimped models"},
	{"Parallax", &r_offsetmapping, "Depth from height in _norm alpha or _bump"},
	{"Auto Exposure", &r_hdr_irisadaptation, "Eye adaptation; needs HDR Tonemap"}
};

static qboolean M_Advanced_IsSkip (int i)
{
	if (i < 0 || i >= ADV_ITEMS)
		return true;
	return !M_Filter_Matches (advanced_rows[i].label) &&
		(!advanced_rows[i].var || !M_Filter_Matches (advanced_rows[i].var->name));
}

static qboolean M_Advanced_HasMatch (void)
{
	int i;
	for (i = 0; i < ADV_ITEMS; i++)
		if (!M_Advanced_IsSkip (i))
			return true;
	return false;
}

static void M_Advanced_Move (int dir)
{
	int guard = ADV_ITEMS;
	do {
		advanced_cursor = (advanced_cursor + dir + ADV_ITEMS) % ADV_ITEMS;
	} while (M_Advanced_IsSkip (advanced_cursor) && --guard);
}

static void M_Menu_Advanced_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_advanced;
	m_entersound = true;
	if (M_Filter_Matches (disp_labels[DISP_ADVANCED]))
		M_Filter_Clear ();
	else if (M_Advanced_IsSkip (advanced_cursor))
		M_Advanced_Move (1);
}

/* The picker is one ring: off, glyph, reticle, then the dense set the
 * renderer actually loaded. Never remember a texture ID across a restart. */
static int M_Advanced_Sight (int count)
{
	int image = crosshair_image.integer;
	if (!crosshair.integer)
		return 0;
	if (image >= 0 && image < count)
		return 3 + image;
	return crosshair.integer == 2 ? 2 : 1;
}

static void M_Advanced_Adjust (int dir)
{
	cvar_t *var = advanced_rows[advanced_cursor].var;
	float f;
	int caustics, detail, count, blood, sight;

	if (M_Advanced_IsSkip (advanced_cursor))
		return;
	S_LocalSound ("raven/menu3.wav");
	switch (advanced_cursor)
	{
	case ADV_CROSSHAIR:
		R_TextEff_Counts (&caustics, &detail, &count, &blood);
		sight = (M_Advanced_Sight (count) + dir + count + 3) % (count + 3);
		Cvar_SetValueQuick (&crosshair, sight == 2 ? 2 : sight != 0);
		if (sight)
			Cvar_SetValueQuick (var, sight >= 3 ? sight - 3 : -1);
		break;
	case ADV_SIZE:
		f = R_TextEff_CrosshairPixels ();
		if ((f == 16 && dir < 0) || (f == 64 && dir > 0))
			Cvar_SetQuick (var, "");
		else if (!f)
			Cvar_SetValueQuick (var, dir > 0 ? 16 : 64);
		else
			Cvar_SetValueQuick (var, CLAMP (16, f + dir * 4, 64));
		break;
	case ADV_OPACITY:
		f = R_TextEff_CrosshairOpacity () + dir * 0.05f;
		Cvar_SetValueQuick (var, CLAMP (0, f, 1));
		break;
	case ADV_FOG:
		f = Fog_GetDensity () + dir * 0.01f;
		Cmd_ExecuteString (va ("fog %.3f", CLAMP (0, f, 1)), src_command);
		break;
	case ADV_BLOOD:
	case ADV_SHADOWS:
	case ADV_PARALLAX:
		Cvar_SetValueQuick (var, (CLAMP (0, var->integer, 2) + dir + 3) % 3);
		break;
	case ADV_PLANAR:
		Cvar_SetValueQuick (var, (CLAMP (0, var->integer, 3) + dir + 4) % 4);
		break;
	default:
		Cvar_SetValueQuick (var, !var->integer);
		break;
	}
}

/* The line under the menu for the highlighted row: what is missing when
 * the row cannot show its effect, else the row's own note.  Planar Water's
 * four levels differ in what the reflection holds and what it costs, which
 * the value names alone do not say, so it has one note per level (#30). */
static const char *M_Advanced_Note (int row)
{
	static const char *const planar[] = {
		"Water shows no mirror image",
		"Room, no monsters; half resolution",
		"Room and monsters; half resolution",
		"Room and monsters; full resolution"
	};
	int caustics, detail, count, blood, sight;

	if (M_Advanced_IsSkip (row))
		return "No matches";
	R_TextEff_Counts (&caustics, &detail, &count, &blood);
	sight = M_Advanced_Sight (count);
	if (row <= ADV_OPACITY && !count)
		return "No TextEff crosshair images loaded";
	if (row <= ADV_OPACITY && crosshair_image.integer >= count && sight)
		return "Missing image; using built-in sight";
	if ((row == ADV_SIZE || row == ADV_OPACITY) && sight < 3)
		return "Select an image to see this setting";
	if (row == ADV_BLOOD && !blood)
		return "No TextEff blood images loaded";
	if (row == ADV_DETAIL && !detail)
		return "No TextEff detail texture loaded";
	if (row == ADV_CAUSTICS && !caustics)
		return "Uses the built-in underwater pattern";
	if (row == ADV_PLANAR)
		return planar[CLAMP (0, r_water_planar.integer, 3)];
	/* The refraction rides the reflection's pass and target (#1304 W2). */
	if (row == ADV_REFRACT && r_water_planar.integer <= 0)
		return "Needs Planar Water";
	return advanced_rows[row].note;
}

static void M_Advanced_Draw (void)
{
	static const char *const sights[] = {"Off", "Plus", "Reticle"};
	static const char *const blood_modes[] = {"Off", "Health", "Armour"};
	static const char *const shadows[] = {"Off", "Flat", "Slope"};
	static const char *const planar[] = {"Off", "Low", "Medium", "High"};
	static const char *const parallax[] = {"Off", "Offset", "Relief"};
	int first = M_OptionsFirstRow (m_advanced);
	int caustics, detail, count, blood, sight, i;
	int hover = M_MouseToMenuItem (menu_mouse_y, first, 8, ADV_ITEMS);

	if (!M_Advanced_IsSkip (hover) && M_PointerCanvasX () < 236)
		advanced_cursor = hover;
	M_ScrollTitleAt ("gfx/menu/title3.lmp", first - 92);
	M_PrintWhite (92, first - 16, "Advanced Graphics");
	R_TextEff_Counts (&caustics, &detail, &count, &blood);
	sight = M_Advanced_Sight (count);
	for (i = 0; i < ADV_ITEMS; i++)
	{
		int y = first + 8*i;
		const char *value;
		cvar_t *var = advanced_rows[i].var;
		if (M_Advanced_IsSkip (i))
			continue;
		M_Print (20, y, advanced_rows[i].label);
		switch (i)
		{
		case ADV_CROSSHAIR:
			value = sight < 3 ? sights[sight] : va ("%d of %d", sight - 2, count);
			break;
		case ADV_SIZE:
			value = *var->string ? va ("%g px", R_TextEff_CrosshairPixels ()) : "Native";
			break;
		case ADV_OPACITY:
			value = va ("%.0f%%", 100 * R_TextEff_CrosshairOpacity ());
			break;
		case ADV_BLOOD:   value = blood_modes[CLAMP (0, var->integer, 2)]; break;
		case ADV_FOG:     value = va ("%.3g", Fog_GetDensity ()); break;
		case ADV_SHADOWS: value = shadows[CLAMP (0, var->integer, 2)]; break;
		case ADV_PLANAR:  value = planar[CLAMP (0, var->integer, 3)]; break;
		case ADV_PARALLAX: value = parallax[CLAMP (0, var->integer, 2)]; break;
		default:          value = var->integer ? "On" : "Off"; break;
		}
		M_PrintWhite (152, y, value);
	}
	M_Print (248, first, "Preview");
	Draw_FillAlpha (240, first + 12, 72, 72, 0.12f, 0.12f, 0.12f, 0.85f);
	if (sight)
		Draw_CrosshairPreview (276, first + 48, 64);
	else
		M_PrintWhite (264, first + 44, "Off");
	if (!M_Advanced_IsSkip (advanced_cursor))
		M_DrawCharacter (8, first + 8*advanced_cursor, 12 + ((int)(realtime*4)&1));
	M_DrawRowNote (first + 8*ADV_ITEMS, M_Advanced_Note (advanced_cursor));
	M_Filter_Draw (20, first + 8*(ADV_ITEMS + 1));
}

static void M_Advanced_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		if (M_Filter_Active ())
			M_Filter_Clear ();
		else
			M_Menu_Display_f ();
		break;
	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		M_Advanced_Move (k == K_UPARROW ? -1 : 1);
		break;
	case K_ENTER:
	case K_LEFTARROW:
	case K_RIGHTARROW:
		M_Advanced_Adjust (k == K_LEFTARROW ? -1 : 1);
		break;
	default:
		if (M_Filter_HandleKey (k) && M_Advanced_IsSkip (advanced_cursor))
			M_Advanced_Move (1);
		break;
	}
}
#endif

//=============================================================================
/* RENDERING SUBMENU */

enum
{
	REND_RENDERSCALE = 0,
	REND_SOFTEMU,
	REND_MDLWARP,
	REND_SPANS,
	REND_DITHER,
	REND_TEXFILTER,
	REND_ANISOTROPY,
	REND_EXTTEXTURES,
	REND_LEGACYALPHA,
	REND_LMBICUBIC,
	REND_PARTICLES,
	REND_SOFTPARTICLES,
	REND_FULLBRIGHTS,
	REND_DYNLIGHT,
	REND_WATERCOLOR,
	REND_WATERALPHA,
	REND_WATERWARP,
	REND_LIQUIDWARP,
	REND_GLOWS,
	REND_FLASHINTENSITY,
	REND_FXAA,
	REND_MOTIONBLUR,
	REND_HDR,
	REND_HDR_EXPOSURE,
	REND_RENDERER,
	REND_ITEMS
};
COMPILE_TIME_ASSERT (menu_rendering_fits, 92 + 8 * (REND_ITEMS + 2) <= MENU_CONTENT_HEIGHT);

static int	rendering_cursor;

/* Label table — single source of truth for both M_Print and search match.
 * Order must mirror the REND_* enum.  Search is case-insensitive substring. */
static const char *rend_labels[REND_ITEMS] = {
	"Render Scale  :",	/* REND_RENDERSCALE */
	"Retro Mode    :",	/* REND_SOFTEMU */
	"Model Warp    :",	/* REND_MDLWARP */
	"Retro Spans   :",	/* REND_SPANS */
	"Dither Amount :",	/* REND_DITHER */
	"Textures      :",	/* REND_TEXFILTER */
	"Anisotropy    :",	/* REND_ANISOTROPY */
	"HD Textures   :",	/* REND_EXTTEXTURES */
	"Old Skin Alpha:",	/* REND_LEGACYALPHA */
	"Smooth Lmaps  :",	/* REND_LMBICUBIC */
	"Particles     :",	/* REND_PARTICLES */
	"Soft Sprites  :",	/* REND_SOFTPARTICLES */
	"Fullbrights   :",	/* REND_FULLBRIGHTS */
	"Dynamic Light :",	/* REND_DYNLIGHT */
	"Water Tint    :",	/* REND_WATERCOLOR */
	"Water Alpha   :",	/* REND_WATERALPHA */
	"Water Warp    :",	/* REND_WATERWARP */
	"Liquid Warp   :",	/* REND_LIQUIDWARP */
#if defined(WEBSOFT)
	"Muzzle Flashes:",	/* REND_GLOWS */
#else
	"Glows         :",	/* REND_GLOWS */
#endif
	"Dyn Light Str :",	/* REND_FLASHINTENSITY */
	"FXAA          :",	/* REND_FXAA */
	"Motion Blur   :",	/* REND_MOTIONBLUR */
	"HDR Tonemap   :",	/* REND_HDR */
	"HDR Exposure  :",	/* REND_HDR_EXPOSURE */
	"Renderer *    :",	/* REND_RENDERER */
};

/* Startup choices, not a list of detected drivers.  Show the Renderer row
 * only when this build offers a choice; the active driver can differ from
 * the saved choice (auto selection or fallback). */
static const char *available_renderers[] = {
#if defined(WEBSOFT)
	"software",
#elif defined(USE_GLES)
	"gles",
#else
#ifdef USE_SDL_GPU
#ifdef RG_ONLY
	"metal",	/* macOS: SDL_GPU's Metal driver, alone (#340) */
#else
	"opengl",
	"vulkan",	/* SDL_GPU's drivers (#340): each starts -gpu on it */
#ifdef _WIN32
	"direct3d12",
#endif
	"auto",		/* SDL_GPU if its probe passes, else OpenGL (#103) */
#define M_RENDERER_AUTO
#endif
#else
	"opengl",
#endif
#endif
};

/* r_renderer's names as the menu shows them. */
static const char *M_RendererLabel (const char *name)
{
	if (!strcmp (name, "opengl"))		return "OpenGL";
	if (!strcmp (name, "gles"))		return "OpenGL ES";
	if (!strcmp (name, "software"))		return "Software";
	if (!strcmp (name, "vulkan"))		return "Vulkan";
	if (!strcmp (name, "direct3d12"))	return "Direct3D 12";
	if (!strcmp (name, "metal"))		return "Metal";
	if (!strcmp (name, "auto"))		return "Auto";
	return name;
}

#ifdef M_RENDERER_AUTO
/* The Renderer row's value when it reads auto: what auto chose this run,
 * "Auto: Vulkan" or "Auto: OpenGL", within the 12 columns right of x=220
 * (so D3D12, not "Direct3D 12"); "Auto*" when auto did not decide this run
 * and so takes effect at the next start. */
static const char *M_RendererAutoValue (void)
{
	const char *now = VID_RendererName ();

	if (!VID_RendererAuto ())
		return "Auto*";
	return va ("Auto: %s", strcmp (now, "direct3d12") ? M_RendererLabel (now) : "D3D12");
}
#endif
#define NUM_AVAILABLE_RENDERERS \
	(sizeof (available_renderers) / sizeof (available_renderers[0]))

static qboolean M_Rendering_IsSkip (int i)
{
	if (i < 0 || i >= REND_ITEMS)
		return true;
#if defined(WEBSOFT)
	/* GPU-only rows have no counterpart in the software rasterizer, and a
	 * slider that cannot move anything does not belong in the menu.  Most of
	 * their cvars are still registered here (r_soft_web.c, r_main.c), with the
	 * GL defaults; some are not (r_motionblur, r_legacy_special_trans_alpha),
	 * so a software session drops those from config.cfg: GitHub #362. */
	switch (i)
	{
	case REND_RENDERSCALE:
	case REND_SOFTEMU:
	case REND_MDLWARP:
	case REND_SPANS:	/* the rasteriser already steps by 8 */
	case REND_DITHER:
	case REND_TEXFILTER:
	case REND_ANISOTROPY:
	case REND_EXTTEXTURES:
	case REND_LEGACYALPHA:
	case REND_LMBICUBIC:
	case REND_FXAA:
	case REND_MOTIONBLUR:
	case REND_HDR:
	case REND_HDR_EXPOSURE:
	case REND_RENDERER:	/* hidden here; the GL side hides it while the count is 1 */
		return true;
	default:
		break;
	}
	/* The complement, spelled out so tools/menu_soft_parity.py can hold
	 * every row to a decision.  These do reach something real in the
	 * software build; the script checks that claim against the cvars each
	 * row writes and the sources CMake compiles into it.
	 *
	 * soft-ok: REND_PARTICLES, REND_SOFTPARTICLES, REND_FULLBRIGHTS,
	 *          REND_DYNLIGHT, REND_WATERCOLOR, REND_WATERALPHA,
	 *          REND_WATERWARP, REND_LIQUIDWARP, REND_GLOWS,
	 *          REND_FLASHINTENSITY */
#else
	/* Hide controls whose backing GL feature this context does not have,
	 * rather than offering a slider that silently does nothing.  On the ES
	 * tier both of these are extensions that a browser may not expose.
	 * d2c46f078. */
	if (i == REND_ANISOTROPY && !gl_renderer_caps.anisotropy)
		return true;
	if ((i == REND_HDR || i == REND_HDR_EXPOSURE) && !gl_renderer_caps.float_color_buffer)
		return true;
	/* One backend in this binary means nothing to choose: hide the row
	 * rather than offer a choice of one.  When #340 lands, the table
	 * above gains "sdl-gpu" and this stops firing.  GitHub #103. */
	if (i == REND_RENDERER && NUM_AVAILABLE_RENDERERS <= 1)
		return true;
#endif
	return M_Filter_Active() && !M_Filter_Matches(rend_labels[i]);
}

static void M_Menu_Rendering_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_rendering;
	m_entersound = true;
	M_Filter_Clear ();
	/* The first rows are GPU-only. */
	M_OptionsSelectVisible (&rendering_cursor, REND_ITEMS, M_Rendering_IsSkip);
}

static void M_Rendering_AdjustSliders (int dir)
{
	S_LocalSound ("raven/menu3.wav");

	switch (rendering_cursor)
	{
	case REND_RENDERSCALE:
	{
		static const float scale_steps[] = { 0.25f, 0.33f, 0.50f, 0.67f, 0.75f, 1.0f };
		int i, num = sizeof(scale_steps) / sizeof(scale_steps[0]);
		float cur = r_scale.value;
		for (i = 0; i < num; i++)
		{
			if (scale_steps[i] >= cur - 0.01f)
				break;
		}
		i += dir;
		if (i < 0) i = 0;
		if (i >= num) i = num - 1;
		Cvar_SetValue ("r_scale", scale_steps[i]);
		break;
	}
	case REND_SOFTEMU:
	{
		int v = (int)r_softemu.value + dir;
		if (v < 0) v = 3;
		if (v > 3) v = 0;
		Cvar_SetValue ("r_softemu", v);
		break;
	}
	/* The affine texture mapping the software rasteriser had on models.
	 * Tri-state because the shipped -1 is not a boolean: it means "follow
	 * Retro Mode", which turns it on at Colormap and leaves it off below.
	 * The one softemu sub-cvar Ironwail exposes too.  uhexen2-ktjv. */
	case REND_MDLWARP:
	{
		float	v = r_softemu_mdl_warp.value;
		int	state = (v < 0.0f) ? 0 : (v == 0.0f) ? 1 : 2;

		state = (state + dir) % 3;
		if (state < 0)
			state += 3;
		Cvar_Set ("r_softemu_mdl_warp",
			  state == 0 ? "-1" : state == 1 ? "0" : "1");
		break;
	}
	/* The world's half of the same look: texture coordinates exact every 8
	 * pixels and linear between, as D_DrawSpans8 stepped them.  #176. */
	case REND_SPANS:
#ifndef WEBSOFT	/* the software build has no such cvar: its rasteriser IS the spans */
		Cvar_SetValue ("r_softemu_spans", !r_softemu_spans.integer);
#endif
		break;
	case REND_DITHER:
	{
		float f = r_dither.value + dir * 0.25;
		if (f < 0) f = 0;
		if (f > 2) f = 2;
		Cvar_SetValue ("r_dither", f);
		break;
	}
	case REND_TEXFILTER:
		VID_MenuAdjustTexFilter ();
		break;
	case REND_ANISOTROPY:
		VID_MenuAdjustAnisotropy (dir);
		break;
	case REND_LMBICUBIC:
		Cvar_SetValue ("r_lightmap_bicubic", !r_lightmap_bicubic.integer);
		break;
	case REND_PARTICLES:
#if defined(WEBSOFT)
		/* The rasterizer has one shape. Leave the GL style alone. */
		Cvar_SetValue ("r_drawparticles", !r_drawparticles.integer);
#else
		Cvar_SetValue ("gl_particles", !gl_particles.integer);
#endif
		break;
	case REND_SOFTPARTICLES:
		Cvar_SetValue ("r_softparticles", !r_softparticles.integer);
		break;
	case REND_FULLBRIGHTS:
		Cvar_SetValue ("gl_fullbrights", !gl_fullbrights.integer);
		break;
	case REND_EXTTEXTURES:
		Cvar_SetValue ("r_external_textures",
			       Cvar_VariableValue("r_external_textures") ? 0 : 1);
		break;
	case REND_LEGACYALPHA:
		Cvar_SetValue ("r_legacy_special_trans_alpha",
			       Cvar_VariableValue("r_legacy_special_trans_alpha") ? 0 : 1);
		break;
	case REND_DYNLIGHT:
		Cvar_SetValue ("r_dynamic", r_dynamic.integer ? 0 : 1);
		break;
	case REND_WATERCOLOR:
	{
		int v = (int)Cvar_VariableValue("r_watercolor") + dir;
		if (v < 0) v = 3;
		if (v > 3) v = 0;
		Cvar_SetValue ("r_watercolor", v);
		break;
	}
	case REND_WATERALPHA:
	{
		float f = r_wateralpha.value + dir * 0.05f;
		if (f < 0.1f) f = 0.1f;
		if (f > 1.0f) f = 1.0f;
		Cvar_SetValue ("r_wateralpha", f);
		break;
	}
	case REND_WATERWARP:
		Cvar_SetValue ("r_waterwarp", !r_waterwarp.integer);
		GL_PostProcess_RequestWaterwarpPreview(0.5f);	/* 500ms preview */
		break;
	case REND_LIQUIDWARP:
	{
		/* Strength of the warp on the liquid surface itself, as a
		 * percentage of vanilla.  Stops at 200%: the engine clamps
		 * gl_waterwarp_amount at 4, but past double the stock throw the
		 * turb stops reading as a moving surface and starts reading as a
		 * broken texture, which is not something to offer in a menu.
		 * gl_waterwarp_speed stays a console knob -- this row is the one
		 * people mean when they say the water is too much. */
		float f = gl_waterwarp_amount.value + dir * 0.1f;
		if (f < 0.0f) f = 0.0f;
		if (f > 2.0f) f = 2.0f;
		Cvar_SetValue ("gl_waterwarp_amount", f);
		break;
	}
	case REND_GLOWS:
	{
#if defined(WEBSOFT)
		/* Only the muzzle light and acid flash sprite reach this build. */
		Cvar_SetValue ("gl_missile_glows", !gl_missile_glows.integer);
#else
		/* cycle: Off(0) -> Torch Only(1) -> Reduced(2) -> All(3) */
		int cur;
		if (!gl_glows.integer)
			cur = 0;
		else if (!gl_missile_glows.integer)
			cur = 1;
		else if (gl_glow_intensity.value < 0.9f)
			cur = 2;
		else
			cur = 3;
		if (dir > 0) { if (++cur > 3) cur = 0; }
		else         { if (--cur < 0) cur = 3; }
		Cvar_SetValue ("gl_glows", cur >= 1 ? 1 : 0);
		Cvar_SetValue ("gl_missile_glows", cur >= 2 ? 1 : 0);
		Cvar_SetValue ("gl_other_glows", cur >= 2 ? 1 : 0);
		Cvar_SetValue ("gl_glow_intensity", cur >= 3 ? 1.0f : 0.4f);
#endif
		break;
	}
	case REND_FLASHINTENSITY:
	{
		float f = gl_flashintensity.value + dir * 0.25f;
		if (f < 0) f = 0;
		if (f > 2) f = 2;
		Cvar_SetValue ("gl_flashintensity", f);
		break;
	}
	case REND_FXAA:
		Cvar_SetValue ("gl_fxaa", !gl_fxaa.integer);
		break;
	case REND_MOTIONBLUR:
	{
		float f = Cvar_VariableValue("r_motionblur") + dir * 0.25f;
		if (f < 0) f = 0;
		if (f > 1) f = 1;
		Cvar_SetValue ("r_motionblur", f);
		break;
	}
	case REND_HDR:
		Cvar_SetValue ("r_hdr", r_hdr.integer ? 0 : 1);
		break;
	case REND_HDR_EXPOSURE:
	{
		float f = r_hdr_exposure.value + dir * 0.1f;
		if (f < 0.1f) f = 0.1f;
		if (f > 4.0f) f = 4.0f;
		Cvar_SetValue ("r_hdr_exposure", f);
		break;
	}
	case REND_RENDERER:
	{
		/* Cycle r_renderer among the backends this binary was compiled
		 * with: OpenGL and SDL_GPU's drivers on the desktop GL build; the
		 * row is hidden where there is one.  The new value needs a quit +
		 * relaunch -- vid_restart only re-inits the video mode, it cannot
		 * change the renderer. GitHub #103. */
		int i, num = NUM_AVAILABLE_RENDERERS;
		const char *cur = Cvar_VariableString ("r_renderer");
		for (i = 0; i < num; i++)
		{
			if (!strcmp (available_renderers[i], cur))
				break;
		}
		i += dir;
		if (i < 0) i = num - 1;
		if (i >= num) i = 0;
		Cvar_Set ("r_renderer", available_renderers[i]);
		break;
	}
	}
}

static const char *M_Rendering_Note (int row)
{
#ifdef WEBSOFT
	if (row == REND_WATERALPHA && !(int)Cvar_VariableValue ("r_transwater"))
		return "Enable water blending: r_transwater 1";
#endif
	switch (row)
	{
	case REND_RENDERSCALE:	return "3D drawn at a fraction of the window";	/* r_scale */
	case REND_SOFTEMU:	return "Software-era 8-bit palette look";	/* r_softemu */
	case REND_MDLWARP:	return "Software-style model warping";		/* r_softemu_mdl_warp */
	case REND_SPANS:	return "1997 spans: perspective every 8/320";	/* r_softemu_spans */
	case REND_DITHER:	return "Dither strength in Retro Mode";		/* r_dither */
#ifdef GLQUAKE
	case REND_EXTTEXTURES:
	case REND_LEGACYALPHA:
	case REND_FULLBRIGHTS:	return M_TextureApplyNote ();
#else
	case REND_FULLBRIGHTS:	return "Self-lit palette colors (live)";	/* gl_fullbrights */
#endif
	case REND_LMBICUBIC:	return "Smoother lightmaps, at a small cost";	/* r_lightmap_bicubic */
	case REND_SOFTPARTICLES: return "Fade sprites where they cut into walls";	/* r_softparticles */
	case REND_WATERCOLOR:	return "Screen tint while underwater";		/* r_watercolor */
	case REND_WATERALPHA:	return "Opacity of translucent water";		/* r_wateralpha */
	case REND_WATERWARP:	return "Wobble the view while underwater";	/* r_waterwarp */
	case REND_LIQUIDWARP:	return "Ripple strength on liquid surfaces";	/* gl_waterwarp_amount */
	case REND_FLASHINTENSITY: return "Reach of muzzle and effect lights";	/* gl_flashintensity */
	case REND_HDR:		return "ACES tonemapping for bright scenes";	/* r_hdr */
	case REND_RENDERER:	/* r_renderer */
#ifdef M_RENDERER_AUTO
		/* auto's meaning, in the 40 columns the panel has */
		if (!strcmp (Cvar_VariableString ("r_renderer"), "auto"))
		{
			if (VID_RendererAuto ())
				return "Auto: SDL_GPU if supported, else OpenGL";
			/* -gpu wins over auto, at the next start too */
			if (COM_CheckParm ("-gpu"))
				return "* -gpu overrides Auto at every start";
			return "* Game restart: Auto picks the driver";
		}
#endif
		return "* Game restart required: quit + reopen";
	default:		return NULL;
	}
}

static void M_Rendering_Draw (void)
{
	float	r;
	qboolean available;
	int	aniso;
	int	first = M_OptionsFirstRow (m_rendering);
#ifdef GLQUAKE
	unsigned int pending = R_TextureSettingsPending ();
#endif

	ScrollTitle("gfx/menu/title3.lmp");
	M_PrintWhite (96, 72, "Rendering");

	if (!M_Rendering_IsSkip(REND_RENDERSCALE))
	{
		M_Print (76, first + 8*REND_RENDERSCALE, rend_labels[REND_RENDERSCALE]);
		if (r_scale.value >= 1.0f)
			M_PrintWhite (220, first + 8*REND_RENDERSCALE, "Native");
		else
			M_PrintWhite (220, first + 8*REND_RENDERSCALE, va("%d%%", (int)(r_scale.value * 100)));
	}

	if (!M_Rendering_IsSkip(REND_SOFTEMU))
	{
		M_Print (76, first + 8*REND_SOFTEMU, rend_labels[REND_SOFTEMU]);
		if ((int)r_softemu.value == 1)
			M_PrintWhite (220, first + 8*REND_SOFTEMU, "Dithered");
		else if ((int)r_softemu.value == 2)
			M_PrintWhite (220, first + 8*REND_SOFTEMU, "Banded");
		else if ((int)r_softemu.value == 3)
			M_PrintWhite (220, first + 8*REND_SOFTEMU, "Colormap");
		else
			M_PrintWhite (220, first + 8*REND_SOFTEMU, "Off");
	}

	if (!M_Rendering_IsSkip(REND_MDLWARP))
	{
		float v = r_softemu_mdl_warp.value;
		M_Print (76, first + 8*REND_MDLWARP, rend_labels[REND_MDLWARP]);
		M_PrintWhite (220, first + 8*REND_MDLWARP,
			(v < 0.0f) ? "Auto" : (v == 0.0f) ? "Off" : "On");
	}

#ifndef WEBSOFT
	if (!M_Rendering_IsSkip(REND_SPANS))
	{
		M_Print (76, first + 8*REND_SPANS, rend_labels[REND_SPANS]);
		M_DrawCheckbox (220, first + 8*REND_SPANS, r_softemu_spans.integer);
	}
#endif

	if (!M_Rendering_IsSkip(REND_DITHER))
	{
		M_Print (76, first + 8*REND_DITHER, rend_labels[REND_DITHER]);
		r = r_dither.value / 2.0;
		M_DrawSliderValue (220, first + 8*REND_DITHER, r, "%.0f%%", r_dither.value * 50);
	}

	if (!M_Rendering_IsSkip(REND_TEXFILTER))
	{
		M_Print (76, first + 8*REND_TEXFILTER, rend_labels[REND_TEXFILTER]);
		M_PrintWhite (220, first + 8*REND_TEXFILTER,
			VID_MenuGetTexFilter () ? "Smooth" : "Classic");
	}

	if (!M_Rendering_IsSkip(REND_ANISOTROPY))
	{
		M_Print (76, first + 8*REND_ANISOTROPY, rend_labels[REND_ANISOTROPY]);
		aniso = VID_MenuGetAnisotropy (&available);
		if (available)
			M_PrintWhite (220, first + 8*REND_ANISOTROPY, va("%dx", aniso));
		else
			M_PrintWhite (220, first + 8*REND_ANISOTROPY, "N/A");
	}

	if (!M_Rendering_IsSkip(REND_LMBICUBIC))
	{
		M_Print (76, first + 8*REND_LMBICUBIC, rend_labels[REND_LMBICUBIC]);
		M_DrawCheckbox (220, first + 8*REND_LMBICUBIC, r_lightmap_bicubic.integer);
	}

	if (!M_Rendering_IsSkip(REND_PARTICLES))
	{
		M_Print (76, first + 8*REND_PARTICLES, rend_labels[REND_PARTICLES]);
#if defined(WEBSOFT)
		M_DrawCheckbox (220, first + 8*REND_PARTICLES, r_drawparticles.integer);
#else
		M_PrintWhite (220, first + 8*REND_PARTICLES, gl_particles.integer ? "Round" : "Square");
#endif
	}

	if (!M_Rendering_IsSkip(REND_SOFTPARTICLES))
	{
		M_Print (76, first + 8*REND_SOFTPARTICLES, rend_labels[REND_SOFTPARTICLES]);
		M_DrawCheckbox (220, first + 8*REND_SOFTPARTICLES, r_softparticles.integer);
	}

	if (!M_Rendering_IsSkip(REND_EXTTEXTURES))
	{
		M_Print (76, first + 8*REND_EXTTEXTURES, rend_labels[REND_EXTTEXTURES]);
#ifdef GLQUAKE
		if (pending & R_TEX_PENDING_EXTERNAL)
			M_PrintWhite (204, first + 8*REND_EXTTEXTURES, "*");
#endif
		M_DrawCheckbox (220, first + 8*REND_EXTTEXTURES,
				(int)Cvar_VariableValue("r_external_textures"));
	}

	if (!M_Rendering_IsSkip(REND_LEGACYALPHA))
	{
		M_Print (76, first + 8*REND_LEGACYALPHA, rend_labels[REND_LEGACYALPHA]);
#ifdef GLQUAKE
		if (pending & R_TEX_PENDING_LEGACY_ALPHA)
			M_PrintWhite (204, first + 8*REND_LEGACYALPHA, "*");
#endif
		M_DrawCheckbox (220, first + 8*REND_LEGACYALPHA,
				(int)Cvar_VariableValue("r_legacy_special_trans_alpha"));
	}

	if (!M_Rendering_IsSkip(REND_FULLBRIGHTS))
	{
		M_Print (76, first + 8*REND_FULLBRIGHTS, rend_labels[REND_FULLBRIGHTS]);
#ifdef GLQUAKE
		if (pending & R_TEX_PENDING_FULLBRIGHTS)
			M_PrintWhite (204, first + 8*REND_FULLBRIGHTS, "*");
#endif
		M_DrawCheckbox (220, first + 8*REND_FULLBRIGHTS, gl_fullbrights.integer);
	}

	if (!M_Rendering_IsSkip(REND_DYNLIGHT))
	{
		M_Print (76, first + 8*REND_DYNLIGHT, rend_labels[REND_DYNLIGHT]);
		M_DrawCheckbox (220, first + 8*REND_DYNLIGHT, r_dynamic.integer);
	}

	if (!M_Rendering_IsSkip(REND_WATERCOLOR))
	{
		M_Print (76, first + 8*REND_WATERCOLOR, rend_labels[REND_WATERCOLOR]);
		switch ((int)Cvar_VariableValue("r_watercolor"))
		{
		case 1:  M_PrintWhite (220, first + 8*REND_WATERCOLOR, "Blue"); break;
		case 2:  M_PrintWhite (220, first + 8*REND_WATERCOLOR, "Green"); break;
		case 3:  M_PrintWhite (220, first + 8*REND_WATERCOLOR, "Clear"); break;
		default: M_PrintWhite (220, first + 8*REND_WATERCOLOR, "Classic"); break;
		}
	}

	if (!M_Rendering_IsSkip(REND_WATERALPHA))
	{
		M_Print (76, first + 8*REND_WATERALPHA, rend_labels[REND_WATERALPHA]);
		r = CLAMP (0.1f, r_wateralpha.value, 1.0f);
		M_DrawSliderValue (220, first + 8*REND_WATERALPHA, r, "%.0f%%", r * 100);
	}

	if (!M_Rendering_IsSkip(REND_WATERWARP))
	{
		M_Print (76, first + 8*REND_WATERWARP, rend_labels[REND_WATERWARP]);
		M_DrawCheckbox (220, first + 8*REND_WATERWARP, r_waterwarp.integer);
	}

	if (!M_Rendering_IsSkip(REND_LIQUIDWARP))
	{
		M_Print (76, first + 8*REND_LIQUIDWARP, rend_labels[REND_LIQUIDWARP]);
		r = gl_waterwarp_amount.value;
		if (r <= 0.0f)
			M_PrintWhite (220, first + 8*REND_LIQUIDWARP, "Off");
		else
			M_DrawSliderValue (220, first + 8*REND_LIQUIDWARP, r * 0.5f,
					   "%.0f%%", r * 100);
	}

	if (!M_Rendering_IsSkip(REND_GLOWS))
	{
		M_Print (76, first + 8*REND_GLOWS, rend_labels[REND_GLOWS]);
#if defined(WEBSOFT)
		M_DrawCheckbox (220, first + 8*REND_GLOWS, gl_missile_glows.integer);
#else
		if (!gl_glows.integer)
			M_PrintWhite (220, first + 8*REND_GLOWS, "Off");
		else if (!gl_missile_glows.integer)
			M_PrintWhite (220, first + 8*REND_GLOWS, "Torch Only");
		else if (gl_glow_intensity.value < 0.9f)
			M_PrintWhite (220, first + 8*REND_GLOWS, "Reduced");
		else
			M_PrintWhite (220, first + 8*REND_GLOWS, "All");
#endif
	}

	if (!M_Rendering_IsSkip(REND_FLASHINTENSITY))
	{
		M_Print (76, first + 8*REND_FLASHINTENSITY, rend_labels[REND_FLASHINTENSITY]);
		if (gl_flashintensity.value <= 0)
			M_PrintWhite (220, first + 8*REND_FLASHINTENSITY, "Off");
		else
			M_DrawSliderValue (220, first + 8*REND_FLASHINTENSITY, gl_flashintensity.value / 2.0f, "%.2f", gl_flashintensity.value);
	}

	if (!M_Rendering_IsSkip(REND_FXAA))
	{
		M_Print (76, first + 8*REND_FXAA, rend_labels[REND_FXAA]);
		M_DrawCheckbox (220, first + 8*REND_FXAA, gl_fxaa.integer);
	}

	if (!M_Rendering_IsSkip(REND_MOTIONBLUR))
	{
		float mb = Cvar_VariableValue("r_motionblur");
		M_Print (76, first + 8*REND_MOTIONBLUR, rend_labels[REND_MOTIONBLUR]);
		if (mb <= 0)
			M_PrintWhite (220, first + 8*REND_MOTIONBLUR, "Off");
		else
			M_DrawSliderValue (220, first + 8*REND_MOTIONBLUR, mb, "%.0f%%", mb * 100);
	}

	if (!M_Rendering_IsSkip(REND_HDR))
	{
		M_Print (76, first + 8*REND_HDR, rend_labels[REND_HDR]);
		M_DrawCheckbox (220, first + 8*REND_HDR, r_hdr.integer);
	}

	if (!M_Rendering_IsSkip(REND_HDR_EXPOSURE))
	{
		M_Print (76, first + 8*REND_HDR_EXPOSURE, rend_labels[REND_HDR_EXPOSURE]);
		if (!r_hdr.integer)
			M_PrintWhite (220, first + 8*REND_HDR_EXPOSURE, "(HDR off)");
		else
			M_DrawSliderValue (220, first + 8*REND_HDR_EXPOSURE,
				(r_hdr_exposure.value - 0.1f) / 3.9f,
				"%.2f", r_hdr_exposure.value);
	}

	if (!M_Rendering_IsSkip(REND_RENDERER))
	{
		const char *cur = Cvar_VariableString ("r_renderer");
		M_Print (76, first + 8*REND_RENDERER, rend_labels[REND_RENDERER]);
		/* The value only takes effect after a quit + relaunch: nothing
		 * in the engine can switch renderers at runtime (vid_restart
		 * only re-inits the video mode).  A choice that differs from what
		 * this run draws with is marked "*"; the row's note under it says
		 * why.  " (restart)" overran the 320-wide panel ("Direct3D 12"
		 * is 11 of the 12 columns left).  GitHub #103. */
#ifdef M_RENDERER_AUTO
		if (!strcmp (cur, "auto"))
			M_PrintWhite (220, first + 8*REND_RENDERER, M_RendererAutoValue ());
		else
#endif
		if (!strcmp (cur, VID_RendererName ()))
			M_PrintWhite (220, first + 8*REND_RENDERER, M_RendererLabel (cur));
		else
			M_PrintWhite (220, first + 8*REND_RENDERER, va ("%s*", M_RendererLabel (cur)));
	}

	{
		/* mouse hover only lands on visible rows */
		int h = M_MouseToMenuItem(menu_mouse_y, first, 8, REND_ITEMS);
		if (h >= 0 && !M_Rendering_IsSkip(h))
			rendering_cursor = h;
	}
	/* Raw index, not a compacted visual row: every label above draws at
	 * `first + 8*REND_x` and M_MouseToMenuItem hit-tests the same raw stride, so
	 * a hidden row leaves a gap rather than closing one up.  Compacting only
	 * the cursor put the glyph one row above the item it controls for every
	 * row below a hidden one -- previously only visible while a search filter
	 * was typed, but permanent once a capability check can hide a row. */
	if (!M_Rendering_IsSkip(rendering_cursor))
	{
		M_DrawCharacter (64, first + 8*rendering_cursor, 12+((int)(realtime*4)&1));
		M_DrawRowNote (first + 8*REND_ITEMS, M_Rendering_Note (rendering_cursor));
	}
	else
		M_DrawRowNote (first + 8*REND_ITEMS, M_Filter_Active () ? "No matches" : NULL);

	/* search prompt below the menu (no row uses Y == REND_ITEMS+1) */
	M_Filter_Draw (76, first + 8*(REND_ITEMS + 1));
}

static void M_Rendering_Key (int k)
{
	if (M_OptionsFilterKey (k, &rendering_cursor, REND_ITEMS, M_Rendering_IsSkip))
		return;

	switch (k)
	{
	case K_ESCAPE:
		if (M_Filter_Active ())
		{
			/* first ESC clears the filter, second exits the menu */
			M_Filter_Clear ();
			return;
		}
		M_Menu_Display_f ();
		break;
	case K_ENTER:
		m_entersound = true;
		M_Rendering_AdjustSliders (1);
		return;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = REND_ITEMS;
			do {
				rendering_cursor--;
				if (rendering_cursor < 0)
					rendering_cursor = REND_ITEMS-1;
			} while (M_Rendering_IsSkip (rendering_cursor) && --guard > 0);
		}
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = REND_ITEMS;
			do {
				rendering_cursor++;
				if (rendering_cursor >= REND_ITEMS)
					rendering_cursor = 0;
			} while (M_Rendering_IsSkip (rendering_cursor) && --guard > 0);
		}
		break;
	case K_LEFTARROW:
		M_Rendering_AdjustSliders (-1);
		break;
	case K_RIGHTARROW:
		M_Rendering_AdjustSliders (1);
		break;
	}
}


//=============================================================================
/* GRAPHICS MENU */

enum
{
	GFX_CENTERPRINTBG = 0,
	GFX_MENUTEXTBG,
	GFX_HUDSCALE,
	GFX_HUDTRANS,
	GFX_MENUSCALE,
	GFX_CROSSHAIRSCALE,
	GFX_CONALPHA,
	GFX_CONBRIGHT,
	GFX_CONMAXCOLS,
	GFX_OVERBRIGHT,
	GFX_COLORED_LM,
	GFX_TORCH_DLIGHT,
	GFX_DLOCCLUSION,
	GFX_GLOW_INTENSITY,
	GFX_SHOWSPEED,
	GFX_SHOWCLOCK,
	GFX_DEMOBAR,
	GFX_ITEMS
};

static int	graphics_cursor;

static const char *gfx_labels[GFX_ITEMS] = {
	"Message Backdrop:",	/* GFX_CENTERPRINTBG */
	"Menu Text Dim   :",	/* GFX_MENUTEXTBG */
	"HUD Scale       :",	/* GFX_HUDSCALE */
#if defined(WEBSOFT)
	"HUD Transparency:",	/* GFX_HUDTRANS: sbtrans, the rasteriser's levels */
#else
	"Status Bar Alpha:",	/* GFX_HUDTRANS: scr_sbaralpha (GitHub #83) */
#endif
	"Menu Scale      :",	/* GFX_MENUSCALE */
	"Crosshair Scale :",	/* GFX_CROSSHAIRSCALE */
	"Console Alpha   :",	/* GFX_CONALPHA */
	"Console Bright  :",	/* GFX_CONBRIGHT */
	"Console Max Cols:",	/* GFX_CONMAXCOLS */
	"Overbright Mdls :",	/* GFX_OVERBRIGHT */
	"Colored Lighting:",	/* GFX_COLORED_LM */
	"Wall Torch DLs  :",	/* GFX_TORCH_DLIGHT */
	"DLight Occlusion:",	/* GFX_DLOCCLUSION */
	"Glow Intensity  :",	/* GFX_GLOW_INTENSITY */
	"Show Speed      :",	/* GFX_SHOWSPEED */
	"Show Clock      :",	/* GFX_SHOWCLOCK */
	"Demo Bar        :",	/* GFX_DEMOBAR */
};

static qboolean M_Graphics_IsSkip (int i)
{
	if (i < 0 || i >= GFX_ITEMS) return true;
#if defined(WEBSOFT)
	/* The software HUD and menus draw at native scale. The crosshair can
	 * scale independently because Draw_Crosshair draws it directly.
	 * The lighting rows below need the GL renderer.
	 *
	 * The cvars behind these rows are a separate matter.  Those this build
	 * defines (r_soft_web.c, draw_soft_web.c) default as the GL build does,
	 * which tools/test_soft_cvar_defaults.py enforces.  The GL-only ones
	 * are not registered here at all, so a software session drops them from
	 * config.cfg: GitHub #362.
	 *
	 * Found by tools/menu_soft_parity.py, which now holds this list to that
	 * standard on every push.  uhexen2-ibnq.2.
	 */
	switch (i)
	{
	case GFX_HUDSCALE:
	case GFX_MENUSCALE:
	case GFX_COLORED_LM:
	case GFX_GLOW_INTENSITY:
		return true;
	default:
		break;
	}
	/* soft-ok: GFX_HUDTRANS, GFX_CONMAXCOLS, GFX_OVERBRIGHT, GFX_TORCH_DLIGHT,
	 *          GFX_DEMOBAR, GFX_CENTERPRINTBG, GFX_SHOWSPEED, GFX_SHOWCLOCK,
	 *          GFX_DLOCCLUSION, GFX_MENUTEXTBG, GFX_CONALPHA, GFX_CONBRIGHT,
	 *          GFX_CROSSHAIRSCALE
	 *
	 * GFX_OVERBRIGHT: r_main.c applies gl_overbright_models (Off / On / Full)
	 * through Soft_ApplyModelOverbright (#12).
	 *
	 * GFX_DLOCCLUSION: r_surf.c, r_light.c and r_main.c read it (#97); the
	 * row stops at Walls here, as on the ES tier (M_DLOCCLUSION_MAX).
	 *
	 * GFX_DEMOBAR: screen.c draws the bar in this build too (GitHub #123).
	 * GFX_CENTERPRINTBG, GFX_SHOWSPEED, GFX_SHOWCLOCK: ported to screen.c,
	 * the background stippled by Draw_FillAlpha (GitHub #329).
	 * GFX_MENUTEXTBG: menu.c draws it, through the same Draw_FillAlpha. */
#endif
	return M_Filter_Active() && !M_Filter_Matches(gfx_labels[i]);
}

static void M_Menu_Graphics_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_graphics;
	m_entersound = true;
	M_Filter_Clear ();
}

static void M_Graphics_AdjustSliders (int dir)
{
	S_LocalSound ("raven/menu3.wav");

	switch (graphics_cursor)
	{
	case GFX_CENTERPRINTBG:
	{
		int val = scr_centerprintbg.integer + dir;
		if (val > 2) val = 0;
		if (val < 0) val = 2;
		Cvar_SetValue ("scr_centerprintbg", val);
		break;
	}
	case GFX_MENUTEXTBG:
		Cvar_SetValue ("scr_menubg", !scr_menubg.integer);
		break;
	case GFX_HUDSCALE:
	{
		int val = (int)scr_sbarscale.value + dir;
		if (val < 0) val = 4;
		if (val > 4) val = 0;
		Cvar_SetValue ("scr_sbarscale", val);
		break;
	}
	case GFX_MENUSCALE:
	{
		int gw, gh, limit, val;
		SCR_GuiSize (&gw, &gh);
		limit = MenuCanvas_MaxScale (gw, gh);
		if (limit > MENU_MANUAL_MAX) limit = MENU_MANUAL_MAX;
		val = CLAMP (0, scr_menuscale.integer, limit) + dir;
		if (val < 0) val = limit;
		if (val > limit) val = 0;
		Cvar_SetValue ("scr_menuscale", val);
		break;
	}
	case GFX_CROSSHAIRSCALE:
	{
		int val = CLAMP (0, scr_crosshairscale.integer, 4) + dir;
		if (val < 0) val = 4;
		if (val > 4) val = 0;
		Cvar_SetValue ("scr_crosshairscale", val);
		break;
	}
	case GFX_CONALPHA:
	{
		float v = scr_conalpha.value + dir * 0.1f;
		if (v < 0.0f) v = 0.0f;
		if (v > 1.0f) v = 1.0f;
		Cvar_SetValue ("scr_conalpha", v);
		break;
	}
	case GFX_CONBRIGHT:
	{
		float v = scr_conbrightness.value + dir * 0.1f;
		if (v < 0.0f) v = 0.0f;
		if (v > 2.0f) v = 2.0f;
		Cvar_SetValue ("scr_conbrightness", v);
		break;
	}
	case GFX_CONMAXCOLS:
	{
		/* Discrete steps: Off, 80, 100, 120, 160, 200. */
		static const int steps[] = { 0, 80, 100, 120, 160, 200 };
		const int n = (int)(sizeof(steps) / sizeof(steps[0]));
		int cur = con_maxcols.integer;
		int i, idx = 0;
		for (i = 0; i < n; i++) if (steps[i] == cur) { idx = i; break; }
		idx += dir;
		if (idx < 0) idx = n - 1;
		if (idx >= n) idx = 0;
		Cvar_SetValue ("con_maxcols", steps[idx]);
		break;
	}
	case GFX_HUDTRANS:
	{
#if defined(WEBSOFT)
		int v = sbtrans.integer + dir;
		if (v < 0) v = 2;
		if (v > 2) v = 0;
		Cvar_SetValue ("sbtrans", v);
#else
		/* GL never read sbtrans: the row drives scr_sbaralpha there. */
		float v = scr_sbaralpha.value + dir * 0.05f;
		if (v < 0.0f) v = 0.0f;
		if (v > 1.0f) v = 1.0f;
		Cvar_SetValue ("scr_sbaralpha", v);
#endif
		break;
	}
	case GFX_OVERBRIGHT:
	{
		/* Three states since uhexen2-enbw, so this cycles rather than
		 * toggling — a checkbox here would have silently reset a
		 * console-set 2 to 1 the first time anyone touched it. */
		int v = gl_overbright_models.integer + dir;
		if (v < 0) v = 2;
		if (v > 2) v = 0;
		Cvar_SetValue ("gl_overbright_models", v);
		break;
	}
	case GFX_COLORED_LM:
		Cvar_SetValue ("gl_coloredlight", !gl_coloredlight.integer);
		break;
	case GFX_TORCH_DLIGHT:
		Cvar_SetValue ("gl_torch_dlight", !gl_torch_dlight.integer);
		break;
	case GFX_DLOCCLUSION:
	{
		/* Off, Walls (1), Shadows (2) where the maps render.  A 2 carried
		 * in a config from desktop, or held with r_lightclusters 0, reads,
		 * and steps, as the 1 it renders as. */
		int v = M_DlightOcclusion () + dir;
		if (v < 0) v = M_DlightOcclusionMax ();
		if (v > M_DlightOcclusionMax ()) v = 0;
		Cvar_SetValue ("r_dlight_occlusion", v);
		break;
	}
	case GFX_GLOW_INTENSITY:
	{
		float v = gl_glow_intensity.value + dir * 0.1f;
		if (v < 0.0f) v = 0.0f;
		if (v > 1.0f) v = 1.0f;
		Cvar_SetValue ("gl_glow_intensity", v);
		break;
	}
	case GFX_SHOWSPEED:
		Cvar_SetValue ("scr_showspeed",
			Cvar_VariableValue("scr_showspeed") ? 0 : 1);
		break;
	case GFX_SHOWCLOCK:
	{
		int v = (int)Cvar_VariableValue("showclock") + dir;
		if (v < 0) v = 3;
		if (v > 3) v = 0;
		Cvar_SetValue ("showclock", v);
		break;
	}
	/* Three states over a cvar that is really a float: below zero the bar
	 * never draws, zero draws it for as long as the demo runs, and anything
	 * positive is how many seconds of no interaction it survives.  The row
	 * rotates between the two flags and the shipped 1 second, and READS any
	 * other positive value truthfully -- but rotating away from a
	 * hand-tuned 2.5 and back lands on 1, because the row has nowhere to
	 * keep the old number.  Same trade the sibling rotations here make.
	 * uhexen2-itie. */
	case GFX_DEMOBAR:
	{
		float	v = scr_demobar_timeout.value;
		int	state = (v < 0.0f) ? 0 : (v == 0.0f) ? 1 : 2;

		state = (state + dir) % 3;
		if (state < 0)
			state += 3;
		Cvar_Set ("scr_demobar_timeout",
			  state == 0 ? "-1" : state == 1 ? "0" : "1");
		break;
	}
	}
}

static const char *M_Graphics_Note (int row)
{
	/* the row stops at Walls on desktop without the clusters: say why --
	 * the cvar, or, with it on, a GPU the grid cannot run on.  -gpu draws
	 * the maps since #340 P6b. */
	if (row == GFX_DLOCCLUSION && M_DlightOcclusionMax () < M_DLOCCLUSION_MAX)
	{
		return Cvar_VariableValue ("r_lightclusters") ? "This GPU cannot draw the shadow maps"
							       : "Shadows need r_lightclusters 1";
	}
	switch (row)
	{
	case GFX_MENUTEXTBG:	return "Row strips; the Panel style ignores it";	/* scr_menubg */
	case GFX_MENUSCALE:	return "Up to 8x where the menus fit";	/* scr_menuscale */
	case GFX_CONMAXCOLS:	return "Wrap console text at this width";	/* con_maxcols */
	case GFX_OVERBRIGHT:	return "Full lets models light up like walls";	/* gl_overbright_models */
	case GFX_COLORED_LM:	return "* Static lighting: next map load";
	case GFX_TORCH_DLIGHT:	return "Wall torches cast dynamic light";	/* gl_torch_dlight */
	case GFX_DLOCCLUSION:	return "Keep dynamic light out past walls";	/* r_dlight_occlusion */
#if defined(WEBSOFT)
	case GFX_CROSSHAIRSCALE:
		return crosshair.integer ? "Auto keeps the original size"
					 : "Enable Crosshair in Options > Game";
	case GFX_CONALPHA:	return "In-game console background coverage";	/* scr_conalpha */
#else
	case GFX_HUDTRANS:	return "Bottom bar opacity; 1 is solid";	/* scr_sbaralpha */
#endif
	default:		return NULL;
	}
}

static void M_Graphics_Draw (void)
{
	int	first = M_OptionsFirstRow (m_graphics);

	ScrollTitle("gfx/menu/title3.lmp");
	M_PrintWhite (96, 72, "Misc / HUD");

	if (!M_Graphics_IsSkip(GFX_CENTERPRINTBG))
	{
		M_Print (76, first + 8*GFX_CENTERPRINTBG, gfx_labels[GFX_CENTERPRINTBG]);
		M_PrintWhite (220, first + 8*GFX_CENTERPRINTBG,
			scr_centerprintbg.integer == 2 ? "Menu Box" :
			scr_centerprintbg.integer == 1 ? "Simple" : "Off");
	}

	if (!M_Graphics_IsSkip(GFX_MENUTEXTBG))
	{
		M_Print (76, first + 8*GFX_MENUTEXTBG, gfx_labels[GFX_MENUTEXTBG]);
		M_DrawCheckbox (220, first + 8*GFX_MENUTEXTBG, scr_menubg.integer);
	}

	if (!M_Graphics_IsSkip(GFX_HUDSCALE))
	{
		M_Print (76, first + 8*GFX_HUDSCALE, gfx_labels[GFX_HUDSCALE]);
		if ((int)scr_sbarscale.value == 0)
			M_PrintWhite (220, first + 8*GFX_HUDSCALE, "Auto");
		else
		{
			char buf[8];
			snprintf(buf, sizeof(buf), "%dx", (int)scr_sbarscale.value);
			M_PrintWhite (220, first + 8*GFX_HUDSCALE, buf);
		}
	}

	if (!M_Graphics_IsSkip(GFX_MENUSCALE))
	{
		int scale = (int)SCR_CalcUIScale (&scr_menuscale);
		M_Print (76, first + 8*GFX_MENUSCALE, gfx_labels[GFX_MENUSCALE]);
		M_PrintWhite (220, first + 8*GFX_MENUSCALE,
			va (scr_menuscale.integer <= 0 ? "Auto (%dx)" : "%dx", scale));
	}

	if (!M_Graphics_IsSkip(GFX_CROSSHAIRSCALE))
	{
		int scale = scr_crosshairscale.integer;
#if defined(WEBSOFT)
		scale = q_min (scale, 4);
#endif
		M_Print (76, first + 8*GFX_CROSSHAIRSCALE, gfx_labels[GFX_CROSSHAIRSCALE]);
		M_PrintWhite (220, first + 8*GFX_CROSSHAIRSCALE,
			scale > 0 ? va ("%dx", scale) : "Auto");
	}

	if (!M_Graphics_IsSkip(GFX_CONALPHA))
	{
		M_Print (76, first + 8*GFX_CONALPHA, gfx_labels[GFX_CONALPHA]);
		M_DrawSliderValue (220, first + 8*GFX_CONALPHA,
			scr_conalpha.value, "%.2f", scr_conalpha.value);
	}

	if (!M_Graphics_IsSkip(GFX_CONBRIGHT))
	{
		M_Print (76, first + 8*GFX_CONBRIGHT, gfx_labels[GFX_CONBRIGHT]);
		M_DrawSliderValue (220, first + 8*GFX_CONBRIGHT,
			scr_conbrightness.value * 0.5f, "%.2f", scr_conbrightness.value);
	}

	if (!M_Graphics_IsSkip(GFX_CONMAXCOLS))
	{
		M_Print (76, first + 8*GFX_CONMAXCOLS, gfx_labels[GFX_CONMAXCOLS]);
		if (con_maxcols.integer <= 0)
			M_PrintWhite (220, first + 8*GFX_CONMAXCOLS, "Off");
		else
		{
			char buf[8];
			snprintf(buf, sizeof(buf), "%d", con_maxcols.integer);
			M_PrintWhite (220, first + 8*GFX_CONMAXCOLS, buf);
		}
	}

	if (!M_Graphics_IsSkip(GFX_HUDTRANS))
	{
		M_Print (76, first + 8*GFX_HUDTRANS, gfx_labels[GFX_HUDTRANS]);
#if defined(WEBSOFT)
		M_PrintWhite (220, first + 8*GFX_HUDTRANS,
			sbtrans.integer == 2 ? "Heavy" :
			sbtrans.integer == 1 ? "Light" : "Off");
#else
		M_DrawSliderValue (220, first + 8*GFX_HUDTRANS,
			scr_sbaralpha.value, "%.2f", scr_sbaralpha.value);
#endif
	}

	if (!M_Graphics_IsSkip(GFX_OVERBRIGHT))
	{
		M_Print (76, first + 8*GFX_OVERBRIGHT, gfx_labels[GFX_OVERBRIGHT]);
		M_PrintWhite (220, first + 8*GFX_OVERBRIGHT,
			gl_overbright_models.integer >= 2 ? "Full" :
			gl_overbright_models.integer == 1 ? "On" : "Off");
	}

	if (!M_Graphics_IsSkip(GFX_COLORED_LM))
	{
		M_Print (76, first + 8*GFX_COLORED_LM, gfx_labels[GFX_COLORED_LM]);
#ifdef GLQUAKE
		if (cl.worldmodel && gl_coloredstatic != gl_coloredlight.integer)
			M_PrintWhite (212, first + 8*GFX_COLORED_LM, "*");
#endif
		M_DrawCheckbox (220, first + 8*GFX_COLORED_LM, gl_coloredlight.integer);
	}

	if (!M_Graphics_IsSkip(GFX_TORCH_DLIGHT))
	{
		M_Print (76, first + 8*GFX_TORCH_DLIGHT, gfx_labels[GFX_TORCH_DLIGHT]);
		M_DrawCheckbox (220, first + 8*GFX_TORCH_DLIGHT, gl_torch_dlight.integer);
	}

	if (!M_Graphics_IsSkip(GFX_DLOCCLUSION))
	{
		static const char *names[] = { "Off", "Walls", "Shadows" };
		M_Print (76, first + 8*GFX_DLOCCLUSION, gfx_labels[GFX_DLOCCLUSION]);
		M_PrintWhite (220, first + 8*GFX_DLOCCLUSION, names[M_DlightOcclusion ()]);
	}

	if (!M_Graphics_IsSkip(GFX_GLOW_INTENSITY))
	{
		M_Print (76, first + 8*GFX_GLOW_INTENSITY, gfx_labels[GFX_GLOW_INTENSITY]);
		M_DrawSliderValue (220, first + 8*GFX_GLOW_INTENSITY,
			gl_glow_intensity.value, "%.2f", gl_glow_intensity.value);
	}

	if (!M_Graphics_IsSkip(GFX_SHOWSPEED))
	{
		M_Print (76, first + 8*GFX_SHOWSPEED, gfx_labels[GFX_SHOWSPEED]);
		M_DrawCheckbox (220, first + 8*GFX_SHOWSPEED,
			(int)Cvar_VariableValue("scr_showspeed"));
	}

	if (!M_Graphics_IsSkip(GFX_SHOWCLOCK))
	{
		int v = (int)Cvar_VariableValue("showclock");
		M_Print (76, first + 8*GFX_SHOWCLOCK, gfx_labels[GFX_SHOWCLOCK]);
		M_PrintWhite (220, first + 8*GFX_SHOWCLOCK,
			v == 3 ? "Wall HH:MM:SS" :
			v == 2 ? "Wall HH:MM" :
			v == 1 ? "Game Time" : "Off");
	}

	if (!M_Graphics_IsSkip(GFX_DEMOBAR))
	{
		float	v = scr_demobar_timeout.value;
		char	buf[16];

		M_Print (76, first + 8*GFX_DEMOBAR, gfx_labels[GFX_DEMOBAR]);
		if (v < 0.0f)
			q_strlcpy (buf, "Off", sizeof(buf));
		else if (v == 0.0f)
			q_strlcpy (buf, "Always", sizeof(buf));
		else
			q_snprintf (buf, sizeof(buf), "%g sec", v);
		M_PrintWhite (220, first + 8*GFX_DEMOBAR, buf);
	}

	{
		int h = M_MouseToMenuItem(menu_mouse_y, first, 8, GFX_ITEMS);
		if (h >= 0 && !M_Graphics_IsSkip(h))
			graphics_cursor = h;
	}
	/* Raw index, like every label above and like the hit-test just above that.
	 * The cursor used to walk a COMPACTED row count instead, which put the
	 * glyph one row too high for every item below a hidden one -- rows are not
	 * closed up when they are hidden, so there was no compacted layout for it
	 * to point into.  Same defect the Rendering submenu carries a note about.
	 * uhexen2-8uc1. */
	if (!M_Graphics_IsSkip(graphics_cursor))
	{
		M_DrawCharacter (64, first + 8*graphics_cursor, 12+((int)(realtime*4)&1));
		M_DrawRowNote (first + 8*GFX_ITEMS, M_Graphics_Note (graphics_cursor));
	}
	else
		M_DrawRowNote (first + 8*GFX_ITEMS, M_Filter_Active () ? "No matches" : NULL);
	M_Filter_Draw (76, first + 8*(GFX_ITEMS + 1));
}

static void M_Graphics_Key (int k)
{
	if (M_OptionsFilterKey (k, &graphics_cursor, GFX_ITEMS, M_Graphics_IsSkip))
		return;

	switch (k)
	{
	case K_ESCAPE:
		if (M_Filter_Active ())
		{
			M_Filter_Clear ();
			return;
		}
		M_Menu_Display_f ();
		break;
	case K_ENTER:
		m_entersound = true;
		M_Graphics_AdjustSliders (1);
		return;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = GFX_ITEMS;
			do {
				graphics_cursor--;
				if (graphics_cursor < 0)
					graphics_cursor = GFX_ITEMS-1;
			} while (M_Graphics_IsSkip (graphics_cursor) && --guard > 0);
		}
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = GFX_ITEMS;
			do {
				graphics_cursor++;
				if (graphics_cursor >= GFX_ITEMS)
					graphics_cursor = 0;
			} while (M_Graphics_IsSkip (graphics_cursor) && --guard > 0);
		}
		break;
	case K_LEFTARROW:
		M_Graphics_AdjustSliders (-1);
		break;
	case K_RIGHTARROW:
		M_Graphics_AdjustSliders (1);
		break;
	}
}


//=============================================================================
/* SOUND MENU */

enum
{
	SND_MUSICTYPE = 0,
	SND_MUSICVOL,
	SND_MIDIVOL,
	SND_SFXVOL,
	SND_WATERFX,
	SND_RATE,
	SND_ITEMS
};

static int	sound_cursor;
enum { SND_SLIDER_X = 176 };

static void M_Menu_Sound_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_sound;
	m_entersound = true;
	M_SnapshotMusic ();
}

/* Music Type, in the order Right steps through it.  Every state sets both
 * cvars, so it lands on the same pair whichever side it is entered from:
 * flipping only the cvar that differed once carried MIDI ONLY's
 * bgm_extmusic 0 through None into CD ONLY, which turned off CD ONLY's
 * music/trackNN fallback and bgm_remap's rips (#789). */
enum
{
	MUSICTYPE_ALL = 0,
	MUSICTYPE_CD,
	MUSICTYPE_PACK,
	MUSICTYPE_NONE,
	MUSICTYPE_MIDI,
	MUSICTYPE_COUNT
};

static const struct
{
	const char	*label;
	const char	*bgmtype;
	const char	*extmusic;
} m_musictypes[] =
{
	{ "ALL CODECS",	"midi",	"1" },	/* MUSICTYPE_ALL */
	{ "CD ONLY",	"cd",	"1" },	/* MUSICTYPE_CD */
	{ "MUSIC PACK",	"mp3",	"1" },	/* MUSICTYPE_PACK */
	{ "None",	"none",	"1" },	/* MUSICTYPE_NONE */
	{ "MIDI ONLY",	"midi",	"0" },	/* MUSICTYPE_MIDI */
};

/* bgm_extmusic tells only the two midi states apart; callers pass the
 * boolean the music player reads (value != 0), so 0.5 is ALL CODECS, as it plays.
 * An unknown bgmtype draws as MIDI ONLY, as it always has. */
static int M_MusicType_Index (const char *type, int extmusic)
{
	if (q_strcasecmp(type, "none") == 0)
		return MUSICTYPE_NONE;
	if (q_strcasecmp(type, "cd") == 0)
		return MUSICTYPE_CD;
	if (q_strcasecmp(type, "mp3") == 0)
		return MUSICTYPE_PACK;
	if (q_strcasecmp(type, "midi") == 0 && extmusic)
		return MUSICTYPE_ALL;
	return MUSICTYPE_MIDI;
}

static void M_Sound_AdjustSliders (int dir)
{
	float	f;
	int	i;

	S_LocalSound ("raven/menu3.wav");

	switch (sound_cursor)
	{
	case SND_MUSICTYPE:
		i = M_MusicType_Index (bgmtype.string, bgm_extmusic.value != 0);
		i = (i + (dir < 0 ? MUSICTYPE_COUNT - 1 : 1)) % MUSICTYPE_COUNT;
		Cvar_Set ("bgmtype", m_musictypes[i].bgmtype);
		Cvar_Set ("bgm_extmusic", m_musictypes[i].extmusic);
		break;
	case SND_MUSICVOL:
		f = bgmvolume.value + dir * 0.1;
		if (f < 0)	f = 0;
		else if (f > 1)	f = 1;
		Cvar_SetValue ("bgmvolume", f);
		break;
	case SND_MIDIVOL:
		f = midi_volume.value;
		if (f < 0)
			f = dir < 0 ? 100 : 0;
		else if ((dir < 0 && f == 0) || (dir > 0 && f == 100))
			f = -1;
		else
		{
			f += dir * 10;
			if (f < 0)	f = 0;
			if (f > 100)	f = 100;
		}
		Cvar_SetValue ("midi_volume", f);
		break;
	case SND_RATE:
		{
			static const int rates[] = {11025, 22050, 44100, 48000};
			int count = (int)(sizeof(rates) / sizeof(rates[0]));
			/* A custom console rate steps to its nearest neighbour. */
			if (dir < 0)
			{
				for (i = count-1; i >= 0 && rates[i] >= snd_mixspeed.integer; --i)
					;
				if (i < 0) i = count-1;
			}
			else
			{
				for (i = 0; i < count && rates[i] <= snd_mixspeed.integer; ++i)
					;
				if (i == count) i = 0;
			}
			Cvar_SetValue ("snd_mixspeed", rates[i]);
		}
		break;
	case SND_SFXVOL:
		f = sfxvolume.value + dir * 0.1;
		if (f < 0)	f = 0;
		else if (f > 1)	f = 1;
		Cvar_SetValue ("volume", f);
		break;
	case SND_WATERFX:
		f = snd_waterfx.value + dir * 0.1;
		if (f < 0)	f = 0;
		else if (f > 2)	f = 2;
		Cvar_SetValue ("snd_waterfx", f);
		break;
	}
}

static void M_Sound_Draw (void)
{
	float	r;

	ScrollTitle("gfx/menu/title3.lmp");
	M_PrintWhite (96, 72, "Sound Options");

	M_Print (32, 92 + 8*SND_MUSICTYPE,	"Music Type    :");
	M_PrintWhite (SND_SLIDER_X, 92 + 8*SND_MUSICTYPE,
		m_musictypes[M_MusicType_Index (bgmtype.string, bgm_extmusic.value != 0)].label);

	M_Print (32, 92 + 8*SND_MUSICVOL,	"Music Volume  :");
	r = bgmvolume.value;
	M_DrawSliderValue (SND_SLIDER_X, 92 + 8*SND_MUSICVOL, r, "%.0f%%", r * 100);

	M_Print (32, 92 + 8*SND_MIDIVOL,	"MIDI Volume   :");
	r = midi_volume.value;
	if (r < 0)
		M_PrintWhite (SND_SLIDER_X, 92 + 8*SND_MIDIVOL, "Same as Music");
	else
		M_DrawSliderValue (SND_SLIDER_X, 92 + 8*SND_MIDIVOL, r / 100, "%.0f%%", r);

	M_Print (32, 92 + 8*SND_SFXVOL,	"Sound Volume  :");
	r = sfxvolume.value;
	M_DrawSliderValue (SND_SLIDER_X, 92 + 8*SND_SFXVOL, r, "%.0f%%", r * 100);

	M_Print (32, 92 + 8*SND_WATERFX,	"Water Muffle  :");
	r = snd_waterfx.value;
	M_DrawSliderValue (SND_SLIDER_X, 92 + 8*SND_WATERFX, r / 2, "%.0f%%", r * 50);

	M_Print (32, 92 + 8*SND_RATE,	"Sample Rate   :");
	M_PrintWhite (SND_SLIDER_X, 92 + 8*SND_RATE, va ("%d Hz", snd_mixspeed.integer));
	M_PrintWhite (32, 148, "Rate applies on game restart");

	{ int h = M_MouseToMenuItem(menu_mouse_y, 92, 8, SND_ITEMS); if (h >= 0) sound_cursor = h; }
	M_DrawCharacter (20, 92 + sound_cursor*8, 12+((int)(realtime*4)&1));
}

static void M_Sound_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_Options_f ();
		break;
	case K_ENTER:
		m_entersound = true;
		M_Sound_AdjustSliders (1);
		return;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		sound_cursor--;
		if (sound_cursor < 0)
			sound_cursor = SND_ITEMS-1;
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		sound_cursor++;
		if (sound_cursor >= SND_ITEMS)
			sound_cursor = 0;
		break;
	case K_LEFTARROW:
		M_Sound_AdjustSliders (-1);
		break;
	case K_RIGHTARROW:
		M_Sound_AdjustSliders (1);
		break;
	}
}


//=============================================================================
/* GAME MENU */

enum
{
	GAME_FOV = 0,
	GAME_GUN_FOVSCALE,
	GAME_ALWAYRUN,
	GAME_MOUSESPEED,
	GAME_INVMOUSE,
	GAME_MLOOK,
	GAME_KEYLAYOUT,
	GAME_USEMOUSE,
	GAME_RAWINPUT,
	GAME_MFILTER,
	GAME_UIMOUSESND,
	GAME_CROSSHAIR,
	GAME_CHASE,
	GAME_VIEWBOB,
	GAME_VIEWROLL,
	GAME_GUNKICK,
	GAME_MUZZLE,
	GAME_MUZZLE_HW,
	GAME_ANIMSMOOTH,
	GAME_ANIMSMOOTH_Q,
	GAME_LERPVIEWMDL,
	GAME_UIPREVIEW,
	GAME_CONTRANS,
	GAME_LANGUAGE,
	GAME_GAMECODE,
	GAME_JSHEXEN2,		/* enters the jsHexen2 Progs submenu */
	GAME_ITEMS
};

static int	game_cursor;

static const char *game_labels[GAME_ITEMS] = {
	"Field of View :",	/* GAME_FOV */
	"Gun FOV Scale :",	/* GAME_GUN_FOVSCALE */
	"Always Run    :",	/* GAME_ALWAYRUN */
	"Mouse Speed   :",	/* GAME_MOUSESPEED */
	"Invert Mouse  :",	/* GAME_INVMOUSE */
	"Mouse Look    :",	/* GAME_MLOOK */
	"Key Layout    :",	/* GAME_KEYLAYOUT */
	"Use Mouse     :",	/* GAME_USEMOUSE */
	"Raw Input     :",	/* GAME_RAWINPUT */
	"Mouse Filter  :",	/* GAME_MFILTER */
	"Mouse Sounds  :",	/* GAME_UIMOUSESND */
	"Crosshair     :",	/* GAME_CROSSHAIR */
	"Chase Mode    :",	/* GAME_CHASE */
	"View Bob      :",	/* GAME_VIEWBOB */
	"View Roll     :",	/* GAME_VIEWROLL */
	/* v_gunkick gates cl.punchangle, which is every server-driven view
	 * shake, not just the weapon's: attack kicks, earthquakes (SoT's
	 * ShakeRattleAndRoll) and HexenWorld's smallkick/bigkick.  Named for
	 * what it does, since this is the motion-sickness master switch.
	 * Issue #280. */
	"Screen Shake  :",	/* GAME_GUNKICK */
	"Shots From    :",	/* GAME_MUZZLE */
	"HW Shots From :",	/* GAME_MUZZLE_HW */
	"Anim Smoothing:",	/* GAME_ANIMSMOOTH */
	"Smooth Quake  :",	/* GAME_ANIMSMOOTH_Q */
	"Smooth Weapon :",	/* GAME_LERPVIEWMDL */
	"Live Preview  :",	/* GAME_UIPREVIEW */
	"Console Blend :",	/* GAME_CONTRANS */
	"Text Language :",	/* GAME_LANGUAGE */
	"Gamecode from :",	/* GAME_GAMECODE */
	"jsHexen2 Progs",	/* GAME_JSHEXEN2 */
};

/*
 * Both gamecode selectors start from the reachable package the player
 * sees, not a stale archived ID or the running campaign's latch. */
static int M_Game_GamecodeShown (void)
{
	return PR_GamecodeShown ((int)Cvar_VariableValue("sv_gamecode"), NULL);
}

static const pr_gamecode_package_t *M_Game_GamecodePackage (void)
{
	return PR_GamecodePackage (M_Game_GamecodeShown (), NULL);
}

static void M_Game_RotateGamecode (int dir)
{
	int shown = M_Game_GamecodeShown ();
	int next = PR_GamecodeStep (shown, dir, NULL);

	if (next != shown)
		Cvar_SetValue ("sv_gamecode", next);
}

static qboolean M_Game_IsSkip (int i)
{
	if (i < 0 || i >= GAME_ITEMS) return true;
#if !defined(H2W_INTEGRATED)
	if (i == GAME_MUZZLE_HW) return true;
#endif
#if defined(WEBSOFT)
	/* Only the GL renderers interpolate alias poses. */
	if (i == GAME_ANIMSMOOTH || i == GAME_ANIMSMOOTH_Q || i == GAME_LERPVIEWMDL)
		return true;
	/* soft-ok: GAME_FOV GAME_GUN_FOVSCALE GAME_ALWAYRUN GAME_MOUSESPEED
	 * GAME_INVMOUSE GAME_MLOOK GAME_KEYLAYOUT GAME_USEMOUSE GAME_RAWINPUT
	 * GAME_MFILTER GAME_UIMOUSESND GAME_CROSSHAIR GAME_CHASE GAME_VIEWBOB
	 * GAME_VIEWROLL GAME_GUNKICK GAME_MUZZLE GAME_UIPREVIEW GAME_CONTRANS
	 * GAME_LANGUAGE GAME_GAMECODE */
	/* soft-nav: GAME_JSHEXEN2 */
#else
	if (i == GAME_CONTRANS) return true;	/* only the rasterizer uses contrans */
#endif
	if (i == GAME_GAMECODE && !PR_GamecodeHasChoice (NULL)) return true;
	return M_Filter_Active() && !M_Filter_Matches(game_labels[i]);
}

static void M_Menu_Game_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_game;
	m_entersound = true;
	M_Filter_Clear ();
}

static void M_Game_AdjustSliders (int dir)
{
	float	f;

	S_LocalSound ("raven/menu3.wav");

	switch (game_cursor)
	{
	case GAME_FOV:
		f = scr_fov.value + dir * 2;
		if (f < 60)	f = 60;
		else if (f > 130) f = 130;
		Cvar_SetValue ("fov", f);
		break;
	case GAME_GUN_FOVSCALE:
	{
		float f = Cvar_VariableValue("cl_gun_fovscale") + dir * 0.1f;
		if (f < 0)	f = 0;
		else if (f > 1)	f = 1;
		Cvar_SetValue ("cl_gun_fovscale", f);
		break;
	}
	case GAME_ALWAYRUN:
		Cvar_SetValue ("cl_alwaysrun", !cl_alwaysrun.integer);
		break;
	case GAME_MOUSESPEED:
		f = sensitivity.value + dir * 0.5;
		if (f > 11)	f = 11;
		else if (f < 1)	f = 1;
		Cvar_SetValue ("sensitivity", f);
		break;
	case GAME_INVMOUSE:
		Cvar_SetValue ("m_pitch", -m_pitch.value);
		break;
	case GAME_MLOOK:
		/* Drives the cvar, as upstream's row does.  Toggling the BUTTON
		 * could never untick this box for a player whose mouselook came
		 * from a config rather than from a held key -- there is no key to
		 * release.  The bare -mlook still goes out when the button really
		 * is latched, both to clear it and because that form now clears
		 * the cvar too.  uhexen2-a5nn.25 */
		if (CL_MouseLookActive())
		{
			Cvar_SetValue ("freelook", 0);
			if (in_mlook.state & 1)
				Cbuf_AddText ("-mlook\n");
		}
		else
		{
			Cvar_SetValue ("freelook", 1);
		}
		break;
	case GAME_KEYLAYOUT:
		Cvar_Set ("cl_keylayout",
			q_strcasecmp (cl_keylayout.string, "classic") ?
			"classic" : "modern");
		break;
	case GAME_USEMOUSE:
		Cvar_Set ("_enable_mouse", _enable_mouse.integer ? "0" : "1");
		break;
	case GAME_RAWINPUT:
		Cvar_SetValue ("m_rawinput", !Cvar_VariableValue("m_rawinput"));
		break;
	case GAME_MFILTER:
		Cvar_SetValue ("m_filter", !m_filter.integer);
		break;
	/* Ironwail folds this into a tri-state "UI mouse" row -- Off / Quiet /
	 * Noisy (M_Options_GetUIMouse, Quake/menu.c:3659) -- where Off means its
	 * ui_mouse cvar has disabled menu pointer support entirely.  We have no
	 * such cvar: menu mouse handling here is unconditional (in_sdl.c feeds
	 * menu_mouse_x/y whenever key_menu is the destination), so the Off state
	 * has nothing to switch off and the row degenerates to the two states
	 * that remain.  uhexen2-n592. */
	case GAME_UIMOUSESND:
		Cvar_SetValue ("ui_mouse_sound", !ui_mouse_sound.integer);
		break;
	case GAME_CROSSHAIR:
		Cvar_Set ("crosshair", crosshair.integer ? "0" : "1");
		break;
	case GAME_CHASE:
		Cvar_Set ("chase_active", chase_active.integer ? "0" : "1");
		break;
	case GAME_VIEWBOB:
		f = Cvar_VariableValue("cl_bob") + dir * 0.005;
		if (f < 0)	f = 0;
		else if (f > 0.05)	f = 0.05;
		Cvar_SetValue ("cl_bob", f);
		break;
	case GAME_VIEWROLL:
		f = Cvar_VariableValue("cl_rollangle") + dir * 0.5;
		if (f < 0)	f = 0;
		else if (f > 5)	f = 5;
		Cvar_SetValue ("cl_rollangle", f);
		break;
	case GAME_GUNKICK:
		/* 0 off, 1 vanilla, 2 blended.  Rotates rather than clamping so
		 * one key reaches every state; Off is the accessibility setting
		 * this row exists for (issue #280) and must be reachable in one
		 * press from the default, which rotation gives in either
		 * direction. */
		f = Cvar_VariableValue("v_gunkick") + dir;
		if (f < 0)	f = 2;
		else if (f > 2)	f = 0;
		Cvar_SetValue ("v_gunkick", f);
		break;
	case GAME_MUZZLE:
		Cvar_SetValue ("cl_muzzle", !Cvar_VariableValue("cl_muzzle"));
		break;
	case GAME_MUZZLE_HW:
		Cvar_SetValue ("cl_muzzle_hw", !Cvar_VariableValue("cl_muzzle_hw"));
		break;
	case GAME_ANIMSMOOTH:
		Cvar_SetValue ("r_lerpmodels", !Cvar_VariableValue("r_lerpmodels"));
		break;
	case GAME_ANIMSMOOTH_Q:	/* models from the Quake PAK (#1219) */
		Cvar_SetValue ("r_lerpmodels_quake", !Cvar_VariableValue("r_lerpmodels_quake"));
		break;
	case GAME_LERPVIEWMDL:
		Cvar_SetValue ("r_lerp_viewmodel", !Cvar_VariableValue("r_lerp_viewmodel"));
		break;
	/* Governs the *other* submenus, not this one: with it on, Display /
	 * Video / Rendering / Graphics skip the amber fade so a setting is
	 * judged against a clean game view while it is being adjusted (M_Draw).
	 * Ironwail carries the same switch as a plain checkbox in its Options
	 * menu (OPT_PREVIEW, Quake/menu.c:4346). */
	case GAME_UIPREVIEW:
		Cvar_SetValue ("ui_live_preview", !ui_live_preview.integer);
		break;
	case GAME_CONTRANS:
		f = Cvar_VariableValue("contrans") + dir * 1;
		if (f < 0)	f = 0;
		else if (f > 2)	f = 2;
		Cvar_SetValue ("contrans", f);
		break;

	case GAME_LANGUAGE:
		Cvar_Set ("language", cl_language.value == 1 ? "0" : "1");
		break;
	case GAME_GAMECODE:
		/* Takes effect on the next new game, never mid-campaign -- see
		 * PR_LatchGamecode.  uhexen2-vbnx. */
		M_Game_RotateGamecode (dir);
		break;
	}
}

static const char *M_Game_Note (int row)
{
	switch (row)
	{
	case GAME_MUZZLE:	return "Looks only: aim and hits are vanilla";	/* cl_muzzle */
	case GAME_MUZZLE_HW:	return "Own HW shots: looks only, hits vanilla";	/* cl_muzzle_hw */
	case GAME_LANGUAGE:	return "Next map; Russian needs gfx/language";	/* language */
	case GAME_KEYLAYOUT:	return "Reset to Defaults applies this layout";
	case GAME_JSHEXEN2:	return "Optional redesigns from jsHexen2-progs";
	default:		return NULL;
	}
}

static void M_Game_Draw (void)
{
	float	r;
	int	first = M_OptionsFirstRow (m_game);
	const char *description = NULL, *detail = NULL;

	/* At 320x240 there is room for the heading, but not the plaque. */
	if (first >= 92)
		ScrollTitle("gfx/menu/title3.lmp");
	M_PrintWhite (96, first - 20, "Game Options");

	if (!M_Game_IsSkip(GAME_FOV))
	{
		M_Print (76, first + 8*GAME_FOV, game_labels[GAME_FOV]);
		r = (scr_fov.value - 60) / (130 - 60);
		M_DrawSliderValue (220, first + 8*GAME_FOV, r, "%.0f°", scr_fov.value);
	}

	if (!M_Game_IsSkip(GAME_GUN_FOVSCALE))
	{
		float s = Cvar_VariableValue("cl_gun_fovscale");
		M_Print (76, first + 8*GAME_GUN_FOVSCALE, game_labels[GAME_GUN_FOVSCALE]);
		if (s <= 0)
			M_PrintWhite (220, first + 8*GAME_GUN_FOVSCALE, "Off");
		else
			M_DrawSliderValue (220, first + 8*GAME_GUN_FOVSCALE, s, "%.0f%%", s * 100);
	}

	if (!M_Game_IsSkip(GAME_ALWAYRUN))
	{
		M_Print (76, first + 8*GAME_ALWAYRUN, game_labels[GAME_ALWAYRUN]);
		M_DrawCheckbox (220, first + 8*GAME_ALWAYRUN, cl_alwaysrun.integer);
	}

	if (!M_Game_IsSkip(GAME_MOUSESPEED))
	{
		M_Print (76, first + 8*GAME_MOUSESPEED, game_labels[GAME_MOUSESPEED]);
		r = (sensitivity.value - 1) / 10;
		M_DrawSliderValue (220, first + 8*GAME_MOUSESPEED, r, "%.2f", sensitivity.value);
	}

	if (!M_Game_IsSkip(GAME_INVMOUSE))
	{
		M_Print (76, first + 8*GAME_INVMOUSE, game_labels[GAME_INVMOUSE]);
		M_DrawCheckbox (220, first + 8*GAME_INVMOUSE, m_pitch.value < 0);
	}

	if (!M_Game_IsSkip(GAME_MLOOK))
	{
		M_Print (76, first + 8*GAME_MLOOK, game_labels[GAME_MLOOK]);
		M_DrawCheckbox (220, first + 8*GAME_MLOOK, CL_MouseLookActive());
	}

	if (!M_Game_IsSkip(GAME_KEYLAYOUT))
	{
		M_Print (76, first + 8*GAME_KEYLAYOUT, game_labels[GAME_KEYLAYOUT]);
		M_PrintWhite (220, first + 8*GAME_KEYLAYOUT,
			q_strcasecmp (cl_keylayout.string, "classic") ? "Modern" : "Classic");
	}

	if (!M_Game_IsSkip(GAME_USEMOUSE))
	{
		M_Print (76, first + 8*GAME_USEMOUSE, game_labels[GAME_USEMOUSE]);
		M_DrawCheckbox (220, first + 8*GAME_USEMOUSE, _enable_mouse.integer);
	}

	if (!M_Game_IsSkip(GAME_RAWINPUT))
	{
		M_Print (76, first + 8*GAME_RAWINPUT, game_labels[GAME_RAWINPUT]);
		M_DrawCheckbox (220, first + 8*GAME_RAWINPUT, (int)Cvar_VariableValue("m_rawinput"));
	}

	if (!M_Game_IsSkip(GAME_MFILTER))
	{
		M_Print (76, first + 8*GAME_MFILTER, game_labels[GAME_MFILTER]);
		M_DrawCheckbox (220, first + 8*GAME_MFILTER, m_filter.integer);
	}

	if (!M_Game_IsSkip(GAME_UIMOUSESND))
	{
		M_Print (76, first + 8*GAME_UIMOUSESND, game_labels[GAME_UIMOUSESND]);
		M_DrawCheckbox (220, first + 8*GAME_UIMOUSESND, ui_mouse_sound.integer);
	}

	if (!M_Game_IsSkip(GAME_CROSSHAIR))
	{
		M_Print (76, first + 8*GAME_CROSSHAIR, game_labels[GAME_CROSSHAIR]);
		M_DrawCheckbox (220, first + 8*GAME_CROSSHAIR, crosshair.integer);
	}

	if (!M_Game_IsSkip(GAME_CHASE))
	{
		M_Print (76, first + 8*GAME_CHASE, game_labels[GAME_CHASE]);
		M_DrawCheckbox (220, first + 8*GAME_CHASE, chase_active.integer);
	}

	if (!M_Game_IsSkip(GAME_VIEWBOB))
	{
		M_Print (76, first + 8*GAME_VIEWBOB, game_labels[GAME_VIEWBOB]);
		r = Cvar_VariableValue("cl_bob") / 0.05;
		M_DrawSliderValue (220, first + 8*GAME_VIEWBOB, r, "%.0f%%", Cvar_VariableValue("cl_bob") * 100);
	}

	if (!M_Game_IsSkip(GAME_VIEWROLL))
	{
		M_Print (76, first + 8*GAME_VIEWROLL, game_labels[GAME_VIEWROLL]);
		r = Cvar_VariableValue("cl_rollangle") / 5.0;
		M_DrawSliderValue (220, first + 8*GAME_VIEWROLL, r, "%.0f%%", Cvar_VariableValue("cl_rollangle") * 20);
	}

	if (!M_Game_IsSkip(GAME_GUNKICK))
	{
		int		kick = (int)Cvar_VariableValue("v_gunkick");
		const char	*name;

		if (kick <= 0)		name = "off";
		else if (kick == 1)	name = "vanilla";
		else			name = "smooth";

		M_Print (76, first + 8*GAME_GUNKICK, game_labels[GAME_GUNKICK]);
		M_Print (220, first + 8*GAME_GUNKICK, name);
	}

	if (!M_Game_IsSkip(GAME_MUZZLE))
	{
		M_Print (76, first + 8*GAME_MUZZLE, game_labels[GAME_MUZZLE]);
		M_Print (220, first + 8*GAME_MUZZLE,
			Cvar_VariableValue("cl_muzzle") ? "weapon" : "eye");
	}

	if (!M_Game_IsSkip(GAME_MUZZLE_HW))
	{
		M_Print (76, first + 8*GAME_MUZZLE_HW, game_labels[GAME_MUZZLE_HW]);
		M_Print (220, first + 8*GAME_MUZZLE_HW,
			Cvar_VariableValue("cl_muzzle_hw") ? "weapon" : "eye");
	}

	if (!M_Game_IsSkip(GAME_ANIMSMOOTH))
	{
		M_Print (76, first + 8*GAME_ANIMSMOOTH, game_labels[GAME_ANIMSMOOTH]);
		M_DrawCheckbox (220, first + 8*GAME_ANIMSMOOTH, (int)Cvar_VariableValue("r_lerpmodels"));
	}

	if (!M_Game_IsSkip(GAME_ANIMSMOOTH_Q))
	{
		M_Print (76, first + 8*GAME_ANIMSMOOTH_Q, game_labels[GAME_ANIMSMOOTH_Q]);
		M_DrawCheckbox (220, first + 8*GAME_ANIMSMOOTH_Q, (int)Cvar_VariableValue("r_lerpmodels_quake"));
	}

	if (!M_Game_IsSkip(GAME_LERPVIEWMDL))
	{
		M_Print (76, first + 8*GAME_LERPVIEWMDL, game_labels[GAME_LERPVIEWMDL]);
		M_DrawCheckbox (220, first + 8*GAME_LERPVIEWMDL, (int)Cvar_VariableValue("r_lerp_viewmodel"));
	}

	if (!M_Game_IsSkip(GAME_UIPREVIEW))
	{
		M_Print (76, first + 8*GAME_UIPREVIEW, game_labels[GAME_UIPREVIEW]);
		M_DrawCheckbox (220, first + 8*GAME_UIPREVIEW, ui_live_preview.integer);
	}

	if (!M_Game_IsSkip(GAME_CONTRANS))
	{
		int ct = (int)Cvar_VariableValue("contrans");
		M_Print (76, first + 8*GAME_CONTRANS, game_labels[GAME_CONTRANS]);
		M_PrintWhite (220, first + 8*GAME_CONTRANS,
			ct == 0 ? "Opaque" : ct == 1 ? "Light" : "Clear");
	}

	if (!M_Game_IsSkip(GAME_LANGUAGE))
	{
		M_Print (76, first + 8*GAME_LANGUAGE, game_labels[GAME_LANGUAGE]);
		M_PrintWhite (220, first + 8*GAME_LANGUAGE,
			cl_language.value == 1 ? "Russian" : "English");
	}

	/* The package names the source; the loaded code below names the author. */
	if (!M_Game_IsSkip(GAME_GAMECODE))
	{
		const pr_gamecode_package_t *package = M_Game_GamecodePackage ();

		description = package->description;
		detail = package->detail;

		M_Print (76, first + 8*GAME_GAMECODE, game_labels[GAME_GAMECODE]);
		M_PrintWhite (220, first + 8*GAME_GAMECODE, package->label);
	}

	if (!M_Game_IsSkip(GAME_JSHEXEN2))
		M_Print (76, first + 8*GAME_JSHEXEN2, "jsHexen2 Progs...");

	/* Status, not a control: no enum slot, no cursor stop, nothing to press.
	 * The row above names a SOURCE; this one names the author of what came out
	 * of it, and the pair is only informative because the two can disagree --
	 * a progs.dat hand-copied into the install's data1/ is loaded by "Loose"
	 * and is ours.  Drawn whether or not the row above is (that one hides
	 * itself when no bundle shipped, and a player in exactly that state still
	 * hand-copies).  NULL until a map has loaded -- including on a client
	 * attached to a remote server, where the answer is genuinely unknown --
	 * and then the row is simply absent rather than showing a placeholder.
	 * uhexen2-8r3e. */
	/* One full-width line rather than the label/value pair every row above
	 * uses.  "hexenwail-2026-08-15" is 20 characters and the value column
	 * starts at x=220 on a canvas 320 units wide, which leaves room for 12 --
	 * so in two columns the stamp would run off the right edge.  Left-aligned
	 * at x=16 the whole string ends at 312 and fits.  The other long form,
	 * "hexenwail (undated)", is 19 and ends at 304 (uhexen2-nt96). */
	{
		const char	*ident = PR_GamecodeIdent();

		if (ident && (!M_Filter_Active() || M_Filter_Matches("Gamecode")))
		{
			M_Print (16, first + 8*GAME_ITEMS, "Gamecode loaded:");
			M_PrintWhite (16 + 8*17, first + 8*GAME_ITEMS, ident);
		}
	}

	{
		int h = M_MouseToMenuItem(menu_mouse_y, first, 8, GAME_ITEMS);
		if (h >= 0 && !M_Game_IsSkip(h))
			game_cursor = h;
	}
	if (!M_Game_IsSkip(game_cursor))
	{
		M_DrawCharacter (64, first + game_cursor*8, 12+((int)(realtime*4)&1));
		M_DrawRowNote (first + 8*(GAME_ITEMS + 1), game_cursor == GAME_GAMECODE
				? description : M_Game_Note (game_cursor));
	}
	else
		M_DrawRowNote (first + 8*(GAME_ITEMS + 1), M_Filter_Active () ? "No matches" : NULL);
	M_DrawRowNote (first + 8*(GAME_ITEMS + 2), game_cursor == GAME_GAMECODE ? detail : NULL);
	M_Filter_Draw (76, first + 8*(GAME_ITEMS + 3));
}

static void M_Game_Key (int k)
{
	if (M_OptionsFilterKey (k, &game_cursor, GAME_ITEMS, M_Game_IsSkip))
		return;

	switch (k)
	{
	case K_ESCAPE:
		if (M_Filter_Active ())
		{
			M_Filter_Clear ();
			return;
		}
		M_Menu_Options_f ();
		break;
	case K_ENTER:
		m_entersound = true;
		if (game_cursor == GAME_JSHEXEN2)
		{
			M_Menu_Jsp_f ();
			return;
		}
		M_Game_AdjustSliders (1);
		return;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = GAME_ITEMS;
			do {
				game_cursor--;
				if (game_cursor < 0)
					game_cursor = GAME_ITEMS-1;
			} while (M_Game_IsSkip (game_cursor) && --guard > 0);
		}
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = GAME_ITEMS;
			do {
				game_cursor++;
				if (game_cursor >= GAME_ITEMS)
					game_cursor = 0;
			} while (M_Game_IsSkip (game_cursor) && --guard > 0);
		}
		break;
	case K_LEFTARROW:
		M_Game_AdjustSliders (-1);
		break;
	case K_RIGHTARROW:
		M_Game_AdjustSliders (1);
		break;
	}
}



//=============================================================================
/* JSHEXEN2 PROGS MENU */

/*
jsHexen2-progs' optional redesigns (GitHub #731): a Preset row, then one
on/off row per marker in the running game. Without mod additions keep
the familiar built-in layout, even where a switch isn't available:

  - a running local game whose progs has the marker: the row toggles the cvar,
    which the progs reads with cvar() the next time the mechanic runs;
  - one whose progs lacks it (Raven's progs has none, and jsp_tempestcharge
    lives only in Portal of Praevus' code): the row stays where it is, reads
    "--", takes no press, and its note says why.  Kept rather than hidden so
    the rows never move and the note can explain the gap.  The Preset row
    goes the same way when the progs has none of the markers;
  - no running local game, or a client attached to someone else's server:
    no progs to ask, so every row toggles and the status line says what the
    setting will apply to.  cvar() runs on the server, so online the host's
    settings are the ones that count.

The table supplies fallback text. Loaded markers can replace each field
except for the three switches whose text belongs to the engine.

tools/test_jsp_menu.py holds this table to the cvars pr_edict.c registers,
one row each, and tools/test_menu_row_notes.py holds the notes to the canvas.
*/
static const struct
{
	const char	*cvar;		/* also the name of its marker function */
	const char	*label;
	const char	*note;
} jsp_rows[] =
{
	{ "jsp_baglist",	"Bag Contents  :",	"Aim at a backpack to list its contents" },
	{ "jsp_golembox",	"Iron Golem Box:",	"Iron golems move in the player's box" },
	{ "jsp_hammerreturn",	"Hammer Return :",	"Tomed hammer also hits on its way back" },
	/* The progs also gates this on cvar("sv_protocol") == 2026, which the
	 * engine answers for game code (#752), so the note gives only the effect. */
	{ "jsp_levelup",	"Level-Up Text :",	"One message with level, health, mana" },
	{ "jsp_loosedrops",	"Loose Drops   :",	"Kills drop items loose, not as one bag" },
	{ "jsp_monstermovement", "Monster Motion:",	"Smarter pursuit and steadier flight" },
	{ "jsp_swimstrokes",	"Swim Strokes  :",	"Swimming plays stroke sounds as you go" },
	{ "jsp_tempestcharge",	"Tempest Charge:",	"Tempest Staff charges; release cancels" },
	/* Read when a torch is lit, so a burning one keeps its size. */
	{ "jsp_torchblaze",	"Torch Blaze   :",	"Next torch blazes big, last 7 s normal" },
	{ "jsp_tornado",	"Smart Tornado :",	"Seek live targets before loose objects" },
};

/* When a mod adds switches, list only its markers: built-ins first, then
 * additions in progs order. Neither absent built-ins nor old saved settings
 * consume one of its 32 slots. */
#define	M_JSP_DYNAMIC_NOTE	"Defined by the loaded game code"

/* Row 0 is the Preset; switch s is row s + 1. */
#define	JSP_BUILTIN	((int)(sizeof(jsp_rows) / sizeof(jsp_rows[0])))
#define	JSP_SWITCHES	(M_Jsp_Switches ())
#define	JSP_PRESET	0
#define	JSP_ITEMS	(JSP_SWITCHES + 1)
#define	JSP_ALL		(M_Jsp_All ())
#define	JSP_LABEL_COLS	PR_JSP_LABEL_MAX

/* Nine rows leave room for status, two notes and search on the 320x200
 * canvas. Reserve extra lines for longer mod tooltips when the menu opens,
 * so the list doesn't jump as the pointer moves between rows. */
#define	JSP_VISIBLE	9

enum { JSP_CLASSIC, JSP_FULL, JSP_CUSTOM };

static const char *const jsp_preset_names[] = {
	"Raven 1.12a (Classic)",	/* JSP_CLASSIC: every switch 0 */
	"Full",				/* JSP_FULL: every switch 1 */
	"Custom",			/* JSP_CUSTOM: anything else */
};
static const char *const jsp_preset_notes[] = {
	"Every switch off; bug fixes stay on",
	"Every switch on; bug fixes stay on",
	"Your own mix; bug fixes stay on",
};

#define	M_JSP_PRESET_LABEL	"Preset"
#define	M_JSP_PRESET_NOTE2	"Unfixed game: sv_gamecode 0, Loose/Pak"
#define	M_JSP_ABSENT_NOTE	"Not in the loaded game code"
#define	M_JSP_NONE_STATUS	"The loaded game code has none of these"
#define	M_JSP_REMOTE_STATUS	"Online, the host's settings apply"
#define	M_JSP_NOGAME_STATUS	"For game code that reads them"

static int	jsp_cursor;
static int	jsp_top;	/* first row drawn */
static int	jsp_visible = JSP_VISIBLE;

/* The last mix that was neither preset, so rotating the Preset row off
 * Custom and back restores it.  This session only: the switches themselves
 * are what config.cfg keeps, and the Preset row is derived from them, so it
 * cannot disagree with what is saved.  Seeded from the registration
 * defaults, which are a custom mix, so Custom is reachable from the start. */
static unsigned	jsp_custom_mix;
static qboolean	jsp_custom_known;
static struct
{
	char			name[PR_JSP_NAMELEN];
	int			builtin;	/* -1 for a mod's own switch */
	const pr_jsp_text_t	*text;		/* NULL where no marker */
} jsp_menu[PR_JSP_MAX];
static unsigned	jsp_generation;
static int	jsp_count;
static qboolean	jsp_wide;

/* One bit per switch in an unsigned, PR_JSP_MAX of them. */
typedef char	jsp_mask_fits[(PR_JSP_MAX <= (int)sizeof(unsigned) * 8) ? 1 : -1];

static void M_Jsp_AddRow (const char *name, int builtin, const pr_jsp_text_t *text)
{
	int	s = jsp_count++;

	if (strcmp (jsp_menu[s].name, name))
	{
		q_strlcpy (jsp_menu[s].name, name, sizeof(jsp_menu[s].name));
		jsp_custom_known = false;	/* the old bit refers to another switch */
	}
	jsp_menu[s].builtin = builtin;
	jsp_menu[s].text = text;
	if (text)
	{
		int lines = ((int)strlen (text->tooltip) + M_ROWNOTE_MAX - 1) / M_ROWNOTE_MAX;

		if (*text->label)
			jsp_wide = true;
		if (lines > JSP_VISIBLE + 2 - jsp_visible)
			jsp_visible = JSP_VISIBLE + 2 - lines;
	}
}

static int M_Jsp_Switches (void)
{
	unsigned	generation = PR_JspGeneration ();
	int		i, mods, old = jsp_count;

	if (old && generation == jsp_generation)
		return old;

	/* A map change or disconnect can happen with the menu already up. */
	jsp_generation = generation;
	mods = generation ? PR_JspSwitchCount () : 0;
	jsp_count = 0;
	jsp_visible = JSP_VISIBLE;
	jsp_wide = mods != 0;
	for (i = 0; i < JSP_BUILTIN; i++)
	{
		const char *name = jsp_rows[i].cvar;
		const pr_jsp_text_t *text = generation ? PR_JspSwitchText (name) : NULL;

		if (!mods || text)
			M_Jsp_AddRow (name, i, text);
	}
	for (i = 0; i < mods; i++)
	{
		const char *name = PR_JspSwitchName (i);
		M_Jsp_AddRow (name, -1, PR_JspSwitchText (name));
	}
	if (old != jsp_count)
		jsp_custom_known = false;
	if (jsp_cursor > jsp_count)
		jsp_cursor = JSP_PRESET;
	return jsp_count;
}

static unsigned M_Jsp_All (void)
{
	int	n = JSP_SWITCHES;

	/* a shift by the full width of an unsigned is undefined */
	return (n >= (int)sizeof(unsigned) * 8) ? ~0u : (1u << n) - 1;
}

static const char *M_Jsp_Cvar (int s)
{
	return jsp_menu[s].name;
}

/* With no literal label "jsp_fast_reload" reads "Fast Reload". */
static const char *M_Jsp_DynamicLabel (int s)
{
	static char	label[JSP_LABEL_COLS + 2];
	char		*out = label;
	const char	*in = jsp_menu[s].text->label;
	int		n = 0;
	qboolean	word = true;

	if (*in)
		n = (int)q_strlcpy (out, in, sizeof(label));
	else
	{
		in = M_Jsp_Cvar (s) + 4;
		for (; *in && n < JSP_LABEL_COLS; in++)
		{
			if (*in == '_')
			{
				out[n++] = ' ';
				word = true;
				continue;
			}
			out[n++] = word ? (char) q_toupper (*in) : *in;
			word = false;
		}
	}
	while (n < JSP_LABEL_COLS)
		out[n++] = ' ';
	out[n++] = ':';
	out[n] = 0;
	return out;
}

static unsigned M_Jsp_Mix (void)
{
	unsigned	mix = 0;
	int		s, n = JSP_SWITCHES;

	for (s = 0; s < n; s++)
	{
		if (Cvar_VariableValue (M_Jsp_Cvar (s)))
			mix |= 1u << s;
	}
	return mix;
}

/* 1 the row is live in the loaded progs, 0 it is not, -1 no progs to ask.
 * The Preset row is live where any switch is. */
static int M_Jsp_RowDefined (int row)
{
	int	s, n = JSP_SWITCHES;

	if (!jsp_generation)
		return -1;
	if (row != JSP_PRESET)
		return jsp_menu[row - 1].text != NULL;
	for (s = 0; s < n; s++)
	{
		if (jsp_menu[s].text)
			return 1;
	}
	return 0;
}

/* The classic layout keeps the original all-ten presets. With mod rows
 * every listed switch, and only those switches, belongs to this progs. */

static int M_Jsp_PresetOf (unsigned mix)
{
	unsigned	mask = M_Jsp_All ();

	mix &= mask;
	if (mix == 0)
		return JSP_CLASSIC;
	if (mix == mask)
		return JSP_FULL;
	return JSP_CUSTOM;
}

static void M_Jsp_RememberMix (unsigned mix)
{
	if (M_Jsp_PresetOf (mix) == JSP_CUSTOM)
	{
		jsp_custom_mix = mix;
		jsp_custom_known = true;
	}
}

static void M_Jsp_SetMix (unsigned mix)
{
	int		s, n = JSP_SWITCHES;

	for (s = 0; s < n; s++)
		Cvar_SetValue (M_Jsp_Cvar (s), (mix >> s) & 1);
}

static const char *M_Jsp_Label (int row)
{
	int	s = row - 1;

	if (row == JSP_PRESET)
		return M_JSP_PRESET_LABEL;
	if (jsp_menu[s].builtin >= 0 && (!jsp_menu[s].text || !*jsp_menu[s].text->label))
		return jsp_rows[jsp_menu[s].builtin].label;
	return M_Jsp_DynamicLabel (s);
}

static const char *M_Jsp_Note (int row)
{
	int	s = row - 1;

	if (jsp_menu[s].text && *jsp_menu[s].text->tooltip)
		return jsp_menu[s].text->tooltip;
	if (jsp_menu[s].builtin >= 0)
		return jsp_rows[jsp_menu[s].builtin].note;
	return M_JSP_DYNAMIC_NOTE;
}

/* Prefer a word break, but never lose the tail of a long tooltip (even
 * one unbroken word). Every remaining character must fit in the lines
 * still available before the search prompt. */
static void M_Jsp_DrawTooltip (int y, const char *text)
{
	char	line[M_ROWNOTE_MAX + 1];
	int	left = (int)strlen (text);
	int	lines = JSP_VISIBLE + 2 - jsp_visible;

	while (left > M_ROWNOTE_MAX)
	{
		int	n = M_ROWNOTE_MAX;

		lines--;
		while (n > 0 && text[n] != ' ')
			n--;
		if (!n || left - n > lines * M_ROWNOTE_MAX)
			n = M_ROWNOTE_MAX;
		memcpy (line, text, n);
		line[n] = 0;
		M_DrawRowNote (y, line);
		y += 8;
		while (text[n] == ' ')
			n++;
		text += n;
		left -= n;
	}
	M_DrawRowNote (y, text);
}

static qboolean M_Jsp_IsSkip (int i)
{
	if (i < 0 || i >= JSP_ITEMS)
		return true;
	return M_Filter_Active() && !M_Filter_Matches(M_Jsp_Label(i));
}

/* Keep the cursor's row on screen, as M_Mods_EnsureVisible does. */
static void M_Jsp_EnsureVisible (void)
{
	int	items = JSP_ITEMS;

	if (items <= jsp_visible)
	{
		jsp_top = 0;
		return;
	}
	if (jsp_cursor < jsp_top)
		jsp_top = jsp_cursor;
	else if (jsp_cursor >= jsp_top + jsp_visible)
		jsp_top = jsp_cursor - jsp_visible + 1;
	if (jsp_top > items - jsp_visible)
		jsp_top = items - jsp_visible;
	if (jsp_top < 0)
		jsp_top = 0;
}

static void M_Menu_Jsp_f (void)
{
	unsigned	defmix = 0;
	int		s, n = JSP_SWITCHES;

	if (!jsp_custom_known)
	{
		for (s = 0; s < n; s++)
		{
			cvar_t	*var = Cvar_FindVar (M_Jsp_Cvar (s));
			if (var && var->default_string && atof (var->default_string))
				defmix |= 1u << s;
		}
		M_Jsp_RememberMix (defmix);
	}
	M_Jsp_RememberMix (M_Jsp_Mix ());

	Key_SetDest (key_menu);
	m_state = m_jshexen2;
	m_entersound = true;
	M_Filter_Clear ();
}

/* Classic, Full, then Custom if there is a custom mix to go back to. */
static void M_Jsp_RotatePreset (int dir)
{
	unsigned	mix = M_Jsp_Mix ();
	int		n, cur = M_Jsp_PresetOf (mix);

	/* Leaving a custom mix keeps it, however it was set: a row, the
	 * console, or a config exec'd since the last frame. */
	M_Jsp_RememberMix (mix);
	n = jsp_custom_known ? 3 : 2;
	if (cur >= n)
		cur = 0;
	cur = (cur + dir + n) % n;
	if (cur == JSP_CLASSIC)
		M_Jsp_SetMix (0);
	else if (cur == JSP_FULL)
		M_Jsp_SetMix (JSP_ALL);
	else
		M_Jsp_SetMix (jsp_custom_mix);
}

static void M_Jsp_Toggle (int dir)
{
	const char	*cvar;

	if (M_Jsp_IsSkip (jsp_cursor))
		return;
	/* The loaded progs never reads it: no press, as on a greyed row. */
	if (M_Jsp_RowDefined (jsp_cursor) == 0)
		return;
	S_LocalSound ("raven/menu3.wav");
	if (jsp_cursor == JSP_PRESET)
	{
		M_Jsp_RotatePreset (dir);
		return;
	}
	cvar = M_Jsp_Cvar (jsp_cursor - 1);
	Cvar_SetValue (cvar, !Cvar_VariableValue (cvar));
}

static menu_scrollbar_t	jsp_sb;
static int		jsp_grab_offset;

static void M_Jsp_ScrollTo (int top)
{
	int	items = JSP_ITEMS;
	int	shown = (items < jsp_visible) ? items : jsp_visible;

	jsp_top = MenuScrollbar_ClampTop (top, items, shown);
	if (jsp_cursor < jsp_top)
		jsp_cursor = jsp_top;
	else if (jsp_cursor >= jsp_top + shown)
		jsp_cursor = jsp_top + shown - 1;
}

static qboolean M_Jsp_MousePress (void)
{
	int	vx = M_PointerCanvasX ();
	int	vy = M_PointerCanvasY ();
	int	items = JSP_ITEMS;
	int	shown = (items < jsp_visible) ? items : jsp_visible;
	int	hit, row;

	if (vx >= 308 - 4 && vx < 308 + 8 + 4)
	{
		hit = MenuScrollbar_HitTest (&jsp_sb, vy);
		if (hit != MENU_SCROLLBAR_MISS)
		{
			if (hit == MENU_SCROLLBAR_THUMB)
			{
				m_grab = MGRAB_SCROLLBAR;
				m_grab_state = m_jshexen2;
				jsp_grab_offset = vy - jsp_sb.thumb_y;
				return true;
			}
			S_LocalSound ("raven/menu1.wav");
			M_Jsp_ScrollTo (MenuScrollbar_PageTop (&jsp_sb, jsp_top, hit));
			return true;
		}
	}
	if (!MenuPointer_OnCanvas (vx) || vy < 92)
		return true;
	row = (vy - 92) / 8;
	if (row < 0 || row >= shown || M_Jsp_IsSkip (jsp_top + row))
		return true;
	jsp_cursor = jsp_top + row;
	return false;
}

static void M_Jsp_DragScrollbar (void)
{
	int	top = MenuScrollbar_DragTop (&jsp_sb, jsp_top, M_PointerCanvasY (),
					     jsp_grab_offset);

	if (top != jsp_top)
	{
		M_Jsp_ScrollTo (top);
		M_MouseSound ("raven/menu1.wav");
	}
}

static void M_Jsp_Draw (void)
{
	int		i, y, have = 0, game = 0, defined, items, shown;
	unsigned	mix = M_Jsp_Mix ();
	const char	*note = NULL, *note2 = NULL, *status = NULL;
	/* A mod label can be 25 cells plus ':'. Widen the two columns as
	 * a pair, leaving the normal built-in menu alone. */
	int		x = jsp_wide ? 44 : 76;
	int		value_x = jsp_wide ? 260 : 220;

	/* A mix set from the console is a custom mix too. */
	M_Jsp_RememberMix (mix);

	items = JSP_ITEMS;
	shown = (items < jsp_visible) ? items : jsp_visible;
	M_Jsp_EnsureVisible ();
	{
		int h = M_MouseToMenuItem(menu_mouse_y, 92, 8, shown);
		if (h >= 0 && !M_Jsp_IsSkip(jsp_top + h))
			jsp_cursor = jsp_top + h;
	}

	ScrollTitle("gfx/menu/title3.lmp");
	M_PrintWhite (96, 72, "jsHexen2 Progs");

	for (i = 0; i < items; i++)
	{
		defined = M_Jsp_RowDefined (i);
		if (defined < 0)
			game = -1;
		else if (defined > 0 && i != JSP_PRESET)
			have++;
		if (i < jsp_top || i >= jsp_top + shown || M_Jsp_IsSkip (i))
			continue;
		y = 92 + 8*(i - jsp_top);
		M_Print (x, y, M_Jsp_Label (i));
		if (defined == 0)
			M_Print (value_x, y, "--");
		/* "Raven 1.12a (Classic)" is 21 characters, past the 12 the
		 * value column leaves, so the preset reads right after its
		 * label and ends at x=300. */
		else if (i == JSP_PRESET)
			M_PrintWhite (132, y, jsp_preset_names[M_Jsp_PresetOf (mix)]);
		else
			M_DrawCheckbox (value_x, y, (mix >> (i - 1)) & 1);
	}

	/* Scroll arrows left of the cursor column and a proportional bar right
	 * of the preset's name, as in the Keys menu. */
	if (MenuScrollbar_Layout (&jsp_sb, 92, shown * 8, jsp_top, items, shown))
	{
		int	j;

		if (jsp_top > 0)
			M_DrawCharacter (x - 24, 92, 128);
		if (jsp_top + shown < items)
			M_DrawCharacter (x - 24, 92 + 8*(shown - 1), 129);
		for (j = 0; j < jsp_sb.track_h; j += 8)
		{
			int cy = jsp_sb.track_y + j;
			if (MenuScrollbar_CellIsThumb (&jsp_sb, cy))
				M_DrawCharacter (308, cy, 11);	/* solid block */
			else
				M_DrawCharacter (308, cy, '-');	/* track dash */
		}
	}

	/* Status, not a row, in the line the Game menu gives its
	 * "Gamecode loaded" status. */
	if (game < 0)
		status = (cls.state == ca_connected && !cls.demoplayback)
			? M_JSP_REMOTE_STATUS : M_JSP_NOGAME_STATUS;
	else if (have == 0)
		status = M_JSP_NONE_STATUS;
	M_DrawRowNote (92 + 8*shown, status);

	if (!M_Jsp_IsSkip(jsp_cursor))
	{
		M_DrawCharacter (x - 12, 92 + (jsp_cursor - jsp_top)*8, 12+((int)(realtime*4)&1));
		if (M_Jsp_RowDefined (jsp_cursor) == 0)
			note = M_JSP_ABSENT_NOTE;
		else if (jsp_cursor == JSP_PRESET)
		{
			note = jsp_preset_notes[M_Jsp_PresetOf (mix)];
			note2 = M_JSP_PRESET_NOTE2;
		}
		else
			note = M_Jsp_Note (jsp_cursor);
	}

	if (note)
		M_Jsp_DrawTooltip (92 + 8*(shown + 1), note);
	M_DrawRowNote (92 + 8*(shown + 2), note2);
	/* Mod tooltips can reserve more than the two standard lines. */
	for (i = 3; i <= JSP_VISIBLE + 2 - jsp_visible; i++)
		M_DrawRowNote (92 + 8*(shown + i), NULL);
	M_Filter_Draw (x, 92 + 8*(JSP_VISIBLE + 3));
}

static void M_Jsp_Key (int k)
{
	int	items = JSP_ITEMS;

	if (k != K_ESCAPE && k != K_ENTER &&
	    k != K_UPARROW && k != K_DOWNARROW &&
	    k != K_LEFTARROW && k != K_RIGHTARROW)
	{
		if (M_Filter_HandleKey (k))
		{
			int i;
			if (M_Jsp_IsSkip (jsp_cursor))
			{
				for (i = 0; i < items; i++)
				{
					if (!M_Jsp_IsSkip (i))
					{
						jsp_cursor = i;
						break;
					}
				}
			}
			M_Jsp_EnsureVisible ();
			return;
		}
	}

	switch (k)
	{
	case K_ESCAPE:
		if (M_Filter_Active ())
		{
			M_Filter_Clear ();
			return;
		}
		M_Menu_Game_f ();
		break;
	case K_ENTER:
		m_entersound = true;
		M_Jsp_Toggle (1);
		return;
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = items;
			do {
				jsp_cursor--;
				if (jsp_cursor < 0)
					jsp_cursor = items-1;
			} while (M_Jsp_IsSkip (jsp_cursor) && --guard > 0);
		}
		break;
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		{
			int guard = items;
			do {
				jsp_cursor++;
				if (jsp_cursor >= items)
					jsp_cursor = 0;
			} while (M_Jsp_IsSkip (jsp_cursor) && --guard > 0);
		}
		break;
	case K_LEFTARROW:
		M_Jsp_Toggle (-1);
		break;
	case K_RIGHTARROW:
		M_Jsp_Toggle (1);
		break;
	}
	M_Jsp_EnsureVisible ();
}



//=============================================================================
/* GAMEPAD MENU */

enum
{
	GPAD_ENABLE = 0,
	GPAD_DEVICE,		/* joy_device: which connected pad (Ironwail) */
	GPAD_SENSX,
	GPAD_SENSY,
	GPAD_INVERT,
	GPAD_SWAPSTICKS,
	GPAD_ACCEL_LOOK,
	GPAD_ACCEL_MOVE,
	GPAD_DZ_LOOK,
	GPAD_DZ_MOVE,
	GPAD_DZ_TRIGGER,
	GPAD_RUMBLE,
	GPAD_ITEMS
};

static int	gamepad_cursor;

static void M_Menu_Gamepad_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_gamepad;
	m_entersound = true;
}

static void M_Gamepad_Draw (void)
{
	float	r;
	int	y;

	ScrollTitle("gfx/menu/title3.lmp");

	if (IN_HasGamepad())
		M_PrintWhite (80, 72, "Controller Options");
	else
		M_PrintWhite (64, 72, "Controller (not connected)");

	y = 90;

	M_Print (32, y + 8*GPAD_ENABLE, "Gamepad Enabled");
	M_DrawCheckbox (220, y + 8*GPAD_ENABLE, in_gamepad.integer);

	M_Print (32, y + 8*GPAD_DEVICE, "Device");
	{
		/* 12 columns fit right of x=220 */
		const char	*name = IN_GamepadName ();
		char		cut[13];

		q_strlcpy (cut, name ? name : "none", sizeof(cut));
		M_Print (220, y + 8*GPAD_DEVICE, cut);
	}

	M_Print (32, y + 8*GPAD_SENSX, "Yaw Speed");
	r = (joy_sensitivity_yaw.value - 60) / (720 - 60);
	M_DrawSlider (220, y + 8*GPAD_SENSX, r);

	M_Print (32, y + 8*GPAD_SENSY, "Pitch Speed");
	r = (joy_sensitivity_pitch.value - 60) / (720 - 60);
	M_DrawSlider (220, y + 8*GPAD_SENSY, r);

	M_Print (32, y + 8*GPAD_INVERT, "Invert Pitch");
	M_DrawCheckbox (220, y + 8*GPAD_INVERT, joy_invert.integer);

	M_Print (32, y + 8*GPAD_SWAPSTICKS, "Swap Sticks");
	M_DrawCheckbox (220, y + 8*GPAD_SWAPSTICKS, joy_swapmovelook.integer);

	M_Print (32, y + 8*GPAD_ACCEL_LOOK, "Look Accel");
	r = (joy_exponent.value - 1.0) / (5.0 - 1.0);
	M_DrawSlider (220, y + 8*GPAD_ACCEL_LOOK, r);

	M_Print (32, y + 8*GPAD_ACCEL_MOVE, "Move Accel");
	r = (joy_exponent_move.value - 1.0) / (5.0 - 1.0);
	M_DrawSlider (220, y + 8*GPAD_ACCEL_MOVE, r);

	M_Print (32, y + 8*GPAD_DZ_LOOK, "Look Deadzone");
	r = joy_deadzone_look.value / 0.5;
	M_DrawSlider (220, y + 8*GPAD_DZ_LOOK, r);

	M_Print (32, y + 8*GPAD_DZ_MOVE, "Move Deadzone");
	r = joy_deadzone_move.value / 0.5;
	M_DrawSlider (220, y + 8*GPAD_DZ_MOVE, r);

	M_Print (32, y + 8*GPAD_DZ_TRIGGER, "Trigger Thresh");
	r = joy_deadzone_trigger.value / 0.75;
	M_DrawSlider (220, y + 8*GPAD_DZ_TRIGGER, r);

	M_Print (32, y + 8*GPAD_RUMBLE, "Vibration");
	r = joy_rumble.value;
	M_DrawSlider (220, y + 8*GPAD_RUMBLE, r);

	{ int h = M_MouseToMenuItem(menu_mouse_y, 90, 8, GPAD_ITEMS); if (h >= 0) gamepad_cursor = h; }
	M_DrawCharacter (208, y + gamepad_cursor*8, 12 + ((int)(realtime*4) & 1));
}

static void M_Gamepad_AdjustSliders (int dir)
{
	float	f;

	S_LocalSound ("raven/menu3.wav");

	switch (gamepad_cursor)
	{
	case GPAD_ENABLE:
		Cvar_Set ("gamepad", in_gamepad.integer ? "0" : "1");
		break;
	case GPAD_DEVICE:
		IN_UseNextGamepad (dir);
		break;
	case GPAD_SENSX:
		f = joy_sensitivity_yaw.value + dir * 30;
		if (f < 60)  f = 60;
		if (f > 720) f = 720;
		Cvar_SetValue ("joy_sensitivity_yaw", f);
		break;
	case GPAD_SENSY:
		f = joy_sensitivity_pitch.value + dir * 30;
		if (f < 60)  f = 60;
		if (f > 720) f = 720;
		Cvar_SetValue ("joy_sensitivity_pitch", f);
		break;
	case GPAD_INVERT:
		Cvar_Set ("joy_invert", joy_invert.integer ? "0" : "1");
		break;
	case GPAD_SWAPSTICKS:
		Cvar_Set ("joy_swapmovelook", joy_swapmovelook.integer ? "0" : "1");
		break;
	case GPAD_ACCEL_LOOK:
		f = joy_exponent.value + dir * 0.25;
		if (f < 1.0) f = 1.0;
		if (f > 5.0) f = 5.0;
		Cvar_SetValue ("joy_exponent", f);
		break;
	case GPAD_ACCEL_MOVE:
		f = joy_exponent_move.value + dir * 0.25;
		if (f < 1.0) f = 1.0;
		if (f > 5.0) f = 5.0;
		Cvar_SetValue ("joy_exponent_move", f);
		break;
	case GPAD_DZ_LOOK:
		f = joy_deadzone_look.value + dir * 0.025;
		if (f < 0)   f = 0;
		if (f > 0.5) f = 0.5;
		Cvar_SetValue ("joy_deadzone_look", f);
		break;
	case GPAD_DZ_MOVE:
		f = joy_deadzone_move.value + dir * 0.025;
		if (f < 0)   f = 0;
		if (f > 0.5) f = 0.5;
		Cvar_SetValue ("joy_deadzone_move", f);
		break;
	case GPAD_DZ_TRIGGER:
		f = joy_deadzone_trigger.value + dir * 0.05;
		if (f < 0)    f = 0;
		if (f > 0.75) f = 0.75;
		Cvar_SetValue ("joy_deadzone_trigger", f);
		break;
	case GPAD_RUMBLE:
		f = joy_rumble.value + dir * 0.1;
		if (f < 0) f = 0;
		if (f > 1) f = 1;
		Cvar_SetValue ("joy_rumble", f);
		break;
	}
}

static void M_Gamepad_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
	case K_GP_B:
		M_Menu_Options_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		gamepad_cursor--;
		if (gamepad_cursor < 0)
			gamepad_cursor = GPAD_ITEMS - 1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		gamepad_cursor++;
		if (gamepad_cursor >= GPAD_ITEMS)
			gamepad_cursor = 0;
		break;

	case K_LEFTARROW:
		M_Gamepad_AdjustSliders (-1);
		break;

	case K_RIGHTARROW:
	case K_ENTER:
	case K_GP_A:
		M_Gamepad_AdjustSliders (1);
		break;
	}
}


//=============================================================================
/* KEYS MENU */

/* The player, not the map, determines which impulses are meaningful. */
enum { KB_HEXEN = 1, KB_SOT = 2, KB_QUAKE = 4, KB_H2 = KB_HEXEN | KB_SOT,
       KB_ALL = KB_H2 | KB_QUAKE };

static int M_ControlProfile (void)
{
	int mode = FS_QuakeMode ();
	if (mode == FS_QUAKE_PROGS || mode == FS_QUAKE_PLAYER)
		return KB_QUAKE;
	return !q_strcasecmp (fs_gamedir_nopath, "sot") ? KB_SOT : KB_HEXEN;
}

/* One source of truth for Key Setup order and modern keyboard/mouse binds.
 * A zero key leaves the shipped binding alone. */
static const struct
{
	int profiles, key;
	const char *command, *label;
} controls[] =
{
	{KB_ALL, 'w', "+forward", "move forward"},
	{KB_ALL, 's', "+back", "move back"},
	{KB_ALL, 'a', "+moveleft", "strafe left"},
	{KB_ALL, 'd', "+moveright", "strafe right"},
	{KB_ALL, K_SPACE, "+jump", "jump / swim up"},
	{KB_ALL, K_SHIFT, "+speed", "run / walk"},
	{KB_H2, K_CTRL, "+crouch", "crouch"},
	{KB_QUAKE, K_CTRL, "+movedown", "swim down"},
	{KB_ALL, K_MOUSE1, "+attack", "attack"},
	{KB_SOT, K_MOUSE2, "+impulseuse", "alt fire"},
	{KB_SOT, 'e', "impulse 5", "use"},
	{KB_SOT, K_ALT, "impulse 22", "sneak"},
	{KB_SOT, K_TAB, "+showmap", "map / items"},
	{KB_HEXEN, 'e', "invuse", "use inv item"},
	{KB_SOT, 'f', "invuse", "use inv item"},
	{KB_HEXEN, K_TAB, "+showinfo", "full inventory"},
	{KB_QUAKE, K_TAB, "+showinfo", "scoreboard"},
	{KB_ALL, K_MWHEELUP, "impulse 10", "next weapon"},
	{KB_ALL, K_MWHEELDOWN, "impulse 12", "prev weapon"},
	{KB_ALL, '1', "impulse 1", "weapon 1"},
	{KB_ALL, '2', "impulse 2", "weapon 2"},
	{KB_ALL, '3', "impulse 3", "weapon 3"},
	{KB_ALL, '4', "impulse 4", "weapon 4"},
	{KB_QUAKE, '5', "impulse 5", "weapon 5"},
	{KB_QUAKE, '6', "impulse 6", "weapon 6"},
	{KB_QUAKE, '7', "impulse 7", "weapon 7"},
	{KB_QUAKE, '8', "impulse 8", "weapon 8"},
	{KB_H2, 'q', "invleft", "prev item"},
	{KB_H2, 'r', "invright", "next item"},
	{KB_HEXEN, 'f', "impulse 13", "lift object"},
	{KB_SOT, K_MOUSE3, "impulse 13", "lift object"},
	{KB_H2, 'g', "impulse 44", "drop inv item"},
	{KB_H2, 0, "+showdm", "info / frags"},
	{KB_H2, 0, "toggle_dm", "toggle frags"},
	{KB_H2, 'o', "+infoplaque", "objectives"},
	{KB_ALL, 0, "+left", "turn left"},
	{KB_ALL, 0, "+right", "turn right"},
	{KB_ALL, 0, "+strafe", "sidestep"},
	{KB_ALL, 0, "+lookup", "look up"},
	{KB_ALL, 0, "+lookdown", "look down"},
	{KB_ALL, 0, "centerview", "center view"},
	{KB_ALL, 0, "togglechase", "3rd person"},
	{KB_ALL, K_F11, "togglezoom", "zoom"},
	{KB_ALL, 't', "messagemode", "chat"},
	{KB_ALL, 0, "+moveup", "swim up"},
	{KB_H2, 0, "+movedown", "swim down"}
};

static const char *const artifacts[][2] =
{
	{"impulse 100",		"inv:torch"},
	{"impulse 101",		"inv:qrtz flask"},
	{"impulse 102",		"inv:mystic urn"},
	{"impulse 103",		"inv:krater"},
	{"impulse 104",		"inv:chaos devc"},
	{"impulse 105",		"inv:tome power"},
	{"impulse 106",		"inv:summon stn"},
	{"impulse 107",		"inv:invisiblty"},
	{"impulse 108",		"inv:glyph"},
	{"impulse 109",		"inv:boots"},
	{"impulse 110",		"inv:repulsion"},
	{"impulse 111",		"inv:bo peep"},
	{"impulse 112",		"inv:flight"},
	{"impulse 113",		"inv:force cube"},
	{"impulse 114",		"inv:icon defn"}
};

#define NUM_CONTROLS (sizeof(controls) / sizeof(controls[0]))
#define NUM_ARTIFACTS (sizeof(artifacts) / sizeof(artifacts[0]))

/* Only replace known bundled profiles. On single-directory installs a
 * saved config lives at exactly the same path as the mod's original. */
static qboolean M_BundledProfile (const char *text)
{
	size_t len = strlen (text);
	unsigned int hash;

	if (len != 3251 && len != 3684)
		return false;
	hash = M_ProfileHash (text);
	return (len == 3251 && (hash == 0x273c8a47u || hash == 0xd8c0ec16u)) /* SoT, SoC */
	    || (len == 3684 && hash == 0x28c5a5f2u); /* Karma 2 */
}

static void M_DefaultControls_f (void)
{
	int profile = M_ControlProfile ();
	size_t i;
	const char *stage = Cmd_Argv (1);

	if (!strcmp (stage, "config") || !strcmp (stage, "autoexec"))
	{
		unsigned int source;
		char *text;
		qboolean config = !strcmp (stage, "config");

		if (config ? (FS_GetGamedirPathID () == 1U || FS_GetGamedirPathID () == FS_GetPortalsPathID () ||
		              FS_UserdirHasFile (fs_gamedir_nopath, "config.cfg"))
		           : !M_ShippedAutoexec ())
			return;
		/* A shipped autoexec can bind keys after the saved config.
		 * Restore the player's selections, including explicit unbinds. */
		text = (char *) FS_LoadTempFile ("config.cfg", &source);
		if (!text || source != FS_GetGamedirPathID ())
			return;
		if (M_BundledProfile (text) && !FS_UserdirHasFile (fs_gamedir_nopath, "config.cfg"))
		{
			if (config)
				M_ApplyDefaults (false);
		}
		else if (!config)
		{
			qboolean music = false;

			text = M_FilterBindings (text, SAVED_PROFILE, &music);
			/* The file still holds its pre-migration values. Run the same
			 * version check as exec config.cfg, not the version left in
			 * memory by its first pass. Don't migrate a Music Type set
			 * solely by autoexec.cfg. Insert in reverse execution order. */
			music = music && Cmd_Exists ("bgm_cfgmigrate");
			if (music)
				Cbuf_InsertText ("bgm_cfgmigrate\n");
			M_InsertBindings (text);
			if (music)
				Cbuf_InsertText ("bgm_cfgversion 0\n");
		}
		return;
	}
	if (!strcmp (stage, "prepare") || !strcmp (stage, "inherited"))
	{
		unsigned int source;

		if (!FS_FileExists ("default.cfg", &source))
			return;
		if (source != 1U && source != FS_GetPortalsPathID ())
		{
			/* A mod's script runs normally, not through the menu reset
			 * filter. Never clear what it set when it finishes. */
			if (!strcmp (stage, "prepare"))
			{
				Key_ResetBindings ();
				M_ResetSettings ();
				if (q_strcasecmp (cl_keylayout.string, "classic"))
					Cbuf_InsertText ("defaultcontrols\n");
			}
			return;
		}
		if (!strcmp (stage, "prepare"))
			return;
		if ((source == 1U && FS_UserdirHasFile ("data1", "default.cfg")) ||
		    (source == FS_GetPortalsPathID () && FS_UserdirHasFile ("portals", "default.cfg")))
			return;
	}
	if (!strcmp (stage, "retail") || !strcmp (stage, "inherited"))
	{
		M_ApplyDefaults (false);
		return;
	}
	if (!strcmp (stage, "modern") || !strcmp (stage, "classic"))
	{
		unsigned int source;
		qboolean modern = !strcmp (stage, "modern");
		qboolean base;
		char *text = (char *) FS_LoadTempFile ("default.cfg", &source);

		if (!text)
		{
			Con_Printf ("No default.cfg; keeping current key bindings.\n");
			return;
		}
		base = source == 1U || source == FS_GetPortalsPathID ();
		Cvar_Set ("cl_keylayout", modern ? "modern" : "classic");
		Key_ResetBindings ();
		if (modern && base)
			Cbuf_InsertText ("defaultcontrols\n");
		M_InsertBindings (M_FilterBindings (text, RESET_BINDS, NULL));
		if (modern && !base)
			Cbuf_InsertText ("defaultcontrols\n");
		return;
	}

	/* Remove retail duplicates that crowd the current keys off the row. */
	Key_SetBinding (',', NULL);
	Key_SetBinding ('.', NULL);
	Key_SetBinding ('/', NULL);
	if (profile != KB_SOT)
		Key_SetBinding (K_MOUSE2, "+jump");
	else
	{
		Key_SetBinding ('5', NULL);
		Key_SetBinding (K_GP_X, "impulse 5");
		Key_SetBinding (K_GP_Y, "invuse");
		Key_SetBinding (K_GP_LTRIGGER, "+impulseuse");
		Key_SetBinding (K_GP_DPAD_UP, "+showmap");
		Key_SetBinding (K_GP_DPAD_DOWN, "impulse 22");
	}
	if (profile == KB_QUAKE)
	{
		Key_SetBinding (K_ENTER, NULL);
		Key_SetBinding ('[', NULL);
		Key_SetBinding (']', NULL);
		Key_SetBinding ('\\', NULL);
		Key_SetBinding ('q', "impulse 12");
		Key_SetBinding ('e', "impulse 10");
		Key_SetBinding (K_MOUSE3, NULL);
		Key_SetBinding (K_GP_B, "+movedown");
		Key_SetBinding (K_GP_X, "+showinfo");
		Key_SetBinding (K_GP_LTHUMB, "+speed");
		Key_SetBinding (K_GP_DPAD_LEFT, "impulse 12");
		Key_SetBinding (K_GP_DPAD_RIGHT, "impulse 10");
	}
	for (i = 0; i < NUM_CONTROLS; i++)
		if ((controls[i].profiles & profile) && controls[i].key)
			Key_SetBinding (controls[i].key, controls[i].command);
}

/* Mod-supplied rows, parsed from the gamedir's bindlist.lst. Caps are hard:
 * a malformed or hostile file must degrade to "engine binds only", not crash.
 * MAX_BIND_COMMAND is sized so the longest command still fits M_Keybind()'s
 * "bind2 \"KEY\" \"command\"" buffer without truncation. */
#define	MAX_MOD_BINDS		64
#define	MAX_BIND_COMMAND	48
#define	MAX_BIND_LABEL		32

typedef struct
{
	char	command[MAX_BIND_COMMAND];
	char	label[MAX_BIND_LABEL];
} modbind_t;

static modbind_t	modbinds[MAX_MOD_BINDS];

/* The list the menu actually renders: engine rows, then mod rows. Entries
 * point either at literals or into modbinds. */
static const char	*keys_bindlist[NUM_CONTROLS + NUM_ARTIFACTS + MAX_MOD_BINDS][2];
static int		keys_numcommands;

#define KEYS_SIZE 14

/* Bind-conflict report (uhexen2-yae).  Binding a key that another action
 * already owns silently takes it away -- the old owner's row just reverts to
 * "???", and if it is on another page of this scrolling list, or bound to
 * something with no row at all (a console command, a default from
 * default.cfg), nothing on screen says the key moved.  Players discover it
 * mid-game.  Record what was displaced and say so under the list. */
static char		keys_conflict_msg[64];
static double		keys_conflict_time;
#define KEYS_CONFLICT_SECONDS	4.0

static int		keys_cursor;
static int		keys_top = 0;
static qboolean		keys_tap = false;	// TAB toggles tap binding mode

/*
================
M_BindCommandIsUsable

Would this bindlist.lst row actually DO anything in this engine?

A .lst is written for whatever engine the modder had, and the format is shared
with QSS and Keep -- so rows routinely name commands we do not have.  Ironwail
has filtered these since it gained the feature (Quake/menu.c, the +voip case in
Mjolnir's bindlist.lst) and we did not port that half with uhexen2-7aok, so
until now such a row appeared in Key Setup as an ordinary, bindable line that
silently bound a key to nothing.  uhexen2-a5nn.22.

Only the FIRST token is tested, which is what makes "impulse 23" work: the
command is `impulse` and the rest is its argument.

CVARS COUNT, where upstream tests only commands and aliases.  Typing a cvar
name at the console is a legitimate thing to bind -- it prints or sets it --
so treating `viewsize` as unusable would drop a row that works.  Erring toward
keeping a row is the right direction here: a kept row that does nothing is a
cosmetic wart, a dropped row is mod content the player cannot rebind.
================
*/
static qboolean M_BindCommandIsUsable (const char *cmd)
{
	const char	*data;

	data = COM_Parse (cmd);
	(void) data;	/* COM_Parse reports emptiness through com_token, not its return */
	if (!com_token[0])
		return false;

	/* NO DEPRECATED-NAME LIST, though upstream has one.  Its entries are
	 * `+klook` and `+mlook`, deprecated because IRONWAIL REMOVED THEM; this
	 * engine still registers both (cl_buttons.rs) and menu.c issues `+mlook`
	 * itself, so copying that list would drop two rows that work.  The
	 * existence test below is the whole filter, and it gets those right by
	 * construction -- which is the argument for testing what the engine has
	 * rather than transcribing what upstream lacks. */
	return Cmd_Exists (com_token) || Cmd_AliasExists (com_token) ||
	       Cvar_FindVar (com_token) != NULL;
}

/*
================
M_BuildBindList

Rebuilds the Key Setup rows: the engine defaults, then any extra rows from
the current gamedir's bindlist.lst -- a list of "command" "label" pairs, as
used by QSS and Keep.

Ported from Ironwail 096c3d952, which deliberately differs from QSS here:
the mod's rows are MERGED after the engine's rather than replacing them, so
a mod that lists three of its own commands doesn't lose the movement rows.

Rows naming something this engine cannot run are dropped -- see
M_BindCommandIsUsable, the half of upstream's handling uhexen2-7aok missed.

Also called on a gamedir switch, so a previous mod's rows can't survive into
the next one even if the Key Setup menu is on screen at the time.
================
*/
void M_BuildBindList (void)
{
	const char	*data;
	size_t		i;
	int		n, profile = M_ControlProfile ();

	keys_numcommands = 0;
	for (i = 0; i < NUM_CONTROLS; i++)
	{
		if (!(controls[i].profiles & profile))
			continue;
		keys_bindlist[keys_numcommands][0] = controls[i].command;
		keys_bindlist[keys_numcommands++][1] = controls[i].label;
	}
	if (profile & KB_H2)
		for (i = 0; i < NUM_ARTIFACTS; i++)
		{
			keys_bindlist[keys_numcommands][0] = artifacts[i][0];
			keys_bindlist[keys_numcommands++][1] = artifacts[i][1];
		}

	memset (modbinds, 0, sizeof(modbinds));

	/* temp hunk: resolves out of the gamedir and out of PAKs, and is
	 * reclaimed on its own, so repeated rebuilds cost nothing */
	data = (const char *) FS_LoadTempFile ("bindlist.lst", NULL);

	for (n = 0; data && n < MAX_MOD_BINDS; )
	{
		data = COM_Parse (data);
		if (!data)
			break;			/* end of file */
		q_strlcpy (modbinds[n].command, com_token, sizeof(modbinds[n].command));

		data = COM_Parse (data);
		if (!data)
			break;			/* odd token count: drop the dangling command */
		q_strlcpy (modbinds[n].label, com_token, sizeof(modbinds[n].label));

		if (!modbinds[n].command[0] || !modbinds[n].label[0])
			continue;		/* empty quoted token: skip the pair, reuse the slot */

		if (!M_BindCommandIsUsable (modbinds[n].command))
		{
			/* Named so the modder can find it: this is the only signal
			 * that a row they wrote is not showing up.  Upstream prints
			 * the same thing at the same verbosity. */
			Con_DPrintf ("Skipping unsupported key binding: \"%s\" \"%s\"\n",
				     modbinds[n].command, modbinds[n].label);
			continue;		/* nothing here would run it; reuse the slot */
		}

		for (i = 0; i < (size_t) keys_numcommands; i++)
			if (!q_strcasecmp (keys_bindlist[i][0], modbinds[n].command))
				break;
		if (i == (size_t) keys_numcommands)
			keys_numcommands++;
		keys_bindlist[i][0] = modbinds[n].command;
		keys_bindlist[i][1] = modbinds[n].label;
		n++;
	}

	if (keys_cursor >= keys_numcommands)
		keys_cursor = keys_numcommands - 1;
	if (keys_cursor < 0)
		keys_cursor = 0;
	if (keys_top > keys_numcommands - KEYS_SIZE)
		keys_top = keys_numcommands - KEYS_SIZE;
	if (keys_top < 0)
		keys_top = 0;
}

static void M_Menu_Keys_f (void)
{
	M_BuildBindList ();
	keys_tap = false;
	Key_SetDest (key_menu);
	m_state = m_keys;
	m_entersound = true;
}


static void M_FindKeysForCommand (const char *command, int *twokeys)
{
	int		count;
	int		j;
	int		l,l2;
	char	*b;

	twokeys[0] = twokeys[1] = -1;
	l = strlen(command);
	count = 0;

	for (j = 0; j < MAX_KEYS; j++)
	{
		b = keybindings[j];
		if (!b)
			continue;
		if (!strncmp (b, command, l))
		{
			l2 = strlen(b);
			if (l == l2)
			{
				twokeys[count] = j;
				count++;
				if (count == 2)
					break;
			}
		}
	}
}

static void M_UnbindCommand (const char *command)
{
	int		j;
	char	*b;

	for (j = 0; j < MAX_KEYS; j++)
	{
		b = keybindings[j];
		if (!b)
			continue;
		if (!strcmp (b, command))
			Key_SetBinding (j, NULL);
	}
}

static void M_FindDoubleKeysForCommand (const char *command, int *twokeys)
{
	int		count;
	int		j;
	int		l, l2;
	char	*b;

	twokeys[0] = twokeys[1] = -1;
	l = strlen(command);
	count = 0;

	for (j = 0; j < MAX_KEYS; j++)
	{
		b = doublebindings[j];
		if (!b)
			continue;
		if (!strncmp (b, command, l))
		{
			l2 = strlen(b);
			if (l == l2)
			{
				twokeys[count] = j;
				count++;
				if (count == 2)
					break;
			}
		}
	}
}

static void M_UnbindDoubleCommand (const char *command)
{
	int		j;
	char	*b;
	char	cmd[80];

	for (j = 0; j < MAX_KEYS; j++)
	{
		b = doublebindings[j];
		if (!b)
			continue;
		if (!strcmp (b, command))
		{
			q_snprintf (cmd, sizeof(cmd), "unbind2 \"%s\"\n", Key_KeynumToString(j));
			Cbuf_InsertText (cmd);
		}
	}
}


/*
================
M_Keys_FitLabel

The label column runs from x=16 to the cursor at x=130, which is fourteen 8px
characters.  Every engine label was written to fit; a mod's bindlist.lst label
need not be, and the storage cap is 32 on purpose (uhexen2-7aok kept the modder's
whole string rather than silently shortening it at parse time).  So the shortening
happens here, at the draw, where it costs nothing but the pixels it saves: a long
label ends in "..." instead of running through the key names.  uhexen2-tgr7.
================
*/
#define	KEYS_LABEL_COLS		14

static const char *M_Keys_FitLabel (const char *label)
{
	static char	fitted[KEYS_LABEL_COLS + 1];

	if (strlen(label) <= KEYS_LABEL_COLS)
		return label;

	q_strlcpy (fitted, label, KEYS_LABEL_COLS - 3 + 1);
	q_strlcat (fitted, "...", sizeof(fitted));
	return fitted;
}

static menu_scrollbar_t	keys_sb;
static int		keys_grab_offset;

static void M_Keys_ScrollTo (int top)
{
	keys_top = MenuScrollbar_ClampTop (top, keys_numcommands, KEYS_SIZE);
	if (keys_cursor < keys_top)
		keys_cursor = keys_top;
	else if (keys_cursor >= keys_top + KEYS_SIZE)
		keys_cursor = keys_top + KEYS_SIZE - 1;
	if (keys_cursor >= keys_numcommands && keys_numcommands > 0)
		keys_cursor = keys_numcommands - 1;
}

static qboolean M_Keys_MousePress (void)
{
	int	vx = M_PointerCanvasX ();
	int	vy = M_PointerCanvasY ();
	int	shown = keys_numcommands - keys_top;
	int	hit, row;

	if (shown > KEYS_SIZE)
		shown = KEYS_SIZE;
	if (vx >= 308 - 4 && vx < 308 + 8 + 4)
	{
		hit = MenuScrollbar_HitTest (&keys_sb, vy);
		if (hit != MENU_SCROLLBAR_MISS)
		{
			if (hit == MENU_SCROLLBAR_THUMB)
			{
				m_grab = MGRAB_SCROLLBAR;
				m_grab_state = m_keys;
				keys_grab_offset = vy - keys_sb.thumb_y;
				return true;
			}
			S_LocalSound ("raven/menu1.wav");
			M_Keys_ScrollTo (MenuScrollbar_PageTop (&keys_sb, keys_top, hit));
			return true;
		}
	}
	if (!MenuPointer_OnCanvas (vx) || vy < 80)
		return true;
	row = (vy - 80) / 8;
	if (row < 0 || row >= shown)
		return true;
	keys_cursor = keys_top + row;
	return false;
}

static void M_Keys_DragScrollbar (void)
{
	int	top = MenuScrollbar_DragTop (&keys_sb, keys_top, M_PointerCanvasY (),
					     keys_grab_offset);

	if (top != keys_top)
	{
		M_Keys_ScrollTo (top);
		M_MouseSound ("raven/menu1.wav");
	}
}

static void M_Keys_Draw (void)
{
	int		i, x, y, shown;
	int		keys[2];
	const char	*name;

	ScrollTitle("gfx/menu/title6.lmp");

	shown = keys_numcommands - keys_top;
	if (shown > KEYS_SIZE)
		shown = KEYS_SIZE;
	if (shown < 0)
		shown = 0;

	/* Mouse hover before draw so cursor matches pointer within one frame. */
	if (!(Key_GetDest() & key_bindbit) && shown > 0)
	{
		int h = M_MouseToMenuItem(menu_mouse_y, 80, 8, shown);
		if (h >= 0)
			keys_cursor = keys_top + h;
	}

	/* Mode indicator */
	if (keys_tap)
		M_Print (96, 56, "TAP  (TAB: normal)");
	else
		M_Print (92, 56, "NORMAL  (TAB: tap)");

	if (keys_top)
		M_DrawCharacter (6, 80, 128);
	if (keys_top + KEYS_SIZE < keys_numcommands)
		M_DrawCharacter (6, 80 + ((KEYS_SIZE-1)*8), 129);

	/* Proportional scrollbar on right edge */
	if (MenuScrollbar_Layout (&keys_sb, 80, KEYS_SIZE * 8, keys_top, keys_numcommands, KEYS_SIZE))
	{
		int j;
		for (j = 0; j < keys_sb.track_h; j += 8)
		{
			int cy = keys_sb.track_y + j;
			if (MenuScrollbar_CellIsThumb (&keys_sb, cy))
				M_DrawCharacter (308, cy, 11);	/* solid block */
			else
				M_DrawCharacter (308, cy, '-');	/* track dash */
		}
	}

// search for known bindings
	for (i = 0; i < KEYS_SIZE; i++)
	{
		if (i + keys_top >= keys_numcommands)
			break;		/* count is now runtime, so it may fall short of a full page */

		y = 80 + 8*i;

		M_Print (16, y, M_Keys_FitLabel (keys_bindlist[i+keys_top][1]));

		if (keys_tap)
			M_FindDoubleKeysForCommand (keys_bindlist[i+keys_top][0], keys);
		else
			M_FindKeysForCommand (keys_bindlist[i+keys_top][0], keys);

		if (keys[0] == -1)
		{
			/* While grabbing a key for this row, preview that holding the
			 * gamepad alt-modifier will bind the second (ALT) layer. */
			if ((Key_GetDest() & key_bindbit) && (i + keys_top) == keys_cursor &&
			    Key_GetGamepadAltModifierState())
				M_Print (140, y, "Alt-???");
			else
				M_Print (140, y, "???");
		}
		else
		{
			name = Key_KeynumToDisplayString (keys[0]);
			M_Print (140, y, name);
			x = strlen(name) * 8;
			if (keys[1] != -1)
			{
				M_Print (140 + x + 8, y, "or");
				M_Print (140 + x + 32, y, Key_KeynumToDisplayString (keys[1]));
			}
		}
	}

	if (Key_GetDest() & key_bindbit)
	{
		if (Key_GetGamepadAltModifierState())
			M_Print (12, 64, "Press a gamepad button for the ALT layer");
		else if (keys_tap)
			M_Print (12, 64, "Press a key or button for TAP action");
		else
			M_Print (12, 64, "Press a key or button for this action");
		M_DrawCharacter (130, 80 + (keys_cursor-keys_top)*8, '=');
	}
	else
	{
		/* Conflict notice takes over the instruction line for a few seconds
		 * after a bind that displaced another action.  On the instruction
		 * line because that is where this menu already talks to the user,
		 * and white rather than the menu's gold so it reads as a
		 * notification and not another row.
		 * Timed out rather than sticky: it describes an edit that already
		 * happened, and would go stale at the next rebind.  uhexen2-yae. */
		if (keys_conflict_msg[0] &&
		    realtime - keys_conflict_time < KEYS_CONFLICT_SECONDS)
		{
			int len = (int) strlen (keys_conflict_msg);
			M_PrintWhite ((320 - len*8) / 2, 64, keys_conflict_msg);
		}
		else
			M_Print (18, 64, "Enter to change, backspace to clear");

		M_DrawCharacter (130, 80 + (keys_cursor-keys_top)*8, 12+((int)(realtime*4)&1));
	}
}


static void M_Keys_Key (int k)
{
	int		keys[2];

	switch (k)
	{
	case K_ESCAPE:
		M_Menu_Options_f ();
		break;

	case K_LEFTARROW:
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		keys_cursor--;
		if (keys_cursor < 0)
			keys_cursor = keys_numcommands-1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("raven/menu1.wav");
		keys_cursor++;
		if (keys_cursor >= keys_numcommands)
			keys_cursor = 0;
		break;

	case K_TAB:		// toggle normal / double-tap mode
		keys_tap = !keys_tap;
		S_LocalSound ("raven/menu1.wav");
		break;

	case K_ENTER:		// go into bind mode
		if (keys_tap)
			M_FindDoubleKeysForCommand (keys_bindlist[keys_cursor][0], keys);
		else
			M_FindKeysForCommand (keys_bindlist[keys_cursor][0], keys);
		S_LocalSound ("raven/menu2.wav");
		if (keys[1] != -1)
		{
			if (keys_tap)
				M_UnbindDoubleCommand (keys_bindlist[keys_cursor][0]);
			else
				M_UnbindCommand (keys_bindlist[keys_cursor][0]);
		}
		Key_SetDest (key_menubind);
		break;

	case K_BACKSPACE:	// delete bindings
	case K_DEL:		// delete bindings
		S_LocalSound ("raven/menu2.wav");
		if (keys_tap)
			M_UnbindDoubleCommand (keys_bindlist[keys_cursor][0]);
		else
			M_UnbindCommand (keys_bindlist[keys_cursor][0]);
		break;

	default:
		/* Type-to-search: jump to next binding matching typed char */
		if (k >= 32 && k < 128 && !(Key_GetDest() & key_bindbit))
		{
			int j, start = keys_cursor + 1;
			char ch = (k >= 'A' && k <= 'Z') ? k + 32 : k;
			for (j = 0; j < keys_numcommands; j++)
			{
				int idx = (start + j) % keys_numcommands;
				const char *name = keys_bindlist[idx][1];
				int n;
				for (n = 0; name[n]; n++)
				{
					char c = name[n];
					if (c >= 'A' && c <= 'Z') c += 32;
					if (c == ch) { keys_cursor = idx; goto found; }
				}
			}
		found: ;
		}
		break;
	}

	if (keys_cursor < keys_top)
		keys_top = keys_cursor;
	else if (keys_cursor >= keys_top+KEYS_SIZE)
		keys_top = keys_cursor - KEYS_SIZE + 1;
}

//=============================================================================
/* VIDEO MENU */

static void M_Menu_Video_f (void)
{
	/* redirect to combined Display menu */
	M_Menu_Display_f ();
}


static void M_Video_Draw (void)
{
	(*vid_menudrawfn) ();
}


static void M_Video_Key (int key)
{
	(*vid_menukeyfn) (key);
}

//=============================================================================
/* MODS MENU */
#include "mod_package.h"

#define	MODS_MAX		256
#define	MODS_LIST_TOP		76
#define	MODS_LIST_X		64
#define	MODS_CURSOR_X		56
#define	MODS_NOTE_X		48
#define	MODS_SCROLLBAR_X	252
#define	MODS_FOOTER_RESERVE	48	/* dependency, actions, search and spacing */

/* Status tags ("<-", "[HW]") are right-aligned to end here, which keeps them
 * clear of the scrollbar at MODS_SCROLLBAR_X.  Labels get everything to the
 * left of the widest tag, so the two can never collide. */
#define	MODS_TAG_RIGHT		248
#define	MODS_LABEL_MAX		19	/* characters, from MODS_LIST_X to 216 */

typedef enum
{
	MOD_BASE = 0,	/* data1 */
	MOD_PORTALS,	/* portals */
	MOD_QUAKE,	/* the Quake heading: opens the mode list (#1176) */
	MOD_CUSTOM
} modkind_t;

typedef struct
{
	char		dir[MAX_QPATH];		/* what `game' takes */
	char		label[MAX_QPATH];	/* display name; falls back to dir */
	modkind_t	kind;
	qboolean	installed;		/* false only for a missing portals row */
	qboolean	hexenworld;		/* hwprogs.dat gamecode: not playable here */
	mod_dependency_t dependency;
} modentry_t;

static modentry_t	mods_list[MODS_MAX];
static int	mods_count;

/* Indices into mods_list that pass the search filter.  The cursor and the
 * scroll offset index THIS, never mods_list.  That distinction is the whole
 * safety story for filtering: the old code compared mods_cursor against
 * MODS_FIXED_PORTALS and friends as raw list positions, and every one of those
 * comparisons goes wrong the moment a filter hides a row above it.  Entry kind
 * is carried per-entry instead, so nothing here depends on a row number.
 * Same bug shape as uhexen2-8uc1 (Graphics submenu drew the cursor at the
 * compacted row while hit-testing the raw enum index). */
static int	mods_view[MODS_MAX];
static int	mods_view_count;
static int	mods_cursor;		/* index into mods_view */
static int	mods_top;		/* first visible view row — scroll offset */

static qboolean	mods_portals_toggle;	/* "with Portals" for custom mods */
static qboolean	mods_have_portals;
static qboolean	mods_truncated;		/* scan ran out of MODS_MAX slots */

/* Indices into the sorted catalog, never into the filtered view. The last
 * package is the highest priority and owns the game's config and saves. */
static int mods_stack[FS_GAME_MAXDIRS], mods_depth;
static qboolean mods_editing;
static const char *mods_error;

/* The campaign rows share data1/config.cfg, but not the same set of
 * files. Keep each edit local until Enter, never in the outgoing mod. */
static qboolean mods_loose[2], mods_picked[2];
static int mods_gamecode[2];

static int M_Mods_CampaignPreference (void)
{
	int raw = (int)Cvar_VariableValue ("sv_gamecode");
	unsigned int id = FS_GetGamedirPathID ();
	char path[MAX_OSPATH], line[CMD_LINE_SIZE];
	int base, err;
	FILE *f;

	/* Switching from a campaign will save the live value. From a mod
	 * preview the archived value, without executing the player's cfg. */
	if (id == 1U || id == FS_GetPortalsPathID ())
		return raw;
	for (base = FS_USERBASE; base >= FS_BASEDIR; base--)
	{
		FS_MakePath_BUF (base, &err, path, sizeof(path), "data1/config.cfg");
		if (err || !(f = Sys_fopen (path, "rt")))
			continue;
		while (fgets (line, sizeof(line), f))
		{
			const char *value = COM_Parse (line);
			if (value && !q_strcasecmp (com_token, "sv_gamecode") && COM_Parse (value))
				raw = atoi (com_token);
		}
		fclose (f);
		break;
	}
	return raw;
}

static void M_Mods_InitGamecode (int raw)
{
	int i;
	for (i = MOD_BASE; i <= MOD_PORTALS; i++)
	{
		mods_gamecode[i] = PR_GamecodeShown (raw, &mods_loose[i]);
		mods_picked[i] = false;
	}
}

static qboolean M_Mods_GamecodeChoice (modkind_t kind)
{
	return !mods_editing && (kind == MOD_BASE || kind == MOD_PORTALS) &&
	       PR_GamecodeHasChoice (&mods_loose[kind]);
}

static void M_Mods_RotateGamecode (modkind_t kind, int dir)
{
	mods_gamecode[kind] = PR_GamecodeStep (mods_gamecode[kind], dir, &mods_loose[kind]);
	mods_picked[kind] = true;
}

static void M_Mods_ApplyGamecode (const modentry_t *e, char command[CMD_LINE_SIZE])
{
	if (mods_editing || (e->kind != MOD_BASE && e->kind != MOD_PORTALS) || !mods_picked[e->kind])
		return;
	if (command[0])
		q_snprintf (command, CMD_LINE_SIZE, "game %s -gamecode %d\n", e->dir, mods_gamecode[e->kind]);
	else
		Cvar_SetValue ("sv_gamecode", mods_gamecode[e->kind]);
}

static int M_Mods_Position (int index)
{
	int i;
	for (i = 0; i < mods_depth; i++)
		if (mods_stack[i] == index)
			return i + 1;
	return 0;
}

static void M_Mods_Toggle (int index)
{
	int pos = M_Mods_Position (index);
	if (pos)
	{
		memmove (&mods_stack[pos-1], &mods_stack[pos],
			 (mods_depth - pos) * sizeof(mods_stack[0]));
		mods_depth--;
	}
	else if (mods_depth < FS_GAME_MAXDIRS)
		mods_stack[mods_depth++] = index;
	else
	{
		mods_error = "Too many packages";
		return;
	}
	mods_editing = true;
}

/* Resolve the entire selection before queuing anything. No partial mount
 * on conflict, overflow or an argument the game command would reinterpret. */
static const char *M_Mods_Resolve (char command[CMD_LINE_SIZE], int single)
{
	int i, count = mods_editing ? mods_depth : 1;
	qboolean required = false, forbidden = false, with_portals;
	char mounted[FS_GAMENAMES_LEN];

	q_strlcpy (command, count ? "game" : "game data1", CMD_LINE_SIZE);
	for (i = 0; i < count; i++)
	{
		const modentry_t *e = &mods_list[mods_editing ? mods_stack[i] : single];
		const char *dir = e->dir;
		if (e->kind == MOD_CUSTOM)
		{
			if (e->dependency == MOD_DEP_INVALID || e->hexenworld)
				return "Invalid package";
			if (e->dependency == MOD_DEP_REQUIRED)
				required = true;
			if (e->dependency == MOD_DEP_FORBIDDEN)
				forbidden = true;
		}
		if (*dir == '-' || strpbrk(dir, "\";\r\n:\\/") || strstr(dir, "..") ||
		    (i && strspn(dir, "0123456789") == strlen(dir)))
			return "Unsupported folder name";
		if (q_strlcat(command, " \"", CMD_LINE_SIZE) >= CMD_LINE_SIZE ||
		    q_strlcat(command, dir, CMD_LINE_SIZE) >= CMD_LINE_SIZE ||
		    q_strlcat(command, "\"", CMD_LINE_SIZE) >= CMD_LINE_SIZE)
			return "Package list too long";
	}
	if (required && forbidden)
		return "Conflicting Portals requirements";
	if (required && !mods_have_portals)
		return "Needs Portal of Praevus data";
	with_portals = required || (!forbidden && mods_portals_toggle &&
			(mods_editing ? count > 0 : mods_list[single].kind == MOD_CUSTOM));
	if (count + with_portals > FS_GAME_MAXDIRS)
		return "Too many packages with Portals";
	if (q_strlcat(command, with_portals ? " -portals\n" : "\n", CMD_LINE_SIZE) >= CMD_LINE_SIZE)
		return "Package list too long";

	/* A no-op game command leaves the disconnected client at the console.
	 * Compare the full mount order, not just the top mod's active marker. */
	FS_GameNames (mounted);
	if (!mods_editing && mods_list[single].kind == MOD_BASE)
		count = 0;
	for (i = count - 1; i >= 0 || (i == -1 && with_portals); i--)
	{
		const char *dir = i < 0 ? "portals" :
			mods_list[mods_editing ? mods_stack[i] : single].dir;
		char *sep = strrchr (mounted, ';');
		if (!sep || q_strcasecmp (sep + 1, dir))
			return NULL;
		*sep = '\0';
	}
	if (!q_strcasecmp (mounted, "data1"))
		command[0] = '\0';
	return NULL;
}

/* Display names for the hexenworld.org add-on corpus, transcribed from that
 * archive's readme -- see docs/MODS_CORPUS.md, which is the authority for this
 * table.  The corpus is ~40 mods whose directory names ("rvnlrd", "sprgnth",
 * "fo4d", "tt") tell a player nothing, which is the whole reason this exists.
 * A mod that is not listed here still works: the lookup falls back to the
 * directory name, and a modinfo.txt in the mod overrides both. */
typedef struct
{
	const char	*dir;
	const char	*title;
} modname_t;

static const modname_t mods_known[] =
{
	{ "acorn",	"Magic Acorn" },
	{ "ahumado",	"Ahumado's Skull" },
	{ "apocbot",	"Apocalypse Bots" },
	{ "bigspdrs",	"Spiders!" },
	{ "black",	"Black Plague" },
	{ "bodies",	"Bodies" },
	{ "db",		"DungeonBreak" },
	{ "eyeofra",	"The Eye of Ra" },
	{ "ffmus",	"Final Fantasy Music" },
	{ "fo4d",	"Fortress of Four Doors" },
	{ "h2ctf",	"HexDev Hexen II CTF" },
	{ "hcbots",	"CronosBot" },
	{ "hexarena",	"HexArena" },
	{ "hwctf",	"HexenWorld CTF" },
	{ "hwcycle",	"Map cycling for HW" },
	{ "leech",	"Weapon Leech" },
	{ "lightng",	"Lightning Sorcery" },
	{ "mpbyrino",	"Mission Pack by Rino" },
	{ "mpbyrino2",	"Mission Pack by Rino 2" },
	{ "ndm",	"DM pak for Hexen II" },
	{ "orbmeek",	"The Orb of the Meek" },
	{ "ovinoimp",	"Ovinomancer Imp" },
	{ "peanut",	"Project Peanut" },
	{ "q2sounds",	"Quake 2 Sound Pack" },
	{ "quake",	"Quake Sounds & Weapons" },
	{ "qweapons",	"Quake Weapons" },
	{ "raven",	"Ravenhurst" },
	{ "redmed",	"Red Medusa" },
	{ "rk",		"Rival Kingdoms" },
	{ "rvnlrd",	"RavenLord" },
	{ "siege",	"Siege" },
	{ "speeed",	"Speeeed's Imagination" },
	{ "spiders",	"Arachnophobia" },
	{ "spike",	"Deadly Sheep" },
	{ "sprgnth",	"Super Gauntlets" },
	{ "SuperNecro",	"SuperNecro" },
	{ "thebarongastonehousebyrino",	"The Baron Gastone House" },
	{ "tt",		"The Tyrant's Tome" },
	{ "xability",	"Extra Abilities" }
};

static const char *M_Mods_KnownTitle (const char *dir)
{
	size_t	i;

	for (i = 0; i < sizeof(mods_known) / sizeof(mods_known[0]); i++)
	{
		if (!q_strcasecmp(dir, mods_known[i].dir))
			return mods_known[i].title;
	}
	return NULL;
}

/*
Read a display name out of <basedir>/<dir>/modinfo.txt: the first line that is
not blank and not a # or ; comment.  Deliberately plain stdio -- at scan time
the mod is not on the searchpath, and mounting every candidate just to read a
title would be far more work than the menu is worth.  Returns false and leaves
`out' untouched when there is nothing usable to read.
*/
static qboolean M_Mods_ReadModinfo (const char *basedir, const char *dir,
				    char *out, size_t outsize)
{
	char	path[MAX_OSPATH];
	char	line[256];
	char	*p, *end;
	FILE	*f;

	q_snprintf (path, sizeof(path), "%s/%s/modinfo.txt", basedir, dir);
	f = Sys_fopen (path, "rt");
	if (!f)
		return false;

	while (fgets(line, sizeof(line), f))
	{
		p = line;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == 0 || *p == '\n' || *p == '\r' || *p == '#' || *p == ';')
			continue;

		end = p + strlen(p);
		while (end > p && (end[-1] == '\n' || end[-1] == '\r' ||
				   end[-1] == ' '  || end[-1] == '\t'))
			*--end = 0;
		if (end == p)
			continue;

		q_strlcpy (out, p, outsize);
		fclose (f);
		return true;
	}

	fclose (f);
	return false;
}

/*
A mod carrying hwprogs.dat and no progs.dat is HexenWorld gamecode.  It still
satisfies FS_IsGamedir (it has paks, or a pk3), so it lists here -- but the
Hexen II client cannot run it, and offering it would just hand the player a
broken switch.  The corpus has at least three (hwctf, hwcycle, siege).

Loose files only: catching an hwprogs.dat packed inside a .pak would mean
opening every candidate archive during a menu scan.  A mod that hides its
gamecode that way is listed as playable and fails at launch, which is exactly
what happens today.
*/
static qboolean M_Mods_IsHexenWorld (const char *basedir, const char *dir)
{
	char	path[MAX_OSPATH];

	q_snprintf (path, sizeof(path), "%s/%s/progs.dat", basedir, dir);
	if (Sys_FileType(path) == FS_ENT_FILE)
		return false;

	q_snprintf (path, sizeof(path), "%s/%s/hwprogs.dat", basedir, dir);
	return (Sys_FileType(path) == FS_ENT_FILE);
}

/* Visible rows fit between MODS_LIST_TOP and (200 - MODS_FOOTER_RESERVE) on the
 * 320x200 menu canvas. When the separator is drawn (between fixed and custom
 * entries) it eats one extra row, so reserve one slot. */
static int M_Mods_VisibleRows (void)
{
	int avail = 200 - MODS_LIST_TOP - MODS_FOOTER_RESERVE;
	int rows = avail / 8 - 1;	/* minus 1 for potential separator */
	if (rows < 4) rows = 4;
	return rows;
}

static int mods_sortcmp (const void *a, const void *b)
{
	const modentry_t *ea = (const modentry_t *)a;
	const modentry_t *eb = (const modentry_t *)b;

	return q_strcasecmp (ea->dir, eb->dir);
}

/* Fixed entries at top of mods list */
#define MODS_FIXED_COUNT	3	/* base game + portals + Quake */

static void M_Mods_SetEntry (modentry_t *e, const char *basedir,
			     const char *dir, modkind_t kind,
			     const char *forced_label)
{
	const char	*title;
	char		info[MAX_QPATH];

	memset (e, 0, sizeof(*e));
	q_strlcpy (e->dir, dir, sizeof(e->dir));
	e->kind = kind;
	e->installed = true;

	if (forced_label)
	{
		q_strlcpy (e->label, forced_label, sizeof(e->label));
		return;
	}

	title = M_Mods_KnownTitle (dir);
	q_strlcpy (e->label, title ? title : dir, sizeof(e->label));

	/* a mod that describes itself outranks our shipped table */
	if (M_Mods_ReadModinfo (basedir, dir, info, sizeof(info)))
		q_strlcpy (e->label, info, sizeof(e->label));
}

/*
Scan one filesystem root for mod directories and merge what it finds into
mods_list.  Called once for the basedir and again for the userdir, because
FS_AddGameDirectory mounts <basedir>/<dir> AND <userdir>/<dir> for every
gamedir it is handed -- so a mod dropped into ~/.hexen2/<mod> has always been
fully playable and was simply never listed anywhere the player could find it.
uhexen2-3m0h.

Fails loudly on truncation: a silently shortened list reads as "that mod is
not installed", which sends the player looking in the wrong place.
*/
static void M_Mods_ScanRoot (const char *root)
{
	static char	alldirs[MODS_MAX][MAX_QPATH];
	char	path[MAX_OSPATH];
	char	info[MAX_QPATH];
	int	numdirs, i, j;

	numdirs = Sys_ListDirectories (root, alldirs, MODS_MAX);
	if (numdirs >= MODS_MAX)
	{
		mods_truncated = true;
		Con_Printf ("Mods: more than %d game directories in %s, list truncated\n",
			    MODS_MAX, root);
	}

	for (i = 0; i < numdirs; i++)
	{
		if (!q_strcasecmp(alldirs[i], "data1"))
			continue;
		if (!q_strcasecmp(alldirs[i], "portals"))
			continue;
		if (!q_strcasecmp(alldirs[i], "hw"))
			continue;
		/* a Quake mode's saves, and Quake's own id1 beside data1 (its
		 * default place); the Quake row stands for them */
		if (FS_QuakeModeForGame(alldirs[i]) != FS_QUAKE_NONE)
			continue;
		if (!q_strcasecmp(alldirs[i], "id1"))
			continue;
		if (!FS_IsGamedir(root, alldirs[i]))
			continue;
		/* ...and Quake's data under any other name: not a Hexen II mod,
		 * and selecting it would refuse to switch (#1238) */
		if (FS_IsQuakeData(root, alldirs[i]))
		{
			Con_DPrintf ("Mods: %s/%s is Quake's data, for quake_path, not a mod\n",
				     root, alldirs[i]);
			continue;
		}

		for (j = MODS_FIXED_COUNT; j < mods_count; j++)
		{
			if (!q_strcasecmp(mods_list[j].dir, alldirs[i]))
				break;
		}
		if (j < mods_count)
		{
			/* Installed under both roots: one mod, one row.  Both copies
			 * mount, and the userdir's is pushed onto the searchpath after
			 * the basedir's, so the userdir is the copy whose content the
			 * player actually gets -- its modinfo.txt wins the label.  A
			 * loose progs.dat in EITHER root likewise makes the mod
			 * playable by this client, so it clears an [HW] tag the other
			 * root earned; the reverse does not hold, which is why this
			 * probes progs.dat rather than re-running
			 * M_Mods_IsHexenWorld (that would also answer false for a
			 * root holding neither progs.dat nor hwprogs.dat). */
			if (M_Mods_ReadModinfo (root, alldirs[i], info, sizeof(info)))
				q_strlcpy (mods_list[j].label, info, sizeof(mods_list[j].label));
			q_snprintf (path, sizeof(path), "%s/%s/progs.dat", root, alldirs[i]);
			if (Sys_FileType(path) == FS_ENT_FILE)
				mods_list[j].hexenworld = false;
			continue;
		}

		if (mods_count >= MODS_MAX)
		{
			mods_truncated = true;
			Con_Printf ("Mods: more than %d mods installed, list truncated\n",
				    MODS_MAX);
			break;
		}

		M_Mods_SetEntry (&mods_list[mods_count], root, alldirs[i], MOD_CUSTOM, NULL);
		mods_list[mods_count].hexenworld = M_Mods_IsHexenWorld (root, alldirs[i]);
		mods_count++;
	}
}

static void M_ScanMods (void)
{
	const char	*basedir, *userbase;

	/* FS_GetBasedir(), not host_parms->basedir: -basedir moves fs_basedir and
	 * never touches host_parms->basedir, so scanning the latter would list a
	 * different set of mods than the ones Host_Game_f (quakefs.c) and the
	 * `game' tab completer will actually accept.  uhexen2-jk53. */
	basedir = FS_GetBasedir ();
	userbase = FS_GetUserbase ();
	mods_truncated = false;

	mods_have_portals = FS_ProbeCampaigns (mods_loose);
	M_Mods_InitGamecode (M_Mods_CampaignPreference ());

	/* fixed entries — labelled by hand, they are not "mods" the player installed */
	mods_count = 0;
	M_Mods_SetEntry (&mods_list[mods_count], basedir, "data1", MOD_BASE, "Hexen II");
	mods_count++;
	M_Mods_SetEntry (&mods_list[mods_count], basedir, "portals", MOD_PORTALS, "Portal of Praevus");
	mods_list[mods_count].installed = mods_have_portals;
	mods_count++;
	/* Not a gamedir of its own: it opens the Quake modes, each of which is.
	 * Always offered: the screen it opens says where Quake was found, or
	 * how to provide it (#1227: the browser too, from an imported id1). */
	M_Mods_SetEntry (&mods_list[mods_count], basedir, "", MOD_QUAKE, "Quake");
	mods_count++;

	/* Scan for custom mods.  Basedir first, because the merge in
	 * M_Mods_ScanRoot lets the second root override the first's label and that
	 * is the precedence the searchpath itself uses.  The userdir pass is
	 * skipped where the two roots are the same directory, which is every
	 * !DO_USERDIRS platform (Windows, OS/2, Emscripten): there FS_Init points
	 * the userdir at the basedir, and -basedir moves both together. */
	M_Mods_ScanRoot (basedir);
	if (strcmp(basedir, userbase))
		M_Mods_ScanRoot (userbase);


	{
		int i;
		for (i = MODS_FIXED_COUNT; i < mods_count; i++)
			mods_list[i].dependency = M_ModDependency (basedir, userbase, mods_list[i].dir);
	}
	/* sort only the custom mods (after the fixed entries) */
	if (mods_count - MODS_FIXED_COUNT > 1)
		qsort (&mods_list[MODS_FIXED_COUNT], mods_count - MODS_FIXED_COUNT,
		       sizeof(mods_list[0]), mods_sortcmp);
}

static qboolean M_Mods_IsActive (const modentry_t *e)
{
	if (e->kind == MOD_QUAKE)
		return FS_QuakeModeForGame (fs_gamedir_nopath) != FS_QUAKE_NONE;
	return !q_strcasecmp(fs_gamedir_nopath, e->dir);
}

/* Rebuild the filtered view.  Matches the search buffer against both the
 * display name and the directory name, because a player may know a mod as
 * "sprgnth" or as "Super Gauntlets" and both should find it. */
static void M_Mods_BuildView (void)
{
	int	i;

	mods_view_count = 0;
	for (i = 0; i < mods_count; i++)
	{
		if (M_Filter_Active() &&
		    !M_Filter_Matches(mods_list[i].label) &&
		    !M_Filter_Matches(mods_list[i].dir))
			continue;
		mods_view[mods_view_count++] = i;
	}

	if (mods_cursor >= mods_view_count)
		mods_cursor = mods_view_count - 1;
	if (mods_cursor < 0)
		mods_cursor = 0;
}

/* Can this view row be activated?  A missing Portals row and HexenWorld-only
 * mods are drawn (hiding them reads as a bug) but cannot be chosen. */
static qboolean M_Mods_Selectable (int view_idx)
{
	const modentry_t	*e;

	if (view_idx < 0 || view_idx >= mods_view_count)
		return false;
	e = &mods_list[mods_view[view_idx]];
	return e->installed && !e->hexenworld;
}

/* Step the cursor by one row in `dir', skipping what cannot be activated.
 * Bounded by the view size: a filter that matches only unselectable rows must
 * terminate, not spin. */
static void M_Mods_MoveCursor (int dir)
{
	int	i;

	if (mods_view_count <= 0)
		return;

	for (i = 0; i < mods_view_count; i++)
	{
		mods_cursor += dir;
		if (mods_cursor >= mods_view_count)
			mods_cursor = 0;
		else if (mods_cursor < 0)
			mods_cursor = mods_view_count - 1;
		if (M_Mods_Selectable(mods_cursor))
			return;
	}
	/* nothing selectable anywhere: the walk returns the cursor where it began */
}

/* After a jump (paging, Home/End, a filter change) pull the cursor onto the
 * nearest selectable row, trying `prefer' first and then the other way. */
static void M_Mods_SnapSelectable (int prefer)
{
	int	i;

	if (mods_view_count <= 0)
		return;
	if (mods_cursor < 0)
		mods_cursor = 0;
	if (mods_cursor >= mods_view_count)
		mods_cursor = mods_view_count - 1;
	if (M_Mods_Selectable(mods_cursor))
		return;

	for (i = mods_cursor; i >= 0 && i < mods_view_count; i += prefer)
	{
		if (M_Mods_Selectable(i))
		{
			mods_cursor = i;
			return;
		}
	}
	for (i = mods_cursor; i >= 0 && i < mods_view_count; i -= prefer)
	{
		if (M_Mods_Selectable(i))
		{
			mods_cursor = i;
			return;
		}
	}
}

/* Keep mods_cursor within the visible window by adjusting mods_top. */
static void M_Mods_EnsureVisible (void)
{
	int visible = M_Mods_VisibleRows ();
	if (mods_view_count <= visible)
	{
		mods_top = 0;
		return;
	}
	if (mods_cursor < mods_top)
		mods_top = mods_cursor;
	else if (mods_cursor >= mods_top + visible)
		mods_top = mods_cursor - visible + 1;
	if (mods_top < 0)
		mods_top = 0;
	if (mods_top > mods_view_count - visible)
		mods_top = mods_view_count - visible;
}

/* Re-seat the cursor and scroll after the filter changed. */
static void M_Mods_FilterChanged (void)
{
	M_Mods_BuildView ();
	mods_cursor = 0;
	mods_top = 0;
	M_Mods_SnapSelectable (1);
	M_Mods_EnsureVisible ();
}

/* Fit a label into the label column, ellipsising what does not go.  The corpus
 * carries a 27-character directory name (thebarongastonehousebyrino), so this
 * is a real case and not defensive padding.
 *
 * The ellipsis goes in the MIDDLE and the tail is kept.  Cutting the end made
 * "Mission Pack by Rino" and "Mission Pack by Rino 2" (mpbyrino, mpbyrino2)
 * both "Mission Pack By ...": two rows nobody could tell apart, and numbered
 * sequels are most of the long titles that collide.  Keeping the last
 * MODS_LABEL_TAIL characters gives "Mission Pa...y Rino" and
 * "Mission Pa...Rino 2".  GitHub #136. */
#define	MODS_LABEL_TAIL		6
static const char *M_Mods_FitLabel (const char *label)
{
	static char	buf[MODS_LABEL_MAX + 1];
	size_t		len = strlen(label);
	size_t		head = MODS_LABEL_MAX - 3 - MODS_LABEL_TAIL;

	if (len <= MODS_LABEL_MAX)
		return label;

	memcpy (buf, label, head);
	memcpy (buf + head, "...", 3);
	memcpy (buf + head + 3, label + len - MODS_LABEL_TAIL, MODS_LABEL_TAIL);
	buf[MODS_LABEL_MAX] = '\0';
	return buf;
}

/* Right-align a status tag so it ends at MODS_TAG_RIGHT, clear of both the
 * label column and the scrollbar. */
static void M_Mods_DrawTag (int y, const char *tag, qboolean white)
{
	int	x = MODS_TAG_RIGHT - (int)strlen(tag) * 8;

	if (white)
		M_PrintWhite (x, y, tag);
	else
		M_Print (x, y, tag);
}

static void M_Menu_Mods_f (void)
{
	int	i;
	char mounted[FS_GAMENAMES_LEN], *dir, *next;

	Key_SetDest (key_menu);
	m_state = m_mods;
	m_entersound = true;

	/* the search buffer is shared with the other filtered submenus */
	M_Filter_Clear ();

	M_ScanMods ();
	M_Mods_BuildView ();

	/* start on the running mod */
	mods_cursor = 0;
	for (i = 0; i < mods_view_count; i++)
	{
		if (M_Mods_IsActive(&mods_list[mods_view[i]]))
		{
			mods_cursor = i;
			break;
		}
	}
	mods_top = 0;
	M_Mods_SnapSelectable (1);
	M_Mods_EnsureVisible ();

	mods_depth = 0;
	FS_GameNames (mounted);
	for (dir = mounted; dir; dir = next)
	{
		next = strchr (dir, ';');
		if (next)
			*next++ = '\0';
		for (i = MODS_FIXED_COUNT; i < mods_count; i++)
			if (!q_strcasecmp (dir, mods_list[i].dir))
			{
				M_Mods_Toggle (i);
				break;
			}
	}
	mods_editing = false;
	mods_error = NULL;
	mods_portals_toggle = mods_have_portals && (!mods_depth || Game_HasPortals ());
}

/* Does a separator follow view row `i'?  One rule, read by both the layout
 * walk and the draw loop, because a list whose rows are drawn somewhere other
 * than where they are hit-tested is precisely the uhexen2-8uc1 failure. */
static qboolean M_Mods_SeparatorAfter (int i, int last_visible)
{
	return (mods_list[mods_view[i]].kind != MOD_CUSTOM &&
		i + 1 < last_visible &&
		mods_list[mods_view[i + 1]].kind == MOD_CUSTOM);
}

/* Canvas Y of every row in the visible window, in view order from mods_top.
 * Returns how many were laid out.  The separator costs a row's worth of space
 * (4 above the dashes and 4 below), which is why a plain MODS_LIST_TOP + n*8
 * hit test would drift by 8 pixels for every row below the divide. */
static int M_Mods_LayoutRows (int last_visible, int *ys)
{
	int	i, y = MODS_LIST_TOP, n = 0;

	for (i = mods_top; i < last_visible; i++)
	{
		ys[n++] = y;
		y += 8;
		if (M_Mods_SeparatorAfter (i, last_visible))
			y += 8;
	}
	return n;
}

/* Mouse hover: move the cursor to the row under the pointer.
 *
 * Gated on menu_mouse_moved for the same reason M_MouseToMenuItem is -- a
 * stationary pointer that re-pins the cursor every frame makes the arrow keys
 * look dead (uhexen2-u4iz).  Unselectable rows are ignored rather than
 * hovered, matching what M_Mods_MoveCursor does with the arrows: an [HW] mod
 * or an uninstalled Portals row is drawn, but is not a place the cursor rests.
 *
 * Wheel and click need nothing here: M_Keydown already maps K_MWHEELUP/DOWN to
 * the arrows and K_MOUSE1 to Enter, so pointing at a row and clicking
 * activates that row.  The scrollbar is the exception: M_Mods_MousePress
 * claims presses on it before they become Enter, and while its thumb is held
 * this stands down so the drag, not the pointer's row, decides the scroll. */
static void M_Mods_MouseHover (int n, const int *ys)
{
	int	vy, k;

	if (!menu_mouse_moved || m_grab != MGRAB_NONE)
		return;

	vy = M_ScreenYToCanvasY (menu_mouse_y);
	for (k = 0; k < n; k++)
	{
		if (vy >= ys[k] && vy < ys[k] + 8)
		{
			if (M_Mods_Selectable (mods_top + k))
			{
				mods_cursor = mods_top + k;
				M_HoverSound (mods_cursor);
			}
			else
				M_HoverSound (-1);	/* drawn but not a stop */
			return;
		}
	}
	M_HoverSound (-1);
}

/* The scrollbar as it was last drawn.  Presses are hit-tested against this
 * rather than a recomputed layout, because the track height depends on
 * whether the separator is on screen (M_Mods_LayoutRows) -- what can be
 * clicked has to be exactly what the player saw. */
static menu_scrollbar_t	mods_sb;
static int		mods_grab_offset;	/* pointer y - thumb y at the press */

/* Scroll to `top' and pull the cursor into the new window.  Without the pull,
 * M_Mods_EnsureVisible would drag the window straight back to the cursor on
 * the next frame and the scrollbar could never move the list.  The window
 * wins over selectability: if the snap to a selectable row leaves the window
 * (a screenful of [HW] mods), the cursor stays on the window's edge instead,
 * where Enter is a no-op and the arrows walk on to the next real row. */
static void M_Mods_ScrollTo (int top)
{
	int	visible = M_Mods_VisibleRows ();
	int	edge;

	mods_top = MenuScrollbar_ClampTop (top, mods_view_count, visible);
	if (mods_cursor >= mods_top && mods_cursor < mods_top + visible)
		return;

	if (mods_cursor < mods_top)
	{
		edge = mods_top;
		mods_cursor = edge;
		M_Mods_SnapSelectable (1);
	}
	else
	{
		edge = mods_top + visible - 1;
		if (edge >= mods_view_count)
			edge = mods_view_count - 1;
		mods_cursor = edge;
		M_Mods_SnapSelectable (-1);
	}
	if (mods_cursor < mods_top || mods_cursor >= mods_top + visible)
		mods_cursor = edge;
}

/* Is canvas x over the scrollbar column?  One cell wide, with 4 units of slop
 * each side; MODS_TAG_RIGHT keeps the tags out of that slop. */
static qboolean M_Mods_OnScrollbarColumn (int vx)
{
	return vx >= MODS_SCROLLBAR_X - 4 && vx < MODS_SCROLLBAR_X + 8 + 4;
}

/* A pointer press, before M_Keydown turns it into Enter.  Returns true when
 * the scrollbar took it or when the click missed every selectable row. */
static qboolean M_Mods_MousePress (void)
{
	int	vx = M_PointerCanvasX ();
	int	vy = M_PointerCanvasY ();
	int	hit, visible, last_visible, nrows, k;
	int	row_y[MODS_MAX];

	if (M_Mods_OnScrollbarColumn (vx))
	{
		hit = MenuScrollbar_HitTest (&mods_sb, vy);
		if (hit != MENU_SCROLLBAR_MISS)
		{
			if (hit == MENU_SCROLLBAR_THUMB)
			{
				m_grab = MGRAB_SCROLLBAR;
				m_grab_state = m_mods;
				mods_grab_offset = vy - mods_sb.thumb_y;
				return true;
			}

			S_LocalSound ("raven/menu1.wav");
			M_Mods_ScrollTo (MenuScrollbar_PageTop (&mods_sb, mods_top, hit));
			return true;
		}
	}

	if (!MenuPointer_OnCanvas (vx))
		return true;
	visible = M_Mods_VisibleRows ();
	last_visible = mods_top + visible;
	if (last_visible > mods_view_count)
		last_visible = mods_view_count;
	nrows = M_Mods_LayoutRows (last_visible, row_y);
	for (k = 0; k < nrows; k++)
	{
		if (vy >= row_y[k] && vy < row_y[k] + 8)
		{
			if (!M_Mods_Selectable (mods_top + k))
				return true;
			mods_cursor = mods_top + k;
			return false;
		}
	}
	return true;
}

/* Per frame while the thumb is held (M_Pointer_Think). */
static void M_Mods_DragScrollbar (void)
{
	int	top = MenuScrollbar_DragTop (&mods_sb, mods_top, M_PointerCanvasY (),
					     mods_grab_offset);

	if (top != mods_top)
	{
		M_Mods_ScrollTo (top);
		M_MouseSound ("raven/menu1.wav");
	}
}

static void M_Mods_Draw (void)
{
	int		i, k, y, cursor_y, yf;
	int		visible, last_visible, nrows, list_bottom;
	int		row_y[MODS_MAX];
	const modentry_t	*e;

	ScrollTitle("gfx/menu/title0.lmp");
	M_PrintWhite (MODS_LIST_X, MODS_LIST_TOP - 12, "Local packages");

	visible = M_Mods_VisibleRows ();
	M_Mods_EnsureVisible ();

	last_visible = mods_top + visible;
	if (last_visible > mods_view_count)
		last_visible = mods_view_count;

	/* Lay the window out, then let the pointer pick a row, then draw -- so the
	 * highlight and the blinking cursor agree with the hover within one frame
	 * rather than trailing it by one. */
	nrows = M_Mods_LayoutRows (last_visible, row_y);
	M_Mods_MouseHover (nrows, row_y);

	cursor_y = -1;
	for (k = 0; k < nrows; k++)
	{
		i = mods_top + k;
		y = row_y[k];
		e = &mods_list[mods_view[i]];

		if (i == mods_cursor)
		{
			cursor_y = y;
			M_PrintWhite (MODS_LIST_X, y, M_Mods_FitLabel(e->label));
		}
		else
			M_Print (MODS_LIST_X, y, M_Mods_FitLabel(e->label));

		if (!e->installed)
			M_Mods_DrawTag (y, "N/A", false);
		else if (e->hexenworld)
			M_Mods_DrawTag (y, "[HW]", false);
		else if (e->kind == MOD_CUSTOM && M_Mods_Position(mods_view[i]))
			M_Mods_DrawTag (y, va("#%d", M_Mods_Position(mods_view[i])), true);
		else if (e->kind == MOD_CUSTOM && e->dependency == MOD_DEP_INVALID)
			M_Mods_DrawTag (y, "ERR", false);
		else if (e->kind == MOD_CUSTOM && e->dependency == MOD_DEP_REQUIRED && !mods_have_portals)
			M_Mods_DrawTag (y, "MP?", false);
		else if (!mods_editing && M_Mods_IsActive(e))
			M_Mods_DrawTag (y, "<-", true);

		/* separator between the fixed rows and the scanned ones, drawn only
		 * when both sides of the divide are on screen.  Keyed off entry kind
		 * rather than a row number, because the filter renumbers rows. */
		if (M_Mods_SeparatorAfter (i, last_visible))
		{
			M_DrawCharacter (MODS_LIST_X, y + 12, '-' + 128);
			M_DrawCharacter (MODS_LIST_X + 8, y + 12, '-' + 128);
			M_DrawCharacter (MODS_LIST_X + 16, y + 12, '-' + 128);
		}
	}

	if (mods_view_count == 0)
		M_Print (MODS_LIST_X, MODS_LIST_TOP, "No mods match");

	/* Bottom of the drawn list, from the layout rather than from
	 * MODS_LIST_TOP + visible * 8.  Those two are not the same number: the
	 * separator adds a row's worth of height, so the naive formula leaves the
	 * scrollbar, the down arrow and the footer 8 pixels short whenever the
	 * divide is on screen -- visible as a scrollbar that stops one row above
	 * the last entry.  Third place that geometry has to come from one source;
	 * see M_Mods_LayoutRows. */
	list_bottom = nrows ? row_y[nrows - 1] + 8 : MODS_LIST_TOP;

	/* up/down scroll indicators */
	if (mods_top > 0)
		M_DrawCharacter (MODS_LIST_X - 16, MODS_LIST_TOP, 128);
	if (last_visible < mods_view_count && nrows)
		M_DrawCharacter (MODS_LIST_X - 16, row_y[nrows - 1], 129);

	/* proportional scrollbar on right edge; mods_sb is also what presses
	 * are hit-tested against, so the two cannot drift apart */
	if (MenuScrollbar_Layout (&mods_sb, MODS_LIST_TOP,
				  list_bottom - MODS_LIST_TOP, mods_top,
				  mods_view_count, visible))
	{
		int j;
		for (j = 0; j < mods_sb.track_h; j += 8)
		{
			int cy = mods_sb.track_y + j;
			if (MenuScrollbar_CellIsThumb (&mods_sb, cy))
				M_DrawCharacter (MODS_SCROLLBAR_X, cy, 11);
			else
				M_DrawCharacter (MODS_SCROLLBAR_X, cy, '-');
		}
	}

	yf = list_bottom + 8;

	e = mods_view_count ? &mods_list[mods_view[mods_cursor]] : NULL;
	if (mods_error)
		M_PrintWhite (MODS_NOTE_X, yf, mods_error);
	else if (e && e->kind == MOD_CUSTOM)
	{
		const char *note = !mods_have_portals ? "Portals: not installed" :
			mods_portals_toggle ? "< > Optional Portals: on" : "< > Optional Portals: off";
		if (e->dependency == MOD_DEP_REQUIRED)
			note = mods_have_portals ? "Portals: required" : "Needs Portal of Praevus data";
		else if (e->dependency == MOD_DEP_FORBIDDEN)
			note = "Portals: incompatible";
		else if (e->dependency == MOD_DEP_INVALID)
			note = "Invalid hexenwail.package";
		M_PrintWhite (MODS_NOTE_X, yf, note);
	}
	else if (e && e->installed && M_Mods_GamecodeChoice (e->kind))
	{
		const pr_gamecode_package_t *p = PR_GamecodePackage (mods_gamecode[e->kind], &mods_loose[e->kind]);
		M_PrintWhite (MODS_NOTE_X, yf, va("< > Gamecode: %s", p->label));
	}
	if (mods_editing)
		M_Print (MODS_NOTE_X, yf + 10, "Tab: toggle  Enter: apply");
	else if (e && e->kind == MOD_CUSTOM)
		M_Print (MODS_NOTE_X, yf + 10, "Tab: toggle  Enter: play alone");
	else if (e && e->kind != MOD_QUAKE)
		M_Print (MODS_NOTE_X, yf + 10, e->kind == MOD_BASE && mods_gamecode[MOD_BASE] == GAMECODE_JSHEXEN2
			 ? "jsHexen2 needs Portals" : "Enter: play without mods");
	M_Filter_Draw (MODS_LIST_X, yf + 20);

	/* blinking cursor on the active row */
	if (cursor_y >= 0)
		M_DrawCharacter (MODS_CURSOR_X, cursor_y, 12 + ((int)(realtime * 4) & 1));
}

static void M_Mods_Key (int key)
{
	int	visible = M_Mods_VisibleRows ();
	const modentry_t	*e;
	char command[CMD_LINE_SIZE];

	mods_error = NULL;

	/* Search input first.  M_Filter_HandleKey only claims printable ASCII and
	 * backspace, so escape (27), enter (13), the arrows (128+) and the gamepad
	 * codes (243+) all fall through to navigation below. */
	if (M_Filter_HandleKey (key))
	{
		M_Mods_FilterChanged ();
		return;
	}

	switch (key)
	{
	case K_ESCAPE:
	case K_GP_B:
		/* first press drops the filter, second leaves the menu */
		if (M_Filter_Active ())
		{
			S_LocalSound ("raven/menu2.wav");
			M_Filter_Clear ();
			M_Mods_FilterChanged ();
			break;
		}
		M_Menu_Main_f ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		M_Mods_MoveCursor (1);
		M_Mods_EnsureVisible ();
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		M_Mods_MoveCursor (-1);
		M_Mods_EnsureVisible ();
		break;

	case K_PGUP:
		S_LocalSound ("raven/menu1.wav");
		mods_cursor -= visible;
		M_Mods_SnapSelectable (-1);
		M_Mods_EnsureVisible ();
		break;

	case K_PGDN:
		S_LocalSound ("raven/menu1.wav");
		mods_cursor += visible;
		M_Mods_SnapSelectable (1);
		M_Mods_EnsureVisible ();
		break;

	case K_HOME:
		S_LocalSound ("raven/menu1.wav");
		mods_cursor = 0;
		M_Mods_SnapSelectable (1);
		M_Mods_EnsureVisible ();
		break;

	case K_END:
		S_LocalSound ("raven/menu1.wav");
		mods_cursor = mods_view_count - 1;
		M_Mods_SnapSelectable (-1);
		M_Mods_EnsureVisible ();
		break;

	case K_TAB:
		if (M_Mods_Selectable(mods_cursor) && mods_list[mods_view[mods_cursor]].kind == MOD_CUSTOM)
		{
			M_Mods_Toggle (mods_view[mods_cursor]);
			S_LocalSound ("raven/menu1.wav");
		}
		break;

	case K_LEFTARROW:
	case K_RIGHTARROW:
		if (!M_Mods_Selectable(mods_cursor))
			break;
		e = &mods_list[mods_view[mods_cursor]];
		if (M_Mods_GamecodeChoice (e->kind))
		{
			M_Mods_RotateGamecode (e->kind, key == K_LEFTARROW ? -1 : 1);
			S_LocalSound ("raven/menu1.wav");
		}
		else if (mods_have_portals && e->kind == MOD_CUSTOM && e->dependency == MOD_DEP_OPTIONAL)
		{
			S_LocalSound ("raven/menu1.wav");
			mods_portals_toggle = !mods_portals_toggle;
		}
		break;

	case K_ENTER:
	case K_GP_A:
		if (!M_Mods_Selectable(mods_cursor))
			break;
		e = &mods_list[mods_view[mods_cursor]];
		if (!mods_editing && e->kind == MOD_QUAKE)
		{
			M_Filter_Clear ();
			M_Menu_QuakeModes_f ();
			break;
		}
		mods_error = M_Mods_Resolve (command, mods_view[mods_cursor]);
		if (mods_error)
			break;
		M_Mods_ApplyGamecode (e, command);
		if (!command[0])
		{
			M_Filter_Clear ();
			M_Menu_Main_f ();
			break;
		}
		m_entersound = true;
		Key_SetDest (key_game);
		m_state = m_none;
		M_Filter_Clear ();
		Cbuf_AddText (command);
		break;
	}
}


//=============================================================================
/* QUAKE MODES MENU (#1176)

The Mods menu's Quake row opens this list.  Picking a mode switches the game
to that mode's gamedir with `game', as the Mods menu does for a mod and as
Ironwail does from its own, and Host_Game_f mounts the Quake PAK the mode
needs (quakefs.rs).  Each mode has its own gamedir, so saves and config.cfg
never mix between modes or with Hexen II; Mods > Hexen II switches back.

Quake's data is never shipped: the player points quake_path at their own
install once, here or on the console, and it is kept for every gamedir.

When an unset quake_path finds both id's original Quake and the 2021
rerelease, this menu asks which to play the first time it opens, where
Ironwail asks with a message box at every launch (steam.c ChooseQuakeFlavor;
there is no message box on this path).  The answer is kept as quake_flavor in
quakepath.cfg, and the Version row under the modes changes it.  Ironwail's
-remastered and -original switches still decide for the run when given. */

typedef struct
{
	const char	*label;
	const char	*desc;		/* one line, under the list */
	const char	*game;		/* its gamedir; NULL while not built */
	const char	*startmap;	/* what New Game runs in it */
	qboolean	classes;	/* New Game picks a Hexen II class first */
	qboolean	skill;		/* else, New Game picks Quake's skill first */
	qboolean	quakemenus;	/* Quake's own menus, not Hexen II's (#1227) */
} quakemode_t;

/* Only pure Quake has Quake's menus so far.  The modes that play Quake's maps
 * may follow (#1227); reverse crossover is Hexen II's world. */
static const quakemode_t quake_modes[] =
{
	{ "Quake",		"Quake player vs Quake monsters",	"quake-pure",	"start",	false,	false,	true },	/* #997 */
	{ "Crossover",		"Hexen II classes vs Quake monsters",	"quake-cross",	"e1m1",		true,	false,	false },	/* #998 */
	{ "Reverse crossover",	"Quake player vs Hexen II monsters",	"quake-player",	"demo1",	false,	true,	false },	/* #1174 */
	{ "Quake maps",		"Hexen II classes vs Hexen II monsters",	"quake-maps",	"e1m1",		true,	false,	false }	/* #1175 */
};
#define	QUAKE_MODES	((int)(sizeof(quake_modes) / sizeof(quake_modes[0])))
#define	QUAKE_VERSION_ROW	(QUAKE_MODES + 1)	/* only when both flavours are found */
#define	QUAKE_ROWS	(QUAKE_MODES + 2)	/* the data row, the modes, Version */

/* Shared by every gamedir, like renderer.cfg (rg_device.c): config.cfg is per
 * gamedir, and the Quake modes are gamedirs, so an archived cvar would come
 * back from whichever mode last saved it. */
#define	QUAKE_PATH_FILE		"quakepath.cfg"
#define	QUAKE_PATH_MAX		(MAX_OSPATH - 16)	/* room for "/id1/PAK0.PAK" */

static void QuakePath_f (cvar_t *var);
static void QuakeFlavor_f (cvar_t *var);
static cvar_t	quake_path = {"quake_path", "", CVAR_NONE};
/* "remastered", "original", or "" for not asked yet (FS_QuakeFlavor) */
static cvar_t	quake_flavor = {"quake_flavor", "", CVAR_NONE};

static int	quake_cursor;
static char	quake_found[MAX_OSPATH];	/* the PAK quake_path resolved to, or "" */
static int	quake_probe = -1;		/* FS_QuakeProbe of quake_path; -1 unknown */
static int	quake_registered;		/* ...and whether PAK1 makes it registered */
static int	quake_from;			/* where it found the PAK, FS_QUAKE_FROM_* */
static int	quake_flavors;			/* which flavours it saw, FS_QUAKE_FOUND_* */
static qboolean	quake_asking;			/* ChooseQuakeFlavor's question is up */
static int	quake_ask_cursor;		/* 0 Remastered, 1 Original */
static qboolean	quake_editing;
static int	quake_pending = -1;		/* mode to enter once the path works */
static char	quake_edit[QUAKE_PATH_MAX];
static int	quake_edit_len;


/* The mode a gamedir is, or NULL; the menu's table, not the filesystem's. */
static const quakemode_t *M_QuakeModeForGame (const char *dir)
{
	int	i;

	for (i = 0; i < QUAKE_MODES; i++)
	{
		if (quake_modes[i].game && !q_strcasecmp(dir, quake_modes[i].game))
			return &quake_modes[i];
	}
	return NULL;
}

/* The value of a `<name> "<value>"' line, or NULL.  Strict, as
 * RG_ParseRendererLine is: anything else in the file is ignored. */
static const char *QuakePath_ParseLine (char *line, const char *name)
{
	char	*p = line, *end;
	size_t	len = strlen (name);

	while (*p == ' ' || *p == '\t')
		p++;
	if (strncmp (p, name, len) || (p[len] != ' ' && p[len] != '\t'))
		return NULL;
	p += len;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p++ != '\"')
		return NULL;
	end = strchr (p, '\"');
	if (!end)
		return NULL;
	*end = '\0';
	return p;
}

/* What quakepath.cfg holds, to undo a value it cannot. */
static char	quake_path_saved[MAX_OSPATH];
static char	quake_flavor_saved[16];

/* A path typed inside the Hexen II folder is kept relative to it, so a copied
 * install (Quake's id1 beside data1) keeps finding Quake.  FS_QuakeProbe reads
 * a relative quake_path against the basedir.  Pure, for test_quake_modes.py. */
static const char *QuakePath_Relative (const char *path, const char *basedir)
{
	size_t	n = strlen (basedir);

	while (n > 1 && (basedir[n - 1] == '/' || basedir[n - 1] == '\\'))
		n--;
#ifdef _WIN32
	if (n == 0 || q_strncasecmp (path, basedir, n))
#else
	if (n == 0 || strncmp (path, basedir, n))
#endif
		return path;
	if ((path[n] != '/' && path[n] != '\\') || !path[n + 1])
		return path;
	return path + n + 1;
}

static void QuakePath_Read (void)
{
	char		path[MAX_OSPATH], line[MAX_OSPATH + 32];
	const char	*value;
	FILE		*f;
	int		err = 0;

	FS_MakePath_BUF (FS_USERBASE, &err, path, sizeof(path), QUAKE_PATH_FILE);
	if (err || !(f = Sys_fopen (path, "r")))
		return;
	while (fgets (line, sizeof(line), f))
	{
		if ((value = QuakePath_ParseLine (line, "quake_path")) != NULL)
		{
			q_strlcpy (quake_path_saved, value, sizeof(quake_path_saved));
			Cvar_Set ("quake_path", value);
		}
		else if ((value = QuakePath_ParseLine (line, "quake_flavor")) != NULL)
		{
			q_strlcpy (quake_flavor_saved, value, sizeof(quake_flavor_saved));
			Cvar_Set ("quake_flavor", value);
		}
	}
	fclose (f);
}

/* Through a temporary and a rename, as RG_WriteSharedRenderer does.  Both
 * settings, every time: the file is the only place either is kept. */
static void QuakePath_Write (const char *value, const char *flavor)
{
	char	path[MAX_OSPATH], temppath[MAX_OSPATH];
	FILE	*f;
	int	err = 0, err2 = 0;

	FS_MakePath_BUF (FS_USERBASE, &err, path, sizeof(path), QUAKE_PATH_FILE);
	FS_MakePath_BUF (FS_USERBASE, &err2, temppath, sizeof(temppath), QUAKE_PATH_FILE ".tmp");
	if (err || err2 || !(f = Sys_fopen (temppath, "w")))
	{
		Con_Printf ("Couldn't write %s\n", QUAKE_PATH_FILE);
		return;
	}
	fprintf (f, "// Where Quake's data is, for Mods > Quake, and which Quake to play\n"
		    "// when both the original and the 2021 rerelease are found.  Every\n"
		    "// game and mod shares this file; the Quake modes menu writes it.\n"
		    "quake_path \"%s\"\n"
		    "quake_flavor \"%s\"\n", value, flavor);
	err = ferror (f);
	if (fclose (f) != 0)
		err = 1;
	if (err || Sys_rename (temppath, path) != 0)
	{
		Con_Printf ("Couldn't write %s\n", QUAKE_PATH_FILE);
		Sys_unlink (temppath);
		return;
	}
	q_strlcpy (quake_path_saved, value, sizeof(quake_path_saved));
	q_strlcpy (quake_flavor_saved, flavor, sizeof(quake_flavor_saved));
}

static void QuakePath_f (cvar_t *var)
{
	quake_probe = -1;
	/* a quote would end the value early when the file is read back; put
	 * the saved value back rather than run on one the file lacks */
	if (strchr (var->string, '\"'))
	{
		Con_Printf ("quake_path cannot contain a quote\n");
		Cvar_Set (var->name, quake_path_saved);
		return;
	}
	QuakePath_Write (var->string, quake_flavor.string);
}

/* Only what FS_QuakeFlavor reads, so a typo is refused, not taken as
 * "not asked yet"; the saved value goes back. */
static void QuakeFlavor_f (cvar_t *var)
{
	quake_probe = -1;
	if (var->string[0] && q_strcasecmp (var->string, "remastered") &&
	    q_strcasecmp (var->string, "original"))
	{
		Con_Printf ("quake_flavor is \"remastered\", \"original\" or \"\"\n");
		Cvar_Set (var->name, quake_flavor_saved);
		return;
	}
	QuakePath_Write (quake_path.string, var->string);
}

static void M_QuakeModes_Init (void)
{
	Cvar_RegisterVariable (&quake_path);
	Cvar_RegisterVariable (&quake_flavor);
	QuakePath_Read ();
	Cvar_SetCallback (&quake_path, QuakePath_f);
	Cvar_SetCallback (&quake_flavor, QuakeFlavor_f);
}

static int M_QuakeProbe (void)
{
	if (quake_probe < 0)
	{
		quake_probe = FS_QuakeProbe (quake_path.string, quake_found, sizeof(quake_found),
					     &quake_registered);
		quake_from = FS_QuakeFoundFrom ();
		quake_flavors = FS_QuakeFlavors ();
	}
	return quake_probe;
}

/* The search found both the original and the rerelease: the Version row,
 * and the question while none is chosen. */
static qboolean M_QuakeBothFound (void)
{
	M_QuakeProbe ();
	return quake_flavors == (FS_QUAKE_FOUND_ORIGINAL | FS_QUAKE_FOUND_RERELEASE);
}

/* Ironwail asks when both are found and no switch names one (common.c
 * COM_InitBaseDir); here also not when quakepath.cfg holds an answer.  A
 * switch never leaves FS_QUAKE_FLAVOR_ASK. */
static qboolean M_QuakeFlavorAsk (void)
{
	return M_QuakeBothFound () && FS_QuakeFlavor (NULL) == FS_QUAKE_FLAVOR_ASK;
}

/* The Version row can change the flavour: shown, and no switch decided it. */
static qboolean M_QuakeFlavorChangeable (void)
{
	int	fixed;

	FS_QuakeFlavor (&fixed);
	return M_QuakeBothFound () && !fixed;
}

static void M_QuakeFlavorSet (int flavor)
{
	Cvar_Set ("quake_flavor", flavor == FS_QUAKE_FLAVOR_REMASTERED ? "remastered" : "original");
}

/* Whether a mode runs on the data quake_path found: any mode on id's
 * original PAKs, only the modes FS_QuakeRereleaseSupports names on the 2021
 * rerelease's (#1191). */
static qboolean M_QuakeModeUsable (const quakemode_t *m)
{
	int	probe = M_QuakeProbe ();

	return probe == FS_QUAKE_PROBE_OK ||
		(probe == FS_QUAKE_PROBE_RERELEASE &&
		 FS_QuakeRereleaseSupports (FS_QuakeModeForGame (m->game)));
}

static qboolean M_QuakeRowSelectable (int row)
{
	if (row == QUAKE_VERSION_ROW)
		return M_QuakeFlavorChangeable ();
	return row == 0 || (row > 0 && row <= QUAKE_MODES && quake_modes[row - 1].game);
}

static void M_QuakeEditBegin (void)
{
	quake_editing = true;
	q_strlcpy (quake_edit, quake_path.string, sizeof(quake_edit));
	quake_edit_len = (int)strlen (quake_edit);
	quake_cursor = 0;
}

/* Switch, as the Mods menu's Enter does, then land on the main menu the way
 * Ironwail's mods menu does, so New Game and Load are one step away. */
static void M_QuakeEnter (const quakemode_t *m)
{
	m_entersound = true;
	/* Even when it is the current gamedir: Host_Game_f mounts the PAK if
	 * `-game' started the mode without one, or quake_path has moved. */
	Cbuf_AddText (va("game %s\n", m->game));
	M_Menu_Main_f ();
}

static void M_Menu_QuakeModes_f (void)
{
	const quakemode_t	*cur = M_QuakeModeForGame (fs_gamedir_nopath);
	int			i;

	Key_SetDest (key_menu);
	m_state = m_quakemodes;
	m_entersound = true;
	quake_probe = -1;
	quake_pending = -1;
	quake_editing = false;
	quake_asking = false;

	/* First time here: straight into typing where Quake is. */
	if (M_QuakeProbe () == FS_QUAKE_PROBE_UNSET)
	{
		M_QuakeEditBegin ();
		return;
	}
	/* Both Quakes and no answer yet: ChooseQuakeFlavor's question, with
	 * its return-key default, Remastered. */
	if (M_QuakeFlavorAsk ())
	{
		quake_asking = true;
		quake_ask_cursor = 0;
	}
	quake_cursor = 1;
	for (i = 0; i < QUAKE_MODES; i++)
	{
		if (cur == &quake_modes[i])
			quake_cursor = i + 1;
	}
}

/* Which install an unset quake_path found (#1186); the path line above it
 * shows the PAK itself. */
static const char *M_QuakeFoundText (void)
{
	if (quake_registered)
	{
		switch (quake_from)
		{
		case FS_QUAKE_FROM_STEAM:	return "Found registered Quake (Steam)";
		case FS_QUAKE_FROM_GOG:		return "Found registered Quake (GOG)";
		default:			return "Found Quake (registered)";
		}
	}
	switch (quake_from)
	{
	case FS_QUAKE_FROM_BASEDIR:		return "Found id1 in the Hexen II folder";
	case FS_QUAKE_FROM_STEAM:		return "Found Quake (Steam)";
	case FS_QUAKE_FROM_STEAM_RERELEASE:	return "Found Quake (Steam rerelease)";
	case FS_QUAKE_FROM_GOG:			return "Found Quake (GOG)";
	case FS_QUAKE_FROM_GOG_ENHANCED:	return "Found Quake (GOG Enhanced)";
	case FS_QUAKE_FROM_EPIC:		return "Found Quake (Epic Games Store)";
	default:				return "Found Quake's PAK0.PAK";
	}
}

static const char *M_QuakeProbeText (int probe)
{
	switch (probe)
	{
	case FS_QUAKE_PROBE_OK:		return M_QuakeFoundText ();
#ifdef __EMSCRIPTEN__
	/* the page's "Import mod folder" stores it as <basedir>/id1 */
	case FS_QUAKE_PROBE_UNSET:	return "Import Quake's id1 folder";
#else
	case FS_QUAKE_PROBE_UNSET:	return "Put id1 in the Hexen II folder";
#endif
	case FS_QUAKE_PROBE_MISSING:	return "No PAK0.PAK there";
	case FS_QUAKE_PROBE_RERELEASE:	return "2021 rerelease: not supported";
	default:			return "That is not Quake's PAK0.PAK";
	}
}

#define	QUAKE_X		48
#define	QUAKE_PATH_Y	60
#define	QUAKE_LIST_Y	100
#define	QUAKE_TEXT_COLS	((320 - QUAKE_X) / 8 - 1)
#define	QUAKE_TAG_RIGHT	312	/* clear of the longest label, "Reverse crossover" */

#define	QUAKE_DESC_Y	(QUAKE_LIST_Y + QUAKE_MODES * 10 + 22)	/* under Version */

static int M_QuakeRowY (int row)
{
	if (row == QUAKE_VERSION_ROW)
		return QUAKE_LIST_Y + QUAKE_MODES * 10 + 4;
	return row == 0 ? QUAKE_PATH_Y : QUAKE_LIST_Y + (row - 1) * 10;
}

/* The question's answers, Ironwail's buttons as rows: Remastered first. */
static const char *const quake_ask_labels[2] = { "Remastered", "Original" };
static const int quake_ask_flavors[2] = { FS_QUAKE_FLAVOR_REMASTERED, FS_QUAKE_FLAVOR_ORIGINAL };

/* The tail of a path is the part that tells installs apart. */
static void M_QuakePrintTail (int x, int y, const char *text, qboolean white)
{
	int	len = (int)strlen (text);

	if (len > QUAKE_TEXT_COLS)
	{
		M_Print (x, y, "...");
		text += len - (QUAKE_TEXT_COLS - 3);
		x += 3 * 8;
	}
	if (white)
		M_PrintWhite (x, y, text);
	else
		M_Print (x, y, text);
}

/* The selectable row under the pointer, or -1. */
static int M_QuakeHover (void)
{
	int	i, y, vy = M_ScreenYToCanvasY (menu_mouse_y);

	for (i = 0; i < QUAKE_ROWS; i++)
	{
		y = M_QuakeRowY (i);
		if (vy >= y && vy < y + 8 + (i == 0 ? 10 : 0) && M_QuakeRowSelectable (i))
			return i;
	}
	return -1;
}

/* The question's answer under the pointer, or -1. */
static int M_QuakeAskHover (void)
{
	int	i, y, vy = M_ScreenYToCanvasY (menu_mouse_y);

	for (i = 0; i < 2; i++)
	{
		y = M_QuakeRowY (i + 1);
		if (vy >= y && vy < y + 8)
			return i;
	}
	return -1;
}

/* A press acts on the row under it, never on the last hovered one: a click
 * on the dimmed row or the margin must not switch the game.  While the path
 * is being typed, a press does nothing rather than save half of it. */
static qboolean M_QuakeModes_MousePress (void)
{
	int	row;

	if (quake_editing)
		return true;
	if (quake_asking)
	{
		row = M_QuakeAskHover ();
		if (row < 0)
			return true;
		quake_ask_cursor = row;
		return false;
	}
	row = M_QuakeHover ();
	if (row < 0)
		return true;
	quake_cursor = row;
	return false;
}

/* ChooseQuakeFlavor's message box, drawn where the modes would be. */
static void M_QuakeAskDraw (void)
{
	int	i;

	if (menu_mouse_moved && m_grab == MGRAB_NONE)
	{
		i = M_QuakeAskHover ();
		if (i >= 0)
		{
			quake_ask_cursor = i;
			M_HoverSound (i);
		}
	}
	M_PrintWhite (QUAKE_X, QUAKE_PATH_Y, "Which Quake version would");
	M_PrintWhite (QUAKE_X, QUAKE_PATH_Y + 10, "you like to play?");
	for (i = 0; i < 2; i++)
	{
		if (quake_ask_cursor == i)
			M_PrintWhite (QUAKE_X + 16, M_QuakeRowY (i + 1), quake_ask_labels[i]);
		else
			M_Print (QUAKE_X + 16, M_QuakeRowY (i + 1), quake_ask_labels[i]);
	}
	M_Print (QUAKE_X, QUAKE_DESC_Y, "Both are installed. Version,");
	M_Print (QUAKE_X, QUAKE_DESC_Y + 10, "under the modes, changes it.");
	M_DrawCharacter (QUAKE_X, M_QuakeRowY (quake_ask_cursor + 1), 12 + ((int)(realtime * 4) & 1));
}

static void M_QuakeModes_Draw (void)
{
	const quakemode_t	*cur = M_QuakeModeForGame (fs_gamedir_nopath);
	int			i, y, probe = M_QuakeProbe ();

	ScrollTitle ("gfx/menu/title0.lmp");

	if (quake_asking)
	{
		M_QuakeAskDraw ();
		return;
	}

	if (!quake_editing && menu_mouse_moved && m_grab == MGRAB_NONE)
	{
		i = M_QuakeHover ();
		if (i >= 0)
		{
			quake_cursor = i;
			M_HoverSound (i);
		}
	}

	M_Print (QUAKE_X, QUAKE_PATH_Y, "Quake data (id1 or PAK0.PAK):");
	if (quake_editing)
	{
		M_QuakePrintTail (QUAKE_X, QUAKE_PATH_Y + 10, quake_edit, true);
		if (((int)(realtime * 4) & 1) == 0)
			M_DrawCharacter (QUAKE_X + 8 * q_min(quake_edit_len, QUAKE_TEXT_COLS),
					 QUAKE_PATH_Y + 10, 11);
		M_Print (QUAKE_X, QUAKE_PATH_Y + 22, "Enter: save   Esc: cancel");
	}
	else
	{
		M_QuakePrintTail (QUAKE_X, QUAKE_PATH_Y + 10,
				  quake_path.string[0] ? quake_path.string :
				  quake_found[0] ? quake_found : "(not set)",
				  quake_cursor == 0);
		if (probe == FS_QUAKE_PROBE_OK)
			M_Print (QUAKE_X, QUAKE_PATH_Y + 22, M_QuakeProbeText (probe));
		else
			M_PrintWhite (QUAKE_X, QUAKE_PATH_Y + 22, M_QuakeProbeText (probe));
	}

	for (i = 0; i < QUAKE_MODES; i++)
	{
		const quakemode_t *m = &quake_modes[i];

		y = M_QuakeRowY (i + 1);
		if (!m->game)
			Draw_SetCharacterAlpha (0.35f);
		if (!quake_editing && quake_cursor == i + 1)
			M_PrintWhite (QUAKE_X + 16, y, m->label);
		else
			M_Print (QUAKE_X + 16, y, m->label);
		if (!m->game)
		{
			Draw_SetCharacterAlpha (1.0f);
			M_Print (QUAKE_TAG_RIGHT - 6 * 8, y, "(soon)");
		}
		else if (cur == m)
			M_PrintWhite (QUAKE_TAG_RIGHT - 2 * 8, y, "<-");
	}

	if (M_QuakeBothFound ())
	{
		int		fixed;
		const char	*value = FS_QuakeFlavor (&fixed) == FS_QUAKE_FLAVOR_REMASTERED ?
					 "Remastered" : "Original";

		y = M_QuakeRowY (QUAKE_VERSION_ROW);
		if (!quake_editing && quake_cursor == QUAKE_VERSION_ROW)
			M_PrintWhite (QUAKE_X + 16, y, "Version");
		else
			M_Print (QUAKE_X + 16, y, "Version");
		M_PrintWhite (QUAKE_TAG_RIGHT - (int)strlen (value) * 8, y, value);
	}

	if (!quake_editing && quake_cursor == QUAKE_VERSION_ROW)
		M_Print (QUAKE_X, QUAKE_DESC_Y, "Original or 2021 rerelease");
	else if (!quake_editing && quake_cursor > 0)
	{
		const quakemode_t *m = &quake_modes[quake_cursor - 1];

		/* a mode the rerelease cannot run says so where it is picked */
		if (probe == FS_QUAKE_PROBE_RERELEASE && !M_QuakeModeUsable (m))
			M_PrintWhite (QUAKE_X, QUAKE_DESC_Y, "2021 rerelease: not supported");
		else
			M_Print (QUAKE_X, QUAKE_DESC_Y, m->desc);
	}
	M_Print (QUAKE_X, QUAKE_DESC_Y + 16, "Mods > Hexen II returns");

	if (!quake_editing)
		M_DrawCharacter (QUAKE_X + (quake_cursor == 0 ? -8 : 0),
				 M_QuakeRowY (quake_cursor) + (quake_cursor == 0 ? 10 : 0),
				 12 + ((int)(realtime * 4) & 1));
}

static void M_QuakeEditKey (int key)
{
	switch (key)
	{
	case K_ESCAPE:
	case K_GP_B:
		S_LocalSound ("raven/menu2.wav");
		quake_editing = false;
		quake_pending = -1;
		return;

	case K_ENTER:
	case K_GP_A:
		S_LocalSound ("raven/menu2.wav");
		Cvar_Set ("quake_path", QuakePath_Relative (quake_edit, FS_GetBasedir ()));
		quake_editing = false;
		if (quake_pending >= 0)
		{
			const quakemode_t *m = &quake_modes[quake_pending];

			if (!M_QuakeModeUsable (m))
				return;	/* stay on the row; the status line says why */
			quake_pending = -1;
			M_QuakeEnter (m);
			return;
		}
		/* onto the first mode this data runs, or stay on the row when
		 * none does; the status line says why */
		for (quake_cursor = 1; quake_cursor <= QUAKE_MODES; quake_cursor++)
		{
			if (quake_modes[quake_cursor - 1].game &&
			    M_QuakeModeUsable (&quake_modes[quake_cursor - 1]))
				return;
		}
		quake_cursor = 0;
		return;

	case K_BACKSPACE:
		if (quake_edit_len > 0)
			quake_edit[--quake_edit_len] = 0;
		return;
	}

	if (key == 'v' && Key_IsDown (K_CTRL))
	{
		char	*clip = Sys_GetClipboardData ();
		char	*p;

		if (clip)
		{
			for (p = clip; *p && quake_edit_len < (int)sizeof(quake_edit) - 1; p++)
			{
				if (*p >= 32 && *p < 127 && *p != '\"')
					quake_edit[quake_edit_len++] = *p;
			}
			quake_edit[quake_edit_len] = 0;
			Z_Free (clip);
		}
		return;
	}
	if (key >= 32 && key < 127 && key != '\"' &&
	    quake_edit_len < (int)sizeof(quake_edit) - 1)
	{
		quake_edit[quake_edit_len++] = (char)key;
		quake_edit[quake_edit_len] = 0;
	}
}

/* ChooseQuakeFlavor's question: an answer is kept, Esc declines.  Ironwail
 * quits when its box is closed; here it is only the menu that closes. */
static void M_QuakeAskKey (int key)
{
	switch (key)
	{
	case K_ESCAPE:
	case K_GP_B:
		quake_asking = false;
		M_Menu_Mods_f ();
		break;

	case K_UPARROW:
	case K_DOWNARROW:
	case K_LEFTARROW:
	case K_RIGHTARROW:
		S_LocalSound ("raven/menu1.wav");
		quake_ask_cursor ^= 1;
		break;

	case K_ENTER:
	case K_GP_A:
		S_LocalSound ("raven/menu2.wav");
		quake_asking = false;
		M_QuakeFlavorSet (quake_ask_flavors[quake_ask_cursor]);
		break;
	}
}

static void M_QuakeModes_Key (int key)
{
	int	i;

	if (quake_editing)
	{
		M_QuakeEditKey (key);
		return;
	}
	if (quake_asking)
	{
		M_QuakeAskKey (key);
		return;
	}
	if (quake_cursor == QUAKE_VERSION_ROW && M_QuakeRowSelectable (quake_cursor) &&
	    (key == K_ENTER || key == K_GP_A || key == K_LEFTARROW || key == K_RIGHTARROW))
	{
		S_LocalSound ("raven/menu3.wav");
		M_QuakeFlavorSet (FS_QuakeFlavor (NULL) == FS_QUAKE_FLAVOR_REMASTERED ?
				  FS_QUAKE_FLAVOR_ORIGINAL : FS_QUAKE_FLAVOR_REMASTERED);
		return;
	}

	switch (key)
	{
	case K_ESCAPE:
	case K_GP_B:
		M_Menu_Mods_f ();
		break;

	case K_DOWNARROW:
	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		for (i = 0; i < QUAKE_ROWS; i++)
		{
			quake_cursor += key == K_DOWNARROW ? 1 : -1;
			if (quake_cursor >= QUAKE_ROWS)
				quake_cursor = 0;
			else if (quake_cursor < 0)
				quake_cursor = QUAKE_ROWS - 1;
			if (M_QuakeRowSelectable (quake_cursor))
				break;
		}
		break;

	case K_ENTER:
	case K_GP_A:
		if (!M_QuakeRowSelectable (quake_cursor))
			break;
		if (quake_cursor == 0)
		{
			S_LocalSound ("raven/menu2.wav");
			quake_pending = -1;
			M_QuakeEditBegin ();
			break;
		}
		if (!M_QuakeModeUsable (&quake_modes[quake_cursor - 1]))
		{
			/* Ask where Quake is, then carry on into this mode. */
			S_LocalSound ("raven/menu2.wav");
			quake_pending = quake_cursor - 1;
			M_QuakeEditBegin ();
			break;
		}
		M_QuakeEnter (&quake_modes[quake_cursor - 1]);
		break;
	}
}

/* Whether New Game in this Quake mode asks Quake's skill first: the Quake
 * player on a map that has no skill hall of its own. */
static qboolean M_QuakeSkillStep (void)
{
	const quakemode_t	*m = M_QuakeModeForGame (fs_gamedir_nopath);

	return m && m->skill && FS_QuakeMode () == FS_QuakeModeForGame (m->game);
}

/* New Game in a Quake mode starts that mode's map instead of demo1, and says
 * whether a Hexen II class is picked first.  NULL outside the Quake modes. */
static const char *M_QuakeStartMap (qboolean *classes)
{
	const quakemode_t	*m = M_QuakeModeForGame (fs_gamedir_nopath);

	/* `-game quake-cross' alone mounts no Quake PAK, so no Quake map */
	if (m && FS_QuakeMode () != FS_QuakeModeForGame (m->game))
		m = NULL;
	if (classes)
		*classes = m ? m->classes : true;
	return m ? m->startmap : NULL;
}

/* The Quake menus are up (#1227): this gamedir is a mode whose flag asks for
 * them, that mode's Quake PAK is the one mounted (`-game quake-pure' alone
 * mounts none), and its palette and conchars load.  Anything short of that
 * keeps Hexen II's menus, which need nothing from Quake. */
static qboolean M_QuakeMenus (void)
{
	const quakemode_t	*m = M_QuakeModeForGame (fs_gamedir_nopath);

	return m && m->quakemenus && FS_QuakeMode () == FS_QuakeModeForGame (m->game) &&
		MQ_Ready ();
}

qpic_t *M_QuakeConchars (void)
{
	return M_QuakeMenus () ? MQ_Conchars () : NULL;
}

/* The screens the Quake menus draw as Quake's.  The rest -- Options'
 * submenus, Mods and the Quake modes list, the class and skill menus -- stay
 * Hexen II's even then.  A yes/no question belongs to the screen that asked
 * it, and the quit prompt is always the game's own. */
static qboolean M_QuakeStyleState (enum m_state_e state)
{
	if (state == m_confirm)
		state = m_confirm_prevstate;
	switch (state)
	{
	case m_main:
	case m_singleplayer:
	case m_load:
	case m_save:
	case m_options:
	case m_help:
	case m_quit:
		return M_QuakeMenus ();
	default:
		return false;
	}
}

static void M_LocalSound (const char *sample)
{
	static const char *const sounds[][2] =
	{
		{ "raven/menu1.wav", "quake:misc/menu1.wav" },
		{ "raven/menu2.wav", "quake:misc/menu2.wav" },
		{ "raven/menu3.wav", "quake:misc/menu3.wav" }
	};
	int	i;

	if (M_QuakeMenus ())
	{
		for (i = 0; i < (int)(sizeof(sounds) / sizeof(sounds[0])); i++)
		{
			if (!strcmp (sample, sounds[i][0]))
			{
				sample = sounds[i][1];
				break;
			}
		}
	}
	(S_LocalSound) (sample);	/* the function, not the macro */
}


//=============================================================================
/* HELP MENU */

static int		help_page;

#define	NUM_HELP_PAGES		5

static void M_Menu_Help_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_help;
	m_entersound = true;
	help_page = 0;
}


#if FULLSCREEN_INTERMISSIONS
#	if defined(GLQUAKE) || defined(WEBQUAKE)
#		define	Load_HelpPic_FN(X,Y,Z)	Draw_CachePicNoTrans((X))
#		define	Draw_HelpPic_FN(X,Y,Z)	Draw_IntermissionPic((Z))
#	else
#		define	Load_HelpPic_FN(X,Y,Z)	Draw_CachePicResize((X),(Y),(Z))
#		define	Draw_HelpPic_FN(X,Y,Z)	Draw_Pic(0,0,(Z))
#	endif
#else
#	ifdef GLQUAKE
#		define	Load_HelpPic_FN(X,Y,Z)	Draw_CachePic((X))
#		define	Draw_HelpPic_FN(X,Y,Z)	Draw_Pic((X),(Y),(Z))
#	else
#		define	Load_HelpPic_FN(X,Y,Z)	Draw_CachePic((X))
#		define	Draw_HelpPic_FN(X,Y,Z)	Draw_Pic((X),(Y),(Z))
#	endif
#endif

static void M_Help_Draw (void)
{
		Draw_HelpPic_FN (M_CenterOfs(), 0, Load_HelpPic_FN(va("gfx/menu/help%02i.lmp", help_page+1), vid.width, vid.height));
}


static void M_Help_Key (int key)
{
	if (M_QuakeMenus ())
	{
		M_QHelp_Key (key);
		return;
	}

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_ENTER:
	case K_UPARROW:
	case K_RIGHTARROW:
		m_entersound = true;
		if (++help_page >= NUM_HELP_PAGES)
			help_page = 0;
		break;

	case K_DOWNARROW:
	case K_LEFTARROW:
		m_entersound = true;
		if (--help_page < 0)
			help_page = NUM_HELP_PAGES-1;
		break;
	}
}

//=============================================================================
/* QUIT MENU */

//static int		msgNumber;
static enum m_state_e	m_quit_prevstate;
static qboolean		wasInMenus;

#if 0
static const char *quitMessage [] = 
{
/* .........1.........2.... */
  "   Look! Behind you!    ",
  "  There's a big nasty   ",
  "   thing - shoot it!    ",
  "                        ",

  "  You can't go now, I   ",
  "   was just getting     ",
  "    warmed up.          ",
  "                        ",

  "    One more game.      ",
  "      C'mon...          ",
  "   Who's gonna know?    ",
  "                        ",

  "   What's the matter?   ",
  "   Palms too sweaty to  ",
  "     keep playing?      ",
  "                        ",

  "  Watch your local store",
  "      for Hexen 2       ",
  "    plush toys and      ",
  "    greeting cards!     ",

  "  Hexen 2...            ",
  "                        ",
  "    Too much is never   ",
  "        enough.         ",

  "  Sure go ahead and     ",
  "  leave.  But I know    ",
  "  you'll be back.       ",
  "                        ",

  "                        ",
  "  Insert cute phrase    ",
  "        here            ",
  "                        "
};
#endif

static float LinePos;
static int LineTimes;
static int MaxLines;
static const char **LineText;
static qboolean LineTxt2;
static qboolean SoundPlayed;


#define	MAX_LINES	145

static const char *CreditText[MAX_LINES] =
{
   "Project Director: Brian Raffel",
   "",
   "Lead Programmer: Rick Johnson",
   "",
   "Programming:",
   "   Ben Gokey",
   "   Bob Love",
   "   Mike Gummelt",
   "",
   "Additional Programming:",
   "   Josh Weier",
   "",
   "Lead Design: Eric Biessman",
   "",
   "Design:",
   "   Brian Raffel",
   "   Brian Frank",
   "   Tom Odell",
   "",
   "Art Director: Brian Pelletier",
   "",
   "Art:",
   "   Shane Gurno",
   "   Jim Sumwalt",
   "   Mark Morgan",
   "   Kim Lathrop",
   "   Ted Halsted",
   "   Rebecca Rettenmund",
   "   Les Dorscheid",
   "",
   "Animation:",
   "   Chaos (Mike Werckle)",
   "   Brian Shubat",
   "",
   "Cinematics:",
   "   Jeff Dewitt",
   "   Jeffrey P. Lampo",
   "",
   "Music:",
   "   Kevin Schilder",
   "",
   "Sound:",
   "   Kevin Schilder",
   "   Chia Chin Lee",
   "",
   "",
   "Activision",
   "",
   "Producer:",
   "   Steve Stringer",
   "",
   "Localization Producer:",
   "   Sandi Isaacs",
   "",
   "Marketing Product Manager:",
   "   Henk Hartong",
   "",
   "European Marketing",
   "Product Director:",
   "   Janine Johnson",
   "",
   "Marketing Associate:",
   "   Kevin Kraff",
   "",
   "Senior Quality",
   "Assurance Lead:",
   "   Tim Vanlaw",
   "",
   "Quality Assurance Lead:",
   "   John Tam",
   "",
   "Quality Assurance Team:",
   "   Steve Rosenthal, Mike Spann,",
   "   Steve Elwell, Kelly Wand,",
   "   Kip Stolberg, Igor Krinitskiy,",
   "   Ian Stevens, Marilena Wahmann,",
   "   David Baker, Winnie Lee",
   "",
   "Documentation:",
   "   Mike Rivera, Sylvia Orzel,",
   "   Belinda Vansickle",
   "",
   "Chronicle of Deeds written by:",
   "   Joe Grant Bell",
   "",
   "Localization:",
   "   Nathalie Dove, Lucy Morgan,",
   "   Alex Wylde, Nicky Kerth",
   "",
   "Installer by:",
   "   Steve Stringer, Adam Goldberg,",
   "   Tanya Martino, Eric Schmidt,",
   "   Ronnie Lane",
   "",
   "Art Assistance by:",
   "   Carey Chico and Franz Boehm",
   "",
   "BizDev Babe:",
   "   Jamie Bafus",
   "",
   "And...",
   "",
   "Deal Guru:",
   "   Mitch Lasky",
   "",
   "",
   "Thanks to Id software:",
   "   John Carmack",
   "   Adrian Carmack",
   "   Kevin Cloud",
   "   Barrett 'Bear'  Alexander",
   "   American McGee",
   "",
   "",
   "Published by Id Software, Inc.",
   "Distributed by Activision, Inc.",
   "",
   "The Id Software Technology used",
   "under license in Hexen II (tm)",
   "(c) 1996, 1997 Id Software, Inc.",
   "All Rights Reserved.",
   "",
   "Hexen(r) is a registered trademark",
   "of Raven Software Corp.",
   "Hexen II (tm) and the Raven logo",
   "are trademarks of Raven Software",
   "Corp.  The Id Software name and",
   "id logo are trademarks of",
   "Id Software, Inc.  Activision(r)",
   "is a registered trademark of",
   "Activision, Inc. All other",
   "trademarks are the property of",
   "their respective owners.",
   "",
   "",
   "",
   "Send bug descriptions to:",
   "   h2bugs@mail.ravensoft.com",
   "",
   "Special thanks to Gary McTaggart",
   "at 3dfx for his help with",
   "the gl version!",
   "",
   "No snails were harmed in the",
#ifdef DEMOBUILD
   "making of this demo!"
#else
   "making of this game!"
#endif
};

#define	MAX_LINES2	158

static const char *Credit2Text[MAX_LINES2] =
{
   "Map Master: ",
   "   'Caffeine Buzz' Raffel",
   "",
   "Code Warrior:",
   "   Rick 'Superfly' Johnson",
   "",
   "Grunt Boys:",
   "   'Judah' Ben Gokey",
   "   Bob 'Back In Action' Love",
   "   Mike 'Jethro' Gummelt",
   "",
   "Additional Grunting:",
   "   Josh 'Intern' Weier",
   "",
   "Whippin' Boy:",
   "   Eric 'Baby' Biessman",
   "",
   "Crazy Levelers:",
   "   'Big Daddy' Brian Raffel",
   "   Brian 'Red' Frank",
   "   Tom 'Texture Alignment' Odell",
   "",
   "Art Lord:",
   "   Brian 'Mr. Calm' Pelletier",
   "",
   "Pixel Pushers:",
   "   Shane 'Duh' Gurno",
   "   'Slim' Jim Sumwalt",
   "   Mark 'Dad Gummit' Morgan",
   "   Kim 'Toy Master' Lathrop",
   "   'Drop Dead' Ted Halsted",
   "   Rebecca 'Zombie' Rettenmund",
   "   Les 'Be Friends' Dorscheid",
   "",
   "Salad Shooters:",
   "   Mike 'Chaos' Werckle",
   "   Brian 'Mutton Chops' Shubat",
   "",
   "Last Minute Addition:",
   "   Jeff 'Spanky' Dewitt",
   "   Jeffrey 'Misspalld' Lampo",
   "",
   "Random Notes:",
   "   Kevin 'I Already Paid' Schilder",
   "",
   "Grunts, Groans, and Moans:",
   "   Kevin 'I Already Paid' Schilder",
   "   Chia 'Pet' Chin Lee",
   "",
   "",
   "Activision",
   "",
   "Producer:",
   "   Steve 'Ferris' Stringer",
   "",
   "Localization Producer:",
   "   Sandi 'Boneduster' Isaacs",
   "",
   "Marketing Product Manager:",
   "   Henk 'A-10' Hartong",
   "",
   "European Marketing",
   "Product Director:",
   "   Janine Johnson",
   "",
   "Marketing Associate:",
   "   Kevin 'Savage' Kraff",
   "",
   "Senior Quality",
   "Assurance Lead:",
   "   Tim 'Outlaw' Vanlaw",
   "",
   "Quality Assurance Lead:",
   "   John 'Armadillo' Tam",
   "",
   "Quality Assurance Team:",
   "   Steve 'Rhinochoadicus'",
   "      Rosenthal,",
   "   Mike 'Dragonhawk' Spann,",
   "   Steve 'Zendog' Elwell,",
   "   Kelly 'Li'l Bastard' Wand,",
   "   Kip 'Angus' Stolberg,",
   "   Igor 'Russo' Krinitskiy,",
   "   Ian 'Cracker' Stevens,",
   "   Marilena 'Raveness-X' Wahmann,",
   "   David 'Spicegirl' Baker,",
   "   Winnie 'Mew' Lee",
   "",
   "Documentation:",
   "   Mike Rivera, Sylvia Orzel,",
   "   Belinda Vansickle",
   "",
   "Chronicle of Deeds written by:",
   "   Joe Grant Bell",
   "",
   "Localization:",
   "   Nathalie Dove, Lucy Morgan,",
   "   Alex Wylde, Nicky Kerth",
   "",
   "Installer by:",
   "   Steve 'Bahh' Stringer,",
   "   Adam Goldberg, Tanya Martino,",
   "   Eric Schmidt, Ronnie Lane",
   "",
   "Art Assistance by:",
   "   Carey 'Damien' Chico and",
   "   Franz Boehm",
   "",
   "BizDev Babe:",
   "   Jamie Bafus",
   "",
   "And...",
   "",
   "Deal Guru:",
   "   Mitch Lasky",
   "",
   "",
   "Thanks to Id software:",
   "   John Carmack",
   "   Adrian Carmack",
   "   Kevin Cloud",
   "   Barrett 'Bear'  Alexander",
   "   American McGee",
   "",
   "",
   "Published by Id Software, Inc.",
   "Distributed by Activision, Inc.",
   "",
   "The Id Software Technology used",
   "under license in Hexen II (tm)",
   "(c) 1996, 1997 Id Software, Inc.",
   "All Rights Reserved.",
   "",
   "Hexen(r) is a registered trademark",
   "of Raven Software Corp.",
   "Hexen II (tm) and the Raven logo",
   "are trademarks of Raven Software",
   "Corp.  The Id Software name and",
   "id logo are trademarks of",
   "Id Software, Inc.  Activision(r)",
   "is a registered trademark of",
   "Activision, Inc. All other",
   "trademarks are the property of",
   "their respective owners.",
   "",
   "",
   "",
   "Send bug descriptions to:",
   "   h2bugs@mail.ravensoft.com",
   "",
   "Special thanks to Bob for",
   "remembering 'P' is for Polymorph",
   "",
   "",
   "See the next movie in the long",
   "awaited sequel, starring",
   "Bobby Love in,",
   "   Out of Traction, Back in Action!"
};

#define	MAX_LINES_MP	138

static const char *CreditTextMP[MAX_LINES_MP] =
{
   "Project Director: James Monroe",
   "Creative Director: Brian Raffel",
   "Project Coordinator: Kevin Schilder",
   "",
   "Lead Programmer: James Monroe",
   "",
   "Programming:",
   "   Mike Gummelt",
   "   Josh Weier",
   "",
   "Additional Programming:",
   "   Josh Heitzman",
   "   Nathan Albury",
   "   Rick Johnson",
   "",
   "Assembly Consultant:",
   "   Mr. John Scott",
   "",
   "Lead Design: Jon Zuk",
   "",
   "Design:",
   "   Tom Odell",
   "   Jeremy Statz",
   "   Mike Renner",
   "   Eric Biessman",
   "   Kenn Hoekstra",
   "   Matt Pinkston",
   "   Bobby Duncanson",
   "   Brian Raffel",
   "",
   "Art Director: Les Dorscheid",
   "",
   "Art:",
   "   Kim Lathrop",
   "   Gina Garren",
   "   Joe Koberstein",
   "   Kevin Long",
   "   Jeff Butler",
   "   Scott Rice",
   "   John Payne",
   "   Steve Raffel",
   "",
   "Animation:",
   "   Eric Turman",
   "   Chaos (Mike Werckle)",
   "",
   "Music:",
   "   Kevin Schilder",
   "",
   "Sound:",
   "   Chia Chin Lee",
   "",
   "Activision",
   "",
   "Producer:",
   "   Steve Stringer",
   "",
   "Marketing Product Manager:",
   "   Henk Hartong",
   "",
   "Marketing Associate:",
   "   Kevin Kraff",
   "",
   "Senior Quality",
   "Assurance Lead:",
   "   Tim Vanlaw",
   "",
   "Quality Assurance Lead:",
   "   Doug Jacobs",
   "",
   "Quality Assurance Team:",
   "   Steve Rosenthal, Steve Elwell,",
   "   Chad Bordwell, David Baker,",
   "   Aaron Casillas, Damien Fischer,",
   "   Winnie Lee, Igor Krinitskiy,",
   "   Samantha Lee, John Park",
   "   Ian Stevens, Chris Toft",
   "",
   "Production Testers:",
   "   Steve Rosenthal and",
   "   Chad Bordwell",
   "",
   "Additional QA and Support:",
   "    Tony Villalobos",
   "    Jason Sullivan",
   "",
   "Installer by:",
   "   Steve Stringer, Adam Goldberg,",
   "   Tanya Martino, Eric Schmidt,",
   "   Ronnie Lane",
   "",
   "Art Assistance by:",
   "   Carey Chico and Franz Boehm",
   "",
   "BizDev Babe:",
   "   Jamie Bafus",
   "",
   "And...",
   "",
   "Our Big Toe:",
   "   Mitch Lasky",
   "",
   "",
   "Special Thanks to:",
   "  Id software",
   "  The original Hexen2 crew",
   "   We couldn't have done it",
   "   without you guys!",
   "",
   "",
   "Published by Id Software, Inc.",
   "Distributed by Activision, Inc.",
   "",
   "The Id Software Technology used",
   "under license in Hexen II (tm)",
   "(c) 1996, 1997 Id Software, Inc.",
   "All Rights Reserved.",
   "",
   "Hexen(r) is a registered trademark",
   "of Raven Software Corp.",
   "Hexen II (tm) and the Raven logo",
   "are trademarks of Raven Software",
   "Corp.  The Id Software name and",
   "id logo are trademarks of",
   "Id Software, Inc.  Activision(r)",
   "is a registered trademark of",
   "Activision, Inc. All other",
   "trademarks are the property of",
   "their respective owners.",
   "",
   "",
   "",
   "Send bug descriptions to:",
   "   h2bugs@mail.ravensoft.com",
   "",
   "",
   "No yaks were harmed in the",
   "making of this game!"
};

#define	MAX_LINES2_MP	151

static const char *Credit2TextMP[MAX_LINES2_MP] =
{
   "PowerTrip: James (emorog) Monroe",
   "Cartoons: Brian Raffel",
   "         (use more puzzles)",
   "Doc Keeper: Kevin Schilder",
   "",
   "Whip cracker: James Monroe",
   "",
   "Whipees:",
   "   Mike (i didn't break it) Gummelt",
   "   Josh (extern) Weier",
   "",
   "We don't deserve whipping:",
   "   Josh (I'm not on this project)",
   "         Heitzman",
   "   Nathan (deer hunter) Albury",
   "   Rick (model crusher) Johnson",
   "",
   "Bit Packer:",
   "   Mr. John (Slaine) Scott",
   "",
   "Lead Slacker: Jon (devil boy) Zuk",
   "",
   "Other Slackers:",
   "   Tom (can i have an office) Odell",
   "   Jeremy (nt crashed again) Statz",
   "   Mike (i should be doing my ",
   "         homework) Renner",
   "   Eric (the nose) Biessman",
   "   Kenn (.plan) Hoekstra",
   "   Matt (big elbow) Pinkston",
   "   Bobby (needs haircut) Duncanson",
   "   Brian (they're in my town) Raffel",
   "",
   "Use the mouse: Les Dorscheid",
   "",
   "What's a mouse?:",
   "   Kim (where's my desk) Lathrop",
   "   Gina (i can do your laundry)",
   "        Garren",
   "   Joe (broken axle) Koberstein",
   "   Kevin (titanic) Long",
   "   Jeff (norbert) Butler",
   "   Scott (what's the DEL key for?)",
   "          Rice",
   "   John (Shpluuurt!) Payne",
   "   Steve (crash) Raffel",
   "",
   "Boners:",
   "   Eric (terminator) Turman",
   "   Chaos Device",
   "",
   "Drum beater:",
   "   Kevin Schilder",
   "",
   "Whistle blower:",
   "   Chia Chin (bruce) Lee",
   "",
   "",
   "Activision",
   "",
   "Producer:",
   "   Steve 'Ferris' Stringer",
   "",
   "Marketing Product Manager:",
   "   Henk 'GODMODE' Hartong",
   "",
   "Marketing Associate:",
   "   Kevin 'Kraffinator' Kraff",
   "",
   "Senior Quality",
   "Assurance Lead:",
   "   Tim 'Outlaw' Vanlaw",
   "",
   "Quality Assurance Lead:",
   "   Doug Jacobs",
   "",
   "Shadow Finders:",
   "   Steve Rosenthal, Steve Elwell,",
   "   Chad Bordwell,",
   "   David 'Spice Girl' Baker,",
   "   Error Casillas, Damien Fischer,",
   "   Winnie Lee,",
   "   Ygor Krynytyskyy,",
   "   Samantha (Crusher) Lee, John Park",
   "   Ian Stevens, Chris Toft",
   "",
   "Production Testers:",
   "   Steve 'Damn It's Cold!'",
   "       Rosenthal and",
   "   Chad 'What Hotel Receipt?'",
   "        Bordwell",
   "",
   "Additional QA and Support:",
   "    Tony Villalobos",
   "    Jason Sullivan",
   "",
   "Installer by:",
   "   Steve 'Bahh' Stringer,",
   "   Adam Goldberg, Tanya Martino,",
   "   Eric Schmidt, Ronnie Lane",
   "",
   "Art Assistance by:",
   "   Carey 'Damien' Chico and",
   "   Franz Boehm",
   "",
   "BizDev Babe:",
   "   Jamie Bafus",
   "",
   "And...",
   "",
   "Our Big Toe:",
   "   Mitch Lasky",
   "",
   "",
   "Special Thanks to:",
   "  Id software",
   "  Anyone who ever worked for Raven,",
   "  (except for Alex)",
   "",
   "",
   "Published by Id Software, Inc.",
   "Distributed by Activision, Inc.",
   "",
   "The Id Software Technology used",
   "under license in Hexen II (tm)",
   "(c) 1996, 1997 Id Software, Inc.",
   "All Rights Reserved.",
   "",
   "Hexen(r) is a registered trademark",
   "of Raven Software Corp.",
   "Hexen II (tm) and the Raven logo",
   "are trademarks of Raven Software",
   "Corp.  The Id Software name and",
   "id logo are trademarks of",
   "Id Software, Inc.  Activision(r)",
   "is a registered trademark of",
   "Activision, Inc. All other",
   "trademarks are the property of",
   "their respective owners.",
   "",
   "",
   "",
   "Send bug descriptions to:",
   "   h2bugs@mail.ravensoft.com",
   "",
   "Special Thanks To:",
   "   E.H.S., The Osmonds,",
   "   B.B.V.D., Daisy The Lovin' Lamb,",
   "  'You Killed' Kenny,",
   "   and Baby Biessman.",
   ""
};

#define QUIT_SIZE 12	/* visible credit-scroll lines */
#define	QUIT_HINT1	"Press y to exit"
#define	QUIT_HINT2	"Press n to cancel"

void M_Menu_Quit_f (void)
{
	if (m_state == m_quit)
		return;
	/* The prompt lives here and nowhere else now (GitHub #204), so this is
	 * where cl_confirmquit has to be honoured -- Host_Quit_f no longer looks
	 * at it. */
	if (!cl_confirmquit.integer)
	{
		Host_Quit_f ();
		return;
	}
	wasInMenus = !!(Key_GetDest () & key_menu);
	Key_SetDest (key_menu);
	m_quit_prevstate = m_state;
	M_Prompt_Open ();
	m_state = m_quit;
	m_entersound = true;
//	msgNumber = rand()&7;
	M_QuakeChooseQuitMessage ();

	LinePos = 0;
	LineTimes = 0;
	if (Game_HasPortals ())
	{
		LineText = CreditTextMP;
		MaxLines = MAX_LINES_MP;
	}
	else
	{
		LineText = CreditText;
		MaxLines = MAX_LINES;
	}
	LineTxt2 = false;
	SoundPlayed = false;
}


static void M_Quit_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
	case 'n':
	case 'N':
		/* The rows belong to this prompt; whatever is under it has not
		 * drawn its own yet. */
		m_confirm_hint_y = -1;
		if (wasInMenus)
		{
			m_state = m_quit_prevstate;
			m_entersound = true;
		}
		else
		{
			Key_SetDest (key_game);
			m_state = m_none;
			Sbar_Changed ();
		}
		break;

	case 'Y':
	case 'y':
	/* K_ENTER is what a gamepad A press arrives as (M_Keydown maps it), so
	 * this is the confirm side of the prompt for a controller-only player.
	 * Without it the Steam Deck could reach this prompt and cancel it with B
	 * but never answer yes, leaving no way to quit without plugging in a
	 * keyboard.  The cancel side already worked: B arrives as K_ESCAPE.
	 * uhexen2-4364. */
	case K_ENTER:
		/* No Key_SetDest (key_console) first: that only existed to dodge the
		 * confirmation check Host_Quit_f used to make, and the answer to the
		 * prompt is now the last word (GitHub #204). */
		Host_Quit_f ();
		break;

	default:
		break;
	}
}

static void M_Quit_Draw (void)
{
	int i, x, y, place, topy;
	qpic_t	*p;

	if (m_quakestyle)
	{
		M_QQuit_Draw ();
		return;
	}
	if (wasInMenus)
	{
		m_state = m_quit_prevstate;
		m_recursiveDraw = true;
		M_Draw ();
		m_state = m_quit;
		/* M_Draw leaves in CANVAS_DEFAULT.  Back to the menu canvas: the
		 * answer rows are click targets, and a click is tested in menu
		 * canvas units, so they have to be drawn in them. */
		GL_SetCanvas (CANVAS_MENU);
		m_canvas_active = true;
	}

	LinePos += host_frametime*1.75;
	if (LinePos > MaxLines + QUIT_SIZE + 2)
	{
		LinePos = 0;
		SoundPlayed = false;
		LineTimes++;
		if (LineTimes >= 2)
		{
			if (Game_HasPortals ())
			{
				MaxLines = MAX_LINES2_MP;
				LineText = Credit2TextMP;
#ifndef _NO_SOUND
				BGM_PlayCDtrack (12, false);
#endif
			}
			else
			{
				MaxLines = MAX_LINES2;
				LineText = Credit2Text;
			}
			LineTxt2 = true;
		}
	}

	y = 12;
	M_DrawTextBox (0, 0, 38, 23);

#define QUIT_CENTER(str)	((320 - (int)strlen(str) * 8) / 2)
	{
		const char *l0 = "Hexenwail " HW_VERSION;
		const char *l1 = "Hammer of Thyrion 1.5.10 by sezero";
		const char *l2 = "Hexen II 1.29 by Raven Software";
		const char *l3 = "with Shanjaq & Inky additions,";
		const char *l4 = "& many more contributors";
		const char *l5 = "for Wabbit";
		M_Print      (QUIT_CENTER(l0), y,      l0);
		M_PrintWhite (QUIT_CENTER(l1), y + 12, l1);
		M_PrintWhite (QUIT_CENTER(l2), y + 20, l2);
		M_PrintWhite (QUIT_CENTER(l3), y + 32, l3);
		M_PrintWhite (QUIT_CENTER(l4), y + 40, l4);
		M_PrintWhite (QUIT_CENTER(l5), y + 52, l5);
	}
#undef QUIT_CENTER
	y += 68;

	if (LinePos > 55 && !SoundPlayed && LineTxt2)
	{
		S_LocalSound ("rj/steve.wav");
		SoundPlayed = true;
	}
	topy = y;
	place = floor(LinePos);
	y -= floor((LinePos - place) * 8);
	for (i = 0; i < QUIT_SIZE; i++, y += 8)
	{
		if (i + place - QUIT_SIZE >= MaxLines)
			break;
		if (i + place < QUIT_SIZE)
			continue;

		if (LineText[i + place - QUIT_SIZE][0] == ' ')
			M_PrintWhite(24, y, LineText[i + place - QUIT_SIZE]);
		else
			M_Print(24, y, LineText[i + place - QUIT_SIZE]);
	}

	p = Draw_CachePic ("gfx/box_mm2.lmp");
	x = 24;
	y = topy - 8;
	for (i = 4; i < 38; i++, x += 8)
	{
		M_DrawPic(x, y, p);	// background at top for smooth scroll out
		M_DrawPic(x, y + (QUIT_SIZE*8) + 8, p);	// draw at bottom for smooth scroll in
	}

	/* The answer rows are click targets as wide as the longer hint and a
	 * column either side, like a confirmation's.  The second sits on the last
	 * row inside the box. */
	y += (QUIT_SIZE * 8) + 8;
	M_Prompt_DrawAnswers ((320 - (int)strlen(QUIT_HINT2) * 8) / 2 - 8,
			      (320 + (int)strlen(QUIT_HINT2) * 8) / 2 + 8,
			      y, QUIT_HINT1, QUIT_HINT2);
}

//=============================================================================
/* QUAKE MENUS (#1227)

Pure Quake (quake_modes[].quakemenus) has Quake's own menus, ported from
Ironwail's Quake/menu.c, origin/master d5979e289c788f24df5ede727a41386c864ca731
(2026-12-08): M_Main_Draw, M_SinglePlayer_Draw, M_Load_Draw/M_Save_Draw,
M_Options_Draw's layout, M_Help_Draw and M_DrawQuitMessage, with Quake's art,
conchars and box from the mounted PAK (menu_quake.c) and Quake's
misc/menuN.wav (M_LocalSound).  They are the same menu states as Hexen II's:
each screen's draw and key function hands over to the one here while
M_QuakeMenus says so, which keeps every way into a screen (menu_load,
togglemenu, `quit', Escape back from a submenu) landing on the right one.

Departures from Ironwail, all because this is Hexen II's client:
- A Mods row on the main menu always, under Options as Ironwail draws its
  own (the PAK's mainmenu.lmp has no such row, so it is printed large the
  way Ironwail prints it without the rerelease's menumods.lmp).  It opens
  Hexen II's Mods menu, the way back to Hexen II and the other modes.
- No Multiplayer: Quake's netplay is not something this mode offers yet,
  and Hexen II's multiplayer menus would start Hexen II's game.
- Options is Ironwail's page -- p_option.lmp, right-aligned names, "..."
  and the arrow cursor -- over Hexenwail's own submenus, which keep their
  look; the brightness, mouse and volume rows are theirs.
- Load and Save keep Hexen II's save directories (Quake's 12 slots, in the
  mode's gamedir), the erase key and its hint.
- Quake's conback stands behind the menus when nothing is loaded. */

#define	QMENU_CURSOR_X		54	/* M_DrawQuakeCursor's x */
#define	QMENU_TOP		32	/* the first row of a big-menu picture */

/* The cursor and the right-aligned options column: Ironwail's
 * OPTIONS_MIDPOS, and the arrow 20 to its left. */
#define	QOPT_MIDPOS		204
#define	QOPT_TOP		36	/* OPTIONS_LISTOFS */

static void M_QuakePic (int x, int y, const char *name)
{
	qpic_t	*p = MQ_CachePic (name);

	if (p)
		M_DrawTransPicCropped (x, y, p);
}

/* Ironwail's M_Main_Draw title: the plaque on the left, the title centred. */
static void M_QuakeTitle (const char *name)
{
	qpic_t	*p = MQ_CachePic (name);

	M_QuakePic (16, 4, "gfx/qplaque.lmp");
	if (p)
		M_DrawTransPicCropped ((320 - p->width) / 2, 4, p);
}

/* M_DrawQuakeCursor: the spinning Quake logo. */
static void M_QuakeCursor (int y)
{
	M_QuakePic (QMENU_CURSOR_X, y, va("gfx/menudot%i.lmp", (int)(realtime * 10) % 6 + 1));
}

static int M_QuakeHoverRow (int first, int height, int rows, int *cursor)
{
	int	row = M_MouseToMenuItem (menu_mouse_y, first, height, rows);

	if (row >= 0)
		*cursor = row;
	return row;
}

/* Nothing is loaded: Quake's console art behind the menu, as Quake's own
 * forced-up console puts it there. */
static qboolean M_QuakeBackdrop (void)
{
	qpic_t	*p;

	if (!M_QuakeMenus () || !(p = MQ_CachePic ("gfx/conback.lmp")))
		return false;
#if FULLSCREEN_INTERMISSIONS && (defined(GLQUAKE) || defined(WEBQUAKE))
	Draw_IntermissionPic (p);
#else
	Draw_Pic (0, 0, p);
#endif
	return true;
}

/* ---- main ---- */

enum
{
	QMAIN_SINGLEPLAYER,
	QMAIN_OPTIONS,
	QMAIN_MODS,
	QMAIN_HELP,
	QMAIN_QUIT,
	QMAIN_ITEMS
};

static int	m_qmain_cursor;

static void M_QMain_Draw (void)
{
	qpic_t	*p;

	M_QuakeTitle ("gfx/ttl_main.lmp");

	/* mainmenu.lmp is five 20-line rows: Single Player, Multiplayer,
	 * Options, Help/Ordering, Quit.  Multiplayer's is left out, and Mods
	 * goes in under Options. */
	if ((p = MQ_CachePicRows ("gfx/mainmenu.lmp", 0, 20)) != NULL)
		M_DrawTransPicCropped (72, QMENU_TOP, p);
	if ((p = MQ_CachePicRows ("gfx/mainmenu.lmp", 40, 20)) != NULL)
		M_DrawTransPicCropped (72, QMENU_TOP + 20, p);
	/* M_PrintEx (74, 32 + split + 1, 16, "MODS"): the coloured half */
	if ((p = MQ_BigText ("\xcd\xcf\xc4\xd3")) != NULL)
		M_DrawTransPicCropped (74, QMENU_TOP + 40 + 1, p);
	if ((p = MQ_CachePicRows ("gfx/mainmenu.lmp", 60, 52)) != NULL)
		M_DrawTransPicCropped (72, QMENU_TOP + 60, p);

	M_QuakeHoverRow (QMENU_TOP, 20, QMAIN_ITEMS, &m_qmain_cursor);
	M_QuakeCursor (QMENU_TOP + m_qmain_cursor * 20);
}

/* M_MousePress: a click lands on the row under it, as on Hexen II's. */
static qboolean M_QMain_MousePress (void)
{
	return M_QuakeHoverRow (QMENU_TOP, 20, QMAIN_ITEMS, &m_qmain_cursor) < 0;
}

static void M_QMain_Key (int key)
{
	switch (key)
	{
	case K_DOWNARROW:
		M_ThrottledSound ("raven/menu1.wav");
		if (++m_qmain_cursor >= QMAIN_ITEMS)
			m_qmain_cursor = 0;
		break;

	case K_UPARROW:
		M_ThrottledSound ("raven/menu1.wav");
		if (--m_qmain_cursor < 0)
			m_qmain_cursor = QMAIN_ITEMS - 1;
		break;

	case K_ENTER:
		m_entersound = true;
		switch (m_qmain_cursor)
		{
		case QMAIN_SINGLEPLAYER:
			M_Menu_SinglePlayer_f ();
			break;
		case QMAIN_OPTIONS:
			M_Menu_Options_f ();
			break;
		case QMAIN_MODS:
			M_Menu_Mods_f ();
			break;
		case QMAIN_HELP:
			M_Menu_Help_f ();
			break;
		case QMAIN_QUIT:
			M_Menu_Quit_f ();
			break;
		}
		break;
	}
}

/* ---- single player ---- */

#define	QSP_ITEMS	3	/* sp_menu.lmp: New Game, Load, Save */

static int	m_qsp_cursor;

static void M_QSinglePlayer_Draw (void)
{
	M_QuakeTitle ("gfx/ttl_sgl.lmp");
	M_QuakePic (72, QMENU_TOP, "gfx/sp_menu.lmp");
	M_QuakeHoverRow (QMENU_TOP, 20, QSP_ITEMS, &m_qsp_cursor);
	M_QuakeCursor (QMENU_TOP + m_qsp_cursor * 20);
}

static void M_QSinglePlayer_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_DOWNARROW:
		M_ThrottledSound ("raven/menu1.wav");
		if (++m_qsp_cursor >= QSP_ITEMS)
			m_qsp_cursor = 0;
		break;

	case K_UPARROW:
		M_ThrottledSound ("raven/menu1.wav");
		if (--m_qsp_cursor < 0)
			m_qsp_cursor = QSP_ITEMS - 1;
		break;

	case K_ENTER:
		m_entersound = true;
		switch (m_qsp_cursor)
		{
		case 0:
			/* Quake's start map: the hallways pick the skill, so
			 * no skill menu (M_ConfirmAction, M_QuakeStartMap) */
			m_enter_portals = 0;
			if (sv.active)
				M_Confirm (CONFIRM_NEWGAME,
					   "Are you sure you want to\nstart a new game?\n");
			else
				M_ConfirmAction (CONFIRM_NEWGAME);
			break;
		case 1:
			M_Menu_Load_f ();
			break;
		case 2:
			M_Menu_Save_f ();
			break;
		}
		break;
	}
}

/* ---- load / save: M_Load_Key and M_Save_Key do the work ---- */

static void M_QLoadSave_Draw (const char *title)
{
	qpic_t	*p = MQ_CachePic (title);
	int	i;

	if (p)
		M_DrawTransPicCropped ((320 - p->width) / 2, 4, p);
	for (i = 0; i < MAX_SAVEGAMES; i++)
		M_Print (16, QMENU_TOP + 8*i, m_filenames[i]);
	M_QuakeHoverRow (QMENU_TOP, 8, MAX_SAVEGAMES, &load_cursor);
	M_DrawCharacter (8, QMENU_TOP + load_cursor*8, 12 + ((int)(realtime*4) & 1));
	M_Print (16, QMENU_TOP + 8*MAX_SAVEGAMES + 8, "Del or Backspace erases this save");
}

/* ---- options ---- */

/* Ironwail's top Options page, row for row where Hexenwail has the setting:
 * no Live Preview, and Hexenwail's Display and Sound pages where Ironwail
 * has Display, Graphics and Interface.  The sliders set the same cvars, over
 * the same ranges, as the Display, Sound and Game pages' own. */
#define	QOPT_GAMMA	0
#define	QOPT_CONTRAST	1
#define	QOPT_MOUSESPEED	7
#define	QOPT_INVMOUSE	8
#define	QOPT_SNDVOL	9
#define	QOPT_MUSICVOL	10

#define	QOPT_SETTING	(-1)	/* a value on this page, not a submenu */
#define	QOPT_MODS	(-2)
#define	QOPT_SPACER	(-3)

typedef struct
{
	const char	*name;
	int		opt;		/* the Options action Enter runs, or QOPT_* */
} qoption_t;

static const qoption_t	qoptions[] =
{
	{ "Brightness",		QOPT_SETTING },	/* QOPT_GAMMA */
	{ "Contrast",		QOPT_SETTING },	/* QOPT_CONTRAST */
	{ "Display",		OPT_DISPLAY },
	{ "Sound",		OPT_SOUND },
	{ "",			QOPT_SPACER },
	{ "Key Setup",		OPT_CUSTOMIZE },
	{ "Controller",		OPT_GAMEPAD },
	{ "Mouse Speed",	QOPT_SETTING },	/* QOPT_MOUSESPEED */
	{ "Invert Mouse",	QOPT_SETTING },	/* QOPT_INVMOUSE */
	{ "Sound Volume",	QOPT_SETTING },	/* QOPT_SNDVOL */
	{ "Music Volume",	QOPT_SETTING },	/* QOPT_MUSICVOL */
	{ "Game",		OPT_GAME },
	{ "Mods",		QOPT_MODS },
	{ "",			QOPT_SPACER },
	{ "Console",		OPT_CONSOLE },
	{ "Reset All",		OPT_DEFAULTS },
};
#define	QOPT_ITEMS	((int)(sizeof(qoptions) / sizeof(qoptions[0])))

static int	m_qopt_cursor;

static qboolean M_QOption_Selectable (int i)
{
	return i >= 0 && i < QOPT_ITEMS && qoptions[i].opt != QOPT_SPACER;
}

/* Ironwail's M_DrawSlider.  It prints the value to the right of the bar
 * only when glcanvas.right leaves room, which a 320-wide canvas never does;
 * Hexenwail's menu canvas is always 320 wide, so the bar stands alone, as
 * Ironwail's does on a 4:3 screen. */
#define	M_QSlider(x, y, range)	M_DrawSlider ((x), (y), (range))

static void M_QOptions_DrawValue (int row, int y)
{
	const int	x = QOPT_MIDPOS;

	switch (row)
	{
	case QOPT_GAMMA:
		M_QSlider (x, y, (1.0f - v_gamma.value) / 0.7f);
		break;
	case QOPT_CONTRAST:
		M_QSlider (x, y, M_Display_Contrast () - 1.0f);
		break;
	case QOPT_MOUSESPEED:
		M_QSlider (x, y, (sensitivity.value - 1) / 10);
		break;
	case QOPT_INVMOUSE:
		M_DrawCheckbox (x, y, m_pitch.value < 0);
		break;
	case QOPT_SNDVOL:
		M_QSlider (x, y, sfxvolume.value);
		break;
	case QOPT_MUSICVOL:
		M_QSlider (x, y, bgmvolume.value);
		break;
	}
}

static void M_QOptions_Draw (void)
{
	int	i, y, hover;

	M_QuakeTitle ("gfx/p_option.lmp");

	for (i = 0, y = QOPT_TOP; i < QOPT_ITEMS; i++, y += 8)
	{
		if (qoptions[i].opt == QOPT_SPACER)
			continue;
		M_Print (QOPT_MIDPOS - 28 - 8 * (int)strlen (qoptions[i].name), y, qoptions[i].name);
		if (qoptions[i].opt == QOPT_SETTING)
			M_QOptions_DrawValue (i, y);
		else if (qoptions[i].opt != OPT_CONSOLE && qoptions[i].opt != OPT_DEFAULTS)
			M_Print (QOPT_MIDPOS - 4, y, "...");
	}

	hover = M_MouseToMenuItem (menu_mouse_y, QOPT_TOP, 8, QOPT_ITEMS);
	if (M_QOption_Selectable (hover))
		m_qopt_cursor = hover;
	/* M_DrawArrowCursor */
	M_DrawCharacter (QOPT_MIDPOS - 20, QOPT_TOP + 8 * m_qopt_cursor, 12 + ((int)(realtime*4) & 1));
}

/* M_AdjustSliders for this page's rows: the steps and clamps of the
 * Display, Sound and Game pages, which set the same cvars. */
static void M_QOptions_Adjust (int row, int dir)
{
	float	f;

	S_LocalSound ("raven/menu3.wav");
	switch (row)
	{
	case QOPT_GAMMA:
		f = CLAMP (0.3f, v_gamma.value - dir * 0.05f, 1.0f);
		Cvar_SetValue ("gamma", f);
		break;
	case QOPT_CONTRAST:
		f = CLAMP (1.0f, M_Display_Contrast () + dir * 0.05f, 2.0f);
		Cvar_SetValue ("contrast", f);
		break;
	case QOPT_MOUSESPEED:
		f = CLAMP (1.0f, sensitivity.value + dir * 0.5f, 11.0f);
		Cvar_SetValue ("sensitivity", f);
		break;
	case QOPT_INVMOUSE:
		Cvar_SetValue ("m_pitch", -m_pitch.value);
		break;
	case QOPT_SNDVOL:
		f = CLAMP (0.0f, sfxvolume.value + dir * 0.1f, 1.0f);
		Cvar_SetValue ("volume", f);
		break;
	case QOPT_MUSICVOL:
		f = CLAMP (0.0f, bgmvolume.value + dir * 0.1f, 1.0f);
		Cvar_SetValue ("bgmvolume", f);
		break;
	}
}

static void M_QOptions_Key (int key)
{
	int	dir = 0;
	int	opt = qoptions[m_qopt_cursor].opt;

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_ENTER:
		m_entersound = true;
		if (opt == QOPT_SETTING)
			M_QOptions_Adjust (m_qopt_cursor, 1);
		else if (opt == QOPT_MODS)
			M_Menu_Mods_f ();
		else if (opt >= 0)
			M_Options_Enter (opt);
		break;

	case K_LEFTARROW:
		if (opt == QOPT_SETTING)
			M_QOptions_Adjust (m_qopt_cursor, -1);
		break;

	case K_RIGHTARROW:
		if (opt == QOPT_SETTING)
			M_QOptions_Adjust (m_qopt_cursor, 1);
		break;

	case K_UPARROW:
		dir = -1;
		break;

	case K_DOWNARROW:
		dir = 1;
		break;
	}
	if (dir)
	{
		M_ThrottledSound ("raven/menu1.wav");
		do
		{
			m_qopt_cursor = (m_qopt_cursor + dir + QOPT_ITEMS) % QOPT_ITEMS;
		} while (!M_QOption_Selectable (m_qopt_cursor));
	}
}

/* ---- help: Quake's six pages ---- */

#define	QHELP_PAGES	6

static void M_QHelp_Draw (void)
{
	qpic_t	*p = MQ_CachePic (va("gfx/help%i.lmp", help_page));

	if (p)
		M_DrawPic (0, 0, p);
}

static void M_QHelp_Key (int key)
{
	if (help_page >= QHELP_PAGES)
		help_page = 0;
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_UPARROW:
	case K_RIGHTARROW:
	case K_ENTER:		/* Ironwail's K_MOUSE1: a click turns the page */
		m_entersound = true;
		if (++help_page >= QHELP_PAGES)
			help_page = 0;
		break;

	case K_DOWNARROW:
	case K_LEFTARROW:
		m_entersound = true;
		if (--help_page < 0)
			help_page = QHELP_PAGES - 1;
		break;
	}
}

/* ---- quit ---- */

static int	m_qquit_msg;
#define	QQUIT_PLAIN	8	/* "Leave QUAKE?", the one cl_confirmquit 1 asks */

static const char *const quake_quit_messages[] =
{
/* .........1.........2.... */
  "  Are you gonna quit    ",
  "  this game just like   ",
  "   everything else?     ",
  "                        ",

  " Milord, methinks that  ",
  "   thou art a lowly     ",
  " quitter. Is this true? ",
  "                        ",

  " Do I need to bust your ",
  "  face open for trying  ",
  "        to quit?        ",
  "                        ",

  " Man, I oughta smack you",
  "   for trying to quit!  ",
  "     Press Y to get     ",
  "      smacked out.      ",

  " Press Y to quit like a ",
  "   big loser in life.   ",
  "  Press N to stay proud ",
  "    and successful!     ",

  "   If you press Y to    ",
  "  quit, I will summon   ",
  "  Satan all over your   ",
  "      hard drive!       ",

  "  Um, Asmodeus dislikes ",
  " his children trying to ",
  " quit. Press Y to return",
  "   to your Tinkertoys.  ",

  "  If you quit now, I'll ",
  "  throw a blanket-party ",
  "   for you next time!   ",
  "                        ",

  "  Leave QUAKE?  ",
  "",
  "",
  "\xD9\x65s   \xCE\x6F",
};

/* M_ChooseQuitMessage: cl_confirmquit 2 is Quake's classic insults, 1 the
 * plain question. */
static void M_QuakeChooseQuitMessage (void)
{
	m_qquit_msg = (cl_confirmquit.value >= 2.f) ?
			(int)(realtime * (5.0 * 1.61803399)) & 7 : QQUIT_PLAIN;
}

/* The question's "Yes   No", Quake's line (index QQUIT_PLAIN's last), drawn
 * as two click targets the way M_Prompt_DrawAnswers draws Hexen II's.  The
 * hovered answer swaps to the other half of the font, as Hexen II's turns
 * from white to the question's face. */
static void M_QQuit_DrawAnswers (int y)
{
	const int	x = 160 - 8 * 5;	/* the 9-character line, centred */
	int		hover;

	m_confirm_hint_inline = true;
	m_confirm_hint_x0 = x - 8;
	m_confirm_hint_xmid = x + 36;	/* mid-gap */
	m_confirm_hint_x1 = x + 9 * 8 + 8;
	m_confirm_hint_y = y;
	hover = (ui_mouse.integer && M_Prompt_Aimed ()) ?
			M_Confirm_HitKey (M_PointerCanvasX (), M_PointerCanvasY ()) : 0;
	if (hover == 'y')
		M_PrintWhite (x, y, "\xD9\x65s");
	else
		M_Print (x, y, "\xD9\x65s");
	if (hover == 'n')
		M_PrintWhite (x + 6 * 8, y, "\xCE\x6F");
	else
		M_Print (x + 6 * 8, y, "\xCE\x6F");
}

static void M_QQuit_Draw (void)
{
	const char *const	*msg = quake_quit_messages + m_qquit_msg * 4;
	int			i, boxlen = 0;
	qboolean		inline_answers;

	if (wasInMenus)
	{
		m_state = m_quit_prevstate;
		m_recursiveDraw = true;
		M_Draw ();
		m_state = m_quit;
		GL_SetCanvas (CANVAS_MENU);
		m_canvas_active = true;
		m_quakestyle = true;	/* the nested M_Draw ended its own */
	}

	/* M_DrawQuitMessage.  M_DrawTextBox's width and lines are the inside;
	 * its x and y include the border.  The plain question already ends in
	 * its answers; Quake's insults get a row of them under the text, so a
	 * click has something to land on, and their box a row more. */
	for (i = 0; i < 4; i++)
		boxlen = q_max (boxlen, (int)strlen (msg[i]));
	boxlen = (boxlen + 1) & ~1;
	inline_answers = (m_qquit_msg == QQUIT_PLAIN);
	M_DrawTextBox (160 - 4 * (boxlen + 2), 76, boxlen, inline_answers ? 5 : 6);
	for (i = 0; i < 4; i++)
	{
		if (inline_answers && i == 3)
			break;
		M_Print (160 - 8 * (((int)strlen (msg[i]) + 1) >> 1), 88 + i * 8, msg[i]);
	}
	M_QQuit_DrawAnswers (inline_answers ? 88 + 3 * 8 : 88 + 4 * 8);
}

//=============================================================================

static int	lanConfig_cursor = -1;
static const int	lanConfig_cursor_table[] = {100, 120, 140, 172};
#define NUM_LANCONFIG_CMDS	4

static int	lanConfig_port;
static char	lanConfig_portname[6];
static char	lanConfig_joinname[30];

static void M_Menu_LanConfig_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_lanconfig;
	m_entersound = true;
	if (lanConfig_cursor == -1)
	{
		if (JoiningGame && TCPIPConfig)
			lanConfig_cursor = 2;
		else
			lanConfig_cursor = 1;
	}
	if (StartingGame && lanConfig_cursor >= 2)
		lanConfig_cursor = 1;
	lanConfig_port = DEFAULTnet_hostport;
	q_snprintf(lanConfig_portname, sizeof(lanConfig_portname), "%d", lanConfig_port);

	m_return_onerror = false;
	m_return_reason[0] = 0;

	setup_class = Game_SetupClass (cl_playerclass.integer) - 1;
}


static void M_LanConfig_Draw (void)
{
	int	basex;
	const char	*startJoin;
	const char	*protocol;

	ScrollTitle("gfx/menu/title4.lmp");
	basex = 48;

	if (StartingGame)
		startJoin = "New Game";
	else
		startJoin = "Join Game";
	protocol = "TCP/IP";
	M_Print (basex, 60, va ("%s - %s", startJoin, protocol));
	basex += 8;

	M_Print (basex, 80, "Address:");
	M_Print (basex+9*8, 80, my_tcpip_address);

	M_Print (basex, lanConfig_cursor_table[0], "Port");
	M_DrawTextBox (basex+8*8, lanConfig_cursor_table[0]-8, 6, 1);
	M_Print (basex+9*8, lanConfig_cursor_table[0], lanConfig_portname);

	if (JoiningGame)
	{
		M_Print (basex, lanConfig_cursor_table[1], "Class:");
		M_Print (basex+8*7, lanConfig_cursor_table[1], game_classes[setup_class].name);

		M_Print (basex, lanConfig_cursor_table[2], "Search for local games...");
		M_Print (basex, 156, "Join game at:");
		M_DrawTextBox (basex, lanConfig_cursor_table[3]-8, 30, 1);
		M_Print (basex+8, lanConfig_cursor_table[3], lanConfig_joinname);
	}
	else
	{
		M_DrawTextBox (basex, lanConfig_cursor_table[1]-8, 2, 1);
		M_Print (basex+8, lanConfig_cursor_table[1], "OK");
	}

	{
		int items = JoiningGame ? NUM_LANCONFIG_CMDS : 2;
		int h = M_MouseToTableItem (menu_mouse_y, lanConfig_cursor_table, items, 0, 8);
		if (h >= 0)
			lanConfig_cursor = h;
	}

	M_DrawCharacter (basex-8, lanConfig_cursor_table [lanConfig_cursor], 12+((int)(realtime*4)&1));

	if (lanConfig_cursor == 0)
		M_DrawCharacter (basex+9*8 + 8*strlen(lanConfig_portname), lanConfig_cursor_table [0], 10+((int)(realtime*4)&1));

	if (lanConfig_cursor == 3)
		M_DrawCharacter (basex+8 + 8*strlen(lanConfig_joinname), lanConfig_cursor_table [3], 10+((int)(realtime*4)&1));

	if (*m_return_reason)
		M_PrintWhite (basex, 192, m_return_reason);
}


static void M_JoinServer (const char *address)
{
	/* Only the qsocket menus return on failure. The HW menus report
	 * connection errors on the console. */
	if (m_state == m_lanconfig || m_state == m_slist)
	{
		m_return_state = m_state;
		m_return_onerror = true;
	}
	Key_SetDest (key_game);
	m_state = m_none;
	Cbuf_AddText (va ("connect \"%s\"\n", address));
}

static void M_LanConfig_Key (int key)
{
	int		l;

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Net_f ();
		break;

	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		/* Hosting has only the port and OK rows. */
		lanConfig_cursor = M_NetworkRow (lanConfig_cursor, key,
				JoiningGame ? NUM_LANCONFIG_CMDS : 2);
		break;

	case K_ENTER:
		if ((JoiningGame && lanConfig_cursor <= 1) ||
		    (!JoiningGame && lanConfig_cursor == 0))
			break;

		m_entersound = true;
		if (JoiningGame)
			Cbuf_AddText ( va ("playerclass %d\n", setup_class+1) );

		M_ConfigureNetSubsystem ();

		if ((JoiningGame && lanConfig_cursor == 2) ||
		    (!JoiningGame && lanConfig_cursor == 1))
		{
			if (StartingGame)
			{
				M_Menu_GameOptions_f ();
				break;
			}
			M_Menu_Search_f();
			break;
		}

		if (lanConfig_cursor == 3)
			M_JoinServer (lanConfig_joinname);
		break;

	case K_LEFTARROW:
		if (lanConfig_cursor != 1 || !JoiningGame)
			break;

		S_LocalSound ("raven/menu3.wav");
		setup_class = Game_NextClass (setup_class + 1, -1, Game_ClassLimit (true)) - 1;
		break;

	case K_RIGHTARROW:
		if (lanConfig_cursor != 1 || !JoiningGame)
			break;

		S_LocalSound ("raven/menu3.wav");
		setup_class = Game_NextClass (setup_class + 1, 1, Game_ClassLimit (true)) - 1;
		break;

	default:
		if (lanConfig_cursor == 3)
			M_EditNetworkField (lanConfig_joinname, sizeof(lanConfig_joinname), key);
		else if (lanConfig_cursor == 0 && (key == K_BACKSPACE || (key >= '0' && key <= '9')))
			M_EditNetworkField (lanConfig_portname, sizeof(lanConfig_portname), key);
		break;
	}

	l =  atoi(lanConfig_portname);
	if (l > 65535)
		l = lanConfig_port;
	else
		lanConfig_port = l;
	q_snprintf(lanConfig_portname, sizeof(lanConfig_portname), "%d", lanConfig_port);
}

//=============================================================================
/* GAME OPTIONS MENU */

static const struct
{
	const char	*name;
	const char	*description;
} levels[] =
{
	{"demo1", "Blackmarsh"},			// 0
	{"demo2", "Barbican"},				// 1

	{"ravdm1", "Deathmatch 1"},			// 2

	{"demo1","Blackmarsh"},				// 3
	{"demo2","Barbican"},				// 4
	{"demo3","The Mill"},				// 5
	{"village1","King's Court"},			// 6
	{"village2","Inner Courtyard"},			// 7
	{"village3","Stables"},				// 8
	{"village4","Palace Entrance"},			// 9
	{"village5","The Forgotten Chapel"},		// 10
	{"rider1a","Famine's Domain"},			// 11

	{"meso2","Plaza of the Sun"},			// 12
	{"meso1","The Palace of Columns"},		// 13
	{"meso3","Square of the Stream"},		// 14
	{"meso4","Tomb of the High Priest"},		// 15
	{"meso5","Obelisk of the Moon"},		// 16
	{"meso6","Court of 1000 Warriors"},		// 17
	{"meso8","Bridge of Stars"},			// 18
	{"meso9","Well of Souls"},			// 19

	{"egypt1","Temple of Horus"},			// 20
	{"egypt2","Ancient Temple of Nefertum"},	// 21
	{"egypt3","Temple of Nefertum"},		// 22
	{"egypt4","Palace of the Pharaoh"},		// 23
	{"egypt5","Pyramid of Anubis"},			// 24
	{"egypt6","Temple of Light"},			// 25
	{"egypt7","Shrine of Naos"},			// 26
	{"rider2c","Pestilence's Lair"},		// 27

	{"romeric1","The Hall of Heroes"},		// 28
	{"romeric2","Gardens of Athena"},		// 29
	{"romeric3","Forum of Zeus"},			// 30
	{"romeric4","Baths of Demetrius"},		// 31
	{"romeric5","Temple of Mars"},			// 32
	{"romeric6","Coliseum of War"},			// 33
	{"romeric7","Reflecting Pool"},			// 34

	{"cath","Cathedral"},				// 35
	{"tower","Tower of the Dark Mage"},		// 36
	{"castle4","The Underhalls"},			// 37
	{"castle5","Eidolon's Ordeal"},			// 38
	{"eidolon","Eidolon's Lair"},			// 39

	{"ravdm1","Atrium of Immolation"},		// 40
	{"ravdm2","Total Carnage"},			// 41
	{"ravdm3","Reckless Abandon"},			// 42
	{"ravdm4","Temple of RA"},			// 43
	{"ravdm5","Tom Foolery"},			// 44

	{"ravdm1", "Deathmatch 1"},			// 45

//OEM
	{"demo1","Blackmarsh"},				// 46
	{"demo2","Barbican"},				// 47
	{"demo3","The Mill"},				// 48
	{"village1","King's Court"},			// 49
	{"village2","Inner Courtyard"},			// 50
	{"village3","Stables"},				// 51
	{"village4","Palace Entrance"},			// 52
	{"village5","The Forgotten Chapel"},		// 53
	{"rider1a","Famine's Domain"},			// 54

//Mission Pack
	{"keep1",	"Eidolon's Lair"},		// 55
	{"keep2",	"Village of Turnabel"},		// 56
	{"keep3",	"Duke's Keep"},			// 57
	{"keep4",	"The Catacombs"},		// 58
	{"keep5",	"Hall of the Dead"},		// 59

	{"tibet1",	"Tulku"},			// 60
	{"tibet2",	"Ice Caverns"},			// 61
	{"tibet3",	"The False Temple"},		// 62
	{"tibet4",	"Courtyards of Tsok"},		// 63
	{"tibet5",	"Temple of Kalachakra"},	// 64
	{"tibet6",	"Temple of Bardo"},		// 65
	{"tibet7",	"Temple of Phurbu"},		// 66
	{"tibet8",	"Palace of Emperor Egg Chen"},	// 67
	{"tibet9",	"Palace Inner Chambers"},	// 68
	{"tibet10",	"The Inner Sanctum of Praevus"},// 69
};

static const struct
{
	const char	*description;
	int		firstLevel;
	int		levels;
} episodes[] =
{
	// Demo
	{"Demo", 0, 2},
	{"Demo Deathmatch", 2, 1},

	// Registered
	{"Village", 3, 9},
	{"Meso", 12, 8},
	{"Egypt", 20, 8},
	{"Romeric", 28, 7},
	{"Cathedral", 35, 5},

	{"MISSION PACK", 55, 15},

	{"Deathmatch", 40, 5},

	// OEM
	{"Village", 46, 9},
	{"Deathmatch", 45, 1},
};

#define OEM_START 9
#define REG_START 2
#define MP_START 7
#define DM_START 8

static int	startepisode;
static int	startlevel;
static int	maxplayers;
//static qboolean m_serverInfoMessage = false;
//static double	m_serverInfoMessageTime;

static const int	gameoptions_cursor_table[] = {40, 56, 64, 72, 80, 88, 96, 104, 112, 128, 136};
#define	NUM_GAMEOPTIONS	11
static int	gameoptions_cursor;

static void M_Menu_GameOptions_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_gameoptions;
	m_entersound = true;
	if (maxplayers == 0)
		maxplayers = svs.maxclients;
	if (maxplayers < 2)
		maxplayers = svs.maxclientslimit;

	setup_class = Game_SetupClass (cl_playerclass.integer) - 1;

	if (oem.integer)
	{
		if (startepisode < OEM_START || startepisode > OEM_START+1)
			startepisode = OEM_START;
		if (coop.integer)
			startepisode = OEM_START;
	}
	else if (registered.integer)
	{
		if (startepisode < REG_START || startepisode >= OEM_START)
			startepisode = REG_START;
		else if (startepisode == MP_START && !Game_HasPortals ())
			startepisode = REG_START;
		if (coop.integer && startepisode == DM_START)
			startepisode = REG_START;
	}
	else	// demo
	{
		if (startepisode < 0 || startepisode > 1)
			startepisode = 0;
		if (coop.integer)
			startepisode = 0;
	}

	if (coop.integer)
	{
		startlevel = 0;
		if (gameoptions_cursor >= NUM_GAMEOPTIONS-1)
			gameoptions_cursor = 0;
	}
}

static void M_GameOptions_Draw (void)
{
	ScrollTitle("gfx/menu/title4.lmp");

	M_DrawTextBox (152+8, 60, 10, 1);
	M_Print (160+8, 68, "begin game");

//	we use 17 character option titles. the second increment
//	to the x offset is: (17 - strlen(option_title)) * 8
	M_Print (0+8 + 6*8, 84, "Max players");
	M_Print (160+8, 84, va("%i", maxplayers) );

	M_Print (0+8 + 8*8, 92, "Game Type");
	if (coop.integer)
		M_Print (160+8, 92, "Cooperative");
	else
		M_Print (160+8, 92, "Deathmatch");

	M_Print (0+8 + 9*8, 100, "Teamplay");
	{
		const char	*msg;

		switch (teamplay.integer)
		{
			case 1:
				msg = "No Friendly Fire";
				break;
			case 2:
				msg = "Friendly Fire";
				break;
			default:
				msg = "Off";
				break;
		}
		M_Print (160+8, 100, msg);
	}

	M_Print (0+8 + 12*8, 108, "Class");
	M_Print (160+8, 108, game_classes[setup_class].name);

	M_Print (0+8 + 7*8, 116, "Difficulty");

	M_Print (160+8, 116, game_classes[setup_class].difficulty[skill.integer]);

	M_Print (0+8 + 7*8, 124, "Frag Limit");
	if (fraglimit.integer == 0)
		M_Print (160+8, 124, "none");
	else
		M_Print (160+8, 124, va("%i frags", fraglimit.integer));

	M_Print (0+8 + 7*8, 132, "Time Limit");
	if (timelimit.integer == 0)
		M_Print (160+8, 132, "none");
	else
		M_Print (160+8, 132, va("%i minutes", timelimit.integer));

	M_Print (0+8 + 5*8, 140, "Random Class");
	if (randomclass.integer)
		M_Print (160+8, 140, "on");
	else
		M_Print (160+8, 140, "off");

	M_Print (0+8 + 10*8, 156, "Episode");
	M_Print (160+8, 156, episodes[startepisode].description);

	M_Print (0+8 + 12*8, 164, "Level");
	M_Print (160+8, 164, levels[episodes[startepisode].firstLevel + startlevel].name);
	M_Print (96, 180, levels[episodes[startepisode].firstLevel + startlevel].description);

	{
		int h = M_MouseToTableItem (menu_mouse_y, gameoptions_cursor_table, NUM_GAMEOPTIONS, 28, 8);
		if (h >= 0)
			gameoptions_cursor = h;
	}

// line cursor
	M_DrawCharacter (172-16, gameoptions_cursor_table[gameoptions_cursor]+28, 12+((int)(realtime*4)&1));

/*	rjr
	if (m_serverInfoMessage)
	{
		if ((realtime - m_serverInfoMessageTime) < 5.0)
		{
			x = (320-26*8)/2;
			M_DrawTextBox (x, 138, 24, 4);
			x += 8;
			M_Print (x, 146, "  More than 4 players   ");
			M_Print (x, 154, " requires using command ");
			M_Print (x, 162, "line parameters; please ");
			M_Print (x, 170, "   see techinfo.txt.    ");
		}
		else
		{
			m_serverInfoMessage = false;
		}
	}*/
}


static void M_NetStart_Change (int dir)
{
	int	val;
	switch (gameoptions_cursor)
	{
	case 1:
		maxplayers += dir;
		if (maxplayers > svs.maxclientslimit)
		{
			maxplayers = svs.maxclientslimit;
		//	m_serverInfoMessage = true;
		//	m_serverInfoMessageTime = realtime;
		}
		if (maxplayers < 2)
			maxplayers = 2;
		break;

	case 2:
		if (coop.integer)
		{
			Cvar_Set ("coop", "0");
			break;
		}
		Cvar_Set ("coop", "1");
		startlevel = 0;
		if (startepisode == 1)
			startepisode = 0;
		else if (startepisode == DM_START)
			startepisode = REG_START;
		else if (startepisode == OEM_START+1)
			startepisode = OEM_START;
		break;

	case 3:
		val = teamplay.integer + dir;
		if (val > 2)
			val = 0;
		else if (val < 0)
			val = 2;
		Cvar_SetValue ("teamplay", val);
		break;

	case 4:
		setup_class = Game_NextClass (setup_class + 1, dir, Game_ClassLimit (true)) - 1;
		break;

	case 5:
		val = skill.integer + dir;
		if (val > 3)
			val = 0;
		else if (val < 0)
			val = 3;
		Cvar_SetValue ("skill", val);
		break;

	case 6:
		val = fraglimit.integer + dir*10;
		if (val > 100)
			val = 0;
		else if (val < 0)
			val = 100;
		Cvar_SetValue ("fraglimit", val);
		break;

	case 7:
		val = timelimit.integer + dir*5;
		if (val > 60)
			val = 0;
		else if (val < 0)
			val = 60;
		Cvar_SetValue ("timelimit", val);
		break;

	case 8:
		Cvar_Set ("randomclass", randomclass.integer ? "0" : "1");
		break;

	case 9:
		if (registered.integer)
		{
			startepisode += dir;
			startlevel = 0;
			if (startepisode > DM_START)
				startepisode = REG_START;
			else
			{
				if (startepisode == MP_START && !Game_HasPortals ())
					startepisode += dir;
				if (coop.integer && startepisode == DM_START)
					startepisode = (dir > 0) ? REG_START : (Game_HasPortals () ? MP_START : MP_START-1);
				if (startepisode < REG_START)
					startepisode = (coop.integer) ? (Game_HasPortals () ? MP_START : MP_START-1) : DM_START;
			}
		}
		else if (oem.integer)
		{
			if (!coop.integer)
			{
				startepisode = (startepisode != OEM_START) ? OEM_START : OEM_START+1;
				startlevel = 0;
			}
		}
		else	// demo version
		{
			if (!coop.integer)
			{
				startepisode = (startepisode != 0) ? 0 : 1;
				startlevel = 0;
			}
		}
		break;

	case 10:
		if (coop.integer)
		{
			startlevel = 0;
			break;
		}
		startlevel += dir;

		if (startlevel < 0)
			startlevel = episodes[startepisode].levels - 1;
		else if (startlevel >= episodes[startepisode].levels)
			startlevel = 0;
		break;
	}
}

static void M_GameOptions_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Net_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		gameoptions_cursor--;
		if (gameoptions_cursor < 0)
		{
			gameoptions_cursor = NUM_GAMEOPTIONS-1;
			if (coop.integer)
				gameoptions_cursor--;
		}
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		gameoptions_cursor++;
		if (coop.integer)
		{
			if (gameoptions_cursor >= NUM_GAMEOPTIONS-1)
				gameoptions_cursor = 0;
		}
		else
		{
			if (gameoptions_cursor >= NUM_GAMEOPTIONS)
				gameoptions_cursor = 0;
		}
		break;

	case K_LEFTARROW:
		if (gameoptions_cursor == 0)
			break;
		S_LocalSound ("raven/menu3.wav");
		M_NetStart_Change (-1);
		break;

	case K_RIGHTARROW:
		if (gameoptions_cursor == 0)
			break;
		S_LocalSound ("raven/menu3.wav");
		M_NetStart_Change (1);
		break;

	case K_ENTER:
		S_LocalSound ("raven/menu2.wav");
		if (gameoptions_cursor == 0)
		{
			if (sv.active)
				Cbuf_AddText ("disconnect\n");
			Cbuf_AddText ( va ("playerclass %d\n", setup_class+1) );
			Cbuf_AddText ("listen 0\n");	// so host_netport will be re-examined
			Cbuf_AddText ( va ("maxplayers %d\n", maxplayers) );
			SCR_BeginLoadingPlaque ();

			Cbuf_AddText ( va ("map %s\n", levels[episodes[startepisode].firstLevel + startlevel].name) );

			return;
		}

		M_NetStart_Change (1);
		break;
	}
}

//=============================================================================
/* SEARCH MENU */

static qboolean	searchComplete = false;
static double	searchCompleteTime;

static void M_Menu_Search_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_search;
	m_entersound = false;
	slistSilent = true;
	slistLocal = false;
	searchComplete = false;
	NET_Slist_f();
}


/*
=============================================================================

MAPS BROWSER MENU -- Ironwail's M_Menu_Maps_f / ExtraMaps (uhexen2-a5nn.13)

Loading a third-party map used to mean knowing its bsp name and typing
`map <name>` at the console.  This lists what is installed, by title rather
than by filename, which is the difference between a browsable list and a
directory dump.

Titles come from each map's worldspawn "message" via FS_GetMapTitle; a map
without one, or one we cannot read, is listed under its filename rather than
hidden.  The scan itself is the one maplist and randmap already use, so this
adds a view, not a second enumeration.

Structurally this is M_Mods_* with the parts it does not need removed: no
separator row, no unselectable rows, no per-row toggle.  The cursor and the
scroll offset index maps_view, never maps_list -- same rule as the mods menu,
and for the same reason (uhexen2-8uc1).

=============================================================================
*/

#define	MAPS_MAX		1024
#define	MAPS_LIST_TOP		60
#define	MAPS_LIST_X		32
#define	MAPS_CURSOR_X		24
#define	MAPS_SCROLLBAR_X	284
#define	MAPS_FOOTER_RESERVE	24	/* px below the list: search line */
#define	MAPS_TAG_RIGHT		280
#define	MAPS_LABEL_MAX		28	/* characters between MAPS_LIST_X and the tag */

typedef struct
{
	char		name[MAX_QPATH];	/* bsp basename -- what `map' takes */
	char		title[64];		/* worldspawn message, "" if none */
	qboolean	is_start;
} mapentry_t;

static void M_Maps_OpenSkill (const mapentry_t *e);

static mapentry_t	maps_list[MAPS_MAX];
static int	maps_count;
static int	maps_view[MAPS_MAX];
static int	maps_view_count;
static int	maps_cursor;		/* index into maps_view */
static int	maps_top;		/* first visible view row */
static qboolean	maps_truncated;

/* A start map is where you enter an episode, so it is worth pointing at in a
 * list of eighty.  "start" and "startNN" are the community convention Ironwail
 * encodes (ExtraMaps_IsStart); demo1 is here because it is Hexen II's own
 * campaign entry -- New Game runs exactly `map demo1' (menu.c:887). */
static qboolean M_Maps_IsStart (const char *name)
{
	int	i;

	if (!q_strcasecmp (name, "demo1"))
		return true;
	if (q_strncasecmp (name, "start", 5) != 0)
		return false;
	for (i = 5; name[i]; i++)
	{
		if (name[i] < '0' || name[i] > '9')
			return false;
	}
	return true;
}

/*
Hexen II keeps level titles in strings.txt and puts only the INDEX in
worldspawn's message -- "325", not "The Cathedral".  Quake stores the text,
which is why this step has no counterpart in Ironwail's ExtraMaps and why a
straight port of it lists a column of three-digit numbers.

The engine's own table (Host_LoadStrings / Host_GetString) is NOT usable
here.  It is loaded when a map spawns or the mission pack intro starts,
not in Host_Init, so at the main menu, which is exactly where you browse
for a map to load, host_string_count is 0.  Calling
Host_LoadStrings from the menu to fix that would be worse: it allocates on
the hunk, which the next map load resets underneath it, and it Host_Errors on
a missing file, which is not an acceptable way for a menu to behave.

So the menu takes its own malloc'd copy for each scan.  Preview the requested
language without changing the active map's table or its companion tables.
*/
static char	*maps_strings;		/* strings.txt, newlines -> NUL */
static char	**maps_string_line;
static int	maps_string_count;

static void M_Maps_FreeStrings (void)
{
	if (maps_string_line)
	{
		free (maps_string_line);
		maps_string_line = NULL;
	}
	if (maps_strings)
	{
		free (maps_strings);
		maps_strings = NULL;
	}
	maps_string_count = 0;
}

static void M_Maps_LoadStrings (void)
{
	char	*p;
	int	n, i;

	M_Maps_FreeStrings ();

	maps_strings = CL_LoadGameStrings (true);
	if (!maps_strings)
		return;		/* no titles; rows fall back to filenames */

	/* Count lines, then index them.  Both CR and LF terminate a line and a
	 * CRLF pair must not count twice, which is the same rule
	 * Host_LoadStrings applies. */
	n = 1;
	for (p = maps_strings; *p; p++)
	{
		if (*p == '\r' || *p == '\n')
		{
			if (p[0] == '\r' && p[1] == '\n')
				p++;
			n++;
		}
	}

	maps_string_line = (char **) malloc (sizeof(char *) * (size_t)n);
	if (!maps_string_line)
	{
		M_Maps_FreeStrings ();
		return;
	}

	i = 0;
	maps_string_line[i++] = maps_strings;
	for (p = maps_strings; *p && i < n; p++)
	{
		if (*p == '\r' || *p == '\n')
		{
			qboolean crlf = (p[0] == '\r' && p[1] == '\n');
			*p = '\0';
			if (crlf)
				*(++p) = '\0';
			maps_string_line[i++] = p + 1;
		}
	}
	maps_string_count = i;
}

/*
Third-party maps write a literal title as often as an index, so a message
that is not all digits is taken at face value.  An index outside the table
yields no title and the row falls back to its filename.
*/
static void M_Maps_ResolveTitle (const char *raw, char *out, size_t outsize)
{
	int	i, idx;

	out[0] = '\0';
	if (!raw || !*raw)
		return;

	for (i = 0; raw[i]; i++)
	{
		if (raw[i] < '0' || raw[i] > '9')
		{
			q_strlcpy (out, raw, outsize);
			return;
		}
	}

	idx = atoi (raw);
	if (idx < 0 || idx >= maps_string_count || !maps_string_line)
		return;
	q_strlcpy (out, maps_string_line[idx], outsize);
}

static void M_ScanMaps (void)
{
	int	i, n;
	char	raw[64];

	maps_count = 0;
	maps_truncated = false;

	M_Maps_LoadStrings ();

	n = FS_BuildMapList (NULL);
	for (i = 0; i < n; i++)
	{
		const char	*name = FS_MapListName (i);
		mapentry_t	*e;

		if (!name || !*name)
			continue;
		if (maps_count >= MAPS_MAX)
		{
			maps_truncated = true;
			break;
		}
		e = &maps_list[maps_count++];
		q_strlcpy (e->name, name, sizeof(e->name));
		e->is_start = M_Maps_IsStart (e->name);
		/* One bsp header read per map.  Only the entity lump's head is
		 * touched, and this runs once when the menu opens, not per frame. */
		if (FS_GetMapTitle (e->name, raw, sizeof(raw)))
			M_Maps_ResolveTitle (raw, e->title, sizeof(e->title));
		else
			e->title[0] = '\0';
	}

	FS_FreeNameList ();
	M_Maps_FreeStrings ();

	if (maps_truncated)
		Con_Printf ("maps menu: more than %d maps installed, listing the first %d\n",
			    MAPS_MAX, MAPS_MAX);
}

/* What the row shows: the title when the map has one, the filename otherwise.
 * Ironwail lists the message for the same reason -- "Blackmarsh" is findable,
 * "demo1" is not. */
static const char *M_Maps_Label (const mapentry_t *e)
{
	static char	buf[MAPS_LABEL_MAX + 1];
	const char	*src = e->title[0] ? e->title : e->name;

	q_strlcpy (buf, src, sizeof(buf));
	return buf;
}

static int M_Maps_VisibleRows (void)
{
	int	rows = (200 - MAPS_LIST_TOP - MAPS_FOOTER_RESERVE) / 8;

	if (rows < 4)
		rows = 4;
	return rows;
}

static void M_Maps_BuildView (void)
{
	int	i;

	maps_view_count = 0;
	for (i = 0; i < maps_count; i++)
	{
		/* filter on both, so a tester who knows either the title or the
		 * bsp name finds the row */
		if (M_Filter_Active() &&
		    !M_Filter_Matches(maps_list[i].title) &&
		    !M_Filter_Matches(maps_list[i].name))
			continue;
		maps_view[maps_view_count++] = i;
	}

	if (maps_cursor >= maps_view_count)
		maps_cursor = maps_view_count - 1;
	if (maps_cursor < 0)
		maps_cursor = 0;
}

static void M_Maps_EnsureVisible (void)
{
	int	visible = M_Maps_VisibleRows ();

	if (maps_cursor < maps_top)
		maps_top = maps_cursor;
	else if (maps_cursor >= maps_top + visible)
		maps_top = maps_cursor - visible + 1;
	if (maps_top > maps_view_count - visible)
		maps_top = maps_view_count - visible;
	if (maps_top < 0)
		maps_top = 0;
}

static void M_Maps_ClampCursor (void)
{
	if (maps_view_count <= 0)
	{
		maps_cursor = 0;
		maps_top = 0;
		return;
	}
	if (maps_cursor >= maps_view_count)
		maps_cursor = maps_view_count - 1;
	if (maps_cursor < 0)
		maps_cursor = 0;
	M_Maps_EnsureVisible ();
}

static void M_Maps_FilterChanged (void)
{
	M_Maps_BuildView ();
	maps_cursor = 0;
	maps_top = 0;
	M_Maps_ClampCursor ();
}

static void M_Menu_Maps_f (void)
{
	int	i;

	Key_SetDest (key_menu);
	m_state = m_maps;
	m_entersound = true;

	/* the search buffer is shared with the other filtered submenus */
	M_Filter_Clear ();

	M_ScanMaps ();
	M_Maps_BuildView ();

	/* open on the running map when there is one, so the list is a place you
	 * can orient yourself rather than always starting at the top */
	maps_cursor = 0;
	if (cl.worldmodel && cls.state == ca_active)
	{
		char	cur[MAX_QPATH];

		COM_FileBase (cl.worldmodel->name, cur, sizeof(cur));
		for (i = 0; i < maps_view_count; i++)
		{
			if (!q_strcasecmp (maps_list[maps_view[i]].name, cur))
			{
				maps_cursor = i;
				break;
			}
		}
	}
	maps_top = 0;
	M_Maps_ClampCursor ();
}

static menu_scrollbar_t	maps_sb;
static int		maps_grab_offset;

static void M_Maps_ScrollTo (int top)
{
	int	visible = M_Maps_VisibleRows ();

	maps_top = MenuScrollbar_ClampTop (top, maps_view_count, visible);
	if (maps_cursor < maps_top)
		maps_cursor = maps_top;
	else if (maps_cursor >= maps_top + visible)
		maps_cursor = maps_top + visible - 1;
	if (maps_cursor >= maps_view_count && maps_view_count > 0)
		maps_cursor = maps_view_count - 1;
}

static qboolean M_Maps_MousePress (void)
{
	int	vx = M_PointerCanvasX ();
	int	vy = M_PointerCanvasY ();
	int	visible = M_Maps_VisibleRows ();
	int	nrows = maps_view_count - maps_top;
	int	hit, row;

	if (nrows > visible)
		nrows = visible;
	if (vx >= MAPS_SCROLLBAR_X - 4 && vx < MAPS_SCROLLBAR_X + 8 + 4)
	{
		hit = MenuScrollbar_HitTest (&maps_sb, vy);
		if (hit != MENU_SCROLLBAR_MISS)
		{
			if (hit == MENU_SCROLLBAR_THUMB)
			{
				m_grab = MGRAB_SCROLLBAR;
				m_grab_state = m_maps;
				maps_grab_offset = vy - maps_sb.thumb_y;
				return true;
			}
			S_LocalSound ("raven/menu1.wav");
			M_Maps_ScrollTo (MenuScrollbar_PageTop (&maps_sb, maps_top, hit));
			return true;
		}
	}
	if (!MenuPointer_OnCanvas (vx) || vy < MAPS_LIST_TOP)
		return true;
	row = (vy - MAPS_LIST_TOP) / 8;
	if (row < 0 || row >= nrows)
		return true;
	maps_cursor = maps_top + row;
	return false;
}

static void M_Maps_DragScrollbar (void)
{
	int	top = MenuScrollbar_DragTop (&maps_sb, maps_top, M_PointerCanvasY (),
					     maps_grab_offset);

	if (top != maps_top)
	{
		M_Maps_ScrollTo (top);
		M_MouseSound ("raven/menu1.wav");
	}
}

static void M_Maps_MouseHover (int nrows)
{
	int	vy, k;

	if (!menu_mouse_moved || m_grab != MGRAB_NONE)
		return;

	vy = M_ScreenYToCanvasY (menu_mouse_y);
	for (k = 0; k < nrows; k++)
	{
		int y = MAPS_LIST_TOP + k * 8;
		if (vy >= y && vy < y + 8)
		{
			maps_cursor = maps_top + k;
			M_HoverSound (maps_cursor);
			return;
		}
	}
	M_HoverSound (-1);
}

static void M_Maps_Draw (void)
{
	int	i, k, y, cursor_y, yf;
	int	visible, last_visible, nrows, list_bottom;

	ScrollTitle("gfx/menu/title0.lmp");

	visible = M_Maps_VisibleRows ();
	M_Maps_EnsureVisible ();

	last_visible = maps_top + visible;
	if (last_visible > maps_view_count)
		last_visible = maps_view_count;
	nrows = last_visible - maps_top;
	if (nrows < 0)
		nrows = 0;

	/* hover before draw, so highlight and blinking cursor agree with the
	 * pointer in the same frame rather than trailing it by one */
	M_Maps_MouseHover (nrows);

	cursor_y = -1;
	for (k = 0; k < nrows; k++)
	{
		const mapentry_t *e;

		i = maps_top + k;
		y = MAPS_LIST_TOP + k * 8;
		e = &maps_list[maps_view[i]];

		if (i == maps_cursor)
		{
			cursor_y = y;
			M_PrintWhite (MAPS_LIST_X, y, M_Maps_Label(e));
		}
		else
			M_Print (MAPS_LIST_X, y, M_Maps_Label(e));

		if (e->is_start)
		{
			const char *tag = "start";
			M_Print (MAPS_TAG_RIGHT - (int)strlen(tag) * 8, y, tag);
		}
	}

	if (maps_view_count == 0)
		M_Print (MAPS_LIST_X, MAPS_LIST_TOP,
			 maps_count ? "No maps match" : "No maps found");

	list_bottom = MAPS_LIST_TOP + (nrows ? nrows : 1) * 8;

	/* up/down scroll indicators */
	if (maps_top > 0)
		M_DrawCharacter (MAPS_LIST_X - 16, MAPS_LIST_TOP, 128);
	if (last_visible < maps_view_count && nrows)
		M_DrawCharacter (MAPS_LIST_X - 16, MAPS_LIST_TOP + (nrows - 1) * 8, 129);

	/* proportional scrollbar on the right edge */
	if (MenuScrollbar_Layout (&maps_sb, MAPS_LIST_TOP, list_bottom - MAPS_LIST_TOP,
				  maps_top, maps_view_count, visible))
	{
		int	j;

		for (j = 0; j < maps_sb.track_h; j += 8)
		{
			int cy = maps_sb.track_y + j;
			if (MenuScrollbar_CellIsThumb (&maps_sb, cy))
				M_DrawCharacter (MAPS_SCROLLBAR_X, cy, 11);
			else
				M_DrawCharacter (MAPS_SCROLLBAR_X, cy, '-');
		}
	}

	yf = list_bottom + 4;

	/* The bsp name under the list: the title is what you search by, but the
	 * filename is what you would type at the console, and a tester filing a
	 * report needs that one. */
	if (maps_view_count > 0)
	{
		const mapentry_t *e = &maps_list[maps_view[maps_cursor]];
		if (e->title[0])
			M_Print (MAPS_LIST_X, yf, va("(%s)", e->name));
	}

	M_Filter_Draw (MAPS_LIST_X, yf + 10);

	if (cursor_y >= 0)
		M_DrawCharacter (MAPS_CURSOR_X, cursor_y, 12 + ((int)(realtime * 4) & 1));
}

static void M_Maps_Key (int key)
{
	int	visible = M_Maps_VisibleRows ();

	/* Search first.  M_Filter_HandleKey claims only printable ASCII and
	 * backspace, so escape, enter, the arrows and the gamepad codes all fall
	 * through to navigation. */
	if (M_Filter_HandleKey (key))
	{
		M_Maps_FilterChanged ();
		return;
	}

	switch (key)
	{
	case K_ESCAPE:
	case K_GP_B:
		/* first press drops the filter, second leaves the menu */
		if (M_Filter_Active ())
		{
			S_LocalSound ("raven/menu2.wav");
			M_Filter_Clear ();
			M_Maps_FilterChanged ();
			break;
		}
		/* back to Single Player, where LEVELS opened it (Ironwail does the
		 * same) */
		M_Menu_SinglePlayer_f ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		if (maps_view_count > 0)
			maps_cursor = (maps_cursor + 1) % maps_view_count;
		M_Maps_EnsureVisible ();
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		if (maps_view_count > 0)
			maps_cursor = (maps_cursor + maps_view_count - 1) % maps_view_count;
		M_Maps_EnsureVisible ();
		break;

	case K_PGUP:
		S_LocalSound ("raven/menu1.wav");
		maps_cursor -= visible;
		M_Maps_ClampCursor ();
		break;

	case K_PGDN:
		S_LocalSound ("raven/menu1.wav");
		maps_cursor += visible;
		M_Maps_ClampCursor ();
		break;

	case K_HOME:
		S_LocalSound ("raven/menu1.wav");
		maps_cursor = 0;
		M_Maps_ClampCursor ();
		break;

	case K_END:
		S_LocalSound ("raven/menu1.wav");
		maps_cursor = maps_view_count - 1;
		M_Maps_ClampCursor ();
		break;

	case K_ENTER:
	case K_GP_A:
		if (maps_view_count <= 0)
			break;
		M_Maps_OpenSkill (&maps_list[maps_view[maps_cursor]]);
		break;
	}
}

//=============================================================================
/* MAP SKILL STEP -- Ironwail's M_Menu_Skill_f, after a map is picked.
 *
 * Pick a skill to start the map fresh, or, when the map has an autosave,
 * "Resume last game" -- which is how an autosave is reached from the menus at
 * all: M_ScanSaves only enumerates the numbered slots.  The skill names are
 * the current class's, as on the New Game difficulty menu.  Resume is
 * preselected when present, else the current skill, as upstream.  GitHub #410.
 */

static char	mapskill_name[MAX_QPATH];
static char	mapskill_title[64];
static int	mapskill_cursor;
static qboolean	mapskill_canresume;
static time_t	mapskill_lastplayed;	/* 0: unknown */
#define	MAPSKILL_RESUME		NUM_DIFFLEVELS
#define	MAPSKILL_RESUME_Y	(60 + NUM_DIFFLEVELS * 20 + 4)

static void M_Maps_OpenSkill (const mapentry_t *e)
{
	char		info[MAX_OSPATH];
	int64_t		mtime;
	int		error_state;

	q_strlcpy (mapskill_name, e->name, sizeof(mapskill_name));
	q_strlcpy (mapskill_title, e->title[0] ? e->title : e->name, sizeof(mapskill_title));

	mapskill_canresume = false;
	mapskill_lastplayed = 0;
	FS_MakePath_BUF (FS_USERDIR, &error_state, info, sizeof(info),
			 va("autosave/%s/info.dat", e->name));
	if (!error_state && Sys_FileMTime (info, &mtime) == 0)
	{
		mapskill_canresume = true;
		if (mtime <= time (NULL))
			mapskill_lastplayed = mtime;
	}

	if (mapskill_canresume)
		mapskill_cursor = MAPSKILL_RESUME;
	else
		mapskill_cursor = CLAMP (0, skill.integer, NUM_DIFFLEVELS - 1);
	m_state = m_mapskill;
	m_entersound = true;
}

/* "3 minutes", "2 hours", "5 days": Ironwail's COM_DescribeDuration, coarse. */
static const char *M_DescribeAge (time_t then)
{
	long	s = (long) difftime (time (NULL), then);

	if (s < 60)		return va("%ld second%s", s, s == 1 ? "" : "s");
	if (s < 3600)		return va("%ld minute%s", s / 60, s / 60 == 1 ? "" : "s");
	if (s < 86400)		return va("%ld hour%s", s / 3600, s / 3600 == 1 ? "" : "s");
	return va("%ld day%s", s / 86400, s / 86400 == 1 ? "" : "s");
}

static int M_MapSkill_Items (void)
{
	return NUM_DIFFLEVELS + (mapskill_canresume ? 1 : 0);
}

static void M_MapSkill_Draw (void)
{
	int	i, cls, f, h;

	ScrollTitle("gfx/menu/title5.lmp");
	M_PrintWhite ((320 - (int)strlen(mapskill_title) * 8) / 2, 44, mapskill_title);

	cls = Game_SetupClass (cl_playerclass.integer);
	for (i = 0; i < NUM_DIFFLEVELS; ++i)
		M_DrawBigString (72, 60 + (i * 20), game_classes[cls - 1].difficulty[i]);

	if (mapskill_canresume)
	{
		M_Print (72, MAPSKILL_RESUME_Y, "Resume last game");
		if (mapskill_lastplayed)
			M_Print (72, MAPSKILL_RESUME_Y + 8, va("from %s ago", M_DescribeAge (mapskill_lastplayed)));
	}

	h = M_MouseToMenuItem (menu_mouse_y, 60, 20, NUM_DIFFLEVELS);
	if (h >= 0)
		mapskill_cursor = h;
	else if (mapskill_canresume && M_MouseToMenuItem (menu_mouse_y, MAPSKILL_RESUME_Y - 4, 20, 1) >= 0)
		mapskill_cursor = MAPSKILL_RESUME;

	f = (int)(realtime * 10) % 8;
	M_DrawTransPic (43, (mapskill_cursor == MAPSKILL_RESUME) ? MAPSKILL_RESUME_Y - 6 : 54 + mapskill_cursor * 20,
			Draw_CachePic(va("gfx/menu/menudot%i.lmp", f + 1)));
}

static void M_MapSkill_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
	case K_GP_B:
		m_state = m_maps;
		m_entersound = true;
		break;

	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		if (++mapskill_cursor >= M_MapSkill_Items ())
			mapskill_cursor = 0;
		break;

	case K_UPARROW:
		S_LocalSound ("raven/menu1.wav");
		if (--mapskill_cursor < 0)
			mapskill_cursor = M_MapSkill_Items () - 1;
		break;

	case K_ENTER:
	case K_GP_A:
		m_entersound = true;
		Key_SetDest (key_game);
		m_state = m_none;
		M_Filter_Clear ();
		if (sv.active)
			Cbuf_AddText ("disconnect\n");
		if (mapskill_cursor == MAPSKILL_RESUME)
			Cbuf_AddText (va("load \"autosave/%s\"\n", mapskill_name));
		else
		{
			Cbuf_AddText (va("skill %d\n", mapskill_cursor));
			Cbuf_AddText (va("map %s\n", mapskill_name));
		}
		break;
	}
}

static void M_Search_Draw (void)
{
	int x;

	ScrollTitle("gfx/menu/title4.lmp");

	x = (320/2) - ((12*8)/2) + 4;
	M_DrawTextBox (x-8, 60, 12, 1);
	M_Print (x, 68, "Searching...");

	if (slistInProgress)
	{
		NET_Poll();
		return;
	}

	if (! searchComplete)
	{
		searchComplete = true;
		searchCompleteTime = realtime;
	}

	if (hostCacheCount)
	{
		M_Menu_ServerList_f ();
		return;
	}

	M_PrintWhite ((320/2) - ((22*8)/2), 92, "No Hexen II servers found");
	if ((realtime - searchCompleteTime) < 3.0)
		return;

	M_Menu_LanConfig_f ();
}


static void M_Search_Key (int key)
{
}

/* -------------------------------------------------------------------------
 * ui_search_timeout -- expire the type-ahead filter buffer.
 *
 * Ironwail runs the same countdown in M_List_Update (Quake/menu.c:880): the
 * type-ahead buffer is a jump aid, not a mode, so it lapses a fixed time after
 * the last keystroke rather than holding until dismissed.  0 disables expiry
 * and restores the pre-a5nn.14 behaviour, where the filter held until ESC.
 *
 * Called once per frame from M_Draw ahead of the per-menu draw, so no menu can
 * draw a filtered view whose buffer has already lapsed.
 *
 * The mods and maps menus index a filtered *view* array, so dropping the filter
 * renumbers every row beneath the cursor.  Their ESC path accepts that and
 * resets to the top -- the user asked for it.  A timeout did not, so here the
 * selection is carried across the rebuild by absolute list index and only falls
 * back to the top when the selected entry is gone.
 * ------------------------------------------------------------------------- */
static void M_Filter_Think (void)
{
	int	sel, i;

	if (m_search_len <= 0)
		return;
	if (ui_search_timeout.value <= 0)
		return;
	if (m_search_time > realtime)
		m_search_time = realtime;	/* realtime restarted; re-arm */
	if (realtime - m_search_time < ui_search_timeout.value)
		return;

	switch (m_state)
	{
	case m_maps:
		sel = (maps_cursor >= 0 && maps_cursor < maps_view_count) ?
				maps_view[maps_cursor] : -1;
		M_Filter_Clear ();
		M_Maps_BuildView ();
		maps_cursor = 0;
		for (i = 0; i < maps_view_count; i++)
		{
			if (maps_view[i] == sel)
			{
				maps_cursor = i;
				break;
			}
		}
		M_Maps_ClampCursor ();
		M_Maps_EnsureVisible ();
		break;

	case m_mods:
		sel = (mods_cursor >= 0 && mods_cursor < mods_view_count) ?
				mods_view[mods_cursor] : -1;
		M_Filter_Clear ();
		M_Mods_BuildView ();
		mods_cursor = 0;
		for (i = 0; i < mods_view_count; i++)
		{
			if (mods_view[i] == sel)
			{
				mods_cursor = i;
				break;
			}
		}
		M_Mods_SnapSelectable (1);
		M_Mods_EnsureVisible ();
		break;

	default:
		/* Label-filtered submenus keep absolute row indices whether or
		 * not a row is hidden, so the cursor stays on the same setting
		 * and only the neighbours reappear. */
		M_Filter_Clear ();
		break;
	}
}

//=============================================================================
/* SLIST MENU */

static int		slist_cursor;
static qboolean		slist_sorted;

static void M_Menu_ServerList_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_slist;
	m_entersound = true;
	slist_cursor = 0;
	m_return_onerror = false;
	m_return_reason[0] = 0;
	slist_sorted = false;
}


static void M_ServerList_Draw (void)
{
	int	n;

	if (!slist_sorted)
	{
		slist_sorted = true;
		NET_SlistSort ();
	}

	ScrollTitle("gfx/menu/title4.lmp");
	if (hostCacheCount > 0)
	{
		int h = M_MouseToMenuItem (menu_mouse_y, 60, 8, hostCacheCount);
		if (h >= 0)
			slist_cursor = h;
	}
	for (n = 0; n < hostCacheCount; n++)
		M_Print (16, 60 + 8*n, NET_SlistPrintServer (n));

	M_DrawCharacter (0, 60 + slist_cursor*8, 12+((int)(realtime*4)&1));

	if (*m_return_reason)
		M_PrintWhite (16, 176, m_return_reason);
}


static void M_ServerList_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_LanConfig_f ();
		break;

	case K_SPACE:
		M_Menu_Search_f ();
		break;

	case K_UPARROW:
	case K_LEFTARROW:
	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("raven/menu1.wav");
		slist_cursor = M_NetworkRow (slist_cursor, k, hostCacheCount);
		break;

	case K_ENTER:
		S_LocalSound ("raven/menu2.wav");
		slist_sorted = false;
		M_JoinServer (NET_SlistPrintServerName (slist_cursor));
		break;

	default:
		break;
	}
}

#if defined(H2W_INTEGRATED)
//=============================================================================
/* HEXENWORLD SERVERS MENU */

/* HexenWorld is a transport on the Net menu like TCP/IP, but the client has
 * no server discovery for it yet: the slist search above is Hexen II's
 * qsocket broadcast, and hwmaster is only reachable from the hw_utils tools.
 * So the browser lists the servers this client has reached, most recent
 * first -- the original HexenWorld client kept the same kind of list in
 * host1..host10.  An address goes on it when a server accepts the connection
 * (cl_hw.c calls M_HW_RememberServer), never merely for being typed, so a
 * typo or a dead server cannot push a working entry off the list. */

_Static_assert (HW_ADDRESS_MAX == 58 && HW_MAX_SERVERS == 8, "Rust HW server history layout");

static cvar_t	hw_servers[HW_MAX_SERVERS] =
{
	{"hw_server1", "", CVAR_ARCHIVE},
	{"hw_server2", "", CVAR_ARCHIVE},
	{"hw_server3", "", CVAR_ARCHIVE},
	{"hw_server4", "", CVAR_ARCHIVE},
	{"hw_server5", "", CVAR_ARCHIVE},
	{"hw_server6", "", CVAR_ARCHIVE},
	{"hw_server7", "", CVAR_ARCHIVE},
	{"hw_server8", "", CVAR_ARCHIVE}
};

/* Selectable rows; M_HWServers_RowY places them and the hover test reads the
 * same positions, so the label and gaps between them are never a row. */
#define HWSERVERS_CONNECT	0
#define HWSERVERS_FIRST		1
#define HWSERVERS_SETUP		(HWSERVERS_FIRST + HW_MAX_SERVERS)
#define HWSERVERS_ITEMS		(HWSERVERS_SETUP + 1)

#define HWSERVERS_CONNECT_Y	72
#define HWSERVERS_LIST_Y	96
#define HWSERVERS_SETUP_Y	(HWSERVERS_LIST_Y + HW_MAX_SERVERS * 8 + 8)

static int	hwservers_cursor;
/* The pointer last stopped between rows -- on the "Recent servers:" label or
 * a gap.  Nothing is selected until an arrow key reselects hwservers_cursor,
 * so a click there cannot activate the row that happened to be selected. */
static qboolean	hwservers_offrow;
static char	hwconnect_address[HW_ADDRESS_MAX + 1];
static qboolean	hwconnect_bad;

static int M_HWServers_RowY (int row)
{
	if (row == HWSERVERS_CONNECT)
		return HWSERVERS_CONNECT_Y;
	if (row == HWSERVERS_SETUP)
		return HWSERVERS_SETUP_Y;
	return HWSERVERS_LIST_Y + (row - HWSERVERS_FIRST) * 8;
}

void M_HW_RememberServer (const char *address)
{
	char	list[HW_MAX_SERVERS][HW_ADDRESS_MAX + 1];
	const char *previous[HW_MAX_SERVERS];
	int i, n;

	/* Snapshot the list before Cvar_Set invalidates its input strings. */
	for (i = 0; i < HW_MAX_SERVERS; i++)
		previous[i] = hw_servers[i].string;
	n = HWCL_RecentServers (list, address, previous);
	if (!n)
		return;
	for (i = 0; i < HW_MAX_SERVERS; i++)
		Cvar_Set (hw_servers[i].name, (i < n) ? list[i] : "");
}

static void M_HW_ForgetServer (int slot)
{
	int	i;

	for (i = slot; i < HW_MAX_SERVERS - 1; i++)
		Cvar_Set (hw_servers[i].name, hw_servers[i + 1].string);
	Cvar_Set (hw_servers[HW_MAX_SERVERS - 1].name, "");
}

static qboolean M_HW_Join (const char *address)
{
	char	addr[HW_ADDRESS_MAX + 1];

	if (!HWCL_NormalizeAddress (addr, address))
		return false;
	M_JoinServer (addr);
	return true;
}

static void M_Menu_HWServers_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_hwservers;
	m_entersound = true;
	hwservers_offrow = false;
}

/* M_Maps_MouseHover, except that pointing between rows inside the list
 * deselects instead of leaving the previous row selected. */
static void M_HWServers_MouseHover (void)
{
	int	vy, row, y;

	if (!menu_mouse_moved)
		return;

	vy = M_ScreenYToCanvasY (menu_mouse_y);
	for (row = 0; row < HWSERVERS_ITEMS; row++)
	{
		y = M_HWServers_RowY (row);
		if (vy >= y && vy < y + 8)
		{
			hwservers_cursor = row;
			hwservers_offrow = false;
			M_HoverSound (row);
			return;
		}
	}
	if (vy >= HWSERVERS_CONNECT_Y && vy < HWSERVERS_SETUP_Y + 8)
		hwservers_offrow = true;
	M_HoverSound (-1);
}

static void M_HWServers_Draw (void)
{
	char	entry[31];
	int	i;

	ScrollTitle ("gfx/menu/title4.lmp");
	M_Print (48, 60, "Join Game - HexenWorld");

	M_HWServers_MouseHover ();

	M_Print (56, HWSERVERS_CONNECT_Y, "Connect to address...");
	M_PrintWhite (56, HWSERVERS_LIST_Y - 12, "Recent servers:");
	for (i = 0; i < HW_MAX_SERVERS; i++)
	{
		if (!hw_servers[i].string[0])
		{
			M_PrintWhite (56, HWSERVERS_LIST_Y + i*8, "-");
			continue;
		}
		q_strlcpy (entry, hw_servers[i].string, sizeof(entry));
		M_Print (56, HWSERVERS_LIST_Y + i*8, entry);
	}
	M_Print (56, HWSERVERS_SETUP_Y, "Player setup...");

	if (hwservers_offrow)
		return;
	M_DrawCharacter (48, M_HWServers_RowY (hwservers_cursor), 12+((int)(realtime*4)&1));

	i = hwservers_cursor - HWSERVERS_FIRST;
	if (i >= 0 && i < HW_MAX_SERVERS && hw_servers[i].string[0])
		M_PrintWhite (56, 184, "ENTER join   DEL forget");
}

static void M_HWServers_Key (int key)
{
	int	slot;

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Net_f ();
		break;

	/* From off-row, the first arrow press brings back the selection it
	 * hid rather than also stepping past it. */
	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("raven/menu1.wav");
		if (hwservers_offrow)
			hwservers_offrow = false;
		else
			hwservers_cursor = M_NetworkRow (hwservers_cursor, key, HWSERVERS_ITEMS);
		break;

	case K_ENTER:
		if (hwservers_offrow)
			break;
		slot = hwservers_cursor - HWSERVERS_FIRST;
		if (hwservers_cursor == HWSERVERS_CONNECT)
			M_Menu_HWConnect_f ();
		else if (hwservers_cursor == HWSERVERS_SETUP)
			M_Menu_HWSetup_f ();
		else if (!hw_servers[slot].string[0])
			M_Menu_HWConnect_f ();
		else if (!M_HW_Join (hw_servers[slot].string))
			break;
		m_entersound = true;
		break;

	case K_DEL:
	case K_BACKSPACE:
		if (hwservers_offrow)
			break;
		slot = hwservers_cursor - HWSERVERS_FIRST;
		if (slot < 0 || slot >= HW_MAX_SERVERS || !hw_servers[slot].string[0])
			break;
		S_LocalSound ("raven/menu3.wav");
		M_HW_ForgetServer (slot);
		break;
	}
}

//=============================================================================
/* HEXENWORLD CONNECT DIALOG */

static void M_Menu_HWConnect_f (void)
{
	Key_SetDest (key_menu);
	m_state = m_hwconnect;
	m_entersound = true;
	hwconnect_bad = false;
}

static void M_HWConnect_Draw (void)
{
	int	len, ofs;

	ScrollTitle ("gfx/menu/title4.lmp");
	M_Print (48, 60, "Join Game - HexenWorld");

	M_Print (56, 84, "Server address:");
	M_DrawTextBox (56, 92, 30, 1);
	len = (int) strlen (hwconnect_address);
	ofs = (len > 29) ? len - 29 : 0;
	M_Print (64, 100, hwconnect_address + ofs);
	M_DrawCharacter (64 + 8*(len - ofs), 100, 10+((int)(realtime*4)&1));

	M_PrintWhite (56, 124, "host or host:port");
	M_PrintWhite (56, 132, "(port defaults to 26950)");
	if (hwconnect_bad)
		M_Print (56, 144, "Not a usable address");
	M_PrintWhite (56, 156, "ENTER join   ESC back");
}

static void M_HWConnect_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_HWServers_f ();
		break;

	case K_ENTER:
		if (!hwconnect_address[0])
			break;
		if (M_HW_Join (hwconnect_address))
			m_entersound = true;
		else
			hwconnect_bad = true;
		break;

	default:
		/* '"' and ';' would break out of the quoted connect command. */
		if (key != '"' && key != ';' &&
		    M_EditNetworkField (hwconnect_address, sizeof(hwconnect_address), key))
			hwconnect_bad = false;
		break;
	}
}
#endif	/* H2W_INTEGRATED */


//=============================================================================
/* Menu Subsystem */

void M_Init (void)
{
	char		*ptr;

	ptr = (char *) FS_LoadTempFile (BIGCHAR_WIDTH_FILE, NULL);
	if (ptr == NULL)
		M_BuildBigCharWidth();
	else
	{
		if (fs_filesize == (long) sizeof(BigCharWidth))
			memcpy (BigCharWidth, ptr, sizeof(BigCharWidth));
		else
		{
			Con_Printf ("Unexpected file size (%ld) for %s\n",
					fs_filesize, BIGCHAR_WIDTH_FILE);
			M_BuildBigCharWidth();
		}
	}

	M_BuildBindList ();
	M_QuakeModes_Init ();

	Cvar_RegisterVariable (&ui_mouse);
	Cvar_RegisterVariable (&ui_live_preview);
	Cvar_RegisterVariable (&cl_keylayout);
	Cvar_RegisterVariable (&scr_menubg);
	Cvar_RegisterVariable (&ui_mouse_sound);
	Cvar_RegisterVariable (&ui_sound_throttle);
	Cvar_RegisterVariable (&ui_search_timeout);
#if defined(H2W_INTEGRATED)
	{
		int	i;
		for (i = 0; i < HW_MAX_SERVERS; i++)
			Cvar_RegisterVariable (&hw_servers[i]);
	}
#endif

	Cmd_AddCommand ("togglemenu", M_ToggleMenu_f);

	Cmd_AddCommand ("menu_main", M_Menu_Main_Cmd_f);
	Cmd_AddCommand ("menu_singleplayer", M_Menu_SinglePlayer_f);
	Cmd_AddCommand ("menu_load", M_Menu_Load_f);
	Cmd_AddCommand ("menu_save", M_Menu_Save_f);
	Cmd_AddCommand ("menu_multiplayer", M_Menu_MultiPlayer_f);
	Cmd_AddCommand ("menu_setup", M_Menu_Setup_f);
	Cmd_AddCommand ("menu_options", M_Menu_Options_f);
	Cmd_AddCommand ("menu_keys", M_Menu_Keys_f);
	Cmd_AddCommand ("defaultcontrols", M_DefaultControls_f);
	Cmd_AddCommand ("menu_video", M_Menu_Video_f);
	Cmd_AddCommand ("help", M_Menu_Help_f);
	Cmd_AddCommand ("menu_mods", M_Menu_Mods_f);
	Cmd_AddCommand ("menu_maps", M_Menu_Maps_f);
	Cmd_AddCommand ("menu_gamepad", M_Menu_Gamepad_f);	/* Ironwail's; opens Options > Controller */
	Cmd_AddCommand ("menu_quit", M_Menu_Quit_f);
	Cmd_AddCommand ("menu_class", M_Menu_Class2_f);

	memset (old_bgmtype, 0, sizeof(old_bgmtype));
	old_extmusic = -1;
}


void M_Draw (void)
{
	if (m_state == m_none || !(Key_GetDest() & key_menu))
		return;

	M_Filter_Think ();
	M_Pointer_Think ();

	if (!m_recursiveDraw)
	{
		scr_copyeverything = 1;
		M_TextBg_ClearDimmed ();

		if (!cl.worldmodel || cls.signon != SIGNONS)
		{
			/* No demo or game running — paint the conback as the
			 * Hexen II splash backdrop. Dedicated backdrop draw
			 * (no version watermark, full opacity, full screen).
			 * The Quake menus have Quake's console art behind
			 * them, as Quake's own do with nothing loaded. */
			if (!M_QuakeBackdrop ())
				Draw_MenuBackdrop ();
		}
		else if (M_MenuBgStyle () != MENUBG_STYLE_OFF
			 && M_MenuBgStyle () != MENUBG_STYLE_PANEL)
		{
			/* Demo/game world is behind: dim it with the amber fade,
			 * or Ironwail's black one.  The Panel style dims no world:
			 * its panel goes around the text with the menu (see "Menu
			 * text backdrop"), live preview or not, since the world
			 * stays visible around it.
			 *
			 * ui_live_preview: the Display submenus skip the fade so
			 * a setting is judged against a clean game view while it
			 * is being adjusted.  This is the same trade Ironwail's
			 * cvar makes (Quake/menu.c:3575) — it fades the *menu*
			 * out over the live scene there, and holds the scene
			 * undimmed here — legibility of the menu against
			 * visibility of the thing being changed.  Turning it off
			 * dims these submenus like every other menu. */
			if (!ui_live_preview.integer
			    || (m_state != m_display && m_state != m_video
			        && m_state != m_rendering && m_state != m_graphics && m_state != m_advanced))
			{
				if (M_MenuBgStyle () == MENUBG_STYLE_DARK)
				{
					Draw_FillAlpha (0, 0, vid.width, vid.height,
						0.0f, 0.0f, 0.0f,
						MENUBG_ALPHA * CLAMP(0.0f, scr_menubgalpha.value, 1.0f));
					M_TextBg_Dimmed (-0x7fff, -0x7fff, 0x7fff, 0x7fff);
				}
				else
					Draw_FadeScreen ();
			}

			/* Mode 2: also draw a translucent backdrop quad over the
			 * typical menu-item area (CANVAS_MENU is 320x200 — most
			 * menus draw items in roughly y=80..168). Ironwail parity. */
			if (M_MenuBgStyle () == MENUBG_STYLE_RAVENBOX)
			{
				const int bg_x0 = 32, bg_y0 = 80;
				const int bg_x1 = 288, bg_y1 = 168;
				GL_SetCanvas (CANVAS_MENU);
				/* Scaled by the same cvar as the fade behind it,
				 * or the box would stay solid while the world
				 * behind it brightened. */
				Draw_FillAlpha (bg_x0, bg_y0,
					bg_x1 - bg_x0, bg_y1 - bg_y0,
					0.0f, 0.0f, 0.0f,
					0.5f * CLAMP(0.0f, scr_menubgalpha.value, 1.0f));
				M_TextBg_Dimmed (bg_x0, bg_y0, bg_x1, bg_y1);
			}
		}
		if (scr_viewsize.integer < 110)
			scr_fullupdate = 0;
	}
	else
	{
		m_recursiveDraw = false;
	}

	/* All menu draws happen inside the 320x200 CANVAS_MENU. Backgrounds
	 * (fade, console) above this line stay in CANVAS_DEFAULT so they
	 * fill the whole screen. */
	GL_SetCanvas (CANVAS_MENU);
	m_canvas_active = true;
	M_TextBg_Begin ((int)m_state);
	m_quakestyle = M_QuakeStyleState (m_state);

	switch (m_state)
	{
	case m_none:
		break;

	case m_main:
		M_Main_Draw ();
		break;

	case m_singleplayer:
		M_SinglePlayer_Draw ();
		break;

	case m_difficulty:
		M_Difficulty_Draw ();
		break;

	case m_class:
		M_Class_Draw ();
		break;

	case m_load:
	case m_mload:
		M_Load_Draw ();
		break;

	case m_save:
	case m_msave:
		M_Save_Draw ();
		break;

	case m_multiplayer:
		M_MultiPlayer_Draw ();
		break;

	case m_setup:
		M_Setup_Draw ();
		break;

	case m_net:
		M_Net_Draw ();
		break;

	case m_options:
		M_Options_Draw ();
		break;

	case m_display:
		M_Display_Draw ();
		break;
	case m_rendering:
		M_Rendering_Draw ();
		break;
	case m_graphics:
		M_Graphics_Draw ();
		break;
	case m_advanced:
#ifdef GLQUAKE
		M_Advanced_Draw ();
#endif
		break;
	case m_sound:
		M_Sound_Draw ();
		break;
	case m_game:
		M_Game_Draw ();
		break;
	case m_jshexen2:
		M_Jsp_Draw ();
		break;

	case m_keys:
		M_Keys_Draw ();
		break;

	case m_video:
		M_Video_Draw ();
		break;
	case m_gamepad:
		M_Gamepad_Draw ();
		break;

	case m_mods:
		M_Mods_Draw ();
		break;

	case m_quakemodes:
		M_QuakeModes_Draw ();
		break;

	case m_maps:
		M_Maps_Draw ();
		break;

	case m_mapskill:
		M_MapSkill_Draw ();
		break;

	case m_help:
		if (m_quakestyle)
		{
			M_QHelp_Draw ();	/* Quake's pages, in the menu canvas */
			break;
		}
		/* Help pics are full-screen sized — render in CANVAS_DEFAULT,
		 * then put the menu canvas back so the post-switch teardown
		 * matches state. */
		m_canvas_active = false;
		GL_SetCanvas (CANVAS_DEFAULT);
		M_Help_Draw ();
		GL_SetCanvas (CANVAS_MENU);
		m_canvas_active = true;
		break;

	case m_quit:
		M_Quit_Draw ();
		break;

	case m_confirm:
		M_ConfirmDraw ();
		break;

	case m_lanconfig:
		M_LanConfig_Draw ();
		break;

	case m_gameoptions:
		M_GameOptions_Draw ();
		break;

	case m_search:
		M_Search_Draw ();
		break;

	case m_slist:
		M_ServerList_Draw ();
		break;

	case m_hwservers:
#if defined(H2W_INTEGRATED)
		M_HWServers_Draw ();
#endif
		break;

	case m_hwconnect:
#if defined(H2W_INTEGRATED)
		M_HWConnect_Draw ();
#endif
		break;
	}
	M_TextBg_End ();
	m_quakestyle = false;

	/* Consume the motion flag now that every hover test for this frame has
	 * run.  Held rather than cleared at the event, because input is
	 * processed before the draw and clearing it there would mean no hover
	 * test ever saw it.  uhexen2-u4iz. */
	menu_mouse_moved = false;

	m_canvas_active = false;
	GL_SetCanvas (CANVAS_DEFAULT);

	/* Restore default character alpha in case live preview reduced it. */
	Draw_SetCharacterAlpha (1.0f);

	if (m_entersound)
	{
		S_LocalSound ("raven/menu2.wav");
		m_entersound = false;
	}

	VID_UnlockBuffer ();
	S_ExtraUpdate ();
	VID_LockBuffer ();
}


//=============================================================================
/* POINTER PRESS AND DRAG (issue #137) */

/*
 * One description per slider row, in the terms the draw code already uses:
 * v0/v1 are the cvar values at the left and right ends of the drawn bar (the
 * inverse of each `r = ...' in the *_Draw functions), vmin/vmax the range the
 * arrow keys clamp to, step the arrow-key increment.  A slider row that is
 * not listed here still works with the keyboard; it just ignores the pointer.
 */
typedef struct
{
	int		item;
	const char	*cvar;
	float		v0, v1;
	float		vmin, vmax;
	float		step;
	const cvar_t	*requires;	/* row shows text, not a bar, while this is 0 */
	qboolean	off_at_min;	/* row prints "Off" instead of a bar at vmin */
} menuslider_t;

typedef struct
{
	const menuslider_t	*sliders;
	int			count;
	int			*cursor;
	int			slider_x;	/* x passed to M_DrawSlider */
	qboolean		(*isskip) (int item);	/* NULL: every row drawn */
} menusliderset_t;

#define MENU_SLIDERSET(tab, cur, skip) \
	{ tab, (int)(sizeof(tab) / sizeof(tab[0])), &cur, 220, skip }

static const menuslider_t	disp_sliders[] =
{
	{ DISP_GAMMA,		"gamma",	1.0f, 0.3f,	0.3f, 1.0f,	0.05f, NULL },
	{ DISP_CONTRAST,	"contrast",	1.0f, 2.0f,	1.0f, 2.0f,	0.05f, NULL },
#ifdef GLQUAKE
	{ DISP_CONSCALE,	"vid_config_consize", 1.0f, 3.0f,	1.0f, 3.0f,	0.05f, NULL },
#endif
	{ DISP_MENUFADEALPHA,	"scr_menubgalpha", 0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL },
};

static const menuslider_t	snd_sliders[] =
{
	{ SND_MUSICVOL,		"bgmvolume",	0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL },
	{ SND_MIDIVOL,		"midi_volume",	0.0f, 100.f,	-1.f, 100.f,	1.f, NULL, true },
	{ SND_SFXVOL,		"volume",	0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL },
	{ SND_WATERFX,		"snd_waterfx",	0.0f, 2.0f,	0.0f, 2.0f,	0.1f, NULL },
};

static const menuslider_t	rend_sliders[] =
{
	{ REND_DITHER,		"r_dither",	0.0f, 2.0f,	0.0f, 2.0f,	0.25f, NULL },
	{ REND_WATERALPHA,	"r_wateralpha",	0.0f, 1.0f,	0.1f, 1.0f,	0.05f, NULL },
	{ REND_LIQUIDWARP,	"gl_waterwarp_amount", 0.0f, 2.0f, 0.0f, 2.0f,	0.1f, NULL, true },
	{ REND_FLASHINTENSITY,	"gl_flashintensity", 0.0f, 2.0f, 0.0f, 2.0f,	0.25f, NULL, true },
	{ REND_MOTIONBLUR,	"r_motionblur",	0.0f, 1.0f,	0.0f, 1.0f,	0.25f, NULL, true },
	{ REND_HDR_EXPOSURE,	"r_hdr_exposure", 0.1f, 4.0f,	0.1f, 4.0f,	0.1f, &r_hdr },
};

static const menuslider_t	gfx_sliders[] =
{
#if !defined(WEBSOFT)
	{ GFX_HUDTRANS,		"scr_sbaralpha", 0.0f, 1.0f,	0.0f, 1.0f,	0.05f, NULL },
#endif
	{ GFX_CONALPHA,		"scr_conalpha",	0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL },
	{ GFX_CONBRIGHT,	"scr_conbrightness", 0.0f, 2.0f, 0.0f, 2.0f,	0.1f, NULL },
	{ GFX_GLOW_INTENSITY,	"gl_glow_intensity", 0.0f, 1.0f, 0.0f, 1.0f,	0.1f, NULL },
};

static const menuslider_t	game_sliders[] =
{
	{ GAME_FOV,		"fov",		60.0f, 130.0f,	60.0f, 130.0f,	2.0f, NULL },
	{ GAME_GUN_FOVSCALE,	"cl_gun_fovscale", 0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL, true },
	{ GAME_MOUSESPEED,	"sensitivity",	1.0f, 11.0f,	1.0f, 11.0f,	0.5f, NULL },
	{ GAME_VIEWBOB,		"cl_bob",	0.0f, 0.05f,	0.0f, 0.05f,	0.005f, NULL },
	{ GAME_VIEWROLL,	"cl_rollangle",	0.0f, 5.0f,	0.0f, 5.0f,	0.5f, NULL },
};

static const menuslider_t	gpad_sliders[] =
{
	{ GPAD_SENSX,		"joy_sensitivity_yaw",	 60.0f, 720.0f, 60.0f, 720.0f, 30.0f, NULL },
	{ GPAD_SENSY,		"joy_sensitivity_pitch", 60.0f, 720.0f, 60.0f, 720.0f, 30.0f, NULL },
	{ GPAD_ACCEL_LOOK,	"joy_exponent",		1.0f, 5.0f,	1.0f, 5.0f,	0.25f, NULL },
	{ GPAD_ACCEL_MOVE,	"joy_exponent_move",	1.0f, 5.0f,	1.0f, 5.0f,	0.25f, NULL },
	{ GPAD_DZ_LOOK,		"joy_deadzone_look",	0.0f, 0.5f,	0.0f, 0.5f,	0.025f, NULL },
	{ GPAD_DZ_MOVE,		"joy_deadzone_move",	0.0f, 0.5f,	0.0f, 0.5f,	0.025f, NULL },
	{ GPAD_DZ_TRIGGER,	"joy_deadzone_trigger",	0.0f, 0.75f,	0.0f, 0.75f,	0.05f, NULL },
	{ GPAD_RUMBLE,		"joy_rumble",		0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL },
};

/* The Quake Options page's sliders (#1227), at Ironwail's OPTIONS_MIDPOS:
 * the same cvars and ranges as the Display, Sound and Game rows above. */
static const menuslider_t	qopt_sliders[] =
{
	{ QOPT_GAMMA,		"gamma",	1.0f, 0.3f,	0.3f, 1.0f,	0.05f, NULL },
	{ QOPT_CONTRAST,	"contrast",	1.0f, 2.0f,	1.0f, 2.0f,	0.05f, NULL },
	{ QOPT_MOUSESPEED,	"sensitivity",	1.0f, 11.0f,	1.0f, 11.0f,	0.5f, NULL },
	{ QOPT_SNDVOL,		"volume",	0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL },
	{ QOPT_MUSICVOL,	"bgmvolume",	0.0f, 1.0f,	0.0f, 1.0f,	0.1f, NULL },
};

static const menusliderset_t	disp_sliderset = MENU_SLIDERSET (disp_sliders, display_cursor, M_Display_IsSkip);
static const menusliderset_t	snd_sliderset =
	{ snd_sliders, (int)(sizeof(snd_sliders) / sizeof(snd_sliders[0])), &sound_cursor, SND_SLIDER_X, NULL };
static const menusliderset_t	rend_sliderset = MENU_SLIDERSET (rend_sliders, rendering_cursor, M_Rendering_IsSkip);
static const menusliderset_t	gfx_sliderset = MENU_SLIDERSET (gfx_sliders, graphics_cursor, M_Graphics_IsSkip);
static const menusliderset_t	game_sliderset = MENU_SLIDERSET (game_sliders, game_cursor, M_Game_IsSkip);
static const menusliderset_t	gpad_sliderset = MENU_SLIDERSET (gpad_sliders, gamepad_cursor, NULL);
static const menusliderset_t	qopt_sliderset =
	{ qopt_sliders, (int)(sizeof(qopt_sliders) / sizeof(qopt_sliders[0])), &m_qopt_cursor, QOPT_MIDPOS, NULL };

/* Drawing, hover and slider presses must agree on row zero.  Software
 * draws at native resolution, so lift long pages just enough to fit the
 * footer, even when filtering hides rows.  Rendering's leading GPU-only
 * rows leave space for the title on the smallest software canvas. */
static int M_OptionsFirstRow (enum m_state_e state)
{
	switch (state)
	{
#ifdef GLQUAKE
	case m_advanced:		return MenuCanvas_OptionsFirst (M_ScreenYToCanvasY (glheight), ADV_ITEMS + 2);
#endif
#ifdef WEBSOFT
	case m_rendering:	return MenuCanvas_OptionsFirst (vid.height, REND_ITEMS + 2);
	case m_graphics:	return MenuCanvas_OptionsFirst (vid.height, GFX_ITEMS + 2);
	case m_game:		return MenuCanvas_OptionsFirst (vid.height, GAME_ITEMS + 4);
#endif
	case m_gamepad:		return 90;
	case m_options:		return M_QuakeMenus () ? QOPT_TOP : 92;
	default:		return 92;
	}
}

static const menusliderset_t *M_SliderSetForState (enum m_state_e state)
{
	switch (state)
	{
	case m_display:		return &disp_sliderset;
	case m_sound:		return &snd_sliderset;
	case m_rendering:	return &rend_sliderset;
	case m_graphics:	return &gfx_sliderset;
	case m_game:		return &game_sliderset;
	case m_gamepad:		return &gpad_sliderset;
	case m_options:		return M_QuakeMenus () ? &qopt_sliderset : NULL;
	default:		return NULL;
	}
}

static const menuslider_t	*m_grab_slider;
static int			m_grab_slider_x;

/* Set the grabbed slider's cvar from pointer x.  Writes only on a change, so
 * holding the thumb still does not re-run the cvar's callback every frame.
 * The one place the slider sound is played: a press sounds even when the
 * value is already there (`press'), a drag only when it moves. */
static void M_Slider_SetFromPointer (const menuslider_t *sl, int slider_x, qboolean press)
{
	float	v, cur, d;

	v = MenuPointer_SliderValue (
		MenuPointer_SliderFraction (M_PointerCanvasX (), slider_x),
		sl->v0, sl->v1, sl->vmin, sl->vmax, sl->step);
#ifdef GLQUAKE
	if (m_state == m_display && sl->item == DISP_CONSCALE)
	{
		/* Like VID_ChangeConsize, store a width, not a multiplier.
		 * Round the 320x200 floor up to a valid eight-pixel width so
		 * dragging to the right cannot reset a wide window to 1x. */
		int minwidth = (200 * glwidth + glheight - 1) / glheight;
		minwidth = q_max (320, (minwidth + 7) & ~7);
		v = CLAMP (minwidth, (int)(glwidth / v) & ~7, glwidth);
	}
#endif
	cur = Cvar_VariableValue (sl->cvar);
	d = v > cur ? v - cur : cur - v;
	if (d >= sl->step * 0.01f)
		Cvar_SetValue (sl->cvar, v);
	else if (!press)
		return;
	M_ThrottledSound ("raven/menu3.wav");
}

/* A press on the bar of a slider row sets that slider from the pointer and
 * holds it for dragging.  A press anywhere else on the row -- the label, the
 * value text -- is left to Enter, which nudges it as it always has. */
static qboolean M_Slider_MousePress (void)
{
	const menusliderset_t	*set = M_SliderSetForState (m_state);
	const menuslider_t	*sl = NULL;
	int			vy, first, row, i;

	if (!set)
		return false;
	vy = M_PointerCanvasY ();
	first = M_OptionsFirstRow (m_state);
	if (vy < first)
		return false;
	row = (vy - first) / 8;
	for (i = 0; i < set->count; i++)
	{
		if (set->sliders[i].item == row)
		{
			sl = &set->sliders[i];
			break;
		}
	}
	if (!sl || (set->isskip && set->isskip (row)))
		return false;
	if (sl->requires && !sl->requires->integer)
		return false;
	if (!MenuPointer_SliderBarDrawn (Cvar_VariableValue (sl->cvar), sl->vmin,
					 sl->off_at_min))
		return false;
	if (!MenuPointer_OnSlider (M_PointerCanvasX (), set->slider_x))
		return false;

	*set->cursor = row;
	m_grab = MGRAB_SLIDER;
	m_grab_state = m_state;
	m_grab_slider = sl;
	m_grab_slider_x = set->slider_x;
	M_Slider_SetFromPointer (sl, set->slider_x, true);
	return true;
}

/* Resolve a uniform vertical list click against [first, first + count*stride). */
static int M_ClickRow (int vy, int first, int stride, int count)
{
	int	row;

	if (count <= 0 || stride <= 0 || vy < first)
		return -1;
	row = (vy - first) / stride;
	return row < count ? row : -1;
}

/* Offer a pointer press to the current menu before it becomes Enter.
 * Returns true if the press was handled (slider/scrollbar grab) or fell in
 * empty space (must not activate a stale row); false to run Enter on the
 * resolved row. */
static qboolean M_MousePress (void)
{
	int	vx = M_PointerCanvasX ();
	int	vy = M_PointerCanvasY ();
	int	row;

	m_grab = MGRAB_NONE;
	/* Confirm and quit prompts own their own answer hit-testing in M_Keydown. */
	if (m_state == m_confirm || m_state == m_quit || m_state == m_help ||
	    m_state == m_video || m_state == m_search)
		return false;
	/* Resolve the press, not the last frame's hover. A click in the
	 * margin above Main must not activate a stale row. */
	if (m_state == m_main)
	{
		if (!MenuPointer_OnCanvas (vx))
			return true;
		return M_QuakeMenus () ? M_QMain_MousePress () : M_MainHover (MAIN_FIRST_ROW) < 0;
	}
	if (m_state == m_mods)
		return M_Mods_MousePress ();
	if (m_state == m_maps)
		return M_Maps_MousePress ();
	if (m_state == m_keys)
		return M_Keys_MousePress ();
	if (m_state == m_jshexen2)
		return M_Jsp_MousePress ();
	if (m_state == m_quakemodes)
		return M_QuakeModes_MousePress ();
#ifdef GLQUAKE
	if (m_state == m_advanced)
	{
		row = M_ClickRow (vy, M_OptionsFirstRow (m_state), 8, ADV_ITEMS);
		if (vx < 8 || vx >= 236 || row < 0 || M_Advanced_IsSkip (row))
			return true;
		advanced_cursor = row;
		return false;
	}
#endif
	if (M_Slider_MousePress ())
		return true;
	if (!MenuPointer_OnCanvas (vx))
		return true;

	switch (m_state)
	{
	case m_singleplayer:
		if (M_QuakeMenus ())
		{
			row = M_ClickRow (vy, QMENU_TOP, 20, QSP_ITEMS);
			if (row < 0)
				return true;
			m_qsp_cursor = row;
			return false;
		}
		row = M_ClickRow (vy, 60, 20, M_SinglePlayer_Items ());
		if (row < 0)
			return true;
		m_singleplayer_cursor = row;
		return false;

	case m_difficulty:
		row = M_ClickRow (vy, 60, 20, DIFF_ITEMS);
		if (row < 0)
			return true;
		m_diff_cursor = row;
		return false;

	case m_class:
		row = M_ClickRow (vy, 60, 20, M_ClassLimit ());
		if (row < 0)
			return true;
		m_class_cursor = row;
		return false;

	case m_load:
	case m_save:
	case m_mload:
	case m_msave:
		row = M_ClickRow (vy, M_QuakeMenus () ? QMENU_TOP : 60, 8, MAX_SAVEGAMES);
		if (row < 0)
			return true;
		load_cursor = row;
		return false;

	case m_multiplayer:
		row = M_ClickRow (vy, 60, 20, MULTIPLAYER_ITEMS);
		if (row < 0)
			return true;
		m_multiplayer_cursor = row;
		return false;

	case m_setup:
		row = MenuPointer_HitTable (vy, setup_cursor_table, NUM_SETUP_CMDS, 0, 8);
		if (row < 0)
			return true;
		setup_cursor = row;
		return false;

	case m_net:
		row = M_ClickRow (vy, 72, 20, StartingGame ? 1 : NET_ITEMS);
		if (row < 0)
			return true;
		m_net_cursor = row;
		return false;

	case m_lanconfig:
		row = MenuPointer_HitTable (vy, lanConfig_cursor_table,
					    JoiningGame ? NUM_LANCONFIG_CMDS : 2, 0, 8);
		if (row < 0)
			return true;
		lanConfig_cursor = row;
		return false;

	case m_gameoptions:
		row = MenuPointer_HitTable (vy, gameoptions_cursor_table, NUM_GAMEOPTIONS, 28, 8);
		if (row < 0)
			return true;
		gameoptions_cursor = row;
		return false;

	case m_slist:
		row = M_ClickRow (vy, 60, 8, hostCacheCount);
		if (row < 0)
			return true;
		slist_cursor = row;
		return false;

	case m_options:
		if (M_QuakeMenus ())
		{
			row = M_ClickRow (vy, QOPT_TOP, 8, QOPT_ITEMS);
			if (row < 0 || !M_QOption_Selectable (row))
				return true;
			m_qopt_cursor = row;
			return false;
		}
		row = M_ClickRow (vy, 92, 8, OPTIONS_ITEMS);
		if (row < 0)
			return true;
		options_cursor = row;
		return false;

	case m_display:
		row = M_ClickRow (vy, 92, 8, DISP_ITEMS);
		if (row < 0 || M_Display_IsSkip (row))
			return true;
		display_cursor = row;
		return false;

	case m_rendering:
		row = M_ClickRow (vy, M_OptionsFirstRow (m_rendering), 8, REND_ITEMS);
		if (row < 0 || M_Rendering_IsSkip (row))
			return true;
		rendering_cursor = row;
		return false;

	case m_graphics:
		row = M_ClickRow (vy, M_OptionsFirstRow (m_graphics), 8, GFX_ITEMS);
		if (row < 0 || M_Graphics_IsSkip (row))
			return true;
		graphics_cursor = row;
		return false;

	case m_sound:
		row = M_ClickRow (vy, 92, 8, SND_ITEMS);
		if (row < 0)
			return true;
		sound_cursor = row;
		return false;

	case m_game:
		row = M_ClickRow (vy, M_OptionsFirstRow (m_game), 8, GAME_ITEMS);
		if (row < 0 || M_Game_IsSkip (row))
			return true;
		game_cursor = row;
		return false;

	case m_gamepad:
		row = M_ClickRow (vy, 90, 8, GPAD_ITEMS);
		if (row < 0)
			return true;
		gamepad_cursor = row;
		return false;

	case m_mapskill:
		row = M_ClickRow (vy, 60, 20, NUM_DIFFLEVELS);
		if (row >= 0)
		{
			mapskill_cursor = row;
			return false;
		}
		if (mapskill_canresume && vy >= MAPSKILL_RESUME_Y - 4 && vy < MAPSKILL_RESUME_Y + 16)
		{
			mapskill_cursor = NUM_DIFFLEVELS;
			return false;
		}
		return true;

#if defined(H2W_INTEGRATED)
	case m_hwservers:
		for (row = 0; row < HWSERVERS_ITEMS; row++)
		{
			int ry = M_HWServers_RowY (row);
			if (vy >= ry && vy < ry + 8)
			{
				hwservers_cursor = row;
				hwservers_offrow = false;
				return false;
			}
		}
		return true;
#endif

	default:
		return false;
	}
}

/* Once per drawn frame, ahead of the hover tests.  Ends a grab the moment its
 * button is up or its menu is gone (Escape mid-drag, a menu change, focus
 * loss -- in_sdl.c zeroes the bits for the last two), else follows the
 * pointer. */
static void M_Pointer_Think (void)
{
	if (m_grab == MGRAB_NONE)
		return;
	if (!(menu_mouse_buttons & MENU_MOUSE_LEFT) || m_grab_state != m_state)
	{
		m_grab = MGRAB_NONE;
		m_grab_slider = NULL;
		return;
	}
	if (!menu_mouse_moved)
		return;

	if (m_grab == MGRAB_SLIDER && m_grab_slider)
		M_Slider_SetFromPointer (m_grab_slider, m_grab_slider_x, false);
	else if (m_grab == MGRAB_SCROLLBAR)
	{
		if (m_grab_state == m_mods)
			M_Mods_DragScrollbar ();
		else if (m_grab_state == m_maps)
			M_Maps_DragScrollbar ();
		else if (m_grab_state == m_keys)
			M_Keys_DragScrollbar ();
		else if (m_grab_state == m_jshexen2)
			M_Jsp_DragScrollbar ();
	}
}


/*
================
M_Keys_NoteConflict

Called just before a bind is issued.  If `key` already carries a different
command in the table this bind will write to, remember what is about to lose
it, preferring the bindlist's human label over the raw command string.

Same-command rebinds are not conflicts: Hexen II allows two keys per action,
so pressing a key that already runs this action is a no-op worth staying
quiet about.
================
*/
static void M_Keys_NoteConflict (int key, const char *command)
{
	const char	*prev;
	const char	*label;
	int		i;

	keys_conflict_msg[0] = '\0';

	/* The caller hands us whatever keycode arrived, and the gamepad alt
	 * remap above shifts it; bound before indexing either table. */
	if (key < 0 || key >= MAX_KEYS)
		return;

	prev = keys_tap ? doublebindings[key] : keybindings[key];
	if (!prev || !*prev)
		return;
	if (!strcmp (prev, command))
		return;

	label = prev;
	for (i = 0; i < keys_numcommands; i++)
	{
		if (!strcmp (keys_bindlist[i][0], prev))
		{
			label = keys_bindlist[i][1];
			break;
		}
	}

	q_snprintf (keys_conflict_msg, sizeof(keys_conflict_msg), "%s taken from %s",
		    Key_KeynumToDisplayString (key), label);
	keys_conflict_time = realtime;
}

void M_Keybind (int key)
{
	char	cmd[80];
	const char *command = keys_bindlist[keys_cursor][0];
	S_LocalSound ("raven/menu1.wav");
	if (key != K_ESCAPE && key != '`')
	{
		/* Gamepad alt-modifier second layer (Ironwail 7a2038a):
		 * unless we're binding the modifier command itself, ignore a press
		 * of the modifier key (so the user can hold it without binding it),
		 * and redirect a base gamepad button to its _ALT variant while the
		 * modifier is held. */
		if (strcmp (command, "+altmodifier") != 0)
		{
			if (Key_IsGamepadAltModifier (key))
				return;		/* stay in bind mode, wait for the real button */
			if (Key_GetGamepadAltModifierState () &&
			    key >= K_GP_A && key <= K_GP_START)
				key += K_GP_ALT_OFFSET;
		}
		/* After the alt-modifier remap above, so the reported key is the
		 * one actually being written. */
		M_Keys_NoteConflict (key, command);

		q_snprintf (cmd, sizeof(cmd), "%s \"%s\" \"%s\"\n",
			    keys_tap ? "bind2" : "bind",
			    Key_KeynumToString (key), command);
		Cbuf_InsertText (cmd);
	}

	Key_SetDest (key_menu);
}

static int M_GamepadMenuKey (int key)
{
	/* Gamepad menu navigation: A=Enter, B=Escape (Western/Xbox/Steam Deck
	 * convention). Lets a gamepad-only player traverse menus without a
	 * keyboard. uhexen2-x552. */
	if (key == K_GP_A)
		return K_ENTER;
	if (key == K_GP_B)
		return K_ESCAPE;
	/* D-pad → arrows so menu nav works alongside the new K_GP_DPAD_*
	 * keycodes that exist for in-game bindings. uhexen2-x552. */
	if (key == K_GP_DPAD_UP || key == K_GP_DPAD_DOWN ||
	    key == K_GP_DPAD_LEFT || key == K_GP_DPAD_RIGHT)
	{
		/* Debounce repeats of the same direction.  A d-pad press should move
		 * the cursor exactly one item, but on a Steam Deck one press was
		 * moving two — the device filter added in in_sdl.c for uhexen2-flj2
		 * covers the duplicate-device case, and this covers any other source
		 * of a doubled press (Steam Input's own d-pad auto-repeat, say) that
		 * we cannot see from here.  The window is deliberately short: it is
		 * far longer than the milliseconds a duplicate takes to arrive, and
		 * far shorter than a deliberate second tap, so navigation stays
		 * responsive.  Only menu navigation is affected — in-game d-pad
		 * bindings still see every K_GP_DPAD_* event. */
		static double	dpad_next_ok;
		static int	dpad_last;
		const double	DPAD_MENU_DEBOUNCE = 0.1;

		if (key == dpad_last && realtime < dpad_next_ok)
			return 0;
		dpad_last = key;
		dpad_next_ok = realtime + DPAD_MENU_DEBOUNCE;

		if (key == K_GP_DPAD_UP)
			key = K_UPARROW;
		else if (key == K_GP_DPAD_DOWN)
			key = K_DOWNARROW;
		else if (key == K_GP_DPAD_LEFT)
			key = K_LEFTARROW;
		else
			key = K_RIGHTARROW;
	}
	return key;
}

void M_Keydown (int key, qboolean repeat)
{
	/* Mouse support: click=Enter, wheel=Up/Down.  A click the pointer layer
	 * claims (slider bar, scrollbar) stops here.  The button bit is what makes
	 * it a pointer click: the web touch overlay sends K_MOUSE1 without one,
	 * and that must stay a plain Enter. */
	if (key == K_MOUSE1)
	{
		qboolean	pointer = (menu_mouse_buttons & MENU_MOUSE_LEFT) != 0;

		/* A click on an answer row takes the prompt away, and the second
		 * click of a double click would land as Enter on whatever menu is
		 * under the pointer now: a double click on "cancel" over the Save
		 * menu saved over a slot. */
		if (pointer && realtime < m_click_lockout)
			return;
		if (!repeat && pointer && M_MousePress ())
			return;
		if (m_state == m_confirm || m_state == m_quit)
		{
			/* Not Enter here: see M_Confirm_ClickKey. */
			key = M_Confirm_ClickKey (menu_touch_key, pointer,
					M_PointerCanvasX (), M_PointerCanvasY ());
			if (!key)
				return;
			if (key != K_ENTER)
				m_click_lockout = realtime + CLICK_LOCKOUT;
		}
		else
			key = K_ENTER;
	}
	else if (key == K_MWHEELUP)
		key = K_UPARROW;
	else if (key == K_MWHEELDOWN)
		key = K_DOWNARROW;
	else if (key == K_MOUSE2 || key == K_MOUSE4)
	{
		/* Ironwail-style back navigation (#3942): right-click and side-back
		 * button exit the current submenu / close the menu.  Key binding
		 * routes to M_Keybind instead of M_Keydown, so MOUSE2/MOUSE4 still
		 * bind in Key Setup (#856). */
		int		bit = (key == K_MOUSE2) ? MENU_MOUSE_RIGHT : MENU_MOUSE_X1;
		qboolean	pointer = (menu_mouse_buttons & bit) != 0;

		if (repeat || !pointer || !ui_mouse.integer)
			return;
		m_grab = MGRAB_NONE;
		m_grab_slider = NULL;
		key = K_ESCAPE;
	}
	else if (!(key = M_GamepadMenuKey (key)))
		return;

	/* Suppress key repeat for everything except navigation/escape */
	if (repeat)
	{
		switch (key)
		{
		case K_UPARROW: case K_DOWNARROW:
		case K_LEFTARROW: case K_RIGHTARROW:
		case K_ESCAPE:
			break;
		default:
			return;
		}
	}

	switch (m_state)
	{
	case m_none:
		return;

	case m_main:
		M_Main_Key (key);
		return;

	case m_singleplayer:
		M_SinglePlayer_Key (key);
		return;

	case m_difficulty:
		M_Difficulty_Key (key);
		return;

	case m_class:
		M_Class_Key (key);
		return;

	case m_load:
		M_Load_Key (key);
		return;

	case m_save:
		M_Save_Key (key);
		return;

	case m_mload:
		M_MLoad_Key (key);
		return;

	case m_msave:
		M_MSave_Key (key);
		return;

	case m_multiplayer:
		M_MultiPlayer_Key (key);
		return;

	case m_setup:
		M_Setup_Key (key);
		return;

	case m_net:
		M_Net_Key (key);
		return;

	case m_options:
		M_Options_Key (key);
		return;

	case m_display:
		M_Display_Key (key);
		return;
	case m_rendering:
		M_Rendering_Key (key);
		return;
	case m_graphics:
		M_Graphics_Key (key);
		return;
	case m_advanced:
#ifdef GLQUAKE
		M_Advanced_Key (key);
#endif
		return;
	case m_sound:
		M_Sound_Key (key);
		return;
	case m_game:
		M_Game_Key (key);
		return;
	case m_jshexen2:
		M_Jsp_Key (key);
		return;

	case m_keys:
		M_Keys_Key (key);
		return;

	case m_video:
		M_Video_Key (key);
		return;

	case m_gamepad:
		M_Gamepad_Key (key);
		return;

	case m_mods:
		M_Mods_Key (key);
		return;

	case m_quakemodes:
		M_QuakeModes_Key (key);
		return;

	case m_maps:
		M_Maps_Key (key);
		return;

	case m_mapskill:
		M_MapSkill_Key (key);
		return;

	case m_help:
		M_Help_Key (key);
		return;

	case m_quit:
		M_Quit_Key (key);
		return;

	case m_confirm:
		M_ConfirmKey (key);
		return;

	case m_lanconfig:
		M_LanConfig_Key (key);
		return;

	case m_gameoptions:
		M_GameOptions_Key (key);
		return;

	case m_search:
		M_Search_Key (key);
		break;

	case m_slist:
		M_ServerList_Key (key);
		return;

	case m_hwservers:
#if defined(H2W_INTEGRATED)
		M_HWServers_Key (key);
#endif
		return;

	case m_hwconnect:
#if defined(H2W_INTEGRATED)
		M_HWConnect_Key (key);
#endif
		return;
	}
}


static void M_ConfigureNetSubsystem(void)
{
// enable/disable net systems to match desired config

	Cbuf_AddText ("stopdemo\n");

	if (TCPIPConfig)
		net_hostport = lanConfig_port;
}


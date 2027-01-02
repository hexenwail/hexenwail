#!/usr/bin/env python3
"""A menu keeps the pointer free; nothing takes it back behind the menu's back (#91).

Relative mouse mode stops SDL tracking the pointer, and the menus read the
pointer for hover.  Opening a menu releases it; leaving one takes it back.
Two things took it back while a menu was still up, so hover was dead:

  - the paths that re-grab on their own (window focus regained, unpause,
    _enable_mouse changed) called IN_ActivateMouse unconditionally, so the
    window's first focus or an alt-tab back captured the pointer;
  - M_Options_Draw called IN_ActivateMouse every frame, which killed hover in
    Options and every submenu reached from it.

Now the menu opening or closing decides: Key_SetDest calls
IN_MenuPointerFollowDest on a transition into or out of key_menu, and the
capture-on-their-own paths go through IN_ReactivateMouse.  A menu holds the
pointer only with ui_mouse on. Key Setup must bind every mouse button with
either setting, not just the one used for menu navigation (#856).

Drive Key_SetDest and the real SDL input client with synthetic buttons.
"""

from pathlib import Path
import subprocess
import sys
import tempfile
from input_harness import compile_input
ROOT = Path(__file__).resolve().parents[1]


def function(text, signature):
    """The definition of signature, skipping any forward declaration."""
    start = text.index(signature)
    while ";" in text[start:text.index("{", start)]:
        start = text.index(signature, start + 1)
    brace = text.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


KEYS_C = ROOT / "engine/hexen2/keys.c"
SRC = r'''
#define dest key_dest
#include "input_fixture.h"
#undef dest
static qboolean key_gamekey, prev_gamekey;
void Key_UpdateTextInputMode (void) {}
''' + \
    function(KEYS_C.read_text(), "void Key_SetDest (keydest_t dest)") + r'''
static void bind (int key, int down)
{
	if (down && key_dest == key_menubind)
		Key_SetDest (key_menu);
}
static int button (unsigned char b, int down)
{
	delivered = 0;
	send_event ((SDL_Event){.button = {
		.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP,
		.button = b, .down = down}});
	return delivered;
}

static void check_buttons (void)
{
	const int expected[] = {0, K_MOUSE1, K_MOUSE3, K_MOUSE2, K_MOUSE4, K_MOUSE5};
	for (int b = 1; b <= 5; b++)
	{
		Key_SetDest (key_menubind);
		menu_mouse_moved = 0;
		assert (button (b, 1) == expected[b]);
		assert (key_dest == key_menu);
		assert (menu_mouse_buttons == (ui_mouse.integer ? MENU_MOUSE_BUTTON(b) : 0));
		assert (button (b, 0) == -expected[b]);
		assert (!menu_mouse_buttons);
		assert (!menu_mouse_moved);
		Key_SetDest (key_game);
		assert (button (b, 1) == expected[b]);
		assert (button (b, 0) == -expected[b]);
	}
	Key_SetDest (key_menu);
}

int main (void)
{
	/* In game, the mouse is captured. */
	ui_mouse.integer = _enable_mouse.integer = 1;
	px = 8.5f; py = 11.5f;
	on_key = bind;
	IN_Init ();
	assert (captured);

	/* A menu opening releases it -- by keybind too (save, load, quit). */
	Key_SetDest (key_menu);		assert (!captured);
	/* Focus regained, unpause, _enable_mouse: not under the menu. */
	IN_ReactivateMouse ();		assert (!captured);
	/* Binding mode is still the menu. */
	Key_SetDest (key_menubind);	assert (!captured);
	check_buttons ();
	/* Ironwail-style menu navigation (#3942): right-click (SDL 3 -> MOUSE2)
	 * and mouse back (SDL 4 -> MOUSE4) are delivered without warping hover,
	 * while middle (2) and forward (5) remain filtered outside key_menubind. */
	for (int b = 2; b <= 5; b++)
	{
		const int expected[] = {0, K_MOUSE1, K_MOUSE3, K_MOUSE2, K_MOUSE4, K_MOUSE5};
		in_debugmouse.integer = 1;
		menu_mouse_moved = 0;
		if (b == 3 || b == 4)
		{
			assert (button (b, 1) == expected[b]);
			assert (menu_mouse_buttons == MENU_MOUSE_BUTTON(b));
			assert (!menu_mouse_moved);
			assert (button (b, 0) == -expected[b]);
			assert (!menu_mouse_buttons && !menu_mouse_moved);
		}
		else
		{
			assert (!button (b, 1));
			assert (strstr (trace, "not sent to Key_Event: menu navigation"));
			button (b, 0);
			assert (!menu_mouse_moved && !menu_mouse_buttons);
		}
	}
	assert (!button (0, 1) && !button (6, 1));
	menu_mouse_moved = 0;
	assert (button (1, 1) == K_MOUSE1 && menu_mouse_buttons == 1);
	assert (menu_mouse_moved && menu_mouse_x == 17 && menu_mouse_y == 23);
	assert (button (1, 0) == -K_MOUSE1 && !menu_mouse_buttons);
	Key_SetDest (key_menu);		assert (!captured);
	/* Closing it takes the mouse back, whichever exit does it. */
	Key_SetDest (key_game);		assert (captured);
	/* In game the self-initiated paths capture. */
	IN_DeactivateMouse ();
	IN_ReactivateMouse ();		assert (captured);
	/* Console and chat are not menus: no transition, no change. */
	captures = releases = 0;
	Key_SetDest (key_console);	assert (captured && !captures && !releases);
	assert (!button (1, 1) && con_mouse_button_down);
	assert (button (1, 0) == -K_MOUSE1 && !con_mouse_button_down);
	assert (button (3, 1) == K_MOUSE2 && button (3, 0) == -K_MOUSE2);
	assert (button (2, 1) == K_MOUSE3 && button (2, 0) == -K_MOUSE3);
	Key_SetDest (key_game);		assert (captured && !captures && !releases);
	/* Menu over the console, and back to the console: captured again. */
	Key_SetDest (key_menu);		assert (!captured);
	Key_SetDest (key_console);	assert (captured);

	/* ui_mouse off: buttons still bind, but cannot start a pointer drag. */
	ui_mouse.integer = 0;
	Key_SetDest (key_game);
	Key_SetDest (key_menu);		assert (captured);
	IN_DeactivateMouse ();
	IN_ReactivateMouse ();		assert (captured);
	Key_SetDest (key_menubind);	assert (captured);
	in_mode_set = 1;
	assert (!button (3, 1) && strstr (trace, "not sent to Key_Event: video mode change"));
	assert (button (3, 0) == -K_MOUSE2 && strstr (trace, ") sent to Key_Event"));
	in_mode_set = 0;
	IN_DeactivateMouse ();
	assert (!button (2, 1) && strstr (trace, "not sent to Key_Event: mouse inactive"));
	IN_ReactivateMouse ();
	check_buttons ();

	puts ("ok   a menu holds the pointer while open (with ui_mouse), the game takes it back");
	return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = compile_input(tmp, SRC)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    sys.stdout.write(r.stdout)
    if r.returncode:
        sys.exit("FAIL pointer ownership:\n" + r.stderr)

print("PASS a menu keeps the pointer free (#91)")

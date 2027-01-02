/* in_sdl.c -- SDL3 game input code.
 *
 * Copyright (C) 2001  contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  Steven Atkinson, O.Sezer, Sander van Dijk
 * Copyright (C) 2025  uHexen2 contributors
 *
 * Gamepad support modeled after Ironwail (SDL3 Gamepad API, circular
 * deadzone, power-curve easing).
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

#include "sdl_inc.h"
#include "quakedef.h"
#include "cfgfile.h"
#include "menu_pointer.h"

#include <math.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

static qboolean	prev_gamekey;

/* ================================================================
   Mouse
   ================================================================ */

cvar_t		m_filter = {"m_filter", "1", CVAR_ARCHIVE};
static cvar_t	m_rawinput = {"m_rawinput", "1", CVAR_ARCHIVE};
/* Echoes every key event with its scancode, its keycode and the Quake keynum
 * the two resolve to.  Not archived, and not a feature so much as an answer to
 * a recurring support question: a field tester reporting "this bind does
 * nothing" cannot otherwise tell a key the engine never saw from a key it saw
 * and mapped somewhere else, and neither can we.  uhexen2-a5nn.36 */
static cvar_t	in_debugkeys = {"in_debugkeys", "0", CVAR_NONE};
static cvar_t	in_debugmouse = {"in_debugmouse", "0", CVAR_NONE};
extern cvar_t	ui_mouse;	/* declared in menu.c, next to the menus it governs */
extern cvar_t	mwheelthreshold;	/* declared in cl_main.c, with the other mouse knobs */
static qboolean	rawinput_active;

/* Wheel travel banked but not yet paid out as key events, in WHEEL_DELTA
 * units.  See IN_MouseWheel below.  uhexen2-a5nn.38 */
static float	mwheel_accum;

static int	old_mouse_x, old_mouse_y;
/* True only while Hexenwail_TouchKey is delivering a key.  K_MOUSE1 reaches
 * the menu from three places -- a pointer click (menu_mouse_buttons bit set),
 * a click with ui_mouse off (no bit) and the web touch overlay's attack
 * button (no bit either) -- and only the last is a deliberate "accept", so it
 * has to be marked positively rather than inferred from the missing bit. */
qboolean	menu_touch_key;

#ifdef __EMSCRIPTEN__
static float	touch_look_x, touch_look_y;
/* Degrees of turn per CSS pixel of drag on the web look pad (IN_TouchLook). */
static cvar_t	touch_lookspeed = {"touch_lookspeed", "0.25", CVAR_ARCHIVE};

EMSCRIPTEN_KEEPALIVE int Hexenwail_TouchKey (int key, int down)
{
	if (key <= 0 || key > K_GP_DPAD_RIGHT)
		return 0;
	menu_touch_key = true;
	Key_Event(key, down ? true : false);
	menu_touch_key = false;
	return 1;
}

EMSCRIPTEN_KEEPALIVE void Hexenwail_TouchLook (double dx, double dy)
{
	touch_look_x += (float)dx;
	touch_look_y += (float)dy;
}
#endif

/* Menu cursor position (screen coordinates) */
int		menu_mouse_x, menu_mouse_y;
qboolean	menu_mouse_moved;
/* Counts the times the pointer has been seen to move while the menu owned
 * input.  Unlike menu_mouse_moved it is never cleared, and it is raised
 * neither by a click nor by a motion event that leaves the pointer where it
 * was last seen.  A prompt compares counts to tell whether the pointer was
 * moved onto an answer or merely found there. */
unsigned int	menu_mouse_motions;
/* Held SDL mouse buttons, MENU_MOUSE_BUTTON(b) per button, so a menu can tell
 * a press-drag from a click (issue #137).  Set only by real SDL button events
 * while the menu owns input and ui_mouse is on.  A clear bit does not mean
 * "not a mouse": with ui_mouse off a real click arrives without it, as the
 * web touch overlay's K_MOUSE1 does (see menu_touch_key). */
int		menu_mouse_buttons;

/* The pointer in framebuffer pixels, which is what menu.c's canvas inverse
 * expects: SDL reports window points, and at any pixel density but 1 (or on
 * the software web renderer, always) those are a different space. */
static void IN_MenuPointer (int *x, int *y)
{
	float	mx, my, fx, fy;

	SDL_GetMouseState (&mx, &my);
	VID_PointerToFramebuffer (mx, my, &fx, &fy);
	*x = (int)fx;
	*y = (int)fy;
}

static qboolean	mouseactive = false;
static qboolean	mouseinitialized = false;
static qboolean	mouseactivatetoggle = false;
static qboolean	mouseshowtoggle = true;

static const int buttonremap[] =
{
	K_MOUSE1,
	K_MOUSE3,	/* SDL middle button */
	K_MOUSE2,	/* SDL right button */
	K_MOUSE4,
	K_MOUSE5
};


/* ================================================================
   Gamepad (SDL3 Gamepad API)
   ================================================================ */

static SDL_Gamepad	*gp_active = NULL;

static qboolean IN_JoyActive (void);
static SDL_JoystickID	gp_active_id = 0;
static gamepad_type_t	gp_type = GAMEPAD_TYPE_UNKNOWN;
/* gp_active's position in SDL_GetGamepads(), which is what joy_device
 * counts in; -1 when no pad is open.  Positions shift as pads come and go,
 * so it is re-synced on every hotplug event. */
static int		gp_active_index = -1;

/* cvars (non-static so menu.c can read them) */
cvar_t	in_gamepad = {"gamepad", "1", CVAR_ARCHIVE};
/* Ironwail's joy_device: which connected pad to use, by position in the
 * device list; -1 uses none, and a pad plugged in later does not override
 * that.  When the pad in use is unplugged and another remains, the other
 * is used and joy_device follows it; unplugging the last pad leaves
 * joy_device alone, so the choice survives a cable coming loose. */
cvar_t	joy_device = {"joy_device", "0", CVAR_ARCHIVE};
cvar_t	joy_deadzone_look = {"joy_deadzone_look", "0.175", CVAR_ARCHIVE};
cvar_t	joy_deadzone_move = {"joy_deadzone_move", "0.175", CVAR_ARCHIVE};
cvar_t	joy_deadzone_trigger = {"joy_deadzone_trigger", "0.2", CVAR_ARCHIVE};
cvar_t	joy_sensitivity_yaw = {"joy_sensitivity_yaw", "240", CVAR_ARCHIVE};
cvar_t	joy_sensitivity_pitch = {"joy_sensitivity_pitch", "130", CVAR_ARCHIVE};
cvar_t	joy_exponent = {"joy_exponent", "2", CVAR_ARCHIVE};
cvar_t	joy_exponent_move = {"joy_exponent_move", "2", CVAR_ARCHIVE};
cvar_t	joy_invert = {"joy_invert", "0", CVAR_ARCHIVE};
cvar_t	joy_swapmovelook = {"joy_swapmovelook", "0", CVAR_ARCHIVE};
cvar_t	joy_rumble = {"joy_rumble", "0", CVAR_ARCHIVE};
/* Ironwail's: rumble and gyro act only while the pad is the input last used,
 * unless this is set.  It does NOT gate the sticks or buttons -- upstream's
 * IN_JoyMove reads the pad regardless, and so does ours.  GitHub #409. */
cvar_t	joy_always_active = {"joy_always_active", "0", CVAR_ARCHIVE};

/* The input device last used: what joy_always_active 0 compares against.
 * Keyboard and text input, mouse buttons and the wheel (not motion, as
 * upstream: a nudged mouse is not a switch of device), gamepad buttons and
 * sticks or triggers past their deadzones. */
typedef enum { IN_LAST_NONE, IN_LAST_KEYBOARD, IN_LAST_MOUSE, IN_LAST_GAMEPAD, IN_LAST_JOYSTICK } in_lastactive_t;
static in_lastactive_t	in_lastactive = IN_LAST_NONE;
/* Outer-edge saturation thresholds: any magnitude within `outer` of 1.0
 * snaps to full deflection.  Compensates for sticks that can't reliably
 * reach 32767/-32768 in the corners.  Per-stick because cheap pads often
 * have looser tolerance on whichever stick gets more use (Ironwail
 * parity, uhexen2-0g4t). */
cvar_t	joy_outer_threshold_look = {"joy_outer_threshold_look", "0.02", CVAR_ARCHIVE};
cvar_t	joy_outer_threshold_move = {"joy_outer_threshold_move", "0.02", CVAR_ARCHIVE};
/* RGB color for the controller LED (PS4/PS5/Steam Deck etc.).  Format:
 * "r g b" 0-255.  Empty string = don't override (whatever SDL/OS set).
 * Applied on gamepad open and whenever the cvar changes.  Pure aesthetic
 * (Ironwail parity, uhexen2-3fpt). */
cvar_t	joy_led = {"joy_led", "", CVAR_ARCHIVE};
/* Flick stick: right-stick gesture aim (Jibb Smart's GDC technique),
 * Ironwail's IN_JoyMove computation and cvars (uhexen2-98oo, #1269).
 * Pushing the look stick past joy_flick_deadzone turns yaw to the
 * stick's direction, eased out over joy_flick_time seconds.  While the
 * stick stays out, turning it turns the view by the same angle, with
 * moves under joy_flick_noise_thresh degrees a frame damped.
 *
 * joy_flick_recenter: 0..1, the fraction of the pitch held when a flick
 *     starts that the flick takes off, on the same easing as its yaw.
 * joy_flick_adjust_speed: a rate, per second.  Each frame turns
 *     min(1, frametime * rate) of the stick rotation still owed, so the
 *     total always equals the stick's own turn; 0 turns it at once.
 *
 * Unlike Ironwail, flick works without a gyro, and the stick's Y axis
 * keeps steering pitch on the conventional analog path. */
cvar_t	joy_flick              = {"joy_flick",              "0",     CVAR_ARCHIVE};
cvar_t	joy_flick_time         = {"joy_flick_time",         "0.125", CVAR_ARCHIVE};
cvar_t	joy_flick_deadzone     = {"joy_flick_deadzone",     "0.9",   CVAR_ARCHIVE};
cvar_t	joy_flick_noise_thresh = {"joy_flick_noise_thresh", "2.0",   CVAR_ARCHIVE};
cvar_t	joy_flick_recenter     = {"joy_flick_recenter",     "0.0",   CVAR_ARCHIVE};
cvar_t	joy_flick_adjust_speed = {"joy_flick_adjust_speed", "30.0",  CVAR_ARCHIVE};
/* Gyroscope aiming (Ironwail parity, uhexen2-xpbi): SDL3 reads the
 * controller's built-in gyro (PS4/PS5/Steam Deck/Switch Pro) and adds
 * its yaw/pitch rates to viewangles.  Layers on top of analog/flick
 * yaw — particularly useful as a fine-aim supplement to coarse stick.
 *
 * gyro_mode: 0-3 are Ironwail's gyromode_t, so its configs carry over:
 *            0 = always on (button ignored), 1 = on only while the gyro
 *            button is held, 2 = off while the button is held, 3 = both
 *            axes reversed while the button is held.  4 (ours, the
 *            default) = off while the look stick is deflected past
 *            joy_deadzone_look.  Any other value acts as 0, as upstream.
 *            The button is +gyroactive, or Ironwail's name for it,
 *            +gyroaction.  Before #723, 2 was the stick mode and 3 was
 *            "off while held"; IN_GyroPeekConfig carries such a config
 *            over (2 -> 4, 3 -> 2).
 * in_gyro_cfgver: marks config.cfg as written with the numbering above.
 *                 Not a setting; a config without it predates #723.
 * gyro_turning_axis: 0 = Y axis (rotate controller vertically), 1 = Z
 *                    (roll axis, for users who hold the pad flat).
 * gyro_noise_thresh: per-axis deg/sec threshold; rates below this are
 *                    dropped as drift.
 * gyro_calibration_x/y/z: per-axis static offsets, set by the
 *                         `gyro_calibrate` command (sits the controller
 *                         still, averages 300 samples). */
cvar_t	gyro_enable            = {"gyro_enable",            "1",   CVAR_ARCHIVE};
cvar_t	gyro_mode              = {"gyro_mode",              "4",   CVAR_ARCHIVE};
cvar_t	in_gyro_cfgver         = {"in_gyro_cfgver",         "1",   CVAR_ARCHIVE};
cvar_t	gyro_turning_axis      = {"gyro_turning_axis",      "0",   CVAR_ARCHIVE};
cvar_t	gyro_yawsensitivity    = {"gyro_yawsensitivity",    "2.5", CVAR_ARCHIVE};
cvar_t	gyro_pitchsensitivity  = {"gyro_pitchsensitivity",  "2.5", CVAR_ARCHIVE};
cvar_t	gyro_noise_thresh      = {"gyro_noise_thresh",      "1.5", CVAR_ARCHIVE};
cvar_t	gyro_calibration_x     = {"gyro_calibration_x",     "0",   CVAR_ARCHIVE};
cvar_t	gyro_calibration_y     = {"gyro_calibration_y",     "0",   CVAR_ARCHIVE};
cvar_t	gyro_calibration_z     = {"gyro_calibration_z",     "0",   CVAR_ARCHIVE};

/* axis state for edge-detected trigger/stick key events */
typedef struct {
	float	x, y;
} stickpair_t;

static stickpair_t	gp_old_move, gp_old_look;
static qboolean		gp_old_ltrigger, gp_old_rtrigger;

/* Flick stick state, as Ironwail's (in_sdl.c `flick`) */
static struct
{
	float	yaw;		/* stick direction the flick turns to, degrees */
	float	pitch;		/* pitch when the flick started */
	float	yaw_delta;	/* stick rotation not yet turned */
	float	prev_lerp_frac;
	float	prev_angle;
	float	prev_scale;
} flick;

/* Gyro state (uhexen2-xpbi) */
#define GYRO_CAL_SAMPLES	300	/* ~2.5s at 120 Hz sensor */
static qboolean		gp_has_gyro = false;
static qboolean		gyro_calibrating = false;
static int		gyro_cal_count = 0;
static float		gyro_cal_sum[3];
static qboolean		gyro_button_held = false;	/* +gyroactive state */

/* The pre-#723 gyro_mode config.cfg holds, until config.cfg sets it;
 * -1 = nothing to carry over. */
static int		gyro_mode_oldcfg = -1;

/* gyro_mode values; 0-3 in Ironwail's gyromode_t order (input.h). */
enum {
	GYRO_BUTTON_IGNORED,
	GYRO_BUTTON_ENABLES,
	GYRO_BUTTON_DISABLES,
	GYRO_BUTTON_INVERTS_DIR,
	GYRO_STICK_SUPPRESSES
};

/* map SDL3 gamepad buttons to engine keycodes */
static int IN_GPButtonToKey (SDL_GamepadButton btn)
{
	switch (btn)
	{
	case SDL_GAMEPAD_BUTTON_SOUTH:		return K_GP_A;
	case SDL_GAMEPAD_BUTTON_EAST:		return K_GP_B;
	case SDL_GAMEPAD_BUTTON_WEST:		return K_GP_X;
	case SDL_GAMEPAD_BUTTON_NORTH:		return K_GP_Y;
	case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:	return K_GP_LSHOULDER;
	case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:	return K_GP_RSHOULDER;
	case SDL_GAMEPAD_BUTTON_LEFT_STICK:	return K_GP_LTHUMB;
	case SDL_GAMEPAD_BUTTON_RIGHT_STICK:	return K_GP_RTHUMB;
	case SDL_GAMEPAD_BUTTON_BACK:		return K_GP_BACK;
	case SDL_GAMEPAD_BUTTON_START:		return K_GP_START;
	/* D-pad emits dedicated K_GP_DPAD_* codes so they can be bound to
	 * in-game actions (inventory cycle by default). M_Keydown translates
	 * them back to arrow keys when key_dest == key_menu so menu nav still
	 * works. uhexen2-x552. */
	case SDL_GAMEPAD_BUTTON_DPAD_UP:	return K_GP_DPAD_UP;
	case SDL_GAMEPAD_BUTTON_DPAD_DOWN:	return K_GP_DPAD_DOWN;
	case SDL_GAMEPAD_BUTTON_DPAD_LEFT:	return K_GP_DPAD_LEFT;
	case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:	return K_GP_DPAD_RIGHT;
	default:				return 0;
	}
}

/* circular deadzone: returns rescaled vector with magnitude [0,1].
 * `outer` saturates the upper edge so worn sticks still reach 1.0. */
static stickpair_t IN_ApplyDeadzone (float x, float y, float deadzone, float outer)
{
	stickpair_t	result = {0, 0};
	float		mag = sqrtf(x*x + y*y);

	if (mag <= deadzone)
		return result;
	if (outer < 0.0f) outer = 0.0f;
	if (outer > 0.5f) outer = 0.5f;	/* don't let a misconfig zero the denominator */

	float scale = fminf(1.0f, (mag - deadzone) / (1.0f - deadzone - outer)) / mag;
	result.x = x * scale;
	result.y = y * scale;
	return result;
}

/* power curve easing: preserves direction, applies pow to magnitude */
static stickpair_t IN_ApplyEasing (stickpair_t in, float exponent)
{
	stickpair_t	result = {0, 0};
	float		mag = sqrtf(in.x*in.x + in.y*in.y);

	if (mag < 0.001f)
		return result;

	float eased = powf(fminf(mag, 1.0f), exponent);
	float scale = eased / mag;
	result.x = in.x * scale;
	result.y = in.y * scale;
	return result;
}

static float IN_GetAxis (SDL_GamepadAxis axis)
{
	if (!gp_active)
		return 0;
	return SDL_GetGamepadAxis(gp_active, axis) / 32768.0f;
}

static void IN_GPKeyEvent (qboolean old_down, qboolean new_down, int key)
{
	if (new_down != old_down)
	{
		in_lastactive = IN_LAST_GAMEPAD;
		Key_Event(key, new_down);
	}
}

/* stick-as-arrows for menu navigation */
static void IN_GPMenuMove (stickpair_t old_s, stickpair_t new_s)
{
	const float threshold = 0.7f;
	IN_GPKeyEvent(old_s.x < -threshold, new_s.x < -threshold, K_LEFTARROW);
	IN_GPKeyEvent(old_s.x >  threshold, new_s.x >  threshold, K_RIGHTARROW);
	IN_GPKeyEvent(old_s.y < -threshold, new_s.y < -threshold, K_UPARROW);
	IN_GPKeyEvent(old_s.y >  threshold, new_s.y >  threshold, K_DOWNARROW);
}

static void IN_ApplyGamepadLED (void);
static void IN_ResetFlickState (void);
static void IN_FlickStickUpdate (float lx, float ly, double dt);
static void IN_GyroMove (void);

static gamepad_type_t IN_ClassifyGamepad (SDL_Gamepad *gp)
{
	SDL_GamepadType t;
	if (!gp)
		return GAMEPAD_TYPE_UNKNOWN;
	t = SDL_GetGamepadType(gp);
	switch (t)
	{
	case SDL_GAMEPAD_TYPE_XBOX360:
	case SDL_GAMEPAD_TYPE_XBOXONE:
		return GAMEPAD_TYPE_XBOX;
	case SDL_GAMEPAD_TYPE_PS3:
	case SDL_GAMEPAD_TYPE_PS4:
	case SDL_GAMEPAD_TYPE_PS5:
		return GAMEPAD_TYPE_PLAYSTATION;
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
	case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
		return GAMEPAD_TYPE_NINTENDO_SWITCH;
	default:
		return GAMEPAD_TYPE_UNKNOWN;
	}
}

gamepad_type_t IN_GetGamepadType (void)
{
	return gp_type;
}

/*
===========
IN_OpenGamepad / IN_CloseGamepad

The one way a pad is opened and the one way it is dropped, at startup and
on hotplug alike.  The hotplug path used to open a pad with SDL_OpenGamepad
alone: a pad connected after launch kept the generic button names, never got
its LED colour and never had its gyro enabled.  Its removal reset neither
gp_type nor gp_has_gyro, so the next pad inherited the last one's button
names and gyro flag.
===========
*/
static void IN_CloseGamepad (qboolean led_off);

static qboolean IN_OpenGamepad (SDL_JoystickID id, const char *verb)
{
	static const char *type_names[] = {
		"unknown", "Xbox", "PlayStation", "Nintendo Switch"
	};

	if (gp_active)
		IN_CloseGamepad (false);
	gp_active = SDL_OpenGamepad(id);
	if (!gp_active)
	{
		Con_Printf("Gamepad open failed: %s\n", SDL_GetError());
		return false;
	}
	gp_active_id = id;
	gp_type = IN_ClassifyGamepad(gp_active);
	gp_has_gyro = false;
	Con_Printf("Gamepad %s: \"%s\" (%s)\n", verb,
		SDL_GetGamepadName(gp_active), type_names[gp_type]);
	IN_ApplyGamepadLED();
	/* Enable gyro sensor if the pad reports one (PS4/PS5/Switch
	 * Pro/Steam Deck).  Failures are non-fatal; gp_has_gyro
	 * stays false and IN_GyroMove becomes a no-op. */
	if (SDL_GamepadHasSensor(gp_active, SDL_SENSOR_GYRO))
	{
		if (SDL_SetGamepadSensorEnabled(gp_active, SDL_SENSOR_GYRO, true))
		{
			gp_has_gyro = true;
			Con_Printf("  gyro: enabled\n");
		}
		else
		{
			Con_Printf("  gyro: enable failed (%s)\n", SDL_GetError());
		}
	}
	return true;
}

/* led_off: turn the LED off first, so the pad does not keep glowing after
 * we exit.  Set directly instead of via IN_ApplyGamepadLED(), which would
 * re-apply the user's joy_led colour.  Pads without an LED just fail the call
 * harmlessly.  Not for a pad that was unplugged: it is gone. */
static void IN_CloseGamepad (qboolean led_off)
{
	if (!gp_active)
		return;
	if (led_off)
		SDL_SetGamepadLED(gp_active, 0, 0, 0);
	SDL_CloseGamepad(gp_active);
	gp_active = NULL;
	gp_active_id = 0;
	gp_active_index = -1;
	gp_type = GAMEPAD_TYPE_UNKNOWN;
	gp_has_gyro = false;
	IN_ResetFlickState ();
}

/*
===========
joy_device

IN_GamepadIndexOf: where a pad sits in SDL_GetGamepads(), or -1.
IN_SyncGamepadIndex: re-read gp_active's position (pads before it may have
come or gone) and mirror it into joy_device.
IN_UseGamepad: open the pad at a position, or close for -1.
IN_SetupGamepad: open the pad joy_device names, clamped to what is there.
===========
*/
static int IN_GamepadIndexOf (SDL_JoystickID id, int *count_out)
{
	int		i, count = 0, index = -1;
	SDL_JoystickID	*pads = SDL_GetGamepads (&count);

	for (i = 0; pads && i < count; i++)
	{
		if (pads[i] == id)
			index = i;
	}
	if (pads)
		SDL_free (pads);
	if (count_out)
		*count_out = count;
	return index;
}

static void IN_SetJoyDevice (int index)
{
	gp_active_index = index;	/* first: the callback compares against it */
	if ((int)joy_device.value != index)
		Cvar_SetValueQuick (&joy_device, index);
}

static void IN_SyncGamepadIndex (void)
{
	int	index;

	if (!gp_active)
		return;
	/* Not in the list: it went too, and its own REMOVED event is still
	 * queued (two pads unplugged in one frame).  That event closes it;
	 * writing -1 here would erase the player's choice. */
	index = IN_GamepadIndexOf (gp_active_id, NULL);
	if (index >= 0)
		IN_SetJoyDevice (index);
}

static void IN_UseGamepad (int index, const char *verb)
{
	int		count = 0;
	SDL_JoystickID	*pads, id = 0;

	if (index < 0)
	{
		IN_CloseGamepad (true);
		IN_SetJoyDevice (-1);
		return;
	}
	pads = SDL_GetGamepads (&count);
	if (pads && index < count)
		id = pads[index];
	if (pads)
		SDL_free (pads);
	if (!id)
		return;
	if (gp_active && id == gp_active_id)
	{
		IN_SetJoyDevice (index);
		return;
	}
	if (IN_OpenGamepad (id, verb))
		IN_SetJoyDevice (index);
}

static void IN_SetupGamepad (const char *verb)
{
	int	count = 0, index;
	SDL_JoystickID	*pads = SDL_GetGamepads (&count);

	if (pads)
		SDL_free (pads);
	if (count == 0)
		return;		/* nothing to open; joy_device keeps its value */
	index = (int)joy_device.value;
	if (index < -1)
		index = -1;
	if (index >= count)
		index = count - 1;
	IN_UseGamepad (index, verb);
}

/* joy_device changed, from the console, a config or the menu */
static void Joy_Device_f (cvar_t *var)
{
	if (!in_gamepad.integer || !SDL_WasInit (SDL_INIT_GAMEPAD))
		return;
	if ((int)var->value != gp_active_index)
		IN_SetupGamepad ("opened");
}

/* The Controller menu's Device row: the next pad that opens, in dir. */
void IN_UseNextGamepad (int dir)
{
	int	count = 0, i, j;
	SDL_JoystickID	*pads = SDL_GetGamepads (&count);

	if (pads)
		SDL_free (pads);
	if (count < 1 || !in_gamepad.integer)
		return;
	for (i = 0, j = gp_active_index; i < count; i++)
	{
		j = (j + dir + count) % count;
		IN_UseGamepad (j, "opened");
		if (gp_active && gp_active_index == j)
			return;
	}
}

const char *IN_GamepadName (void)
{
	return gp_active ? SDL_GetGamepadName (gp_active) : NULL;
}

/* SDL reports every gamepad as a joystick too. Keep the two device lists
 * separate: joy_device (even -1) never turns a mapped pad into a raw stick. */
static cvar_t joystick = {"joystick", "0", CVAR_ARCHIVE};
static cvar_t joyadvanced = {"joyadvanced", "0", CVAR_ARCHIVE};
static cvar_t joyadvaxis[] = {
	{"joyadvaxisx", "0", CVAR_ARCHIVE}, {"joyadvaxisy", "0", CVAR_ARCHIVE},
	{"joyadvaxisz", "0", CVAR_ARCHIVE}, {"joyadvaxisr", "0", CVAR_ARCHIVE},
	{"joyadvaxisu", "0", CVAR_ARCHIVE}, {"joyadvaxisv", "0", CVAR_ARCHIVE}
};

enum { JOY_FORWARD = 1, JOY_PITCH, JOY_SIDE, JOY_YAW, JOY_RELATIVE = 16 };
static struct {
	cvar_t threshold, sensitivity;
} joy_control[] = {
	{{"joyforwardthreshold", "0.15", CVAR_ARCHIVE}, {"joyforwardsensitivity", "-1", CVAR_ARCHIVE}},
	{{"joypitchthreshold",   "0.15", CVAR_ARCHIVE}, {"joypitchsensitivity",    "1", CVAR_ARCHIVE}},
	{{"joysidethreshold",    "0.15", CVAR_ARCHIVE}, {"joysidesensitivity",    "-1", CVAR_ARCHIVE}},
	{{"joyyawthreshold",     "0.15", CVAR_ARCHIVE}, {"joyyawsensitivity",     "-1", CVAR_ARCHIVE}}
};

static SDL_Joystick *raw_stick;
static SDL_JoystickID raw_id;
static int raw_axes, raw_buttons;
static float raw_relative[SDL_arraysize(joyadvaxis)];

static void IN_JoystickKey (int key, qboolean down)
{
	if (Key_IsDown (key) == down)
		return;
	in_lastactive = IN_LAST_JOYSTICK;
	if (in_debugkeys.integer)
		Con_Printf ("in_debugkeys: %s joystick -> %s\n", down ? "down" : "up", Key_KeynumToString (key));
	Key_Event (key, down);
}

static void IN_CloseJoystick (void)
{
	int key;

	if (!raw_stick)
		return;
	/* Do not clear the keyboard or the mapped pad along with this stick. */
	for (key = K_JOY1; key <= K_AUX32; ++key)
		IN_JoystickKey (key, false);
	SDL_CloseJoystick (raw_stick);
	raw_stick = NULL;
	raw_id = 0;
	memset (raw_relative, 0, sizeof(raw_relative));
	Con_Printf ("Joystick closed\n");
}

static void IN_SetupJoystick (void)
{
	SDL_JoystickID *ids;
	int count, i;

	if (raw_stick || !joystick.integer || !SDL_WasInit (SDL_INIT_GAMEPAD))
		return;
	ids = SDL_GetJoysticks (&count);
	for (i = 0; ids && i < count; ++i)
	{
		if (SDL_IsGamepad (ids[i]))
			continue;
		raw_stick = SDL_OpenJoystick (ids[i]);
		if (!raw_stick)
		{
			Con_Printf ("Joystick open failed: %s\n", SDL_GetError ());
			continue;
		}
		raw_id = ids[i];
		raw_axes = SDL_GetNumJoystickAxes (raw_stick);
		raw_axes = q_min (raw_axes, (int)SDL_arraysize(joyadvaxis));
		/* The fifth button is AUX5 in old configs. The POV owns AUX29-32
		 * if present; don't let a button release a held hat direction. */
		raw_buttons = SDL_GetNumJoystickHats (raw_stick) > 0 ? 28 : 32;
		Con_Printf ("Joystick opened: \"%s\" (%d axes)\n", SDL_GetJoystickName (raw_stick), raw_axes);
		break;
	}
	SDL_free (ids);
}

static void IN_JoystickChanged (cvar_t *var)
{
	if (var->integer)
		IN_SetupJoystick ();
	else
		IN_CloseJoystick ();
}

/* The mapping is live. Make the old update command useful for identifying
 * axis order and checking centre offsets without leaving the console. */
static void IN_JoyAdvancedUpdate_f (void)
{
	int i;

	IN_SetupJoystick ();
	if (!raw_stick)
	{
		Con_Printf ("No active unmapped joystick (joystick %d)\n", joystick.integer);
		return;
	}
	Con_Printf ("Joystick: %s\n", SDL_GetJoystickName (raw_stick));
	for (i = 0; i < raw_axes; ++i)
		Con_Printf ("  %s: %+.3f\n", joyadvaxis[i].name, SDL_GetJoystickAxis (raw_stick, i) / 32768.0f);
}

static void IN_JoystickMove (void)
{
	int i, control;
	float value, rate;
	float speed = ((in_speed.state & 1) ^ !!cl_alwaysrun.integer) ? cl_movespeedkey.value : 1;
	qboolean looking = CL_MouseLookActive ();

	for (i = 0; i < raw_axes; ++i)
	{
		if (joyadvanced.integer)
			control = joyadvaxis[i].integer;
		else if (i == 0)
			control = JOY_YAW;
		else if (i == 1)
			control = looking ? JOY_PITCH : JOY_FORWARD;
		else
			break;

		rate = host_frametime;
		if (control == (JOY_RELATIVE | JOY_PITCH) || control == (JOY_RELATIVE | JOY_YAW))
		{
			/* A relative report is a delta, not a level. Never replay the
			 * last sample at render frequency while the device is idle. */
			control &= ~JOY_RELATIVE;
			value = raw_relative[i];
			rate = 180;
		}
		else
		{
			if (control < JOY_FORWARD || control > JOY_YAW)
				continue;
			value = SDL_GetJoystickAxis (raw_stick, i) / 32768.0f;
			if (control == JOY_YAW && ((in_strafe.state & 1) || (lookstrafe.integer && looking)))
			{
				control = JOY_SIDE;
				value = -value;
			}
			if (fabsf (value) <= joy_control[control - 1].threshold.value)
				continue;
			if (control == JOY_YAW)
				rate *= cl_yawspeed.value;
			else if (control == JOY_PITCH)
				rate *= cl_pitchspeed.value;
		}
		if (!value || (control == JOY_PITCH && !looking))
			continue;
		in_lastactive = IN_LAST_JOYSTICK;
		value *= joy_control[control - 1].sensitivity.value * speed;
		/* The host resets analogmove once per render frame. Sum this
		 * frame's axes with the pad, not with pending mouse deltas. */
		switch (control)
		{
		case JOY_FORWARD: cl.analogmove.forwardmove += value * 200; break;
		case JOY_SIDE:    cl.analogmove.sidemove += value * 225; break;
		case JOY_YAW:     cl.viewangles[YAW] += value * rate; break;
		case JOY_PITCH:
			if (!joyadvanced.integer && m_pitch.value < 0)
				value = -value;
			cl.viewangles[PITCH] += value * rate;
			V_StopPitchDrift ();
			break;
		}
	}
	CL_ClampPitch ();
}

/*
===========
IN_VirtualPad_f

in_virtualpad ps5 | xbox | stick      replace any virtual pads with one
in_virtualpad add ps5 | xbox | stick  attach one more
in_virtualpad set N button|axis|hat INDEX VALUE  send an input (zero-based)
in_virtualpad remove N        detach the Nth attached (0 = first)
in_virtualpad off             detach all

A test hook, not a player setting: SDL virtual gamepads arrive and leave
through the real hotplug events (SDL_EVENT_GAMEPAD_ADDED / _REMOVED), so a
headless run can check what a pad connected after launch gets, and how
joy_device picks among several, with no hardware.  ps5 declares Sony's
vendor/product (SDL types it PlayStation) and a gyro; xbox declares
Microsoft's and no sensors.
===========
*/
#define MAX_VPADS	4
static SDL_JoystickID	vpad_ids[MAX_VPADS];
static int		vpad_count;

static void IN_VirtualPadDetach (int n)
{
	SDL_DetachVirtualJoystick (vpad_ids[n]);
	memmove (&vpad_ids[n], &vpad_ids[n + 1], (vpad_count - n - 1) * sizeof(vpad_ids[0]));
	vpad_count--;
}

static void IN_VirtualPad_f (void)
{
	SDL_VirtualJoystickDesc		desc;
	static const SDL_VirtualJoystickSensorDesc gyro = { SDL_SENSOR_GYRO, 250.0f };
	const char	*verb = Cmd_Argc() > 1 ? Cmd_Argv(1) : "";
	const char	*kind = verb;
	SDL_JoystickID	id;

	if (!q_strcasecmp (verb, "set"))
	{
		int n, index, value;
		SDL_Joystick *stick;
		const char *input;

		if (Cmd_Argc () != 6)
		{
			Con_Printf ("usage: in_virtualpad set N button|axis|hat INDEX VALUE\n");
			return;
		}
		n = atoi (Cmd_Argv (2));
		input = Cmd_Argv (3);
		index = atoi (Cmd_Argv (4));
		value = atoi (Cmd_Argv (5));
		stick = n >= 0 && n < vpad_count ? SDL_GetJoystickFromID (vpad_ids[n]) : NULL;

		if (!stick)
			Con_Printf ("in_virtualpad: device not open\n");
		else if (!q_strcasecmp (input, "button"))
			SDL_SetJoystickVirtualButton (stick, index, value != 0);
		else if (!q_strcasecmp (input, "axis"))
			SDL_SetJoystickVirtualAxis (stick, index, (Sint16)value);
		else if (!q_strcasecmp (input, "hat"))
			SDL_SetJoystickVirtualHat (stick, index, (Uint8)value);
		return;
	}
	if (!q_strcasecmp (verb, "remove"))
	{
		int n = Cmd_Argc() > 2 ? atoi (Cmd_Argv(2)) : 0;
		if (n >= 0 && n < vpad_count)
			IN_VirtualPadDetach (n);
		return;
	}
	if (!q_strcasecmp (verb, "add"))
		kind = Cmd_Argc() > 2 ? Cmd_Argv(2) : "";
	else
	{
		while (vpad_count)
			IN_VirtualPadDetach (vpad_count - 1);
		if (!q_strcasecmp (verb, "off"))
			return;
	}
	if (q_strcasecmp (kind, "ps5") && q_strcasecmp (kind, "xbox") && q_strcasecmp (kind, "stick"))
	{
		Con_Printf ("usage: in_virtualpad [add] ps5 | xbox | stick, remove N, set N button|axis|hat INDEX VALUE, off\n");
		return;
	}
	if (vpad_count == MAX_VPADS)
	{
		Con_Printf ("in_virtualpad: %d virtual pads already\n", MAX_VPADS);
		return;
	}
	if (!SDL_WasInit (SDL_INIT_GAMEPAD) && !SDL_InitSubSystem (SDL_INIT_GAMEPAD))
	{
		Con_Printf ("in_virtualpad: %s\n", SDL_GetError ());
		return;
	}
	SDL_INIT_INTERFACE (&desc);
	desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
	desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
	desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
	if (!q_strcasecmp (kind, "stick"))
	{
		desc.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
		desc.name = "Virtual Stick";
		desc.naxes = 6;
		desc.nbuttons = 32;
		desc.nhats = 1;
	}
	else if (!q_strcasecmp (kind, "ps5"))
	{
		desc.vendor_id = 0x054c;	/* Sony */
		desc.product_id = 0x0ce6;	/* DualSense */
		desc.name = "Virtual DualSense";
		desc.nsensors = 1;
		desc.sensors = &gyro;
	}
	else
	{
		desc.vendor_id = 0x045e;	/* Microsoft */
		desc.product_id = 0x02ea;	/* Xbox One */
		desc.name = "Virtual Xbox";
	}
	id = SDL_AttachVirtualJoystick (&desc);
	if (!id)
		Con_Printf ("in_virtualpad: %s\n", SDL_GetError ());
	else
		vpad_ids[vpad_count++] = id;
}

static void IN_StartupGamepad (void)
{
	int	count;
	SDL_JoystickID	*pads;

	if (safemode || COM_CheckParm("-nojoy") || COM_CheckParm("-nogamepad"))
		return;

	if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
	{
		Con_Printf("Couldn't init SDL gamepad: %s\n", SDL_GetError());
		return;
	}

	IN_SetupJoystick ();
	pads = SDL_GetGamepads(&count);
	if (!pads)
	{
		Con_Printf("Gamepads: could not list devices (%s)\n", SDL_GetError());
		return;
	}
	if (count == 0)
	{
		Con_DPrintf("Gamepads: none detected\n");
		SDL_free(pads);
		return;
	}

	Con_DPrintf("Gamepads detected: %d\n", count);
	for (int i = 0; i < count; i++)
		Con_DPrintf("  #%d: \"%s\"\n", i, SDL_GetGamepadNameForID(pads[i]));

	if (in_gamepad.integer)
		IN_SetupGamepad("opened");

	SDL_free(pads);
}

qboolean IN_HasGamepad (void)
{
	return (gp_active != NULL);
}

static void IN_ShutdownGamepad (void)
{
	IN_CloseJoystick ();
	IN_CloseGamepad (true);
	if (SDL_WasInit(SDL_INIT_GAMEPAD))
		SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

/*
===========
IN_GPMove -- gamepad analog stick input
===========
*/
static void IN_GPMove (void)
{
	float		speed;
	stickpair_t	move_raw, look_raw;
	stickpair_t	move, look;
	float		ltrig, rtrig;
	qboolean	lt_down, rt_down;

	if (!gp_active)
		return;

	if (in_speed.state & 1)
		speed = cl_movespeedkey.value;
	else
		speed = 1;

	/* read raw axes */
	if (joy_swapmovelook.integer)
	{
		look_raw.x = IN_GetAxis(SDL_GAMEPAD_AXIS_LEFTX);
		look_raw.y = IN_GetAxis(SDL_GAMEPAD_AXIS_LEFTY);
		move_raw.x = IN_GetAxis(SDL_GAMEPAD_AXIS_RIGHTX);
		move_raw.y = IN_GetAxis(SDL_GAMEPAD_AXIS_RIGHTY);
	}
	else
	{
		move_raw.x = IN_GetAxis(SDL_GAMEPAD_AXIS_LEFTX);
		move_raw.y = IN_GetAxis(SDL_GAMEPAD_AXIS_LEFTY);
		look_raw.x = IN_GetAxis(SDL_GAMEPAD_AXIS_RIGHTX);
		look_raw.y = IN_GetAxis(SDL_GAMEPAD_AXIS_RIGHTY);
	}

	/* apply circular deadzone + easing */
	move = IN_ApplyDeadzone(move_raw.x, move_raw.y,
				joy_deadzone_move.value, joy_outer_threshold_move.value);
	move = IN_ApplyEasing(move, joy_exponent_move.value);
	look = IN_ApplyDeadzone(look_raw.x, look_raw.y,
				joy_deadzone_look.value, joy_outer_threshold_look.value);
	look = IN_ApplyEasing(look, joy_exponent.value);

	/* triggers */
	ltrig = IN_GetAxis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
	rtrig = IN_GetAxis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
	lt_down = (ltrig > joy_deadzone_trigger.value);
	rt_down = (rtrig > joy_deadzone_trigger.value);

	if (move.x || move.y || look.x || look.y || lt_down || rt_down)
		in_lastactive = IN_LAST_GAMEPAD;	/* joy_always_active, #409 */

	/* in menus: sticks act as arrow keys, triggers as enter */
	if (!Key_IsGameKey())
	{
		IN_GPMenuMove(gp_old_move, move);
		IN_GPKeyEvent(gp_old_ltrigger, lt_down, K_ENTER);
		IN_GPKeyEvent(gp_old_rtrigger, rt_down, K_ENTER);
		gp_old_move = move;
		gp_old_look = look;
		gp_old_ltrigger = lt_down;
		gp_old_rtrigger = rt_down;
		return;
	}

	/* trigger key events */
	IN_GPKeyEvent(gp_old_ltrigger, lt_down, K_GP_LTRIGGER);
	IN_GPKeyEvent(gp_old_rtrigger, rt_down, K_GP_RTRIGGER);
	gp_old_ltrigger = lt_down;
	gp_old_rtrigger = rt_down;
	gp_old_move = move;
	gp_old_look = look;

	/* Movement.  ASSIGNED, not accumulated, and into cl.analogmove rather
	 * than the caller's cmd: this is a deflection sampled at render rate and
	 * consumed at tick rate, so summing it would scale the commanded speed
	 * by render_fps / sv_physfps.  See the field's comment in client.h. */
	cl.analogmove.sidemove = move.x * speed * 225;
	cl.analogmove.forwardmove = -(move.y * speed * 200);

	/* look — yaw via flick stick if enabled, else conventional analog.
	 * Pitch always uses the conventional path. */
	if (joy_flick.value)
	{
		/* Raw, pre-deadzone: flick has its own, joy_flick_deadzone. */
		IN_FlickStickUpdate(look_raw.x, look_raw.y, host_frametime);
	}
	else
	{
		IN_ResetFlickState ();
		cl.viewangles[YAW] -= look.x * joy_sensitivity_yaw.value * host_frametime;
	}
	if (look.x != 0 || look.y != 0)
		V_StopPitchDrift();
	cl.viewangles[PITCH] += look.y * joy_sensitivity_pitch.value * host_frametime *
				(joy_invert.integer ? -1.0f : 1.0f);

	/* Clamp the combined stick and gyro motion, not the two separately. */
	IN_GyroMove ();
	CL_ClampPitch ();
}

static void IN_ResetFlickState (void)
{
	memset (&flick, 0, sizeof(flick));
}

/* Ironwail's NormalizeAngle: -180..180, without fmod's sign handling. */
static float IN_FlickNormalizeAngle (float degrees)
{
	degrees += 180.f;
	degrees -= floor (degrees * (1.f/360.f)) * 360.f;
	degrees -= 180.f;
	return degrees;
}

static float IN_FlickStickEasing (float frac)
{
	frac = 1.f - frac;
	frac = 1.f - frac * frac;
	return frac;
}

/*
===========
IN_FlickStickUpdate  (uhexen2-98oo, #1269)

Ironwail's flick block from IN_JoyMove, on raw (pre-deadzone) look-stick
deflection and the frame time.  Turns cl.viewangles[YAW], and PITCH by
joy_flick_recenter; the caller handles stick pitch.
===========
*/
static void IN_FlickStickUpdate (float lx, float ly, double dt)
{
	float		angle, scale, lerp_frac, delta;
	qboolean	isactive, wasactive;

	/* stick up = 0, right = 90: a + turn is to the right, so yaw goes down */
	angle = IN_FlickNormalizeAngle (atan2 (ly, lx) * (180.0 / M_PI) + 90.f);
	scale = sqrtf (lx * lx + ly * ly);

	isactive = scale > joy_flick_deadzone.value;
	wasactive = flick.prev_scale > joy_flick_deadzone.value;
	if (isactive != wasactive)
	{
		if (!wasactive)	/* start a new flick */
		{
			flick.prev_lerp_frac = 0.f;
			flick.yaw = angle;
			flick.pitch = cl.viewangles[PITCH];
		}
	}
	else if (isactive)	/* turning the held stick */
	{
		delta = IN_FlickNormalizeAngle (angle - flick.prev_angle);
		if (joy_flick_noise_thresh.value > 0.f)
		{
			float filter_scale = fabs (delta) / joy_flick_noise_thresh.value;
			if (filter_scale < 1.f)
			{
				filter_scale = 0.05f + (1.f - 0.05f) * (filter_scale * filter_scale);
				delta *= filter_scale;
				angle = IN_FlickNormalizeAngle (flick.prev_angle + delta);
			}
		}
		flick.yaw_delta += delta;
	}

	/* the rotation still owed, at joy_flick_adjust_speed per second */
	if (joy_flick_adjust_speed.value > 0.f)
		delta = flick.yaw_delta * q_min (1.0, dt * joy_flick_adjust_speed.value);
	else
		delta = flick.yaw_delta;
	if (fabs (delta) > 0.01)
	{
		cl.viewangles[YAW] -= delta;
		flick.yaw_delta -= delta;
	}

	if (joy_flick_time.value > 0.f)
	{
		lerp_frac = flick.prev_lerp_frac + dt / joy_flick_time.value;
		lerp_frac = lerp_frac < 0.f ? 0.f : (lerp_frac > 1.f ? 1.f : lerp_frac);
	}
	else
		lerp_frac = 1.f;

	delta = IN_FlickStickEasing (lerp_frac) - IN_FlickStickEasing (flick.prev_lerp_frac);
	cl.viewangles[YAW] -= flick.yaw * delta;
	cl.viewangles[PITCH] -= flick.pitch * delta *
		(joy_flick_recenter.value < 0.f ? 0.f :
		 joy_flick_recenter.value > 1.f ? 1.f : joy_flick_recenter.value);

	flick.prev_scale = scale;
	flick.prev_angle = angle;
	flick.prev_lerp_frac = lerp_frac;
}

static void IN_JoyFlickChanged (cvar_t *var)
{
	(void)var;
	IN_ResetFlickState ();
}

/* What gyro_mode makes of this frame: 1 = steer, 0 = drop the frame,
 * -1 = steer with both axes reversed (Ironwail negates its scale, which
 * multiplies yaw and pitch alike). */
static int IN_GyroModeSign (int mode, qboolean button_held, qboolean stick_deflected)
{
	switch (mode)
	{
	case GYRO_BUTTON_ENABLES:
		return button_held ? 1 : 0;
	case GYRO_BUTTON_DISABLES:
		return button_held ? 0 : 1;
	case GYRO_BUTTON_INVERTS_DIR:
		return button_held ? -1 : 1;
	case GYRO_STICK_SUPPRESSES:
		return stick_deflected ? 0 : 1;
	default:
		return 1;
	}
}

/*
===========
IN_GyroMove  (uhexen2-xpbi)

Reads angular velocity from the controller's built-in gyro and writes
the rates into cl.viewangles, scaled by per-axis sensitivity and gated
by per-axis noise threshold.  Subtracts the user's calibration offsets
to cancel constant drift.  Active when gyro_enable=1, the pad has a
gyro, and IN_GyroModeSign allows it.
===========
*/
static void IN_GyroMove (void)
{
	float	data[3];
	float	ratex, ratey, ratez;
	float	yawrate, pitchrate;
	int	mode, sign;
	qboolean	stick_deflected = false;

	if (!gp_active || !gp_has_gyro || !gyro_enable.integer)
		return;

	if (!SDL_GetGamepadSensorData(gp_active, SDL_SENSOR_GYRO, data, 3))
		return;

	/* SDL returns rad/s; we work in deg/s throughout. */
	ratex = data[0] * (180.0f / (float)M_PI);
	ratey = data[1] * (180.0f / (float)M_PI);
	ratez = data[2] * (180.0f / (float)M_PI);

	/* Calibration capture takes priority: drop view input, accumulate. */
	if (gyro_calibrating)
	{
		gyro_cal_sum[0] += ratex;
		gyro_cal_sum[1] += ratey;
		gyro_cal_sum[2] += ratez;
		gyro_cal_count++;
		if (gyro_cal_count >= GYRO_CAL_SAMPLES)
		{
			float n = (float)GYRO_CAL_SAMPLES;
			Cvar_SetValueQuick(&gyro_calibration_x, gyro_cal_sum[0] / n);
			Cvar_SetValueQuick(&gyro_calibration_y, gyro_cal_sum[1] / n);
			Cvar_SetValueQuick(&gyro_calibration_z, gyro_cal_sum[2] / n);
			Con_Printf("Gyro calibrated: x=%.3f y=%.3f z=%.3f deg/s\n",
				gyro_calibration_x.value,
				gyro_calibration_y.value,
				gyro_calibration_z.value);
			gyro_calibrating = false;
		}
		return;
	}

	/* Calibration above runs regardless; turning the view does not. */
	if (!IN_JoyActive ())
		return;

	/* Ironwail's IN_GyroMove gates (#766): no turning while paused, outside
	 * key_game (menus, console, chat), or in a cutscene.  host.c already
	 * calls IN_Move only in key_game and IN_Move already stops for a
	 * camera, so those two are the cheap belt to its braces; cl.paused is
	 * the one nothing caught, and a paused game kept turning under a gyro.
	 * Hexen II's cutscenes are cl.v.cameramode and the intermission
	 * screens, where the view is not the player's to turn. */
	if (cl.paused || Key_GetDest () != key_game)
		return;
	if (cl.v.cameramode || cl.intermission)
		return;

	ratex -= gyro_calibration_x.value;
	ratey -= gyro_calibration_y.value;
	ratez -= gyro_calibration_z.value;

	mode = gyro_mode.integer;
	if (mode == GYRO_STICK_SUPPRESSES)
	{
		SDL_GamepadAxis ax_x = joy_swapmovelook.integer ?
			SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX;
		SDL_GamepadAxis ax_y = joy_swapmovelook.integer ?
			SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY;
		float lx = IN_GetAxis(ax_x);
		float ly = IN_GetAxis(ax_y);
		stick_deflected = sqrtf(lx*lx + ly*ly) > joy_deadzone_look.value;
	}
	sign = IN_GyroModeSign (mode, gyro_button_held, stick_deflected);
	if (sign == 0)
		return;

	yawrate   = gyro_turning_axis.integer ? ratez : ratey;
	pitchrate = ratex;

	/* Smooth noise gate: linear ramp from threshold to 2× threshold. */
	{
		float th = gyro_noise_thresh.value;
		float ax, gy, gp;
		if (th > 0.0f)
		{
			ax = fabsf(yawrate);
			gy = (ax < th) ? 0.0f
			   : (ax < 2.0f * th) ? (ax - th) / th
			   : 1.0f;
			yawrate *= gy;
			ax = fabsf(pitchrate);
			gp = (ax < th) ? 0.0f
			   : (ax < 2.0f * th) ? (ax - th) / th
			   : 1.0f;
			pitchrate *= gp;
		}
	}

	/* Zoom narrows the view, so turn proportionally slower (#766). */
	{
		float scale = sign * SCR_ZoomFovScale ();
		yawrate   *= scale;
		pitchrate *= scale;
	}

	cl.viewangles[YAW]   -= yawrate   * gyro_yawsensitivity.value   * host_frametime;
	cl.viewangles[PITCH] += pitchrate * gyro_pitchsensitivity.value * host_frametime *
				(joy_invert.integer ? -1.0f : 1.0f);

	if (yawrate != 0 || pitchrate != 0)
		V_StopPitchDrift();
}

/*
===========
IN_GyroPeekConfig  (#723)

Before #723 gyro_mode 2 was the stick mode and 3 "off while held"; they
are 4 and 2 now.  Every config.cfg carries gyro_mode (archived cvars are
all written), so one without in_gyro_cfgver was written with the old
numbering.  This peeks at config.cfg alone, just before the startup
script execs it (at init, and on a gamedir switch through IN_GyroNewGame),
and remembers an old 2 or 3, the file's last gyro_mode line as exec
leaves it.  The first set to that value is the script's `exec config.cfg`
(default.cfg does not set gyro_mode), and IN_GyroModeChanged rewrites it
there; autoexec.cfg runs after, so a value the user sets there is left
alone.  Keying on the value rather than on the first set keeps a
hand-edited config with two gyro_mode lines right.  in_gyro_cfgver stays
1 in memory, so the next config write carries it and this happens once
per config.cfg.
===========
*/
static void IN_GyroPeekConfig (void)
{
	static const char *vars[] = { "in_gyro_cfgver", "gyro_mode" };
	char	mode[64], ver[64];
	int	pending = -1;

	gyro_mode_oldcfg = -1;
	q_strlcpy (mode, gyro_mode.string, sizeof(mode));
	q_strlcpy (ver, in_gyro_cfgver.string, sizeof(ver));
	Cvar_SetQuick (&in_gyro_cfgver, "0");
	/* A missing file or missing line must not make the previous game's
	 * mode 2 or 3 look like an unversioned setting in this game. */
	Cvar_SetQuick (&gyro_mode, gyro_mode.default_string);
	CFG_ReadCvars (vars, 2);
	if (in_gyro_cfgver.integer < 1 && (gyro_mode.integer == 2 || gyro_mode.integer == 3))
		pending = gyro_mode.integer;
	/* Put memory back.  With a remap pending gyro_mode must differ from
	 * config.cfg's line, or exec'ing it is no change and never reaches
	 * the callback.  A remap still pending from before was cleared above,
	 * so CFG_ReadCvars' own set cannot fire it. */
	Cvar_SetQuick (&in_gyro_cfgver, ver);
	Cvar_SetQuick (&gyro_mode, pending < 0 ? mode : gyro_mode.default_string);
	gyro_mode_oldcfg = pending;
}

/* Gamedir switch: the new searchpath's config.cfg is about to be exec'd. */
void IN_GyroNewGame (void)
{
	if (!(gyro_mode.flags & CVAR_REGISTERED))
		return;
	CFG_OpenConfig ("config.cfg");
	IN_GyroPeekConfig ();
	CFG_CloseConfig ();
}

static void IN_GyroModeChanged (cvar_t *var)
{
	int	old = gyro_mode_oldcfg;

	if (old < 0 || var->integer != old)
		return;
	gyro_mode_oldcfg = -1;
	Cvar_SetValueQuick (var, old == 2 ? GYRO_STICK_SUPPRESSES : GYRO_BUTTON_DISABLES);
	Con_Printf ("gyro_mode %d from an older config.cfg is now %d (#723)\n",
		    old, var->integer);
}

static void IN_GyroActiveDown_f (void) { gyro_button_held = true;  }
static void IN_GyroActiveUp_f   (void) { gyro_button_held = false; }

static void IN_GyroCalibrate_f (void)
{
	if (!gp_active || !gp_has_gyro)
	{
		Con_Printf("gyro_calibrate: no gyro-capable gamepad open\n");
		return;
	}
	gyro_cal_sum[0] = gyro_cal_sum[1] = gyro_cal_sum[2] = 0;
	gyro_cal_count  = 0;
	gyro_calibrating = true;
	Con_Printf("Calibrating gyro — hold controller still for ~3 seconds...\n");
}

/*
===========
IN_ApplyGamepadLED -- parse joy_led "r g b" (0-255) and set LED.
Empty / unparseable string leaves the LED untouched.
===========
*/
static void IN_ApplyGamepadLED (void)
{
	int	r, g, b;
	const char *s;

	if (!gp_active)
		return;
	s = joy_led.string;
	if (!s || !*s)
		return;
	if (sscanf(s, "%d %d %d", &r, &g, &b) != 3)
		return;
	if (r < 0) r = 0; else if (r > 255) r = 255;
	if (g < 0) g = 0; else if (g > 255) g = 255;
	if (b < 0) b = 0; else if (b > 255) b = 255;
	SDL_SetGamepadLED(gp_active, (Uint8)r, (Uint8)g, (Uint8)b);
}

static void IN_JoyLEDChanged (cvar_t *var)
{
	(void)var;
	IN_ApplyGamepadLED();
}

/* Ironwail's IN_JoyActive: a pad is open, and either joy_always_active or it
 * was the input last used.  Gates rumble and gyro only.  GitHub #409. */
static qboolean IN_JoyActive (void)
{
	return gp_active != NULL && (joy_always_active.integer || in_lastactive == IN_LAST_GAMEPAD);
}

/*
===========
IN_GPRumble -- trigger haptic feedback
===========
*/
void IN_GPRumble (float low_freq, float high_freq, Uint32 duration_ms)
{
	if (!IN_JoyActive () || gyro_calibrating || joy_rumble.value <= 0)
		return;
	SDL_RumbleGamepad(gp_active,
			  (Uint16)(low_freq * joy_rumble.value * 65535),
			  (Uint16)(high_freq * joy_rumble.value * 65535),
			  duration_ms);
}


/* ================================================================
   Mouse functions
   ================================================================ */

void IN_ShowMouse (void)
{
	if (!mouseshowtoggle)
	{
		SDL_ShowCursor();
		mouseshowtoggle = true;
	}
}

void IN_HideMouse (void)
{
	if (mouseshowtoggle)
	{
		SDL_HideCursor();
		mouseshowtoggle = false;
	}
}

/* ============================================================
   NOTES on enabling-disabling the mouse:
   - In windowed mode, mouse is temporarily disabled in main
     menu, so the un-grabbed pointer can be used for desktop
     This state is stored in menu_disabled_mouse as true
   - In fullscreen mode, we don't disable the mouse in menus,
     if we toggle windowed/fullscreen, the above state variable
     is used to correct this in VID_ToggleFullscreen()
   - In the console mode and in the options menu-group, mouse
     is not disabled, and menu_disabled_mouse is set to false
   - Starting a or connecting to a server activates the mouse
     and sets menu_disabled_mouse to false
   - Pausing the game disables (so un-grabs) the mouse, unpausing
     activates it. We don't play with menu_disabled_mouse in
     such cases
*/

static void IN_ApplyRawInput (void)
{
	qboolean want = m_rawinput.integer ? true : false;
	if (want != rawinput_active)
	{
		SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, want ? "0" : "1");
		rawinput_active = want;
	}
}

void IN_ActivateMouse (void)
{
	if (mouseinitialized) {
	    if (!mouseactivatetoggle) {
		if (_enable_mouse.integer)
		{
			mouseactivatetoggle = true;
			mouseactive = true;
			IN_ApplyRawInput();
			SDL_SetWindowRelativeMouseMode(VID_GetWindow(), true);
			/* discard any stale relative motion */
			SDL_GetRelativeMouseState (NULL, NULL);
			/* Who holds the pointer is invisible in a screenshot and
			 * decides whether menu hover works at all (#91). */
			Con_DPrintf ("mouse: captured\n");
		}
	    }
	}
}

void IN_DeactivateMouse (void)
{
	if (mouseinitialized) {
	    if (mouseactivatetoggle) {
		mouseactivatetoggle = false;
		mouseactive = false;
		SDL_SetWindowRelativeMouseMode(VID_GetWindow(), false);
		/* Releasing relative mode can report the window centre as a
		 * motion. Establish a baseline before it can select a menu row. */
		IN_MenuPointer (&menu_mouse_x, &menu_mouse_y);
		Con_DPrintf ("mouse: released\n");
	    }
	}
}

/*
===========
IN_MenuOwnsPointer / IN_ReactivateMouse / IN_MenuPointerFollowDest

Who holds the pointer: an open menu, or the game.  GitHub #91.

Relative mode stops SDL tracking the pointer, and the menus read the pointer
for hover (menu_mouse_x/y, from SDL_EVENT_MOUSE_MOTION).  So a menu has to
hold it free, and the game has to take it back when the menu closes.  That
used to be done call site by call site: the main menu released it, a dozen
menu exits captured it, and every path that captured on its own -- the
window regaining focus, unpausing, _enable_mouse changing, a video restart,
the borderless toggle -- did so with the menu still up, so the window's
first focus or an alt-tab back left the menu with dead hover.  Menus opened
from the game by key (save, load, options, quit, class) never released it at
all, and exits that forgot to capture left the game with no mouselook.

Now the transition decides: Key_SetDest calls IN_MenuPointerFollowDest when
the destination enters or leaves key_menu, and the capture-on-their-own paths
go through IN_ReactivateMouse.

A menu holds the pointer only with ui_mouse on.  Key Setup accepts mouse
buttons with or without pointer capture.

Keyed on the key destination rather than menu_disabled_mouse: that flag is
written in five places and read in one, while key_menu is what the menu
input path itself tests.  key_menubind carries the key_menu bit.
===========
*/
qboolean IN_MenuOwnsPointer (void)
{
	return (Key_GetDest () & key_menu) && ui_mouse.integer;
}

void IN_ReactivateMouse (void)
{
	if (IN_MenuOwnsPointer ())
		return;
	IN_ActivateMouse ();
}

void IN_MenuPointerFollowDest (void)
{
	if (IN_MenuOwnsPointer ())
		IN_DeactivateMouse ();
	else
		IN_ActivateMouse ();
}

static void IN_StartupMouse (void)
{
	if (safemode || COM_CheckParm ("-nomouse"))
	{
		SDL_SetWindowRelativeMouseMode(VID_GetWindow(), false);
		return;
	}

	old_mouse_x = old_mouse_y = 0;
	mouseinitialized = true;
	IN_ApplyRawInput();
	/* A video restart from the Display menu lands here with the menu up. */
	if (_enable_mouse.integer && !IN_MenuOwnsPointer ())
	{
		mouseactivatetoggle = true;
		mouseactive = true;
		Con_DPrintf ("mouse: captured\n");
		SDL_SetWindowRelativeMouseMode(VID_GetWindow(), true);
		SDL_GetRelativeMouseState (NULL, NULL);
	}
}

void IN_ClearStates (void)
{
}

qboolean joy_altmodifier_pressed = false;
static void IN_JoyAltModifierDown (void) { joy_altmodifier_pressed = true; }
static void IN_JoyAltModifierUp (void) { joy_altmodifier_pressed = false; }

static void Force_CenterView_f (void)
{
	cl.viewangles[PITCH] = 0;
}


/* ================================================================
   Init / Shutdown / Move
   ================================================================ */

void IN_Init (void)
{
	/* mouse */
	Cvar_RegisterVariable (&m_filter);
#ifdef __EMSCRIPTEN__
	Cvar_RegisterVariable (&touch_lookspeed);
#endif
	Cvar_RegisterVariable (&m_rawinput);
	Cvar_RegisterVariable (&in_debugkeys);
	Cvar_RegisterVariable (&in_debugmouse);

	Cvar_RegisterVariable (&joystick);
	Cvar_SetCallback (&joystick, IN_JoystickChanged);
	Cvar_RegisterVariable (&joyadvanced);
	for (size_t i = 0; i < SDL_arraysize(joyadvaxis); ++i)
		Cvar_RegisterVariable (&joyadvaxis[i]);
	for (size_t i = 0; i < SDL_arraysize(joy_control); ++i)
	{
		Cvar_RegisterVariable (&joy_control[i].threshold);
		Cvar_RegisterVariable (&joy_control[i].sensitivity);
	}
	Cmd_AddCommand ("joyadvancedupdate", IN_JoyAdvancedUpdate_f);

	/* gamepad */
	Cvar_RegisterVariable (&in_gamepad);
	Cvar_RegisterVariable (&joy_device);
	Cvar_SetCallback (&joy_device, Joy_Device_f);
	Cvar_RegisterVariable (&joy_deadzone_look);
	Cvar_RegisterVariable (&joy_deadzone_move);
	Cvar_RegisterVariable (&joy_deadzone_trigger);
	Cvar_RegisterVariable (&joy_sensitivity_yaw);
	Cvar_RegisterVariable (&joy_sensitivity_pitch);
	Cvar_RegisterVariable (&joy_exponent);
	Cvar_RegisterVariable (&joy_exponent_move);
	Cvar_RegisterVariable (&joy_invert);
	Cvar_RegisterVariable (&joy_swapmovelook);
	Cvar_RegisterVariable (&joy_rumble);
	Cvar_RegisterVariable (&joy_always_active);
	Cvar_RegisterVariable (&joy_outer_threshold_look);
	Cvar_RegisterVariable (&joy_outer_threshold_move);
	Cvar_RegisterVariable (&joy_led);
	Cvar_SetCallback (&joy_led, IN_JoyLEDChanged);
	Cvar_RegisterVariable (&joy_flick);
	Cvar_SetCallback (&joy_flick, IN_JoyFlickChanged);
	Cvar_RegisterVariable (&joy_flick_time);
	Cvar_RegisterVariable (&joy_flick_deadzone);
	Cvar_RegisterVariable (&joy_flick_noise_thresh);
	Cvar_RegisterVariable (&joy_flick_recenter);
	Cvar_RegisterVariable (&joy_flick_adjust_speed);
	Cvar_RegisterVariable (&gyro_enable);
	Cvar_RegisterVariable (&gyro_mode);
	Cvar_RegisterVariable (&in_gyro_cfgver);
	IN_GyroPeekConfig ();
	Cvar_SetCallback (&gyro_mode, IN_GyroModeChanged);
	Cvar_RegisterVariable (&gyro_turning_axis);
	Cvar_RegisterVariable (&gyro_yawsensitivity);
	Cvar_RegisterVariable (&gyro_pitchsensitivity);
	Cvar_RegisterVariable (&gyro_noise_thresh);
	Cvar_RegisterVariable (&gyro_calibration_x);
	Cvar_RegisterVariable (&gyro_calibration_y);
	Cvar_RegisterVariable (&gyro_calibration_z);
	Cmd_AddCommand ("gyro_calibrate", IN_GyroCalibrate_f);
	Cmd_AddCommand ("in_virtualpad", IN_VirtualPad_f);
	Cmd_AddCommand ("+gyroactive", IN_GyroActiveDown_f);
	Cmd_AddCommand ("-gyroactive", IN_GyroActiveUp_f);
	/* Ironwail's spelling of the same button, so its binds carry over. */
	Cmd_AddCommand ("+gyroaction", IN_GyroActiveDown_f);
	Cmd_AddCommand ("-gyroaction", IN_GyroActiveUp_f);

	Cmd_AddCommand ("force_centerview", Force_CenterView_f);
	Cmd_AddCommand ("+altmodifier", IN_JoyAltModifierDown);
	Cmd_AddCommand ("-altmodifier", IN_JoyAltModifierUp);

	IN_StartupMouse ();
	IN_StartupGamepad ();

	prev_gamekey = Key_IsGameKey();
}

void IN_Shutdown (void)
{
	IN_DeactivateMouse ();
	IN_ShowMouse ();
	mouseinitialized = false;

	IN_ShutdownGamepad ();
}

void IN_ReInit (void)
{
	IN_StartupMouse ();
	prev_gamekey = Key_IsGameKey();
}


static void IN_MouseMove (usercmd_t *cmd, int mx, int my)
{
	float	accel = CL_MouseAccel (mx, my);
	float	scale = (sensitivity.value + accel) * SCR_ZoomFovScale ();
	float	mouse_x = mx, mouse_y = my;

	if (m_filter.integer)
	{
		mouse_x = (mouse_x + old_mouse_x) * 0.5f;
		mouse_y = (mouse_y + old_mouse_y) * 0.5f;
	}

	old_mouse_x = mx;
	old_mouse_y = my;

	/* Keep the original whole-count filter and sensitivity rounding when
	 * acceleration is off. jsHexen2 retains fractional movement. */
	if (accel)
	{
		mouse_x *= scale;
		mouse_y *= scale;
	}
	else
	{
		mouse_x = truncf (truncf (mouse_x) * scale);
		mouse_y = truncf (truncf (mouse_y) * scale);
	}

	/* CL_MouseLookActive, not the button state: freelook means the same thing
	 * to all three of these tests, and reading the raw state at any one of
	 * them is how the three drift apart.  uhexen2-a5nn.25 */
	if ( (in_strafe.state & 1) || (lookstrafe.integer && CL_MouseLookActive()) )
		cmd->sidemove += m_side.value * mouse_x;
	else
		cl.viewangles[YAW] -= m_yaw.value * mouse_x;

	if (CL_MouseLookActive())
	{
		if (mx || my)
			V_StopPitchDrift ();
	}

	if ( CL_MouseLookActive() && !(in_strafe.state & 1))
	{
		cl.viewangles[PITCH] += m_pitch.value * mouse_y;
		CL_ClampPitch ();
	}
	else
	{
		if ((in_strafe.state & 1) && (cl.v.movetype == MOVETYPE_NOCLIP))
			cmd->upmove -= m_forward.value * mouse_y;
		else
			cmd->forwardmove -= m_forward.value * mouse_y;
	}

	if (cl.idealroll == 0)
	{
		if (cl.v.movetype == MOVETYPE_FLY)
		{
			if (mouse_x < 0)
				cl.idealroll = -10;
			else if (mouse_x > 0)
				cl.idealroll = 10;
		}
	}
}

#ifdef __EMSCRIPTEN__
/* The web page's look pad (web/lib/phone-controls.js, Hexenwail_TouchLook).
 * Always free look: a phone has no other way to look up or down, and routing
 * the drag through IN_MouseMove sent its vertical half to forwardmove whenever
 * freelook was off -- the default -- so dragging up walked the player forward
 * instead of tilting the camera.  Nor does it share m_filter's history with a
 * real mouse.  Its own rate, touch_lookspeed in degrees per CSS pixel of drag:
 * the mouse scale (sensitivity 3 x m_yaw 0.022) gave 0.066, so a full swipe
 * across the pad turned about 30 degrees.  The page's look-sensitivity slider
 * multiplies the pixels before they arrive.  A negative m_pitch (invert
 * mouse) still inverts the pitch, and the pitch limits are the mouse's. */
static void IN_TouchLook (void)
{
	float	dx = touch_look_x, dy = touch_look_y;

	touch_look_x = touch_look_y = 0;
	if (dx == 0.0f && dy == 0.0f)
		return;

	cl.viewangles[YAW] -= touch_lookspeed.value * dx;
	cl.viewangles[PITCH] += (m_pitch.value < 0 ? -1.0f : 1.0f) * touch_lookspeed.value * dy;
	CL_ClampPitch ();
	V_StopPitchDrift ();
}
#endif

static void IN_DiscardMove (void)
{
	if (mouseinitialized)
	{
		old_mouse_x = old_mouse_y = 0;
		SDL_GetRelativeMouseState (NULL, NULL);
	}
#ifdef __EMSCRIPTEN__
	touch_look_x = touch_look_y = 0;
#endif
}

void IN_UpdateViewAngles (void)
{
	// no-op: viewangles are updated by IN_Move called from host.c
}

void IN_Move (usercmd_t *cmd)
{
	float	fx, fy;
	int	x, y;
	qboolean app_active;

	/* cl.analogmove is cleared by the caller, NOT here -- see _Host_Frame.
	 * Clearing it in this function would only cover the frames this function
	 * runs on, and the frames that matter are the ones it does not: host.c
	 * calls IN_Move only while key_dest is key_game, so a menu or console
	 * would leave the last sample standing and the player walking. */

	if (cl.v.cameramode)
	{
		memset (cmd, 0, sizeof(*cmd));
		IN_DiscardMove ();
		return;
	}

	app_active = !VID_IsMinimized();
	x = 0;
	y = 0;

	IN_ApplyRawInput();

	if (mouseactive)
	{
		SDL_GetRelativeMouseState(&fx, &fy);
		x = (int)fx;
		y = (int)fy;
	}
	if (x != 0 || y != 0)
		IN_MouseMove (cmd, x, y);
#ifdef __EMSCRIPTEN__
	IN_TouchLook ();
#endif

	if (app_active)
	{
		IN_GPMove ();
		if (raw_stick && Key_IsGameKey ())
			IN_JoystickMove ();
	}
}

void IN_Commands (void)
{
	/* button events handled by IN_SendKeyEvents() */
}


/* ================================================================
   SDL3 key mapping
   ================================================================ */

/*
===================
IN_SDLScancodeToQuakeKey

Maps physical key positions (scancodes) to Quake key codes.
Used for game bindings so WASD works by physical position
regardless of keyboard layout.
===================
*/
static int IN_SDLScancodeToQuakeKey (SDL_Scancode sc, SDL_Keymod modstate)
{
	/* special keys first */
	switch (sc)
	{
	case SDL_SCANCODE_TAB:		return K_TAB;
	case SDL_SCANCODE_RETURN:	return K_ENTER;
	case SDL_SCANCODE_ESCAPE:	return K_ESCAPE;
	case SDL_SCANCODE_SPACE:	return K_SPACE;
	case SDL_SCANCODE_BACKSPACE:	return K_BACKSPACE;

	case SDL_SCANCODE_UP:		return K_UPARROW;
	case SDL_SCANCODE_DOWN:		return K_DOWNARROW;
	case SDL_SCANCODE_LEFT:		return K_LEFTARROW;
	case SDL_SCANCODE_RIGHT:	return K_RIGHTARROW;

	case SDL_SCANCODE_LALT:
	case SDL_SCANCODE_RALT:		return K_ALT;
	case SDL_SCANCODE_LCTRL:
	case SDL_SCANCODE_RCTRL:	return K_CTRL;
	case SDL_SCANCODE_LSHIFT:
	case SDL_SCANCODE_RSHIFT:	return K_SHIFT;
	case SDL_SCANCODE_LGUI:
	case SDL_SCANCODE_RGUI:		return K_COMMAND;

	case SDL_SCANCODE_DELETE:	return K_DEL;
	case SDL_SCANCODE_INSERT:	return K_INS;
	case SDL_SCANCODE_HOME:		return K_HOME;
	case SDL_SCANCODE_END:		return K_END;
	case SDL_SCANCODE_PAGEUP:	return K_PGUP;
	case SDL_SCANCODE_PAGEDOWN:	return K_PGDN;

	case SDL_SCANCODE_F1:		return K_F1;
	case SDL_SCANCODE_F2:		return K_F2;
	case SDL_SCANCODE_F3:		return K_F3;
	case SDL_SCANCODE_F4:		return K_F4;
	case SDL_SCANCODE_F5:		return K_F5;
	case SDL_SCANCODE_F6:		return K_F6;
	case SDL_SCANCODE_F7:		return K_F7;
	case SDL_SCANCODE_F8:		return K_F8;
	case SDL_SCANCODE_F9:		return K_F9;
	case SDL_SCANCODE_F10:		return K_F10;
	case SDL_SCANCODE_F11:		return K_F11;
	case SDL_SCANCODE_F12:		return K_F12;

	case SDL_SCANCODE_PAUSE:	return K_PAUSE;

	/* numpad */
	case SDL_SCANCODE_NUMLOCKCLEAR:	return K_KP_NUMLOCK;
	case SDL_SCANCODE_KP_0:		return K_KP_INS;
	case SDL_SCANCODE_KP_1:		return K_KP_END;
	case SDL_SCANCODE_KP_2:		return K_KP_DOWNARROW;
	case SDL_SCANCODE_KP_3:		return K_KP_PGDN;
	case SDL_SCANCODE_KP_4:		return K_KP_LEFTARROW;
	case SDL_SCANCODE_KP_5:		return K_KP_5;
	case SDL_SCANCODE_KP_6:		return K_KP_RIGHTARROW;
	case SDL_SCANCODE_KP_7:		return K_KP_HOME;
	case SDL_SCANCODE_KP_8:		return K_KP_UPARROW;
	case SDL_SCANCODE_KP_9:		return K_KP_PGUP;
	case SDL_SCANCODE_KP_PERIOD:	return K_KP_DEL;
	case SDL_SCANCODE_KP_DIVIDE:	return K_KP_SLASH;
	case SDL_SCANCODE_KP_MULTIPLY:	return K_KP_STAR;
	case SDL_SCANCODE_KP_MINUS:	return K_KP_MINUS;
	case SDL_SCANCODE_KP_PLUS:	return K_KP_PLUS;
	case SDL_SCANCODE_KP_ENTER:	return K_KP_ENTER;

	default:
		break;
	}

	/* letter keys: physical US QWERTY positions → lowercase ASCII */
	if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
		return 'a' + (sc - SDL_SCANCODE_A);

	/* number row */
	if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9)
		return '1' + (sc - SDL_SCANCODE_1);
	if (sc == SDL_SCANCODE_0)
		return '0';

	/* punctuation — US layout equivalents */
	switch (sc)
	{
	case SDL_SCANCODE_GRAVE:	return '`';
	case SDL_SCANCODE_MINUS:	return '-';
	case SDL_SCANCODE_EQUALS:	return '=';
	case SDL_SCANCODE_LEFTBRACKET:	return '[';
	case SDL_SCANCODE_RIGHTBRACKET:	return ']';
	case SDL_SCANCODE_BACKSLASH:	return '\\';
	case SDL_SCANCODE_SEMICOLON:	return ';';
	case SDL_SCANCODE_APOSTROPHE:	return '\'';
	case SDL_SCANCODE_COMMA:	return ',';
	case SDL_SCANCODE_PERIOD:	return '.';
	case SDL_SCANCODE_SLASH:	return '/';
	default:
		break;
	}

	return 0;
}

static int IN_SDLKeyToQuakeKey (SDL_Keycode sym, qboolean gamekey, SDL_Keymod modstate)
{
	switch (sym)
	{
	case SDLK_DELETE:	return K_DEL;
	case SDLK_BACKSPACE:	return K_BACKSPACE;
	case SDLK_F1:		return K_F1;
	case SDLK_F2:		return K_F2;
	case SDLK_F3:		return K_F3;
	case SDLK_F4:		return K_F4;
	case SDLK_F5:		return K_F5;
	case SDLK_F6:		return K_F6;
	case SDLK_F7:		return K_F7;
	case SDLK_F8:		return K_F8;
	case SDLK_F9:		return K_F9;
	case SDLK_F10:		return K_F10;
	case SDLK_F11:		return K_F11;
	case SDLK_F12:		return K_F12;
	case SDLK_PAUSE:	return K_PAUSE;
	case SDLK_UP:		return K_UPARROW;
	case SDLK_DOWN:		return K_DOWNARROW;
	case SDLK_RIGHT:	return K_RIGHTARROW;
	case SDLK_LEFT:		return K_LEFTARROW;
	case SDLK_INSERT:	return K_INS;
	case SDLK_HOME:		return K_HOME;
	case SDLK_END:		return K_END;
	case SDLK_PAGEUP:	return K_PGUP;
	case SDLK_PAGEDOWN:	return K_PGDN;
	case SDLK_RSHIFT:
	case SDLK_LSHIFT:	return K_SHIFT;
	case SDLK_RCTRL:
	case SDLK_LCTRL:	return K_CTRL;
	case SDLK_RALT:
	case SDLK_LALT:	return K_ALT;
	case SDLK_RGUI:
	case SDLK_LGUI:	return K_COMMAND;
	case SDLK_NUMLOCKCLEAR:
		return gamekey ? K_KP_NUMLOCK : 0;
	case SDLK_KP_0:
		return gamekey ? K_KP_INS : ((modstate & SDL_KMOD_NUM) ? '0' : K_INS);
	case SDLK_KP_1:
		return gamekey ? K_KP_END : ((modstate & SDL_KMOD_NUM) ? '1' : K_END);
	case SDLK_KP_2:
		return gamekey ? K_KP_DOWNARROW : ((modstate & SDL_KMOD_NUM) ? '2' : K_DOWNARROW);
	case SDLK_KP_3:
		return gamekey ? K_KP_PGDN : ((modstate & SDL_KMOD_NUM) ? '3' : K_PGDN);
	case SDLK_KP_4:
		return gamekey ? K_KP_LEFTARROW : ((modstate & SDL_KMOD_NUM) ? '4' : K_LEFTARROW);
	case SDLK_KP_5:
		return gamekey ? K_KP_5 : '5';
	case SDLK_KP_6:
		return gamekey ? K_KP_RIGHTARROW : ((modstate & SDL_KMOD_NUM) ? '6' : K_RIGHTARROW);
	case SDLK_KP_7:
		return gamekey ? K_KP_HOME : ((modstate & SDL_KMOD_NUM) ? '7' : K_HOME);
	case SDLK_KP_8:
		return gamekey ? K_KP_UPARROW : ((modstate & SDL_KMOD_NUM) ? '8' : K_UPARROW);
	case SDLK_KP_9:
		return gamekey ? K_KP_PGUP : ((modstate & SDL_KMOD_NUM) ? '9' : K_PGUP);
	case SDLK_KP_PERIOD:
		return gamekey ? K_KP_DEL : ((modstate & SDL_KMOD_NUM) ? '.' : K_DEL);
	case SDLK_KP_DIVIDE:
		return gamekey ? K_KP_SLASH : '/';
	case SDLK_KP_MULTIPLY:
		return gamekey ? K_KP_STAR : '*';
	case SDLK_KP_MINUS:
		return gamekey ? K_KP_MINUS : '-';
	case SDLK_KP_PLUS:
		return gamekey ? K_KP_PLUS : '+';
	case SDLK_KP_ENTER:
		return gamekey ? K_KP_ENTER : '\r';
	case SDLK_KP_EQUALS:
		return gamekey ? 0 : '=';
	case SDLK_TAB:		return K_TAB;
	case SDLK_RETURN:	return K_ENTER;
	case SDLK_ESCAPE:	return K_ESCAPE;
	case SDLK_SPACE:	return K_SPACE;
	default:
		break;
	}

	if (sym >= SDLK_A && sym <= SDLK_Z)
		return 'a' + (sym - SDLK_A);

	if (sym >= SDLK_0 && sym <= SDLK_9)
		return '0' + (sym - SDLK_0);

	switch (sym)
	{
	case SDLK_GRAVE:	return '`';
	case SDLK_MINUS:	return '-';
	case SDLK_EQUALS:	return '=';
	case SDLK_LEFTBRACKET:	return '[';
	case SDLK_RIGHTBRACKET:	return ']';
	case SDLK_BACKSLASH:	return '\\';
	case SDLK_SEMICOLON:	return ';';
	case SDLK_APOSTROPHE:	return '\'';
	case SDLK_COMMA:	return ',';
	case SDLK_PERIOD:	return '.';
	case SDLK_SLASH:	return '/';
	default:
		break;
	}

	if (sym > 0 && sym <= 255)
		return (int)sym;

	return 0;
}


/*
================
IN_MouseWheel

Turns one SDL wheel event into zero or more K_MWHEELUP / K_MWHEELDOWN pairs.

This is what `mwheelthreshold` was always supposed to do.  It has been declared
and archived here since forever, defaulting to 120, and read by nothing -- a
value that reads back correctly and changes nothing, which is the exact failure
mode uhexen2-a5nn.34 rejected `sndspeed` for.  uhexen2-a5nn.38.

120 is WHEEL_DELTA, the conventional units-per-detent, so the cvar's long
standing default means "one key event per full notch".  SDL3 reports wheel
travel in notches as a FLOAT, and a precision wheel or a trackpad sends
fractions of one -- so the travel is banked here and paid out a notch at a
time.  A classic detented wheel sends exactly 1.0 per event and therefore gets
byte-identical behaviour to the code this replaces, which is the property that
matters: nobody's mouse changes.  The people this is for are on laptops, and
on the web build especially, where a browser wheel event is whatever the
touchpad felt like.

Below 120 the wheel gets finer (60 = two events per notch); above it, coarser.
Zero and negative mean "no threshold", i.e. one event per SDL event whatever
its magnitude -- not "wheel off", which is the reading a5nn.34 had to correct
for cl_mwheelpitch and is worth stating twice.

The direction reset matters on a trackpad: without it, scrolling half a notch
up and then down would owe a notch of debt in the new direction before
anything happened.
================
*/
static void IN_MouseWheel (float notches)
{
	const int	MAX_EVENTS_PER_WHEEL = 16;	/* a fling is not 400 keypresses */
	float		threshold;
	int		key, sent;

	if (notches == 0.0f)
		return;

	key = (notches > 0.0f) ? K_MWHEELUP : K_MWHEELDOWN;

	threshold = mwheelthreshold.value;
	if (threshold <= 0.0f)
	{
		/* No threshold: the pre-a5nn.38 behaviour, one pair per event. */
		Key_Event (key, true);
		Key_Event (key, false);
		return;
	}

	if ((mwheel_accum > 0.0f) != (notches > 0.0f))
		mwheel_accum = 0.0f;

	mwheel_accum += notches * 120.0f;

	for (sent = 0; fabsf(mwheel_accum) >= threshold; sent++)
	{
		if (sent >= MAX_EVENTS_PER_WHEEL)
		{
			mwheel_accum = 0.0f;
			break;
		}
		mwheel_accum -= (notches > 0.0f) ? threshold : -threshold;
		Key_Event (key, true);
		Key_Event (key, false);
	}
}


/* ================================================================
   SDL3 event loop
   ================================================================ */

void IN_SendKeyEvents (void)
{
	SDL_Event event;
	int sym, key;
	qboolean state;
	SDL_Keymod modstate;
	qboolean gamekey;

	gamekey = Key_IsGameKey();
	if (gamekey != prev_gamekey)
		prev_gamekey = gamekey;

	/* Leaving the menu drops every held button: a drag must start with a
	 * press inside the menu, never inherit one from gameplay. */
	if (!(Key_GetDest() & key_menu))
		menu_mouse_buttons = 0;

	if (raw_stick)
		memset (raw_relative, 0, sizeof(raw_relative));

	while (SDL_PollEvent(&event))
	{
		switch (event.type)
		{
		case SDL_EVENT_WINDOW_FOCUS_GAINED:
			S_UnblockSound();
			IN_ReactivateMouse();
			if (IN_MenuOwnsPointer ())
			{
				/* Initial focus can arrive after the menu opened. The
				 * pointer found there is not a hover gesture. */
				IN_MenuPointer (&menu_mouse_x, &menu_mouse_y);
				menu_mouse_moved = false;
			}
			scr_skipupdate = 0;
			break;
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			S_BlockSound();
			IN_DeactivateMouse();
			/* The release may land in another window and never reach us.
			 * Key_ClearStates releases every key still down, which also
			 * resets key_repeats: otherwise the next click in a menu would
			 * arrive as an auto-repeat and M_Keydown would drop it. */
			menu_mouse_buttons = 0;
			Key_ClearStates ();
			break;
		case SDL_EVENT_WINDOW_MINIMIZED:
			scr_skipupdate = 1;
			break;
		case SDL_EVENT_WINDOW_RESTORED:
		case SDL_EVENT_WINDOW_EXPOSED:
			scr_skipupdate = 0;
			break;
		/* Ironwail's SDL_WINDOWEVENT_SIZE_CHANGED.  Wayland applies
		 * fullscreen and a fractional scale after SDL_SyncWindow has
		 * returned, so the size VID_SetMode adopted can be the windowed
		 * one; the renderer re-reads it at the next frame.  #1258
		 * Fullscreen itself lands the same way, so entering or leaving it
		 * re-reads the flag too (VID_AdoptFullscreen).  #1279 */
		case SDL_EVENT_WINDOW_RESIZED:
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
		case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
		case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
		case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
			vid.resized = true;
			break;

		case SDL_EVENT_TEXT_INPUT:
			in_lastactive = IN_LAST_KEYBOARD;
			if (in_debugkeys.integer)
				Con_Printf ("in_debugkeys: text \"%s\"\n", event.text.text);
			/* feed printable characters to console/chat input */
			Key_CharEvent(event.text.text);
			break;

		case SDL_EVENT_KEY_DOWN:
			if ((event.key.key == SDLK_RETURN) &&
			    (event.key.mod & SDL_KMOD_ALT))
			{
				VID_ToggleFullscreen();
				break;
			}
			if ((event.key.key == SDLK_ESCAPE) &&
			    (event.key.mod & SDL_KMOD_SHIFT))
			{
				Con_ToggleConsole_f();
				break;
			}
			if ((event.key.key == SDLK_G) &&
			    (event.key.mod & SDL_KMOD_CTRL))
			{
				SDL_Window *w = VID_GetWindow();
				SDL_SetWindowRelativeMouseMode(w, !SDL_GetWindowRelativeMouseMode(w));
				break;
			}
		/* fallthrough */
		case SDL_EVENT_KEY_UP:
			in_lastactive = IN_LAST_KEYBOARD;
			modstate = SDL_GetModState();
			state = event.key.down;
			if (gamekey)
				sym = IN_SDLScancodeToQuakeKey(event.key.scancode, modstate);
			else
				sym = IN_SDLKeyToQuakeKey(event.key.key, gamekey, modstate);
			if (in_debugkeys.integer)
			{
				/* Printed after the mapping, not before it: the useful
				 * fact is which Quake key the scancode landed on, and
				 * "0 (unmapped)" is itself the answer when a bind that
				 * should work does not. */
				Con_Printf ("in_debugkeys: %s scancode %d keycode 0x%X -> %s\n",
					    state ? "down" : "up  ",
					    (int)event.key.scancode, (unsigned)event.key.key,
					    sym ? Key_KeynumToString (sym) : "<unmapped>");
			}
			if (sym)
				Key_Event(sym, state);
			break;

		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
		{
			const char *reason = NULL;
			in_lastactive = IN_LAST_MOUSE;
			if (event.button.button < 1 ||
			    event.button.button > sizeof(buttonremap) / sizeof(buttonremap[0]))
				break;
			key = buttonremap[event.button.button - 1];
			/* A release always clears, whoever it is routed to, so a press
			 * that began in the menu can never stay held after it. */
			if (!event.button.down)
				menu_mouse_buttons &= ~MENU_MOUSE_BUTTON(event.button.button);
			if (IN_MenuOwnsPointer ())
			{
				/* A binding is not a navigation click. In particular, its
				 * release may arrive back in key_menu and must not move
				 * the selection to the row under a resting pointer. */
				if (event.button.down)
				{
					if (Key_GetDest() != key_menubind)
					{
						if (key == K_MOUSE1)
						{
							IN_MenuPointer (&menu_mouse_x, &menu_mouse_y);
							menu_mouse_moved = true;
						}
						else if (key != K_MOUSE2 && key != K_MOUSE4)
							reason = "menu navigation";
					}
					if (!reason)
						menu_mouse_buttons |= MENU_MOUSE_BUTTON(event.button.button);
				}
			}
			/* In console mode, route mouse to console */
			else if (Key_GetDest() == key_console && key == K_MOUSE1)
			{
				float mx, my;
				SDL_GetMouseState(&mx, &my);
				Con_MouseMove((int)mx, (int)my);
				con_mouse_button_down = event.button.down;
				if (event.button.down)
					reason = "console selection";
			}
			/* Releases are delivered even while the mouse is inactive: the
			 * press may have gone through before it was deactivated (a
			 * menu click, an in-game attack), and a key left down keeps
			 * its binding held and its key_repeats count, which turns the
			 * next menu click into a dropped auto-repeat. */
			else if (event.button.down && (!mouseactive || in_mode_set))
				reason = in_mode_set ? "video mode change" : "mouse inactive";
			if (in_debugkeys.integer || in_debugmouse.integer)
				Con_Printf ("%s: %s mouse button %d -> %s (dest %d, captured %d) %s%s\n",
					    in_debugkeys.integer ? "in_debugkeys" : "in_debugmouse",
					    event.button.down ? "down" : "up", (int)event.button.button,
					    Key_KeynumToString (key), (int)Key_GetDest(), (int)mouseactive,
					    reason ? "not sent to Key_Event: " : "sent to Key_Event", reason ? reason : "");
			if (!reason)
				Key_Event(key, event.button.down);
			break;
		}

		case SDL_EVENT_MOUSE_WHEEL:
			in_lastactive = IN_LAST_MOUSE;
			if (in_mode_set)
				break;
			/* Allow wheel in menus even when mouse is deactivated */
			IN_MouseWheel (event.wheel.y);
			break;

		case SDL_EVENT_JOYSTICK_ADDED:
			IN_SetupJoystick ();
			break;
		case SDL_EVENT_JOYSTICK_REMOVED:
			if (raw_id == event.jdevice.which)
			{
				IN_CloseJoystick ();
				IN_SetupJoystick ();
			}
			break;
		case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
		case SDL_EVENT_JOYSTICK_BUTTON_UP:
			if (raw_id == event.jbutton.which && !in_mode_set && event.jbutton.button < raw_buttons)
			{
				int b = event.jbutton.button;
				IN_JoystickKey ((b < 4 ? K_JOY1 : K_AUX1) + b, event.jbutton.down);
			}
			break;
		case SDL_EVENT_JOYSTICK_HAT_MOTION:
			if (raw_id == event.jhat.which && !in_mode_set && event.jhat.hat == 0)
			{
				for (int i = 0; i < 4; ++i)
					IN_JoystickKey (K_AUX29 + i, (event.jhat.value & (1 << i)) != 0);
			}
			break;
		case SDL_EVENT_JOYSTICK_AXIS_MOTION:
			if (raw_id == event.jaxis.which && joyadvanced.integer && event.jaxis.axis < raw_axes)
			{
				int i = event.jaxis.axis, control = joyadvaxis[i].integer;
				if (control == (JOY_RELATIVE | JOY_PITCH) || control == (JOY_RELATIVE | JOY_YAW))
				{
					float sample = event.jaxis.value / 32768.0f;
					if (fabsf (sample) > joy_control[(control & ~JOY_RELATIVE) - 1].threshold.value)
						raw_relative[i] += sample;
				}
			}
			break;

		/* SDL3 Gamepad button events */
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
			in_lastactive = IN_LAST_GAMEPAD;
			if (in_mode_set)
				break;
			/* Only from the pad we actually opened.  Stick and trigger input
			 * is polled from gp_active alone, but button events were taken
			 * from every connected gamepad — so with a second device present
			 * each press arrived twice.  A Steam Deck is exactly that case:
			 * the built-in controller and Steam Input's virtual pad are both
			 * visible, which is why the d-pad jumped two menu items per press
			 * while the analog stick (polled, edge-triggered) behaved.
			 * SDL_EVENT_GAMEPAD_REMOVED below already filters this way.
			 * uhexen2-flj2. */
			if (gp_active && event.gbutton.which != gp_active_id)
				break;
			key = IN_GPButtonToKey((SDL_GamepadButton)event.gbutton.button);
			if (key)
				Key_Event(key, event.gbutton.down);
			break;

		/* hot-plug */
		case SDL_EVENT_GAMEPAD_REMAPPED:
		case SDL_EVENT_GAMEPAD_ADDED:
			/* A mapping installed at runtime can promote our open stick. */
			if (raw_id == event.gdevice.which)
			{
				IN_CloseJoystick ();
				IN_SetupJoystick ();
			}
			if (event.type == SDL_EVENT_GAMEPAD_REMAPPED)
				break;
			/* A pad already open stays; its position may have moved.
			 * Otherwise the new pad is the one to use (Ironwail), unless
			 * joy_device -1 asked for none. */
			if (gp_active)
				IN_SyncGamepadIndex();
			else if (in_gamepad.integer && (int)joy_device.value != -1)
				IN_UseGamepad(IN_GamepadIndexOf(event.gdevice.which, NULL), "connected");
			break;
		case SDL_EVENT_GAMEPAD_REMOVED:
			if (gp_active && event.gdevice.which == gp_active_id)
			{
				Con_Printf("Gamepad disconnected\n");
				IN_CloseGamepad (false);
				/* fall back to whichever pad joy_device now names */
				if (in_gamepad.integer)
					IN_SetupGamepad("opened");
			}
			else
				IN_SyncGamepadIndex();
			IN_SetupJoystick ();
			break;

		case SDL_EVENT_MOUSE_MOTION:
		{
			int		x, y;
			qboolean	moved;

			/* The position is tracked whoever owns input, so it is never
			 * stale when the menu takes over.  SDL sends a motion event
			 * of its own on leaving relative mouse mode; against a stale
			 * position that looked like a move and armed a prompt nobody
			 * had aimed at. */
			IN_MenuPointer (&x, &y);
			moved = (x != menu_mouse_x || y != menu_mouse_y);
			menu_mouse_x = x;
			menu_mouse_y = y;

			if (Key_GetDest() == key_console)
			{
				float mx, my;
				SDL_GetMouseState(&mx, &my);
				Con_MouseMove((int)mx, (int)my);
			}
			/* Feed menu hover.  Without this, menu_mouse_x/y only ever
			 * changed in the button handler below, so the menus' hover
			 * test followed clicks rather than the pointer: moving the
			 * mouse over a row did nothing, and the first click on a row
			 * activated whatever was selected BEFORE it (the cursor moves
			 * in M_Draw, which runs after K_MOUSE1 has already been
			 * dispatched as Enter).  uhexen2-u4iz. */
			else if ((Key_GetDest() & key_menu) && ui_mouse.integer && moved)
			{
				menu_mouse_moved = true;
				menu_mouse_motions++;
			}
			break;
		}

		case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			break;

		case SDL_EVENT_QUIT:
			CL_Disconnect ();
			Sys_Quit ();
			break;

		default:
			break;
		}
	}
}

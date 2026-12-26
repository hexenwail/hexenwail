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

/* SDL and client layout adapters. The input state machine is in
 * engine/rust/src/platform_input.rs. Key delivery can enter arbitrary
 * engine code, so it runs here, between calls to Rust. */
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

cvar_t		m_filter = {"m_filter", "1", CVAR_ARCHIVE};
cvar_t		m_rawinput = {"m_rawinput", "1", CVAR_ARCHIVE};
/* Echoes every key event with its scancode, its keycode and the Quake keynum
 * the two resolve to.  Not archived, and not a feature so much as an answer to
 * a recurring support question: a field tester reporting "this bind does
 * nothing" cannot otherwise tell a key the engine never saw from a key it saw
 * and mapped somewhere else, and neither can we.  uhexen2-a5nn.36 */
cvar_t		in_debugkeys = {"in_debugkeys", "0", CVAR_NONE};
cvar_t		in_debugmouse = {"in_debugmouse", "0", CVAR_NONE};
/* True only while Hexenwail_TouchKey is delivering a key.  K_MOUSE1 reaches
 * the menu from three places -- a pointer click (menu_mouse_buttons bit set),
 * a click with ui_mouse off (no bit) and the web touch overlay's attack
 * button (no bit either) -- and only the last is a deliberate "accept", so it
 * has to be marked positively rather than inferred from the missing bit. */
qboolean	menu_touch_key;

cvar_t		touch_lookspeed = {"touch_lookspeed", "0.25", CVAR_ARCHIVE};

#ifdef __EMSCRIPTEN__
extern int IN_TouchKey (int key, int down);
extern void IN_TouchLook (double dx, double dy);

EMSCRIPTEN_KEEPALIVE int Hexenwail_TouchKey (int key, int down)
{
	int action = IN_TouchKey (key, down);
	if (!action)
		return 0;
	Key_Event (abs(action), action > 0);
	menu_touch_key = false;
	return 1;
}

EMSCRIPTEN_KEEPALIVE void Hexenwail_TouchLook (double dx, double dy)
{
	IN_TouchLook (dx, dy);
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

cvar_t joystick = {"joystick", "0", CVAR_ARCHIVE};
cvar_t joyadvanced = {"joyadvanced", "0", CVAR_ARCHIVE};
cvar_t joyadvaxis[] = {
	{"joyadvaxisx", "0", CVAR_ARCHIVE}, {"joyadvaxisy", "0", CVAR_ARCHIVE},
	{"joyadvaxisz", "0", CVAR_ARCHIVE}, {"joyadvaxisr", "0", CVAR_ARCHIVE},
	{"joyadvaxisu", "0", CVAR_ARCHIVE}, {"joyadvaxisv", "0", CVAR_ARCHIVE}
};

struct {
	cvar_t threshold, sensitivity;
} joy_control[] = {
	{{"joyforwardthreshold", "0.15", CVAR_ARCHIVE}, {"joyforwardsensitivity", "-1", CVAR_ARCHIVE}},
	{{"joypitchthreshold",   "0.15", CVAR_ARCHIVE}, {"joypitchsensitivity",    "1", CVAR_ARCHIVE}},
	{{"joysidethreshold",    "0.15", CVAR_ARCHIVE}, {"joysidesensitivity",    "-1", CVAR_ARCHIVE}},
	{{"joyyawthreshold",     "0.15", CVAR_ARCHIVE}, {"joyyawsensitivity",     "-1", CVAR_ARCHIVE}}
};

qboolean joy_altmodifier_pressed;

/* Keep the C layout of the client state out of the input port. These
 * addresses stay valid even when the client is cleared for a new map. */
const struct {
	float *angles, *idealroll, *movetype;
	usercmd_t *analog;
	int *camera, *intermission;
	qboolean *paused;
	int *speed, *strafe;
} in_client = {
	cl.viewangles, &cl.idealroll, &cl.v.movetype, &cl.analogmove,
	&cl.v.cameramode, &cl.intermission, &cl.paused, &in_speed.state, &in_strafe.state
};

/* SDL descriptor initialization is version-dependent. */
SDL_JoystickID IN_AttachVirtual (int kind)
{
	SDL_VirtualJoystickDesc desc;
	static const SDL_VirtualJoystickSensorDesc gyro = { SDL_SENSOR_GYRO, 250.0f };
	SDL_INIT_INTERFACE (&desc);
	desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
	desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
	desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
	if (kind == 2)
	{
		desc.type = SDL_JOYSTICK_TYPE_FLIGHT_STICK;
		desc.name = "Virtual Stick";
		desc.naxes = 6;
		desc.nbuttons = 32;
		desc.nhats = 1;
	}
	else if (kind == 1)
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
	return SDL_AttachVirtualJoystick (&desc);
}

int IN_ReadLED (const char *s, int *rgb)
{
	return sscanf (s, "%d %d %d", rgb, rgb + 1, rgb + 2);
}

extern void IN_GyroPeekConfig (void);
extern void IN_GyroModeChanged (cvar_t *);
extern void IN_JoyFlickChanged (cvar_t *);
extern void IN_JoyLEDChanged (cvar_t *);
extern void Joy_Device_f (cvar_t *);
extern void IN_JoyAdvancedUpdate_f (void);
extern void IN_VirtualPad_f (void);
extern void IN_GyroActiveDown_f (void);
extern void IN_GyroActiveUp_f (void);
extern void IN_GyroCalibrate_f (void);
extern void Force_CenterView_f (void);
extern void IN_JoyAltModifierDown (void);
extern void IN_JoyAltModifierUp (void);
extern void IN_StartupGamepad (void);
extern void IN_ShutdownMouse (void);
extern void IN_ShutdownGamepad (void);
extern int IN_JoystickChange (int enable, int *cursor);

static void IN_JoystickChanged (cvar_t *var)
{
	int cursor = 0, key;
	while ((key = IN_JoystickChange (var && var->integer, &cursor)) != 0)
		Key_Event (-key, false);
}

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

	IN_ReInit ();
	IN_StartupGamepad ();
}

void IN_Shutdown (void)
{
	IN_ShutdownMouse ();
	IN_JoystickChanged (NULL);
	IN_ShutdownGamepad ();
}

/* Rust samples the axes once. Deliver trigger/menu edges before applying
 * the movement, even when a key changes destination or closes the pad. */
typedef struct {
	float move[2], look[2], raw_look[2], speed;
	int game, next, triggers[2];
} input_sample_t;
extern int IN_BeginMove (usercmd_t *, input_sample_t *);
extern int IN_NextEdge (input_sample_t *);
extern void IN_EndMove (const input_sample_t *);

void IN_Move (usercmd_t *cmd)
{
	input_sample_t sample;
	int key;
	if (!IN_BeginMove (cmd, &sample))
		return;
	while ((key = IN_NextEdge (&sample)) != 0)
		Key_Event (abs(key), key > 0);
	IN_EndMove (&sample);
}

/* Only the active member of SDL's event union is read. Code is a
 * scancode/button/axis/hat; value is a modifier mask or axis/hat value. */
typedef struct {
	Uint32 type, which, code;
	int value, down;
	float wheel, threshold;
	const char *text;
	int cursor;
} input_event_t;

static input_event_t IN_Decode (const SDL_Event *e)
{
	input_event_t out = { .type = e->type };
	switch (e->type)
	{
	case SDL_EVENT_TEXT_INPUT:
		out.text = e->text.text;
		break;
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_KEY_UP:
		out.which = e->key.key;
		out.code = e->key.scancode;
		out.value = e->key.mod;
		out.down = e->key.down;
		break;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP:
		out.code = e->button.button;
		out.down = e->button.down;
		break;
	case SDL_EVENT_MOUSE_WHEEL:
		out.wheel = e->wheel.y;
		break;
	case SDL_EVENT_JOYSTICK_REMOVED:
		out.which = e->jdevice.which;
		break;
	case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
	case SDL_EVENT_JOYSTICK_BUTTON_UP:
		out.which = e->jbutton.which;
		out.code = e->jbutton.button;
		out.down = e->jbutton.down;
		break;
	case SDL_EVENT_JOYSTICK_HAT_MOTION:
		out.which = e->jhat.which;
		out.code = e->jhat.hat;
		out.value = e->jhat.value;
		break;
	case SDL_EVENT_JOYSTICK_AXIS_MOTION:
		out.which = e->jaxis.which;
		out.code = e->jaxis.axis;
		out.value = e->jaxis.value;
		break;
	case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
	case SDL_EVENT_GAMEPAD_BUTTON_UP:
		out.which = e->gbutton.which;
		out.code = e->gbutton.button;
		out.down = e->gbutton.down;
		break;
	case SDL_EVENT_GAMEPAD_REMAPPED:
	case SDL_EVENT_GAMEPAD_ADDED:
	case SDL_EVENT_GAMEPAD_REMOVED:
		out.which = e->gdevice.which;
		break;
	}
	return out;
}

enum { IN_TEXT = 300, IN_CLEAR, IN_FULLSCREEN, IN_CONSOLE, IN_QUIT, IN_RESIZE };
extern int IN_BeginEvents (void);
extern int IN_InputEvent (input_event_t *, int gamekey);

void IN_SendKeyEvents (void)
{
	SDL_Event event;
	int gamekey = IN_BeginEvents ();
	while (SDL_PollEvent (&event))
	{
		input_event_t input = IN_Decode (&event);
		do {
			int action = IN_InputEvent (&input, gamekey);
			switch (action)
			{
			case 0: break;
			case IN_TEXT: Key_CharEvent (input.text); break;
			case IN_CLEAR: Key_ClearStates (); break;
			case IN_FULLSCREEN: VID_ToggleFullscreen (); break;
			case IN_CONSOLE: Con_ToggleConsole_f (); break;
			case IN_QUIT: CL_Disconnect (); Sys_Quit (); break;
			case IN_RESIZE: vid.resized = true; break;
			default: Key_Event (abs(action), action > 0); break;
			}
		} while (input.cursor);
	}
}

/* SDL queues buttons in IN_SendKeyEvents and updates angles in IN_Move. */
void IN_Commands (void) {}
void IN_UpdateViewAngles (void) {}
void IN_ClearStates (void) {}

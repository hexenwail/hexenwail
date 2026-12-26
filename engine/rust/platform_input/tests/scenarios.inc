/* SPDX-License-Identifier: GPL-2.0-or-later */
static void emit (const char *fmt, ...);
#define record(...) do { if (noisy) emit(__VA_ARGS__); } while (0)
#include "input_fixture.h"

/* Keep the complete debug-key sweep, including unmapped keys, polls and
 * callback order, as one FNV-1a digest per 64 consecutive scancodes. */
static FILE *output;
static int hashing;
static uint64_t digest;
static void emit (const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (hashing) {
		char buf[1024];
		int len = vsnprintf(buf, sizeof(buf), fmt, ap);
		assert(len >= 0 && len < (int)sizeof(buf));
		for (int i = 0; i < len; i++)
			digest = (digest ^ (unsigned char)buf[i]) * UINT64_C(1099511628211);
	} else {
		vfprintf(output, fmt, ap);
	}
	va_end(ap);
}

static void event (Uint32 type) { send_event((SDL_Event){.type = type}); }
static void key (int scan, Uint32 sym, int mod, int down)
{
	queue((SDL_Event){.key = {.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP,
	                         .scancode = scan, .key = sym, .mod = mod, .down = down}});
}
static void button (int b, int down)
{
	send_event((SDL_Event){.button = {.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP,
	                                 .button = b, .down = down}});
}
static void wheel (float y) { send_event((SDL_Event){.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .y = y}}); }
static void device (Uint32 type, Uint32 id)
{
	send_event((SDL_Event){.gdevice = {.type = type, .which = id}});
}
static void pad_button (int id, int b)
{
	send_event((SDL_Event){.gbutton = {.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN, .which = id, .button = b, .down = true}});
}
static void raw_button (int b)
{
	send_event((SDL_Event){.jbutton = {.type = SDL_EVENT_JOYSTICK_BUTTON_DOWN, .which = stick.id, .button = b, .down = true}});
}
static void motion (void)
{
	usercmd_t cmd = {.forwardmove = 5, .sidemove = 2, .upmove = 1, .lightlevel = 7};
	IN_Move(&cmd);
	record("move %a %a %a %d view %a %a %a analog %a %a\n", cmd.forwardmove, cmd.sidemove,
	       cmd.upmove, cmd.lightlevel, cl.viewangles[YAW], cl.viewangles[PITCH], cl.idealroll,
	       cl.analogmove.forwardmove, cl.analogmove.sidemove);
}

static void keyboard (void)
{
	in_debugkeys.integer = 1;
	for (int pass = 0; pass < 3; pass++)
	{
		dest = pass == 0 ? key_game : key_console;
		mods = pass == 2 ? SDL_KMOD_NUM : 0;
		for (int i = 0; i < SDL_SCANCODE_COUNT; i++) {
			if (i % 64 == 0) {
				hashing = 1;
				digest = UINT64_C(14695981039346656037);
			}
			key(i, SDL_SCANCODE_TO_KEYCODE(i), 0, 1);
			key(i, (Uint32)i, 0, 0);
			IN_SendKeyEvents();
			if (i % 64 == 63 || i + 1 == SDL_SCANCODE_COUNT) {
				hashing = 0;
				record("scans %d %d %016llx\n", pass, i, (unsigned long long)digest);
			}
		}
	}
	in_debugkeys.integer = 0;
	dest = key_game;
	key(SDL_SCANCODE_RETURN, SDLK_RETURN, SDL_KMOD_RALT, 1);
	key(SDL_SCANCODE_G, SDLK_G, SDL_KMOD_LCTRL, 1);
	key(SDL_SCANCODE_ESCAPE, SDLK_ESCAPE, SDL_KMOD_RSHIFT, 1);
	// Console takes over mid-poll. This key still uses its physical position.
	key(SDL_SCANCODE_A, SDLK_Q, 0, 1);
	queue((SDL_Event){.text = {.type = SDL_EVENT_TEXT_INPUT, .text = "Qé"}});
	IN_SendKeyEvents();
	assert(delivered == 'a');
	key(SDL_SCANCODE_A, SDLK_Q, 0, 0);
	IN_SendKeyEvents();
	assert(delivered == -'q');
}

static void pointer (void)
{
	const Uint32 changes[] = {SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED,
		SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED, SDL_EVENT_WINDOW_ENTER_FULLSCREEN, SDL_EVENT_WINDOW_LEAVE_FULLSCREEN};
	for (size_t i = 0; i < SDL_arraysize(changes); i++) {
		vid.resized = false;
		event(changes[i]);
		assert(vid.resized);
	}
	event(SDL_EVENT_WINDOW_MINIMIZED); assert(scr_skipupdate);
	event(SDL_EVENT_WINDOW_RESTORED); assert(!scr_skipupdate);
	event(SDL_EVENT_WINDOW_MINIMIZED);
	event(SDL_EVENT_WINDOW_EXPOSED); assert(!scr_skipupdate);
	px = 8.75f; py = 11.9f;
	event(SDL_EVENT_MOUSE_MOTION);
	button(1, 1); button(1, 0);
	dest = key_menu;
	IN_MenuPointerFollowDest();
	IN_ReInit();
	event(SDL_EVENT_WINDOW_FOCUS_GAINED);
	event(SDL_EVENT_MOUSE_MOTION);
	assert(!menu_mouse_moved && !menu_mouse_motions && menu_mouse_x == 17 && menu_mouse_y == 23);
	py++;
	event(SDL_EVENT_MOUSE_MOTION); event(SDL_EVENT_MOUSE_MOTION);
	assert(menu_mouse_moved && menu_mouse_motions == 1);
	in_debugmouse.integer = 1;
	for (int i = 0; i <= 6; i++) { button(i, 1); button(i, 0); }
	button(1, 1);
	event(SDL_EVENT_WINDOW_FOCUS_LOST);
	assert(!menu_mouse_buttons && !held[K_MOUSE1]);
	event(SDL_EVENT_WINDOW_FOCUS_GAINED);
	IN_HideMouse(); IN_HideMouse(); IN_ShowMouse(); IN_ShowMouse();
	mwheelthreshold.value = 120;
	wheel(.75f); wheel(-.75f); wheel(-.25f); wheel(1.5f); wheel(0); wheel(.5f);
	mwheelthreshold.value = 0; wheel(-.01f); wheel(20);
	mwheelthreshold.value = 60; wheel(22.5f); wheel(.25f); wheel(.25f);
	in_mode_set = 1; wheel(1); in_mode_set = 0;
	dest = key_game;
	IN_MenuPointerFollowDest();
}

static void mouse (void)
{
	m_yaw.value = m_pitch.value = 1;
	m_forward.value = m_side.value = 1;
	sensitivity.value = 1.5f;
	freelook.integer = 1;
	cl.v.movetype = MOVETYPE_FLY;
	dx = -3.5f; dy = 7; motion();
	dx = 9; dy = -4; accel = .75f; zoom_scale = .5f; motion();
	cl.v.movetype = MOVETYPE_NOCLIP;
	in_strafe.state = 1; dx = -7; dy = 13; motion();
	freelook.integer = in_strafe.state = 0;
	dx = 11; dy = 3; motion();
#ifdef WEBQUAKE
	assert(!Hexenwail_TouchKey(0, 1) && !Hexenwail_TouchKey(K_GP_DPAD_RIGHT + 1, 1));
	assert(Hexenwail_TouchKey(K_GP_DPAD_RIGHT, 1));
	assert(Hexenwail_TouchKey(K_MOUSE1, 0) && !menu_touch_key);
	Hexenwail_TouchLook(6, -9); Hexenwail_TouchLook(2, 1);
	float pitch = cl.viewangles[PITCH], yaw = cl.viewangles[YAW];
	usercmd_t cmd = {0};
	IN_Move(&cmd);
	assert(!cmd.forwardmove && cl.viewangles[PITCH] == pitch - 2 && cl.viewangles[YAW] == yaw - 2);
	m_pitch.value = -1; Hexenwail_TouchLook(-2, 6); motion();
	Hexenwail_TouchLook(5, 6);
#endif
	cl.v.cameramode = 1; dx = dy = 20; motion();
	cl.v.cameramode = 0; m_rawinput.integer = 0; motion();
}

static void controllers (void)
{
	command("gyro_calibrate");
	Cvar_SetQuick(&joy_led, "500 -1 10");
	pads[0] = 6; num_pads = 1;
	device(SDL_EVENT_GAMEPAD_ADDED, 6);
	assert(IN_GetGamepadType() == GAMEPAD_TYPE_PLAYSTATION);
	Cvar_SetQuick(&joy_led, "not an RGB");
	joy_rumble.value = .5f;
	for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) pad_button(6, b);
	pad_button(3, SDL_GAMEPAD_BUTTON_SOUTH);
	IN_GPRumble(1, .25f, 111);
	event(SDL_EVENT_MOUSE_MOTION); IN_GPRumble(1, 1, 112);
	wheel(0); IN_GPRumble(1, 1, 113);
	joy_always_active.integer = 1; IN_GPRumble(1, 1, 114);
	host_frametime = .016;
	axes[0] = 23000; axes[1] = -21000; axes[2] = 20000; axes[3] = 4000;
	axes[4] = axes[5] = 14000;
	gyro_data[0] = .2f; gyro_data[1] = -.3f; gyro_data[2] = .7f;
	motion(); motion();
	Cvar_SetQuick(&joy_flick, "1");
	joy_flick_recenter.value = .6f;
	axes[2] = 32767;
	for (int i = 0; i < 12; ++i) { axes[3] += 1500; motion(); }
	Cvar_SetQuick(&joy_flick, "0");
	dest = key_menu;
	axes[0] = -32768; axes[1] = 0; axes[4] = axes[5] = 0;
	motion(); motion();
	axes[0] = 32767; axes[4] = axes[5] = 32767; motion();
	dest = key_game;
	memset(axes, 0, sizeof(axes));
	command("gyro_calibrate");
	IN_GPRumble(1, 1, 115);
	read_fail = 1; motion(); read_fail = 0;
	for (int i = 0; i < 299; ++i) move();
	record("sample 299 %a %a %a\n", gyro_calibration_x.value, gyro_calibration_y.value, gyro_calibration_z.value);
	move();
	record("sample 300 %a %a %a\n", gyro_calibration_x.value, gyro_calibration_y.value, gyro_calibration_z.value);
	IN_GPRumble(1, 1, 116);
	gyro_data[2] = -.2f; gyro_turning_axis.integer = 1;
	cl.paused = true; motion(); cl.paused = false;
	cl.intermission = 1; motion(); cl.intermission = 0;
	motion();
	pads[1] = 6; pads[0] = 3; num_pads = 2;
	device(SDL_EVENT_GAMEPAD_ADDED, 3);
	assert(joy_device.integer == 1);
	bad_pad = 3; IN_UseNextGamepad(1); bad_pad = 0;
	IN_UseNextGamepad(-1);
	assert(IN_GetGamepadType() == GAMEPAD_TYPE_XBOX);
	pads[0] = 6; num_pads = 1; gyro_fail = 1;
	device(SDL_EVENT_GAMEPAD_REMOVED, 3); command("gyro_calibrate");
	Cvar_SetQuick(&joy_device, "-1");
	device(SDL_EVENT_GAMEPAD_ADDED, 6); assert(!IN_HasGamepad());
	Cvar_SetQuick(&joy_device, "12");
	num_pads = 0; device(SDL_EVENT_GAMEPAD_REMOVED, 6);
	assert(!IN_HasGamepad() && joy_device.integer == 0);
}

static void raw (void)
{
	sticks[0] = bad_stick = 20; sticks[1] = 21; num_sticks = 2;
	Cvar_SetQuick(&joystick, "1");
	command("joyadvancedupdate");
	for (int i = 0; i < 33; ++i) raw_button(i);
	raw_button(0);
	for (int i = 0; i < 8; i++) send_event((SDL_Event){.jhat = {.type = SDL_EVENT_JOYSTICK_HAT_MOTION, .which = 21, .value = i}});
	joyadvanced.integer = 1;
	joyadvaxis[4].integer = 20;
	for (int i = 0; i < 4; i++) queue((SDL_Event){.jaxis = {.type = SDL_EVENT_JOYSTICK_AXIS_MOTION,
		.which = 21, .axis = 4, .value = i * 4096}});
	IN_SendKeyEvents(); motion(); IN_SendKeyEvents(); motion();
	pads[0] = 21; num_pads = 1;
	device(SDL_EVENT_GAMEPAD_REMAPPED, 21);
	assert(!stick.id && !held[K_JOY1]);
	sticks[0] = 22; event(SDL_EVENT_JOYSTICK_ADDED);
	raw_button(31);
	num_sticks = 0; device(SDL_EVENT_JOYSTICK_REMOVED, 22);
	command("joyadvancedupdate");
}

#define virtual(...) do { const char *a[] = {"in_virtualpad", __VA_ARGS__}; \
	args = a; nargs = SDL_arraysize(a); command(a[0]); } while (0)
static void scenarios (FILE *out)
{
	output = out;
	noisy = 1;
	_enable_mouse.integer = ui_mouse.integer = 1;
	init_fail = 1; IN_Init(); init_fail = 0;
	list_fail = 1; IN_StartupGamepad(); list_fail = 0; IN_StartupGamepad();
	keyboard(); pointer(); mouse(); controllers(); raw();
	virtual("ps5"); virtual("add", "xbox"); virtual("add", "stick");
	virtual("set", "2", "axis", "1", "-30432"); virtual("remove", "1");
	virtual("set", "1", "button", "2", "1"); virtual("set", "-1", "hat", "0", "2");
	virtual("off"); virtual("bad");
	IN_Shutdown();
	if (!setjmp(quit)) { event(SDL_EVENT_QUIT); abort(); }
	noisy = 0;
}

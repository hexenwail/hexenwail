/* SPDX-License-Identifier: GPL-2.0-or-later
 * Scripted SDL3 devices. The frozen C client and the shipping adapter see the
 * same event queue, held-key state, clocks, samples and failing API calls. */
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include "../../../h2shared/sdl_inc.h"
#include "../../../hexen2/quakedef.h"
#include "../../../h2shared/menu_pointer.h"
#ifdef REAL_CLIENT
#include "../../../hexen2/cl_input_fields.inc"
extern cvar_t m_fullangles, m_accel, m_accelscale;
double realtime;
extern kbutton_t in_forward, in_lookup, in_lookdown;
#include "../../../h2shared/scr_zoom.inc"
#endif
#ifdef WEBQUAKE
#define __EMSCRIPTEN__
#endif
#ifndef INPUT_IMPL
#define INPUT_IMPL "../../../h2shared/in_sdl.c"
#endif
#include INPUT_IMPL

client_state_t cl;
#ifndef REAL_CONFIG
client_static_t cls;
#endif
viddef_t vid;
double host_frametime;
int safemode;
qboolean in_mode_set, scr_skipupdate, con_mouse_button_down;
cvar_t scr_fov, sensitivity, lookstrafe, freelook, m_yaw, m_pitch, m_side, m_forward;
cvar_t ui_mouse, mwheelthreshold, _enable_mouse;
#ifndef REAL_CLIENT
cvar_t cl_movespeedkey, cl_alwaysrun, cl_yawspeed, cl_pitchspeed;
kbutton_t in_speed, in_strafe;
static float zoom_scale = 1, accel;
float SCR_ZoomFovScale (void) { return zoom_scale; }
float CL_MouseAccel (int x, int y) { return accel; }
qboolean CL_MouseLookActive (void) { return freelook.integer; }
void CL_ClampPitch (void) { cl.viewangles[PITCH] = fmaxf(-90, fminf(90, cl.viewangles[PITCH])); }
#else
float anglemod (float yaw) { return yaw; }
#endif

static int noisy, captures, releases, captured, minimized, delivered, menu_key;
static float px, py, dx, dy;
static keydest_t dest;
static SDL_Keymod mods;
static SDL_Event events[64];
static int count, next_event;
static char trace[512];
static int held[MAX_KEYS];
static jmp_buf quit;
static void (*on_key)(int, int);
#ifndef record
#define record(...) do { if (noisy) printf(__VA_ARGS__); } while (0)
#endif
void CON_Printf (unsigned flags, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(trace, sizeof(trace), fmt, ap);
	va_end(ap);
	record("log %u %s", flags, trace);
}
void Key_Event (int key, qboolean down)
{
	assert(key > 0 && key < MAX_KEYS);
	held[key] = down;
	delivered = down ? key : -key;
	if (down) menu_key = key;
	record("key %d dest=%d touch=%d cursor=%d,%d,%d,%u,%d\n", delivered, dest, menu_touch_key,
	       menu_mouse_x, menu_mouse_y, menu_mouse_moved, menu_mouse_motions, menu_mouse_buttons);
	if (on_key) on_key(key, down);
}
qboolean Key_IsDown (int key) { return held[key]; }
void Key_ClearStates (void) { memset(held, 0, sizeof(held)); record("clear %d\n", menu_mouse_buttons); }
void Key_CharEvent (const char *s) { record("text %s\n", s); }
const char *Key_KeynumToString (int key) { static char num[16]; snprintf(num, sizeof(num), "%d", key); return num; }
keydest_t Key_GetDest (void) { return dest; }
qboolean Key_IsGameKey (void) { return dest == key_game || dest == key_menubind; }
void Con_MouseMove (int x, int y) { record("console %d %d\n", x, y); }
void V_StopPitchDrift (void) { cl.nodrift = true; record("stop\n"); }
void Con_ToggleConsole_f (void) { dest = key_console; record("toggle console\n"); }
void VID_ToggleFullscreen (void) { record("fullscreen\n"); }
void S_BlockSound (void) { record("block\n"); }
void S_UnblockSound (void) { record("unblock\n"); }
void CL_Disconnect (void) { record("disconnect\n"); }
void Sys_Quit (void) { record("quit\n"); longjmp(quit, 1); }
qboolean VID_IsMinimized (void) { return minimized; }
SDL_Window *VID_GetWindow (void) { return (SDL_Window *)&vid; }
void VID_PointerToFramebuffer (float x, float y, float *fx, float *fy) { *fx = x * 2; *fy = y * 2; }
SDL_MouseButtonFlags SDL_GetMouseState (float *x, float *y) { *x = px; *y = py; return 0; }
SDL_MouseButtonFlags SDL_GetRelativeMouseState (float *x, float *y)
{
	if (x) *x = dx;
	if (y) *y = dy;
	dx = dy = 0;
	return 0;
}
bool SDL_SetWindowRelativeMouseMode (SDL_Window *w, bool relative)
{
	assert(w == VID_GetWindow());
	captured = relative;
	if (relative) captures++; else releases++;
	record("capture %d\n", captured);
	return true;
}
bool SDL_GetWindowRelativeMouseMode (SDL_Window *w) { return captured; }
bool SDL_ShowCursor (void) { record("show\n"); return true; }
bool SDL_HideCursor (void) { record("hide\n"); return true; }
bool SDL_SetHint (const char *s, const char *v) { record("hint %s %s\n", s, v); return true; }
SDL_Keymod SDL_GetModState (void) { return mods; }
bool SDL_PollEvent (SDL_Event *e)
{
	if (next_event == count) { next_event = count = 0; return false; }
	*e = events[next_event++];
	record("poll %x\n", e->type);
	return true;
}
static void queue (SDL_Event e) { assert(count < (int)SDL_arraysize(events)); events[count++] = e; }
static void send_event (SDL_Event e) { queue(e); IN_SendKeyEvents(); }

static Sint16 axes[SDL_GAMEPAD_AXIS_COUNT], raw_samples[6];
static float gyro_data[3];
static int init_fail, list_fail, gyro_fail, read_fail, subsystem, num_pads, num_sticks;
static Uint32 pads[8], sticks[8], bad_pad, bad_stick;
struct SDL_Gamepad { Uint32 id; };
struct SDL_Joystick { Uint32 id; };
static SDL_Gamepad pad;
static SDL_Joystick stick;
const char *SDL_GetError (void) { return "scripted failure"; }
bool SDL_InitSubSystem (SDL_InitFlags flags)
{
	assert(flags == SDL_INIT_GAMEPAD);
	if (init_fail) return false;
	subsystem = flags;
	return true;
}
SDL_InitFlags SDL_WasInit (SDL_InitFlags flags) { return subsystem & flags; }
void SDL_QuitSubSystem (SDL_InitFlags flags) { subsystem &= ~flags; record("shutdown %u\n", flags); }
void SDL_free (void *p) { assert(!p || p == pads || p == sticks); }
SDL_JoystickID *SDL_GetGamepads (int *n) { *n = list_fail ? 0 : num_pads; return list_fail ? NULL : pads; }
SDL_JoystickID *SDL_GetJoysticks (int *n) { *n = num_sticks; return sticks; }
bool SDL_IsGamepad (SDL_JoystickID id)
{
	for (int i = 0; i < num_pads; i++) if (pads[i] == id) return true;
	return false;
}
SDL_Gamepad *SDL_OpenGamepad (SDL_JoystickID id)
{
	record("open %u\n", id);
	if (id == bad_pad) return NULL;
	pad.id = id;
	return &pad;
}
void SDL_CloseGamepad (SDL_Gamepad *g) { assert(g == &pad); record("close %u\n", g->id); pad.id = 0; }
SDL_GamepadType SDL_GetGamepadType (SDL_Gamepad *g) { return (SDL_GamepadType)g->id; }
const char *SDL_GetGamepadNameForID (SDL_JoystickID id) { return "mapped pad"; }
const char *SDL_GetGamepadName (SDL_Gamepad *g) { assert(g == &pad); return SDL_GetGamepadNameForID(g->id); }
bool SDL_GamepadHasSensor (SDL_Gamepad *g, SDL_SensorType t) { assert(t == SDL_SENSOR_GYRO); return g->id == 6; }
bool SDL_SetGamepadSensorEnabled (SDL_Gamepad *g, SDL_SensorType t, bool on) { assert(on && t == SDL_SENSOR_GYRO); return !gyro_fail; }
bool SDL_GetGamepadSensorData (SDL_Gamepad *g, SDL_SensorType t, float *data, int n)
{
	assert(g == &pad && t == SDL_SENSOR_GYRO && n == 3);
	memcpy(data, gyro_data, sizeof(gyro_data));
	return !read_fail;
}
Sint16 SDL_GetGamepadAxis (SDL_Gamepad *g, SDL_GamepadAxis a) { assert(g == &pad && a < SDL_GAMEPAD_AXIS_COUNT); return axes[a]; }
bool SDL_SetGamepadLED (SDL_Gamepad *g, Uint8 r, Uint8 green, Uint8 b) { record("LED %u %u %u %u\n", g->id, r, green, b); return true; }
bool SDL_RumbleGamepad (SDL_Gamepad *g, Uint16 low, Uint16 high, Uint32 duration)
{
	record("rumble %u %u %u %u\n", g->id, low, high, duration);
	return true;
}
SDL_Joystick *SDL_OpenJoystick (SDL_JoystickID id)
{
	if (id == bad_stick) return NULL;
	stick.id = id;
	return &stick;
}
void SDL_CloseJoystick (SDL_Joystick *s) { assert(s == &stick); record("close raw %u\n", s->id); s->id = 0; }
const char *SDL_GetJoystickName (SDL_Joystick *s) { return "stick"; }
int SDL_GetNumJoystickAxes (SDL_Joystick *s) { return 8; }
int SDL_GetNumJoystickHats (SDL_Joystick *s) { return s->id == 21; }
Sint16 SDL_GetJoystickAxis (SDL_Joystick *s, int i) { assert(s == &stick && i >= 0 && i < 6); return raw_samples[i]; }
SDL_JoystickID SDL_AttachVirtualJoystick (const SDL_VirtualJoystickDesc *d)
{
	static unsigned id = 100;
	record("virtual %s %d %d %d %d %d %d\n", d->name, d->vendor_id, d->product_id, d->naxes, d->nbuttons, d->nhats, d->nsensors);
	return ++id;
}
bool SDL_DetachVirtualJoystick (SDL_JoystickID id) { record("detach %u\n", id); return true; }
SDL_Joystick *SDL_GetJoystickFromID (SDL_JoystickID id) { record("find %u\n", id); return &stick; }
bool SDL_SetJoystickVirtualButton (SDL_Joystick *s, int i, bool v) { record("button %d %d\n", i, v); return true; }
bool SDL_SetJoystickVirtualAxis (SDL_Joystick *s, int i, Sint16 v) { record("axis %d %d\n", i, v); return true; }
bool SDL_SetJoystickVirtualHat (SDL_Joystick *s, int i, Uint8 v) { record("hat %d %d\n", i, v); return true; }

static struct { const char *name; xcommand_t run; } commands[32];
static int ncmd, nargs;
static const char **args;
int Cmd_Argc (void) { return nargs; }
const char *Cmd_Argv (int i) { return i < nargs ? args[i] : ""; }
void Cmd_AddCommand (const char *name, xcommand_t fn) { commands[ncmd++] = (typeof(commands[0])){name, fn}; }
static void command (const char *name)
{
	for (int i = 0; i < ncmd; i++) if (!strcmp(name, commands[i].name)) { commands[i].run(); return; }
	abort();
}
int COM_CheckParm (const char *name) { return 0; }
int q_strcasecmp (const char *a, const char *b) { return strcasecmp(a, b); }
size_t q_strlcpy (char *dst, const char *src, size_t n) { snprintf(dst, n, "%s", src); return strlen(src); }
static struct { cvar_t *var; char string[128]; } vars[96];
static int nvar;
void Cvar_RegisterVariable (cvar_t *v)
{
	assert(nvar < (int)SDL_arraysize(vars));
	vars[nvar].var = v;
	v->default_string = v->string;
	v->flags |= CVAR_REGISTERED;
	v->value = atof(v->string);
	v->integer = (int)v->value;
	snprintf(vars[nvar].string, sizeof(vars[nvar].string), "%s", v->string);
	v->string = vars[nvar++].string;
}
void Cvar_SetCallback (cvar_t *v, cvarcallback_t fn) { v->callback = fn; }
void Cvar_SetQuick (cvar_t *v, const char *s)
{
	if (!strcmp(v->string, s)) return;
	snprintf((char *)v->string, sizeof(vars[0].string), "%s", s);
	v->value = atof(v->string);
	v->integer = (int)v->value;
	record("set %s %s\n", v->name, v->string);
	if (v->callback) v->callback(v);
}
void Cvar_Set (const char *name, const char *s)
{
	for (int i = 0; i < nvar; i++) if (!strcmp(vars[i].var->name, name)) Cvar_SetQuick(vars[i].var, s);
}
void Cvar_SetValueQuick (cvar_t *v, float value)
{
	if (!(v->flags & CVAR_REGISTERED)) { v->value = value; v->integer = (int)value; return; }
	char text[32];
	snprintf(text, sizeof(text), "%g", value);
	Cvar_SetQuick(v, text);
}
#ifndef REAL_CONFIG
int CFG_OpenConfig (const char *name) { return -1; }
void CFG_CloseConfig (void) {}
void CFG_ReadCvars (const char **names, int n) {}
#endif
static void start_pad (void)
{
	pads[0] = SDL_GAMEPAD_TYPE_PS5;
	num_pads = 1;
	IN_Init();
	assert(IN_HasGamepad() && IN_GetGamepadType() == GAMEPAD_TYPE_PLAYSTATION);
}
static void move (void) { usercmd_t cmd = {0}; IN_Move(&cmd); }

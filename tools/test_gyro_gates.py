#!/usr/bin/env python3
"""Drive look limits and acceleration (#904) with real keyboard/SDL input code.

Use the vendored SDL headers with synthetic axis and sensor samples. Compile
the renderer's zoom scale (#766) into the same harness to test the combined
response, not just the individual scale factors.
"""
from pathlib import Path
import math
from input_harness import compile_input
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
errors = []


def check():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        errors.append("no C compiler on PATH to build the SCR_ZoomFovScale harness")
    else:
        harness = r"""
#define REAL_CLIENT
#include "input_fixture.h"
enum { JOY_FORWARD = 1, JOY_PITCH, JOY_SIDE, JOY_YAW };
#define gyro_x gyro_data[0]
static void mouse_delta (usercmd_t *cmd, int x, int y)
{
	dx = x; dy = y;
	IN_Move (cmd);
}

static void limits (int direction, float expected)
{
	usercmd_t cmd = {0};
	kbutton_t *button = direction < 0 ? &in_lookup : &in_lookdown;
	host_frametime = 0.1;
	cl_pitchspeed.value = joy_sensitivity_pitch.value = 1000;
	joy_exponent.value = 1;
	joy_outer_threshold_look.value = 0.02f;
	gyro_pitchsensitivity.value = 1;
	touch_lookspeed.value = 0.25f;
	sensitivity.value = m_pitch.value = 1;

	cl.viewangles[PITCH] = 0;
	button->state = 1;
	CL_AdjustAngles ();
	button->state = 0;
	assert(cl.viewangles[PITCH] == expected);

	cl.viewangles[PITCH] = 0;
	freelook.integer = 1;
	mouse_delta (&cmd, 0, direction * 100);
	assert(cl.viewangles[PITCH] == expected);

	cl.viewangles[PITCH] = 0;
	freelook.integer = 0;
	Hexenwail_TouchLook (0, direction * 400);
	move ();
	assert(cl.viewangles[PITCH] == expected);

	cl.viewangles[PITCH] = 0;
	axes[SDL_GAMEPAD_AXIS_RIGHTY] = direction * 32767;
	move ();
	assert(cl.viewangles[PITCH] == expected);
	axes[SDL_GAMEPAD_AXIS_RIGHTY] = 0;

	cl.viewangles[PITCH] = 0;
	gyro_x = direction * 18;
	move ();
	assert(cl.viewangles[PITCH] == expected);
	gyro_x = 0;
}

static void mouse (double seconds, float expected_scale)
{
	usercmd_t cmd = {0};
	host_frametime = seconds;
	cl.viewangles[YAW] = cl.viewangles[PITCH] = 0;
	mouse_delta (&cmd, 6, -8);
	assert(fabsf(cl.viewangles[YAW] + 6 * expected_scale) < 0.0001f);
	assert(fabsf(cl.viewangles[PITCH] + 8 * expected_scale) < 0.0001f);
}

static void inputs (void)
{
	usercmd_t cmd = {0};
	_enable_mouse.integer = 1;
	start_pad ();
	m_filter.integer = 0;
	gyro_enable.integer = joy_always_active.integer = 1;
	scr_fov.value = 90;
	scr_zoomfov.value = 30;

	cl_minpitch.value = -70;
	cl_maxpitch.value = 80;
	limits (-1, -70);
	limits (1, 80);
	cl_minpitch.value = -31;
	cl_maxpitch.value = 48;
	limits (-1, -31);
	limits (1, 48);
	m_fullangles.value = 1;
	limits (-1, -90);
	limits (1, 90);
	m_fullangles.value = 0;
	limits (1, 48);

	/* In a menu the move stick sends keys; neither look source takes
	 * ownership of the view, even when outside the new pitch range. */
	dest = key_menu;
	cl.viewangles[PITCH] = 60;
	axes[SDL_GAMEPAD_AXIS_LEFTY] = -32767;
	axes[SDL_GAMEPAD_AXIS_RIGHTY] = 32767;
	gyro_x = 18;
	move ();
	assert(menu_key == K_UPARROW && cl.viewangles[PITCH] == 60);
	dest = key_game;
	Cvar_SetQuick (&joy_device, "-1");

	/* Length 10: at 50ms speed is 1; at 25ms it's 2. */
	cl_minpitch.value = -70;
	freelook.integer = 1;
	sensitivity.value = 2;
	m_yaw.value = 1;
	m_accelscale.value = 0.5f;
	mouse (0.05, 2);
	mouse (0.025, 2);
	m_accel.value = 1;
	mouse (0.05, 2.5f);
	mouse (0.025, 3);
	mouse (0, 7);
	/* A frame with no elapsed game time must not cancel a new press.
	 * Advance one quarter, then reverse mid-transition. */
	scr_zoomspeed.value = 2;
	cl.oldtime = 0;
	cl.time = 0;
	SCR_ZoomDown_f ();
	SCR_UpdateZoom ();
	assert(SCR_ZoomedFov () == 90);
	cl.time = 0.125;
	SCR_UpdateZoom ();
	assert(vid.recalc_refdef && SCR_ZoomedFov () == 80.625f);
	SCR_ToggleZoom_f ();
	SCR_UpdateZoom ();
	assert(SCR_ZoomedFov () == 90);
	vid.recalc_refdef = 0;
	SCR_UpdateZoom ();
	assert(!vid.recalc_refdef);

	/* Instant toggle and release must affect the actual mouse input. */
	scr_zoomspeed.value = 0;
	SCR_ToggleZoom_f ();
	SCR_UpdateZoom ();
	mouse (0.025, 3 * tanf(M_PI / 12));
	scr_zoomfov.value = 175;
	SCR_ClampFov (&scr_zoomfov, 130);
	assert(SCR_ZoomedFov () == 130);
	scr_zoomfov.value = 1;
	SCR_ClampFov (&scr_zoomfov, 130);
	assert(SCR_ZoomedFov () == 10);
	SCR_ZoomUp_f ();
	SCR_UpdateZoom ();
	mouse (0.025, 3);

	/* Raw length is still 10 even as filtering averages (6,-8) with
	 * (-6,0). With acceleration off, preserve both integer truncations. */
	m_filter.integer = 1;
	mouse_delta (&cmd, -6, 0);
	cl.viewangles[YAW] = cl.viewangles[PITCH] = 0;
	mouse_delta (&cmd, 6, -8);
	assert(cl.viewangles[YAW] == 0 && cl.viewangles[PITCH] == -12);
	sensitivity.value = 1.5f;
	m_accel.value = 0;
	cl.viewangles[PITCH] = 0;
	mouse_delta (&cmd, 1, -3);
	assert(cl.viewangles[YAW] == -4 && cl.viewangles[PITCH] == -7);

	/* With +strafe held the same gain drives movement, not the view. */
	m_filter.integer = 0;
	m_accel.value = 1;
	sensitivity.value = 2;
	in_strafe.state = 1;
	m_side.value = m_forward.value = 1;
	mouse_delta (&cmd, 6, -8);
	assert(cmd.sidemove == 18 && cmd.forwardmove == 24);
	assert(cl.viewangles[YAW] == -4 && cl.viewangles[PITCH] == -7);
}

static void joystick_inputs (void)
{
	usercmd_t keyboard;
	const int mapping[] = {4, 1, 2, 3, 1, 4};

	sticks[0] = 21;
	num_sticks = 1;
	Cvar_SetQuick (&joystick, "1");
	host_frametime = 0.125;
	cl_yawspeed.value = cl_pitchspeed.value = 160;
	cl.viewangles[YAW] = cl.viewangles[PITCH] = 0;
	cl.analogmove.forwardmove = cl.analogmove.sidemove = 0;
	in_strafe.state = freelook.integer = 0;
	for (int i = 0; i < 4; ++i)
	{
		joy_control[i].threshold.value = 0.25f;
		joy_control[i].sensitivity.value = i == JOY_PITCH - 1 ? 1 : -1;
	}
	/* Basic X and Y, inclusive deadband. A held keyboard key is still
	 * sampled independently; disabling analog input needs no rebind. */
	cls.signon = SIGNONS;
	in_forward.state = 1;
	raw_samples[0] = -8192;
	raw_samples[1] = -16384;
	move ();
	CL_BaseMove (&keyboard);
	assert(keyboard.forwardmove == 200 && cl.analogmove.forwardmove == 100);
	assert(cl.viewangles[YAW] == 0);
	cl.pendingcmd.forwardmove = 4;
	cl.pendingcmd.sidemove = -3;
	cl.pendingcmd.upmove = 7;
	cl.analogmove.upmove = -2;
	CL_BuildMove (&keyboard);
	assert(keyboard.forwardmove == 304 && keyboard.sidemove == -3 && keyboard.upmove == 5);
	CL_BuildMove (&keyboard);
	assert(keyboard.forwardmove == 300 && keyboard.sidemove == 0 && keyboard.upmove == -2);
	cl.analogmove.upmove = 0;
	realtime = 1;
	cl.viewangles[YAW] = 35;
	CL_LatchFixAngle ();
	cl.viewangles[YAW] = 11;
	CL_RestoreFixAngle (0);
	assert(cl.viewangles[YAW] == 11);
	realtime += 0.0625;
	CL_RestoreFixAngle (0.125);
	assert(cl.viewangles[YAW] == 35);
	cl.viewangles[YAW] = 0;
	realtime += 0.0625;
	CL_RestoreFixAngle (0.125);
	assert(cl.viewangles[YAW] == 0);
	cl.v.hasted = 1.5f;
	cl_movespeedkey.value = 2;
	in_speed.state = 1;
	CL_BaseMove (&keyboard);
	assert(keyboard.forwardmove == 300); /* haste replaces run */
	cl.v.hasted = 0.5f;
	CL_BaseMove (&keyboard);
	assert(keyboard.forwardmove == 200); /* slow stacks with run */
	cl.v.hasted = 0;
	in_speed.state = 0;
	cl.v.cameramode = 1;
	CL_BaseMove (&keyboard);
	assert(!keyboard.forwardmove && !keyboard.sidemove && !keyboard.upmove);
	cl.v.cameramode = 0;
	in_strafe.state = freelook.integer = 1;
	raw_samples[0] = 16384;
	move ();
	assert(cl.analogmove.sidemove == 112.5f && cl.viewangles[PITCH] == -10);

	/* Sum all six axes on top of this frame's mapped pad sample. */
	joyadvanced.integer = 1;
	in_strafe.state = 0;
	cl.analogmove.forwardmove = 25;
	cl.analogmove.sidemove = -10;
	cl.viewangles[PITCH] = 0;
	for (int i = 0; i < 6; ++i)
	{
		joyadvaxis[i].integer = mapping[i];
		raw_samples[i] = i & 1 ? -16384 : 16384;
	}
	raw_samples[4] = -16384;
	raw_samples[5] = 16384;
	joy_control[JOY_SIDE - 1].sensitivity.value = 2;
	move ();
	assert(cl.analogmove.forwardmove == 225 && cl.analogmove.sidemove == -235);
	assert(cl.viewangles[YAW] == -20 && cl.viewangles[PITCH] == 10);

	/* Disable one channel, suppress another, and ignore bad assignments. */
	joyadvaxis[0].integer = 255;
	joyadvaxis[1].integer = 0;
	joyadvaxis[3].integer = -1;
	joy_control[JOY_FORWARD - 1].threshold.value = 0.5f;
	joy_control[JOY_YAW - 1].threshold.value = 0.75f;
	freelook.integer = 0;
	move ();
	assert(cl.analogmove.forwardmove == 225 && cl.analogmove.sidemove == -235);
	assert(cl.viewangles[YAW] == -20 && cl.viewangles[PITCH] == 10);
	joyadvaxis[2].integer = 18;
	joyadvaxis[5].integer = 20;
	joy_control[JOY_YAW - 1].threshold.value = 0.25f;
	for (int i = 2; i <= 5; i += 3)
		queue ((SDL_Event){.jaxis = {.type = SDL_EVENT_JOYSTICK_AXIS_MOTION,
		        .which = 21, .axis = i, .value = 16384}});
	IN_SendKeyEvents ();
	freelook.integer = 1;
	cl_maxpitch.value = 42;
	move ();
	assert(cl.viewangles[YAW] == -110 && cl.viewangles[PITCH] == 42);
}
int main (int argc, char **argv)
{
	if (argc == 1) {
		inputs ();
		joystick_inputs ();
		return 0;
	}
	scr_fov.value = (float)atof (argv[1]);
	scr_zoomfov.value = (float)atof (argv[2]);
	cl.zoom = (float)atof (argv[3]);
	printf ("%.6f\n", SCR_ZoomFovScale ());
	return 0;
}
"""
        with tempfile.TemporaryDirectory() as td:
            try:
                exe = compile_input(td, harness, motion=True)
            except subprocess.CalledProcessError as e:
                errors.append(f"SCR_ZoomFovScale harness did not compile: {e}")
            else:
                subprocess.run([exe], check=True, cwd=td)

                def run(fov, zfov, zoom):
                    out = subprocess.run([exe, str(fov), str(zfov), str(zoom)],
                                         capture_output=True, text=True, check=True)
                    return float(out.stdout)

                def want(fov, zfov, zoom):
                    s = zoom * zoom * (3 - 2 * zoom)
                    z = fov + (zfov - fov) * s
                    return math.tan(math.radians(z) / 2) / math.tan(math.radians(fov) / 2)

                cases = [
                    # (fov, zoom_fov, cl.zoom)
                    (90, 30, 0.0),   # not zoomed: exactly 1
                    (90, 30, 1.0),   # fully zoomed: tan15/tan45
                    (90, 30, 0.25),  # mid-ease: smoothstep, not linear (0.5 cannot tell them apart)
                    (110, 30, 1.0),
                    (90, 90, 1.0),   # zoom_fov == fov: 1
                    (60, 120, 1.0),  # zoom_fov wider than fov: > 1, as Ironwail
                ]
                for fov, zfov, zoom in cases:
                    got, exp = run(fov, zfov, zoom), want(fov, zfov, zoom)
                    if abs(got - exp) > 1e-4:
                        errors.append(f"SCR_ZoomFovScale fov={fov} zoom_fov={zfov} zoom={zoom}: "
                                      f"{got:.6f}, want {exp:.6f}")
                if abs(run(90, 30, 0.0) - 1.0) > 1e-6:
                    errors.append("SCR_ZoomFovScale must be exactly 1 when not zoomed")
                # degenerate fovs must not divide by zero or go negative
                for fov, zfov, zoom in ((0, 30, 1.0), (180, 30, 1.0), (90, 0, 1.0), (90, 180, 1.0)):
                    if run(fov, zfov, zoom) != 1.0:
                        errors.append(f"SCR_ZoomFovScale fov={fov} zoom_fov={zfov}: must fall back to 1")


check()
if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS pitch limits, mouse acceleration, zoom sensitivity and six-axis input (#904, #766, #941)")

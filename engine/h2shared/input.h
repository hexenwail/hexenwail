/* input.h -- external (non-keyboard) input devices
 * Copyright (C) 1996-1997  Id Software, Inc.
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

#ifndef __HX2_INPUT_H
#define __HX2_INPUT_H

void IN_Init (void);
void IN_ReInit (void);

void IN_Shutdown (void);

void IN_GyroNewGame (void);
/* a gamedir switch is about to exec the new config.cfg (#723) */

void IN_Commands (void);
/* for devices to add button commands on the script buffer */

void IN_Move (usercmd_t *cmd);
/* add additional movement on top of the keyboard move cmd */

void IN_UpdateViewAngles (void);
/* sample mouse and update cl.viewangles at render rate */

void IN_SendKeyEvents (void);
/* used as a callback for Sys_SendKeyEvents() by some drivers */

void IN_ClearStates (void);

#define IN_Accumulate()		do {} while (0)

void IN_ActivateMouse (void);
void IN_DeactivateMouse (void);
/* Whether an open menu holds the pointer for hover (it does only with
 * ui_mouse on).  IN_ReactivateMouse captures unless it does; Key_SetDest
 * calls IN_MenuPointerFollowDest when a menu opens or closes.  GitHub #91. */
qboolean IN_MenuOwnsPointer (void);
void IN_ReactivateMouse (void);
void IN_MenuPointerFollowDest (void);
void IN_ShowMouse (void);
void IN_HideMouse (void);

/* gamepad */
qboolean IN_HasGamepad (void);
/* joy_device (Ironwail): the Controller menu's Device row */
void IN_UseNextGamepad (int dir);
const char *IN_GamepadName (void);	/* NULL when no pad is open */
void IN_GPRumble (float low_freq, float high_freq, unsigned int duration_ms);

/* Detected controller brand, used by display layers (menu binding view)
 * to render brand-correct button labels.  Independent of SDL's internal
 * SDL_GamepadType enum so non-SDL callers don't have to include SDL
 * headers.  uhexen2-asln. */
typedef enum {
	GAMEPAD_TYPE_UNKNOWN = 0,
	GAMEPAD_TYPE_XBOX,
	GAMEPAD_TYPE_PLAYSTATION,
	GAMEPAD_TYPE_NINTENDO_SWITCH
} gamepad_type_t;
gamepad_type_t IN_GetGamepadType (void);

extern cvar_t	in_gamepad;
extern cvar_t	joy_deadzone_look;
extern cvar_t	joy_deadzone_move;
extern cvar_t	joy_deadzone_trigger;
extern cvar_t	joy_sensitivity_yaw;
extern cvar_t	joy_sensitivity_pitch;
extern cvar_t	joy_exponent;
extern cvar_t	joy_exponent_move;
extern cvar_t	joy_invert;
extern cvar_t	joy_swapmovelook;
extern cvar_t	joy_rumble;

#endif	/* __HX2_INPUT_H */


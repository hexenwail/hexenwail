/*
 * keys.h -- key definitions and keyboard public functions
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

#ifndef __HX2_KEYS_H
#define __HX2_KEYS_H

//
// these are the key numbers that should be passed to Key_Event
//
#define	K_TAB			9
#define	K_ENTER			13
#define	K_ESCAPE		27
#define	K_SPACE			32

// normal keys should be passed as lowercased ascii

#define	K_BACKSPACE		127
#define	K_UPARROW		128
#define	K_DOWNARROW		129
#define	K_LEFTARROW		130
#define	K_RIGHTARROW		131

#define	K_ALT			132
#define	K_CTRL			133
#define	K_SHIFT			134
#define	K_F1			135
#define	K_F2			136
#define	K_F3			137
#define	K_F4			138
#define	K_F5			139
#define	K_F6			140
#define	K_F7			141
#define	K_F8			142
#define	K_F9			143
#define	K_F10			144
#define	K_F11			145
#define	K_F12			146
#define	K_INS			147
#define	K_DEL			148
#define	K_PGDN			149
#define	K_PGUP			150
#define	K_HOME			151
#define	K_END			152

#define K_KP_NUMLOCK		153
#define K_KP_SLASH		154
#define K_KP_STAR		155
#define K_KP_MINUS		156
#define K_KP_HOME		157
#define K_KP_UPARROW		158
#define K_KP_PGUP		159
#define K_KP_PLUS		160
#define K_KP_LEFTARROW		161
#define K_KP_5			162
#define K_KP_RIGHTARROW		163
#define K_KP_END		164
#define K_KP_DOWNARROW		165
#define K_KP_PGDN		166
#define K_KP_ENTER		167
#define K_KP_INS		168
#define K_KP_DEL		169

#define K_COMMAND		170

//
// gamepad buttons (SDL3 Gamepad API)
//
#define	K_GP_A			243
#define	K_GP_B			244
#define	K_GP_X			245
#define	K_GP_Y			246
#define	K_GP_LSHOULDER		247
#define	K_GP_RSHOULDER		248
#define	K_GP_LTRIGGER		249
#define	K_GP_RTRIGGER		250
#define	K_GP_LTHUMB		251
#define	K_GP_RTHUMB		252
#define	K_GP_BACK		253
#define	K_GP_START		254

#define K_PAUSE			255

//
// gamepad ALT-modifier second layer (hold +altmodifier to access)
//
#define	K_GP_A_ALT		256
#define	K_GP_B_ALT		257
#define	K_GP_X_ALT		258
#define	K_GP_Y_ALT		259
#define	K_GP_LSHOULDER_ALT	260
#define	K_GP_RSHOULDER_ALT	261
#define	K_GP_LTRIGGER_ALT	262
#define	K_GP_RTRIGGER_ALT	263
#define	K_GP_LTHUMB_ALT	264
#define	K_GP_RTHUMB_ALT	265
#define	K_GP_BACK_ALT		266
#define	K_GP_START_ALT		267

#define	K_GP_ALT_OFFSET		(K_GP_A_ALT - K_GP_A)	/* = 13 */

//
// gamepad D-pad (deliberately outside the ALT layer — used for in-game
// inventory/nav bindings, while M_Keydown synonyms map them to arrow keys
// for menu navigation). uhexen2-x552.
//
#define	K_GP_DPAD_UP		268
#define	K_GP_DPAD_DOWN		269
#define	K_GP_DPAD_LEFT		270
#define	K_GP_DPAD_RIGHT		271

//
// mouse buttons generate virtual keys
//
#define	K_MOUSE1		200
#define	K_MOUSE2		201	/* right mouse button			*/
#define	K_MOUSE3		202	/* middle mouse button			*/
#define	K_MWHEELUP		203	/* wheel-up as a virtual button		*/
#define	K_MWHEELDOWN		204	/* wheel-down as a virtual button	*/
#define	K_MOUSE4		205	/* thumb buttons			*/
#define	K_MOUSE5		206	/* thumb buttons			*/

//
// joystick buttons
//
#define	K_JOY1			207
#define	K_JOY2			208
#define	K_JOY3			209
#define	K_JOY4			210
// aux keys are for multi-buttoned joysticks to generate so they can use
// the normal binding process
// aux29-32: reserved for the HAT (POV) switch motion
#define	K_AUX1			211
#define	K_AUX2			212
#define	K_AUX3			213
#define	K_AUX4			214
#define	K_AUX5			215
#define	K_AUX6			216
#define	K_AUX7			217
#define	K_AUX8			218
#define	K_AUX9			219
#define	K_AUX10			220
#define	K_AUX11			221
#define	K_AUX12			222
#define	K_AUX13			223
#define	K_AUX14			224
#define	K_AUX15			225
#define	K_AUX16			226
#define	K_AUX17			227
#define	K_AUX18			228
#define	K_AUX19			229
#define	K_AUX20			230
#define	K_AUX21			231
#define	K_AUX22			232
#define	K_AUX23			233
#define	K_AUX24			234
#define	K_AUX25			235
#define	K_AUX26			236
#define	K_AUX27			237
#define	K_AUX28			238
#define	K_AUX29			239
#define	K_AUX30			240
#define	K_AUX31			241
#define	K_AUX32			242


#define	MAXCMDLINE	256

#define	key_game	0
#define	key_console	(1 << 0)
#define	key_message	(1 << 1)
#define	key_menu	(1 << 2)	/* last valid keydest */

#define	key_bindbit	(key_menu << 1)
#define	key_menubind	(key_menu | key_bindbit)

typedef int keydest_t;

#define	MAX_KEYS		272	/* K_GP_DPAD_RIGHT + 1 */

extern	char	*keybindings[MAX_KEYS];
extern	char	*doublebindings[MAX_KEYS];

extern	qboolean	joy_altmodifier_pressed;
qboolean Key_IsDown (int keynum);	/* live held-state of one key (uhexen2-ofl9) */
qboolean Key_IsGamepadAltModifier (int keynum);
qboolean Key_GetGamepadAltModifierState (void);
extern	int		key_count;			/* incremented every key event */
extern	int		key_lastpress;

extern	char	key_lines[32][MAXCMDLINE];
extern	int		edit_line;
extern	int		key_linepos;
extern	int		key_insert;

extern	qboolean	chat_team;

void Key_Init (void);
void Key_ResetBindings (void);
void Key_ClearStates (void);

void Key_Event (int key, qboolean down);

qboolean Key_IsGameKey (void);
keydest_t Key_GetDest (void);
void Key_SetDest (keydest_t dest);

void Key_SetBinding (int keynum, const char *binding);
const char *Key_KeynumToString (int keynum);
const char *Key_KeynumToDisplayString (int keynum);	/* brand-aware gamepad labels (uhexen2-asln) */
void Key_WriteBindings (FILE *f);

void Key_EndChat (void);
const char *Key_GetChatBuffer (void);
int Key_GetChatMsgLen (void);

void Key_CharEvent (const char *text);
void Key_SetTextInputMode (qboolean on);
void Key_UpdateTextInputMode (void);

#endif	/* __HX2_KEYS_H */


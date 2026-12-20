/*
 * menu.h
 *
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

#ifndef __HX2_MENU_H
#define __HX2_MENU_H

enum m_state_e
{
	m_none = 0,
	m_main,
	m_singleplayer,
	m_load,
	m_save,
	m_multiplayer,
	m_setup,
	m_net,
	m_options,
	m_display,
	m_rendering,
	m_graphics,
	m_advanced,
	m_sound,
	m_game,
	m_jshexen2,	/* Options > Game > jsHexen2 Progs (GitHub #731) */
	m_video,
	m_gamepad,
	m_keys,
	m_help,
	m_quit,
	m_lanconfig,
	m_gameoptions,
	m_search,
	m_slist,
	m_class,
	m_difficulty,
	m_mload,
	m_msave,
	m_mods,
	m_quakemodes,	/* Mods > Quake: the Quake modes (#1176) */
	m_maps,
	m_mapskill,	/* skill / resume step after picking a map (GitHub #410) */
	m_hwservers,
	m_hwconnect,
	m_confirm
};

extern	enum m_state_e	m_state;
extern	enum m_state_e	m_return_state;
extern qboolean m_return_onerror;

/* menus */
void M_Init (void);
#ifdef GLQUAKE
void M_Display_DefaultPreset (void);
#endif
void M_Keydown (int key, qboolean repeat);
void M_Keybind (int key);
void M_ToggleMenu_f (void);

void M_Menu_Main_f (void);
void M_Menu_Options_f (void);
void M_Menu_Quit_f (void);

/* rebuilds the Key Setup rows from the engine defaults plus the current
 * gamedir's bindlist.lst -- must be re-run whenever the gamedir changes */
void M_BuildBindList (void);

void M_Print (int cx, int cy, const char *str);
void M_PrintWhite (int cx, int cy, const char *str);

void M_Draw (void);
void M_DrawCharacter (int cx, int line, int num);

void M_DrawPic (int x, int y, qpic_t *pic);
void M_DrawTransPic (int x, int y, qpic_t *pic);
void M_DrawTextBox (int x, int y, int width, int lines);

void M_DrawCheckbox (int x, int y, int on);

void ScrollTitle (const char *name);

#endif	/* __HX2_MENU_H */


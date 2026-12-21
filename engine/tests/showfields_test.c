/* Exercise the actual camera pick and QC reflection, and inspect the HUD
 * calls before either renderer has a chance to clip them (#1049). */
#include <assert.h>
#include <time.h>
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include "pr_edict.c"
#include "r_showfields.inc"
#include "scr_readouts.inc"
#include "scr_showfields.inc"

client_state_t cl;
client_static_t cls;
server_static_t svs;
server_t sv;
int sv_max_edicts, scr_fullupdate;
viddef_t vid;
vrect_t scr_vrect;
vec3_t r_origin = {10, 20, 30}, vpn = {-1, 0, 0};

static qsocket_t connection;
static edict_t ents[9];
static dprograms_t program;
static ddef_t fields[32];
static char strings[] = "\0health\0origin_x\0classname\0barrel_with_a_very_long_name_that_extends_past_the_canvas";
static vrect_t panel;
static int rows;
static char labels[SHOWFIELDS_MAX_LINES][64];

void Host_Error (const char *fmt, ...)
{
	fprintf (stderr, "unexpected Host_Error: %s\n", fmt);
	abort ();
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	fprintf (stderr, "unexpected console message (%u): %s\n", flags, fmt);
	abort ();
}

void Draw_FillAlpha (int x, int y, int w, int h, float r, float g, float b, float a)
{
	assert (x >= 0 && y >= 0 && w > 8 && h > 8 && a > 0);
	assert (x + w <= 320 && y + h <= 240);
	panel = (vrect_t){x, y, w, h};
}

void Draw_String (int x, int y, const char *s)
{
	assert (rows < SHOWFIELDS_MAX_LINES && strlen (s) < sizeof(labels[0]));
	assert (x == panel.x + 4 && y == panel.y + 4 + rows*8);
	assert (x + (int)strlen (s)*8 <= panel.x + panel.width - 4);
	assert (y + 8 <= panel.y + panel.height - 4);
	strcpy (labels[rows++], s);
}

static qboolean living (edict_t *ed)
{
	return ed->v.health > 0;
}

static void check_pick (void)
{
	int i;
	for (i = 0; i < sv.num_edicts; i++)
	{
		VectorCopy (r_origin, ents[i].v.origin);
		ents[i].v.origin[0] -= 3;
		for (int j = 0; j < 3; j++)
		{
			ents[i].v.mins[j] = -1;
			ents[i].v.maxs[j] = 1;
		}
	}
	/* Skip world, free, point, camera inside, parallel miss, behind. */
	ents[1].free = true;
	VectorCopy (ents[2].v.mins, ents[2].v.maxs);
	ents[2].v.origin[1]++;
	ents[2].v.origin[2]++;
	ents[3].v.origin[0] = r_origin[0];
	ents[4].v.origin[1] += 2;
	ents[5].v.origin[0] += 6;
	ents[6].v.origin[0] = -10;
	ents[6].v.health = 1;
	/* Farther centre, nearer front face. A tie keeps the first hit. */
	ents[7].v.origin[0] = -20;
	ents[7].v.maxs[0] = 18;
	ents[8].v = ents[7].v;
	assert (R_PickEdict (false, NULL) == &ents[7] && r_showfields_edict == 7);
	assert (R_PickEdict (true, living) == &ents[6] && r_showfields_edict == 6);
	r_showfields.integer = 0;
	assert (R_PickEdict (true, living) == &ents[6] && !r_showfields_edict);
	r_showfields.integer = 1;
	vpn[1] = 1;
	assert (R_PickEdict (false, NULL) == &ents[4] && r_showfields_edict == 4);
	vpn[1] = -1;
	assert (!R_PickEdict (false, NULL) && !r_showfields_edict);
	vpn[1] = 0;
}

static void check_hidden (void)
{
	scr_readouts_t corner = {320, 240, 0, 240};
	/* No server table access, even if a previous view had a hit. */
	sv_max_edicts = 0;
	r_showfields_edict = 7;
	SCR_DrawShowFields (&corner, 240);
	assert (!panel.width);
	assert (!R_PickEdict (false, NULL) && !r_showfields_edict);
	sv_max_edicts = sv.num_edicts;
}

static void check_overlay (void)
{
	scr_readouts_t corner = SCR_ReadoutCorner (320, 240, 320, 240, 320, UI_SBAR_CANVAS_HEIGHT, 69);
	int align;

	vid.width = 320;
	vid.height = 240;
	scr_vrect = (vrect_t){0, 0, 320, 192};
	progs = &program;
	pr_strings = strings;
	pr_stringssize = sizeof(strings);
	pr_fielddefs = fields;
	fields[1] = (ddef_t){.type = ev_float, .ofs = offsetof(entvars_t, origin)/4, .s_name = 8};
	fields[2] = (ddef_t){.type = ev_float, .ofs = offsetof(entvars_t, health)/4, .s_name = 1};
	fields[3] = (ddef_t){.type = ev_string, .ofs = offsetof(entvars_t, classname)/4, .s_name = 17};
	ents[7].v.classname = 27;
	program.numfielddefs = 4;
	/* A second VM can omit a server field or assign it another offset. */
	{
		ddef_t other[4] = {0};
		char name[16] = "health";
		assert (GetEdictFieldValue (&ents[7], name) == (eval_t *)&ents[7].v.health);
		strcpy (name, "classname");
		assert (GetEdictFieldValue (&ents[7], name) == (eval_t *)&ents[7].v.classname);
		other[1] = fields[2];
		other[1].ofs = fields[1].ofs;
		pr_fielddefs = other;
		assert (!GetEdictFieldValue (&ents[7], "classname"));
		assert (GetEdictFieldValue (&ents[7], "health") == (eval_t *)&ents[7].v.origin);
		pr_fielddefs = fields;
		assert (GetEdictFieldValue (&ents[7], "health") == (eval_t *)&ents[7].v.health);
		assert (GetEdictFieldValue (&ents[7], "classname") == (eval_t *)&ents[7].v.classname);
	}
	r_showfields_align.integer = 0;
	assert (R_PickEdict (false, NULL) == &ents[7]);
	ents[7].free = true;
	SCR_DrawShowFields (&corner, 240);
	assert (!panel.width);
	ents[7].free = false;
	SCR_DrawShowFields (&corner, 240);
	assert (rows == 2 && !strcmp (labels[0], "edict 7"));
	assert (!strcmp (labels[1], "classname barre..."));
	assert (panel.x == 164 && panel.y == 92); /* just right of the viewport centre */

	for (int i = 4; i < 32; i++)
		fields[i] = fields[2];
	program.numfielddefs = 32;
	ents[7].v.health = 42;
	for (align = 0; align <= 1; align++)
	{
		r_showfields_align.integer = align;
		rows = 0;
		SCR_DrawShowFields (&corner, 240);
		assert (panel.y + panel.height <= 171);
		assert (rows == 20 && !strcmp (labels[rows - 1], "..."));
		assert (!strcmp (labels[1], "health  42.0"));
		assert (!strncmp (labels[2], "classname barre", 15));
		assert (!strcmp (labels[2] + strlen (labels[2]) - 3, "..."));
		if (align)
			assert (panel.x + panel.width == 316);
		else
			assert (panel.x == 164);
	}
	corner.bottom = 171 - 4*8; /* four occupied readout rows above the bar */
	rows = 0;
	SCR_DrawShowFields (&corner, 240);
	assert (rows == 16 && panel.y + panel.height <= corner.bottom);
	corner.bottom = 15;
	panel.width = 0;
	SCR_DrawShowFields (&corner, 240);
	assert (!panel.width);
}

static void check_function_lookup (void)
{
	char names[][80] = {"", "light", "Light", "worldspawn"};
	char query[80] = "light";
	const char *known[] = {query};
	dfunction_t functions[] = {{0}, {.s_name = 80}, {.s_name = 160}, {.s_name = 80},
				   {.s_name = 240}};
	dfunction_t other[] = {{0}, {.s_name = 240}, {.s_name = 80}};
	int next[5];

	progs = &program;
	pr_strings = (char *)names;
	pr_stringssize = sizeof(names);
	program.numfunctions = 5;
	pr_functions = functions;
	ED_IndexFunctions (next);
	assert (ED_FindFunction (query) == &functions[1]);
	strcpy (query, "Light");
	assert (ED_FindFunction (query) == &functions[2]);
	assert (!ED_FindFunction ("LIGHT"));
	assert (ED_FindFunction ("") == &functions[0]);

	pr_functions = other;
	program.numfunctions = 3;
	assert (ED_FindFunction ("light") == &other[2]);
	assert (!ED_FindFunction ("Light"));
	pr_functions = functions;
	program.numfunctions = 5;
	assert (ED_FindFunction ("light") == &functions[1]);

	/* Reload at the same addresses with two long, colliding names. */
	memset (names[1], 'a', 70);
	memset (names[2], 'a', 70);
	names[2][69] = 'b';
	ED_IndexFunctions (next);
	assert (!ED_FindFunction ("light"));
	assert (ED_FindFunction (names[1]) == &functions[1]);
	assert (ED_FindFunction (names[2]) == &functions[2]);

	/* An engine string can change after loading, including to the name
	 * of a later function. Resolution must still follow table order. */
	pr_knownstrings = known;
	pr_numknownstrings = 1;
	functions[1].s_name = -1;
	ED_IndexFunctions (next);
	assert (ED_FindFunction ("worldspawn") == &functions[4]);
	strcpy (query, "worldspawn");
	assert (ED_FindFunction ("worldspawn") == &functions[1]);
}

int main (void)
{
	sv.active = true;
	sv.edicts = ents;
	sv.num_edicts = sv_max_edicts = sizeof(ents)/sizeof(ents[0]);
	pr_edict_size = sizeof(edict_t);
	svs.maxclients = cl.maxclients = 1;
	cls.netcon = &connection;
	cls.state = ca_active;
	cls.signon = SIGNONS;
	r_showfields.integer = 1;
	check_pick ();
	r_showfields.integer = 0; check_hidden (); r_showfields.integer = 1;
	sv.active = false; check_hidden (); sv.active = true;
	connection.driver = 1; check_hidden (); connection.driver = 0;
	cls.netcon = NULL; check_hidden (); cls.netcon = &connection;
	cls.state = ca_disconnected; check_hidden (); cls.state = ca_active;
	cls.signon--; check_hidden (); cls.signon++;
	cls.demoplayback = true; check_hidden (); cls.demoplayback = false;
	svs.maxclients = 2; check_hidden (); svs.maxclients = 1;
	check_overlay ();
	check_function_lookup ();
	return 0;
}

/* Advanced Graphics: drive the menu's own filter and input code, without SDL. */
#include <assert.h>
#include "menu.c"
#include "gl_texteff.c"

double realtime;
cvar_t crosshair, scr_menubgstyle;
cvar_t r_bloodscreen = {"r_bloodscreen"}, r_caustics = {"r_caustics"};
cvar_t r_bloom = {"r_bloom"}, r_shadows = {"r_shadows"};
cvar_t r_skychrome = {"r_skychrome"};
cvar_t r_water_planar = {"r_water_planar"};
cvar_t r_water_refract = {"r_water_refract"};
cvar_t r_offsetmapping = {"r_offsetmapping"};
cvar_t r_hdr_irisadaptation = {"r_hdr_irisadaptation"};
static float density;
static int writes;
static qboolean mode_pending, can_restart;
static unsigned int texture_pending;

void Key_SetDest (keydest_t dest) { assert (dest == key_menu); }
/* menu.c routes its sounds through M_LocalSound with an S_LocalSound macro
 * (#1227), and M_LocalSound calls the real one: stub that, not the macro. */
#undef S_LocalSound
void S_LocalSound (const char *name) { (void)name; }
void VID_MenuInit (void) {}
/* Hexen II, not a Quake mode: M_QuakeMenus () is false (#1227). */
char fs_gamedir_nopath[MAX_QPATH] = "data1";
int FS_QuakeMode (void) { return 0; }
int FS_QuakeModeForGame (const char *dir) { (void)dir; return 0; }
qboolean MQ_Ready (void) { return false; }
int q_strcasecmp (const char *s1, const char *s2) { return strcasecmp (s1, s2); }
qboolean VID_MenuNeedApply (void) { return mode_pending; }
qboolean R_TextureSettingsCanRestart (void) { return can_restart; }
unsigned int R_TextureSettingsPending (void) { return texture_pending; }

void Cvar_SetValueQuick (cvar_t *var, float value)
{
	var->value = value;
	var->integer = (int)value;
	var->string = "set";
	writes++;
}

void Cvar_SetQuick (cvar_t *var, const char *value)
{
	assert (!*value);
	var->string = value;
	writes++;
}

float Fog_GetDensity (void) { return density; }
char *va (const char *format, ...)
{
	static char buf[64];
	va_list args;
	va_start (args, format);
	vsnprintf (buf, sizeof(buf), format, args);
	va_end (args);
	return buf;
}
void Cmd_ExecuteString (const char *text, cmd_source_t src)
{
	assert (src == src_command && sscanf (text, "fog %f", &density) == 1);
	writes++;
}

static void Press (int key)
{
	realtime += 0.25;
	M_Advanced_Key (M_GamepadMenuKey (key));
}

static void Search (const char *word)
{
	while (*word)
		Press (*word++);
}

int main (void)
{
	static const struct { const char *query; cvar_t *setting; } effects[] = {
		{"blood", &r_bloodscreen}, {"detail", &r_detail}, {"bloom", &r_bloom},
		{"Caustics", &r_caustics}, {"reflections", &r_water_reflection},
		{"shadows", &r_shadows}, {"rust", &r_rusty}, {"shine", &r_shiny},
		{"chrome", &r_chrome}, {"sky chrome", &r_skychrome}, {"parallax", &r_offsetmapping},
		{"auto exposure", &r_hdr_irisadaptation}
	};
	unsigned i;
	int before;
	crosshair_image.integer = -1;
	crosshair_image_pixels.string = "";
	crosshair_image_alpha.value = 1;
	M_Menu_Advanced_f ();
	/* Without the pack the selector still offers both built-ins. */
	Press (K_GP_DPAD_LEFT);
	assert (crosshair.integer == 2 && crosshair_image.integer == -1);
	Press (K_GP_A);
	assert (!crosshair.integer);
	cross_count = 2;
	Press (K_LEFTARROW);
	assert (crosshair.integer == 1 && crosshair_image.integer == 1);
	Press (K_GP_DPAD_LEFT);
	assert (crosshair_image.integer == 0);
	Press (K_GP_DPAD_DOWN);
	Press (K_GP_DPAD_RIGHT);
	assert (R_TextEff_CrosshairPixels () == 16);
	Press (K_LEFTARROW);
	assert (!*crosshair_image_pixels.string);
	Press (K_LEFTARROW);
	assert (R_TextEff_CrosshairPixels () == 64);
	Press (K_DOWNARROW);
	Press (K_GP_DPAD_LEFT);
	assert (crosshair_image_alpha.value == 0.95f);
	for (i = 0; i < 24; i++) Press (K_LEFTARROW);
	assert (crosshair_image_alpha.value == 0);

	/* A temporarily missing saved selection follows the built-in fallback,
	 * not a stale index. Reopening doesn't rewrite the config. */
	crosshair_image.integer = INT_MAX;
	cross_count = 0;
	Press (K_GP_B);
	assert (m_state == m_display);
	/* A mode change always offers Apply. A texture-only change offers
	 * it only if this backend's video restart actually reloads textures. */
	assert (M_Display_IsSkip (DISP_APPLY));
	texture_pending = R_TEX_PENDING_FULLBRIGHTS;
	assert (M_Display_IsSkip (DISP_APPLY));
	can_restart = true;
	assert (!M_Display_IsSkip (DISP_APPLY));
	can_restart = false;
	mode_pending = true;
	assert (!M_Display_IsSkip (DISP_APPLY));
	mode_pending = false;
	texture_pending = 0;
	Search ("Image");
	assert (!M_Display_IsSkip (DISP_ADVANCED));
	M_Menu_Advanced_f ();
	assert (crosshair_image.integer == INT_MAX);
	Press (K_UPARROW);
	Press (K_UPARROW);
	Press (K_RIGHTARROW);
	assert (crosshair.integer == 2 && crosshair_image.integer == -1);
	Press (K_ESCAPE);

	for (i = 0; i < sizeof(effects)/sizeof(*effects); i++)
	{
		Search (effects[i].query);
		Press (K_GP_A);
		assert (effects[i].setting->integer == 1);
		Press (K_GP_B);
		assert (m_state == m_advanced);
	}
	/* Planar water: four presets that wrap both ways, and a stray value
	 * from the console stepped from the nearest preset (#30). */
	Search ("planar");
	Press (K_RIGHTARROW);
	assert (r_water_planar.integer == 1);
	Press (K_RIGHTARROW);
	Press (K_RIGHTARROW);
	assert (r_water_planar.integer == 3);
	Press (K_RIGHTARROW);
	assert (r_water_planar.integer == 0);
	Press (K_LEFTARROW);
	assert (r_water_planar.integer == 3);
	r_water_planar.integer = 9;
	Press (K_LEFTARROW);
	assert (r_water_planar.integer == 2);
	/* Each level says what its reflection holds, on the help line that
	 * M_DrawRowNote centres on the 320-unit canvas (#30). */
	{
		static const char *const said[] = {
			"Water shows no mirror image",
			"Room, no monsters; half resolution",
			"Room and monsters; half resolution",
			"Room and monsters; full resolution"
		};
		int level;
		r_water_planar.integer = 3;
		for (level = 0; level < 4; level++)
		{
			const char *note;
			Press (K_RIGHTARROW);
			assert (r_water_planar.integer == level);
			note = M_Advanced_Note (advanced_cursor);
			assert (note && strlen (note) <= M_ROWNOTE_MAX && 8 * strlen (note) <= 320);
			assert (!strcmp (note, said[level]));
		}
		r_water_planar.integer = 9;
		assert (!strcmp (M_Advanced_Note (ADV_PLANAR), said[3]));
		r_water_planar.integer = -1;
		assert (!strcmp (M_Advanced_Note (ADV_PLANAR), said[0]));
	}
	Press (K_GP_B);
	assert (m_state == m_advanced);
	/* Refraction: an on/off row under Planar Water, found by its label and
	 * by the console name, that says when the reflection it rides is off
	 * (#1304 W2). */
	Search ("refract");
	assert (!M_Advanced_IsSkip (ADV_REFRACT) && advanced_cursor == ADV_REFRACT);
	assert (ADV_REFRACT == ADV_PLANAR + 1);
	r_water_refract.integer = 0;
	Press (K_RIGHTARROW);
	assert (r_water_refract.integer == 1);
	Press (K_LEFTARROW);
	assert (r_water_refract.integer == 0);
	r_water_planar.integer = 0;
	assert (!strcmp (M_Advanced_Note (ADV_REFRACT), "Needs Planar Water"));
	r_water_planar.integer = 2;
	assert (!strcmp (M_Advanced_Note (ADV_REFRACT), "Ripples what is under clear water"));
	assert (strlen (M_Advanced_Note (ADV_REFRACT)) <= M_ROWNOTE_MAX);
	Press (K_GP_B);
	assert (m_state == m_advanced);
	/* Parallax: off, offset, relief, wrapping both ways, a stray value
	 * stepped from the nearest mode; the console's name finds it too
	 * (#1304 M1). */
	Search ("offsetmapping");
	assert (!M_Advanced_IsSkip (ADV_PARALLAX) && advanced_cursor == ADV_PARALLAX);
	r_offsetmapping.integer = 0;
	Press (K_RIGHTARROW);
	assert (r_offsetmapping.integer == 1);
	Press (K_RIGHTARROW);
	assert (r_offsetmapping.integer == 2);
	Press (K_RIGHTARROW);
	assert (r_offsetmapping.integer == 0);
	Press (K_LEFTARROW);
	assert (r_offsetmapping.integer == 2);
	r_offsetmapping.integer = 7;
	Press (K_LEFTARROW);
	assert (r_offsetmapping.integer == 1);
	Press (K_GP_B);
	assert (m_state == m_advanced);
	/* Auto exposure: an on/off row, found by its label and by FTEQW's
	 * cvar name, toggled both ways (#1304 P1). */
	Search ("irisadaptation");
	assert (!M_Advanced_IsSkip (ADV_AUTOEXPOSURE) && advanced_cursor == ADV_AUTOEXPOSURE);
	r_hdr_irisadaptation.integer = 0;
	Press (K_RIGHTARROW);
	assert (r_hdr_irisadaptation.integer == 1);
	Press (K_LEFTARROW);
	assert (r_hdr_irisadaptation.integer == 0);
	Press (K_GP_B);
	assert (m_state == m_advanced);
	Search ("fog");
	Press (K_RIGHTARROW);
	assert (density == 0.01f);
	Search ("zzz");
	before = writes;
	Press (K_DOWNARROW);
	Press (K_ENTER);
	Press (K_LEFTARROW);
	assert (writes == before && !M_Advanced_HasMatch ());
	Press (K_GP_B);
	Press (K_GP_B);
	assert (m_state == m_display);
	return 0;
}

/* Test the software view's submitted palette, including live changes (#12). */
#include <assert.h>
#include <limits.h>
#include "view.c"

client_static_t cls;
client_state_t cl;
viddef_t vid;
double host_frametime;
static byte base[768], displayed[768];
static int submissions;
byte *host_basepal = base;

void VID_ShiftPalette (const byte *palette)
{
	submissions++;
	memcpy (displayed, palette, sizeof(displayed));
}

void Cvar_SetQuick (cvar_t *var, const char *value)
{
	var->value = atof (value);
	var->flags |= CVAR_CHANGED;
}

static int Mix (int src, int dst, int weight)
{
	return (src * (256 - weight) + dst * weight) / 256;
}

/* Expected 0..256 weights after decay, applied in original software order. */
static void Check (int water, int damage, int bonus, int frozen, int gray, int intervention)
{
	static const int brown[] = {130, 80, 50}, red[] = {255, 0, 0};
	static const int gold[] = {215, 186, 69}, ice[] = {20, 70, 255};
	int i, j;

	V_UpdatePalette ();
	for (i = 0; i < 768; i += 3)
	{
		int rgb[3], intensity;
		for (j = 0; j < 3; j++)
		{
			int v = Mix (base[i + j], brown[j], water);
			v = Mix (v, red[j], damage);
			v = Mix (v, gold[j], bonus);
			rgb[j] = Mix (v, ice[j], frozen);
		}
		intensity = (76*rgb[0] + 141*rgb[1] + 38*rgb[2]) / 256;
		for (j = 0; j < 3; j++)
		{
			int v = Mix (rgb[j], intensity, gray);
			assert (displayed[i + j] == Mix (v, 255, intervention));
		}
	}
}

static void CheckContrast (void)
{
	int i, count;

	/* An unchanged frame must not upload another palette. */
	Cvar_SetQuick (&v_contrast, "1.5");
	V_UpdatePalette ();
	for (i = 0; i < 768; i++)
		assert (displayed[i] == (base[i] >= 170 ? 255 : (3 * base[i] + 1) / 2));
	count = submissions;
	V_UpdatePalette ();
	assert (submissions == count);

	Cvar_SetQuick (&v_contrast, "3e38");
	V_UpdatePalette ();
	for (i = 0; i < 768; i++)
		assert (displayed[i] == (base[i] >= 128 ? 255 : 2 * base[i]));
	Cvar_SetQuick (&v_contrast, "-1");
	Check (0, 0, 0, 0, 0, 0);

	/* Water turns the first RGB triplet into (65, 85, 116). Gain
	 * precedes gamma; restoring either control keeps the other live. */
	V_SetContentsColor (CONTENTS_WATER);
	Cvar_SetQuick (&v_contrast, "1.5");
	V_UpdatePalette ();
	assert (displayed[0] == 98 && displayed[1] == 128 && displayed[2] == 174);
	Cvar_SetQuick (&v_gamma, "0.5");
	V_UpdatePalette ();
	assert (displayed[0] == 158 && displayed[1] == 180 && displayed[2] == 211);
	Cvar_SetQuick (&v_contrast, "1");
	V_UpdatePalette ();
	for (i = 0; i < 768; i++)
	{
		static const int brown[] = {130, 80, 50};
		int v = Mix (base[i], brown[i % 3], 128);
		assert (displayed[i] == (int)(255 * sqrt ((v + 0.5) / 255.5) + 0.5));
	}
	Cvar_SetQuick (&v_contrast, "1.5");
	Cvar_SetQuick (&v_gamma, "1");
	V_UpdatePalette ();
	assert (displayed[0] == 98 && displayed[1] == 128 && displayed[2] == 174);
	Cvar_SetQuick (&v_contrast, "nan");
	Cvar_SetQuick (&v_gamma, "nan");
	Check (128, 0, 0, 0, 0, 0);
	Cvar_SetQuick (&v_contrast, "1");
}

int main (void)
{
	int i;
	for (i = 0; i < 768; i++)
		base[i] = i * 91;
	v_gamma.value = v_contrast.value = 1;
	cls.state = ca_active;
	gl_cshiftpercent_contents.value = gl_cshiftpercent_damage.value = 100;
	gl_cshiftpercent_bonus.value = gl_cshiftpercent_powerup.value = 100;

	CheckContrast ();
	Check (128, 0, 0, 0, 0, 0);
	Cvar_SetQuick (&gl_cshiftpercent_contents, "0");
	Check (0, 0, 0, 0, 0, 0);
	Cvar_SetQuick (&gl_cshiftpercent_contents, "50");
	Check (64, 0, 0, 0, 0, 0);
	Cvar_SetQuick (&gl_cshiftpercent_contents, "100");
	cl.cshifts[CSHIFT_DAMAGE] = (cshift_t){{255, 0, 0}, 120};
	V_BonusFlash_f ();
	cl.v.artifact_active = ARTFLAG_FROZEN;
	cl.cshifts[CSHIFT_INTERVENTION] = (cshift_t){{255, 255, 255}, 48};
	Check (128, 120, 50, 65, 0, 48);
	Cvar_SetQuick (&gl_cshiftpercent_damage, "50");
	Check (128, 60, 50, 65, 0, 48);
	Cvar_SetQuick (&gl_cshiftpercent_bonus, "-10");
	Check (128, 60, 0, 65, 0, 48);
	Cvar_SetQuick (&gl_cshiftpercent_powerup, "20");
	Check (128, 60, 0, 13, 0, 48);

	/* Both flashes age even while hidden. Restoring them shows only the remainder. */
	Cvar_SetQuick (&gl_cshiftpercent_damage, "0");
	host_frametime = 0.2;
	Check (128, 0, 0, 13, 0, 48);
	Cvar_SetQuick (&gl_cshiftpercent_damage, "100");
	Cvar_SetQuick (&gl_cshiftpercent_bonus, "100");
	Check (128, 60, 10, 13, 0, 48);
	host_frametime = 1;
	cl.v.artifact_active = ARTFLAG_STONED;
	Cvar_SetQuick (&gl_cshiftpercent_powerup, "100");
	Check (128, 0, 0, 0, 256, 48);
	host_frametime = 0;
	Cvar_SetQuick (&gl_cshiftpercent_powerup, "50");
	Check (128, 0, 0, 0, 128, 48);
	Cvar_SetQuick (&gl_cshiftpercent_powerup, "0");
	Check (128, 0, 0, 0, 0, 48);

	/* Amplification saturates rather than wrapping a gamma-table index. */
	Cvar_SetQuick (&gl_cshiftpercent_contents, "150");
	Check (192, 0, 0, 0, 0, 48);
	Cvar_SetQuick (&gl_cshiftpercent_contents, "3e38");
	Check (256, 0, 0, 0, 0, 48);
	Cvar_SetQuick (&gl_cshiftpercent_contents, "nan");
	Check (0, 0, 0, 0, 0, 48);
	Cvar_SetQuick (&gl_cshiftpercent_contents, "100");
	cshift_empty = (cshift_t){{INT_MAX, INT_MIN, 0}, 256};
	V_SetContentsColor (CONTENTS_EMPTY);
	Check (0, 256, 0, 0, 0, 48);
	return 0;
}

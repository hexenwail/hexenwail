/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Built by test_protocol19.py. Exercise the private signon readers with the
 * engine's real types and MSG_* implementation, without a renderer or data. */
#include "cl_parse.c"
#include "cl_hw.c"
#undef net_message /* Undo the HW transport alias for MSG_BeginReading's default buffer. */
#include <assert.h>
#include <setjmp.h>

client_state_t cl;
server_static_t svs;
entity_t cl_static_entities[MAX_STATIC_ENTITIES];
viddef_t vid;
sizebuf_t net_message;

static qmodel_t model;
static byte colors[256];
static entity_t *linked;
static jmp_buf bad_model;
static char diagnostic[256];

void R_AddEfrags (entity_t *ent)
{
	assert(!linked);
	linked = ent;
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(diagnostic, sizeof(diagnostic), fmt, ap);
	va_end(ap);
}

void Host_Error (const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(diagnostic, sizeof(diagnostic), fmt, ap);
	va_end(ap);
	longjmp(bad_model, 1);
}

/* Entity 767 (only on HW packet baselines), model 300, distinct high-bit
 * bytes, origin (1, -4, 8), angles (45, -90, -45), then another command. */
static byte raven[] = {255, 2, 44, 1, 255, 213, 19, 170, 128, 97,
	8, 0, 32, 224, 255, 192, 64, 0, 224, svc_stufftext};
static byte js19[] = {0, 0, 44, 1, 255, 213, 19, 170, 128, 97,
	8, 0, 0, 0, 53, 66, 224, 255, 0, 0, 181, 194, 64, 0, 0, 0, 55, 194, svc_stufftext};

static void start (int js, int numbered)
{
	net_message.data = (js ? js19 : raven) + (numbered ? 0 : 2);
	net_message.cursize = (js ? sizeof(js19) : sizeof(raven)) - (numbered ? 0 : 2);
	MSG_BeginReading();
	cl.num_statics = 0;
	linked = NULL;
	diagnostic[0] = 0;
}

static void aligned (void)
{
	assert(!msg_badread && msg_readcount == net_message.cursize - 1);
	assert(MSG_ReadByte() == svc_stufftext);
}

static void pose (const vec3_t origin, const vec3_t angles, int js)
{
	assert(origin[0] == 1 && origin[1] == -4 && origin[2] == 8);
	assert(angles[0] == (js ? 45.25f : 45));
	assert(angles[1] == (js ? -90.5f : -90));
	assert(angles[2] == (js ? -45.75f : -45));
}

static void statics (int hw, int js)
{
	void (*parse)(void) = hw ? HWCL_ParseStatic : CL_ParseStatic;
	entity_t *ent = &cl_static_entities[0];
	entity_state3_t *b = &ent->baseline;

	start(js, 0);
	b->alpha = 42;
	b->effects = 17;
	parse();
	aligned();
	assert(cl.num_statics == 1 && linked == ent && ent->model == &model);
	assert(b->modelindex == 300 && b->colormap == 213 && ent->colormap == colors);
	assert(b->frame == 255 && ent->frame == 255 && b->skin == 19 && ent->skinnum == 19);
	assert(b->scale == 170 && ent->scale == 170 && b->drawflags == 128 && ent->drawflags == 128);
	assert(b->abslight == 97 && ent->abslight == 97);
	assert(ent->alpha == (hw ? ENTALPHA_DEFAULT : 42) && ent->effects == (hw ? 0 : 17));
	pose(b->origin, b->angles, js);
	pose(ent->origin, ent->angles, js);

	start(js, 0);
	cl.num_statics = MAX_STATIC_ENTITIES;
	parse();
	aligned();
	assert(!linked && cl.num_statics == MAX_STATIC_ENTITIES && strstr(diagnostic, "Too many"));
}

static void invalid_model (int js, int index)
{
	byte record[sizeof(js19)];
	start(js, 0);
	memcpy(record, net_message.data, net_message.cursize);
	record[0] = index;
	record[1] = (unsigned)index >> 8;
	net_message.data = record;
	if (!setjmp(bad_model)) {
		CL_ParseStatic();
		abort();
	}
	assert(msg_readcount == 2 && !msg_badread && cl.num_statics == 1 && !linked);
	assert(cl_static_entities[0].baseline.modelindex == index);
	assert(strstr(diagnostic, "CL_ParseBaseline: bad modelindex"));
	if (cl_protocol == 19)
		assert(strstr(diagnostic, js ? "float angles" : "byte angles"));
	if (!js) {
		MSG_BeginReading();
		cl.num_statics = 0;
		HWCL_ParseStatic();
		aligned();
		assert(!linked && cl.num_statics == 1 && strstr(diagnostic, "bad model index"));
	}
}

static void packet_baselines (void)
{
	hwcl_entity_state_t *state = &hwcl_server_state.baselines[767];
	byte ignored[sizeof(raven)];

	start(0, 1);
	state->weaponframe = 123;
	HWCL_ParseBaseline();
	aligned();
	assert(state->active && !state->weaponframe && state->modelindex == 300);
	assert(state->frame == 255 && state->colormap == 213 && state->skinnum == 19);
	assert(state->scale == 170 && state->drawflags == 128 && state->abslight == 97);
	pose(state->origin, state->angles, 0);

	const int invalid[] = {-1, HWCL_MAX_ENTITIES};
	for (unsigned i = 0; i < sizeof(invalid)/sizeof(*invalid); i++) {
		int n = invalid[i];
		start(0, 1);
		memcpy(ignored, raven, sizeof(raven));
		ignored[0] = n;
		ignored[1] = (unsigned)n >> 8;
		net_message.data = ignored;
		state->active = false;
		HWCL_ParseBaseline();
		aligned();
		assert(!state->active && !hwcl_server_state.baselines[0].active);
	}

	start(0, 1);
	net_message.cursize = 5; /* just through frame; missing bytes stay -1, not 255 */
	HWCL_ParseBaseline();
	assert(msg_badread && msg_readcount == 5 && state->active);
	assert(state->frame == 255 && state->colormap == -1 && state->abslight == -1);
	start(0, 0);
	net_message.cursize -= 2; /* final angle missing */
	HWCL_ParseStatic();
	assert(msg_badread && msg_readcount == 16 && !linked && cl.num_statics == 1);
}

static int sound_calls;
static sfx_t *sound_sfx;
static vec3_t sound_origin;
static float sound_vol, sound_atten;
static sfx_t test_sfx;

void S_StaticSound (sfx_t *sfx, vec3_t origin, float vol, float attenuation)
{
	sound_calls++;
	sound_sfx = sfx;
	memcpy (sound_origin, origin, sizeof (vec3_t));
	sound_vol = vol;
	sound_atten = attenuation;
}

static void packet_begin (byte *data, int len)
{
	net_message.data = data;
	net_message.cursize = len;
	MSG_BeginReading ();
	sound_calls = 0;
	sound_sfx = NULL;
	sound_vol = sound_atten = -1;
}

static void put_short (byte *buf, int *n, unsigned value)
{
	buf[(*n)++] = (byte) value;
	buf[(*n)++] = (byte) (value >> 8);
}

static void parse_static_sound (int hw)
{
	if (hw)
		HWCL_ParseStaticSound ();
	else
		CL_ParseStaticSound ();
}

static void test_static_sound_units (void)
{
	const int volumes[] = {0, 1, 128, 255};
	const int attenuations[] = {0, 32, 64, 255};
	byte buf[16];

	cl.sound_precache[5] = &test_sfx;
	for (int hw = 0; hw <= 1; hw++)
		for (int wide = 0; wide <= (hw ? 0 : 1); wide++) {
			int index_width = (!hw && wide) ? 2 : 1;
			const int widths[] = {2, 2, 2, 1, 1};

			cl_protocol = (!hw && !wide) ? PROTOCOL_RAVEN_111 : PROTOCOL_RAVEN_112;
			for (unsigned v = 0; v < sizeof(volumes) / sizeof(*volumes); v++)
				for (unsigned a = 0; a < sizeof(attenuations) / sizeof(*attenuations); a++) {
					int n = 0;
					put_short (buf, &n, 64);
					put_short (buf, &n, (unsigned short) -128);
					put_short (buf, &n, 192);
					if (index_width == 2)
						put_short (buf, &n, 5);
					else
						buf[n++] = 5;
					buf[n++] = volumes[v];
					buf[n++] = attenuations[a];
					packet_begin (buf, n);
					parse_static_sound (hw);
					assert (!msg_badread && msg_readcount == n && sound_calls == 1);
					assert (sound_sfx == &test_sfx);
					assert (sound_origin[0] == 8 && sound_origin[1] == -16 && sound_origin[2] == 24);
					assert (sound_vol == volumes[v] && sound_atten == attenuations[a]);

					for (int cut = 0; cut < n; cut++) {
						int expected = 0;
						packet_begin (buf, cut);
						parse_static_sound (hw);
						for (unsigned f = 0; f < 6; f++) {
							int width = (f == 3) ? index_width :
								(widths[f < 3 ? f : f - 1]);
							if (expected + width <= cut)
								expected += width;
						}
						assert (msg_badread && msg_readcount == expected);
						if (hw)
							assert (sound_calls == (cut == n));
						else if (cut >= 6 + index_width)
							assert (sound_calls == 1);
					}
				}
		}

	/* H2 accepts index 0 and missing precaches (S_StaticSound ignores null).
	 * HW ignores zero, out-of-range and missing precache entries. */
	cl_protocol = PROTOCOL_RAVEN_112;
	int n = 0;
	put_short (buf, &n, 0); put_short (buf, &n, 0); put_short (buf, &n, 0);
	put_short (buf, &n, 0); buf[n++] = 128; buf[n++] = 64;
	packet_begin (buf, n);
	CL_ParseStaticSound ();
	assert (sound_calls == 1 && sound_sfx == NULL);
	cl.sound_precache[5] = NULL;
	n = 6; buf[n++] = 5; buf[n++] = 128; buf[n++] = 64;
	packet_begin (buf, n);
	HWCL_ParseStaticSound ();
	assert (sound_calls == 0);
	buf[6] = 0;
	packet_begin (buf, n);
	HWCL_ParseStaticSound ();
	assert (sound_calls == 0);
}

int main (void)
{
	const int h2[] = {18, 19, 20, 21, 100};
	const int hw[] = {24, 25, 26, 100};
	vid.colormap = colors;
	cl.worldmodel = cl.model_precache[300] = &model;
	test_static_sound_units ();
	for (unsigned i = 0; i < sizeof(h2)/sizeof(*h2); i++) {
		cl_protocol = h2[i];
		for (int opt = 0; opt <= 1; opt++) {
			int js = opt && cl_protocol == 19;
			svs.js_protocol19 = opt;
			statics(0, js);
			invalid_model(js, -1);
			invalid_model(js, MAX_MODELS);
		}
	}
	/* HW must ignore even an active H2 float-angle selection. */
	cl_protocol = 19;
	svs.js_protocol19 = true;
	for (unsigned i = 0; i < sizeof(hw)/sizeof(*hw); i++) {
		hwcl_protocol = hw[i];
		statics(1, 0);
		packet_baselines();
	}
	puts("PASS H2/HW baseline and static fields, activation, rejection and cursors");
	return 0;
}

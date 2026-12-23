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

static struct {
	int calls, kind, color, radius, counter, x_dir, y_dir, z_dir, count;
	vec3_t origin, size;
} wfx;

void R_ColoredParticleExplosion (vec3_t org, int color, int radius, int counter)
{
	wfx.calls++;
	wfx.kind = 1;
	wfx.color = color;
	wfx.radius = radius;
	wfx.counter = counter;
	memcpy (wfx.origin, org, sizeof (vec3_t));
}

void R_RainEffect (vec3_t org, vec3_t size, int x_dir, int y_dir, int z_dir,
		int color, int count)
{
	wfx.calls++;
	wfx.kind = 2;
	wfx.x_dir = x_dir;
	wfx.y_dir = y_dir;
	wfx.z_dir = z_dir;
	wfx.color = color;
	wfx.count = count;
	memcpy (wfx.origin, org, sizeof (vec3_t));
	memcpy (wfx.size, size, sizeof (vec3_t));
}

static void packet_begin (byte *data, int len)
{
	net_message.data = data;
	net_message.cursize = len;
	MSG_BeginReading ();
	memset (&wfx, 0, sizeof (wfx));
}

static void put_short (byte *buf, int *n, unsigned value)
{
	buf[(*n)++] = (byte) value;
	buf[(*n)++] = (byte) (value >> 8);
}

static void put_float (byte *buf, int *n, float value)
{
	memcpy (buf + *n, &value, sizeof (value));
	*n += sizeof (value);
}

static void put_vec (byte *buf, int *n, int x, int y, int z)
{
	put_short (buf, n, x * 8);
	put_short (buf, n, y * 8);
	put_short (buf, n, z * 8);
}

static int parse_explosion (int hw)
{
	if (hw)
		HWCL_ParseParticleExplosion ();
	else
		CL_ParticleExplosion ();
	return !msg_badread;
}

static int parse_rain (int hw, int js)
{
	cl_protocol = PROTOCOL_RAVEN_112;
	svs.js_protocol19 = js;
	if (hw)
		HWCL_ParseRainEffect ();
	else
		CL_ParseRainEffect ();
	return !msg_badread;
}

static int expected_cursor (int cut, const int *widths, int count)
{
	int pos = 0;

	for (int f = 0; f < count; f++)
		if (pos + widths[f] <= cut)
			pos += widths[f];
	return pos;
}

static void world_fx (void)
{
	byte buf[64];
	int n;

	n = 0;
	put_vec (buf, &n, 8, -16, 24);
	put_short (buf, &n, (unsigned short) -1234);
	put_short (buf, &n, 32767);
	put_short (buf, &n, (unsigned short) -32768);
	for (int hw = 0; hw <= 1; hw++) {
		packet_begin (buf, n);
		assert (parse_explosion (hw) && msg_readcount == n);
		assert (wfx.calls == 1 && wfx.kind == 1);
		assert (wfx.origin[0] == 8 && wfx.origin[1] == -16 && wfx.origin[2] == 24);
		assert (wfx.color == -1234 && wfx.radius == 32767 && wfx.counter == -32768);
		const int widths[] = {2, 2, 2, 2, 2, 2};
		for (int cut = 0; cut < n; cut++) {
			packet_begin (buf, cut);
			assert (!parse_explosion (hw));
			assert (msg_readcount == expected_cursor (cut, widths, 6));
			assert (wfx.calls == (hw ? 0 : 1));
		}
	}

	for (int hw = 0; hw <= 1; hw++)
		for (int js = 0; js <= (hw ? 0 : 1); js++) {
			n = 0;
			put_vec (buf, &n, 8, -16, 24);
			put_vec (buf, &n, 10, -6, 20);
			if (js) {
				put_float (buf, &n, 45.25f);
				put_float (buf, &n, -90.5f);
			} else {
				buf[n++] = 32; buf[n++] = (byte) -64;
			}
			put_short (buf, &n, 0x8001);
			put_short (buf, &n, 0xffff);
			packet_begin (buf, n);
			assert (parse_rain (hw, js) && msg_readcount == n);
			assert (wfx.calls == 1 && wfx.kind == 2 && wfx.z_dir == 0);
			assert (wfx.origin[0] == 8 && wfx.origin[1] == -16 && wfx.origin[2] == 24);
			assert (wfx.size[0] == 10 && wfx.size[1] == -6 && wfx.size[2] == 20);
			assert (wfx.x_dir == (js ? 45 : 45) && wfx.y_dir == -90);
			assert (wfx.color == -32767 && wfx.count == -1);
			const int widths_js[] = {2, 2, 2, 2, 2, 2, 4, 4, 2, 2};
			const int widths_byte[] = {2, 2, 2, 2, 2, 2, 1, 1, 2, 2};
			const int *widths = js ? widths_js : widths_byte;
			for (int cut = 0; cut < n; cut++) {
				packet_begin (buf, cut);
				assert (!parse_rain (hw, js));
				assert (msg_readcount == expected_cursor (cut, widths, 10));
				assert (wfx.calls == (hw ? 0 : 1));
			}
		}
}

int main (void)
{
	const int h2[] = {18, 19, 20, 21, 100};
	const int hw[] = {24, 25, 26, 100};
	vid.colormap = colors;
	cl.worldmodel = cl.model_precache[300] = &model;
	world_fx ();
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

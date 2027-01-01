/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Built by test_protocol19.py. Exercise the private signon readers with the
 * engine's real types and MSG_* implementation, without a renderer or data. */
#define S_StaticSound Record_StaticSound
#include "cl_hw.c"
#undef net_message /* Undo the HW transport alias for MSG_BeginReading's default buffer. */
#include <assert.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>

extern int HWCL_TryNextCommand (int packet_size, const hwcl_command_fields_t *fields, int *command);
static int HWCL_NextServerCommand (int size)
{
	int command;

	Host_Propagate (HWCL_TryNextCommand (size, &hwcl_command_fields, &command));
	return command;
}

extern qmodel_t *player_models[MAX_PLAYER_CLASS];
extern int HWCL_TryPresentation (int service, const byte map[HW_PARTICLE_TYPES]);

#define HW_SVC_NOP 1
#define HW_SVC_SOUND 6
#define HW_SVC_PRINT 8
#define HW_SVC_STOPSOUND 16
#define HW_SVC_PARTICLE 18
#define HW_SVC_SPAWNSTATIC 20
#define HW_SVC_CENTERPRINT 26
#define HW_SVC_SPAWNSTATICSOUND 29
#define HW_SVC_FINALE 31
#define HW_SVC_PLAQUE 51
#define HW_SVC_PARTICLE_EXPLOSION 52
#define HW_SVC_PARTICLE2 59
#define HW_SVC_PARTICLE3 60
#define HW_SVC_PARTICLE4 61
#define HW_SVC_RAINEFFECT 66
#define HW_SVC_INDEXED_PRINT 68
#define HW_SVC_NAME_PRINT 70
#define HW_SVC_SOUND_UPDATE_POS 71
#define HW_SVC_PLAYER_SOUND 73

client_state_t cl;
movevars_t movevars;
server_static_t svs;
entity_t cl_static_entities[MAX_STATIC_ENTITIES];
viddef_t vid;
sizebuf_t net_message;

static qmodel_t model;
static byte colors[64 * 256];
static entity_t *linked;
extern jmp_buf parse_abort;
extern char failure[512];
static char diagnostic[1280];
static char *dump_output;
static int dump_calls, stop_dump;
static int cancel_link;
int con_ormask;
static int print_mask, talk_count, cancel_print;
static char centered[128];

void Record_LocalSound (const char *name)
{
	assert (!strcmp (name, "misc/talk.wav"));
	talk_count++;
}

void SCR_CenterPrint (const char *text)
{
	snprintf (centered, sizeof(centered), "%s", text);
}

void R_AddEfrags (entity_t *ent)
{
	if (cancel_link)
		Host_EndGame ("static link cancelled");
	assert(!linked);
	linked = ent;
}

static int cancel_unlink;
int Host_TryRemoveEfrags (entity_t *ent)
{
	if (cancel_unlink)
		return 3;
	if (linked == ent)
		linked = NULL;
	return 0;
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	print_mask = con_ormask;
	if (dump_output && ++dump_calls == stop_dump)
		Host_EndGame ("dump cancelled");
	if (cancel_print)
		Host_EndGame ("print cancelled");
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(diagnostic, sizeof(diagnostic), fmt, ap);
	va_end(ap);
	if (dump_output)
		q_strlcat (dump_output, diagnostic, 512);
}


/* H2 takes a complete message, not a bare payload. The normal end probe
 * sets msg_badread too: a short payload must instead raise Host_Error.
 * Keep the real cursor (including the command) visible to each assertion. */
static int h2_packet(int command, int len)
{
	static byte packet[128];
	sizebuf_t old = net_message;
	assert(len >= 0 && (size_t)len < sizeof(packet));
	packet[0] = command;
	memcpy(packet + 1, old.data, len);
	net_message.data = packet;
	net_message.maxsize = sizeof(packet);
	net_message.cursize = len + 1;
	int failed = setjmp(parse_abort);
	if (!failed) CL_ParseServerMessage();
	else q_strlcpy(diagnostic, failure, sizeof(diagnostic));
	net_message = old;
	if (!failed) assert(msg_badread && msg_readcount == len + 1);
	else if (msg_badread) assert(strstr(diagnostic, "Bad server message"));
	return !failed;
}

static void packet_dump (void)
{
	byte payload[] = {127, 'A', 0x80, '~'};
	char output[512] = {0};
	sizebuf_t saved = net_message;
	net_message.data = payload;
	dump_output = output;
	int saved_shownet = cl_shownet.integer;
	cl_shownet.integer = 2;
	assert (h2_packet (svc_nop, 0));
	assert (!strcmp (output, "------------------\n  0:svc_nop\n  0:END OF MESSAGE\n"));
	double saved_time = realtime;
	cl_shownet.integer = 1;
	realtime = 0;
	assert (h2_packet (svc_nop, 0));
	output[0] = 0;
	realtime = 1.125;
	assert (h2_packet (svc_nop, 0));
	assert (!strncmp (output, "Time: 1.12 Pck: 1 ", strlen ("Time: 1.12 Pck: 1 ")));
	output[0] = 0;
	realtime = DBL_MAX;
	assert (h2_packet (svc_nop, 0));
	char clock_text[512];
	snprintf (clock_text, sizeof(clock_text), "Time: %.2f Pck: 1 ", DBL_MAX);
	assert (!memcmp (output, clock_text, 127) && !strncmp (output + 127, "Ent: ", 5));
	realtime = saved_time;
	cl_shownet.integer = saved_shownet;
	output[0] = 0;
	assert (!h2_packet (svc_nop, sizeof(payload)));
	assert (!strcmp (output,
		"Illegible server message: 127 (0x7f) at offset 1\n"
		"  previous message: svc_nop (1) at offset 0, 1 bytes\n"
		"  packet is 5 bytes; showing 0..4\n"
		"      0  01>7f 41 80 7e"
		"                                 " "  ..A.~\n"));
	output[0] = 0;
	dump_calls = 0;
	stop_dump = 6;
	assert (!h2_packet (svc_nop, sizeof(payload)));
	assert (dump_calls == 6 && strstr (output, "      0  01") && !strstr (output, ">7f"));
	dump_output = NULL;
	stop_dump = 0;
	net_message = saved;
}

static int cancel_damage, damage_calls, damage_armor, damage_blood;
static vec3_t damage_from;

void V_ParseDamage (void)
{
	damage_calls++;
	damage_armor = MSG_ReadByte ();
	damage_blood = MSG_ReadByte ();
	for (int i = 0; i < 3; ++i)
		damage_from[i] = MSG_ReadCoord ();
	if (cancel_damage)
		Host_EndGame ("damage feedback cancelled");
}

static void aligned(void);
static void parse_static(int hw)
{
	if (hw) { assert(!HWCL_TryPresentation (HW_SVC_SPAWNSTATIC, hw_to_h2_particle_map)); aligned(); }
	else assert(h2_packet(svc_spawnstatic, net_message.cursize - 1));
}
/* Entity 767 (only on HW packet baselines), model 300, distinct high-bit
 * bytes, origin (1, -4, 8), angles (45, -90, -45), then another command. */
static byte raven[] = {255, 2, 44, 1, 255, 213, 19, 170, 128, 97,
	8, 0, 32, 224, 255, 192, 64, 0, 224, svc_stufftext};
static byte js19[] = {0, 0, 44, 1, 255, 213, 19, 170, 128, 97,
	8, 0, 0, 0, 53, 66, 224, 255, 0, 0, 181, 194, 64, 0, 0, 0, 55, 194, svc_stufftext};

static void start_static (int js)
{
	net_message.data = (js ? js19 : raven) + 2;
	net_message.cursize = (js ? sizeof(js19) : sizeof(raven)) - 2;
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
	entity_t *ent = &cl_static_entities[0];
	entity_state3_t *b = &ent->baseline;

	start_static (js);
	b->alpha = 42;
	b->effects = 17;
	parse_static(hw);
	assert(cl.num_statics == 1 && linked == ent && ent->model == &model);
	assert(b->modelindex == 300 && b->colormap == 213 && ent->colormap == colors);
	if (hw) assert(ent->sourcecolormap == colors);
	assert(b->frame == 255 && ent->frame == 255 && b->skin == 19 && ent->skinnum == 19);
	assert(b->scale == 170 && ent->scale == 170 && b->drawflags == 128 && ent->drawflags == 128);
	assert(b->abslight == 97 && ent->abslight == 97);
	assert(ent->alpha == (hw ? ENTALPHA_DEFAULT : 42) && ent->effects == (hw ? 0 : 17));
	pose(b->origin, b->angles, js);
	pose(ent->origin, ent->angles, js);

	start_static (js);
	cl.num_statics = MAX_STATIC_ENTITIES;
	parse_static(hw);
	assert(!linked && cl.num_statics == MAX_STATIC_ENTITIES && strstr(diagnostic, "Too many"));

	if (!hw) return;
	start_static (0);
	cl.worldmodel = NULL;
	parse_static(1);
	assert(!linked && cl.num_statics == 1 && ent->model == &model);
	cl.worldmodel = &model;
	start_static (0);
	cl.model_precache[300] = NULL;
	parse_static(1);
	assert(!linked && cl.num_statics == 1 && !ent->model && ent->frame == 255);
	cl.model_precache[300] = &model;

	start_static (0);
	cancel_link = 1;
	assert(HWCL_TryPresentation (HW_SVC_SPAWNSTATIC, hw_to_h2_particle_map) == 3);
	cancel_link = 0;
	assert(!linked && cl.num_statics == 1 && ent->model == &model);
	aligned();
}

static void invalid_model (int js, int index)
{
	byte record[sizeof(js19)];
	start_static (js);
	memcpy(record, net_message.data, net_message.cursize);
	record[0] = index;
	record[1] = (unsigned)index >> 8;
	net_message.data = record;
	assert(!h2_packet(svc_spawnstatic, net_message.cursize - 1));
	assert(msg_readcount == 3 && !msg_badread && cl.num_statics == 1 && !linked);
	assert(cl_static_entities[0].baseline.modelindex == index);
	const char *hint = cl_protocol != 19 ? "" : js
		? "\njsHexen2 protocol 19 requires float angles. Omit -jsprotocol19 for Raven."
		: "\nRaven protocol 19 requires byte angles. For jsHexen2 float angles, restart with -jsprotocol19.";
	char expected[192];
	snprintf (expected, sizeof(expected), "CL_ParseBaseline: bad modelindex %d%s", index, hint);
	assert (!strcmp (diagnostic, expected));
	if (!js) {
		MSG_BeginReading();
		cl.num_statics = 0;
		assert(!HWCL_TryPresentation (HW_SVC_SPAWNSTATIC, hw_to_h2_particle_map));
		aligned();
		assert(!linked && cl.num_statics == 1 && strstr(diagnostic, "bad model index"));
	}
}

static void packet_begin (byte *data, int len);

static void packet_baselines (void)
{
	hwcl_entity_state_t *state = &hwcl_server_state.baselines[767];
	byte wire[1 + sizeof(raven)] = {22};
	memcpy (wire + 1, raven, sizeof(raven));
	wire[sizeof(wire) - 1] = HW_SVC_SERVERDATA;
	packet_begin (wire, sizeof(wire));
	state->weaponframe = 123;
	assert (HWCL_NextServerCommand (sizeof(wire)) == HW_SVC_SERVERDATA);
	assert (!msg_badread && msg_readcount == sizeof(wire));
	assert(state->active && !state->weaponframe && state->modelindex == 300);
	assert(state->frame == 255 && state->colormap == 213 && state->skinnum == 19);
	assert(state->scale == 170 && state->drawflags == 128 && state->abslight == 97);
	pose(state->origin, state->angles, 0);

	const int invalid[] = {-1, HWCL_MAX_ENTITIES};
	for (unsigned i = 0; i < sizeof(invalid)/sizeof(*invalid); i++) {
		int n = invalid[i];
		wire[1] = n;
		wire[2] = (unsigned)n >> 8;
		packet_begin (wire, sizeof(wire));
		state->active = false;
		assert (HWCL_NextServerCommand (sizeof(wire)) == HW_SVC_SERVERDATA);
		assert (!msg_badread && msg_readcount == sizeof(wire));
		assert(!state->active && !hwcl_server_state.baselines[0].active);
	}

	memcpy (wire + 1, raven, sizeof(raven));
	packet_begin (wire, 6); /* through frame; missing bytes stay -1, not 255 */
	assert (HWCL_NextServerCommand (6) == -1);
	assert (msg_badread && msg_readcount == 6 && state->active);
	assert(state->frame == 255 && state->colormap == -1 && state->abslight == -1);
	start_static (0);
	net_message.cursize -= 2; /* final angle missing */
	assert(!HWCL_TryPresentation (HW_SVC_SPAWNSTATIC, hw_to_h2_particle_map));
	assert(msg_badread && msg_readcount == 16 && !linked && cl.num_statics == 1);
}

static int sound_calls;
static sfx_t *sound_sfx;
static vec3_t sound_origin;
static float sound_vol, sound_atten;
static sfx_t test_sfx;
static int cancel_static_sound;

void S_StaticSound (sfx_t *sfx, vec3_t origin, float vol, float attenuation)
{
	if (cancel_static_sound)
		Host_EndGame ("static sound cancelled");
	sound_calls++;
	sound_sfx = sfx;
	memcpy (sound_origin, origin, sizeof (vec3_t));
	sound_vol = vol;
	sound_atten = attenuation;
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

static struct {
	int calls, kind, color, count;
	vec3_t a, b, c;
	ptype_t effect;
	float radius;
} fx;

static int cancel_particle;

void R_RunParticleEffect (vec3_t org, vec3_t dir, int color, int count)
{
	if (cancel_particle)
		Host_EndGame ("particle cancelled");
	fx.calls++; fx.kind = 1; fx.color = color; fx.count = count;
	memcpy (fx.a, org, sizeof (vec3_t)); memcpy (fx.b, dir, sizeof (vec3_t));
}

void R_RunParticleEffect2 (vec3_t org, vec3_t dmin, vec3_t dmax, int color, ptype_t effect, int count)
{
	fx.calls++; fx.kind = 2; fx.color = color; fx.count = count; fx.effect = effect;
	memcpy (fx.a, org, sizeof (vec3_t)); memcpy (fx.b, dmin, sizeof (vec3_t));
	memcpy (fx.c, dmax, sizeof (vec3_t));
}

void R_RunParticleEffect3 (vec3_t org, vec3_t box, int color, ptype_t effect, int count)
{
	fx.calls++; fx.kind = 3; fx.color = color; fx.count = count; fx.effect = effect;
	memcpy (fx.a, org, sizeof (vec3_t)); memcpy (fx.b, box, sizeof (vec3_t));
}

void R_RunParticleEffect4 (vec3_t org, float radius, int color, ptype_t effect, int count)
{
	fx.calls++; fx.kind = 4; fx.color = color; fx.count = count; fx.effect = effect;
	fx.radius = radius; memcpy (fx.a, org, sizeof (vec3_t));
}

static const char *plaque_message;
static const char *host_strings[] = {"first", "middle", "last"};
int host_string_count = 3;

const char *Host_GetString (int idx)
{
	assert(idx >= 0 && idx < host_string_count);
	return host_strings[idx];
}

void SCR_SetPlaqueMessage (const char *msg)
{
	plaque_message = msg;
}

static void packet_begin (byte *data, int len)
{
	net_message.data = data;
	net_message.cursize = len;
	MSG_BeginReading ();
	sound_calls = 0;
	sound_sfx = NULL;
	sound_vol = sound_atten = -1;
	memset (&wfx, 0, sizeof (wfx));
	memset (&fx, 0, sizeof (fx));
}

static void put_short (byte *buf, int *n, unsigned value)
{
	buf[(*n)++] = (byte) value;
	buf[(*n)++] = (byte) (value >> 8);
}

/* Real mixer channel selection, start, update and stop without a device. */
extern qboolean sound_started;
static dma_t output = {.speed = 44100, .channels = 2};
sfxcache_t *S_LoadSound (sfx_t *s)
{
	static sfxcache_t sample;
	assert (s == &test_sfx);
	sample.length = 512;
	return &sample;
}

static void test_hw_sound_channel (void)
{
	byte buf[16];
	vec3_t moved = {10, 20, 30};
	channel_t *ch = &snd_channels[NUM_AMBIENTS];
	shm = &output;
	sound_started = true;
	for (int flags = 0; flags < 4; flags++)
	for (int ent = 1; ent < HWCL_MAX_ENTITIES; ent += HWCL_MAX_ENTITIES - 2)
	for (int chan = 0; chan <= 7; chan += 7)
	{
		int n = 0;
		put_short (buf, &n, (flags << 14) | (ent << 3) | chan);
		if (flags & 2) buf[n++] = 128;
		if (flags & 1) buf[n++] = 16;
		buf[n++] = 5;
		for (int i = 1; i <= 3; i++) put_short (buf, &n, 8*i);
		buf[n] = svc_stufftext;
		memset (snd_channels, 0, sizeof(snd_channels));
		cl.sound_precache[5] = NULL;
		packet_begin (buf, n);
		assert (!HWCL_TryPresentation (HW_SVC_SOUND, hw_to_h2_particle_map));
		assert (!ch->sfx && msg_readcount == n);
		cl.sound_precache[5] = &test_sfx;
		for (int cut = 0; cut < n; cut++)
		{
			packet_begin (buf, cut);
			assert (!HWCL_TryPresentation (HW_SVC_SOUND, hw_to_h2_particle_map));
			assert (msg_badread && !ch->sfx && msg_readcount <= cut);
		}
		packet_begin (buf, n + 1);
		assert (!HWCL_TryPresentation (HW_SVC_SOUND, hw_to_h2_particle_map));
		assert (!msg_badread && msg_readcount == n && MSG_ReadByte () == svc_stufftext);
		assert (ch->sfx == &test_sfx && ch->end == 512 && ch->origin[2] == 3);
		assert (ch->master_vol == ((flags & 2) ? 128 : 255));
		assert (ch->dist_mult == ((flags & 1) ? 0.0005f : 0.001f));
		n = 0;
		put_short (buf, &n, (ent << 3) | chan);
		for (int i = 1; i <= 3; i++) put_short (buf, &n, 80*i);
		buf[n] = svc_stufftext;
		for (int cut = 0; cut < n; cut++)
		{
			packet_begin (buf, cut);
			assert (!HWCL_TryPresentation (HW_SVC_SOUND_UPDATE_POS, hw_to_h2_particle_map));
			assert (msg_badread && ch->origin[2] == 3);
		}
		packet_begin (buf, n + 1);
		assert (!HWCL_TryPresentation (HW_SVC_SOUND_UPDATE_POS, hw_to_h2_particle_map));
		assert (!msg_badread && MSG_ReadByte () == svc_stufftext);
		assert (!memcmp (ch->origin, moved, sizeof(moved)));
		packet_begin (buf, n);
		assert (!HWCL_TryPresentation (HW_SVC_STOPSOUND, hw_to_h2_particle_map));
		assert (!msg_badread && msg_readcount == 2);
		assert (!ch->sfx && !ch->end);
	}

	/* sv_multicast_hw BOTH (BSP entity 300, channel 3), after svc_sound. */
	{
		byte packet[] = {0x63, 0xc9, 0, 128, 2, 13, 0, 235, 255, 41, 0};
		cl.sound_precache[2] = &test_sfx;
		packet_begin (packet, sizeof(packet));
		assert (!HWCL_TryPresentation (HW_SVC_SOUND, hw_to_h2_particle_map));
		assert (ch->sfx && ch->entnum == 300 && ch->entchannel == 3);
		S_UpdateSoundPos (300, 3, moved);
		assert (!memcmp (ch->origin, moved, sizeof(moved)));
		S_StopSound (300, 3);
		assert (!ch->sfx);
		cl.sound_precache[2] = NULL;
	}

	/* svc_player_sound is sent without playerinfo for an unseen player.
	 * Keep the next opcode aligned even for rejected slots and samples. */
	const int last = HWCL_MAX_CLIENTS - 1;
	const int sample = MAX_SOUNDS - 1;
	const struct { int slot, index, audible; } cases[] = {
		{0, 0, 0}, {0, -1, 0}, {0, MAX_SOUNDS, 0}, {0, 42, 0},
		{HWCL_MAX_CLIENTS, sample, 0}, {255, sample, 0},
		{0, sample, 1}, {last, sample, 1},
	};
	cl.maxclients = HWCL_MAX_CLIENTS;
	cl.sound_precache[0] = cl.sound_precache[sample] = &test_sfx;
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		int n = 0;
		buf[n++] = cases[i].slot;
		put_short (buf, &n, -12);
		put_short (buf, &n, 20);
		put_short (buf, &n, 33);
		put_short (buf, &n, cases[i].index);
		buf[n] = svc_stufftext;
		memset (snd_channels, 0, sizeof(snd_channels));
		for (int cut = 0; cut < n; cut++)
		{
			packet_begin (buf, cut);
			assert (!HWCL_TryPresentation (HW_SVC_PLAYER_SOUND, hw_to_h2_particle_map));
			assert (msg_badread && msg_readcount <= cut && !ch->sfx);
		}
		packet_begin (buf, n + 1);
		assert (!HWCL_TryPresentation (HW_SVC_PLAYER_SOUND, hw_to_h2_particle_map));
		assert (!msg_badread && msg_readcount == n && MSG_ReadByte () == svc_stufftext);
		assert (!!ch->sfx == cases[i].audible);
		if (!cases[i].audible) continue;
		assert (ch->sfx == &test_sfx && ch->entnum == cases[i].slot + 1 && ch->entchannel == 2);
		assert (ch->origin[0] == -1.5f && ch->origin[1] == 2.5f && ch->origin[2] == 4.125f);
		assert (ch->master_vol == 255 && ch->dist_mult == 0.001f);
		S_StopSound (ch->entnum, 2);
	}
	cl.sound_precache[0] = cl.sound_precache[sample] = NULL;
	cl.maxclients = 0;
}

static int parse_static_sound (int hw)
{
	if (!hw) return h2_packet(svc_spawnstaticsound, net_message.cursize);
	assert (!HWCL_TryPresentation (HW_SVC_SPAWNSTATICSOUND, hw_to_h2_particle_map));
	return !msg_badread;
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
					assert (parse_static_sound (hw));
					assert (msg_readcount == n + !hw && sound_calls == 1);
					assert (sound_sfx == &test_sfx);
					assert (sound_origin[0] == 8 && sound_origin[1] == -16 && sound_origin[2] == 24);
					assert (sound_vol == volumes[v] && sound_atten == attenuations[a]);

					for (int cut = 0; cut < n; cut++) {
						int expected = 0;
						packet_begin (buf, cut);
						assert (!parse_static_sound (hw));
						for (unsigned f = 0; f < 6; f++) {
							int width = (f == 3) ? index_width :
								(widths[f < 3 ? f : f - 1]);
							if (expected + width <= cut)
								expected += width;
						}
						assert (msg_badread && msg_readcount == expected + !hw);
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
	assert (parse_static_sound (0));
	assert (sound_calls == 1 && sound_sfx == NULL);
	cl.sound_precache[5] = NULL;
	n = 6; buf[n++] = 5; buf[n++] = 128; buf[n++] = 64;
	packet_begin (buf, n);
	assert (!HWCL_TryPresentation (HW_SVC_SPAWNSTATICSOUND, hw_to_h2_particle_map));
	assert (sound_calls == 0);
	buf[6] = 0;
	packet_begin (buf, n);
	assert (!HWCL_TryPresentation (HW_SVC_SPAWNSTATICSOUND, hw_to_h2_particle_map));
	assert (sound_calls == 0);

	/* Recovery must leave the following command for the caller. */
	cl.sound_precache[5] = &test_sfx;
	buf[6] = 5;
	buf[n] = HW_SVC_NOP;
	packet_begin (buf, n + 1);
	cancel_static_sound = 1;
	assert (HWCL_TryPresentation (HW_SVC_SPAWNSTATICSOUND, hw_to_h2_particle_map) == 3);
	cancel_static_sound = 0;
	assert (!msg_badread && msg_readcount == n && MSG_ReadByte () == HW_SVC_NOP);
	cl.sound_precache[5] = NULL;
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
	if (!hw) return h2_packet(svc_particle_explosion, net_message.cursize);
	assert (!HWCL_TryPresentation (HW_SVC_PARTICLE_EXPLOSION, hw_to_h2_particle_map));
	return !msg_badread;
}

static int parse_rain (int hw, int js)
{
	cl_protocol = PROTOCOL_RAVEN_112;
	svs.js_protocol19 = js;
	if (!hw) return h2_packet(svc_raineffect, net_message.cursize);
	assert (!HWCL_TryPresentation (HW_SVC_RAINEFFECT, hw_to_h2_particle_map));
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

static void put_coords (byte *buf, int *n)
{
	put_short (buf, n, 64);
	put_short (buf, n, (unsigned short) -128);
	put_short (buf, n, 192);
}

static int parse_particle (int hw, int variant)
{
	static const int commands[] = {0, svc_particle, svc_particle2, svc_particle3, svc_particle4};
	static const int hw_commands[] = {0, HW_SVC_PARTICLE, HW_SVC_PARTICLE2, HW_SVC_PARTICLE3, HW_SVC_PARTICLE4};
	if (!hw) return h2_packet(commands[variant], net_message.cursize);
	assert (!HWCL_TryPresentation (hw_commands[variant], hw_to_h2_particle_map));
	return !msg_badread;
}

static void particle_types (int variant, byte *buf, int len)
{
	byte saved = buf[len - 1];
	for (int effect = 0; effect <= 255; ++effect) {
		buf[len - 1] = effect;
		/* Only HW translates the effect byte, even for unknown types. */
		for (int hw = 0; hw <= 1; hw++) {
			packet_begin (buf, len);
			assert (parse_particle (hw, variant) && msg_readcount == len + !hw);
			assert (fx.calls == 1 && fx.kind == variant);
			assert (fx.effect == (hw ? HW_H2ParticleMap (effect) : (ptype_t) effect));
			if (hw && effect > 28)
				assert (fx.effect == pt_static);
		}
	}
	buf[len - 1] = saved;
}

static void particle_truncation (int variant, byte *buf, int len,
		const int *widths, int count)
{
	for (int hw = 0; hw <= 1; hw++)
		for (int cut = 0; cut < len; cut++) {
			int expected = 0;

			packet_begin (buf, cut);
			assert (!parse_particle (hw, variant));
			for (int f = 0; f < count; f++)
				if (expected + widths[f] <= cut)
					expected += widths[f];
			assert (msg_badread && msg_readcount == expected + !hw);
			assert (fx.calls == (hw ? 0 : 1));
		}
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
		assert (parse_explosion (hw) && msg_readcount == n + !hw);
		assert (wfx.calls == 1 && wfx.kind == 1);
		assert (wfx.origin[0] == 8 && wfx.origin[1] == -16 && wfx.origin[2] == 24);
		assert (wfx.color == -1234 && wfx.radius == 32767 && wfx.counter == -32768);
		const int widths[] = {2, 2, 2, 2, 2, 2};
		for (int cut = 0; cut < n; cut++) {
			packet_begin (buf, cut);
			assert (!parse_explosion (hw));
			assert (msg_readcount == expected_cursor (cut, widths, 6) + !hw);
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
			assert (parse_rain (hw, js) && msg_readcount == n + !hw);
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
				assert (msg_readcount == expected_cursor (cut, widths, 10) + !hw);
				assert (wfx.calls == (hw ? 0 : 1));
			}
		}
}

static void particles (void)
{
	byte buf[64];
	int n;

	/* Variant 1: count 255 expands to 1024; signed directions scale by 1/16. */
	n = 0; put_coords (buf, &n);
	buf[n++] = (byte) -16; buf[n++] = 0; buf[n++] = 16;
	buf[n++] = 255; buf[n++] = 7;
	for (int hw = 0; hw <= 1; hw++) {
		packet_begin (buf, n);
		assert (parse_particle (hw, 1));
		assert (msg_readcount == n + !hw && fx.calls == 1 && fx.kind == 1);
		assert (fx.a[0] == 8 && fx.a[1] == -16 && fx.a[2] == 24);
		assert (fx.b[0] == -1 && fx.b[1] == 0 && fx.b[2] == 1);
		assert (fx.color == 7 && fx.count == 1024);
	}
	/* A renderer abort must return through Rust to the HW packet loop,
	 * without consuming the next service or reporting a short read. */
	buf[n] = HW_SVC_NOP;
	packet_begin (buf, n + 1);
	cancel_particle = 1;
	assert (HWCL_TryPresentation (HW_SVC_PARTICLE, hw_to_h2_particle_map) == 3);
	cancel_particle = 0;
	assert (!msg_badread && msg_readcount == n && MSG_ReadByte () == HW_SVC_NOP);
	const int v1[] = {2, 2, 2, 1, 1, 1, 1, 1};
	particle_truncation (1, buf, n, v1, sizeof(v1) / sizeof(*v1));

	/* Variant 2: bounds are floats; effect 28 differs between the protocols. */
	n = 0; put_coords (buf, &n);
	put_float (buf, &n, 1.5f); put_float (buf, &n, -2.25f); put_float (buf, &n, 0.125f);
	put_float (buf, &n, 4.5f); put_float (buf, &n, 6.75f); put_float (buf, &n, -8.125f);
	put_short (buf, &n, 0x1234); buf[n++] = 17; buf[n++] = 28;
	for (int hw = 0; hw <= 1; hw++) {
		packet_begin (buf, n);
		assert (parse_particle (hw, 2));
		assert (msg_readcount == n + !hw && fx.calls == 1 && fx.kind == 2);
		assert (fx.a[0] == 8 && fx.a[1] == -16 && fx.a[2] == 24);
		assert (fx.b[0] == 1.5f && fx.b[1] == -2.25f && fx.b[2] == 0.125f);
		assert (fx.c[0] == 4.5f && fx.c[1] == 6.75f && fx.c[2] == -8.125f);
		assert (fx.color == 0x1234 && fx.count == 17);
		assert (fx.effect == (hw ? pt_bluestep : pt_redfire));
	}
	particle_types (2, buf, n);
	const int v2[] = {2, 2, 2, 4, 4, 4, 4, 4, 4, 2, 1, 1};
	particle_truncation (2, buf, n, v2, sizeof(v2) / sizeof(*v2));

	/* Variant 3: byte-sized box dimensions. */
	n = 0; put_coords (buf, &n);
	buf[n++] = 32; buf[n++] = 64; buf[n++] = 128;
	put_short (buf, &n, (unsigned short) -123); buf[n++] = 9; buf[n++] = 28;
	for (int hw = 0; hw <= 1; hw++) {
		packet_begin (buf, n);
		assert (parse_particle (hw, 3));
		assert (msg_readcount == n + !hw && fx.calls == 1 && fx.kind == 3);
		assert (fx.b[0] == 32 && fx.b[1] == 64 && fx.b[2] == 128);
		assert (fx.color == -123 && fx.count == 9);
		assert (fx.effect == (hw ? pt_bluestep : pt_redfire));
	}
	const int v3[] = {2, 2, 2, 1, 1, 1, 2, 1, 1};
	particle_truncation (3, buf, n, v3, sizeof(v3) / sizeof(*v3));
	particle_types (3, buf, n);

	/* Variant 4: byte radius. */
	n = 0; put_coords (buf, &n);
	buf[n++] = 64; put_short (buf, &n, 321); buf[n++] = 33; buf[n++] = 28;
	for (int hw = 0; hw <= 1; hw++) {
		packet_begin (buf, n);
		assert (parse_particle (hw, 4));
		assert (msg_readcount == n + !hw && fx.calls == 1 && fx.kind == 4);
		assert (fx.radius == 64 && fx.color == 321 && fx.count == 33);
		assert (fx.effect == (hw ? pt_bluestep : pt_redfire));
	}
	const int v4[] = {2, 2, 2, 1, 2, 1, 1};
	particle_truncation (4, buf, n, v4, sizeof(v4) / sizeof(*v4));
	particle_types (4, buf, n);
}


static void check_plaque (int index, const char *expected)
{
	byte packet[3] = {(byte) index, (byte) ((unsigned) index >> 8), 0x5a};

	packet_begin (packet, sizeof(packet));
	plaque_message = "stale";
	assert (!HWCL_TryPresentation (HW_SVC_PLAQUE, hw_to_h2_particle_map));
	assert (!strcmp (plaque_message, expected));
	assert (!msg_badread && msg_readcount == 2 && MSG_ReadByte () == 0x5a);
	plaque_message = "stale";
	assert (h2_packet(svc_plaque, 2) && !strcmp(plaque_message, expected));
}

static void plaques (void)
{
	const int invalid[] = {-1, 0, 4, 32767, -32768};

	check_plaque (1, "first");
	check_plaque (3, "last");
	for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); i++)
		check_plaque (invalid[i], "");

	byte truncated[1] = {(byte) 1};
	packet_begin (truncated, sizeof(truncated));
	plaque_message = "stale";
	assert (!HWCL_TryPresentation (HW_SVC_PLAQUE, hw_to_h2_particle_map));
	assert (!strcmp (plaque_message, "") && msg_badread && msg_readcount == 0);
	plaque_message = "stale";
	assert (!h2_packet(svc_plaque, 1) && !strcmp(plaque_message, "") && msg_readcount == 1);
}

static void hw_skipped_presentation (void)
{
	/* Wire widths from HexenWorld shared/protocol.h. Three recognized
	 * notifications have no payload; unknown services must not be claimed. */
	static const byte widths[256] = {
		[7] = 4, [30] = 9, [32] = 1, [36] = 3, [39] = 2, [44] = 1, [65] = 5,
		[69] = 3, [72] = 4, [75] = 4, [76] = 2, [77] = 2, [78] = 2,
		[79] = 2, [80] = 2, [81] = 2, [82] = 2, [83] = 1
	};
	for (int service = 0; service < 256; service++) {
		int n = widths[service];
		int handled = n != 0 || service == 27 || service == 28 || service == 33;
		/* Other batched services have their own stateful packet tests. */
		switch (service) {
		case 1: case 3: case 5: case 9: case 10: case 12: case 14: case 22: case 34: case 35:
		case HW_SVC_DOWNLOAD:
		case 23: case 54: case 55: case 62: case 63: case 64:
		case 37: case 38: case 40: case 42: case 43: case 45: case 46: case 47: case 48: case 49: case 50:
		case 53: case 56: case 57: case 58: case 67: case 74:
		case 6: case 8: case 16: case 18: case 19: case 20: case 26: case 29: case 31:
		case 51: case 52: case 59: case 60: case 61: case 66: case 68: case 70: case 71: case 73:
			continue;
		}
		byte wire[12] = {service, 31, 0xff, 0x80, 0x42, 0, 1, 2, 3, 4};
		wire[n + 1] = HW_SVC_SERVERDATA;
		wire[n + 2] = 42;
		packet_begin (wire, n + 3);
		int expected = handled ? HW_SVC_SERVERDATA : -1;
		switch (service) {
		case HW_SVC_DISCONNECT: case HW_SVC_SERVERDATA:
			expected = service;
		}
		assert (HWCL_NextServerCommand (n + 3) == expected);
		if (service == 255) {
			int command;
			assert (!strcmp (diagnostic, "HexenWorld server message 255 awaits state adapter.\n"));
			cancel_print = 1;
			packet_begin (wire, n + 3);
			assert (HWCL_TryNextCommand (n + 3, &hwcl_command_fields, &command) == 3 && command == -1);
			cancel_print = 0;
			assert (!msg_badread && msg_readcount == 1);
		}
		assert (!msg_badread && msg_readcount == (handled ? n + 2 : 1));
		assert (MSG_ReadByte () == (handled ? 42 : HW_SVC_SERVERDATA));
		for (int cut = 0; cut < n; cut++) {
			packet_begin (wire, cut + 1);
			assert (HWCL_NextServerCommand (cut + 1) == -1);
			/* Time and PIV are atomic four-byte reads. Ping ends with a short;
			 * other records still read trailing bytes after an incomplete short. */
			int consumed = (service == 7 || service == 39 || service == 72) ? 0 : (service == 36 && cut == 2 ? 1 : cut);
			assert (msg_badread && msg_readcount == consumed + 1);
		}
	}
	/* End and turn stop silently on a short read, before another opcode. */
	for (int turn = 0; turn <= 1; ++turn) {
		byte effect[19] = {turn ? 62 : 55, 255};
		int n = turn ? 18 : 2;
		effect[n] = HW_SVC_SERVERDATA;
		for (int cut = 1; cut < n; ++cut) {
			packet_begin (effect, cut);
			diagnostic[0] = 0;
			assert (HWCL_NextServerCommand (cut) == -1 && msg_badread && !diagnostic[0]);
		}
		packet_begin (effect, n + 1);
		assert (HWCL_NextServerCommand (n + 1) == HW_SVC_SERVERDATA);
		assert (!msg_badread && msg_readcount == n + 1);
	}
	/* Each update consumes its wire tail even without a matching live slot. */
	static const byte updates[][3] = {
		{49, 0, 5}, {44, 1, 6}, {52, 0, 6}, {52, 128, 12}, {54, 0, 11}, {54, 1, 12}
	};
	for (size_t i = 0; i < sizeof(updates)/sizeof(updates[0]); ++i) {
		byte update[13] = {63, 255, updates[i][0], updates[i][1]};
		int n = updates[i][2];
		update[n] = HW_SVC_SERVERDATA;
		diagnostic[0] = 0;
		for (int cut = 1; cut < n; ++cut) {
			packet_begin (update, cut);
			assert (HWCL_NextServerCommand (cut) == -1 && msg_badread && !diagnostic[0]);
		}
		packet_begin (update, n + 1);
		assert (HWCL_NextServerCommand (n + 1) == HW_SVC_SERVERDATA && !msg_badread && !diagnostic[0]);
	}
	byte ignored[] = {63, 1, 16, HW_SVC_SERVERDATA};
	packet_begin (ignored, sizeof(ignored));
	assert (HWCL_NextServerCommand (sizeof(ignored)) == HW_SVC_SERVERDATA);
	assert (!strcmp (diagnostic, "HexenWorld: update_effect type 16 carries no payload, ignored\n"));
	diagnostic[0] = 0;
	packet_begin (ignored, sizeof(ignored));
	assert (HWCL_NextServerCommand (sizeof(ignored)) == HW_SVC_SERVERDATA && !diagnostic[0]);
	ignored[2] = 200;
	packet_begin (ignored, sizeof(ignored));
	cancel_print = 1;
	int next;
	assert (HWCL_TryNextCommand (sizeof(ignored), &hwcl_command_fields, &next) == 3);
	assert (next == -1 && MSG_ReadByte () == HW_SVC_SERVERDATA && !msg_badread);
	cancel_print = 0;
	byte volley[18] = {64, 53, [14] = 255, 0, 255, HW_SVC_SERVERDATA};
	diagnostic[0] = 0;
	for (int cut = 1; cut < 17; ++cut) {
		packet_begin (volley, cut);
		assert (HWCL_NextServerCommand (cut) == -1 && msg_badread && !diagnostic[0]);
	}
	packet_begin (volley, sizeof(volley));
	assert (HWCL_NextServerCommand (sizeof(volley)) == HW_SVC_SERVERDATA && !msg_badread);
	/* Type 16 was already reported as an update, not as a volley. */
	byte unknown[] = {64, 16, HW_SVC_SERVERDATA};
	for (int repeat = 0; repeat < 2; ++repeat) {
		diagnostic[0] = 0;
		packet_begin (unknown, sizeof(unknown));
		assert (HWCL_NextServerCommand (sizeof(unknown)) == -1 && !msg_badread);
		assert (MSG_ReadByte () == HW_SVC_SERVERDATA);
		if (!repeat)
			assert (strstr (diagnostic, "multieffect type 16"));
		else
			assert (!diagnostic[0]);
	}
	unknown[1] = 200;
	packet_begin (unknown, sizeof(unknown));
	cancel_print = 1;
	assert (HWCL_TryNextCommand (sizeof(unknown), &hwcl_command_fields, &next) == 3);
	assert (next == -1 && MSG_ReadByte () == HW_SVC_SERVERDATA && !msg_badread);
	cancel_print = 0;
	/* Shared spike, counted HW gunshot, pre-world grenade and both beam layouts. */
	byte tents[] = {23, 0, 0,0,0,0,0,0, 23, 2, 3, 0,0,0,0,0,0,
		23, 33, 0,0,0,0,0,0, 23, 81, 1,0, 0,0,0,0,0,0,
		23, 45, 1,0, 0, 1,0,0,0,0,0, 2,0,0,0,0,0, HW_SVC_SERVERDATA};
	packet_begin (tents, sizeof(tents));
	assert (HWCL_NextServerCommand (sizeof(tents)) == HW_SVC_SERVERDATA);
	assert (!msg_badread && msg_readcount == sizeof(tents));
	packet_begin (tents, sizeof(tents) - 2);
	assert (HWCL_NextServerCommand (sizeof(tents) - 2) == -1 && msg_badread);
	tents[1] = 255;
	packet_begin (tents, sizeof(tents));
	assert (HWCL_NextServerCommand (sizeof(tents)) == -1 && msg_readcount == 2 && !msg_badread);
	packet_begin (tents, sizeof(tents));
	cancel_print = 1;
	assert (HWCL_TryNextCommand (sizeof(tents), &hwcl_command_fields, &next) == 3);
	assert (next == -1 && msg_readcount == 2);
	cancel_print = 0;
	byte start[] = {54, 255, 5, 0, 0, 0, 0, 0, 0, HW_SVC_SERVERDATA};
	for (int cut = 1; cut < 9; ++cut) {
		diagnostic[0] = 0;
		packet_begin (start, cut);
		assert (HWCL_NextServerCommand (cut) == -1 && msg_badread && !diagnostic[0]);
		assert (msg_readcount == (cut < 3 ? cut : 3));
	}
	packet_begin (start, sizeof(start));
	assert (HWCL_NextServerCommand (sizeof(start)) == HW_SVC_SERVERDATA && !msg_badread);
	assert (strstr (diagnostic, "start_effect type 5 consumed but not drawn"));
	start[2] = 200;
	for (int repeat = 0; repeat < 2; ++repeat) {
		diagnostic[0] = 0;
		packet_begin (start, sizeof(start));
		assert (HWCL_NextServerCommand (sizeof(start)) == -1 && msg_readcount == 3 && !msg_badread);
		if (!repeat) assert (strstr (diagnostic, "no payload layout for start_effect type 200"));
		else assert (!diagnostic[0]);
	}
	start[2] = 201;
	packet_begin (start, sizeof(start));
	cancel_print = 1;
	assert (HWCL_TryNextCommand (sizeof(start), &hwcl_command_fields, &next) == 3);
	assert (next == -1 && msg_readcount == 3 && !msg_badread);
	cancel_print = 0;
	/* Two MIDI strings, one empty and one longer than MAX_QPATH. */
	byte names[MAX_QPATH + 8];
	memset (names, 'x', sizeof(names));
	names[0] = names[2] = 65;
	names[1] = names[sizeof(names) - 2] = 0;
	names[sizeof(names) - 1] = HW_SVC_SERVERDATA;
	packet_begin (names, sizeof(names));
	assert (HWCL_NextServerCommand (sizeof(names)) == HW_SVC_SERVERDATA);
	assert (!msg_badread && msg_readcount == sizeof(names));
}

static void scoreboard_updates (void)
{
	static scoreboard_t scores[2];
	byte wire[4 + 4 + 6]; /* frags, ping, enter time */
	cl.maxclients = 2;
	cl.scores = scores;
	for (int slot = 0; slot <= 2; slot++) {
		int n = 0;
		wire[n++] = slot;
		put_short (wire, &n, -32768 + slot);
		wire[n] = svc_nop;
		packet_begin (wire, n + 1);
		assert (h2_packet (svc_updatefrags, n) == (slot < 2));
		assert (msg_readcount == (slot < 2 ? n + 1 : 2));
		if (slot < 2) {
			assert (scores[slot].frags == -32768 + slot);
			scores[slot].frags = 0;
		}
		/* HW consumes both records even for an out-of-range player.
		 * A ping between them must not disturb the next slot or time. */
		n = 0;
		wire[n++] = 14;
		wire[n++] = slot;
		put_short (wire, &n, -32768 + slot);
		wire[n++] = 36;
		wire[n++] = slot;
		put_short (wire, &n, 37);
		wire[n++] = 37;
		wire[n++] = slot;
		put_float (wire, &n, 13.25f + slot);
		packet_begin (wire, n);
		assert (HWCL_NextServerCommand (n) == -1);
		assert (!msg_badread && msg_readcount == n);
		if (slot < 2) assert (scores[slot].frags == -32768 + slot);
	}
	assert (scores[0].frags == -32768 && scores[1].frags == -32767);
	assert (scores[0].entertime == 13.25f && scores[1].entertime == 14.25f);
	assert (!scores[0].playerclass && !scores[1].playerclass);

	/* HW writes the reader's sentinel on a short value, not stale data. */
	wire[0] = 14;
	wire[1] = 1;
	packet_begin (wire, 3);
	assert (HWCL_NextServerCommand (3) == -1);
	assert (msg_badread && msg_readcount == 2 && scores[1].frags == -1);
	wire[0] = 37;
	packet_begin (wire, 5);
	assert (HWCL_NextServerCommand (5) == -1);
	assert (msg_badread && msg_readcount == 2 && scores[1].entertime == 0);

	cl.scores = NULL;
	wire[0] = 14;
	wire[9] = 1;
	packet_begin (wire, sizeof(wire));
	assert (HWCL_NextServerCommand (sizeof(wire)) == -1);
	assert (!msg_badread && msg_readcount == sizeof(wire));
	/* The absence of a scoreboard must not suppress HUD updates. */
	byte mixed[] = {3, 1, 255, 14, 1, 3, 0, 37, 1, 0, 0, 0, 0,
			38, 2, 0xfe, 0xff, 0xff, 0xff, HW_SVC_SERVERDATA};
	packet_begin (mixed, sizeof(mixed));
	assert (HWCL_NextServerCommand (sizeof(mixed)) == HW_SVC_SERVERDATA);
	assert (hwcl_server_state.stats[1] == 255 && hwcl_server_state.stats[2] == -2);
	assert (!msg_badread && msg_readcount == sizeof(mixed));
	cl.maxclients = 0;
}

static void display_messages (void)
{
	byte center[] = {'a', '\n', 'b', 0, svc_nop};
	byte chat[] = {3, '%', 's', 0, svc_nop};
	byte indexed[] = {0, 3, 0, svc_nop};
	byte name[] = {3, 1, svc_nop};
	static scoreboard_t scores[2];

	int intermission = cl.intermission;
	const int screen[] = {HW_SVC_CENTERPRINT, HW_SVC_FINALE};
	for (size_t i = 0; i < sizeof(screen) / sizeof(screen[0]); ++i) {
		centered[0] = 0;
		packet_begin (center, sizeof(center));
		assert (!HWCL_TryPresentation (screen[i], hw_to_h2_particle_map));
		assert (!strcmp (centered, "a\nb") && MSG_ReadByte () == svc_nop);
		assert (!msg_badread && !talk_count);
		assert (cl.intermission == intermission);
	}
	packet_begin (center, sizeof(center));
	centered[0] = 0;
	assert (h2_packet (svc_centerprint, 4) && !strcmp (centered, "a\nb"));

	packet_begin (chat, sizeof(chat));
	assert (!HWCL_TryPresentation (HW_SVC_PRINT, hw_to_h2_particle_map));
	assert (!strcmp (diagnostic, "%s") && print_mask == 256 && !con_ormask);
	assert (talk_count == 1 && MSG_ReadByte () == svc_nop);
	packet_begin (indexed, sizeof(indexed));
	assert (!HWCL_TryPresentation (HW_SVC_INDEXED_PRINT, hw_to_h2_particle_map));
	assert (!strcmp (diagnostic, "last") && !print_mask && MSG_ReadByte () == svc_nop);
	indexed[1] = 4;
	packet_begin (indexed, sizeof(indexed));
	assert (!HWCL_TryPresentation (HW_SVC_INDEXED_PRINT, hw_to_h2_particle_map));
	assert (!strcmp (diagnostic, "last") && MSG_ReadByte () == svc_nop);

	cl.maxclients = 2;
	cl.scores = NULL;
	packet_begin (name, sizeof(name));
	assert (!HWCL_TryPresentation (HW_SVC_NAME_PRINT, hw_to_h2_particle_map) && talk_count == 1);
	cl.scores = scores;
	strcpy (scores[1].name, "ranger");
	packet_begin (name, sizeof(name));
	assert (!HWCL_TryPresentation (HW_SVC_NAME_PRINT, hw_to_h2_particle_map));
	assert (!strcmp (diagnostic, "ranger") && talk_count == 2 && MSG_ReadByte () == svc_nop);
	name[1] = 2;
	packet_begin (name, sizeof(name));
	assert (!HWCL_TryPresentation (HW_SVC_NAME_PRINT, hw_to_h2_particle_map) && talk_count == 2);
	cl.scores = NULL;
	cl.maxclients = 0;

	packet_begin (chat, 3);
	assert (!HWCL_TryPresentation (HW_SVC_PRINT, hw_to_h2_particle_map) && msg_badread && talk_count == 2);
	packet_begin (chat, sizeof(chat));
	cancel_print = 1;
	assert (HWCL_TryPresentation (HW_SVC_PRINT, hw_to_h2_particle_map) == 3);
	cancel_print = 0;
	assert (!con_ormask && talk_count == 3 && MSG_ReadByte () == svc_nop);
}

static int hud_order, cancel_hud;

void Sbar_Changed (void)
{
	hud_order = 1;
	if (cancel_hud == 1)
		Host_EndGame ("HUD refresh cancelled");
}

void SB_InvChanged (void)
{
	hud_order = hud_order * 10 + 2;
	if (cancel_hud == 2)
		Host_EndGame ("Inventory refresh cancelled");
}

/* A map change can interrupt a choked move. Neither its held input nor
 * the two backup commands may reach the next server's first packet. */
static void hw_prediction_reset (void)
{
	const vec3_t angles = {0, 90, 0};
	hwcl_usercmd_t cmd;
	byte fresh[HWCL_MOVE_BYTES], packet[HWCL_MOVE_BYTES];
	HWCL_ResetPrediction (false);
	int length = HWCL_PrepareMovePacket (&hwcl_pred, &hwcl_cmd_history,
			0, 0, true, angles, 100, 0, 0, 0, 32, 0.02, &cmd, fresh);
	assert (length > 0);
	for (int spectator = 1; spectator >= 0; --spectator) {
		assert (HWCL_PrepareMovePacket (&hwcl_pred, &hwcl_cmd_history,
				1, 42, true, angles, -200, 40, 0, 1, 64, 0.04, &cmd, packet) > 0);
		HWCL_PredDelivery (&hwcl_pred, 19, &cmd, false, &hwcl_cmd_history);
		hwcl_result.valid = hwcl_pred.have_ack = true;
		hwcl_teleport_until = 99;
		hwcl_local.hasted = 2;
		hwcl_local.dead = true;

		HWCL_ResetPrediction (spectator);
		assert (!hwcl_pred.have_ack && !hwcl_pred.choked && !hwcl_result.valid);
		assert (!hwcl_teleport_until && !hwcl_local.dead && hwcl_local.hasted == 1);
		assert (hwcl_local.spectator == spectator && hwcl_local.movetype == MOVETYPE_WALK);
		assert (HWCL_PrepareMovePacket (&hwcl_pred, &hwcl_cmd_history,
				0, 0, true, angles, 100, 0, 0, 0, 32, 0.02, &cmd, packet) == length);
		assert (!memcmp (packet, fresh, length));
	}
	HWCL_ResetPrediction (false);
}

static void hw_inventory (void)
{
	/* Bit 6 carries no weapon byte. Bracket shared runs with HW-only
	 * flags and a puzzle string, then yield at the following command. */
	byte buf[64] = {58, 0x7f, 0xc1, 0x04, 0, 0xff, 0x03, 0x0f, 0x38};
	int n = 9, command;
	put_short (buf, &n, -13);
	buf[n++] = 17; /* blue mana */
	buf[n++] = 3;  /* torch */
	buf[n++] = 4;  /* invincibility */
	buf[n++] = 7;  /* artifact active */
	buf[n++] = 201; /* artifact low */
	buf[n++] = 5;   /* movetype */
	buf[n++] = 33;  /* camera */
	put_float (buf, &n, 1.5f);
	buf[n++] = 77;  /* inventory */
	buf[n++] = 192; /* rings active */
	buf[n++] = 9;  /* rings low */
	buf[n++] = 11; /* amulet */
	buf[n++] = 12; /* regeneration */
	buf[n++] = 'x';
	buf[n++] = 0;
	put_short (buf, &n, 320);
	buf[n++] = 88;
	put_float (buf, &n, 1024.0f);
	buf[n] = HW_SVC_SERVERDATA;
	cl.v.weapon = 42;
	cl.ex_inventory->item_cnt[0] = 99;
	packet_begin (buf, n + 1);
	realtime = 42.5;
	hwcl_teleport_until = 0;
	hud_order = 0;
	assert (HWCL_NextServerCommand (n + 1) == HW_SVC_SERVERDATA);
	assert (hud_order == 12 && hwcl_teleport_until == 44.5);
	assert (!msg_badread && msg_readcount == n + 1);
	assert (cl.v.health == -13 && cl.v.weapon == 42 && cl.v.bluemana == 17);
	assert (cl.v.cnt_torch == 3 && cl.v.cnt_invincibility == 4);
	assert (cl.ex_inventory->item_cnt[0] == 99 && cl.v.artifact_active == 7);
	assert (cl.v.artifact_low == 201 && cl.v.cameramode == 33 && cl.v.inventory == 77);
	assert (cl.v.movetype == 5 && hwcl_local.movetype == 5);
	assert (cl.v.hasted == 1.5f && hwcl_local.hasted == 1.5f && cl.v.rings_active == 192);
	assert (cl.v.rings_low == 9 && cl.v.armor_amulet == 11 && cl.v.ring_regeneration == 12);
	assert (cl.v.max_health == 320 && cl.v.max_mana == 88 && cl.v.flags == 1024);
	packet_begin (buf, n - 1);
	assert (HWCL_NextServerCommand (n - 1) == -1);
	assert (msg_badread);
	/* An empty update must not copy unrelated view state into prediction. */
	cl.v.movetype = 0;
	cl.v.hasted = 0;
	buf[1] = 0;
	packet_begin (buf, 2);
	realtime += 1;
	assert (HWCL_NextServerCommand (2) == -1);
	assert (hwcl_teleport_until == 44.5);
	assert (!msg_badread && msg_readcount == 2);
	assert (hwcl_local.movetype == 5 && hwcl_local.hasted == 1.5f);

	/* A reliable packet clears first. Its bit-only inventory renews the
	 * deadline without consuming the next service or changing movement. */
	HWCL_PredPacket (&hwcl_teleport_until, false);
	assert (hwcl_teleport_until == 44.5);
	HWCL_PredPacket (&hwcl_teleport_until, true);
	assert (hwcl_teleport_until == 0);
	buf[1] = 1;
	buf[2] = 1 << 6;
	buf[3] = HW_SVC_SERVERDATA;
	packet_begin (buf, 4);
	assert (HWCL_NextServerCommand (4) == HW_SVC_SERVERDATA);
	assert (hwcl_teleport_until == 45.5 && msg_readcount == 4 && !msg_badread);
	assert (hwcl_local.movetype == 5 && hwcl_local.hasted == 1.5f);
	HWCL_PredPacket (&hwcl_teleport_until, true);
	buf[1] = 0;
	packet_begin (buf, 2);
	assert (HWCL_NextServerCommand (2) == -1 && hwcl_teleport_until == 0);

	/* A failed status-bar callback must not enter the inventory callback. */
	buf[2] = svc_nop;
	packet_begin (buf, 3);
	hud_order = 0;
	cancel_hud = 1;
	assert (HWCL_TryNextCommand (3, &hwcl_command_fields, &command) == 3 && command == -1);
	cancel_hud = 0;
	assert (hud_order == 1 && !msg_badread && MSG_ReadByte () == svc_nop);

	/* The second callback can fail after prediction has been updated. */
	buf[1] = 1;
	buf[2] = 1 << 6;
	buf[3] = svc_nop;
	packet_begin (buf, 4);
	hud_order = 0;
	cancel_hud = 2;
	assert (HWCL_TryNextCommand (4, &hwcl_command_fields, &command) == 3 && command == -1);
	cancel_hud = 0;
	assert (hud_order == 12 && hwcl_teleport_until == realtime + 2.0);
	assert (!msg_badread && MSG_ReadByte () == svc_nop);
	hwcl_teleport_until = 0;
}

static void lightstyles (void)
{
	byte wire[MAX_STYLESTRING + 17] = {12};
	byte *record = wire + 1;
	for (int hw = 0; hw <= 1; hw++)
	{
		for (int i = 0; i < MAX_LIGHTSTYLES; i++)
		{
			lightstyle_t *style = &cl_lightstyle[i];
			record[0] = i;
			memcpy (record + 1, "2azz", 5);
			record[6] = hw ? HW_SVC_SERVERDATA : svc_nop;
			memset (style, 0, sizeof(*style));
			if (hw) {
				packet_begin (wire, 8);
				assert (HWCL_NextServerCommand (8) == HW_SVC_SERVERDATA);
				assert (!msg_badread && msg_readcount == 8);
			} else {
				packet_begin (record, 7);
				assert (h2_packet (svc_lightstyle, 6));
			}
			assert (style->length == 4 && !strcmp (style->map, "2azz"));
			assert (style->average == 'q' && style->peak == 'z');
		}

		/* Discard excess frames, not the following command. */
		record[0] = 255;
		memset (record + 1, 'm', MAX_STYLESTRING - 1);
		memset (record + MAX_STYLESTRING, 'z', 8);
		record[MAX_STYLESTRING + 8] = 0;
		record[MAX_STYLESTRING + 9] = hw ? HW_SVC_SERVERDATA : svc_nop;
		if (hw) {
			packet_begin (wire, MAX_STYLESTRING + 11);
			assert (HWCL_NextServerCommand (MAX_STYLESTRING + 11) == HW_SVC_SERVERDATA);
			assert (!msg_badread && msg_readcount == MAX_STYLESTRING + 11);
		} else {
			packet_begin (record, MAX_STYLESTRING + 10);
			assert (h2_packet (svc_lightstyle, MAX_STYLESTRING + 9));
		}
		assert (cl_lightstyle[255].length == MAX_STYLESTRING - 1);
		assert (!cl_lightstyle[255].map[MAX_STYLESTRING - 1]);
		assert (cl_lightstyle[255].average == 'm' && cl_lightstyle[255].peak == 'm');
	}
	packet_begin (wire, 1);
	assert (HWCL_NextServerCommand (1) == -1 && msg_badread && msg_readcount == 1);
	assert (cl_lightstyle[255].length == MAX_STYLESTRING - 1);
	packet_begin (wire, 2);
	assert (HWCL_NextServerCommand (2) == -1 && msg_badread && msg_readcount == 2);
	assert (!cl_lightstyle[255].length && cl_lightstyle[255].peak == 'l');

	/* Successive reads reuse MSG scratch, not the previous style's map. */
	byte batch[] = {12, 0, 'a', 'b', 0, HW_SVC_NOP, 12, 255, 'z', 0, HW_SVC_SERVERDATA, 42};
	packet_begin (batch, sizeof(batch));
	assert (HWCL_NextServerCommand (sizeof(batch)) == HW_SVC_SERVERDATA);
	assert (!strcmp (cl_lightstyle[0].map, "ab") && !strcmp (cl_lightstyle[255].map, "z"));
	assert (MSG_ReadByte () == 42 && !msg_badread);
}

static void damage_messages (void)
{
	byte wire[] = {svc_damage, 128, 255, 64, 0, 128, 255, 192, 0, HW_SVC_SERVERDATA};
	for (int hw = 0; hw <= 1; ++hw) {
		damage_calls = 0;
		if (hw) {
			packet_begin (wire, sizeof(wire));
			assert (HWCL_NextServerCommand (sizeof(wire)) == HW_SVC_SERVERDATA && !msg_badread);
		} else {
			packet_begin (wire + 1, 8);
			assert (h2_packet (svc_damage, 8));
		}
		assert (damage_calls == 1 && damage_armor == 128 && damage_blood == 255);
		assert (damage_from[0] == 8 && damage_from[1] == -16 && damage_from[2] == 24);
	}
	int command;
	packet_begin (wire, sizeof(wire));
	cancel_damage = 1;
	assert (HWCL_TryNextCommand (sizeof(wire), &hwcl_command_fields, &command) == 3 && command == -1);
	cancel_damage = 0;
	assert (MSG_ReadByte () == HW_SVC_SERVERDATA && !msg_badread);
}

static void hw_score_packets (void)
{
	static scoreboard_t scores[3];
	byte buf[] = {14, 1, 0xfe, 0xff, 14, 2, 1, 0, 36, 1, 90, 0,
		37, 255, 0, 0, 0, 0, 37, 1, 0, 0, 0x20, 0x40, HW_SVC_SERVERDATA};
	packet_begin (buf, sizeof(buf));
	cl.scores = scores;
	cl.maxclients = 2;
	assert (HWCL_NextServerCommand (sizeof(buf)) == HW_SVC_SERVERDATA && !msg_badread);
	cl.scores = NULL;
	cl.maxclients = 0;
	assert (scores[1].frags == -2 && scores[1].entertime == 2.5f);
	assert (!scores[0].frags && !scores[2].frags);
}

static void lightstyle_packet (void)
{
	byte buf[] = {12, 255, '2', 'a', 'z', 0, 12, 0, 0, HW_SVC_SERVERDATA};
	lightstyle_t *last = &cl_lightstyle[255];
	packet_begin (buf, sizeof(buf));
	assert (HWCL_NextServerCommand (sizeof(buf)) == HW_SVC_SERVERDATA && !msg_badread);
	assert (last->length == 3 && !strcmp (last->map, "2az"));
	assert (last->average == 'm' && last->peak == 'z');
	assert (!cl_lightstyle[0].length && cl_lightstyle[0].average == 'l' &&
		cl_lightstyle[0].peak == 'l');
	packet_begin (buf, 1);
	assert (HWCL_NextServerCommand (1) == -1 && msg_badread && msg_readcount == 1);
	assert (!strcmp (last->map, "2az"));
	packet_begin (buf, 4);
	assert (HWCL_NextServerCommand (4) == -1);
	assert (msg_badread && msg_readcount == 4 && !strcmp (last->map, "2a"));
}

static void hw_viewmodel_packets (void)
{
	byte wire[] = {53, 231, 56, 64, 56, 128, 57, 64, 53};
	hwcl_entity_state_t players[HWCL_MAX_CLIENTS] = {{.drawflags = 13}};
	packet_begin (wire, sizeof(wire));
	for (int n = 2; n <= 8; n += 2) {
		assert (HWCL_NextServerCommand (n) == -1 && msg_readcount == n);
		HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, hwcl_view_drawflags);
		assert (cl.viewent.colorshade == 231 && !msg_badread);
		if (n == 4) {
			assert (cl.viewent.drawflags == (13 | 64));
			players[0].drawflags = 8;
		}
		if (n == 6) assert (cl.viewent.drawflags == (8 | 64 | 128));
		if (n == 8) assert (cl.viewent.drawflags == (8 | 128));
	}
	assert (HWCL_NextServerCommand (sizeof(wire)) == -1 && msg_badread && msg_readcount == 9);
	hwcl_view_drawflags = 0;
}

static void hw_hud (void)
{
	int *stats = hwcl_server_state.stats;
	extern int view_latches;
	extern vec3_t latched_angles;
	hwcl_view_drawflags = 0x104;
	hwcl_server_state.viewentity = 1;
	/* A pitch-only HW kick must retire the other axes of an H2 sample
	 * even when the pitch itself is unchanged. */
	byte punch[] = {SU_PUNCH1 | SU_PUNCH2 | SU_PUNCH3, 0, 254, 6, 248};
	cl.time = 9;
	packet_begin (punch, sizeof(punch));
	assert (h2_packet (svc_clientdata, sizeof(punch)));
	assert (cl.punchtime == 9 && cl.punchangle[0] == -2);
	assert (cl.punchangle[1] == 6 && cl.punchangle[2] == -8);

	int latches = view_latches;
	cl.viewentity = 7;
	cl.viewent.drawflags = 0x20;
	byte records[] = {3, MAX_CL_STATS - 1, 255, 38, MAX_CL_STATS, 1, 2, 3, 4, 44, 7,
			  38, 0, 254, 255, 255, 255, 34};
	byte kick[] = {35};
	byte buf[] = {56, 0x81, 57, 4, 10, 32, 192, 224, 53, 0xd3, 5, 0xfe, 0xff, HW_SVC_SERVERDATA, 42};
	packet_begin (records, sizeof(records));
	cl.time = 10;
	assert (HWCL_NextServerCommand (sizeof(records)) == -1);
	assert (hwcl_server_state.settings.chokecount == 7 && msg_readcount == sizeof(records) && !msg_badread);
	assert (stats[MAX_CL_STATS - 1] == 255 && stats[0] == -2);
	assert (cl.punchangle[0] == -2 && !cl.punchangle[1] && !cl.punchangle[2]);
	assert (cl.punchtime == 10 && v_punchangles[1][0] == -2);
	assert (v_punchangles[1][1] == 6 && v_punchangles[1][2] == -8);
	cl.time = 11;
	packet_begin (kick, sizeof(kick));
	assert (HWCL_NextServerCommand (sizeof(kick)) == -1);
	cl.time = 12;
	packet_begin (kick, sizeof(kick));
	assert (HWCL_NextServerCommand (sizeof(kick)) == -1);
	assert (cl.punchangle[0] == -4 && cl.punchtime == 11);
	assert (v_punchangles[0][0] == -4 && v_punchangles[1][0] == -2);
	assert (msg_readcount == sizeof(kick) && !msg_badread && view_latches == latches);
	assert (hwcl_server_state.viewentity == 1 && hwcl_view_drawflags == 0x104);
	packet_begin (buf, sizeof(buf));
	assert (HWCL_NextServerCommand (sizeof(buf)) == HW_SVC_SERVERDATA);
	assert (hwcl_view_drawflags == 0x181 && cl.viewent.drawflags == 0x20);
	assert (cl.viewangles[0] == 45 && cl.viewangles[1] == -90 && cl.viewangles[2] == -45);
	assert (!memcmp (latched_angles, cl.viewangles, sizeof(vec3_t)));
	assert (cl.viewent.colorshade == 0xd3);
	assert (hwcl_server_state.viewentity == -2 && cl.viewentity == 7 && view_latches == latches + 1);
	assert (MSG_ReadByte () == 42 && !msg_badread);
	byte small[] = {34, HW_SVC_SERVERDATA, 42};
	for (int i = 13; i <= 14; i++) {
		cl.time = i;
		packet_begin (small, sizeof(small));
		assert (HWCL_NextServerCommand (sizeof(small)) == HW_SVC_SERVERDATA);
		assert (MSG_ReadByte () == 42 && !msg_badread);
	}
	assert (cl.punchangle[PITCH] == -2 && cl.punchtime == 13);
	assert (v_punchangles[1][PITCH] == -4 && v_punchangles[0][PITCH] == -2);
	assert (view_latches == latches + 1 && hwcl_server_state.viewentity == -2 && hwcl_view_drawflags == 0x181);
	for (int cut = 0; cut < 3; cut++) {
		packet_begin (buf + 4, cut + 1);
		assert (HWCL_NextServerCommand (cut + 1) == -1);
		assert (msg_badread && msg_readcount == cut + 1 && view_latches == latches + 2 + cut);
		assert (!memcmp (latched_angles, cl.viewangles, sizeof(vec3_t)));
	}
	packet_begin (buf + 10, 2);
	assert (HWCL_NextServerCommand (2) == -1);
	assert (msg_badread && msg_readcount == 1 && hwcl_server_state.viewentity == -1 && cl.viewentity == 7);
	packet_begin (buf + 8, 1);
	assert (HWCL_NextServerCommand (1) == -1);
	assert (msg_badread && cl.viewent.colorshade == 255);
	packet_begin (buf, 1);
	assert (HWCL_NextServerCommand (1) == -1);
	assert (msg_badread && hwcl_view_drawflags == -1);
	packet_begin (buf + 2, 1);
	assert (HWCL_NextServerCommand (1) == -1);
	assert (msg_badread && !hwcl_view_drawflags && cl.viewent.drawflags == 0x20);
	byte invalid[] = {3, 255, 99};
	packet_begin (invalid, sizeof(invalid));
	assert (HWCL_NextServerCommand (sizeof(invalid)) == -1);
	assert (!msg_badread && msg_readcount == sizeof(invalid));
	byte truncated[] = {38, 1, 3, MAX_CL_STATS - 1, 7};
	packet_begin (truncated, sizeof(truncated));
	assert (HWCL_NextServerCommand (sizeof(truncated)) == -1);
	assert (msg_badread && stats[1] == -1 && stats[MAX_CL_STATS - 1] == 255 && msg_readcount == 2);
	memset (&hwcl_server_state, 0, sizeof(hwcl_server_state));
}

/* The standalone replay links the checked parser, not host_vm.inc. */
void Host_Propagate (int status)
{
	assert (status == 0);
}

static void userinfo (int slot, const char *info)
{
	byte wire[1024] = {40, slot, 1, 2, 3, 4};
	int n = 6 + strlen(info) + 1;
	assert (n < sizeof(wire));
	memcpy (wire + 6, info, n - 6);
	wire[n] = HW_SVC_SERVERDATA;
	packet_begin (wire, n + 1);
	assert (HWCL_NextServerCommand (n + 1) == HW_SVC_SERVERDATA);
	assert (!msg_badread && msg_readcount == n + 1);
}

static void appearance (const char *skin, int playerclass, int top, int bottom)
{
	char info[256];
	snprintf (info, sizeof(info), "playerclass\\%d\\topcolor\\%d\\bottomcolor\\%d\\skin\\%s",
			playerclass, top, bottom, skin);
	userinfo (0, info);
}

static void reliable_commands (void)
{
	static const byte expected[] = "\004new\0\004say \"two  words\"\0\004spawn 1 2";
	byte data[sizeof(expected) + 1];
	sizebuf_t *message = &hwcl_netchan.message;
	SZ_Init (message, data, sizeof(expected));
	data[sizeof(expected)] = 0xa5;
	MSG_WriteStringCmd (message, "new");
	hwcl_state = hwcl_disconnected;
	assert (!HWCL_ForwardCommand ("kill"));
	HWCL_SetPlayerName ("offline");
	HWCL_SetColors (0x32);
	hwcl_state = hwcl_connecting;
	assert (!HWCL_ForwardCommand ("kill"));
	HWCL_SetPlayerName ("pending");
	HWCL_SetPlayerClass (5);
	HWCL_SetColors (0x32);
	assert (message->cursize == 5);
	hwcl_state = hwcl_connected;
	assert (HWCL_ForwardCommand ("say \"two  words\""));
	MSG_WriteStringCmd (message, "spawn ");
	SZ_Print (message, "1 2");
	assert (!message->overflowed && message->cursize == sizeof(expected));
	assert (!memcmp (data, expected, sizeof(expected)) && data[sizeof(expected)] == 0xa5);

	/* Only the opcode fits. The text reservation restarts the buffer;
	 * the netchan uses the overflow flag to reject this payload. */
	message->allowoverflow = true;
	message->cursize--;
	MSG_WriteStringCmd (message, "new");
	assert (message->overflowed && message->cursize == 4 && !memcmp (data, "new", 4));
	assert (data[sizeof(expected)] == 0xa5);
	hwcl_state = hwcl_disconnected;
	memset (message, 0, sizeof(*message));
}

static int sent_connect, cancel_connect;
static hwcl_connect_info_t connect_values = {"first", "", 0, 1, 0};
static int info_reads, connect_length;
static char connect_wire[512];

static hwcl_connect_info_t connect_info (void)
{
	info_reads++;
	return connect_values;
}

static void send_connect (int length, char *data)
{
	assert (!diagnostic[0]);
	if (cancel_connect) Host_EndGame ("send cancelled");
	assert (length > 0 && (size_t)length < sizeof(connect_wire) && !memchr (data, 0, length));
	memcpy (connect_wire, data, length);
	connect_wire[length] = 0;
	connect_length = length;
	sent_connect++;
}

static const char *server_address (void)
{
	return "127.0.0.1:26950";
}

static const char *full_server_address (void)
{
	return "123456789012345678901234567890123456789012345678901234567890123";
}

static int poll_handshake (hwcl_handshake_t *state, double now, int start)
{
	extern char retry_notice[112];
	info_reads = sent_connect = 0;
	failure[0] = diagnostic[0] = retry_notice[0] = 0;
	int result = HWCL_TryHandshake (state, now, start, connect_info, send_connect, server_address);
	assert (info_reads == sent_connect);
	if (result) {
		assert (result == 1 && !sent_connect && !diagnostic[0] && !retry_notice[0]);
		assert (!strcmp (failure, "No HexenWorld response after 15 seconds; check server address, port and firewall"));
		return -1;
	}
	assert (!failure[0]);
	if (!sent_connect) {
		assert (!diagnostic[0] && !retry_notice[0]);
		return 0;
	}
	assert (sent_connect == 1);
	assert (!strcmp (diagnostic, "Connecting to HexenWorld server 127.0.0.1:26950...\n"));
	char expected[112] = {0};
	if (!start) snprintf (expected, sizeof(expected), "Connecting to 127.0.0.1:26950... (retry %d)", state->attempts - 1);
	assert (!strcmp (retry_notice, expected));
	return state->attempts;
}

static void hw_handshake_deadlines (void)
{
	hwcl_handshake_t state = {0};
	assert (poll_handshake (&state, 100, true) == 1);
	assert (strstr (connect_wire, "\\name\\first\\"));
	connect_values.name = "second";
	assert (poll_handshake (&state, 105, false) == 0);
	assert (poll_handshake (&state, 105.25, false) == 2);
	assert (strstr (connect_wire, "\\name\\second\\"));
	assert (poll_handshake (&state, 110.25, false) == 0);
	assert (poll_handshake (&state, 110.5, false) == 3);
	assert (poll_handshake (&state, 115, false) == 0);
	assert (poll_handshake (&state, 115.25, false) == -1);

	/* A delayed poll can retry at exactly 15 seconds, never after. */
	assert (poll_handshake (&state, 200, true) == 1);
	assert (poll_handshake (&state, 215, false) == 2);
	assert (poll_handshake (&state, 215, false) == 0);
	assert (poll_handshake (&state, 221, false) == -1);
	assert (poll_handshake (&state, 221, true) == 1);
	assert (poll_handshake (&state, 226, false) == 0);

	extern const char *cancel_loading_status;
	diagnostic[0] = 0;
	cancel_connect = 1;
	assert (HWCL_TryHandshake (&state, 300, true, connect_info, send_connect, server_address) == 3);
	assert (!diagnostic[0] && !sent_connect);
	cancel_connect = 0;
	cancel_print = 1;
	assert (HWCL_TryHandshake (&state, 301, true, connect_info, send_connect, server_address) == 3);
	assert (!diagnostic[0] && sent_connect == 1);
	cancel_print = 0;
	cancel_loading_status = "Connecting to 127.0.0.1:26950...";
	assert (HWCL_TryHandshake (&state, 302, true, connect_info, send_connect, server_address) == 3);
	diagnostic[0] = 0;
	cancel_loading_status = "Connecting to 127.0.0.1:26950... (retry 1)";
	assert (HWCL_TryHandshake (&state, 308, false, connect_info, send_connect, server_address) == 3);
	cancel_loading_status = NULL;
	assert (poll_handshake (&state, 309, false) == 0);

	extern char retry_notice[112];
	char expected[112];
	assert (!HWCL_TryHandshake (&state, 320, true, connect_info, send_connect, full_server_address));
	snprintf (expected, sizeof(expected), "Connecting to HexenWorld server %s...\n", full_server_address ());
	assert (!strcmp (diagnostic, expected));
	diagnostic[0] = 0;
	assert (!HWCL_TryHandshake (&state, 326, false, connect_info, send_connect, full_server_address));
	snprintf (expected, sizeof(expected), "Connecting to %s... (retry 1)", full_server_address ());
	assert (!strcmp (retry_notice, expected));
	diagnostic[0] = retry_notice[0] = 0;
}

static int channel_opens, remembered, cancel_open;
static void accept_channel (void)
{
	assert (!diagnostic[0]);
	if (cancel_open) Host_EndGame ("channel cancelled");
	channel_opens++;
}

static void remember_server (void)
{
	assert (channel_opens && !strcmp (diagnostic, "HexenWorld connection accepted.\n"));
	remembered++;
}

static void hw_connectionless_replies (void)
{
	byte wire[] = {255, 255, 255, 255, 'n', '%', 's', 0, 42};
	extern const char *cancel_loading_status;
	for (int pending = 0; pending <= 1; ++pending) {
		wire[4] = 'n';
		packet_begin (wire, sizeof(wire));
		assert (!HWCL_TryReply (pending, accept_channel, remember_server));
		assert (!strcmp (diagnostic, "%s") && !channel_opens && !remembered);
		assert (MSG_ReadByte () == 42 && !msg_badread);
		wire[4] = 'j';
		packet_begin (wire, sizeof(wire));
		diagnostic[0] = 0;
		assert (!HWCL_TryReply (pending, accept_channel, remember_server));
		assert (channel_opens == pending && remembered == pending && !!diagnostic[0] == pending);
		assert (msg_readcount == 5 && !msg_badread);
	}
	for (int stage = 0; stage < 3; stage++) {
		diagnostic[0] = 0;
		cancel_open = stage == 0;
		cancel_print = stage == 1;
		cancel_loading_status = stage == 2 ? "Waiting for server info" : NULL;
		packet_begin (wire, sizeof(wire));
		assert (HWCL_TryReply (true, accept_channel, remember_server) == 3);
		assert (channel_opens == stage + 1 && remembered == 1 && msg_readcount == 5);
		assert (!!diagnostic[0] == (stage == 2));
	}
	cancel_loading_status = NULL;
	diagnostic[0] = 0;
	wire[4] = '?';
	packet_begin (wire, sizeof(wire));
	assert (!HWCL_TryReply (true, accept_channel, remember_server) && !diagnostic[0] && msg_readcount == 5);
	wire[4] = 'n';
	cancel_print = 1;
	packet_begin (wire, sizeof(wire));
	assert (HWCL_TryReply (true, accept_channel, remember_server) == 3 && MSG_ReadByte () == 42);
	cancel_print = 0;
	for (int cut = 4; cut < 8; ++cut) {
		packet_begin (wire, cut);
		assert (!HWCL_TryReply (true, accept_channel, remember_server) && !diagnostic[0]);
		assert (msg_badread && msg_readcount == cut);
	}
	assert (channel_opens == 3 && remembered == 1);
}

static int download_calls, download_installs, download_size, download_offset;
static char removed_partial[MAX_OSPATH];

char *FS_MakePath_BUF (int base, int *error, char *buf, size_t size, const char *path)
{
	assert (base == FS_USERDIR);
	*error = (size_t)q_snprintf (buf, size, "user/%s", path) >= size;
	return buf;
}

int Sys_unlink (const char *path)
{
	assert (!hwcl_download);
	q_strlcpy (removed_partial, path, sizeof(removed_partial));
	return 0;
}

static void hw_server_settings (void)
{
	hwcl_settings_t settings = {0};
	int stats[MAX_CL_STATS] = {0};
	int entity = 0, flags = 0, command;
	/* The sound payload must not interrupt the two movevar updates. */
	byte wire[] = {HW_SVC_NOP, 32, 255, 44, 128, 72, 0, 0, 0, 128, 49, 0, 0, 160, 67,
			HW_SVC_STOPSOUND, 42, 0, 50, 0, 0, 0, 63, HW_SVC_NOP};
	byte name[84];
	byte short_speed[] = {49, 32, 7, 1};
	float speed = movevars.maxspeed, gravity = movevars.entgravity;
	hwcl_clock_t clock = {true, 9.5, 0};
	double now = 12.5;
	hwcl_packed_raven_t ravens[HWCL_MAX_PACKED_RAVENS] = {0};
	hwcl_packed_missile_t missiles[HWCL_MAX_PACKED_MISSILES] = {0};
	int nr = 0, nm = 0;
	static hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES], entities[HWCL_MAX_ENTITIES];
	int sequence = -1, incoming = 255;
	hwcl_command_fields_t fields = hwcl_command_fields;
	fields.settings = &settings;
	fields.stats = stats;
	fields.entity = &entity;
	fields.flags = &flags;
	fields.clock = &clock;
	fields.now = &now;
	fields.ravens = ravens;
	fields.raven_count = &nr;
	fields.missiles = missiles;
	fields.missile_count = &nm;
	fields.baselines = &baselines;
	fields.entities = &entities;
	fields.entity_sequence = &sequence;
	fields.incoming_sequence = &incoming;
	byte packed[] = {43, 1, 0,0,0,0,0,64, 1, 0,0,0,0,0,128,
		67, 1, 0,0,0,0,48, HW_SVC_SERVERDATA};
	for (int cut = 1; cut < 22; cut++) {
		if (cut == 15) continue; /* exactly between services */
		nr = nm = 0;
		packet_begin (packed, cut);
		assert (!HWCL_TryNextCommand (cut, &fields, &command));
		assert (command == -1 && msg_badread && msg_readcount == cut);
		assert (nr == (cut > 15 ? 2 : 0) && !nm);
	}
	nr = nm = 0;
	packet_begin (packed, sizeof(packed));
	assert (!HWCL_TryNextCommand (sizeof(packed), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && !msg_badread && msg_readcount == sizeof(packed));
	assert (nr == 2 && ravens[0].frame == 2 && ravens[1].model == HWCL_RAVEN2_MODEL);
	assert (nm == 1 && missiles[0].type == 3);
	byte times[] = {7, 0, 0, 128, 65, HW_SVC_NOP, 7, 0, 0, 64, 65, HW_SVC_SERVERDATA};
	packet_begin (times, sizeof(times));
	assert (!HWCL_TryNextCommand (sizeof(times), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && msg_readcount == sizeof(times) && !msg_badread);
	assert (clock.server_time_offset == -0.5 && clock.update_pending && clock.update_time == 9.5);
	packet_begin (times, 4);
	assert (!HWCL_TryNextCommand (4, &fields, &command));
	assert (command == -1 && msg_badread && msg_readcount == 1 && clock.server_time_offset == -now);
	/* Full updates seed from baselines. Delta sources carry only the low
	 * byte, and even a stale but complete delta advances the player clock. */
	byte full[] = {47, 1,0, 0,0, HW_SVC_SERVERDATA};
	byte delta[] = {48, 255, 1,32, 9, 0,0, HW_SVC_SERVERDATA};
	baselines[1].modelindex = 300;
	entities[2].active = true;
	clock.update_pending = false;
	packet_begin (full, sizeof(full));
	assert (!HWCL_TryNextCommand (sizeof(full), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && msg_readcount == sizeof(full) && !msg_badread);
	assert (sequence == 255 && entities[1].active && entities[1].modelindex == 300 && !entities[2].active);
	assert (clock.update_pending && clock.update_time == now);
	incoming = 256;
	packet_begin (delta, sizeof(delta));
	assert (!HWCL_TryNextCommand (sizeof(delta), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && sequence == 256 && entities[1].frame == 9);
	incoming++;
	now++;
	delta[4] = 10;
	clock.update_pending = false;
	packet_begin (delta, sizeof(delta));
	assert (!HWCL_TryNextCommand (sizeof(delta), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && sequence == 256 && entities[1].frame == 9);
	assert (clock.update_pending && clock.update_time == now);
	delta[1] = 0;
	clock.update_pending = false;
	packet_begin (delta, 4);
	assert (!HWCL_TryNextCommand (4, &fields, &command));
	assert (command == -1 && msg_badread && msg_readcount == 4 && sequence == 256 && !clock.update_pending);
	packet_begin (delta, sizeof(delta));
	assert (!HWCL_TryNextCommand (sizeof(delta), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && sequence == 257 && entities[1].frame == 10);

	byte drop[] = {HW_SVC_DISCONNECT, 32, 7};
	packet_begin (drop, sizeof(drop));
	assert (!HWCL_TryNextCommand (sizeof(drop), &fields, &command));
	assert (command == HW_SVC_DISCONNECT && msg_readcount == 1 && !settings.cdtrack);
	assert (!strcmp (diagnostic, "HexenWorld server disconnected.\n"));
	cancel_print = 1;
	packet_begin (drop, sizeof(drop));
	assert (HWCL_TryNextCommand (sizeof(drop), &fields, &command) == 3);
	assert (command == -1 && msg_readcount == 1 && !msg_badread);
	packet_begin (short_speed, sizeof(short_speed));
	assert (HWCL_TryNextCommand (sizeof(short_speed), &fields, &command) == 3);
	assert (command == -1 && msg_readcount == 1 && msg_badread);
	cancel_print = 0;
	movevars.maxspeed = speed;
	extern int cancel_latch;
	byte angles[] = {10, 64, 128, 0, 32, 7};
	packet_begin (angles, sizeof(angles));
	cancel_latch = 1;
	assert (HWCL_TryNextCommand (sizeof(angles), &fields, &command) == 3);
	assert (command == -1 && msg_readcount == 4 && !msg_badread && !settings.cdtrack);
	cancel_latch = 0;
	assert (!HWCL_TryNextCommand (sizeof(angles), &fields, &command));
	assert (command == -1 && settings.cdtrack == 7 && msg_readcount == sizeof(angles));
	packet_begin (wire, sizeof(wire));
	assert (!HWCL_TryNextCommand (sizeof(wire), &fields, &command) && command == -1);
	assert (settings.cdtrack == 255 && settings.chokecount == 128 && settings.piv == INT_MIN);
	assert (movevars.entgravity == 0.5f && movevars.maxspeed == 320);
	assert (msg_readcount == sizeof(wire) && !msg_badread);

	/* An unsolicited payload may look like a service. Only the byte after
	 * the block can be dispatched. Only requested blocks reach file I/O. */
	byte block[] = {HW_SVC_DOWNLOAD, 2, 0, 100, HW_SVC_DISCONNECT, 255, 44, 17};
	hwcl_transfer_t transfer = {.name = "maps/x.bsp", .bytes = 9};
	hwcl_state_t saved = hwcl_state;
	hwcl_state = hwcl_connected;
	fields.transfer = &transfer;
	packet_begin (block, sizeof(block));
	assert (!HWCL_TryServerMessage (sizeof(block), &fields));
	assert (!download_calls && settings.chokecount == 17 && !msg_badread && msg_readcount == sizeof(block));
	settings.chokecount = 0;
	transfer.list = hwcl_dl_model;
	packet_begin (block, sizeof(block));
	assert (!HWCL_TryServerMessage (sizeof(block), &fields) && download_calls == 1);
	assert (download_installs == 1 && download_size == 2 && download_offset == 4);
	assert (transfer.bytes == 11 && settings.chokecount == 17);
	for (int cut = 1; cut < 6; ++cut) {
		hwcl_state = hwcl_connected;
		packet_begin (block, cut);
		assert (!HWCL_TryServerMessage (cut, &fields) && download_calls == 1);
		assert (download_installs == 1);
		assert ((hwcl_state == hwcl_disconnected) == (cut >= 4));
		if (cut < 4) assert (!strcmp (diagnostic, "Malformed HexenWorld server message.\n"));
		assert (msg_readcount == (cut < 4 ? cut : 4) && transfer.bytes == 11);
	}
	byte refused[] = { HW_SVC_DOWNLOAD, 255, 255, 0, 44, 23 };
	hwcl_state = hwcl_connected;
	fields.transfer = &hwcl_transfer;
	hwcl_transfer = transfer;
	strcpy (hwcl_transfer.tempname, "maps/x.bsp.tmp");
	hwcl_download = tmpfile ();
	assert (hwcl_download);
	packet_begin (refused, sizeof(refused));
	assert (!HWCL_TryServerMessage (sizeof(refused), &fields));
	assert (!strcmp (removed_partial, "user/maps/x.bsp.tmp") && !hwcl_transfer.name[0]);
	assert (hwcl_transfer.list == hwcl_dl_model && settings.chokecount == 23);
	memset (&hwcl_transfer, 0, sizeof(hwcl_transfer));
	hwcl_state = saved;

	name[0] = 65;
	memset (name + 1, 'a', 80);
	name[81] = 0;
	name[82] = 255; /* Unknown payload stops the packet before byte 83. */
	name[83] = 42;
	packet_begin (name, sizeof(name));
	assert (!HWCL_TryNextCommand (sizeof(name), &fields, &command) && command == -1);
	assert (strlen (settings.midi_name) == MAX_QPATH - 1);
	assert (!memcmp (settings.midi_name, name + 1, MAX_QPATH - 1));
	assert (MSG_ReadByte () == 42 && !msg_badread);
	packet_begin (short_speed, sizeof(short_speed));
	assert (!HWCL_TryNextCommand (sizeof(short_speed), &fields, &command) && command == -1);
	assert (msg_badread && msg_readcount == 1 && !movevars.maxspeed);
	assert (!strcmp (diagnostic, "Malformed HexenWorld server message.\n"));
	assert (!HWCL_TryNextCommand (sizeof(short_speed), &fields, &command) && command == -1);
	assert (msg_readcount == 1 && settings.cdtrack == 255);
	assert (movevars.entgravity == 0.5f);
	movevars.maxspeed = speed;
	movevars.entgravity = gravity;
}

static int transition, cancel_transition;
int Host_TryHWTransition (qboolean changing)
{
	assert (!transition);
	transition = changing ? HWCL_CHANGING : HWCL_RECONNECT;
	if (cancel_transition == 2) cancel_print = 1;
	return cancel_transition == 1 ? 3 : 0;
}

static void hw_stufftext (void)
{
	static const struct { const char *line; hwcl_signon_action_t action; } cases[] = {
		{"Cmd PreSpawn 7 0\n", HWCL_FORWARD}, {"cmd begin", HWCL_FORWARD},
		{"CMD BEGIN 7\n", HWCL_FORWARD}, {"cMd SpAwN 7 1\n", HWCL_SPAWN},
		{"SKINS\n", HWCL_SKINS}, {"Changing\n", HWCL_CHANGING},
		{"reconnect\n", HWCL_RECONNECT}, {"skins", HWCL_IGNORE},
		{"changing\nextra", HWCL_IGNORE}, {"reconnect\r\n", HWCL_IGNORE},
		{"cmd spawn", HWCL_IGNORE}, {"cmd prespawn\n", HWCL_IGNORE},
		{"cmd say hello", HWCL_IGNORE}, {"", HWCL_IGNORE}
	};
	byte wire[2048];
	byte data[2048];
	sizebuf_t queue = { .data = data, .maxsize = sizeof(data) };
	hwcl_command_fields_t fields = hwcl_command_fields;
	fields.reliable = &queue;
	int command;
	wire[0] = 9;
	for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
		int n = strlen (cases[i].line) + 1;
		int action = cases[i].action;
		int lifecycle = action == HWCL_SKINS || action == HWCL_RECONNECT;
		transition = 0;
		memcpy (wire + 1, cases[i].line, n);
		wire[n + 1] = HW_SVC_SERVERDATA;
		packet_begin (wire, n + 2);
		queue.cursize = 0;
		assert (!HWCL_TryNextCommand (n + 2, &fields, &command));
		assert (command == (lifecycle ? action : HW_SVC_SERVERDATA));
		if (action == HWCL_FORWARD || action == HWCL_SPAWN) {
			assert (queue.cursize == n - 3 && data[0] == clc_stringcmd);
			assert (!memcmp (data + 1, wire + 5, n - 4));
		} else assert (!queue.cursize);
		assert (!msg_badread && msg_readcount == n + 2 - lifecycle);
		if (action != HWCL_CHANGING && action != HWCL_RECONNECT) {
			assert (!transition);
			continue;
		}
		assert (transition == action);
		assert (!strcmp (diagnostic, action == HWCL_CHANGING ? "\nChanging map...\n" : "reconnecting...\n"));
		for (int stage = 1; stage <= 2; stage++) {
			packet_begin (wire, n + 2);
			transition = 0;
			cancel_transition = stage;
			assert (HWCL_TryNextCommand (n + 2, &fields, &command) == 3);
			assert (transition == action && command == -1 && !queue.cursize);
			assert (msg_readcount == n + 1 && MSG_ReadByte () == HW_SVC_SERVERDATA);
			cancel_print = cancel_transition = 0;
		}
	}
	memcpy (wire + 1, "cmd begin", 9);
	packet_begin (wire, 10);
	assert (!HWCL_TryNextCommand (10, &fields, &command) && command == -1);
	assert (!queue.cursize && msg_badread && msg_readcount == 10);
	extern const char *cancel_loading_status;
	int size = sizeof("cmd spawn 7") + 2;
	memcpy (wire + 1, "cmd spawn 7", sizeof("cmd spawn 7"));
	wire[size - 1] = HW_SVC_SERVERDATA;
	for (int stage = 0; stage < 2; stage++) {
		packet_begin (wire, size);
		cancel_print = !stage;
		cancel_loading_status = stage ? "Spawning" : NULL;
		assert (HWCL_TryNextCommand (size, &fields, &command) == 3);
		assert (!queue.cursize && command == -1 && msg_readcount == size - 1);
	}
	cancel_loading_status = NULL;

	/* At capacity MSG supplies its own NUL without consuming the next byte. */
	hwcl_signon_action_t action;
	memset (wire, 'x', sizeof(wire));
	memcpy (wire, "CmD BeGiN ", 10);
	wire[2045] = 0x80;
	wire[2046] = '\n';
	wire[2047] = HW_SVC_SERVERDATA;
	packet_begin (wire, sizeof(wire));
	assert (!HWCL_TrySignonCommand (&queue, &action) && action == HWCL_FORWARD);
	assert (!msg_badread && MSG_ReadByte () == HW_SVC_SERVERDATA);
	assert (queue.cursize == 2045 && data[0] == clc_stringcmd);
	assert (!memcmp (data + 1, wire + 4, 2043) && data[2044] == 0);
}

static void hw_recent_servers (void)
{
	char list[HW_MAX_SERVERS][HW_ADDRESS_MAX + 1];
	char limit[HW_ADDRESS_MAX + 2];
	const char *bad[] = {"", "  ", "hw://  ", "a;b", "a\"b", "a\tb", "a\177", "a\200"};
	const char *old[] = {"host", " HW://Other:123 ", "bad;join", "HOST", "", "two", "Two", "third"};
	const char *full[] = {"1", "2", "3", "4", "5", "6", "7", "8"};
	memset (limit, 'x', sizeof(limit));
	limit[HW_ADDRESS_MAX + 1] = 0;
	assert (!HWCL_NormalizeAddress (list[0], limit));
	limit[HW_ADDRESS_MAX] = 0;
	assert (HWCL_NormalizeAddress (list[0], limit) && !strcmp (list[0], limit));
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		assert (!HWCL_NormalizeAddress (list[0], bad[i]));
		assert (!HWCL_RecentServers (list, bad[i], old));
	}
	assert (HWCL_NormalizeAddress (list[0], "  hW://Host:26950  ") && !strcmp (list[0], "Host:26950"));
	assert (HWCL_NormalizeAddress (list[0], " H2://Host ") && !strcmp (list[0], "H2://Host"));
	assert (HWCL_NormalizeAddress (list[0], " Hw://hw://Host ") && !strcmp (list[0], "hw://Host"));
	assert (HWCL_RecentServers (list, " hw://Host ", old) == 5);
	assert (!strcmp (list[0], "Host") && !strcmp (list[1], "Other:123"));
	assert (!strcmp (list[2], "two") && !strcmp (list[3], "Two") && !strcmp (list[4], "third"));
	assert (HWCL_RecentServers (list, "new", full) == HW_MAX_SERVERS);
	assert (!strcmp (list[0], "new"));
	for (int i = 1; i < HW_MAX_SERVERS; i++) assert (!strcmp (list[i], full[i - 1]));
}

static void check_hud_number (int value)
{
	char expected[12];
	byte cells[4] = {0, 0, 0, 0xff};
	snprintf (expected, sizeof(expected), "%3i", value);
	CL_HudNumber3 (cells, value);
	assert (!memcmp (cells, expected, 3) && cells[3] == 0xff);
	static const int widths[] = {2, 3, 6};
	for (size_t i = 0; i < sizeof(widths)/sizeof(widths[0]); i++) {
		char text[12];
		snprintf (expected, sizeof(expected), "%0*d", widths[i], value);
		CL_HudStat (text, value, widths[i]);
		assert (!memcmp (text, expected, strlen(expected) + 1));
	}

	int length = snprintf (expected, sizeof(expected), "%i", value);
	for (int width = 2; width <= 3; width++) {
		int count = length < width ? length : width;
		memset (cells, 0xff, sizeof(cells));
		assert (CL_HudDigitFrames (cells, value, width) == count);
		for (int i = 0; i < count; i++) {
			char glyph = expected[length - count + i];
			assert (cells[i] == (glyph == '-' ? 10 : glyph - '0'));
		}
		assert (cells[count] == 0xff);
	}
}

static void hud_numbers (void)
{
	for (int value = INT16_MIN; value <= INT16_MAX; value++)
		check_hud_number (value);
	check_hud_number (INT_MIN);
	check_hud_number (INT_MAX);

	char text[12];
	assert (CL_HudMana (text, -1, 100) == 0 && !strcmp (text, "000"));
	assert (CL_HudMana (text, 7, 100) == 7 && !strcmp (text, "007"));
	assert (CL_HudMana (text, 101, 100) == 100 && !strcmp (text, "100"));
	assert (CL_HudMana (text, 1, 0) == 0 && !strcmp (text, "000"));
	assert (CL_HudMana (text, -1, -2) == 0 && !strcmp (text, "000"));
	assert (CL_HudMana (text, 0, -2) == -2 && !strcmp (text, "-02"));
}

static void scoreboard_ranking (void)
{
	static scoreboard_t scores[HWCL_MAX_CLIENTS];
	int order[MAX_SCOREBOARD_SLOTS];
	scoreboard_t *saved = cl.scores;
	int count = cl.maxclients;
	cl.scores = scores;
	cl.maxclients = MAX_CLIENTS;
	assert (CL_SortFrags (order) == 0);
	scores[0].frags = INT_MAX; /* unnamed */
	scores[1].name[0] = scores[3].name[0] = scores[9].name[0] = 'a';
	scores[1].frags = INT_MIN;
	scores[3].frags = scores[9].frags = -2;
	scores[31].name[0] = 'b';
	scores[31].frags = INT_MAX;
	assert (CL_SortFrags (order) == 3);
	assert (order[0] == 3 && order[1] == 9 && order[2] == 1);
	cl.maxclients = HWCL_MAX_CLIENTS;
	assert (CL_SortFrags (order) == 4);
	assert (order[0] == 31 && order[1] == 3 && order[2] == 9 && order[3] == 1);
	for (int i = 0; i < HWCL_MAX_CLIENTS; i++) {
		scores[i].name[0] = 'x';
		scores[i].frags = i;
	}
	assert (CL_SortFrags (order) == HWCL_MAX_CLIENTS);
	for (int i = 0; i < HWCL_MAX_CLIENTS; i++)
		assert (order[i] == HWCL_MAX_CLIENTS - i - 1);
	cl.scores = saved;
	cl.maxclients = count;
}

static void player_translation_indices (void)
{
	byte rows[12][256], indices[256];
	for (int i = 0; i < 256; i++) {
		rows[0][i] = (i & 1) ? 37 : 255;
		rows[1][i] = (i & 2) && i < 250 ? 91 : 255;
		for (int ramp = 1; ramp <= 10; ramp++)
			rows[ramp + 1][i] = (byte)(i + ramp * 17);
	}
	for (int colors = 0; colors < 256; colors++) {
		int top = colors >> 4, bottom = colors & 15;
		int shirt = -1, pants = -1;
		CL_ScoreboardColors (&rows[0][0], colors, &shirt, &pants);
		assert (shirt == (top && top <= 10 ? rows[top + 1][255] : 37));
		assert (pants == (bottom && bottom <= 10 ? rows[bottom + 1][247] : 91));
		CL_PlayerTranslationIndices (indices, &rows[0][0], colors);
		for (int i = 0; i < 256; i++) {
			byte expected = i;
			if (top && top <= 10 && rows[0][i] != 255)
				expected = rows[top + 1][i];
			if (bottom && bottom <= 10 && rows[1][i] != 255)
				expected = rows[bottom + 1][i];
			assert (indices[i] == expected);
		}
	}
	int shirt = 23, pants = 42;
	memset (rows[0], 255, sizeof(rows[0]));
	CL_ScoreboardColors (&rows[0][0], 0x1a, &shirt, &pants);
	assert (shirt == 23 && pants == rows[11][247]);
	memset (rows[1], 255, sizeof(rows[1]));
	CL_ScoreboardColors (&rows[0][0], 0, &shirt, &pants);
	assert (shirt == 23 && pants == rows[11][247]);
}

static void hw_connect_packet (void)
{
	hwcl_handshake_t state = {0};
	char long_value[96];
	const char *packet = connect_wire;
	const char expected[] = "\377\377\377\377connect 1 \"\\name\\A\200B\\playerclass\\5"
		"\\topcolor\\10\\bottomcolor\\2\\*cap\\A\"\n";
	const char *off[] = {"", "0"};
	for (int i = 0; i < 2; ++i) {
		connect_values = (hwcl_connect_info_t){"A\\\200\"B", off[i], 1, 5, 0x1a2};
		assert (poll_handshake (&state, 100, true) == 1);
		assert (connect_length == sizeof(expected) - 1 && !memcmp (packet, expected, sizeof(expected)));
	}
	connect_values = (hwcl_connect_info_t){"p", "\\\"", 0, -1, 0};
	assert (poll_handshake (&state, 106, false) == 2);
	assert (!strcmp (packet, "\377\377\377\377connect 0 \"\\name\\p\\playerclass\\-1"
		"\\topcolor\\0\\bottomcolor\\0\\spectator\\\\*cap\\A\"\n"));
	memset (long_value, 'x', sizeof(long_value));
	long_value[0] = '\\';
	long_value[1] = '"';
	long_value[sizeof(long_value) - 1] = 0;
	connect_values = (hwcl_connect_info_t){long_value, long_value, -2147483647 - 1, -2147483647 - 1, 0xff};
	assert (poll_handshake (&state, 112, false) == 3);
	connect_values = (hwcl_connect_info_t){"first", "", 0, 1, 0};
	static const char full[] = "\377\377\377\377connect -2147483648 \"\\name\\"
		"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\\playerclass\\-2147483648"
		"\\topcolor\\15\\bottomcolor\\15\\spectator\\"
		"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\\*cap\\A\"\n";
	assert (connect_length == sizeof(full) - 1 && !memcmp (packet, full, sizeof(full)));
	byte data[160];
	sizebuf_t *message = &hwcl_netchan.message;
	SZ_Init (message, data, sizeof(data));
	hwcl_state = hwcl_connected;
	HWCL_SetPlayerName ("A\\\200\"B");
	HWCL_SetPlayerName ("\\\"");
	HWCL_SetPlayerName (long_value);
	static const byte live[] = "\004setinfo \"name\" \"A\200B\"\0"
		"\004setinfo \"name\" \"\"\0"
		"\004setinfo \"name\" \""
		"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\"";
	assert (message->cursize == sizeof(live) && !memcmp (data, live, sizeof(live)));
	message->cursize = 0;
	HWCL_SetPlayerClass (5);
	HWCL_SetColors (0xd0);
	static const byte numbers[] = "\004setinfo \"playerclass\" \"5\"\0"
		"\004setinfo \"topcolor\" \"13\"\0\004setinfo \"bottomcolor\" \"0\"";
	assert (message->cursize == sizeof(numbers) && !memcmp (data, numbers, sizeof(numbers)));
	message->cursize = 0;
	HWCL_SetColors (0x12b);
	static const byte pair[] = "\004setinfo \"topcolor\" \"2\"\0\004setinfo \"bottomcolor\" \"11\"";
	assert (message->cursize == sizeof(pair) && !memcmp (data, pair, sizeof(pair)));
	message->cursize = 0;
	HWCL_SetColors (-1);
	static const byte raw[] = "\004setinfo \"topcolor\" \"15\"\0\004setinfo \"bottomcolor\" \"15\"";
	assert (message->cursize == sizeof(raw) && !memcmp (data, raw, sizeof(raw)));
	message->cursize = 0;
	HWCL_SetPlayerClass (-2147483647 - 1);
	HWCL_SetPlayerClass (2147483647);
	static const byte extremes[] = "\004setinfo \"playerclass\" \"-2147483648\"\0"
		"\004setinfo \"playerclass\" \"2147483647\"";
	assert (message->cursize == sizeof(extremes) && !memcmp (data, extremes, sizeof(extremes)));
	hwcl_state = hwcl_disconnected;
	memset (message, 0, sizeof(*message));
}

static int cancel_end_plaque, end_plaque_calls;

void SCR_EndLoadingPlaque (void)
{
	assert (cls.signon == SIGNONS);
	end_plaque_calls++;
	if (cancel_end_plaque)
		Host_EndGame ("plaque cancelled");
}

static void hw_finish_signon (void)
{
	static const byte expected[] = "\004begin 7";
	byte wire[sizeof(expected)];
	sizebuf_t queue;
	qmodel_t *world = cl.worldmodel;
	int signon = cls.signon;
	char map[sizeof(cl.mapname)];
	memcpy (map, cl.mapname, sizeof(map));
	SZ_Init (&queue, wire, sizeof(wire));
	cls.signon = 0;
	cl.worldmodel = NULL;
	assert (HWCL_TryFinishSignon (&queue, 7) == 1);
	assert (!strcmp (failure, "HexenWorld signon without a world map"));
	assert (!cls.signon && !end_plaque_calls);
	assert (queue.cursize == sizeof(expected) && !memcmp (wire, expected, sizeof(expected)));

	cl.worldmodel = &model;
	strcpy (cl.mapname, "demo1");
	for (int stage = 0; stage < 3; stage++) {
		queue.cursize = cls.signon = 0;
		diagnostic[0] = 0;
		cancel_end_plaque = stage == 0;
		cancel_print = stage == 1;
		assert (HWCL_TryFinishSignon (&queue, 7) == (stage < 2 ? 3 : 0));
		assert (end_plaque_calls == stage + 1 && cls.signon == SIGNONS);
		assert (queue.cursize == sizeof(expected) && !memcmp (wire, expected, sizeof(expected)));
		assert (!strcmp (diagnostic, stage < 2 ? "" : "HexenWorld signon complete: demo1.\n"));
	}
	/* Preserve a full legacy map name, including non-UTF-8 and percent bytes. */
	memset (cl.mapname, 'x', sizeof(cl.mapname) - 1);
	cl.mapname[0] = '\200';
	cl.mapname[1] = '%';
	cl.mapname[sizeof(cl.mapname) - 1] = 0;
	queue.cursize = 0;
	assert (!HWCL_TryFinishSignon (&queue, 7));
	char announcement[96];
	snprintf (announcement, sizeof(announcement), "HexenWorld signon complete: %s.\n", cl.mapname);
	assert (!strcmp (diagnostic, announcement));
	cl.worldmodel = world;
	cls.signon = signon;
	memcpy (cl.mapname, map, sizeof(map));
}

static int cancel_level, cancel_signon_print, signon_resets, reject_mount;
int Host_TryHWMount (const char *dir, int *mounted)
{
	assert (dir && !strcmp (dir, "siege"));
	*mounted = !reject_mount;
	return 0;
}

int Host_TryHWLevel (const hwcl_serverdata_t *data, int *requested_class)
{
	signon_resets++;
	if (cancel_level) return 3;
	cancel_print = cancel_signon_print;
	*requested_class = data->player == 32 ? 3 : 4;
	return 0;
}

static int signon_packet (const hwcl_serverdata_t *data, int *view, sizebuf_t *queue, int truncate)
{
	static byte payload[12 + MAX_QPATH + sizeof(data->levelname)];
	static sizebuf_t packet;
	int protocol, server;
	hwcl_command_fields_t fields = hwcl_command_fields;
	hwcl_settings_t settings = {0};
	hwcl_state_t saved = hwcl_state;
	fields.protocol = &protocol;
	fields.servercount = &server;
	fields.entity = view;
	fields.reliable = queue;
	fields.settings = &settings;
	SZ_Init (&packet, payload, sizeof(payload));
	MSG_WriteByte (&packet, HW_SVC_SERVERDATA);
	MSG_WriteLong (&packet, 24);
	MSG_WriteLong (&packet, 7);
	MSG_WriteString (&packet, data->gamedir);
	MSG_WriteByte (&packet, data->player | (data->spectator << 7));
	MSG_WriteString (&packet, data->levelname);
	packet.cursize -= truncate;
	if (!truncate) {
		MSG_WriteByte (&packet, 44); /* svc_chokecount after signon */
		MSG_WriteByte (&packet, 17);
	}
	MSG_BeginReadingFrom (&packet);
	hwcl_state = hwcl_connected;
	int result = HWCL_TryServerMessage (packet.cursize, &fields);
	hwcl_state = saved;
	assert (settings.chokecount == (result || truncate ? 0 : 17));
	cancel_print = 0;
	assert (protocol == 24 && server == 7);
	assert (!!msg_badread == truncate);
	MSG_BeginReading ();
	return result;
}

static void hw_appearance (void)
{
	hwcl_player_presentation_t *p = &hwcl_player_presentation[0];
	extern int cancel_scores;
	scoreboard_t previous;
	hwcl_serverdata_t data = {.gamedir = "siege", .player = 31};
	int view = -1;
	extern const char *cancel_loading_status;
	static const byte expected[] = "\004soundlist 7 0";
	byte wire[sizeof(expected)];
	sizebuf_t queue;
	SZ_Init (&queue, wire, sizeof(wire));
	memset (data.levelname, 'x', sizeof(data.levelname) - 1);
	cl.scores = &previous;
	reject_mount = 1;
	assert (signon_packet (&data, &view, &queue, 0) == 1);
	assert (!strcmp (failure, "Invalid HexenWorld server game directory: siege"));
	assert (view == -1 && !queue.cursize && !signon_resets);
	reject_mount = 0;
	assert (!signon_packet (&data, &view, &queue, 1) && !signon_resets);
	cancel_level = 1;
	assert (signon_packet (&data, &view, &queue, 0) == 3 && signon_resets == 1);
	assert (!strcmp (diagnostic, "HexenWorld server set the gamedir to siege\n"));
	assert (cl.scores == &previous && view == -1 && !queue.cursize);
	cancel_level = 0;
	cancel_scores = 1;
	assert (signon_packet (&data, &view, &queue, 0) == 3);
	assert (cl.scores == &previous && view == -1 && !queue.cursize);
	cancel_scores = 0;
	for (int stage = 0; stage < 2; stage++) {
		cancel_signon_print = !stage;
		cancel_loading_status = stage ? "Receiving sound list" : NULL;
		assert (signon_packet (&data, &view, &queue, 0) == 3);
		assert (view == 32 && !queue.cursize);
	}
	cancel_loading_status = NULL;
	assert (!signon_packet (&data, &view, &queue, 0));
	assert (queue.cursize == sizeof(expected) && !memcmp (wire, expected, sizeof(expected)));
	char announcement[sizeof(diagnostic)];
	snprintf (announcement, sizeof(announcement),
		"HexenWorld protocol 24, game siege, level %s (player 31).\n", data.levelname);
	assert (!strcmp (diagnostic, announcement));
	assert (view == 32 && cl.viewentity == view && cl.scores[31].playerclass == 4);
	assert (cl.gametype == GAME_DEATHMATCH && cl.viewheight == 50 && cl.crouch == 50);
	assert (!strcmp (cl.mod_name, "siege") && strlen (cl.levelname) == sizeof(cl.levelname) - 1);
	data.player = 32;
	queue.cursize = 0;
	assert (!signon_packet (&data, &view, &queue, 0));
	assert (view == 33 && cl.viewentity == view);
	for (int i = 0; i < HWCL_MAX_CLIENTS; i++) assert (!cl.scores[i].playerclass);
	data.player = 2;
	queue.cursize = 0;
	data.spectator = 1;
	strcpy (data.levelname, "Castle");
	assert (!signon_packet (&data, &view, &queue, 0) && cl.maxclients == HWCL_MAX_CLIENTS);
	assert (!strcmp (diagnostic, "HexenWorld protocol 24, game siege, level Castle (player 2, spectator).\n"));
	scoreboard_t *scores = cl.scores;
	assert (scores && scores != &previous && !scores[HWCL_MAX_CLIENTS - 1].frags);

	/* A model can arrive after playerinfo but before userinfo. Defer the
	 * palette copy until then and don't repeat it for an unchanged slot. */
	entity_t early = {0};
	hwcl_entity_state_t packet = {.modelindex = 301};
	qmodel_t *saved = cl.model_precache[301];
	qmodel_t replacement = {0};
	cl.model_precache[301] = NULL;
	qboolean reset;
	colors[sizeof(colors) - 1] = 73;
	assert (HWCL_TryProjectPacket (&early, 1, &hwcl_player_presentation[1], 1, &packet, true, &reset) == 0);
	assert (scores[1].playerclass == 1 && hwcl_player_presentation[1].translation_dirty);
	assert (early.sourcecolormap == scores[1].translations && early.colormap == early.sourcecolormap);
	assert (early.colormap[sizeof(colors) - 1] == 0);
	cl.model_precache[301] = &model;
	assert (HWCL_TryProjectPacket (&early, 2, &hwcl_player_presentation[1], 1, &packet, true, &reset) == 0);
	assert (!hwcl_player_presentation[1].translation_dirty && early.colormap[sizeof(colors) - 1] == 73);
	colors[sizeof(colors) - 1] = 0;
	assert (HWCL_TryProjectPacket (&early, 3, &hwcl_player_presentation[1], 1, &packet, true, &reset) == 0);
	assert (early.colormap[sizeof(colors) - 1] == 73);
	cl.scores = NULL;
	packet.skinnum = 4;
	cl.model_precache[301] = &replacement;
	assert (HWCL_TryProjectPacket (&early, 4, &hwcl_player_presentation[1], 1, &packet, true, &reset) == 0);
	assert (early.skinnum == 4);
	assert (hwcl_player_presentation[1].translation_dirty && early.colormap[sizeof(colors) - 1] == 73);
	cl.scores = scores;
	/* Interrupt the invalid-color diagnostic after binding. A later
	 * update must retry the translation even without a model change. */
	hwcl_player_presentation[1].topcolor = 12;
	cancel_print = 1;
	packet.skinnum = 9;
	assert (HWCL_TryProjectPacket (&early, 5, &hwcl_player_presentation[1], 1, &packet, true, &reset) == 3);
	assert (!reset && early.msgtime == 5 && early.skinnum == 4);
	cancel_print = 0;
	assert (hwcl_player_presentation[1].translation_dirty && early.colormap[sizeof(colors) - 1] == 73);
	hwcl_player_presentation[1].topcolor = 0;
	assert (HWCL_TryProjectPacket (&early, 6, &hwcl_player_presentation[1], 1, &packet, true, &reset) == 0);
	assert (early.skinnum == 9);
	assert (!hwcl_player_presentation[1].translation_dirty && early.colormap[sizeof(colors) - 1] == 0);
	entity_t local = {0};
	cl.model_precache[301] = NULL;
	assert (HWCL_TryProjectPacket (&local, 7, &hwcl_player_presentation[2], 2, &packet, true, &reset) == 0);
	assert (linked == &early && early.model == &replacement);
	linked = NULL;
	cl.model_precache[301] = saved;
	assert (scores[2].playerclass == 4 && hwcl_player_presentation[2].translation_dirty);

	appearance ("paladin.pcx", 0, -1, 11);
	assert (p->translation_dirty && cl_entities[1].colormap == scores[0].translations);
	assert (!strcmp (p->skin, "paladin"));
	assert (p->playerclass == 1 && p->topcolor == 0 && p->bottomcolor == 0);
	p->translation_dirty = false;
	appearance ("paladin", 1, 0, 0);
	assert (!p->translation_dirty);
	appearance ("paladin", 1, 10, 1);
	assert (p->translation_dirty && p->topcolor == 10 && p->bottomcolor == 1);
	appearance ("paladin.pcx", 1, 10, 1);
	assert (p->translation_dirty); /* A duplicate cannot clear pending work. */
	p->translation_dirty = false;
	appearance ("pal", 1, 10, 1);
	assert (p->translation_dirty);
	assert (!strcmp (p->skin, "pal"));
	p->translation_dirty = false;
	appearance ("pal", MAX_PLAYER_CLASS, 10, 1);
	assert (p->translation_dirty);
	assert (p->playerclass == MAX_PLAYER_CLASS);

	const struct { const char *input, *expected; } names[] = {
		{"", "base"}, {".hidden", "base"}, {"a..b", "base"},
		{"clan/", "base"}, {"clan/.pcx", "base"}, {"clan\\mage", "clan"},
		{"clan.v2/mage", "clan.v2/mage"}, {"clan/mage.red.pcx", "clan/mage.red"},
		{"mage.", "mage"}, {"m\200ge.pcx", "m\200ge"},
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		appearance (names[i].input, MAX_PLAYER_CLASS + 1, 1, 10);
		assert (!strcmp (p->skin, names[i].expected) && p->playerclass == 1);
	}
	for (const char *c = ":<>\"|?*\001\037\177"; *c; c++) {
		char bad[] = {'a', *c, 'b', 0};
		appearance (bad, 1, 1, 10);
		assert (!strcmp (p->skin, "base"));
	}
	char limit[MAX_QPATH + 1];
	memset (limit, 'x', MAX_QPATH);
	limit[MAX_QPATH] = 0;
	appearance (limit, 1, 1, 10);
	assert (!strcmp (p->skin, "base"));
	limit[MAX_QPATH - 1] = 0;
	appearance (limit, 1, 1, 10);
	assert (!strcmp (p->skin, limit));

	userinfo (31, "\\name\\one\\name\\two\\topcolor\\ +10x\\bottomcolor\\2"
			"\\skin\\mage.pcx\\skin\\other\\playerclass\\3\\playerclass\\1");
	p = &hwcl_player_presentation[31];
	assert (!strcmp (scores[31].name, "one") && !strcmp (p->skin, "mage"));
	assert (scores[31].colors == 0xa2 && scores[31].playerclass == 3);
	p->translation_dirty = false;
	byte packed[] = {74, 31, (3 << 5) | 31, HW_SVC_SERVERDATA};
	packet_begin (packed, sizeof(packed));
	assert (HWCL_NextServerCommand (sizeof(packed)) == HW_SVC_SERVERDATA);
	assert (!msg_badread && msg_readcount == sizeof(packed) && !p->translation_dirty);
	assert (hwcl_server_state.playerlevel[31] == 31);
	packed[2] = 5 << 5;
	packet_begin (packed, 3);
	assert (HWCL_NextServerCommand (3) == -1 && !msg_badread);
	assert (p->translation_dirty && scores[31].playerclass == 5);
	assert (!hwcl_server_state.playerlevel[31] && scores[31].colors == 0xa2);
	assert (!strcmp (p->skin, "mage") && !strcmp (scores[31].name, "one"));
	/* A duplicate class record must finish a deferred palette once the
	 * model arrives, on entity 32 rather than zero-based slot 31. */
	cl_entities[32].model = &model;
	/* Both color ramps are active; any index in the last grade can win. */
	memset (colors + sizeof(colors) - 256, 81, 256);
	packet_begin (packed, sizeof(packed));
	assert (HWCL_NextServerCommand (sizeof(packed)) == HW_SVC_SERVERDATA);
	assert (!p->translation_dirty && cl_entities[32].colormap == scores[31].translations);
	assert (cl_entities[32].colormap[sizeof(colors) - 1] == 81);
	assert (msg_readcount == sizeof(packed) && !msg_badread);
	cl_entities[32].model = NULL;
	memset (colors + sizeof(colors) - 256, 0, 256);
	packet_begin (packed, 2);
	assert (HWCL_NextServerCommand (2) == -1);
	assert (msg_badread && msg_readcount == 2 && scores[31].playerclass == 1);
	assert (hwcl_server_state.playerlevel[31] == 31);
	userinfo (31, "name\\12345678901234567890123456789012345");
	assert (!strcmp (scores[31].name, "1234567890123456789012345678901"));
	assert (!scores[31].colors && !strcmp (p->skin, "base"));
	userinfo (31, "name\\\\name\\ignored");
	assert (!scores[31].name[0]);
	userinfo (31, "name\\old");
	userinfo (31, "name");
	assert (!scores[31].name[0]);
	byte partial[] = {40, 31, 0, 0, 0, 0, 'n', 'a', 'm', 'e', '\\', 'x'};
	packet_begin (partial, sizeof(partial));
	assert (HWCL_NextServerCommand (sizeof(partial)) == -1);
	assert (msg_badread && !strcmp (scores[31].name, "x"));
	userinfo (32, "name\\outside");
	cl.maxclients = 31;
	for (int i = 0; i < 2; i++) {
		userinfo (31, "name\\ignored");
		packet_begin (packed, sizeof(packed));
		assert (HWCL_NextServerCommand (sizeof(packed)) == HW_SVC_SERVERDATA);
		assert (!msg_badread && msg_readcount == sizeof(packed));
		assert (hwcl_server_state.playerlevel[31] == 31 && !strcmp (scores[31].name, "x"));
		cl.scores = NULL;
		cl.maxclients = HWCL_MAX_CLIENTS;
	}
	cl.maxclients = 0;
}

static void prediction_pose (void)
{
	int saved_view = cl.viewentity;
	entity_t *ent = &cl_entities[HWCL_MAX_CLIENTS];
	entity_t saved = *ent;
	*ent = (entity_t){0};
	cl.viewentity = HWCL_MAX_CLIENTS;
	hwcl_pred_result_t pose = {.replayed = true, .ran = 3, .part = 7};
	hwcl_pred_state_t step = {.origin = {1, -2, 3}, .velocity = {7, 8, 9}, .onground = true, .oldbuttons = 2};
	vec3_t frame = {4, 5, -6};
	ent->msg_origins[1][0] = 42;
	ent->baseline.flags = 0x40;
	cl.mtime[0] = 12.5;
	cl.mvelocity[0][0] = 88;
	cl.velocity[0] = 19;
	cl.onground = false;
	HWCL_PublishFrame (HWCL_MAX_CLIENTS - 1, &pose);
	assert (!ent->msg_origins[0][0] && ent->msg_origins[1][0] == 42 && !ent->baseline.origin[0]);
	assert (cl.velocity[0] == 19 && !cl.onground);

	HWCL_CommitSingle (ent, &pose, &step);
	assert (pose.valid && !pose.replayed && pose.oldbuttons == 2 && pose.ran == 3 && pose.part == 7);
	assert (!memcmp (pose.origin, step.origin, sizeof(vec3_t)));
	assert (!memcmp (pose.velocity, step.velocity, sizeof(vec3_t)));
	assert (ent->msgtime == 12.5 && ent->msg_origins[1][0] == 42);
	assert (!memcmp (ent->msg_origins[0], pose.origin, sizeof(vec3_t)));
	assert (!memcmp (ent->baseline.origin, pose.origin, sizeof(vec3_t)));
	assert (cl.onground && !memcmp (cl.velocity, pose.velocity, sizeof(vec3_t)));

	cl.mtime[0] = 13;
	VectorCopy (frame, pose.origin);
	pose.velocity[0] = -10;
	pose.onground = false;
	HWCL_PublishFrame (HWCL_MAX_CLIENTS - 1, &pose);
	assert (ent->msgtime == 12.5 && ent->baseline.flags == 0x40);
	assert (!memcmp (ent->msg_origins[0], frame, sizeof(frame)));
	assert (!memcmp (ent->msg_origins[1], frame, sizeof(frame)));
	assert (!memcmp (ent->baseline.origin, frame, sizeof(frame)) && !cl.onground);
	assert (!memcmp (cl.velocity, pose.velocity, sizeof(vec3_t)) && cl.mvelocity[0][0] == 88);
	*ent = saved;
	cl.viewentity = saved_view;
}

static void packet_walk (void)
{
	static hwcl_entity_state_t players[HWCL_MAX_CLIENTS], entities[HWCL_MAX_ENTITIES];
	const int last = HWCL_MAX_ENTITIES - 1;
	hwcl_entity_cursor_t cursor = {0};
	unsigned int seen = 0;
	vec3_t predicted = {7, 8, 9}, out = {0};

	entities[0].active = entities[2].active = true;
	players[0].active = players[31].active = true;
	entities[33].active = entities[last].active = true;
	players[0].origin[0] = 11;
	players[31].origin[0] = 32;
	entities[33].origin[0] = 33;
	entities[last].origin[0] = 77;
	assert (HWCL_FindOrigin (players, entities, 1, 0, NULL, out) && out[0] == 11);
	assert (HWCL_FindOrigin (players, entities, 1, 0, predicted, out) && out[0] == 7);
	assert (HWCL_FindOrigin (players, entities, 2, 1, predicted, out) && out[2] == 9);
	assert (!HWCL_FindOrigin (players, entities, 2, 0, predicted, out) && out[2] == 9);
	assert (HWCL_FindOrigin (players, entities, 32, 0, predicted, out) && out[0] == 32);
	assert (HWCL_FindOrigin (players, entities, 33, 0, predicted, out) && out[0] == 33);
	assert (HWCL_FindOrigin (players, entities, last, 0, predicted, out) && out[0] == 77);
	assert (!HWCL_FindOrigin (players, entities, 34, 0, NULL, out));
	assert (!HWCL_FindOrigin (players, entities, 0, -1, predicted, out));
	assert (!HWCL_FindOrigin (players, entities, -1, 0, NULL, out));
	assert (!HWCL_FindOrigin (players, entities, last + 1, 0, NULL, out) && out[0] == 77);
	cl_entities[2].baseline.flags = BE_ON;
	cl_entities[34].baseline.flags = 0x40;
	cl_entities[35].baseline.flags = BE_ON;
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == 1 && cursor.state == &players[0] && cursor.player && cursor.announce);
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == 2 && !cursor.state && !cursor.announce && cursor.highest == 1);
	cl_entities[2].baseline.flags = 0;
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == 32 && cursor.state == &players[31] && cursor.player && cursor.announce);
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == 33 && cursor.state == &entities[33] && !cursor.player && !cursor.announce);
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == 35 && !cursor.state && cursor.highest == 33);
	cl_entities[34].baseline.flags = cl_entities[35].baseline.flags = 0;
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == last && cursor.state == &entities[last]);
	assert (!HWCL_NextEntity (players, entities, &cursor, &seen) && cursor.highest == last);

	/* A later clear must not extend the frame or reannounce the player. */
	players[0].active = entities[33].active = entities[last].active = false;
	cl_entities[last].baseline.flags = BE_ON;
	cursor = (hwcl_entity_cursor_t){0};
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == 32 && !cursor.announce);
	assert (HWCL_NextEntity (players, entities, &cursor, &seen));
	assert (cursor.number == last && !cursor.state);
	assert (!HWCL_NextEntity (players, entities, &cursor, &seen) && cursor.highest == 32);
	cl_entities[last].baseline.flags = 0;
	players[31].active = false;
	cursor = (hwcl_entity_cursor_t){0};
	assert (!HWCL_NextEntity (players, entities, &cursor, &seen) && !cursor.highest);
	players[31].active = true;
	seen = 0;
	assert (HWCL_NextEntity (players, entities, &cursor, &seen) && cursor.announce);
}

static void packet_baseline (void)
{
	static qmodel_t model;
	byte translated[1];
	entity_t ent = {.colormap = translated, .sourcecolormap = translated,
		.baseline = {.flags = 0x40, .origin = {12, 13, 14}, .angles = {1, 2, 3}}};
	hwcl_entity_state_t state = {
		.modelindex = 513, .frame = 258, .colormap = 7, .skinnum = 9,
		.effects = 0x10b, .scale = 101, .drawflags = 0x142, .abslight = 77,
		.alpha = -1, .origin = {91, 92, 93}, .angles = {4, 5, 6}
	};
	vec3_t *origins = ent.msg_origins, *angles = ent.msg_angles;
	qboolean reset;
	qmodel_t *saved = cl.model_precache[513];
	cl.model_precache[513] = NULL;
	assert (!HWCL_TryProjectPacket (&ent, 12.5, NULL, 39, &state, false, &reset));
	assert (reset);
	assert (ent.frame == 258 && ent.forcelink && ent.msgtime == 12.5);
	assert (origins[0][0] == 91 && origins[1][0] == 91 && angles[0][1] == 5 && angles[1][1] == 5);
	assert (ent.baseline.flags == BE_ON && ent.baseline.modelindex == 513 && ent.baseline.frame == 2);
	assert (ent.baseline.colormap == 7 && ent.baseline.skin == 9 && ent.baseline.effects == 11);
	assert (ent.baseline.scale == 101 && ent.baseline.drawflags == 0x42 &&
			ent.baseline.abslight == 77 && ent.baseline.alpha == 255);
	assert (ent.baseline.origin[0] == 12 && ent.baseline.origin[2] == 14 && ent.baseline.angles[1] == 2);
	assert (ent.sourcecolormap == vid.colormap);
	assert (ent.frame == 258 && ent.colormap == vid.colormap && ent.skinnum == 9);
	assert (ent.effects == 0x10b && ent.drawflags == 0x142 && ent.alpha == 255);
	assert (ent.scale == 101 && ent.abslight == 77);
	assert (state.frame == 258 && state.effects == 0x10b && state.drawflags == 0x142);

	ent.model = &model;
	cl.model_precache[513] = &model;
	model.numframes = 0;
	assert (!HWCL_TryProjectPacket (&ent, 12.5, NULL, 39, &state, false, &reset));
	assert (!reset);
	assert (ent.frame == 258);
	state.origin[0] = 100;
	state.angles[1] = 15;
	model.numframes = 259;
	assert (!HWCL_TryProjectPacket (&ent, 12.75, NULL, 39, &state, true, &reset));
	assert (!reset);
	assert (ent.frame == 258 && ent.forcelink && ent.msgtime == 12.75);
	assert (origins[0][0] == 100 && origins[1][0] == 91 && angles[0][1] == 15 && angles[1][1] == 5);
	ent.forcelink = false;
	model.numframes = 258;
	assert (!HWCL_TryProjectPacket (&ent, 12.75, NULL, 39, &state, false, &reset));
	assert (!reset);
	assert (!ent.forcelink && ent.frame == 0 && ent.baseline.frame == 2 && state.frame == 258);
	assert (origins[1][0] == 91 && angles[1][1] == 5);
	state.origin[0] = -60;
	state.angles[1] = 90;
	state.frame = -1;
	ent.colormap = ent.sourcecolormap = translated;
	state.skinnum = 15;
	ent.model = NULL;
	model.numframes = 4;
	assert (!HWCL_TryProjectPacket (&ent, 13, &hwcl_player_presentation[0], 0, &state, false, &reset));
	assert (reset);
	assert (ent.skinnum == 15 && ent.colormap == translated && ent.sourcecolormap == translated);
	assert (ent.frame == 0 && ent.baseline.frame == 255);
	assert (ent.model == &model && ent.forcelink && ent.msgtime == 13);
	assert (origins[0][0] == -60 && origins[1][0] == -60 && angles[0][1] == 90 && angles[1][1] == 90);
	assert (linked == &ent);
	cancel_unlink = 1;
	assert (HWCL_TryProjectPacket (&ent, 14, NULL, 39, NULL, true, &reset) == 3);
	cancel_unlink = 0;
	assert (linked == &ent && ent.model == &model && ent.baseline.flags == BE_ON);
	assert (!HWCL_TryProjectPacket (&ent, 14, NULL, 39, NULL, true, &reset));
	assert (!reset && !linked && !ent.model && !ent.baseline.flags && !ent.forcelink);
	assert (!ent.colormap && !ent.skinnum && !ent.msgtime && !origins[1][0]);
	state.origin[0] = 42;
	assert (!HWCL_TryProjectPacket (&ent, 15, NULL, 39, &state, false, &reset));
	assert (reset && linked == &ent && origins[0][0] == 42 && origins[1][0] == 42);
	cl.model_precache[513] = NULL;
	assert (!HWCL_TryProjectPacket (&ent, 16, NULL, 39, &state, true, &reset));
	assert (reset && !linked && !ent.model);
	cl.model_precache[513] = saved;
}

static void render_model_selection (void)
{
	hwcl_player_presentation_t player = {.playerclass = MAX_PLAYER_CLASS};
	qmodel_t *first = player_models[0], *last = player_models[MAX_PLAYER_CLASS - 1];
	qmodel_t *cached = cl.model_precache[MAX_MODELS - 1];
	qmodel_t fallback = {0};

	player_models[0] = &model;
	player_models[MAX_PLAYER_CLASS - 1] = &fallback;
	cl.model_precache[MAX_MODELS - 1] = &model;
	entity_t ent = {0};
	hwcl_entity_state_t state = {.modelindex = MAX_MODELS - 1};
	qboolean reset;
	assert (!HWCL_TryProjectPacket (&ent, 1, &player, 0, &state, true, &reset));
	assert (ent.model == &model && linked == &ent && reset);
	assert (!HWCL_TryProjectPacket (&ent, 2, NULL, 39, &state, true, &reset));
	assert (!reset && ent.model == &model && linked == &ent);
	cl.model_precache[MAX_MODELS - 1] = NULL;
	assert (!HWCL_TryProjectPacket (&ent, 3, &player, 0, &state, true, &reset));
	assert (!ent.model && !linked && reset);
	state.modelindex = 0;
	assert (!HWCL_TryProjectPacket (&ent, 4, NULL, 39, &state, true, &reset));
	assert (!ent.model);
	state.modelindex = MAX_MODELS;
	assert (!HWCL_TryProjectPacket (&ent, 5, NULL, 39, &state, true, &reset));
	assert (!ent.model);
	qmodel_t *world = cl.worldmodel;
	cl.worldmodel = NULL;
	assert (!HWCL_TryProjectPacket (&ent, 6, &player, 0, &state, true, &reset));
	assert (ent.model == &fallback && !linked);
	state.modelindex = 0;
	assert (!HWCL_TryProjectPacket (&ent, 7, &player, 0, &state, true, &reset));
	assert (!reset && ent.model == &fallback);
	cl.worldmodel = world;
	player.playerclass = MAX_PLAYER_CLASS + 1;
	state.modelindex = -1;
	state.skinnum = 7;
	cancel_link = 1;
	assert (HWCL_TryProjectPacket (&ent, 8, &player, 0, &state, true, &reset) == 3);
	cancel_link = 0;
	assert (reset && !linked && ent.model == &model && ent.skinnum == 7);
	player.playerclass = 0;
	state.modelindex = 0;
	assert (!HWCL_TryProjectPacket (&ent, 9, &player, 0, &state, true, &reset));
	assert (!reset && ent.model == &model && !linked);

	cl.model_precache[MAX_MODELS - 1] = cached;
	player_models[0] = first;
	player_models[MAX_PLAYER_CLASS - 1] = last;
}

static void weapon_pose (void)
{
	qmodel_t weapon = {0};
	hwcl_entity_state_t players[HWCL_MAX_CLIENTS] = {
		{.weaponframe = 7, .effects = 0x10b, .scale = 12, .drawflags = 13, .abslight = 14}
	};
	entity_t saved = cl.viewent;
	qmodel_t *previous = cl.model_precache[3];
	int previous_weapon = cl.stats[STAT_WEAPON], flags = 0;
	int source[MAX_CL_STATS] = {[STAT_WEAPON] = 3, [STAT_WEAPONFRAME] = 99};
	hwcl_clock_t clock = {0};
	double times[2] = {0};
	assert (!HWCL_LatchFrame (&clock, times, source, cl.stats));

	cl.viewent = (entity_t){.model = &model};
	cl.model_precache[3] = &weapon;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (cl.viewent.model == &weapon && cl.viewent.frame == 7);
	assert (cl.stats[STAT_WEAPONFRAME] == 7 && source[STAT_WEAPONFRAME] == 99);
	assert (cl.viewent.effects == 0x10b && cl.viewent.scale == 12);
	assert (cl.viewent.drawflags == 13 && cl.viewent.abslight == 14);
	assert (cl.viewent.lerpflags & LERP_RESETANIM);
	cl.viewent.lerpflags = 1;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (cl.viewent.lerpflags == 1);
	cl.stats[STAT_WEAPON] = 0;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (!cl.viewent.model && cl.viewent.lerpflags == (1 | LERP_RESETANIM));
	cl.viewent.lerpflags = 1;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (!cl.viewent.model && cl.viewent.lerpflags == 1);
	cl.stats[STAT_WEAPON] = 3;

	/* The new model can arrive before its matching weapon frame. */
	weapon.numframes = 4;
	flags = 64;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (cl.viewent.frame == 0 && players[0].weaponframe == 7);
	assert (cl.viewent.drawflags == (13 | 64) && players[0].drawflags == 13);
	players[0].drawflags = 8;
	players[0].weaponframe = 3;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (cl.viewent.drawflags == (8 | 64) && cl.viewent.frame == 3);
	flags = 0;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (cl.viewent.drawflags == 8);
	players[0].weaponframe = -1;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (cl.viewent.frame == 0);
	cl.stats[STAT_WEAPON] = MAX_MODELS;
	HWCL_ApplyCamera (players, 1, 0, false, false, false, &cl.viewent, flags);
	assert (!cl.viewent.model && cl.viewent.frame == -1);

	cl.viewent = saved;
	cl.stats[STAT_WEAPON] = previous_weapon;
	cl.model_precache[3] = previous;
}

static void camera_pose (void)
{
	hwcl_entity_state_t players[HWCL_MAX_CLIENTS] = {0};
	entity_t weapon = {0};
	hwcl_pred_result_t pose = {.valid = true, .velocity = {0, 81, 0}, .origin = {42, 0, 0}};
	entity_t saved = cl_entities[1];
	players[31].velocity[1] = 123;
	players[31].weaponframe = 9;
	players[0].velocity[1] = -60;
	players[0].weaponframe = 17;

	/* Track the last player, then a nonplayer, then fall back to local. */
	HWCL_ApplyCamera (players, 32, 0, true, true, false, &weapon, 64);
	HWCL_PublishFrame (0, &pose);
	assert (weapon.frame == 9 && weapon.drawflags == 64);
	assert (cl.viewentity == 32 && cl.viewheight == 50);
	assert (cl.velocity[1] == 123 && cl.stats[STAT_WEAPONFRAME] == 9);
	HWCL_ApplyCamera (players, 33, 0, false, false, true, &weapon, 0);
	HWCL_PublishFrame (0, &pose);
	HWCL_PublishFrame (-1, &pose);
	assert (weapon.frame == 9 && weapon.drawflags == 64);
	assert (cl.viewentity == 33 && cl.viewheight == 50);
	assert (cl.velocity[1] == 123 && cl.stats[STAT_WEAPONFRAME] == 9);
	HWCL_ApplyCamera (players, 0, 0, false, true, true, &weapon, 0);
	assert (weapon.frame == 17 && !weapon.drawflags);
	assert (cl.viewentity == 1 && cl.viewheight == 24);
	assert (cl.velocity[1] == -60 && cl.stats[STAT_WEAPONFRAME] == 17);
	HWCL_PublishFrame (0, &pose);
	assert (cl.velocity[1] == 81 && cl_entities[1].baseline.origin[0] == 42);
	cl_entities[1] = saved;
}

static void prediction_trace (void)
{
	hwcl_entity_state_t players[HWCL_MAX_CLIENTS] = {0};
	hwcl_predict_t pred = {.ack = 14, .offset = {-1, 2, 3}};
	hwcl_pred_result_t result = {.origin = {4, -5, 6}, .ran = 0, .part = 7, .replayed = true};
	players[31].origin[2] = 12.5f;
	diagnostic[0] = 0;
	assert (!HWCL_TryPredictionTrace (&pred, &result, players, 1, 1.25, 17, 8));
	result.valid = true;
	assert (!HWCL_TryPredictionTrace (&pred, &result, players, -1, 1.25, 17, 8));
	assert (!HWCL_TryPredictionTrace (&pred, &result, players, 33, 1.25, 17, 8));
	assert (!diagnostic[0]);
	assert (!HWCL_TryPredictionTrace (&pred, &result, players, 32, 1.25, 17, 8));
	assert (!strcmp (diagnostic, "hwpred 1.2500 replay ran 0 part 7 ack 14 out 17 org 4.000 -5.000 6.000 "
			"off -1.000 2.000 3.000 srv 0.000 0.000 12.500 solids 8\n"));
	result.replayed = false;
	assert (!HWCL_TryPredictionTrace (&pred, &result, players, 1, 2, 18, 8));
	assert (!strcmp (diagnostic, "hwpred 2.0000 single ran -1 part -1 ack 14 out 18 org 4.000 -5.000 6.000 "
			"off -1.000 2.000 3.000 srv 0.000 0.000 0.000 solids -1\n"));
	hwcl_pred_result_t extremes = result;
	extremes.origin[0] = -0.0f;
	extremes.origin[1] = 1.0625f;
	extremes.origin[2] = FLT_MAX;
	assert (!HWCL_TryPredictionTrace (&pred, &extremes, players, 1, DBL_MAX, 18, 8));
	char expected[1024];
	snprintf (expected, sizeof(expected), "hwpred %.4f single ran -1 part -1 ack 14 out 18 "
		"org %.3f %.3f %.3f off -1.000 2.000 3.000 srv 0.000 0.000 0.000 solids -1\n",
		DBL_MAX, -0.0, 1.0625, (double)FLT_MAX);
	assert (!strcmp (diagnostic, expected));
	extremes.origin[0] = NAN;
	extremes.origin[1] = -NAN;
	extremes.origin[2] = INFINITY;
	assert (!HWCL_TryPredictionTrace (&pred, &extremes, players, 1, -0.0, 18, 8));
	assert (strstr (diagnostic, "hwpred -0.0000 single ") && strstr (diagnostic, " org nan -nan inf off "));
	/* A packet may acknowledge a different command than the last accepted
	 * predictor sample. Stale error components must not leak into the log. */
	pred.error[0] = -1.25f;
	pred.error[2] = 3.5f;
	byte record[] = {42, 0, 0, 0, 0, 0, 0, 0, 0, 0, 42, HW_SVC_SERVERDATA};
	hwcl_command_fields_t fields = hwcl_command_fields;
	int local = 0, ack = 13, outgoing = 19, trace = 1, view = 0, command;
	double now = 2.125, deadline = 0;
	hwcl_pred_flags_t flags = {0};
	fields.players = players;
	fields.local = &local;
	fields.movement = &flags;
	fields.predictor = &pred;
	fields.ack = &ack;
	fields.oldbuttons = &result.oldbuttons;
	fields.realtime = &now;
	fields.teleport_until = &deadline;
	fields.entity = &view;
	fields.trace = &trace;
	fields.outgoing = &outgoing;
	pred.have_ack = true;
	packet_begin (record, sizeof(record));
	assert (!HWCL_TryNextCommand (sizeof(record), &fields, &command) && command == HW_SVC_SERVERDATA);
	assert (!strcmp (diagnostic, "hwpredack 2.1250 ack 13 out 19 err none\n"));
	pred.count = pred.head = 1;
	pred.ring[0].sequence = 15;
	pred.ring[0].predicted = true;
	pred.ring[0].after.origin[0] = -1.25f;
	pred.ring[0].after.origin[2] = 3.5f;
	packet_begin (record, sizeof(record));
	ack = 15; outgoing = 20; now = 2.25;
	assert (!HWCL_TryNextCommand (sizeof(record), &fields, &command) && command == HW_SVC_SERVERDATA);
	assert (!strcmp (diagnostic, "hwpredack 2.2500 ack 15 out 20 err -1.250 0.000 3.500\n"));
	cancel_print = 1;
	assert (HWCL_TryPredictionTrace (&pred, &result, players, 1, 2, 18, 8) == 3);
	int old_view = cl.viewentity;
	cl.viewentity = 7;
	entity_state3_t saved = cl_entities[7].baseline;
	cl_entities[7].baseline.origin[0] = 99;
	packet_begin (record, sizeof(record));
	ack = 16; outgoing = 21; now = 2.5; view = 1;
	assert (HWCL_TryNextCommand (sizeof(record), &fields, &command) == 3);
	assert (command == -1 && msg_readcount == sizeof(record) - 1 && !msg_badread);
	assert (pred.ack == 16 && cl_entities[7].baseline.origin[0] == 99);
	packet_begin (record, sizeof(record));
	ack = 17; outgoing = 22; now = 3; trace = 0;
	assert (!HWCL_TryNextCommand (sizeof(record), &fields, &command) && command == HW_SVC_SERVERDATA);
	assert (pred.ack == 17 && cl_entities[7].baseline.origin[0] == 0);
	cl_entities[7].baseline = saved;
	cl.viewentity = old_view;
	cancel_print = 0;
}

static void player_view_baseline (void)
{
	hwcl_entity_state_t players[HWCL_MAX_CLIENTS] = {0};
	byte wire[] = {31, 0, 0, 8, 0, 240, 255, 24, 0, 42, HW_SVC_NOP};
	int old_view = cl.viewentity;
	entity_t *view = &cl_entities[7];
	entity_state3_t saved = view->baseline;
	cl.viewentity = 7;
	view->baseline.flags = 0x40;
	view->baseline.origin[0] = 99;
	const int views[] = {0, 33, 1, 32};
	for (int i = 0; i < 4; i++) {
		assert (view->baseline.flags == 0x40 && view->baseline.origin[0] == 99);
		packet_begin (wire, sizeof(wire));
		assert (!HWCL_TryPlayerInfo (players, 0, &hwcl_local, &hwcl_pred, 1, 0, 0, 0,
				HWCL_PRED_SNAP_DIST, views[i], true, 2));
		assert (MSG_ReadByte () == HW_SVC_NOP && !msg_badread);
	}
	assert (view->baseline.flags == (0x40 | BE_ON));
	assert (view->baseline.origin[0] == 1 && view->baseline.origin[1] == -2
			&& view->baseline.origin[2] == 3);

	/* The camera follows player 32, but prediction requires ownership
	 * and a fully signed-on world, not the current render view (7). */
	int signon = cls.signon;
	qmodel_t *world = cl.worldmodel, *previous = cl_entities[32].model;
	cl.worldmodel = cl_entities[32].model = &model;
	cls.signon = SIGNONS;
	hwcl_pred_result_t result = {.oldbuttons = 2};
	hwcl_single_step_t step = {0};
	players[31].velocity[2] = 63;
	assert (!HWCL_PrepareSingle (players, 0, -1, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step));
	assert (!HWCL_PrepareSingle (players, 33, 32, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step));
	assert (!HWCL_PrepareSingle (players, 32, 0, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step));
	assert (HWCL_PrepareSingle (players, 32, 31, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step) == &cl_entities[32]);
	assert (step.state.velocity[2] == 63 && step.state.oldbuttons == 2 && step.cmd.forwardmove == 513);
	result.replayed = true;
	assert (!HWCL_PrepareSingle (players, 32, 31, &result, &hwcl_local, 0, 0, cl.viewangles,
			0, 0, 0, 0, 0, 0, 0.01, &step));
	assert (step.cmd.forwardmove == 513);
	result.replayed = false;
	players[31].active = false;
	assert (!HWCL_PrepareSingle (players, 32, 31, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step));
	players[31].active = true;
	cls.signon = SIGNONS - 1;
	assert (!HWCL_PrepareSingle (players, 32, 31, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step));
	cls.signon = SIGNONS;
	cl.worldmodel = NULL;
	assert (!HWCL_PrepareSingle (players, 32, 31, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step));
	cl.worldmodel = &model;
	cl_entities[32].model = NULL;
	assert (!HWCL_PrepareSingle (players, 32, 31, &result, &hwcl_local, 0, 0, cl.viewangles,
			513, 0, 0, 0, 0, 0, 0.01, &step));
	cl_entities[32].model = previous;
	cl.worldmodel = world;
	cls.signon = signon;
	view->baseline = saved;
	cl.viewentity = old_view;
}

static int list_cancellations, interrupt_list;

int Host_TryHWCancelDownload (void)
{
	list_cancellations++;
	return interrupt_list ? 3 : 0;
}

static int signon_disconnects, interrupt_disconnect;

int Host_TryHWDisconnect (void)
{
	signon_disconnects++;
	if (!interrupt_disconnect)
		hwcl_state = hwcl_disconnected;
	return interrupt_disconnect ? 3 : 0;
}

static void rejected_serverdata (void)
{
	byte header[] = { HW_SVC_SERVERDATA, 99, 0, 0, 0, svc_nop };
	hwcl_state_t saved = hwcl_state;
	hwcl_command_fields_t fields = hwcl_command_fields;
	byte wire[64];
	sizebuf_t queue;
	int protocol = 24, server = 7, view = 1;
	int before = signon_disconnects;
	SZ_Init (&queue, wire, sizeof(wire));
	fields.protocol = &protocol;
	fields.servercount = &server;
	fields.entity = &view;
	fields.reliable = &queue;
	hwcl_state = hwcl_connected;
	interrupt_list = 1;
	packet_begin (header, sizeof(header));
	assert (HWCL_TryServerMessage (sizeof(header), &fields) == 3);
	assert (msg_readcount == 1 && protocol == 24 && signon_disconnects == before);
	interrupt_list = 0;
	for (int stage = 0; stage < 3; stage++) {
		cancel_print = stage == 0;
		interrupt_disconnect = stage == 1;
		packet_begin (header, sizeof(header));
		int result = HWCL_TryServerMessage (sizeof(header), &fields);
		assert (result == (stage < 2 ? 3 : 0) && signon_disconnects == before + stage);
		assert (protocol == 99 && server == 7 && view == 1 && !queue.cursize);
		assert (MSG_ReadByte () == svc_nop);
	}
	assert (!strcmp (diagnostic, "HexenWorld server returned unsupported protocol 99.\n"));
	hwcl_state = saved;
	MSG_BeginReading ();
}

static int packet_action;
static int handshake_restarts;
int Host_TryHWRestartHandshake (void)
{
	assert (hwcl_state == hwcl_disconnected);
	handshake_restarts++;
	hwcl_state = hwcl_connecting;
	return 0;
}

static hwcl_dltype_t requested_list;
static int interrupt_walk;
int Host_TryHWRequestNextDownload (hwcl_dltype_t list)
{
	requested_list = list;
	return interrupt_walk ? 3 : 0;
}

int Host_TryHWWriteBlock (int offset, int size, int *written)
{
	download_size = size;
	download_offset = offset;
	download_calls++;
	if (packet_action == 1) return 3;
	*written = size;
	return 0;
}

int Host_TryHWInstallDownload (void)
{
	download_installs++;
	if (packet_action == 2) hwcl_state = hwcl_disconnected;
	return 0;
}

int Host_TryDownloadProgress (const char *text, int *ended)
{
	assert (text[0] == '[');
	if (ended) *ended = 0;
	return 0;
}

static void reconnect_message (void)
{
	byte packet[] = "\011reconnect\n\0\054\021";
	byte data[32];
	hwcl_state_t saved = hwcl_state;
	sizebuf_t saved_queue = hwcl_netchan.message;
	hwcl_command_fields_t fields = hwcl_command_fields;
	hwcl_settings_t settings = {0};
	int before = signon_disconnects;
	fields.settings = &settings;
	SZ_Init (&hwcl_netchan.message, data, sizeof(data));
	MSG_WriteStringCmd (&hwcl_netchan.message, "kill");
	for (int stage = 0; stage < 3; stage++) {
		hwcl_state = stage == 2 ? hwcl_connected : hwcl_connecting;
		interrupt_disconnect = stage == 0;
		transition = settings.chokecount = 0;
		packet_begin (packet, sizeof(packet) - 1);
		int result = HWCL_TryServerMessage (sizeof(packet) - 1, &fields);
		assert (result == (stage ? 0 : 3) && transition == HWCL_RECONNECT);
		assert (settings.chokecount == (stage ? 17 : 0));
		assert (handshake_restarts == (stage != 0));
		assert (signon_disconnects == before + (stage ? 2 : 1));
		assert (hwcl_netchan.message.cursize == (stage == 2 ? 11 : 6));
	}
	assert (!memcmp (data, "\004kill\0\004new", 11));
	hwcl_netchan.message = saved_queue;
	hwcl_state = saved;
	MSG_BeginReading ();
}

static void server_message_loop (void)
{
	byte packet[] = { HW_SVC_DOWNLOAD, 1, 0, 50, 42, 44, 17, HW_SVC_DISCONNECT, 44, 99 };
	hwcl_command_fields_t fields = hwcl_command_fields;
	hwcl_transfer_t transfer = {.name = "maps/x.bsp", .list = hwcl_dl_model};
	hwcl_settings_t settings = {0};
	hwcl_state_t saved = hwcl_state;
	int before = signon_disconnects;
	byte data[32];
	sizebuf_t queue;
	fields.reliable = &queue;
	fields.settings = &settings;
	fields.transfer = &transfer;
	for (int stage = 0; stage < 3; stage++) {
		SZ_Init (&queue, data, sizeof(data));
		transfer.bytes = 0;
		packet[3] = stage == 2 ? 100 : 50;
		hwcl_state = hwcl_connected;
		settings.chokecount = 0;
		packet_action = stage;
		packet_begin (packet, sizeof(packet));
		int result = HWCL_TryServerMessage (sizeof(packet), &fields);
		assert (result == (stage == 1 ? 3 : 0));
		assert (transfer.bytes == (stage == 1 ? 0 : 1));
		assert (queue.cursize == (stage ? 0 : (int)sizeof("\004nextdl")));
		if (!stage) assert (!memcmp (data, "\004nextdl", sizeof("\004nextdl")));
		assert (settings.chokecount == (stage ? 0 : 17));
		assert (msg_readcount == (stage ? 5 : 8) && signon_disconnects == before + 1);
	}
	packet_action = 0;
	hwcl_state = saved;
	MSG_BeginReading ();
}

static void precache_lists (void)
{
	char names[4][MAX_QPATH] = {"reserved", "", "", "guard"};
	char models[4][MAX_QPATH] = {"reserved", "", "", "guard"};
	int sounds_count = 1, models_count = 1, end;
	const hwcl_precache_list_t lists[] = {{names, 3, &sounds_count}, {models, 3, &models_count}};
	byte legacy[] = {HW_SVC_SOUNDLIST, 'a', 0, 'b', 0, 'c', 0, 0, svc_nop};
	byte chunk[] = {HW_SVC_SOUNDLIST, 1, 0, 0, 0, 'x', 0, 0, 9, 0, 0, 0, HW_SVC_SERVERDATA};
	byte full[] = {HW_SVC_MODELLIST, 2, 0, 0, 0, 'z', 0, 0, 0, 0, 0, 0, svc_nop};
	byte invalid[][5] = {{45, 3, 0, 0, 0}, {45, 255, 255, 255, 255}, {45, 255, 255, 255, 127}};
	byte longname[MAX_QPATH + 5];
	int dirty = 0;

	byte data[64];	/* Holds both signed offsets below. */
	sizebuf_t queue;
	SZ_Init (&queue, data, sizeof(data));
	byte extreme[] = {0, 0, 0, 0, 0, 0, 0, 0, 128, svc_nop};
	packet_begin (extreme, sizeof(extreme));
	assert (!HWCL_TryPrecacheList (lists, true, 100, &dirty, -2147483647 - 1, &queue, &end) && !end);
	static const byte limits[] = "\004modellist -2147483648 -2147483648";
	assert (queue.cursize == sizeof(limits) && !memcmp (data, limits, sizeof(limits)));
	assert (MSG_ReadByte () == svc_nop);
	queue.cursize = 0;
	dirty = 0;

	hwcl_command_fields_t fields = hwcl_command_fields;
	int protocol = 25, server = 7, command;
	fields.lists = lists;
	fields.protocol = &protocol;
	fields.servercount = &server;
	fields.models_dirty = &dirty;
	fields.reliable = &queue;
	interrupt_list = 1;
	packet_begin (legacy, sizeof(legacy));
	assert (HWCL_TryNextCommand (sizeof(legacy), &fields, &command) == 3);
	assert (command == -1 && sounds_count == 1 && list_cancellations == 1 && MSG_ReadByte () == svc_nop);
	interrupt_list = 0;
	packet_begin (legacy, sizeof(legacy));
	interrupt_walk = 1;
	assert (HWCL_TryServerMessage (sizeof(legacy), &fields) == 3);
	assert (requested_list == hwcl_dl_sound && sounds_count == 3 && list_cancellations == 2 && !dirty);
	assert (!queue.cursize && !strcmp(names[1], "a") && !strcmp(names[2], "b") && MSG_ReadByte () == svc_nop);
	protocol = 26;
	packet_begin (chunk, sizeof(chunk));
	assert (!HWCL_TryNextCommand (sizeof(chunk), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && list_cancellations == 2 && !dirty && !strcmp(names[2], "x"));
	server = 42;
	chunk[0] = HW_SVC_MODELLIST;
	packet_begin (chunk, sizeof(chunk));
	assert (!HWCL_TryNextCommand (sizeof(chunk), &fields, &command));
	assert (command == HW_SVC_SERVERDATA && models_count == 1 && msg_readcount == sizeof(chunk));
	static const byte requests[] = "\004soundlist 7 9\0\004modellist 42 9";
	assert (queue.cursize == sizeof(requests) && !memcmp (data, requests, sizeof(requests)));
	assert (dirty && !msg_badread);
	server = 7;
	queue.cursize = 0;
	dirty = 0;
	packet_begin (full, sizeof(full));
	assert (HWCL_TryServerMessage (sizeof(full), &fields) == 3);
	assert (requested_list == hwcl_dl_model && models_count == 3 && list_cancellations == 3);
	assert (dirty && !queue.cursize && !strcmp(models[2], "x") && MSG_ReadByte () == svc_nop);
	assert (!strcmp (models[3], "guard") && !models[1][0]);
	byte skins[] = "\011skins\n\0\001";
	packet_begin (skins, sizeof(skins) - 1);
	assert (HWCL_TryServerMessage (sizeof(skins) - 1, &fields) == 3);
	assert (requested_list == hwcl_dl_skin && MSG_ReadByte () == svc_nop);
	interrupt_walk = 0;
	dirty = 0;
	for (int i = 0; i < 3; i++)
	{
		packet_begin (invalid[i], sizeof(invalid[i]));
		assert (!HWCL_TryNextCommand (sizeof(invalid[i]), &fields, &command));
		assert (command == HW_SVC_DISCONNECT && models_count == 3 && list_cancellations == 3);
		assert (!strcmp (diagnostic, "HexenWorld model list offset out of range.\n"));
		assert (!dirty && !queue.cursize);
	}
	cancel_print = 1;
	invalid[0][0] = HW_SVC_SOUNDLIST;
	packet_begin (invalid[0], sizeof(invalid[0]));
	assert (HWCL_TryNextCommand (sizeof(invalid[0]), &fields, &command) == 3);
	assert (command == -1 && list_cancellations == 3 && !dirty && !queue.cursize && msg_readcount == sizeof(invalid[0]));
	cancel_print = 0;
	for (int len = 5; len < 12; len++)
	{
		packet_begin (chunk, len);
		dirty = 0;
		assert (!HWCL_TryNextCommand (len, &fields, &command) && command == -1 && list_cancellations == 3);
		assert (msg_badread && dirty && !queue.cursize);
	}
	sounds_count = 1;
	memset (longname, 'p', sizeof(longname));
	longname[MAX_QPATH + 2] = longname[MAX_QPATH + 3] = 0;
	longname[MAX_QPATH + 4] = svc_nop;
	packet_begin (longname, sizeof(longname));
	assert (!HWCL_TryPrecacheList (lists, false, 24, &dirty, 7, &queue, &end) && end == 2);
	assert (strlen(names[1]) == MAX_QPATH - 1 && MSG_ReadByte () == svc_nop);
	packet_begin (longname, sizeof(longname));
	sounds_count = 3;
	assert (!HWCL_TryPrecacheList (lists, false, 25, &dirty, 7, &queue, &end) && end == 3);
	assert (!strcmp(names[0], "reserved") && !strcmp(names[3], "guard"));
}

static void packed_models (void)
{
	qmodel_t *ravens[2], *missiles[2];
	qmodel_t *saved[7];
	static qmodel_t loaded[7];
	int count = hwcl_model_count;
	static const char names[][MAX_QPATH] = {
		"models/ball.mdl", "models/ball.mdl.bak", "MODELS/Ball.MDL",
		"models/ball.mdl", "models/ravproj.mdl", "models/vindsht1.mdl", "models/newmmis.mdl"
	};
	static char previous[sizeof(names)];

	memcpy (previous, hwcl_model_names, sizeof(names));
	memcpy (hwcl_model_names, names, sizeof(names));
	memcpy (saved, cl.model_precache, sizeof(saved));
	for (int i = 0; i < 7; i++)
		cl.model_precache[i] = &loaded[i];
	hwcl_model_count = 2;
	hwcl_packed_models_dirty = true;
	HWCL_PackedModels (ravens, missiles);
	assert (!ravens[0] && !ravens[1] && !missiles[0] && !missiles[1]);
	hwcl_model_count = 7;
	hwcl_packed_models_dirty = true;
	cl.model_precache[2] = NULL;
	HWCL_PackedModels (ravens, missiles);
	assert (!hwcl_packed_models_dirty && !missiles[0] && missiles[1] == &loaded[6]);
	assert (ravens[0] == &loaded[4] && ravens[1] == &loaded[5]);
	cl.model_precache[2] = &model;
	HWCL_PackedModels (ravens, missiles);
	assert (missiles[0] == &model);
	/* The previous map left both published and unfinished list entries. */
	hwcl_sound_count = 2;
	strcpy (hwcl_sound_names[1], "old.wav");
	strcpy (hwcl_sound_names[MAX_SOUNDS - 1], "late.wav");
	strcpy (hwcl_model_names[MAX_MODELS - 1], "models/late.mdl");
	HWCL_ResetPrecache (hwcl_model_names, hwcl_sound_names, &hwcl_model_count,
			&hwcl_sound_count, &hwcl_packed_models_dirty);
	assert (hwcl_model_count == 1 && hwcl_sound_count == 1);
	assert (!hwcl_model_names[2][0] && !hwcl_model_names[MAX_MODELS - 1][0]);
	assert (!hwcl_sound_names[1][0] && !hwcl_sound_names[MAX_SOUNDS - 1][0]);
	HWCL_PackedModels (ravens, missiles);
	assert (!ravens[0] && !ravens[1] && !missiles[0] && !missiles[1]);
	memcpy (hwcl_model_names, previous, sizeof(names));
	memcpy (cl.model_precache, saved, sizeof(saved));
	hwcl_model_count = count;
	hwcl_sound_count = 0;
	hwcl_packed_models_dirty = true;
}

static byte entries[HWCL_MAX_PACKED_MISSILES + HWCL_MAX_PACKED_RAVENS];
static int flyer_calls;

static void record_flyer (int entry, entity_t *ent)
{
	assert (ent->model && flyer_calls < (int)sizeof(entries));
	entries[flyer_calls++] = entry;
}

static void packed_poses (void)
{
	static qmodel_t second;
	qmodel_t *models[2] = {&model, NULL};
	static entity_t ents[HWCL_MAX_PACKED_MISSILES + HWCL_MAX_PACKED_RAVENS];
	entity_t *visible[65] = {&ents[63]};
	int used;
	hwcl_packed_raven_t raven = {{1, 2, 3}, {4, 5, 6}, 7, 1};
	hwcl_packed_missile_t missile = {{10, 11, 12}, 15};
	vec3_t spin = {0, 32, 64};
	int flags = SCALE_TYPE_UNIFORM | SCALE_ORIGIN_CENTER;
	hwcl_packed_missile_t missiles[HWCL_MAX_PACKED_MISSILES] = {0};
	hwcl_packed_raven_t ravens[HWCL_MAX_PACKED_RAVENS] = {0};
	mz_hwpooled_t pool[HWCL_MAX_PACKED_MISSILES + HWCL_MAX_PACKED_RAVENS];
	qmodel_t *raven_models[2] = {&second, &model};
	unsigned int handed = 0;
	vec3_t angles = {7, 0, 0};
	unsigned int serial = ~0u;
	int raven_count = 7, missile_count = 32;

#define PREPARE(dt, seq, nm, nr) HWCL_PreparePackedFrame (angles, dt, seq, &handed, \
		pool, missiles, nm, models, ravens, nr, raven_models)
	assert (PREPARE (0.125, 0, 0, 0) == -1);
	assert (angles[0] == 7 && angles[1] == 37.5f && angles[2] == 50);
	assert (PREPARE (0.125, serial, missile_count, raven_count) == 39);
	pool[0].type = 17;
	assert (PREPARE (0.125, serial, missile_count, raven_count) == -1);
	assert (pool[0].type == 17);
	assert (angles[1] == 112.5f && angles[2] == 150);
	HWCL_BeginPackedMessage (&raven_count, &missile_count, &serial);
	assert (!raven_count && !missile_count && serial == 0);
	assert (PREPARE (0, serial, missile_count, raven_count) == 0);
	assert (PREPARE (0, serial, missile_count, raven_count) == -1);
	assert (handed == 0 && angles[1] == 112.5f && angles[2] == 150);
	HWCL_BeginPackedMessage (&raven_count, &missile_count, &serial);
	assert (PREPARE (0, serial, 0, 0) == 0);

	missiles[0] = missile;
	missiles[31].type = 1;
	ravens[0] = raven;
	ravens[31].origin[2] = 99;
	assert (PREPARE (0, ++serial, 32, 32) == 64);
	assert (!pool[0].nails && pool[0].type == 15 && !pool[0].model && pool[0].origin[1] == 11);
	assert (!pool[31].nails && pool[31].model == &model && pool[31].type == 1);
	assert (pool[32].nails && pool[32].type == 1 && pool[32].model == &model && pool[32].origin[0] == 1);
	assert (pool[63].nails && pool[63].model == &second && pool[63].origin[2] == 99);
	assert (PREPARE (0, ++serial, 1, 1) == 2);
#undef PREPARE
	assert (!pool[0].model && pool[1].nails && pool[1].model == &model);

	ents[0].frame = 41;
#define PROJECT(room, nr, rm, nm) \
	(flyer_calls = 0, used = 1, HWCL_ProjectFlyers (ents, visible, &used, 1 + (room), record_flyer, \
			ravens, nr, rm, missiles, nm, models, colors, spin, flags))
	assert (!PROJECT (0, 1, raven_models, 1) && !flyer_calls && used == 1);
	assert (!PROJECT (64, 1, models, 1) && !flyer_calls && used == 1);
	assert (ents[0].frame == 41);
	/* Skip the first raven and missile without shifting their tracking slots. */
	missiles[1].type = 1;
	ents[1].frame = 42;
	assert (PROJECT (1, 2, models, 2) == 1 && flyer_calls == 1 && used == 2);
	assert (entries[0] == 3 && ents[1].frame == 42);
	assert (PROJECT (64, 2, models, 2) == 2 && flyer_calls == 2 && used == 3);
	assert (entries[0] == 3 && entries[1] == 1 && ents[1].model == &model);
	models[1] = &second;
	assert (PROJECT (64, 32, models, 32) == 64 && flyer_calls == 64 && used == 65);
	assert (visible[0] == &ents[63]);
	for (int i = 0; i < 64; i++) assert (visible[i + 1] == &ents[i]);
	assert (entries[0] == 32 && entries[31] == 63 && entries[32] == 0 && entries[63] == 31);
	assert (ents[0].model == &second && ents[0].frame == 7 && ents[0].colormap == colors);
	assert (ents[0].origin[2] == 3 && ents[0].angles[1] == 5);
	assert (ents[32].model == &second && ents[32].scale == 50 && ents[32].drawflags == flags);
	assert (!ents[32].frame && ents[32].origin[1] == 11 && ents[32].angles[2] == 64);
	assert (PROJECT (1, 0, models, 2) == 1);
	assert (entries[0] == 0 && ents[0].angles[2] == 64);
	missiles[0].type = 1;
	assert (PROJECT (1, 0, models, 1) == 1);
#undef PROJECT
	assert (ents[0].model == &model && ents[0].scale == 10 && !ents[0].angles[1] && !ents[0].angles[2]);
}

char fs_gamedir_nopath[MAX_QPATH] = "siege";
const char *FS_GetBasedir (void) { return "/game"; }
const char *FS_GetUserbase (void) { return "/user"; }

static int string_loads, strings_available = 1, cancel_strings;
int Host_TryHWStrings (int *loaded)
{
	extern int world_builds;
	string_loads++;
	assert (world_builds == string_loads + 1); /* first build cancelled */
	if (cancel_strings) return 3;
	*loaded = strings_available;
	return 0;
}

static void hw_model_list (void)
{
	extern const char *cancel_precache;
	extern int world_builds, cancel_world;
	static const char sparse[][MAX_QPATH] = {"", "", "player.mdl"};
	static const char no_world[][MAX_QPATH] = {"", "missing", "*1"};
	static const char brushes[][MAX_QPATH] = {"", "maps/start.bsp", "", "*1"};
	static const char names[][MAX_QPATH] = {"", "maps/start.bsp", "", "player.mdl", "missing", "*2"};

	cl.model_precache[MAX_MODELS - 1] = &model;
	cancel_precache = no_world[2];
	assert (!HWCL_TryLoadModels (no_world, 3));
	assert (!cl.model_precache[1] && !cl.model_precache[MAX_MODELS - 1]);
	/* Inline models skip downloads, not loading. Cancel at the brush after the gap. */
	assert (HWCL_TryLoadModels (brushes, 4) == 3);
	assert (cl.model_precache[1] && !cl.model_precache[2] && !cl.model_precache[3]);
	cancel_precache = names[3];
	assert (HWCL_TryLoadModels (names, 6) == 3);
	assert (cl.model_precache[1] && !cl.model_precache[2] && !cl.model_precache[3]);
	cancel_precache = NULL;
	assert (HWCL_TryLoadModels (names, 6) == 1);
	assert (!strcmp (failure, "HexenWorld missing model: missing\n"
			"Install hw/pak4.pak and the server's siege mod assets under /game (or /user).\n"
			"Siege additionally needs siege/maps/siege.bsp and its mod assets."));
	assert (!strcmp (cl.model_precache[3]->name, "player.mdl") && !cl.model_precache[5]);
	/* HW must replace local reservations even for classes unavailable in H2. */
	for (int i = 0; i < MAX_PLAYER_CLASS; ++i)
		player_models[i] = &model;
	cancel_precache = "necro.mdl";
	assert (HWCL_TryLoadModels (names, 4) == 3);
	assert (player_models[0] == cl.model_precache[3]);
	assert (!strcmp (player_models[1]->name, "crusader.mdl"));
	assert (player_models[2] == &model && player_models[4] == &model);
	cancel_precache = NULL;
	assert (!world_builds);
	cancel_world = 1;
	assert (HWCL_TryLoadModels (names, 4) == 3);
	assert (world_builds == 1 && !string_loads);
	cancel_world = 0;
	assert (!HWCL_TryLoadModels (names, 4) && cl.model_precache[1]);
	assert (player_models[2] && player_models[2] != &model);
	assert (!strcmp (player_models[3]->name, "assassin.mdl"));
	assert (!player_models[4]);
	assert (world_builds == 2);
	assert (!HWCL_TryLoadModels (sparse, 3) && !cl.model_precache[1]);
	assert (!HWCL_TryLoadModels (names, 1) && !cl.model_precache[1]);
	assert (world_builds == 2 && string_loads == 1);
	assert (!cl.model_precache[1] && !cl.model_precache[3]);
	cancel_strings = 1;
	assert (HWCL_TryLoadModels (names, 4) == 3);
	cancel_strings = strings_available = 0;
	assert (!HWCL_TryLoadModels (names, 4) && cl.model_precache[1]);
	assert (!strcmp (diagnostic, "HexenWorld: no strings.txt for siege; game messages "
			"(obituaries, pickups) will not be shown\n"));
	cancel_print = 1;
	assert (HWCL_TryLoadModels (names, 4) == 3 && string_loads == 4);
	cancel_print = 0;
	strings_available = 1;
}

static void hw_sound_list (void)
{
	extern const char *cancel_precache;
	extern int sound_finishes;
	static const char names[][MAX_QPATH] = {"reserved", "first.wav", "", "stop.wav", "last.wav"};
	int finished = sound_finishes;

	cl.sound_precache[MAX_SOUNDS - 1] = &test_sfx;
	cancel_precache = names[3];
	assert (HWCL_TryLoadSounds (names, 5) == 3);
	assert (!cl.sound_precache[0] && cl.sound_precache[1] && !cl.sound_precache[2]);
	assert (!cl.sound_precache[3] && !cl.sound_precache[4] && !cl.sound_precache[MAX_SOUNDS - 1]);
	assert (sound_finishes == finished);
	/* The HW bank follows the completed server list, even on an empty map. */
	cancel_precache = "misc/teleprt5.wav";
	assert (HWCL_TryLoadSounds (names, 5) == 3);
	assert (cl.sound_precache[4] && sound_finishes == finished + 1);
	assert (HWCL_TryLoadSounds (names, 1) == 3);
	assert (!cl.sound_precache[4] && sound_finishes == finished + 2);
	cancel_precache = NULL;
	assert (!HWCL_TryLoadSounds (names, 5));
	assert (!cl.sound_precache[2] && cl.sound_precache[3] && cl.sound_precache[4]);
	assert (!HWCL_TryLoadSounds (names, 1));
	assert (!cl.sound_precache[1] && !cl.sound_precache[4] && sound_finishes == finished + 4);
}

int main (void)
{
	const int h2[] = {18, 19, 20, 21, 100};
	const int hw[] = {24, 25, 26, 100};
	vid.colormap = colors;
	hw_model_list ();
	cl.worldmodel = cl.model_precache[300] = &model;
	precache_lists ();
	hw_sound_list ();
	packed_models ();
	packed_poses ();
	lightstyles ();
	scoreboard_updates ();
	hw_score_packets ();
	lightstyle_packet ();
	hw_viewmodel_packets ();
	hw_skipped_presentation ();
	hw_hud ();
	damage_messages ();
	reliable_commands ();
	hw_handshake_deadlines ();
	hud_numbers ();
	scoreboard_ranking ();
	player_translation_indices ();
	hw_connect_packet ();
	hw_recent_servers ();
	hw_connectionless_replies ();
	hw_stufftext ();
	hw_server_settings ();
	hw_appearance ();
	rejected_serverdata ();
	server_message_loop ();
	reconnect_message ();
	hw_finish_signon ();
	test_static_sound_units ();
	test_hw_sound_channel ();
	world_fx ();
	particles ();
	plaques ();
	display_messages ();
	hw_prediction_reset ();
	hw_inventory ();
	packet_walk ();
	packet_baseline ();
	render_model_selection ();
	weapon_pose ();
	camera_pose ();
	player_view_baseline ();
	packet_dump ();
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
	prediction_pose ();
	prediction_trace ();
	puts("PASS H2/HW baseline and static fields, activation, rejection and cursors");
	return 0;
}

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Trace native VM calls, host actions, diagnostics, state and wire bytes.
 * The generator builds original C; only the replay uses PR_EXEC_LIVE. */
#include <stddef.h>
#include <setjmp.h>
#include <stdint.h>
#include "quakedef.h"
#include "pr_server.h"

#ifdef H2W
#define SV_NETMSG(c) (c)->netchan.message
#else
#include "inventory.inc"
#endif
#include "builtins.inc"

#define EMIT(v) fwrite(&(v), sizeof(v), 1, trace)
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)

/* Hash the complete ordered binary stream within each labelled record.
 * The large, mostly empty native state snapshots still count byte for byte. */
static FILE *trace;
static char *raw;
static size_t length;
static int calls;
static const char *fatal_case;

static void record(const char *kind, int index)
{
	CHECK(!fflush(trace) && length && calls);
	uint64_t digest = UINT64_C(14695981039346656037);
	for (size_t i = 0; i < length; ++i)
		digest = (digest ^ (byte)raw[i]) * UINT64_C(1099511628211);
	printf("%s %d %d %zu %016llx\n", kind, index, calls, length, (unsigned long long)digest);
	CHECK(!fseek(trace, 0, SEEK_SET));
	calls = 0;
}

server_t sv;
#ifdef PR_EXEC_LIVE
#include "sv_effect_pool.inc"
#endif
server_static_t svs;
sv_globals_t sv_globals;
client_t *host_client;
qboolean ignore_precache;
static float globals[32];
float *pr_globals = globals;
static edict_t entities[64];
static jmp_buf failure;
static int cancel_class;
static const char *const strings[] = {
	"", "shard", "SHARD", "unknown", "a\377b\200c", " invalid",
	"abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz"
};

const char *PR_GetString(int handle)
{
	CHECK(handle >= 0 && (size_t)handle < sizeof(strings)/sizeof(*strings));
	return strings[handle];
}
int NUM_FOR_EDICT(edict_t *entity)
{
	int number = ((byte *)entity - (byte *)sv.edicts) / sizeof(edict_t);
	if (number < 0 || number >= sv.num_edicts)
		PR_RunError("invalid edict %d", number);
	fprintf(trace, "edict %d\n", number);
	return number;
}
void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	fprintf(trace, "print %u ", flags);
	va_start(ap, fmt);
	vfprintf(trace, fmt, ap);
	va_end(ap);
}
void PR_RunError(const char *fmt, ...)
{
	va_list ap;
	fprintf(trace, "QC error ");
	va_start(ap, fmt);
	vfprintf(trace, fmt, ap);
	va_end(ap);
	longjmp(failure, 1);
}

static void snapshot(const sizebuf_t *msg)
{
	EMIT(msg->overflowed);
	EMIT(msg->cursize);
	if (msg->cursize)
		fwrite(msg->data, 1, msg->cursize, trace);
}

void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(trace, fmt, ap);
	va_end(ap);
	fprintf(trace, "fatal host %td\n", host_client - svs.clients);
	snapshot(&sv.reliable_datagram);
	EMIT(sv.Effects[7]);
#ifdef H2W
	EMIT(entities[2].v);
	EMIT(svs.clients[1].playerclass);
	EMIT(svs.clients[1].siege_team);
	EMIT(svs.clients[1].sendinfo);
	snapshot(&sv.multicast);
	for (int i = 0; i < MAX_CLIENTS; i++)
		snapshot(&SV_NETMSG(&svs.clients[i]));
#endif
	CHECK(fatal_case);
	record(fatal_case, 42);
	exit(42);
}

#define BUFFER(a) ((sizebuf_t){ .data = (a), .maxsize = sizeof(a) })

static void message(sizebuf_t *msg)
{
	snapshot(msg);
	SZ_Clear(msg);
}

#ifdef H2W
vec3_t vec3_origin;
cvar_t dmMode, timelimit, fraglimit;
static float losses;
static int cancel_multicast;
static byte client_messages[MAX_CLIENTS][32];
void Info_SetValueForKey(char *s, const char *key, const char *value, size_t size)
{
	CHECK(s == host_client->userinfo);
	fprintf(trace, "info %td %s=%s %zu\n", host_client - svs.clients, key, value, size);
	if (cancel_class)
		PR_RunError("userinfo cancelled");
}
void SV_Multicast(vec3_t origin, int to)
{
	CHECK(origin == vec3_origin);
	fprintf(trace, "all %d\n", to);
}
void SV_MulticastSpecific(unsigned clients, qboolean reliable)
{
	fprintf(trace, "specific %x %d\n", clients, reliable);
	if (cancel_multicast)
		PR_RunError("multicast cancelled");
}
#else
unsigned info_mask, info_mask2;
static client_t clients[2];
static ex_item_t items[MAX_ITEMS_EX];
static ex_inventory_page_t pages[2];
#ifdef GLQUAKE
qboolean isDedicated;
static struct qmodel_s models[2];
#endif
void Host_ClientCommands(const char *fmt, ...)
{
	va_list ap;
	fprintf(trace, "command %td %a ", host_client - svs.clients, host_client->playerclass);
	va_start(ap, fmt);
	vfprintf(trace, fmt, ap);
	va_end(ap);
	if (cancel_class)
		PR_RunError("command cancelled");
}
#endif

/* A host error terminates just this call. Keep globals and outgoing messages
 * observable on both successful and failing paths. */
static void call(void (*fn)(void))
{
	if (!setjmp(failure))
	{
		fn();
		CHECK(host_client == svs.clients);
	}
	else
	{
		fprintf(trace, "cancelled host %td\n", host_client - svs.clients);
		host_client = svs.clients;
	}
	calls++;
	EMIT(globals);
	message(&sv.reliable_datagram);
#ifdef H2W
	message(&sv.multicast);
#endif
}

static void classes(void)
{
	static const float values[] = { 2.75f, 5, 5.25f, 6, 7 };
	int ids[] = { 0, 1, SV_MAXCLIENTS, SV_MAXCLIENTS + 1 };
	for (unsigned i = 0; i < sizeof(ids)/sizeof(*ids); i++)
	{
		int id = ids[i];
		G_INT(OFS_PARM0) = id * sizeof(edict_t);
		entities[id].v.level = 62.75f;
		for (unsigned j = 0; j < sizeof(values)/sizeof(*values); j++)
		{
			G_FLOAT(OFS_PARM1) = values[j];
#ifdef H2W
			for (int mode = 0; mode < 4; mode++)
			{
				dmMode.integer = (mode & 1) ? DM_SIEGE : 0;
				sv_globals.defLosses = (mode & 2) ? &losses : NULL;
				call(PF_setsiegeteam);
				call(PF_setclass);
				EMIT(entities[id].v);
				if (id >= 1 && id <= SV_MAXCLIENTS)
				{
					client_t *cl = &svs.clients[id - 1];
					EMIT(cl->siege_team);
					EMIT(cl->playerclass);
					EMIT(cl->sendinfo);
					EMIT(cl->name);
				}
			}
#else
			call(PF_setclass);
			EMIT(entities[id].v);
			EMIT(clients[0].playerclass);
			EMIT(clients[1].playerclass);
#endif
			record("class", id * 10 + (int)j);
		}
	}
}

static void cancel_class_change(void)
{
	G_INT(OFS_PARM0) = 2 * sizeof(edict_t);
	G_FLOAT(OFS_PARM1) = 3.75f;
#ifdef H2W
	svs.clients[1].sendinfo = false;
#endif
	cancel_class = 1;
	call(PF_setclass);
	cancel_class = 0;
	EMIT(entities[2].v);
	EMIT(svs.clients[1].playerclass);
#ifdef H2W
	EMIT(svs.clients[1].sendinfo);
#endif
	record("cancel", 0);
}

static void fill(sizebuf_t *msg, int remaining)
{
	msg->allowoverflow = true;
	msg->cursize = msg->maxsize - remaining;
	memset(msg->data, 0x7e, msg->cursize);
}

static void overflow_end(void)
{
#ifdef H2W
	sizebuf_t *msg = &sv.multicast;
#else
	sizebuf_t *msg = &sv.reliable_datagram;
#endif
	sv.Effects[7].type = 3;
	G_FLOAT(OFS_PARM1) = 7;
	fill(msg, 1);
	call(PF_endeffect);
	EMIT(sv.Effects[7].type);
	record("overflow", 0);
}

static void slots(void)
{
	static const float indices[] = { -0.25f, -1, NAN, INFINITY, MAX_EFFECTS, -0.0f, 1, MAX_EFFECTS - 0.25f };
	for (unsigned i = 0; i < sizeof(indices)/sizeof(*indices); ++i)
	{
		sv.Effects[0].type = sv.Effects[MAX_EFFECTS - 1].type = 3;
#ifdef H2W
		G_FLOAT(OFS_PARM0) = indices[i];
		G_FLOAT(OFS_PARM1) = 3.5f;
		call(PF_turneffect);
		call(PF_updateeffect);
		G_FLOAT(OFS_PARM1) = 4;
		call(PF_updateeffect);
#endif
		G_FLOAT(OFS_PARM1) = indices[i];
		call(PF_endeffect);
		EMIT(sv.Effects);
		call(PF_endeffect);
		record("slot", i);
	}
}

#ifdef H2W
static void siege_clients(void)
{
	const client_state_t states[] = { cs_connected, cs_free, cs_zombie, cs_spawned };
	for (int i = 0; i < MAX_CLIENTS; i++)
	{
		svs.clients[i].state = states[i % 4];
		SV_NETMSG(&svs.clients[i]) = BUFFER(client_messages[i]);
	}
	timelimit.value = -9.125f;
	fraglimit.value = 256.25f;
}

static void hw_effects(void)
{
	int types[] = { CE_SCARABCHAIN, CE_HWSHEEPINATOR, CE_HWXBOWSHOOT, CE_HWDRILLA, CE_QUAKE };
	struct EffectT *slot = &sv.Effects[7];
	G_FLOAT(OFS_PARM0) = 7.75f;
	G_FLOAT(OFS_PARM3) = -23.25f;
	G_FLOAT(OFS_PARM3+1) = 88.0625f;
	G_FLOAT(OFS_PARM3+2) = 13;
	G_FLOAT(OFS_PARM4) = 281.75f;
	G_FLOAT(OFS_PARM5) = -0.0f;
	G_FLOAT(OFS_PARM5+1) = 135.25f;
	G_FLOAT(OFS_PARM5+2) = -301.875f;
	for (unsigned i = 0; i < sizeof(types)/sizeof(*types); ++i)
	{
		int kind = types[i];
		G_FLOAT(OFS_PARM1) = kind + 0.125f;
		for (int cmd = 0; cmd < 256; cmd++)
		{
			/* Unused velocity selectors exceed the C array. */
			if ((kind == CE_HWSHEEPINATOR || kind == CE_HWXBOWSHOOT) &&
			    !(cmd & 1) && ((cmd >> 4) & 7) >= 5)
				continue;
			memset(slot, 0x55, sizeof(*slot));
			slot->type = kind;
			slot->ef.Xbow.activebolts = 255;
			slot->ef.Xbow.turnedbolts = 0;
			if (kind == CE_SCARABCHAIN)
				G_INT(OFS_PARM2) = cmd * sizeof(edict_t);
			else
				G_FLOAT(OFS_PARM2) = cmd + 0.875f;
			call(PF_updateeffect);
			EMIT(*slot);
			record("update", kind * 256 + cmd);
			if ((kind == CE_SCARABCHAIN && cmd == 12) || kind == CE_QUAKE)
				break;
		}
	}
	call(PF_turneffect);
	EMIT(*slot);
	record("turn", 0);

	/* A chain has already committed its header and state when the host
	 * resolves the target. A cancelled resolution must not multicast. */
	G_FLOAT(OFS_PARM1) = slot->type = CE_SCARABCHAIN;
	G_INT(OFS_PARM2) = 11 * sizeof(edict_t);
	sv.num_edicts = 11;
	call(PF_updateeffect);
	EMIT(*slot);
	record("resolution", 0);
	sv.num_edicts = sizeof(entities)/sizeof(*entities);
	cancel_multicast = 1;
	call(PF_updateeffect);
	EMIT(*slot);
	record("multicast", 0);
	cancel_multicast = 0;

	/* Start on both sides of each write boundary, not just an empty
	 * buffer. A discarded prefix must not discard later fields. */
	G_FLOAT(OFS_PARM1) = slot->type = CE_HWXBOWSHOOT;
	G_FLOAT(OFS_PARM2) = 0xa0;
	for (int left = 0; left < 18; left++)
	{
		fill(&sv.multicast, left);
		call(PF_turneffect);
		EMIT(*slot);
		fill(&sv.multicast, left);
		call(PF_updateeffect);
		EMIT(*slot);
		record("boundary", left);
	}

	G_INT(OFS_PARM0) = 2 * sizeof(edict_t);
	G_FLOAT(OFS_PARM1) = 4.75f;
	sv_globals.defLosses = &losses;
	fill(&sv.reliable_datagram, 1);
	call(PF_setsiegeteam);
	fill(&sv.reliable_datagram, 2);
	call(PF_setclass);
	record("team-class", 0);

	siege_clients();
	fill(&SV_NETMSG(&svs.clients[0]), 1);
	fill(&SV_NETMSG(&svs.clients[2]), 0);
	fill(&SV_NETMSG(&svs.clients[3]), 2);
	call(PF_updateSiegeInfo);
	for (int i = 0; i < MAX_CLIENTS; i++)
		message(&SV_NETMSG(&svs.clients[i]));
	record("siege", 0);

	G_INT(OFS_PARM0) = sizeof(edict_t);
	sv.sound_precache[0] = strings[1];
	sv.sound_precache[1] = strings[2];
	sv.sound_precache[2] = strings[1];
	sv.sound_precache[4] = strings[3];
	for (int i = 1; i <= 3; i++)
	{
		G_INT(OFS_PARM1) = i;
		call(PF_weapon_sound);
		EMIT(entities[1].v.wpn_sound);
		record("sound", i);
	}
}
#else
static void h2_extras(void)
{
	info_mask = 0xa55a55aa;
	info_mask2 = ~info_mask;
	for (int mode = 0; mode < 8; mode++)
	{
		for (int i = -1; i <= 64; i++)
		{
			G_FLOAT(OFS_PARM0) = i;
			G_FLOAT(OFS_PARM1) = mode;
			call(PF_updateInfoPlaque);
			EMIT(info_mask);
			EMIT(info_mask2);
		}
		record("objective", mode);
	}
	call(PF_doWhiteFlash);
	record("flash", 0);
	sv.ex_items = items;
	sv.model_precache[0] = strings[2];
	sv.model_precache[1] = strings[1];
#ifdef GLQUAKE
	sv.models[0] = &models[0];
	sv.models[1] = &models[1];
#endif
	G_FLOAT(OFS_PARM2) = 0.25f;
	G_FLOAT(OFS_PARM3) = -0.0f;
	G_FLOAT(OFS_PARM4) = 8;
	for (int mode = 0; mode < 4; mode++)
	{
		sv.state = mode & 1 ? ss_active : ss_loading;
		ignore_precache = mode & 2 ? true : false;
#ifdef GLQUAKE
		isDedicated = mode == 2;
#endif
		for (int i = 0; i < 7; i++)
		{
			G_INT(OFS_PARM0) = i;
			G_FLOAT(OFS_PARM1) = (i % 3) + 0.875f;
			call(PF_strhash);
			call(PF_set_extra_flags);
			call(PF_set_fx_color);
#ifdef GLQUAKE
			EMIT(models[0].glow_settings);
			EMIT(models[1].glow_settings);
			EMIT(models[0].ex_flags);
			EMIT(models[1].ex_flags);
#endif
			call(PF_register_ex_item);
			EMIT(sv.num_ex_items);
			EMIT(items);
			record("item", mode * 7 + i);
		}
	}
	for (int i = 0; i < MAX_ITEMS_EX; i++)
		items[i].id = i + 1;
	for (int i = MAX_ITEMS_EX; i <= MAX_ITEMS_EX + 1; i++)
	{
		G_FLOAT(OFS_PARM1) = i;
		call(PF_register_ex_item);
		EMIT(sv.num_ex_items);
		EMIT(items);
		record("full", i);
	}
	for (int i = 0; i <= 3; i++)
	{
		G_INT(OFS_PARM0) = i * sizeof(edict_t);
		G_FLOAT(OFS_PARM1) = 13.5f;
		G_FLOAT(OFS_PARM2) = 5.75f;
		call(PF_update_ex_item);
		G_FLOAT(OFS_PARM2) = -2.5f;
		call(PF_update_ex_item);
		EMIT(pages);
		record("inventory", i);
	}
}
#endif

static void fatal_overflow(const char *scenario)
{
	sv.Effects[7].type = 3;
	G_FLOAT(OFS_PARM1) = 7;
#ifdef H2W
	sv.multicast.maxsize = 1;
	if (!strcmp(scenario, "end"))
		PF_endeffect();

	G_INT(OFS_PARM0) = 2 * sizeof(edict_t);
	sv_globals.defLosses = &losses;
	sv.reliable_datagram.maxsize = 2;
	if (!strcmp(scenario, "class"))
		PF_setclass();
	if (!strcmp(scenario, "team"))
		PF_setsiegeteam();
	if (!strcmp(scenario, "info"))
	{
		siege_clients();
		SV_NETMSG(&svs.clients[3]).maxsize = 1;
		PF_updateSiegeInfo();
	}

	G_FLOAT(OFS_PARM0) = 7;
	G_FLOAT(OFS_PARM2) = 0xa0;
	G_FLOAT(OFS_PARM3) = -34.25f;
	G_FLOAT(OFS_PARM4) = 123.0f;
	G_FLOAT(OFS_PARM5) = 91.0f;
	if (!strcmp(scenario, "turn"))
	{
		sv.multicast.maxsize = 3;
		sv.multicast.allowoverflow = true; /* time won't fit even after clearing */
		PF_turneffect();
	}
	if (!strcmp(scenario, "chain"))
	{
		sv.multicast.maxsize = 4;
		G_INT(OFS_PARM2) = 9 * sizeof(edict_t);
		G_FLOAT(OFS_PARM1) = sv.Effects[7].type = CE_SCARABCHAIN;
	}
	else if (!strcmp(scenario, "bolt"))
	{
		sv.multicast.maxsize = 4; /* velocity committed but no angles yet */
		G_FLOAT(OFS_PARM1) = sv.Effects[7].type = CE_HWXBOWSHOOT;
	}
	else
	{
		CHECK(!strcmp(scenario, "drill"));
		sv.multicast.maxsize = 5; /* fails before updating the origin */
		G_FLOAT(OFS_PARM1) = sv.Effects[7].type = CE_HWDRILLA;
	}
	PF_updateeffect();
#else
	CHECK(!strcmp(scenario, "end"));
	sv.reliable_datagram.maxsize = 1;
	PF_endeffect();
#endif
	abort();
}

#ifdef PR_EXEC_LIVE
static void grid(void)
{
#ifdef H2W
	for (int id = 0; id < MAX_CLIENTS; ++id)
	for (int level = 0; level < 128; ++level) {
		byte data[5] = {0xa5, 0, 0, 0, 0xa5};
		sizebuf_t msg = { .data = data + 1, .maxsize = 3 };
		VM_WriteClass(&msg, id, id % 8, level + 0.75f);
		CHECK(msg.cursize == 3);
		fwrite(data, 1, sizeof(data), stdout);
	}
#else
	for (unsigned mode = 0; mode < 8; ++mode)
	for (unsigned i = 0; i < 64; ++i)
	for (unsigned bit = 0; bit < 2; ++bit) {
		info_mask = bit ? 0x55555555u : 0xaaaaaaaau;
		info_mask2 = ~info_mask;
		G_FLOAT(OFS_PARM0) = i;
		G_FLOAT(OFS_PARM1) = mode;
		PF_updateInfoPlaque();
		fwrite(&info_mask, sizeof(info_mask), 1, stdout);
		fwrite(&info_mask2, sizeof(info_mask2), 1, stdout);
	}
#endif
}
#endif

int main(int argc, char **argv)
{
	sv.edicts = entities;
	sv.num_edicts = sizeof(entities)/sizeof(*entities);
	sv.time = 13.0625;
	sv.reliable_datagram = BUFFER(sv.reliable_datagram_buf);
#ifdef H2W
	sv.multicast = BUFFER(sv.multicast_buf);
#else
	svs.clients = clients;
	svs.maxclients = 2;
	clients[0].ex_inventory = &pages[0];
	clients[1].ex_inventory = &pages[1];
#endif
	host_client = svs.clients;
#ifdef PR_EXEC_LIVE
	if (argc == 2 && !strcmp(argv[1], "--grid")) {
		grid();
		return ferror(stdout) != 0;
	}
#endif
	trace = open_memstream(&raw, &length);
	CHECK(trace);
	if (argc > 1) {
		calls = 1;
		fatal_case = argv[1];
		fatal_overflow(fatal_case);
	}
	classes();
	cancel_class_change();
	overflow_end();
	slots();
#ifdef H2W
	hw_effects();
#else
	h2_extras();
#endif
	CHECK(!calls && !fclose(trace));
	free(raw);
	return ferror(stdout) != 0;
}

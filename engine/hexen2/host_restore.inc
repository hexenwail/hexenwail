/* SPDX-License-Identifier: GPL-2.0-or-later
 * GIP cursor shared with rust/src/host_save.rs. Each nested load has its
 * own cursor; the host owns all edicts, VM state and the stream. */
#ifdef SERVERONLY
#define SAVE_CLIENT 0
#else
#define SAVE_CLIENT 1
#endif

enum gip_phase {
	G_SAVE, G_LOAD, G_RESTORE, G_PATH, G_SHOW_PATH, G_OPEN_READ, G_OPEN_WRITE, G_CANNOT_WRITE,
	G_SAVE_FAILED, G_MISSING, G_BAD_VERSION, G_TRUNCATED, G_OVERFLOW, G_INACTIVE, G_HEADER,
	G_SAVE_EFFECTS, G_SAVE_PAGES, G_WRITE_GLOBALS, G_BEGIN_EDICTS, G_INSPECT, G_WRITE_EDICT,
	G_ADVANCE, G_FINISH, G_SPAWN, G_SPAWN_FAILED, G_LOAD_EFFECTS, G_LOAD_PAGES, G_RESET_DROPPED,
	G_TOKEN, G_BLOCK_OVERFLOW, G_BAD_BRACE, G_GLOBALS, G_PARSE_EDICT, G_RESTORED, G_EXTEND,
	G_LINK, G_MODEL, G_CORRECT, G_CLOSE, G_DROPPED, G_WARN, G_CLOCK, G_SERVER_FLAGS, G_REENTER,
	G_CORRECTED, G_LOAD_CLIENTS, G_START_CLIENTS, G_CLIENT, G_EXECUTE, G_INVENTORY, G_PAGE,
	G_CLAIM, G_NEXT_CLIENT, G_SAVE_CLIENTS, G_DONE, G_FAILED
};
typedef struct {
	int phase, mode, client, writing, answer, version, index, limit, number, free, model, corrected;
	float value, skill;
	double time, old_time;
	char map[MAX_QPATH];
} gip_t;
int Host_GIPStep (gip_t *g, FILE *file, char *block, const char *name, const char *const *styles);

static void RestoreClients (int mode)
{
	gip_t g = { .phase = G_RESTORE, .mode = mode, .client = SAVE_CLIENT };
	edict_t *ent;

	for (;;)
	{
		switch (Host_GIPStep (&g, NULL, NULL, NULL, NULL))
		{
		case G_LOAD_CLIENTS:
			g.answer = LoadGamestate (NULL, NULL, 1);
			g.time = sv.time;
			g.old_time = old_svtime;
			break;
		case G_START_CLIENTS:
			host_client = svs.clients;
			g.limit = svs.maxclients;
			break;
		case G_CLIENT:
			g.answer = host_client->active;
			break;
		case G_EXECUTE:
			ent = host_client->edict;
			ent->v.team = (host_client->colors & 15) + 1;
			ent->v.netname = PR_SetEngineString(host_client->name);
			ent->v.playerclass = host_client->playerclass;
			memcpy (sv_globals.parm, host_client->spawn_parms, sizeof(host_client->spawn_parms));
			*sv_globals.time = sv.time;
			*sv_globals.self = EDICT_TO_PROG(ent);
			G_FLOAT(OFS_PARM0) = g.value;
			PR_ExecuteProgram (*sv_globals.ClientReEnter, "ClientReEnter");
			g.limit = svs.maxclients;
			break;
#ifdef SERVERONLY
		case G_PAGE:
			g.free = !sv.ex_inventory_pages[g.number].id;
			g.answer = sv.ex_inventory_pages[g.number].client_id;
			break;
		case G_CLAIM:
			Host_RestoreInventoryPage (host_client, g.number);
			break;
#else
		case G_INVENTORY:
			host_client->ex_inventory = SV_ClientInventoryPage (g.index);
			break;
#endif
		case G_NEXT_CLIENT:
			host_client++;
			g.limit = svs.maxclients;
			break;
		case G_SAVE_CLIENTS:
			SaveGamestate (true);
			break;
		default:
			return;
		}
	}
}

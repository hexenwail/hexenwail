/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Only the production archive supplies the operator commands here.
 */
#include "command_host.h"

size_t SvCcmdsHw_TargetFactsSize (void);
size_t SvCcmdsHw_RustFactsSize (void);
#ifdef VM_CALLBACKS
#include "sv_main_hw/tests/vm_fault.h"
int PR_TryExecuteProgram (func_t fnum, const char *name)
{
	PR_ExecuteProgram (fnum, name);
	return fault_at (name, obs ? obs->loglen : 0);
}

int SV_TryDropClient (client_t *cl)
{
	if (fault_at (cl->spectator ? "SpectatorDisconnect" : "ClientDisconnect", obs ? obs->loglen : 0))
		return 1;
	SV_DropClient (cl);
	return 0;
}

int SV_TrySendMessagesToAll (void)
{
	SV_SendMessagesToAll ();
	return fault_at ("SV_SendMessagesToAll", obs ? obs->loglen : 0);
}

int SV_TrySpawnServer (const char *server, const char *startspot)
{
	if (fault_at ("SV_SpawnServer", obs ? obs->loglen : 0))
		return 1;
	SV_SpawnServer (server, startspot);
	return 0;
}

static void check_routes (void)
{
	static const struct { const char *line, *fault; } cases[] = {
		{ "smite 102", "SmitePlayer" }, { "kick 102", "ClientDisconnect" },
		{ "kick 102", "SpectatorDisconnect" },
		{ "map demo1", "SV_SendMessagesToAll" }, { "map demo1", "SV_SpawnServer" },
	};
	make_fixture (2);
	setup ();
	SV_InitOperatorCommands ();
	sv_globals.SmitePlayer = &globals[G_SMITE].i;
	fx.qc_moves = 0;
	globals[G_SELF].i = 0;
	svs.clients[0].userid = 102;
	svs.clients[0].state = cs_spawned;
	svs.clients[0].old_v.health = 100;
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		obs->loglen = 0;
		svs.clients[0].spectator = i == 2;
		fault_target = cases[i].fault;
		int status = run_line (cases[i].line);
		if (i == 0) {
			/* Only successful smites restore the previous self. */
			CHECK (globals[G_SELF].i == EDICT_TO_PROG (svs.clients[0].edict));
		} else if (i == 1 || i == 2) {
			CHECK (svs.clients[0].state == cs_spawned);
			CHECK (strstr (obs->log, "You were kicked from the game") != NULL);
		} else if (i == 4)
			CHECK (strstr (obs->log, "SV_SendMessagesToAll") != NULL);
		check_cancelled (status, obs->loglen);
	}
}

static void check_failures (void)
{
	/* Like each seeded case, start from the parent's zeroed storage. */
	int status;
	pid_t child = fork ();
	CHECK (child >= 0);
	if (!child) {
		obs = shared;
		check_routes ();
		_exit (0);
	}
	CHECK (waitpid (child, &status, 0) == child && WIFEXITED (status) && !WEXITSTATUS (status));
}
#endif

/* Expose independent Rust properties without teaching the C oracle the
 * rules: commands dispatched, raw setmaster arguments and resulting clock. */
static void trace (const struct observation *o)
{
	const char *p = o->log;
	printf ("trace %.1f", o->last_heartbeat);
	while ((p = strstr (p, "\n> "))) {
		p += 3;
		printf ("\t%.*s", (int) strcspn (p, !strncmp (p, "setmaster", 9) ? "\n" : " \n"), p);
	}
	putchar ('\n');
}

int main (int argc, char **argv)
{
	unsigned seed, cases;
	phase = "facts layout";
	CHECK (SvCcmdsHw_TargetFactsSize () == SvCcmdsHw_RustFactsSize ());
	if (argc == 3 && !strcmp (argv[1], "--dump")) {
		dump_seed ("rust", (unsigned) atoi (argv[2]));
		return 0;
	}
	CHECK (argc == 2);
	cases = (unsigned) atoi (argv[1]);
	start (1);
#ifdef VM_CALLBACKS
	check_failures ();
#endif
	directed ();
	for (seed = 1; seed <= cases; seed++) {
		int status;
		phase = "operator commands";
		make_fixture (seed);
		status = run_child (primary, shared);
		seeded (seed, status, shared);
		if (status < BY_SIGNAL)
			trace (shared);
	}
	finish (1, cases);
	if (!getenv ("HARNESS_SKIP_BENCH")) {
		double elapsed;
		phase = "CPU budget";
		obs = NULL;
		elapsed = bench (primary);
		elapsed += bench (primary);
		printf ("cpu %.9f\n", elapsed);
	}
	return 0;
}

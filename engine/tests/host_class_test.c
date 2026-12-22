#include "quakedef.h"

/* Exercise the optional August demo rules even in a normal retail build. */
#undef ENABLE_OLD_DEMO
#define ENABLE_OLD_DEMO 1
#include "host_class.h"

static int failures;

static void CheckRequest (float requested, unsigned int flags,
			  const dprograms_t *active, const char *expected)
{
	const char *error = Host_ClassError (requested, flags, active);

	if (expected ? !error || strcmp (error, expected) : error != NULL)
	{
		fprintf (stderr, "playerclass %g (flags %u, CRC %d): expected %s, got %s\n",
			 requested, flags, active ? active->crc : 0,
			 expected ? expected : "accept", error ? error : "accept");
		failures++;
	}
}

int main (void)
{
	static const dprograms_t base = { .crc = PROGS_V111_CRC };
	static const dprograms_t portals = { .crc = PROGS_V112_CRC };
	static const dprograms_t *const programs[] = { NULL, &base, &portals };
	const char *invalid = "Invalid player class.";
	const char *demo = "That class is not available in this demo version.";
	size_t i;

	for (i = 0; i < sizeof(programs) / sizeof(programs[0]); ++i)
	{
		const dprograms_t *active = programs[i];
		int id;

		CheckRequest (-1, GAME_OLD_DEMO, active, invalid);
		CheckRequest (MAX_PLAYER_CLASS + 1, GAME_PORTALS, active, invalid);
		CheckRequest (0, GAME_REGISTERED, active, NULL);
		CheckRequest (1.5f, GAME_REGISTERED, active, NULL);
		for (id = CLASS_PALADIN; id <= CLASS_ASSASSIN; ++id)
			CheckRequest (id, GAME_DEMO, active, NULL);

		CheckRequest (0, GAME_OLD_DEMO, active, demo);
		CheckRequest (CLASS_PALADIN, GAME_OLD_DEMO, active, NULL);
		CheckRequest (CLASS_CRUSADER, GAME_OLD_DEMO, active, demo);
		CheckRequest (CLASS_NECROMANCER, GAME_OLD_DEMO, active, demo);
		CheckRequest (CLASS_ASSASSIN, GAME_OLD_DEMO, active, NULL);
		CheckRequest (CLASS_DEMON, GAME_OLD_DEMO, active, demo);
		CheckRequest (CLASS_DEMON, GAME_REGISTERED, active,
			      "That class is only available in the mission pack.");
		CheckRequest (CLASS_DEMON, GAME_PORTALS, active, active == &base ?
			      "progs.dat in use doesn't support that class." : NULL);
	}

	/* New signon ignores an unassigned edict; loadgame and repeat requests
	 * respect it, falling back to the assigned class and then the request. */
	if (Host_ResolveClass (2, false, 0, 4) != 2 ||
	    Host_ResolveClass (2, true, 0, 4) != 4 ||
	    Host_ResolveClass (2, false, 3, 4) != 4 ||
	    Host_ResolveClass (2, false, 3, 0) != 3 ||
	    Host_ResolveClass (2, true, 0, 0) != 2)
	{
		fprintf (stderr, "playerclass: incorrect signon or restore precedence\n");
		failures++;
	}
	return failures != 0;
}

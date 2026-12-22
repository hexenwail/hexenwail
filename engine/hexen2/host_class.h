/* H2 playerclass command policy for listen and dedicated hosts.
 * Include after quakedef.h. */
#ifndef HX2_HOST_CLASS_H
#define HX2_HOST_CLASS_H

/* NULL means accept. Unlike menu selection, the command allows zero and
 * historically checks the float from atof without rounding it to a class ID. */
static inline const char *Host_ClassError (float requested, unsigned int flags,
					   const dprograms_t *active_progs)
{
	if (requested < 0 || requested > MAX_PLAYER_CLASS)
		return "Invalid player class.";
#if ENABLE_OLD_DEMO
	if ((flags & GAME_OLD_DEMO) && requested != CLASS_PALADIN && requested != CLASS_ASSASSIN)
		return "That class is not available in this demo version.";
#endif
	if (requested == CLASS_DEMON)
	{
		if (!(flags & GAME_PORTALS))
			return "That class is only available in the mission pack.";
		/* Historical fallback, not a capability check: a custom mod can
		 * support five classes with the v1.11 field layout. */
		if (active_progs && active_progs->crc != PROGS_V112_CRC)
			return "progs.dat in use doesn't support that class.";
	}
	return NULL;
}

/* Only for accepted requests from clients. Preserve a restored class or
 * one already assigned on this server, preferring the gamecode's value. */
static inline float Host_ResolveClass (float requested, qboolean loadgame,
				       float assigned, float edict_class)
{
	if ((loadgame || assigned) && edict_class)
		return edict_class;
	return assigned ? assigned : requested;
}

#endif /* HX2_HOST_CLASS_H */

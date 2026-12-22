/* Server facts for the VM, after quakedef.h has supplied the target's
 * server types. H2W_INTEGRATED adds a client transport, not a different VM. */
#ifndef H2_PR_SERVER_H
#define H2_PR_SERVER_H

#if defined(H2W) && !defined(SERVERONLY)
#error SERVERONLY not defined for HW server
#endif

#ifdef H2W
#define SV_MAXCLIENTS	MAX_CLIENTS
#else
#define SV_MAXCLIENTS	svs.maxclients
#endif

static inline qboolean PR_ServerActive (void)
{
#ifdef H2W
	return sv.state == ss_active;
#else
	return sv.active;
#endif
}

/* Crossover can change sides within one call chain. Ask about the running
 * function, not just the image, mounted assets or connected protocol. */
static inline qboolean PF_QuakeProgs (void)
{
#ifdef H2W
	return false;
#else
	return PR_InQuakeCode ();
#endif
}

#endif /* H2_PR_SERVER_H */

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared storage, target layouts, scripted engine/QuakeC callbacks and
 * xorshift stream for the walk and movetype scenarios. */
#include "quakedef.h"
#include "world_target.h"
#include "phys_target.h"

#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef SV_HW
#define WANT_ERROR_FN "SV_Error"
#else
#define WANT_ERROR_FN "Sys_Error"
#endif

#if defined(VM_CALLBACKS) && !defined(WALK)
static void observe_callback (const char *name);
#ifndef GENERATOR
static int cancel_callback (const char *name);
#endif
#endif

#define NCLIENTS_HARNESS	8

/* the engine's storage */
server_t	sv;
sv_globals_t	sv_globals;
areanode_t	sv_areanodes[AREA_NODES];
double		host_frametime;
edict_t		*sv_player;
cvar_t		sv_maxvelocity = { "sv_maxvelocity", "2000", CVAR_NONE };
#ifdef SV_HW
movevars_t	movevars;
#else
cvar_t		sv_gravity = { "sv_gravity", "800", CVAR_NONE };
cvar_t		sv_gameplayfix_elevators = { "sv_gameplayfix_elevators", "1", CVAR_NONE };
cvar_t		map_checks = { "map_checks", "0", CVAR_NONE };
cvar_t		sv_nostep = { "sv_nostep", "0", CVAR_NONE };
#endif
server_static_t	svs;
int		pr_edict_size = sizeof (edict_t);
double		realtime;
int		sv_physics_walk;
#ifdef SV_HW
cvar_t		sv_mintic = { "sv_mintic", "0.03", CVAR_NONE };
cvar_t		sv_maxtic = { "sv_maxtic", "0.1", CVAR_NONE };
#else
cvar_t		sv_freezenonclients = { "sv_freezenonclients", "0", CVAR_NONE };
#ifndef H2W
dprograms_t	*progs;		/* phys_target.c's Phys_WaterSound reads its crc */
#endif
#ifndef WALK
static dprograms_t	quake_progs = { .crc = 5927 };	/* Quake's v6 progdefs */
#endif
#endif
#ifndef SV_HW
static client_t	clients[NCLIENTS_HARNESS];
#endif

static struct
{
	int	self, other, world;
	float	time;
	func_t	prethink, postthink;
#ifndef WALK
	float	force_retouch;
	func_t	startframe;
	float	frametime;
	int	newmis;
#endif
} g;


/* ------------------------------------------------------------------------ */

static uint64_t	rng = 0x2545f4914f6cdd1dULL;

static uint32_t rnd (void)
{
	rng ^= rng >> 12;
	rng ^= rng << 25;
	rng ^= rng >> 27;
	return (uint32_t) ((rng * 0x2545f4914f6cdd1dULL) >> 32);
}

static int chance (int pct)	{ return (int) (rnd () % 100) < pct; }
static float frand (float lo, float hi)	{ return lo + (hi - lo) * ((float) rnd () / 4294967296.0f); }

/* ------------------------------------------------------------------------ */
/* the log: console lines and QuakeC calls, in order                        */
/* ------------------------------------------------------------------------ */

static char	dbg[16384];
static size_t	dbg_len;

/* "-nan" and "nan" are the same answer */
static void canon_text (char *s)
{
	char	*p;
	while ((p = strstr (s, "-nan")) != NULL)
		memmove (p, p + 1, strlen (p + 1) + 1);
}

static void canon_floats (float *f, size_t n)
{
	size_t	i;
	for (i = 0; i < n; i++)
		if (isnan (f[i]))
			f[i] = NAN;
}

static void dbg_vadd (const char *fmt, va_list ap)
{
	int	n;
	if (dbg_len >= sizeof (dbg) - 1)
		return;
	n = vsnprintf (dbg + dbg_len, sizeof (dbg) - dbg_len, fmt, ap);
	if (n > 0)
	{
		canon_text (dbg + dbg_len);
		dbg_len = strlen (dbg);
	}
}

static void dbg_add (const char *fmt, ...)
{
	va_list	ap;
	va_start (ap, fmt);
	dbg_vadd (fmt, ap);
	va_end (ap);
}

/* ------------------------------------------------------------------------ */
/* engine stubs                                                             */
/* ------------------------------------------------------------------------ */

#ifdef WALK
#define NE 24
#else
/* more than HexenWorld's MAX_CLIENTS (32) + 1: its SV_Physics skips edicts
 * 1..32 as clients, so the entities it runs through SV_RunEntity sit above */
#define NE	40
#endif

static edict_t	edicts[NE];
static float	gravity_field[NE];
static int	gravity_has[NE];

static long	idx (const edict_t *e)	{ return e ? (long) (e - edicts) : -1L; }

#ifndef WALK
/* pr_edict.c's NUM_FOR_EDICT, for a valid entity (the pushers') */
int NUM_FOR_EDICT (edict_t *e)
{
	return (int) (e - edicts);
}
#endif

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;
	dbg_add ("P%u ", flags);
	va_start (ap, fmt);
	dbg_vadd (fmt, ap);
	va_end (ap);
}

const char *PR_GetString (int num)
{
	static char	buf[4][32];
	static int	k;
	k = (k + 1) & 3;
	snprintf (buf[k], sizeof (buf[k]), "class_%d", num);
	return buf[k];
}

eval_t *GetEdictFieldValue (edict_t *ed, const char *field)
{
	int	i = (int) (ed - edicts);
	if (strcmp (field, "gravity") != 0 || i < 0 || i >= NE || !gravity_has[i])
		return NULL;	/* no SOLID_GHOST here, and no other field */
	return (eval_t *) &gravity_field[i];
}

static long	n_qc;

/* pr_edict.c's ED_Free, as far as these functions can see it: unlinked,
 * free, origin and angles cleared, nextthink -1, SOLID_NOT */
static void harness_free (edict_t *ed)
{
	SV_UnlinkEdict (ed);
	ed->free = true;
	ed->v.modelindex = 0;
	VectorClear (ed->v.origin);
	VectorClear (ed->v.angles);
	ed->v.nextthink = -1;
	ed->v.solid = 0;
}

/* A think or touch function.  It logs what it was called with, then acts as
 * QuakeC can, on self or on other, deterministically in the call count: remove either (ED_Free), change
 * self's velocity, move self (setorigin and relink), take away other's
 * touch or make it SOLID_NOT, change other's flags.  A port that cached a
 * field across the call, instead of re-reading it as the C does, differs. */
void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	edict_t	*self = PROG_TO_EDICT(*sv_globals.self);
	edict_t	*other = PROG_TO_EDICT(*sv_globals.other);
	char	t[48];

#if defined(VM_CALLBACKS) && !defined(WALK)
	observe_callback (funcname);
#endif
	n_qc++;
	snprintf (t, sizeof (t), "%a", *sv_globals.time);
	canon_text (t);
	dbg_add ("Q %d %s self e%ld other e%ld time %s\n", fnum, funcname, idx (self), idx (other), t);
	switch (n_qc % 16)
	{
	case 1: harness_free (self); break;
	case 3: self->v.velocity[0] = -self->v.velocity[0]; break;
#ifndef WALK
	case 4:	/* spawn (): a free slot, stamped as ED_Alloc stamps it (#138) */
	{
		int	k;
		for (k = NE - 4; k < NE; k++)
			if (edicts[k].free)
			{
				edict_t	*e = &edicts[k];
				memset (&e->v, 0, sizeof (e->v));
				e->free = false;
				e->spawnwalk = sv_physics_walk;
				e->v.movetype = (n_qc / 16) % 2 ? MOVETYPE_TOSS : MOVETYPE_FLY;
				e->v.solid = SOLID_NOT;
				VectorCopy (self->v.origin, e->v.origin);
				e->v.velocity[2] = 100;
				if (sv.num_edicts <= k)
					sv.num_edicts = k + 1;
				break;
			}
		break;
	}
	case 6:	/* HexenWorld's newmis: the entity it just made */
		g.newmis = (int) ((byte *) self - (byte *) sv.edicts);
		break;
#endif
	case 5: VectorClear (self->v.velocity); break;
	case 7: other->v.flags = (float) ((int) other->v.flags ^ FL_ONGROUND); break;
	case 9:
		if (other != sv.edicts)
			harness_free (other);
		break;
	case 11: other->v.touch = 0; break;
	case 12: other->v.solid = SOLID_NOT; break;
	/* a touch on the mover (other) changes what the move reads after it:
	 * its movetype ("gibbed by a trigger"; a SOLID_BSP brush keeps
	 * MOVETYPE_PUSH, SV_HullForEntity's rule) and its waterlevel */
	case 10:
		if (other->v.solid != SOLID_BSP)
			other->v.movetype = (n_qc / 16) % 2 ? MOVETYPE_TOSS : MOVETYPE_NONE;
		break;
	case 15:
		other->v.waterlevel = other->v.waterlevel == 0 ? (float) (1 + (n_qc / 16) % 3) : 0;
		break;
	case 14:	/* PlayerPreThink may change the movetype SV_Physics_Client
			 * then switches on */
	{
#ifdef WALK
		static const int	mt[] = { MOVETYPE_WALK, MOVETYPE_FLY, MOVETYPE_NOCLIP, MOVETYPE_NONE, MOVETYPE_TOSS };
		if (self->v.solid != SOLID_BSP)
			self->v.movetype = (float) mt[(n_qc / 16) % 5];
#else
		/* only movetypes the next dispatch takes, since this runs
		 * mid-frame, outside a child: a client slot gets
		 * SV_Physics_Client's, any other entity SV_Physics' (no walk) */
		static const int	cmt[] = { MOVETYPE_WALK, MOVETYPE_FLY, MOVETYPE_NOCLIP, MOVETYPE_NONE, MOVETYPE_TOSS };
		static const int	mt[] = { MOVETYPE_STEP, MOVETYPE_FLY, MOVETYPE_NOCLIP, MOVETYPE_NONE, MOVETYPE_TOSS };
		long	si = idx (self);
#ifdef SV_HW
		(void) cmt; (void) si;
		if (self->v.solid != SOLID_BSP)
			self->v.movetype = (float) mt[(n_qc / 16) % 5];
#else
		if (self->v.solid != SOLID_BSP)
			self->v.movetype = (float) ((si >= 1 && si <= svs.maxclients) ? cmt : mt)[(n_qc / 16) % 5];
#endif
#endif
		break;
	}
	case 13:	/* setorigin */
		self->v.origin[0] += 24;
		self->v.origin[2] += 8;
		if (!self->free && self != sv.edicts)
			SV_LinkEdict (self, false);
		break;
	default: break;
	}
}

#ifdef WALK
/* The walk slice sees toss as an observable call, not a second mover. */
void SV_Physics_Toss (edict_t *ent)
{
	dbg_add ("TOSS e%ld\n", idx (ent));
	ent->v.origin[2] -= 1;
	ent->v.velocity[2] -= 10;
}
#else
/* sv_main.c's SV_StartSound: logged */
void SV_StartSound (edict_t *entity, int channel, const char *sample, int volume, float attenuation)
{
	dbg_add ("SOUND e%ld %d %s %d %a\n", idx (entity), channel, sample, volume, attenuation);
}
#endif

#ifdef VM_CALLBACKS
static func_t fail_func;
static int attempts;
int PR_TryExecuteProgram (func_t fnum, const char *name)
{
#if !defined(WALK) && !defined(GENERATOR)
	if (cancel_callback (name))
		return 1;
#endif
	if (fail_func)
	{
		attempts++;
		if (fnum == fail_func)
			return 1;
	}
	PR_ExecuteProgram (fnum, name);
	return 0;
}
#endif
static int	err_fd = -1;

static void fatal_report (const char *who, const char *fmt, va_list ap)
{
	char	buf[512];
	int	n = snprintf (buf, sizeof (buf), "%s|", who);
	vsnprintf (buf + n, sizeof (buf) - (size_t) n, fmt, ap);
	/* __func__ in the C static-function wrappers has a c_ prefix. */
	if (strncmp (buf + n, "c_", 2) == 0)
		memmove (buf + n, buf + n + 2, strlen (buf + n + 2) + 1);
	if (err_fd < 0)
	{
		fprintf (stderr, "harness bug: %s outside a child: %s\n", who, buf);
		abort ();
	}
	if (write (err_fd, buf, strlen (buf)) < 0)
		_exit (98);
	exit (77);
}

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	va_list	ap;
	va_start (ap, error);
	fatal_report ("Sys_Error", error, ap);
	va_end (ap);
	exit (99);
}

#ifdef SV_HW
FUNC_NORETURN void SV_Error (const char *error, ...)
{
	va_list	ap;
	va_start (ap, error);
	fatal_report ("SV_Error", error, ap);
	va_end (ap);
	exit (99);
}
#endif

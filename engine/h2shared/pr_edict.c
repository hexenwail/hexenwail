/* sv_edict.c -- entity dictionary
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"
#include "pr_server.h"
#include "quake_sound.h"
#include "quake_effects.h"
#include "q_ctype.h"
#ifdef PR_EXEC_LIVE
#include "pr_exec_live.h"
#include "pr_image.h"
#endif

#if !defined(H2W)
#define SV_CURSKILL	current_skill
#else
#define SV_CURSKILL	sv.current_skill
#endif

dprograms_t		*progs;
dfunction_t		*pr_functions;

static	char		pr_null_string[] = "";
static	char		*pr_strings;
static	int		pr_stringssize;
static	const char	**pr_knownstrings;
static	int		pr_maxknownstrings;
static	int		pr_numknownstrings;
static	ddef_t		*pr_fielddefs;
static	ddef_t		*pr_globaldefs;

dstatement_t	*pr_statements;
float		*pr_globals;
sv_globals_t	sv_globals;
#ifndef H2W
dprograms_t *pr_cross_image;
static int pr_cross_first;
static unsigned short pr_cross_crc;
/* The Quake image is the 2021 rerelease's: Ironwail's PR_FindSupportedEffects
 * (quake_effects.h, #1291). */
static qboolean pr_quake_qex_effects;

/* -quakecross or -quakeplayer: a Quake image appended to Hexen II's. */
static qboolean PR_TwoImages (void)
{
	return progs && (progs == pr_cross_image || progs == pr_qplayer_image);
}

qboolean PR_InQuakeCode (void)
{
	return progs && (progs->crc == 5927 ||
		(PR_TwoImages () && pr_xfunction &&
		 pr_xfunction - pr_functions >= pr_cross_first));
}

#ifdef PR_EXEC_LIVE
/* Calls and returns can cross this boundary inside a single poll. */
int VM_QuakeFirst (void)
{
	if (PR_TwoImages ())
		return pr_cross_first;
	return PR_InQuakeCode () ? 0 : progs->numfunctions;
}
#endif

/* H2's Killed leaves corpse handling to th_die. Quake's Killed would
 * have disabled further damage before that callback. Without this,
 * repeated hits during the death animation award experience again. */
void PR_CrossCall (func_t target)
{
	edict_t *self;
	eval_t *die;

	if (target < pr_cross_first || PR_InQuakeCode ())
		return;
	self = PROG_TO_EDICT (*sv_globals.self);
	if (self->v.health > 0 || !((int)self->v.flags & FL_MONSTER))
		return;
	die = GetEdictFieldValue (self, "th_die");
	if (die && die->function == target)
		self->v.takedamage = DAMAGE_NO;
}

/* Whether the Quake image's code runs entity `num': every entity in pure
 * Quake, the players in the quake-player mode, and otherwise one whose
 * think (or, with none, touch) is Quake's -- a Quake monster, or a missile
 * Quake's code launched, while Hexen II's freezing or stoning it hands it
 * back to Hexen II. */
static qboolean PR_QuakeOwnsEdict (const edict_t *ent, int num)
{
	func_t fn;

	if (!PR_TwoImages ())
		return true;	/* pure Quake: the caller has seen the crc */
	if (progs == pr_qplayer_image && num >= 1 && num <= svs.maxclients)
		return true;
	fn = ent->v.think ? ent->v.think : ent->v.touch;
	return fn >= pr_cross_first;
}

/* SV_SendClientMessages with Ironwail's effects mask on the Quake image's
 * entities (quake_effects.h, #1291).  Ironwail masks as it writes the
 * entity (sv_main.c, qcvm->effects_mask); the writer here is Rust's and
 * Hexen II's, so each such entity carries its wire value for the send and
 * gets its own back after.  A bit the send itself clears (SV_CleanupEnts'
 * muzzle flash) stays cleared. */
void SV_SendClientMessagesQuake (void)
{
	static int	*num, *wire;
	static float	*saved;
	static int	cap;
	int		i, n = 0, effects, mode;
	edict_t		*ent;

	if (progs && (progs->crc == 5927 || PR_TwoImages ()))
	{
		if (cap < sv.num_edicts)
		{
			cap = sv.num_edicts;
			num = (int *) realloc (num, cap * sizeof(*num));
			wire = (int *) realloc (wire, cap * sizeof(*wire));
			saved = (float *) realloc (saved, cap * sizeof(*saved));
			if (!num || !wire || !saved)
				Sys_Error ("SV_SendClientMessagesQuake: out of memory");
		}
		mode = FS_QuakeMode ();
		for (i = 1; i < sv.num_edicts; i++)
		{
			ent = EDICT_NUM(i);
			effects = (int) ent->v.effects;
			if (ent->free || !(effects & QEX_EF_ALL) || !PR_QuakeOwnsEdict (ent, i))
				continue;
			effects = QuakeEffects_Wire (effects, pr_quake_qex_effects,
						     QuakeEffects_ClientLights (mode, i, svs.maxclients));
			if (effects == (int) ent->v.effects)
				continue;
			num[n] = i;
			wire[n] = effects;
			saved[n++] = ent->v.effects;
			ent->v.effects = effects;
		}
	}
	SV_SendClientMessages ();
	for (i = 0; i < n; i++)
	{
		int cleared;

		ent = EDICT_NUM(num[i]);
		cleared = wire[i] & ~(int) ent->v.effects;
		ent->v.effects = cleared ? (float) ((int) saved[i] & ~cleared) : saved[i];
	}
}
#endif
int		pr_edict_size;		/* in bytes */

qboolean	is_progs_v6;

qboolean	ignore_precache = false;

unsigned short	pr_crc;

static int	type_size[8] = {
	1,	/* ev_void */
	1,	/* ev_string */
	1,	/* ev_float */
	3,	/* ev_vector */
	1,	/* ev_entity */
	1,	/* ev_field */
	1,	/* ev_function */
	1	/* ev_pointer */
};

typedef struct sv_def_s
{
	etype_t		type;
	int		offset;
	void		*field;
} sv_def_t;

#if !defined(H2W) /* HEXEN2 PROGS: */

#define OFS_V103(m)	(int)offsetof(globalvars_v103_t,m)/4
#define OFS_V111(m)	(int)offsetof(globalvars_v111_t,m)/4
#define OFS_V112(m)	(int)offsetof(globalvars_v112_t,m)/4

COMPILE_TIME_ASSERT(v103_gofs, offsetof(globalvars_v103_t,ClassChangeWeapon) == 412);
static sv_def_t globals_v103[] = {
	{ev_entity,	OFS_V103(self),			&sv_globals.self},
	{ev_entity,	OFS_V103(other),		&sv_globals.other},
	{ev_entity,	OFS_V103(world),		&sv_globals.world},
	{ev_float,	OFS_V103(time),			&sv_globals.time},
	{ev_float,	OFS_V103(frametime),		&sv_globals.frametime},
	{ev_float,	OFS_V103(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V103(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V103(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V103(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V103(coop),			&sv_globals.coop},
	{ev_float,	OFS_V103(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V103(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V103(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V103(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V103(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V103(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V103(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V103(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V103(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V103(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V103(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V103(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V103(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V103(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V103(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V103(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V103(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V103(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V103(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V103(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V103(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V103(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V103(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V103(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V103(modelindex_assassin),	&sv_globals.modelindex_assassin},
	{ev_float,	OFS_V103(modelindex_crusader),	&sv_globals.modelindex_crusader},
	{ev_float,	OFS_V103(modelindex_paladin),	&sv_globals.modelindex_paladin},
	{ev_float,	OFS_V103(modelindex_necromancer),&sv_globals.modelindex_necromancer},
	{ev_float,	OFS_V103(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V103(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V103(exp_mult),		&sv_globals.exp_mult},

	{ev_function,	OFS_V103(main),			&sv_globals.main},
	{ev_function,	OFS_V103(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V103(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V103(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V103(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V103(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V103(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V103(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V103(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V103(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_void,	0,				NULL }
};

COMPILE_TIME_ASSERT(v111_gofs, offsetof(globalvars_v111_t,ClassChangeWeapon) == 416);
static sv_def_t globals_v111[] = {
	{ev_entity,	OFS_V111(self),			&sv_globals.self},
	{ev_entity,	OFS_V111(other),		&sv_globals.other},
	{ev_entity,	OFS_V111(world),		&sv_globals.world},
	{ev_float,	OFS_V111(time),			&sv_globals.time},
	{ev_float,	OFS_V111(frametime),		&sv_globals.frametime},
	{ev_float,	OFS_V111(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V111(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V111(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V111(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V111(randomclass),		&sv_globals.randomclass},
	{ev_float,	OFS_V111(coop),			&sv_globals.coop},
	{ev_float,	OFS_V111(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V111(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V111(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V111(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V111(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V111(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V111(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V111(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V111(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V111(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V111(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V111(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V111(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V111(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V111(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V111(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V111(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V111(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V111(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V111(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V111(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V111(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V111(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V111(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V111(modelindex_assassin),	&sv_globals.modelindex_assassin},
	{ev_float,	OFS_V111(modelindex_crusader),	&sv_globals.modelindex_crusader},
	{ev_float,	OFS_V111(modelindex_paladin),	&sv_globals.modelindex_paladin},
	{ev_float,	OFS_V111(modelindex_necromancer),&sv_globals.modelindex_necromancer},
	{ev_float,	OFS_V111(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V111(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V111(exp_mult),		&sv_globals.exp_mult},

	{ev_function,	OFS_V111(main),			&sv_globals.main},
	{ev_function,	OFS_V111(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V111(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V111(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V111(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V111(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V111(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V111(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V111(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V111(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_void,	0,				NULL }
};

COMPILE_TIME_ASSERT(v112_gofs, offsetof(globalvars_v112_t,ClassChangeWeapon) == 404);
static sv_def_t globals_v112[] = {
	{ev_entity,	OFS_V112(self),			&sv_globals.self},
	{ev_entity,	OFS_V112(other),		&sv_globals.other},
	{ev_entity,	OFS_V112(world),		&sv_globals.world},
	{ev_float,	OFS_V112(time),			&sv_globals.time},
	{ev_float,	OFS_V112(frametime),		&sv_globals.frametime},
	{ev_float,	OFS_V112(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V112(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V112(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V112(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V112(randomclass),		&sv_globals.randomclass},
	{ev_float,	OFS_V112(coop),			&sv_globals.coop},
	{ev_float,	OFS_V112(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V112(cl_playerclass),	&sv_globals.cl_playerclass},
	{ev_float,	OFS_V112(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V112(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V112(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V112(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V112(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V112(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V112(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V112(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V112(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V112(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V112(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V112(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V112(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V112(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V112(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V112(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V112(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V112(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V112(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V112(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V112(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V112(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V112(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V112(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V112(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V112(exp_mult),		&sv_globals.exp_mult},

	{ev_function,	OFS_V112(main),			&sv_globals.main},
	{ev_function,	OFS_V112(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V112(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V112(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V112(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V112(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V112(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V112(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V112(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V112(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_void,	0,				NULL }
};

#else /* HEXENWORLD PROGS: */

#define OFS_V009(m)	(int)offsetof(globalvars_v009_t,m)/4
#define OFS_V011(m)	(int)offsetof(globalvars_v011_t,m)/4
#define OFS_V012(m)	(int)offsetof(globalvars_v012_t,m)/4
#define OFS_V014(m)	(int)offsetof(globalvars_v014_t,m)/4
#define OFS_V015(m)	(int)offsetof(globalvars_v015_t,m)/4

#if 0
COMPILE_TIME_ASSERT(v009_gofs, offsetof(globalvars_v009_t,SetChangeParms) == 464);
static sv_def_t globals_v009[] = {
	{ev_entity,	OFS_V009(self),			&sv_globals.self},
	{ev_entity,	OFS_V009(other),		&sv_globals.other},
	{ev_entity,	OFS_V009(world),		&sv_globals.world},
	{ev_float,	OFS_V009(time),			&sv_globals.time},
	{ev_float,	OFS_V009(frametime),		&sv_globals.frametime},
	{ev_entity,	OFS_V009(newmis),		&sv_globals.newmis},
	{ev_float,	OFS_V009(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V009(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V009(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V009(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V009(randomclass),		&sv_globals.randomclass},
	{ev_float,	OFS_V009(damageScale),		&sv_globals.damageScale},
	{ev_float,	OFS_V009(manaScale),		&sv_globals.manaScale},
	{ev_float,	OFS_V009(tomeMode),		&sv_globals.tomeMode},
	{ev_float,	OFS_V009(tomeRespawn),		&sv_globals.tomeRespawn},
	{ev_float,	OFS_V009(w2Respawn),		&sv_globals.w2Respawn},
	{ev_float,	OFS_V009(altRespawn),		&sv_globals.altRespawn},
	{ev_float,	OFS_V009(fixedLevel),		&sv_globals.fixedLevel},
	{ev_float,	OFS_V009(autoItems),		&sv_globals.autoItems},
	{ev_float,	OFS_V009(dmMode),		&sv_globals.dmMode},
	{ev_float,	OFS_V009(coop),			&sv_globals.coop},
	{ev_float,	OFS_V009(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V009(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V009(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V009(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V009(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V009(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V009(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V009(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V009(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V009(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V009(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V009(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V009(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V009(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V009(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V009(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V009(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V009(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V009(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V009(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V009(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V009(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V009(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V009(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V009(modelindex_assassin),	&sv_globals.modelindex_assassin},
	{ev_float,	OFS_V009(modelindex_crusader),	&sv_globals.modelindex_crusader},
	{ev_float,	OFS_V009(modelindex_paladin),	&sv_globals.modelindex_paladin},
	{ev_float,	OFS_V009(modelindex_necromancer),&sv_globals.modelindex_necromancer},
	{ev_float,	OFS_V009(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V009(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V009(exp_mult),		&sv_globals.exp_mult},

	{ev_function,	OFS_V009(main),			&sv_globals.main},
	{ev_function,	OFS_V009(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V009(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V009(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V009(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V009(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V009(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V009(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V009(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V009(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_function,	OFS_V009(SetNewParms),		&sv_globals.SetNewParms},
	{ev_function,	OFS_V009(SetChangeParms),	&sv_globals.SetChangeParms},
	{ev_void,	0,				NULL }
};
#endif

COMPILE_TIME_ASSERT(v011_gofs, offsetof(globalvars_v011_t,SetChangeParms) == 480);
static sv_def_t globals_v011[] = {
	{ev_entity,	OFS_V011(self),			&sv_globals.self},
	{ev_entity,	OFS_V011(other),		&sv_globals.other},
	{ev_entity,	OFS_V011(world),		&sv_globals.world},
	{ev_float,	OFS_V011(time),			&sv_globals.time},
	{ev_float,	OFS_V011(frametime),		&sv_globals.frametime},
	{ev_entity,	OFS_V011(newmis),		&sv_globals.newmis},
	{ev_float,	OFS_V011(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V011(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V011(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V011(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V011(randomclass),		&sv_globals.randomclass},
	{ev_float,	OFS_V011(damageScale),		&sv_globals.damageScale},
	{ev_float,	OFS_V011(meleeDamScale),	&sv_globals.meleeDamScale},
	{ev_float,	OFS_V011(shyRespawn),		&sv_globals.shyRespawn},
	{ev_float,	OFS_V011(manaScale),		&sv_globals.manaScale},
	{ev_float,	OFS_V011(tomeMode),		&sv_globals.tomeMode},
	{ev_float,	OFS_V011(tomeRespawn),		&sv_globals.tomeRespawn},
	{ev_float,	OFS_V011(w2Respawn),		&sv_globals.w2Respawn},
	{ev_float,	OFS_V011(altRespawn),		&sv_globals.altRespawn},
	{ev_float,	OFS_V011(fixedLevel),		&sv_globals.fixedLevel},
	{ev_float,	OFS_V011(autoItems),		&sv_globals.autoItems},
	{ev_float,	OFS_V011(dmMode),		&sv_globals.dmMode},
	{ev_float,	OFS_V011(easyFourth),		&sv_globals.easyFourth},
	{ev_float,	OFS_V011(patternRunner),	&sv_globals.patternRunner},
	{ev_float,	OFS_V011(coop),			&sv_globals.coop},
	{ev_float,	OFS_V011(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V011(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V011(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V011(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V011(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V011(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V011(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V011(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V011(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V011(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V011(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V011(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V011(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V011(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V011(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V011(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V011(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V011(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V011(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V011(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V011(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V011(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V011(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V011(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V011(modelindex_assassin),	&sv_globals.modelindex_assassin},
	{ev_float,	OFS_V011(modelindex_crusader),	&sv_globals.modelindex_crusader},
	{ev_float,	OFS_V011(modelindex_paladin),	&sv_globals.modelindex_paladin},
	{ev_float,	OFS_V011(modelindex_necromancer),&sv_globals.modelindex_necromancer},
	{ev_float,	OFS_V011(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V011(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V011(exp_mult),		&sv_globals.exp_mult},

	{ev_function,	OFS_V011(main),			&sv_globals.main},
	{ev_function,	OFS_V011(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V011(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V011(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V011(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V011(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V011(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V011(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V011(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V011(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_function,	OFS_V011(SetNewParms),		&sv_globals.SetNewParms},
	{ev_function,	OFS_V011(SetChangeParms),	&sv_globals.SetChangeParms},
	{ev_void,	0,				NULL }
};

COMPILE_TIME_ASSERT(v012_gofs, offsetof(globalvars_v012_t,SetChangeParms) == 488);
static sv_def_t globals_v012[] = {
	{ev_entity,	OFS_V012(self),			&sv_globals.self},
	{ev_entity,	OFS_V012(other),		&sv_globals.other},
	{ev_entity,	OFS_V012(world),		&sv_globals.world},
	{ev_float,	OFS_V012(time),			&sv_globals.time},
	{ev_float,	OFS_V012(frametime),		&sv_globals.frametime},
	{ev_entity,	OFS_V012(newmis),		&sv_globals.newmis},
	{ev_float,	OFS_V012(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V012(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V012(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V012(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V012(randomclass),		&sv_globals.randomclass},
	{ev_float,	OFS_V012(damageScale),		&sv_globals.damageScale},
	{ev_float,	OFS_V012(meleeDamScale),	&sv_globals.meleeDamScale},
	{ev_float,	OFS_V012(shyRespawn),		&sv_globals.shyRespawn},
	{ev_float,	OFS_V012(spartanPrint),		&sv_globals.spartanPrint},
	{ev_float,	OFS_V012(manaScale),		&sv_globals.manaScale},
	{ev_float,	OFS_V012(tomeMode),		&sv_globals.tomeMode},
	{ev_float,	OFS_V012(tomeRespawn),		&sv_globals.tomeRespawn},
	{ev_float,	OFS_V012(w2Respawn),		&sv_globals.w2Respawn},
	{ev_float,	OFS_V012(altRespawn),		&sv_globals.altRespawn},
	{ev_float,	OFS_V012(fixedLevel),		&sv_globals.fixedLevel},
	{ev_float,	OFS_V012(autoItems),		&sv_globals.autoItems},
	{ev_float,	OFS_V012(dmMode),		&sv_globals.dmMode},
	{ev_float,	OFS_V012(easyFourth),		&sv_globals.easyFourth},
	{ev_float,	OFS_V012(patternRunner),	&sv_globals.patternRunner},
	{ev_float,	OFS_V012(coop),			&sv_globals.coop},
	{ev_float,	OFS_V012(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V012(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V012(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V012(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V012(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V012(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V012(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V012(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V012(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V012(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V012(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V012(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V012(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V012(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V012(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V012(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V012(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V012(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V012(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V012(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V012(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V012(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V012(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V012(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V012(modelindex_assassin),	&sv_globals.modelindex_assassin},
	{ev_float,	OFS_V012(modelindex_crusader),	&sv_globals.modelindex_crusader},
	{ev_float,	OFS_V012(modelindex_paladin),	&sv_globals.modelindex_paladin},
	{ev_float,	OFS_V012(modelindex_necromancer),&sv_globals.modelindex_necromancer},
	{ev_float,	OFS_V012(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V012(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V012(max_players),		&sv_globals.max_players},
	{ev_float,	OFS_V012(exp_mult),		&sv_globals.exp_mult},

	{ev_function,	OFS_V012(main),			&sv_globals.main},
	{ev_function,	OFS_V012(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V012(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V012(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V012(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V012(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V012(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V012(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V012(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V012(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_function,	OFS_V012(SetNewParms),		&sv_globals.SetNewParms},
	{ev_function,	OFS_V012(SetChangeParms),	&sv_globals.SetChangeParms},
	{ev_void,	0,				NULL }
};

COMPILE_TIME_ASSERT(v014_gofs, offsetof(globalvars_v014_t,SetChangeParms) == 496);
static sv_def_t globals_v014[] = {
	{ev_entity,	OFS_V014(self),			&sv_globals.self},
	{ev_entity,	OFS_V014(other),		&sv_globals.other},
	{ev_entity,	OFS_V014(world),		&sv_globals.world},
	{ev_float,	OFS_V014(time),			&sv_globals.time},
	{ev_float,	OFS_V014(frametime),		&sv_globals.frametime},
	{ev_entity,	OFS_V014(newmis),		&sv_globals.newmis},
	{ev_float,	OFS_V014(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V014(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V014(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V014(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V014(randomclass),		&sv_globals.randomclass},
	{ev_float,	OFS_V014(damageScale),		&sv_globals.damageScale},
	{ev_float,	OFS_V014(meleeDamScale),	&sv_globals.meleeDamScale},
	{ev_float,	OFS_V014(shyRespawn),		&sv_globals.shyRespawn},
	{ev_float,	OFS_V014(spartanPrint),		&sv_globals.spartanPrint},
	{ev_float,	OFS_V014(manaScale),		&sv_globals.manaScale},
	{ev_float,	OFS_V014(tomeMode),		&sv_globals.tomeMode},
	{ev_float,	OFS_V014(tomeRespawn),		&sv_globals.tomeRespawn},
	{ev_float,	OFS_V014(w2Respawn),		&sv_globals.w2Respawn},
	{ev_float,	OFS_V014(altRespawn),		&sv_globals.altRespawn},
	{ev_float,	OFS_V014(fixedLevel),		&sv_globals.fixedLevel},
	{ev_float,	OFS_V014(autoItems),		&sv_globals.autoItems},
	{ev_float,	OFS_V014(dmMode),		&sv_globals.dmMode},
	{ev_float,	OFS_V014(easyFourth),		&sv_globals.easyFourth},
	{ev_float,	OFS_V014(patternRunner),	&sv_globals.patternRunner},
	{ev_float,	OFS_V014(coop),			&sv_globals.coop},
	{ev_float,	OFS_V014(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V014(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V014(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V014(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V014(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V014(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V014(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V014(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V014(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V014(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V014(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V014(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V014(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V014(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V014(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V014(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V014(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V014(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V014(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V014(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V014(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V014(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V014(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V014(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V014(modelindex_assassin),	&sv_globals.modelindex_assassin},
	{ev_float,	OFS_V014(modelindex_crusader),	&sv_globals.modelindex_crusader},
	{ev_float,	OFS_V014(modelindex_paladin),	&sv_globals.modelindex_paladin},
	{ev_float,	OFS_V014(modelindex_necromancer),&sv_globals.modelindex_necromancer},
	{ev_float,	OFS_V014(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V014(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V014(exp_mult),		&sv_globals.exp_mult},
	{ev_float,	OFS_V014(max_players),		&sv_globals.max_players},
	{ev_float,	OFS_V014(defLosses),		&sv_globals.defLosses},
	{ev_float,	OFS_V014(attLosses),		&sv_globals.attLosses},

	{ev_function,	OFS_V014(main),			&sv_globals.main},
	{ev_function,	OFS_V014(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V014(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V014(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V014(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V014(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V014(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V014(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V014(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V014(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_function,	OFS_V014(SetNewParms),		&sv_globals.SetNewParms},
	{ev_function,	OFS_V014(SetChangeParms),	&sv_globals.SetChangeParms},
	{ev_void,	0,				NULL }
};

COMPILE_TIME_ASSERT(v015_gofs, offsetof(globalvars_v015_t,SmitePlayer) == 500);
static sv_def_t globals_v015[] = {
	{ev_entity,	OFS_V015(self),			&sv_globals.self},
	{ev_entity,	OFS_V015(other),		&sv_globals.other},
	{ev_entity,	OFS_V015(world),		&sv_globals.world},
	{ev_float,	OFS_V015(time),			&sv_globals.time},
	{ev_float,	OFS_V015(frametime),		&sv_globals.frametime},
	{ev_entity,	OFS_V015(newmis),		&sv_globals.newmis},
	{ev_float,	OFS_V015(force_retouch),	&sv_globals.force_retouch},
	{ev_string,	OFS_V015(mapname),		&sv_globals.mapname},
	{ev_string,	OFS_V015(startspot),		&sv_globals.startspot},
	{ev_float,	OFS_V015(deathmatch),		&sv_globals.deathmatch},
	{ev_float,	OFS_V015(randomclass),		&sv_globals.randomclass},
	{ev_float,	OFS_V015(damageScale),		&sv_globals.damageScale},
	{ev_float,	OFS_V015(meleeDamScale),	&sv_globals.meleeDamScale},
	{ev_float,	OFS_V015(shyRespawn),		&sv_globals.shyRespawn},
	{ev_float,	OFS_V015(spartanPrint),		&sv_globals.spartanPrint},
	{ev_float,	OFS_V015(manaScale),		&sv_globals.manaScale},
	{ev_float,	OFS_V015(tomeMode),		&sv_globals.tomeMode},
	{ev_float,	OFS_V015(tomeRespawn),		&sv_globals.tomeRespawn},
	{ev_float,	OFS_V015(w2Respawn),		&sv_globals.w2Respawn},
	{ev_float,	OFS_V015(altRespawn),		&sv_globals.altRespawn},
	{ev_float,	OFS_V015(fixedLevel),		&sv_globals.fixedLevel},
	{ev_float,	OFS_V015(autoItems),		&sv_globals.autoItems},
	{ev_float,	OFS_V015(dmMode),		&sv_globals.dmMode},
	{ev_float,	OFS_V015(easyFourth),		&sv_globals.easyFourth},
	{ev_float,	OFS_V015(patternRunner),	&sv_globals.patternRunner},
	{ev_float,	OFS_V015(coop),			&sv_globals.coop},
	{ev_float,	OFS_V015(teamplay),		&sv_globals.teamplay},
	{ev_float,	OFS_V015(serverflags),		&sv_globals.serverflags},
	{ev_float,	OFS_V015(total_secrets),	&sv_globals.total_secrets},
	{ev_float,	OFS_V015(total_monsters),	&sv_globals.total_monsters},
	{ev_float,	OFS_V015(found_secrets),	&sv_globals.found_secrets},
	{ev_float,	OFS_V015(killed_monsters),	&sv_globals.killed_monsters},
	{ev_float,	OFS_V015(chunk_cnt),		&sv_globals.chunk_cnt},
	{ev_float,	OFS_V015(done_precache),	&sv_globals.done_precache},
	{ev_float,	OFS_V015(parm1),		&sv_globals.parm},
	{ev_vector,	OFS_V015(v_forward),		&sv_globals.v_forward},
	{ev_vector,	OFS_V015(v_up),			&sv_globals.v_up},
	{ev_vector,	OFS_V015(v_right),		&sv_globals.v_right},
	{ev_float,	OFS_V015(trace_allsolid),	&sv_globals.trace_allsolid},
	{ev_float,	OFS_V015(trace_startsolid),	&sv_globals.trace_startsolid},
	{ev_float,	OFS_V015(trace_fraction),	&sv_globals.trace_fraction},
	{ev_vector,	OFS_V015(trace_endpos),		&sv_globals.trace_endpos},
	{ev_vector,	OFS_V015(trace_plane_normal),	&sv_globals.trace_plane_normal},
	{ev_float,	OFS_V015(trace_plane_dist),	&sv_globals.trace_plane_dist},
	{ev_entity,	OFS_V015(trace_ent),		&sv_globals.trace_ent},
	{ev_float,	OFS_V015(trace_inopen),		&sv_globals.trace_inopen},
	{ev_float,	OFS_V015(trace_inwater),	&sv_globals.trace_inwater},
	{ev_entity,	OFS_V015(msg_entity),		&sv_globals.msg_entity},
	{ev_float,	OFS_V015(cycle_wrapped),	&sv_globals.cycle_wrapped},
	{ev_float,	OFS_V015(crouch_cnt),		&sv_globals.crouch_cnt},
	{ev_float,	OFS_V015(modelindex_assassin),	&sv_globals.modelindex_assassin},
	{ev_float,	OFS_V015(modelindex_crusader),	&sv_globals.modelindex_crusader},
	{ev_float,	OFS_V015(modelindex_paladin),	&sv_globals.modelindex_paladin},
	{ev_float,	OFS_V015(modelindex_necromancer),&sv_globals.modelindex_necromancer},
	{ev_float,	OFS_V015(modelindex_sheep),	&sv_globals.modelindex_sheep},
	{ev_float,	OFS_V015(num_players),		&sv_globals.num_players},
	{ev_float,	OFS_V015(exp_mult),		&sv_globals.exp_mult},
	{ev_float,	OFS_V015(max_players),		&sv_globals.max_players},
	{ev_float,	OFS_V015(defLosses),		&sv_globals.defLosses},
	{ev_float,	OFS_V015(attLosses),		&sv_globals.attLosses},

	{ev_function,	OFS_V015(main),			&sv_globals.main},
	{ev_function,	OFS_V015(StartFrame),		&sv_globals.StartFrame},
	{ev_function,	OFS_V015(PlayerPreThink),	&sv_globals.PlayerPreThink},
	{ev_function,	OFS_V015(PlayerPostThink),	&sv_globals.PlayerPostThink},
	{ev_function,	OFS_V015(ClientKill),		&sv_globals.ClientKill},
	{ev_function,	OFS_V015(ClientConnect),	&sv_globals.ClientConnect},
	{ev_function,	OFS_V015(PutClientInServer),	&sv_globals.PutClientInServer},
	{ev_function,	OFS_V015(ClientReEnter),	&sv_globals.ClientReEnter},
	{ev_function,	OFS_V015(ClientDisconnect),	&sv_globals.ClientDisconnect},
	{ev_function,	OFS_V015(ClassChangeWeapon),	&sv_globals.ClassChangeWeapon},
	{ev_function,	OFS_V015(SetNewParms),		&sv_globals.SetNewParms},
	{ev_function,	OFS_V015(SetChangeParms),	&sv_globals.SetChangeParms},
	{ev_function,	OFS_V015(SmitePlayer),		&sv_globals.SmitePlayer},
	{ev_void,	0,				NULL }
};

#endif /* H2 / H2W PROGS */

static ddef_t	*ED_FieldAtOfs (int ofs);
#ifndef PR_EXEC_LIVE
static qboolean	ED_ParseEpair (void *base, ddef_t *key, const char *s);
#endif

static char field_name[256], class_name[256];
static qboolean RemoveBadReferences;

#define	MAX_FIELD_LEN	64
#define	FIELD_CACHE_SIZE	64

typedef struct {
	const ddef_t *owner;
	ddef_t	*def;
	char	field[MAX_FIELD_LEN];
} field_cache_t;

static field_cache_t field_cache[FIELD_CACHE_SIZE];
static field_cache_t *last_field = field_cache;
static field_cache_t *previous_field = field_cache;

cvar_t	max_temp_edicts = {"max_temp_edicts", "30", CVAR_ARCHIVE};

/* The gamecode filename, absent a maplist.txt override.  Up here rather than
 * beside PR_GetProgFilename() because the gamecode-source predicates below
 * need it too, and they must not call PR_GetProgFilename() itself -- see
 * PR_GamecodePakOnlyAvailable. */
#if !defined(H2W)
static const char def_progname[] = "progs.dat";
#else
static const char def_progname[] = "hwprogs.dat";
#endif

#if !defined(H2W)
/* One package at a time, indexed by persistent sv_gamecode ID in rotation
 * order. The source selects a search policy, not an author: a loose file
 * in data1/ may even be a hand-installed copy of ours (uhexen2-nt96).
 * All bundle variants inherit the same mod and user-directory precedence
 * and fall back to the flat bundle. Only their variants/<dir>/ and scope
 * differ. No package path comes from the cvar. */
static const struct {
	int			source;
	const char		*dir;
	pr_gamecode_package_t	menu;
	const char		*scope;
} pr_gamecode_packages[] = {
	[GAMECODE_INSTALL] = {
		GAMECODE_INSTALL, NULL,
		{ "Loose", "Custom gamecode in your game folder", NULL },
		NULL
	},
	[GAMECODE_BUNDLE] = {
		GAMECODE_BUNDLE, NULL,
		{ "Bundled", "Hexenwail: Raven code with bug fixes", "Recommended for most players" },
		NULL
	},
	[GAMECODE_PAKONLY] = {
		GAMECODE_PAKONLY, NULL,
		{ "Pak", "Gamecode from PAKs, usually Raven's", NULL },
		NULL
	},
	[GAMECODE_JSHEXEN2] = {
		GAMECODE_BUNDLE, "jshexen2",
		{ "jsHexen2", "Many fixes, optional gameplay tweaks", "Plays with -portals; else Bundled" },
		"jsHexen2 plays both campaigns from Portal of Praevus' gamedir:\n"
		"launch with -portals (needs Portal of Praevus data) to run it.\n"
	}
};
#define PR_GAMECODE_COUNT ((int)(sizeof(pr_gamecode_packages) / sizeof(pr_gamecode_packages[0])))

cvar_t	sv_gamecode = {"sv_gamecode", "1", CVAR_ARCHIVE};
static cvar_t sv_skullblinkcooldown = {"sv_skullblinkcooldown", "0", CVAR_ARCHIVE};

/* The latched copy.  -1 means "never latched", in which case the cvar is read
 * directly -- that covers the first map of the session and any path that
 * reaches PR_LoadProgs without going through Host_Map_f. */
static int	pr_gamecode_latched = -1;

/* Defined down with the rest of the bundle lookup; needed here by
 * PR_GamecodeAvailable. */
static const char *PR_FindBundleDir (void);

/*
===============
PR_GamecodeWanted

The cvar's raw integer clamped onto the package catalog. Anything else
nonzero is GAMECODE_BUNDLE: that is what every nonzero value meant while this
was a boolean, and it is the safe reading of a value from a build with more
states than this one -- our own gamecode, never a variant that is not here.
Public so the menu folds an archived value exactly the way the loader does.
===============
*/
int PR_GamecodeWanted (int raw)
{
	return raw >= 0 && raw < PR_GAMECODE_COUNT ? raw : GAMECODE_BUNDLE;
}

/*
===============
PR_LatchGamecode

Called when a NEW GAME starts, and only then.  changelevel and restart must not
call it: a campaign has to finish on the gamecode it began with, for two
reasons.

1. Semantic mismatch.  Drop tables, item behaviour and progression differ
   between the images; changing them between levels of one campaign is
   incoherent on its own terms.
2. Silent savegame field loss.  Nothing refuses a cross-variant load -- see
   below -- so the failure is quiet rather than loud, which makes it worse,
   not better.  Entity state is stored as field-name/value text and restored
   through ED_ParseEdict() -> ED_FindField(); a field the loaded progs does
   not have is reported and skipped, and the load still succeeds with that
   value gone.  uhexen2-acew tracks that hazard on its own.

NOT because of a savegame CRC check -- there is no such check, and an earlier
version of this comment (and ebd68cc11's commit message) claimed there was.
Host_Loadgame_f() (hexen2/host_cmd.c) validates SAVEGAME_VERSION and nothing
else.  progs->crc is consulted only by the CLASS_DEMON availability gate and by
PR_LoadProgs()'s globals-layout switch; pr_crc is saved and restored only by
PR_SaveVMState/PR_RestoreVMState, which exist for CSQC VM switching.  The
24008 / 17499 figures cited in that commit message are the whole-file pr_crc
from the startup provenance line: they prove the two images differ, but no load
path compares them.  uhexen2-lrjk.
===============
*/
void PR_LatchGamecode (void)
{
	/* The player's raw intent, not the folded-for-this-install answer: the
	 * fold below depends on the searchpath, which Host_Game_f can change
	 * under a running session, so it is recomputed at every read rather
	 * than frozen here alongside the choice. */
	pr_gamecode_latched = PR_GamecodeWanted (sv_gamecode.integer);
}

/*
===============
PR_GamecodeState

The latched state, or the cvar if nothing has latched yet, folded onto what
this install can actually offer.

The fold is not cosmetic.  sv_gamecode is CVAR_ARCHIVE, so a config written on
an install where a loose progs.dat shadows a pak copy gets read on one where
nothing shadows anything -- and there GAMECODE_PAKONLY names the same file
GAMECODE_INSTALL does.  Collapsing the two keeps a setting that arrived from
somewhere else from being a state the menu will not show and the loader would
have to fail its way out of.
===============
*/
static int PR_GamecodeState (void)
{
	int	state = (pr_gamecode_latched < 0)
			? PR_GamecodeWanted (sv_gamecode.integer)
			: pr_gamecode_latched;

	if (state == GAMECODE_PAKONLY && !PR_GamecodePakOnlyAvailable())
		return GAMECODE_INSTALL;
	return state;
}

/*
===============
PR_GamecodeIsUpdated

Should the bundle substitute?  GAMECODE_BUNDLE, and the variant states, whose
images also come from the bundle (and which fall back to GAMECODE_BUNDLE's
file where the variant ships none).  The other two states both load the
install's own file, they only disagree about which of the install's copies.
Deliberately not widened to "not GAMECODE_INSTALL" -- every caller of this is
asking about the bundle specifically.
===============
*/
qboolean PR_GamecodeIsUpdated (void)
{
	return pr_gamecode_packages[PR_GamecodeState()].source == GAMECODE_BUNDLE;
}

/*
===============
PR_GamecodeIsPakOnly

Should the loader step over a loose progs.dat and take the pak copy?
===============
*/
qboolean PR_GamecodeIsPakOnly (void)
{
	return pr_gamecode_packages[PR_GamecodeState()].source == GAMECODE_PAKONLY;
}

/*
===============
PR_GamecodeAvailable

Is there anything to choose BETWEEN?  Offering the switch when no bundled
gamecode shipped would be a control that does nothing, so the menu hides it.
Answers only the cheap, stable half of PR_BundledProgsPath's conditions -- the
build carries a bundle, the install is one we will substitute for, and the
player has not forced vanilla.  The per-gamedir conditions are deliberately not
repeated here: they depend on the searchpath at map spawn, and a menu item that
appeared and vanished as the player moved between data1 and portals would be
worse than one that is occasionally present but inert.
===============
*/
qboolean PR_GamecodeAvailable (void)
{
	if (COM_CheckParm("-vanillaprogs"))
		return false;
	if (!(gameflags & GAME_REGISTERED))
		return false;
	return (PR_FindBundleDir() != NULL);
}

/*
===============
PR_GamecodeVariantAvailable

Did this build ship the variant `state' names?  Asked of the directory
variants/<dir>/ in the bundle, not of any one image in it: which gamedirs a
variant covers is PR_BundledProgsPath's question, answered per map spawn, and
repeating it here would make the menu row appear and vanish as the player
moved between data1 and portals -- the flicker PR_GamecodeAvailable refuses.
GitHub #163.
===============
*/
qboolean PR_GamecodeVariantAvailable (int state)
{
	char	path[MAX_OSPATH];
	const char *dir = pr_gamecode_packages[PR_GamecodeWanted(state)].dir;

	if (!dir || !PR_GamecodeAvailable())
		return false;
	q_snprintf (path, sizeof(path), "%s/variants/%s", PR_FindBundleDir(), dir);
	return (Sys_FileType(path) == FS_ENT_DIRECTORY);
}

/*
===============
PR_GamecodeLooseShadowsPak

Is the gamecode the install would hand us a LOOSE file that is hiding a pak
copy of the same name?  This is what lets GAMECODE_INSTALL read back as
"Loose" or "Pak" instead of naming an author it cannot vouch for, which is the
mistake uhexen2-nt96 was filed against.

Asks about def_progname rather than PR_GetProgFilename().  Two reasons, both
about the menu, which is the only caller that draws this every frame:

  - PR_GetProgFilename() opens and parses maplist.txt, and its answer depends
    on sv.name, so the row's reading would change as the player crossed into
    one of the ten data1 maps that pull progs2.dat.  A control that describes
    itself differently depending on which map you last loaded is the flicker
    PR_GamecodeAvailable's comment refuses.
  - It leaves file_from_pak and fs_lastfile_source describing maplist.txt,
    which is exactly the state this function reads back.

progs2.dat is therefore answered for by proxy.  Safe in both directions: the
loader's own paks-only attempt is generic over progname and falls back with a
message if the proxy was optimistic.
===============
*/
qboolean PR_GamecodeLooseShadowsPak (void)
{
	/* Pak members first: pure hash lookups, no syscalls, and a no means the
	 * question is settled without touching a directory. */
	if (!FS_FileExistsInPak (def_progname, NULL))
		return false;
	if (!FS_FileExists (def_progname, NULL))
		return false;			/* no gamecode at all */
	return (file_from_pak == 0);
}

/*
===============
PR_GamecodePakOnlyAvailable

Is GAMECODE_PAKONLY worth offering, i.e. would it reach a different file from
GAMECODE_INSTALL?  Where nothing shadows the pak copy the two are byte for
byte the same load, and a rotation step that changes nothing is the inert
control PR_GamecodeAvailable exists to avoid.

Two conditions on top of the shadowing test:

  - -vanillaprogs outranks every state, so with it set the row can only ever
    describe the one thing that happens.
  - The shadowed file must belong to the base game.  A mod's own progs.dat is
    a loose file shadowing data1's pak copy by this test's letter, and taking
    the pak copy there would run Raven's gamecode under a mod that never
    asked for it.  This is PR_BundledProgsPath's condition 1 and it is needed
    for the same reason.

Its condition 2 (fs_gamedir_nopath must name that same gamedir) is NOT
repeated, because the hole it plugs does not exist here.  There the bundle is
found by gamedir NAME, so a nopath that disagrees with path_id picks the wrong
bundle; here the paks-only search resolves the same progname through the same
searchpath and cannot address the wrong file.  Leaving it out also keeps this
answer from moving when the player enters a map pack that ships no gamecode --
data1's file still loads, and stepping over a loose one is still meaningful.
===============
*/
qboolean PR_GamecodePakOnlyAvailable (void)
{
	unsigned int	path_id, portals_id;

	if (COM_CheckParm("-vanillaprogs"))
		return false;
	if (!PR_GamecodeLooseShadowsPak())
		return false;

	/* PR_GamecodeLooseShadowsPak just resolved this; ask again only for the
	 * path_id it did not return. */
	if (!FS_FileExists (def_progname, &path_id))
		return false;
	portals_id = FS_GetPortalsPathID();
	if (path_id != 1U && !(portals_id && path_id == portals_id))
		return false;			/* a mod owns this file */

	return true;
}

/* The menu asks about a package, not a specific map's file. Keep the
 * loader's raw variant intent intact so a missing image is reported. */
static qboolean PR_GamecodeSelectable (int state, const qboolean *loose)
{
	switch (pr_gamecode_packages[state].source)
	{
	case GAMECODE_BUNDLE:
		return pr_gamecode_packages[state].dir
			? PR_GamecodeVariantAvailable (state) : PR_GamecodeAvailable ();
	case GAMECODE_PAKONLY:
		/* A preview contains only data1 and optionally portals; a
		 * mod's own loose file can never be the one it found. */
		return loose ? *loose && !COM_CheckParm("-vanillaprogs") : PR_GamecodePakOnlyAvailable ();
	default:
		return true;	/* ordinary install resolution */
	}
}

int PR_GamecodeShown (int raw, const qboolean *loose)
{
	int state = PR_GamecodeWanted (raw);

	while (!PR_GamecodeSelectable (state, loose))
		state = pr_gamecode_packages[state].dir ? GAMECODE_BUNDLE : GAMECODE_INSTALL;
	return state;
}

int PR_GamecodeStep (int shown, int dir, const qboolean *loose)
{
	int state = shown;

	do
	{
		state = (state + (dir < 0 ? PR_GAMECODE_COUNT - 1 : 1)) % PR_GAMECODE_COUNT;
	} while (!PR_GamecodeSelectable (state, loose));
	return state;
}

qboolean PR_GamecodeHasChoice (const qboolean *loose)
{
	return PR_GamecodeStep (GAMECODE_INSTALL, 1, loose) != GAMECODE_INSTALL;
}

const pr_gamecode_package_t *PR_GamecodePackage (int shown, const qboolean *loose)
{
	/* The install and pak choices describe the same file when there is
	 * no loose override. Show the actual source without changing the ID. */
	if (shown == GAMECODE_INSTALL && !(loose ? *loose : PR_GamecodeLooseShadowsPak ()))
		shown = GAMECODE_PAKONLY;
	return &pr_gamecode_packages[shown].menu;
}

/* WHOSE gamecode is loaded, as opposed to WHICH FILE it came from.  The two
 * are independent and both are needed: sv_gamecode and the bundle decide the
 * file, but a player who hand-copied our progs.dat into the install's data1/
 * -- the pre-bundle install method releases documented under uhexen2-8qp3 --
 * gets our code out of the install's own gamedir, and nothing said so.  It is
 * why the menu row above stopped claiming to name an author at all
 * (uhexen2-nt96) and why PR_LoadProgs warns about the disagreement outright
 * (uhexen2-bflw); this string is the third leg of the same answer.  NULL until
 * PR_LoadProgs() has run, which is also the honest answer on a client
 * connected to someone else's server: that progs was never loaded here.
 * uhexen2-8r3e. */
static const char	*pr_gamecode_ident;

/* The marker gamecode/hc/<tree>/ident.hc defines, as a PREFIX: the real symbol
 * is GAMECODE_SENTINEL "_YYYYMMDD".  A function, not a global, because hcc
 * strips global names under -on -- which is also why the date has to live in
 * the name rather than in a string it could point at.  See that file.
 *
 * Matched as a prefix so a stamp change is not an engine change, and so our
 * builds that carry the bare unstamped name (uhexen2-8r3e as first landed)
 * still identify, just without a date.  Keep the spelling in sync by hand. */
#define	GAMECODE_SENTINEL	"HexenwailGamecode"

/*
===============
PR_ClassifyGamecode

Names the origin of the image just loaded.  Three tiers, most certain first.

The retail CRCs are whole-file pr_crc values for Raven's own shipped files, and
they are the only numbers here that can be hardcoded safely: they were fixed in
1997 and cannot move.  Ours emphatically can -- every gamecode/hc edit changes
it, which is why docs/BUNDLED_GAMECODE.md stamps its own table "dated, and
expected to move" -- so our side is identified by a symbol instead.

Raven is asked first only because pr_crc is already computed and the test is a
walk of a short table; retail can never carry the sentinel, so the order is not
load-bearing.

The Raven answer carries the release, from pr_raven_images[] below.  It used to
be read off progs->crc, which names the interface generation and not the
release: it filed the CD's portals 1.12 as "1.12a", and could not have told
1.08, 1.09, 1.10 and 1.11 apart at all.

Our answer carries the date the gamecode last changed, read out of the marker's
own name, giving "hexenwail-2026-08-15".  The whole-file CRC in the report is
the exact revision and the date is not a substitute for it -- but a CRC is not
something a player can hold in their head or recognise as older than another,
and this is the string testers are asked to read back.  A stamp that fails to
parse degrades to "hexenwail (undated)" rather than printing a malformed date.

The word "undated" is spelled out because the first cut said just "hexenwail",
and the menu draws this at 8px: next to "hexenwail-2026-08-15" the short form
reads as the same string at a glance.  A reporter on a build with no stamp
flipped the source row back and forth, saw the row below apparently not move,
and concluded the control was broken.  uhexen2-nt96.

After ours, jsHexen2-progs, which sv_gamecode 3 ships: "jsHexen2+ 1.0.0", from
the identity string its builds carry (PR_JsHexen2Version).  Without this the
variant a player picked by name in the menu would read back as "Third-party".

Anything unrecognised reads as third-party rather than as Raven: the mods
measured in the verification matrix (sot 28154, soc 58269, karma2 22850,
GameOfTomes 41534) all land here correctly.  A Raven build missing from the
table (a localised release, say) would be misfiled the same way, which is the
known cost of not being able to enumerate them.
===============
*/
/* Defined further down this file and not in any header; host_cmd.c reaches it
 * through a local prototype the same way. */
dfunction_t *ED_FindFunctioni (const char *fn_name);

/*
===============
PR_GamecodeStamp

The tail of the marker function's name -- "_20260815", or "" for a build that
carries the bare unstamped name -- or NULL if the marker is absent entirely.
Walks the function table itself rather than going through ED_FindFunctioni(),
which is an exact match and cannot find a name whose suffix it does not know.
===============
*/
static const char *PR_GamecodeStamp (void)
{
	const size_t	preflen = strlen(GAMECODE_SENTINEL);
	int		i;

	for (i = 0; i < progs->numfunctions; i++)
	{
		const char *name = PR_GetString (pr_functions[i].s_name);

		if (!strncmp (name, GAMECODE_SENTINEL, preflen))
			return name + preflen;
	}
	return NULL;
}

/* Raven's shipped images: whole-file pr_crc, the progdefs CRC the same file
 * declares, and the release it is.  A row matches only when both CRCs do, so a
 * mod has to collide on the 16-bit file CRC *and* share the interface
 * generation to be misfiled.  A mistyped row cannot misname another listed
 * image (no two rows share a pair), but it can name an unlisted file that
 * happens to carry the mistyped pair.
 *
 * The progdefs CRC cannot name the release on its own: 1.08, 1.09, 1.10 and
 * 1.11 all declare 38488, and the CD's portals 1.12 and the 1.12a update both
 * declare 26905.  Only the file CRC separates them.
 *
 * Sources, kept in step with tools/progs_crc.py by
 * tools/test_progs_release_ident.py:
 *   - 1.11 data1 pair and portals 1.12: measured off a real retail install
 *     (docs/BUNDLED_GAMECODE.md's P8/B6 rows).  That install's portals is the
 *     CD release, which this table used to call "1.12a".
 *   - demo: the hash-verified .#demodata (Raven's November 1997 demo, whose
 *     progs.dat ships loose beside pak0.pak).  GitHub #171.
 *   - 1.03, 1.08, 1.09, 1.10 and 1.12a: the bin/ images of sezero's
 *     uhexen2-hcode_archive, read with tools/progs_crc.py.  Its 1.11 and 1.12
 *     images are byte-identical to the retail files above.  Not every bin/
 *     image is a shipped binary, though: its h2-1.11-demo progs.dat (crc
 *     47044) is not the demo's real 16640 file and differs from its own 1.11
 *     image in 132 bytes, so it looks rebuilt.  None of these five has been
 *     read off a player's install yet; a field reading that disagrees wins.
 *     GitHub #160. */
static const struct {
	unsigned short	file_crc;
	unsigned short	progdefs_crc;
	const char	*release;
} pr_raven_images[] = {
	{ 20607U, PROGS_V103_CRC, "Raven 1.03" },	/* data1/progs.dat  */
	{ 60119U, PROGS_V103_CRC, "Raven 1.03" },	/* data1/progs2.dat */
	{  1534U, PROGS_V111_CRC, "Raven 1.08" },
	{ 17570U, PROGS_V111_CRC, "Raven 1.08" },
	{ 30965U, PROGS_V111_CRC, "Raven 1.09" },
	{ 50972U, PROGS_V111_CRC, "Raven 1.09" },
	{  1209U, PROGS_V111_CRC, "Raven 1.10" },
	{ 32649U, PROGS_V111_CRC, "Raven 1.10" },
	{ 17499U, PROGS_V111_CRC, "Raven 1.11" },
	{ 33075U, PROGS_V111_CRC, "Raven 1.11" },
	{ 20799U, PROGS_V112_CRC, "Raven 1.12" },	/* portals, CD release */
	{  3174U, PROGS_V112_CRC, "Raven 1.12a" },	/* portals, official update */
	{ 16640U, PROGS_V111_CRC, "Raven demo" },
};

/*
===============
PR_JsHexen2Version

jsHexen2-progs' version ("1.0.0") if the image just loaded is a build of it,
else NULL.  Recognised the way jsHexen2's own engine recognises it: its
README asks every build to keep the first 16 characters of the connect
message, "jsHexen2+ Progs ", exactly, so a string that starts with them is
the mark.  Only string starts are tested, so the text inside a longer string
does not count.  The version is the token after the prefix, digits and dots
only and at most 15 of them; a build without one reads as "?".  GitHub #731.
===============
*/
static const char *PR_JsHexen2Version (void)
{
	static const char	prefix[] = "jsHexen2+ Progs ";
	static char		version[16];
	int			i;

	for (i = 0; i + (int)sizeof(prefix) - 1 < pr_stringssize; i++)
	{
		const char	*str = pr_strings + i;
		size_t		n;

		if (i > 0 && pr_strings[i - 1] != '\0')
			continue;
		if (strncmp (str, prefix, sizeof(prefix) - 1) != 0)
			continue;
		str += sizeof(prefix) - 1;
		n = strspn (str, "0123456789.");
		if (n == 0)
			return "?";
		if (n >= sizeof(version))
			n = sizeof(version) - 1;
		memcpy (version, str, n);
		version[n] = '\0';
		return version;
	}
	return NULL;
}

static const char *PR_ClassifyGamecode (void)
{
	size_t	i;

	for (i = 0; i < sizeof(pr_raven_images) / sizeof(pr_raven_images[0]); i++)
	{
		if ((unsigned int)pr_crc == pr_raven_images[i].file_crc &&
		    progs->crc == pr_raven_images[i].progdefs_crc)
			return pr_raven_images[i].release;
	}

	{
		static char	ident[32];
		const char	*stamp = PR_GamecodeStamp ();

		if (stamp)
		{
			/* "_YYYYMMDD" and nothing else.  Anything shorter, longer or
			 * non-numeric is a name this engine does not understand, and
			 * printing part of it as a date would be a confident lie --
			 * so an unparseable tail degrades to the undated form. */
			if (stamp[0] == '_' && strlen(stamp) == 9 &&
			    strspn(stamp + 1, "0123456789") == 8)
			{
				q_snprintf (ident, sizeof(ident), "hexenwail-%.4s-%.2s-%.2s",
					    stamp + 1, stamp + 5, stamp + 7);
				return ident;
			}
			return "hexenwail (undated)";
		}
	}

	/* Builds shipped before uhexen2-8r3e carry no ident.hc, so fall back to
	 * the incidental marker docs/GAMECODE.md already relies on.
	 * BadBackpackDump is ours (uhexen2-hwky) and is absent from both retail
	 * files -- the B8 verification row is exactly this test, run offline with
	 * qcdis.py.  Drop this once no such build is in the field. */
	if (ED_FindFunctioni ("BadBackpackDump") != NULL)
		return "hexenwail (undated)";

	{
		const char	*js = PR_JsHexen2Version ();

		if (js)
		{
			static char	ident[32];

			q_snprintf (ident, sizeof(ident), "jsHexen2+ %s", js);
			return ident;
		}
	}

	return "Third-party";
}

/*
===============
PR_GamecodeIdent

Origin of the gamecode currently loaded, or NULL if none has been.
===============
*/
const char *PR_GamecodeIdent (void)
{
	return pr_gamecode_ident;
}
#endif	/* !H2W */

#if !defined(H2W)
// these actually are not used in hexen2, but mods may use them.
cvar_t	nomonsters = {"nomonsters", "0", CVAR_NONE};
cvar_t	gamecfg = {"gamecfg", "0", CVAR_NONE};
cvar_t	savedgamecfg = {"savedgamecfg", "0", CVAR_ARCHIVE};
cvar_t	saved1 = {"saved1", "0", CVAR_ARCHIVE};
cvar_t	saved2 = {"saved2", "0", CVAR_ARCHIVE};
cvar_t	saved3 = {"saved3", "0", CVAR_ARCHIVE};
cvar_t	saved4 = {"saved4", "0", CVAR_ARCHIVE};
cvar_t	scratch1 = {"scratch1", "0", CVAR_NONE};
cvar_t	scratch2 = {"scratch2", "0", CVAR_NONE};
cvar_t	scratch3 = {"scratch3", "0", CVAR_NONE};
cvar_t	scratch4 = {"scratch4", "0", CVAR_NONE};

/* jsHexen2-progs' optional redesigns (GitHub #731).  The progs read each with
 * cvar(), and 0 is Raven's behaviour by upstream's own rule ("every other
 * engine reads 0").  Registered so they can be set from the console and kept
 * in config.cfg; without registration cvar() reads 0 and nothing can change
 * that.  Both the jsHexen2 variant (sv_gamecode 3) and our own trees, which
 * carry upstream's code since the 9b682a6 sync, read them.  Options > Game >
 * jsHexen2 Progs sets them.  cvar() runs on the server, so in multiplayer the
 * host's settings apply to everyone.
 *
 * Keep the maintainer's five opt-ins (2026-12-12) and upstream's advanced
 * monster movement. A fresh config shows the menu's preset as "Custom".
 * Archived, so a config that already saved a value keeps it. */
static cvar_t	pr_jsp_switches[] = {
	{"jsp_baglist",		"0", CVAR_ARCHIVE},
	{"jsp_golembox",	"0", CVAR_ARCHIVE},
	{"jsp_hammerreturn",	"1", CVAR_ARCHIVE},
	{"jsp_levelup",		"1", CVAR_ARCHIVE},
	{"jsp_loosedrops",	"0", CVAR_ARCHIVE},
	{"jsp_monstermovement",	"1", CVAR_ARCHIVE},
	{"jsp_swimstrokes",	"1", CVAR_ARCHIVE},
	{"jsp_tempestcharge",	"1", CVAR_ARCHIVE},
	{"jsp_torchblaze",	"1", CVAR_ARCHIVE},
	{"jsp_tornado",		"0", CVAR_ARCHIVE},
};
#else /* HexenWorld: */
func_t SpectatorConnect;
func_t SpectatorThink;
func_t SpectatorDisconnect;
#endif

//===========================================================================


/*
=================
ED_ClearEdict

Sets everything to NULL
=================
*/
void ED_ClearEdict (edict_t *e)
{
	memset (&e->v, 0, progs->entityfields * 4);
	#ifndef H2W
	e->sendinterval = false;
	memset (&e->baseline, 0, sizeof(e->baseline));
	#endif
	e->free = false;
}

int		sv_physics_walk;	/* see progs.h; set by SV_Physics */

/*
=================
ED_Alloc

Either finds a free edict, or allocates a new one.
Try to avoid reusing an entity that was recently freed, because it
can cause the client to think the entity morphed into something else
instead of being removed and recreated, which can cause interpolated
angles and bad trails.
=================
*/
/* The relaxed reuse policy below exists for the burst of freeing and
 * allocating while a map's progs spawn its entities.  HexenWorld's delta
 * protocol has no "new entity in this slot" marker (Hexen II's
 * U_CLEAR_ENT), so a slot freed and reused with the same model in one
 * update looks like one entity moving, and the client lerps the new one
 * from the old one's place (GitHub #569).  That can only be seen by a
 * spawned client, and SV_SpawnServer puts every client back to connected
 * before the progs run: measured on demo1, all 410 relaxed reuses were in
 * the spawn frame with no client spawned.  So in HexenWorld the relaxation
 * holds only while no client is spawned, and a reuse a client could see
 * waits the normal half second. */
static qboolean ED_CanReuse (const edict_t *e)
{
#ifdef H2W
	int i;
#endif
	if (!e->free)
		return false;
	if (sv.time - e->freetime > 0.5)
		return true;
	if (e->freetime >= 2)
		return false;
#ifdef H2W
	for (i = 0; i < SV_MAXCLIENTS; i++)
	{
		if (svs.clients[i].state == cs_spawned)
			return false;
	}
#endif
	return true;
}

edict_t *ED_Alloc (void)
{
	int			i;
	edict_t		*e;

	for (i = SV_MAXCLIENTS + 1 + max_temp_edicts.integer; i < sv.num_edicts; i++)
	{
		e = EDICT_NUM(i);
		if (ED_CanReuse (e))
		{
			ED_ClearEdict (e);
			e->spawnwalk = sv_physics_walk;
			return e;
		}
	}

	if (i == sv_max_edicts)
	{
#ifndef H2W
		SV_Edicts("edicts.txt");
		Host_Error ("%s: no free edicts", __thisfunc__);
#else
		Con_Printf ("WARNING: %s: no free edicts\n", __thisfunc__);
		i--;	// step on whatever is the last edict
		e = EDICT_NUM(i);
		SV_UnlinkEdict(e);
#endif
	}
	else
		sv.num_edicts++;
	e = EDICT_NUM(i);
	ED_ClearEdict (e);
	e->spawnwalk = sv_physics_walk;

	return e;
}

edict_t *ED_Alloc_Temp (void)
{
	int			i, j;
	edict_t		*e, *Least;

	Least = NULL;
	for (i = SV_MAXCLIENTS + 1, j = 0; j < max_temp_edicts.integer; i++, j++)
	{
		e = EDICT_NUM(i);
		if (ED_CanReuse (e))
		{
			ED_ClearEdict (e);
			e->alloctime = sv.time;
			e->spawnwalk = sv_physics_walk;

			return e;
		}
		if (Least == NULL || e->alloctime < Least->alloctime)
		{
			Least = e;
		}
	}

	ED_Free(Least);
	ED_ClearEdict (Least);
	Least->alloctime = sv.time;
	Least->spawnwalk = sv_physics_walk;

	return Least;
}

/*
=================
ED_Free

Marks the edict as free
FIXME: walk all entities and NULL out references to this entity
=================
*/
void ED_Free (edict_t *ed)
{
	SV_UnlinkEdict (ed);		// unlink from world bsp
#ifndef H2W
	SV_ClearPursuit (ed);
#endif

	// Clear per-entity PimpModel overrides
#ifndef SERVERONLY
	{
		int entnum = NUM_FOR_EDICT(ed);
		pimp_override_t *pimp = R_GetPimpOverride(entnum);
		if (pimp)
			pimp->active = false;
	}
#endif

#ifndef H2W
	SV_EntTraceFreed (ed);
#endif
	ed->free = true;
	ed->v.model = 0;
	ed->v.takedamage = 0;
	ed->v.modelindex = 0;
	ed->v.colormap = 0;
	ed->v.skin = 0;
	ed->v.frame = 0;
	VectorClear (ed->v.origin);
	VectorClear (ed->v.angles);
	ed->v.nextthink = -1;
	ed->v.solid = 0;

	ed->freetime = sv.time;
	ed->alloctime = -1;
}

//===========================================================================

#ifdef PR_EXEC_LIVE
/* pr_strings.rs borrows the current image for one lookup. A failed name
 * resolution must return here before PR_GetString can abort the host. */
typedef struct {
	const char *image;
	const char **known;
	int size, count, failed, bad;
} vm_strings_t;
typedef struct { int handle, capacity; } vm_slot_t;

const char *VM_StringAt (const vm_strings_t *, int);
vm_slot_t VM_EngineString (const vm_strings_t *, int, const char *);
vm_slot_t VM_AllocString (const vm_strings_t *, int, int);
int VM_StoreString (const char **, int, const char *, char **);
ddef_t *VM_DefAt (ddef_t *, int, int);
ddef_t *VM_DefAtOfs (ddef_t *, int, int);
ddef_t *VM_FindDef (vm_strings_t *, ddef_t *, int, const char *);
void *VM_FindField (vm_strings_t *, ddef_t *, int, const char *, void *,
		field_cache_t *, field_cache_t **, field_cache_t **);
int VM_IndexFunctions (const vm_strings_t *, const dfunction_t *, int, int *, int *);
dfunction_t *VM_FindFunction (vm_strings_t *, dfunction_t *, int, const char *,
		const int *, const int *, int);

COMPILE_TIME_ASSERT(vm_field_cache, MAX_FIELD_LEN == 64 && FIELD_CACHE_SIZE == 64);

static vm_strings_t PR_StringTable (void)
{
	vm_strings_t table = {pr_strings, pr_knownstrings, pr_stringssize, pr_numknownstrings, 0, 0};
	return table;
}

static void ED_CheckLookup (const vm_strings_t *table)
{
	if (table->failed)
		PR_GetString (table->bad);
}
#endif

/*
============
ED_GlobalAtOfs
============
*/
static ddef_t *ED_GlobalAtOfs (int ofs)
{
#ifdef PR_EXEC_LIVE
	return VM_DefAtOfs (pr_globaldefs, progs->numglobaldefs, ofs);
#else
	ddef_t		*def;
	int			i;

	for (i = 0; i < progs->numglobaldefs; i++)
	{
		def = &pr_globaldefs[i];
		if (def->ofs == ofs)
			return def;
	}
	return NULL;
#endif
}

/*
============
ED_FieldAtOfs
============
*/
static ddef_t *ED_FieldAtOfs (int ofs)
{
#ifdef PR_EXEC_LIVE
	return VM_DefAtOfs (pr_fielddefs, progs->numfielddefs, ofs);
#else
	ddef_t		*def;
	int			i;

	for (i = 0; i < progs->numfielddefs; i++)
	{
		def = &pr_fielddefs[i];
		if (def->ofs == ofs)
			return def;
	}
	return NULL;
#endif
}

/* uhexen2-4ej9: public field-table reflection so renderer-side debug code
 * (r_showbboxes_links) can iterate entity-typed fields without re-opening
 * the static pr_fielddefs / progs->numfielddefs pair. */
int ED_NumFieldDefs (void)
{
	return progs ? progs->numfielddefs : 0;
}

ddef_t *ED_FieldDefAt (int i)
{
#ifdef PR_EXEC_LIVE
	return VM_DefAt (pr_fielddefs, ED_NumFieldDefs (), i);
#else
	if (!progs || i < 0 || i >= progs->numfielddefs)
		return NULL;
	return &pr_fielddefs[i];
#endif
}

#ifdef PR_EXEC_LIVE
/* With an edict's vars, resolve the field and its address in one call. */
static void *ED_LookupField (const char *name, void *vars)
{
	vm_strings_t table = PR_StringTable ();
	void *result = VM_FindField (&table, pr_fielddefs, ED_NumFieldDefs (), name, vars,
				     field_cache, &last_field, &previous_field);
	ED_CheckLookup (&table);
	return result;
}

static ddef_t *ED_FindField (const char *name)
{
	return ED_LookupField (name, NULL);
}
#else
/* Hash only a bounded prefix, even for long, overlapping strings in a
 * progs image. Both lookups compare the whole name on a hash hit. */
static unsigned int ED_NameHash (const char *name, int *length)
{
	unsigned int hash = 2166136261u;
	int len;

	for (len = 0; len < MAX_FIELD_LEN && name[len]; len++)
		hash = (hash ^ (byte)name[len]) * 16777619u;
	if (length)
		*length = len;
	return hash;
}

/*
============
ED_FindField
============
*/
static ddef_t *ED_FindField (const char *name)
{
	field_cache_t *entry = last_field;
	unsigned int hash;
	ddef_t *def = NULL;
	int i, len;

	/* Avoid hashing for repeated alpha reads and HexenWorld's alternating
	 * gravity/maxspeed pair. Server and CSQC offsets can differ. */
	if (entry->owner == pr_fielddefs && !strcmp (entry->field, name))
		return entry->def;
	if (previous_field->owner == pr_fielddefs && !strcmp (previous_field->field, name))
		return previous_field->def;

	hash = ED_NameHash (name, &len);
	if (len < MAX_FIELD_LEN)
	{
		entry = &field_cache[hash & (FIELD_CACHE_SIZE - 1)];
		previous_field = last_field;
		last_field = entry;
		if (entry->owner == pr_fielddefs && !strcmp (entry->field, name))
			return entry->def;
	}
	else
		entry = NULL;

	for (i = 0; i < progs->numfielddefs; i++)
	{
		if (!strcmp (PR_GetString (pr_fielddefs[i].s_name), name))
		{
			def = &pr_fielddefs[i];
			break;
		}
	}
	/* Cache missing extension fields too. Parser names are transient. */
	if (entry)
	{
		entry->owner = pr_fielddefs;
		entry->def = def;
		memcpy (entry->field, name, len + 1);
	}
	return def;
}
#endif


/*
============
PR_HasField

Does the loaded progs declare this entity field at all?  Used to decide,
before any edict exists, whether a mod uses an engine extension -- see the
protocol auto-detect in SV_SpawnServer.
============
*/
qboolean PR_HasField (const char *name)
{
	return ED_FindField (name) != NULL;
}

/*
============
ED_FindGlobal
============
*/
static ddef_t *ED_FindGlobal (const char *name)
{
#ifdef PR_EXEC_LIVE
	vm_strings_t table = PR_StringTable ();
	ddef_t *def = VM_FindDef (&table, pr_globaldefs, progs->numglobaldefs, name);
	ED_CheckLookup (&table);
	return def;
#else
	ddef_t		*def;
	int			i;

	for (i = 0; i < progs->numglobaldefs; i++)
	{
		def = &pr_globaldefs[i];
		if ( !strcmp(PR_GetString(def->s_name), name) )
			return def;
	}
	return NULL;
#endif
}


#define FUNCTION_BUCKETS 1024
static int function_heads[FUNCTION_BUCKETS];
static int *function_next;
static const dfunction_t *indexed_functions;

#ifdef PR_EXEC_LIVE
COMPILE_TIME_ASSERT(vm_function_buckets, FUNCTION_BUCKETS == 1024);

static void ED_IndexFunctions (int *next)
{
	vm_strings_t table = PR_StringTable ();
	indexed_functions = NULL;
	if (VM_IndexFunctions (&table, pr_functions, progs->numfunctions, function_heads, next))
	{
		function_next = next;
		indexed_functions = pr_functions;
	}
}

static dfunction_t *ED_LookupFunction (const char *name, int insensitive)
{
	vm_strings_t table = PR_StringTable ();
	const int *heads = !insensitive && indexed_functions == pr_functions ? function_heads : NULL;
	dfunction_t *func = VM_FindFunction (&table, pr_functions, progs->numfunctions, name,
					   heads, heads ? function_next : NULL, insensitive);
	ED_CheckLookup (&table);
	return func;
}

static dfunction_t *ED_FindFunction (const char *fn_name)
{
	return ED_LookupFunction (fn_name, false);
}

dfunction_t *ED_FindFunctioni (const char *fn_name)
{
	return ED_LookupFunction (fn_name, true);
}
#else
static void ED_IndexFunctions (int *next)
{
	int i;

	indexed_functions = NULL;
	memset (function_heads, -1, sizeof(function_heads));
	/* Prepend in reverse so duplicate names still find the first function,
	 * notably Hexen II's rather than the appended Quake definition. */
	for (i = progs->numfunctions - 1; i >= 0; i--)
	{
		int offset = pr_functions[i].s_name;
		unsigned int bucket;

		/* Only index immutable image strings. Leave other offsets to
		 * PR_GetString if and when a linear lookup reaches them. */
		if ((unsigned int)offset >= (unsigned int)pr_stringssize)
			return;
		bucket = ED_NameHash (pr_strings + offset, NULL) & (FUNCTION_BUCKETS - 1);
		next[i] = function_heads[bucket];
		function_heads[bucket] = i;
	}
	function_next = next;
	indexed_functions = pr_functions;
}

/*
============
ED_FindFunction
============
*/
static dfunction_t *ED_FindFunction (const char *fn_name)
{
	dfunction_t		*func;
	int				i;

	/* A different VM or an image still being linked has no index. */
	if (pr_functions == indexed_functions)
	{
		unsigned int bucket = ED_NameHash (fn_name, NULL) & (FUNCTION_BUCKETS - 1);
		for (i = function_heads[bucket]; i >= 0; i = function_next[i])
		{
			func = &pr_functions[i];
			if (!strcmp (pr_strings + func->s_name, fn_name))
				return func;
		}
		return NULL;
	}
	for (i = 0; i < progs->numfunctions; i++)
	{
		func = &pr_functions[i];
		if ( !strcmp(PR_GetString(func->s_name), fn_name) )
			return func;
	}
	return NULL;
}

dfunction_t *ED_FindFunctioni (const char *fn_name)
{
	dfunction_t		*func;
	int				i;
	
	for (i = 0; i < progs->numfunctions; i++)
	{
		func = &pr_functions[i];
		if ( !q_strcasecmp(PR_GetString(func->s_name), fn_name) )
			return func;
	}
	return NULL;
}
#endif

#if !defined(H2W)
#include "pr_qplayer.h"

/* The playerclass message also arrives on signon after loading a save.
 * Let gamecode that knows the saved weapon frames keep an idle weapon
 * ready instead of replaying a draw that alerts nearby monsters. */
void PR_ChangePlayerWeapon (void)
{
	if (progs->crc == 5927 || progs == pr_qplayer_image)
		return;	/* Quake has no class changes. */
	if (sv.loadgame && !host_client->spawned)
	{
		dfunction_t *restore = ED_FindFunction ("JSH2_RestoreWeapon");
		if (restore && restore->first_statement > 0 && restore->numparms == 0)
		{
			PR_ExecuteProgram (restore - pr_functions, "JSH2_RestoreWeapon");
			return;
		}
	}
	PR_ExecuteProgram (*sv_globals.ClassChangeWeapon, "ClassChangeWeapon");
}

/* Loading restores the torch's next callback, not the looping sound that
 * FullTorch started. Wait for begin: earlier datagrams skip this client.
 * Replaying FullTorch itself would reset the burn time and light effects. */
void PR_RestoreTorchSound (void)
{
	edict_t *player = host_client->edict;
	eval_t *think, *until;
	const int torch_flag = 4; /* AFL_TORCH */

	if (!sv.loadgame || host_client->spawned || progs->crc == 5927 ||
	    progs == pr_qplayer_image || !((int)player->v.artifact_flags & torch_flag))
		return;

	think = GetEdictFieldValue (player, "torchthink");
	if (!think || think->function <= 0 || think->function >= progs->numfunctions ||
	    strcmp (PR_GetString (pr_functions[think->function].s_name), "DimTorch"))
		return;
	until = GetEdictFieldValue (player, "torchtime");
	if (until && until->_float > sv.time)
		SV_StartSound (player, 4 /* CHAN_BODY */, "raven/fire1.wav", 255, 1 /* ATTN_NORM */);
}

void PR_InitSpawnParms (void)
{
	if (PR_QuakePlayerSpawnParms ())
		return;
	if (progs->crc == 5927)
	{
		dfunction_t *fn = ED_FindFunction ("SetNewParms");
		if (!fn || fn->first_statement <= 0 || fn->numparms)
			Host_Error ("Quake gamecode has no valid SetNewParms");
		PR_ExecuteProgram (fn - pr_functions, "SetNewParms");
		memcpy (host_client->spawn_parms, sv_globals.parm, sizeof(host_client->spawn_parms));
	}
	else
		memcpy (sv_globals.parm, host_client->spawn_parms, sizeof(host_client->spawn_parms));
}

static qboolean PR_JspMarker (const dfunction_t *fn)
{
	return fn && fn->first_statement > 0 && fn->numparms == 0;
}

/* A disconnect frees the progs hunk without clearing `progs'. Never show
 * a previous game's markers while disconnected or on a remote server. */
static unsigned	pr_jsp_generation;

unsigned PR_JspGeneration (void)
{
	return sv.active && progs ? pr_jsp_generation : 0;
}

/*
============
jsp_* switches the loaded game code defines (GitHub #754)

The live list is rebuilt at each PR_LoadProgs. Only valid, distinct markers
in that image count towards 32, including built-ins. The cvar registry keeps
its nodes and names for the process lifetime, unlike the progs string hunk.
Bound the archive independently: even a stuffed register_jsp_switch flood
cannot allocate indefinitely or cost the next game any of its rows. If the
archive fills, reuse only temporary slots not needed by the incoming game.

config.cfg runs before the first map. Accept the old bare registration
followed by an assignment, but save each switch in one command so an alias
or another cvar claiming the name next session cannot receive its value.
An empty string means registered but not yet set; "0" is a real choice.
============
*/
#define	PR_JSP_BUILTIN	((int)(sizeof(pr_jsp_switches) / sizeof(pr_jsp_switches[0])))
#define	PR_JSP_ARCHIVE	256
#define	PR_JSP_POOL	(PR_JSP_ARCHIVE + PR_JSP_MAX)
#define	PR_JSP_REGISTER_CMD	"register_jsp_switch"

static cvar_t	pr_jsp_pool[PR_JSP_POOL];
static char	pr_jsp_pool_names[PR_JSP_POOL][PR_JSP_NAMELEN];
static int	pr_jsp_pool_count;
static qboolean	pr_jsp_capped;
static qboolean	pr_jsp_archive_full;

static struct
{
	const char	*name;
	pr_jsp_text_t	text;
} pr_jsp_live[PR_JSP_MAX];
static int	pr_jsp_count, pr_jsp_mod_count;
static const char *pr_jsp_mod_names[PR_JSP_MAX];

static cvar_t *PR_JspBuiltin (const char *name)
{
	int	i;

	for (i = 0; i < PR_JSP_BUILTIN; i++)
		if (!strcmp (pr_jsp_switches[i].name, name))
			return &pr_jsp_switches[i];
	return NULL;
}

const pr_jsp_text_t *PR_JspSwitchText (const char *name)
{
	int	i;

	for (i = 0; i < pr_jsp_count; i++)
		if (!strcmp (pr_jsp_live[i].name, name))
			return &pr_jsp_live[i].text;
	return NULL;
}

static int PR_JspPoolIndex (const char *name)
{
	int	i;

	for (i = 0; i < pr_jsp_pool_count; i++)
	{
		if (!strcmp (pr_jsp_pool_names[i], name))
			return i;
	}
	return -1;
}

/* PR_LoadProgs has already converted v6 statements/defs to v7, validated
 * operands and checked the string lump's final NUL. Only a leading return
 * of a string immediate is text. In particular a named variable can also
 * hold a perfectly valid string offset. With -on HCC gives both the same
 * "LCL+" name, so we can't prove a literal and use the fallback instead. */
static const char *PR_JspLiteral (const dfunction_t *fn)
{
	const dstatement_t *st = &pr_statements[fn->first_statement];
	const ddef_t	*def;
	const char	*name;
	int		ofs;

	if (st->op != OP_RETURN || st->a < RESERVED_OFS)
		return "";
	def = ED_GlobalAtOfs (st->a);
	if (!def || def->type != ev_string || def->s_name <= 0 || def->s_name >= pr_stringssize)
		return "";
	name = pr_strings + def->s_name;
	if (strcmp (name, IMMEDIATE_NAME) && strcmp (name, "IMMEDIATE"))
		return "";
	ofs = G_INT(st->a);
	if (ofs <= 0 || ofs >= pr_stringssize)
		return "";
	return pr_strings + ofs;
}

/* Consume the entire field even when clipped: a long tooltip can still
 * end in |off. Control characters must not spill into another menu row. */
static const char *PR_JspField (const char *in, char *out, size_t size)
{
	size_t	n = 0;

	for (; *in && *in != '|'; in++)
	{
		if (n + 1 < size)
			out[n++] = q_isprint ((unsigned char)*in) ? *in : ' ';
	}
	while (n && out[n - 1] == ' ')
		n--;
	out[n] = 0;
	return *in ? in + 1 : in;
}

static const char *PR_JspReadText (const dfunction_t *fn, pr_jsp_text_t *text)
{
	const char *s = PR_JspLiteral (fn);

	s = PR_JspField (s, text->label, sizeof(text->label));
	s = PR_JspField (s, text->tooltip, sizeof(text->tooltip));
	return !strcmp (s, "off") ? "0" : "1";
}

static qboolean PR_JspValidName (const char *name)
{
	size_t	i, len = strlen (name);

	if (strncmp (name, "jsp_", 4) != 0 || len <= 4 || len >= PR_JSP_NAMELEN)
		return false;
	/* written back to config.cfg unquoted, so nothing the tokenizer splits */
	for (i = 4; i < len; i++)
	{
		if (!q_isalnum ((unsigned char)name[i]) && name[i] != '_')
			return false;
	}
	return true;
}

static qboolean PR_JspTaken (const char *name)
{
	if (Cmd_Exists (name) || Cmd_AliasExists (name))
		return true;
	return Cvar_FindVar (name) && !PR_JspBuiltin (name) && PR_JspPoolIndex (name) < 0;
}

/* NULL initial is a registration from config, not a marker default. */
static cvar_t *PR_AddJspSwitch (const char *name, const char *initial)
{
	int	n = PR_JspPoolIndex (name);
	cvar_t	*var;
	qboolean	reuse = false;

	if (n < 0)
	{
		n = pr_jsp_pool_count;
		if (n >= PR_JSP_ARCHIVE)
		{
			if (!initial)
				return NULL;
			if (!pr_jsp_archive_full)
			{
				pr_jsp_archive_full = true;
				Con_Printf ("Already keeping %d jsp_* settings; additional switches are temporary\n",
					    PR_JSP_ARCHIVE);
			}
			/* All incoming names are known. Even at capacity, one of
			 * the 32 temporary slots must be free for this new name. */
			for (n = PR_JSP_ARCHIVE; n < pr_jsp_pool_count; n++)
				if (!PR_JspSwitchText (pr_jsp_pool_names[n]))
					break;
			reuse = n < pr_jsp_pool_count;
		}
		q_strlcpy (pr_jsp_pool_names[n], name, PR_JSP_NAMELEN);
		if (!reuse)
		{
			var = &pr_jsp_pool[n];
			var->name = pr_jsp_pool_names[n];
			var->string = initial ? initial : "";
			var->flags = n < PR_JSP_ARCHIVE ? CVAR_ARCHIVE : CVAR_NONE;
			Cvar_RegisterVariable (var);
			pr_jsp_pool_count++;
			return var;
		}
	}

	var = &pr_jsp_pool[n];
	if (initial)
	{
		/* Refresh resetcfg's default, not the player's choice. */
		if (strcmp (var->default_string, initial))
		{
			Z_Free ((void *)var->default_string);
			var->default_string = Z_Strdup (initial);
		}
		if (reuse || !*var->string)
			Cvar_SetQuick (var, initial);
	}
	return var;
}

static void PR_ScanJspSwitches (void)
{
	int		i, full = 0;
	const dfunction_t *markers[PR_JSP_MAX];

	pr_jsp_count = pr_jsp_mod_count = 0;
	if (++pr_jsp_generation == 0)
		pr_jsp_generation++;
	for (i = 0; i < progs->numfunctions; i++)
	{
		const char *name = PR_GetString (pr_functions[i].s_name);
		if (strncmp (name, "jsp_", 4) != 0 || !PR_JspMarker (&pr_functions[i]))
			continue;
		if (!PR_JspValidName (name))
		{
			Con_DPrintf ("%s: %.32s is not a usable switch name\n", __thisfunc__, name);
			continue;
		}
		if (PR_JspSwitchText (name) || PR_JspTaken (name))
			continue;
		if (pr_jsp_count == PR_JSP_MAX)
		{
			full++;
			continue;
		}
		pr_jsp_live[pr_jsp_count].name = name;
		markers[pr_jsp_count++] = &pr_functions[i];
	}

	for (i = 0; i < pr_jsp_count; i++)
	{
		const char *name = pr_jsp_live[i].name;
		pr_jsp_text_t *text = &pr_jsp_live[i].text;
		cvar_t *var = PR_JspBuiltin (name);

		if (var)
		{
			/* Three switches reserve engine text. All ten retain
			 * Hexenwail's defaults, independently of marker text. */
			if (!strcmp (name, "jsp_loosedrops") || !strcmp (name, "jsp_tempestcharge") ||
			    !strcmp (name, "jsp_torchblaze"))
				text->label[0] = text->tooltip[0] = 0;
			else
				PR_JspReadText (markers[i], text);
		}
		else
		{
			var = PR_AddJspSwitch (name, PR_JspReadText (markers[i], text));
			pr_jsp_mod_names[pr_jsp_mod_count++] = var->name;
		}
		pr_jsp_live[i].name = var->name;
	}
	/* Once a session: every map loads the progs again. */
	if (full && !pr_jsp_capped)
	{
		pr_jsp_capped = true;
		Con_Printf ("Game code defines %d jsp_* switch%s past the %d the engine lists; ignored\n",
			    full, (full == 1) ? "" : "es", PR_JSP_MAX);
	}
}

static void PR_RegisterJspSwitch_f (void)
{
	const char	*name = Cmd_Argv (1);
	const char	*value = Cmd_Argv (2);
	cvar_t		*var;

	if (Cmd_Argc () != 2 && (Cmd_Argc () != 3 || (strcmp (value, "0") && strcmp (value, "1"))))
	{
		Con_Printf ("usage: %s <jsp_name> [0|1]\n", PR_JSP_REGISTER_CMD);
		return;
	}
	if (!PR_JspValidName (name))
	{
		Con_Printf ("%s: %s is not a jsp_* switch name\n", PR_JSP_REGISTER_CMD, name);
		return;
	}
	if (PR_JspBuiltin (name) || PR_JspTaken (name))
		return;
	var = PR_AddJspSwitch (name, NULL);
	if (!var)
		Con_Printf ("%s: %s not registered, already keeping %d switches\n",
			    PR_JSP_REGISTER_CMD, name, PR_JSP_ARCHIVE);
	else if (Cmd_Argc () == 3)
		Cvar_SetQuick (var, value);
}

/* Write each assigned switch once and take CVAR_ARCHIVE off the saved
 * pool until PR_WriteJspSwitchesDone, so
 * that Cvar_WriteVariables, called in between, neither writes the value a
 * second time nor writes a dropped switch's value with nothing to register it.
 * The flag stays on the rest of the time because it is what marks the config
 * dirty on a change and what resetcfg resets. */
void PR_WriteJspSwitches (FILE *f)
{
	int	i;
	cvar_t	*var;

	for (i = 0; i < pr_jsp_pool_count && i < PR_JSP_ARCHIVE; i++)
	{
		var = &pr_jsp_pool[i];
		if (*var->string)
			fprintf (f, "%s %s %d\n", PR_JSP_REGISTER_CMD, var->name, var->value != 0);
		var->flags &= ~CVAR_ARCHIVE;
	}
}

void PR_WriteJspSwitchesDone (void)
{
	int	i;

	for (i = 0; i < pr_jsp_pool_count && i < PR_JSP_ARCHIVE; i++)
		pr_jsp_pool[i].flags |= CVAR_ARCHIVE;
}

int PR_JspSwitchCount (void)
{
	return pr_jsp_mod_count;
}

const char *PR_JspSwitchName (int i)
{
	if (i < 0 || i >= pr_jsp_mod_count)
		return NULL;
	return pr_jsp_mod_names[i];
}
#endif


eval_t *GetEdictFieldValue(edict_t *ed, const char *field)
{
#ifdef PR_EXEC_LIVE
	return ED_LookupField (field, &ed->v);
#else
	ddef_t *def = *field ? ED_FindField (field) : NULL;

	if (!def)
		return NULL;

	return (eval_t *)((char *)&ed->v + def->ofs*4);
#endif
}


/*
============
PR_ValueString
(etype_t type, eval_t *val)

Returns a string describing *data in a type specific manner
=============
*/
static const char *PR_ValueString (int type, eval_t *val)
{
	static char	line[512];
	ddef_t		*def;
	dfunction_t	*f;

	type &= ~DEF_SAVEGLOBAL;

	switch (type)
	{
	case ev_string:
		q_snprintf (line, sizeof(line), "%s", PR_GetString(val->string));
		break;
	case ev_entity:
		q_snprintf (line, sizeof(line), "entity %i", NUM_FOR_EDICT(PROG_TO_EDICT(val->edict)) );
		break;
	case ev_function:
		f = pr_functions + val->function;
		q_snprintf (line, sizeof(line), "%s()", PR_GetString(f->s_name));
		break;
	case ev_field:
		def = ED_FieldAtOfs ( val->_int );
		q_snprintf (line, sizeof(line), ".%s", PR_GetString(def->s_name));
		break;
	case ev_void:
		q_snprintf (line, sizeof(line), "void");
		break;
	case ev_float:
		q_snprintf (line, sizeof(line), "%5.1f", val->_float);
		break;
	case ev_vector:
		q_snprintf (line, sizeof(line), "'%5.1f %5.1f %5.1f'", val->vector[0], val->vector[1], val->vector[2]);
		break;
	case ev_pointer:
		q_snprintf (line, sizeof(line), "pointer");
		break;
	default:
		q_snprintf (line, sizeof(line), "bad type %i", type);
		break;
	}

	return line;
}

#ifndef PR_EXEC_LIVE
/*
============
PR_UglyValueString
(etype_t type, eval_t *val)

Returns a string describing *data in a type specific manner
Easier to parse than PR_ValueString
=============
*/
static const char *PR_UglyValueString (int type, eval_t *val)
{
	static char	line[512];
	ddef_t		*def;
	dfunction_t	*f;

	type &= ~DEF_SAVEGLOBAL;

	switch (type)
	{
	case ev_string:
		q_snprintf (line, sizeof(line), "%s", PR_GetString(val->string));
		break;
	case ev_entity:
		q_snprintf (line, sizeof(line), "%i", NUM_FOR_EDICT(PROG_TO_EDICT(val->edict)));
		break;
	case ev_function:
		f = pr_functions + val->function;
#ifndef H2W
		/* Both programs export callbacks such as monster_use. Loading
		 * by bare name would silently bind those to the H2 function. */
		if (PR_TwoImages () && val->function >= pr_cross_first)
		{
			q_snprintf (line, sizeof(line), "qc.%s", PR_GetString(f->s_name));
			break;
		}
#endif
		q_snprintf (line, sizeof(line), "%s", PR_GetString(f->s_name));
		break;
	case ev_field:
		def = ED_FieldAtOfs ( val->_int );
		q_snprintf (line, sizeof(line), "%s", PR_GetString(def->s_name));
		break;
	case ev_void:
		q_snprintf (line, sizeof(line), "void");
		break;
	case ev_float:
		q_snprintf (line, sizeof(line), "%f", val->_float);
		break;
	case ev_vector:
		q_snprintf (line, sizeof(line), "%f %f %f", val->vector[0], val->vector[1], val->vector[2]);
		break;
	default:
		q_snprintf (line, sizeof(line), "bad type %i", type);
		break;
	}

	return line;
}
#endif

/*
============
PR_GlobalString

Returns a string with a description and the contents of a global,
padded to 20 field width
============
*/
const char *PR_GlobalString (int ofs)
{
	static char	line[512];
	const char	*s;
	int		i;
	ddef_t		*def;
	void		*val;

	val = (void *)&pr_globals[ofs];
	def = ED_GlobalAtOfs(ofs);
	if (!def)
		q_snprintf (line, sizeof(line), "%i(?)", ofs);
	else
	{
		s = PR_ValueString (def->type, (eval_t *)val);
		q_snprintf (line, sizeof(line), "%i(%s)%s", ofs, PR_GetString(def->s_name), s);
	}

	i = strlen(line);
	for ( ; i < 20; i++)
		strcat (line, " ");
	strcat (line, " ");

	return line;
}

const char *PR_GlobalStringNoContents (int ofs)
{
	static char	line[512];
	int		i;
	ddef_t		*def;

	def = ED_GlobalAtOfs(ofs);
	if (!def)
		q_snprintf (line, sizeof(line), "%i(?)", ofs);
	else
		q_snprintf (line, sizeof(line), "%i(%s)", ofs, PR_GetString(def->s_name));

	i = strlen(line);
	for ( ; i < 20; i++)
		strcat (line, " ");
	strcat (line, " ");

	return line;
}


/*
=============
ED_Print

For debugging
=============
*/
void ED_Print (edict_t *ed)
{
	ddef_t	*d;
	int		*v;
	int		i, j, l;
	const char	*name;
	int		type;

	if (ed->free)
	{
		Con_Printf ("FREE\n");
		return;
	}

	Con_Printf("\nEDICT %i:\n", NUM_FOR_EDICT(ed));
	for (i = 1; i < progs->numfielddefs; i++)
	{
		d = &pr_fielddefs[i];
		name = PR_GetString(d->s_name);
		l = strlen (name);
		j = l - 1;
		if (j > 0 && name[j-1] == '_' && name[j] >= 'x' && name[j] <= 'z')
			continue;	// skip _x, _y, _z vars

		v = (int *)((char *)&ed->v + d->ofs*4);

	// if the value is still all 0, skip the field
		type = d->type & ~DEF_SAVEGLOBAL;

		for (j = 0; j < type_size[type]; j++)
		{
			if (v[j])
				break;
		}
		if (j == type_size[type])
			continue;

		Con_Printf ("%s", name);
		while (l++ < 15)
			Con_Printf (" ");

		Con_Printf ("%s\n", PR_ValueString(d->type, (eval_t *)v));
	}
}

/*
=============
ED_FieldValueString

One formatted field value for the r_showfields overlay (uhexen2-a5nn.10).

Returns NULL for exactly the fields ED_Print hides -- the _x/_y/_z aliases
that shadow a vector, and anything still all-zero -- so a caller can skip a
NULL rather than restate that rule.  The result is PR_ValueString's static
buffer: copy it before calling again.
=============
*/
const char *ED_FieldValueString (edict_t *ed, ddef_t *d)
{
	const char	*name;
	int		*v;
	int		j, l, type;

	if (!ed || ed->free || !d)
		return NULL;

	name = PR_GetString (d->s_name);
	if (!name)
		return NULL;
	l = strlen (name);
	j = l - 1;
	if (j > 0 && name[j-1] == '_' && name[j] >= 'x' && name[j] <= 'z')
		return NULL;	/* skip _x, _y, _z vars */

	v = (int *)((char *)&ed->v + d->ofs*4);
	type = d->type & ~DEF_SAVEGLOBAL;
	if (type < 0 || type >= (int)(sizeof(type_size)/sizeof(type_size[0])))
		return NULL;
	for (j = 0; j < type_size[type]; j++)
	{
		if (v[j])
			break;
	}
	if (j == type_size[type])
		return NULL;	/* still all zero */

	return PR_ValueString (d->type, (eval_t *)v);
}

/*
=============
ED_GetProperty

Get the value of an edict property by name
=============
*/
const char* ED_GetProperty (edict_t *ed, char* propname)
{
	static char	ret[1];
	ddef_t	*d;
	int		*v;
	int		i;
	const char	*name;

	ret[0] = '\0';

	if (ed->free)
		return ret;

	for (i = 1; i < progs->numfielddefs; i++)
	{
		d = &pr_fielddefs[i];
		name = PR_GetString(d->s_name);

		if (!q_strncasecmp(name, propname, strlen(propname)))
		{
			v = (int*)((char*)&ed->v + d->ofs * 4);
			return PR_ValueString(d->type, (eval_t*)v);
		}
		else
		{
			continue;
		}
	}

	return ret;
}

#ifdef PR_EXEC_LIVE
/* The Rust iterator visits a validated, v7-width definition table. Retain
 * the host lookup boundary: a bad name fails before the key is printed,
 * a bad value after. NUM_FOR_EDICT also owns the freed-reference policy. */
extern const ddef_t *VM_NextSave (const ddef_t *defs, int count, int *next,
				const int *words, int globals, const char **name);
extern void VM_FormatSave (char *dst, size_t size, int type, const int *words,
			   const char *text, int entity, int quake_first);

static void ED_WritePairs (FILE *f, const ddef_t *defs, int count, const int *words, int globals)
{
	const ddef_t *d;
	const char *name;
	int next = globals ? 0 : 1, quake_first = -1;
	char line[512];
#ifndef H2W
	if (PR_TwoImages ())
		quake_first = pr_cross_first;
#endif
	while ((d = VM_NextSave (defs, count, &next, words, globals, &name)) != NULL)
	{
		const int *value = words + d->ofs;
		const char *text = NULL;
		int entity = 0, type = d->type & ~DEF_SAVEGLOBAL;

		if (!name)
			PR_GetString (d->s_name); /* deliver the lookup error */
		if (!globals)
			q_strlcpy (field_name, name, sizeof(field_name));
		fprintf (f, "\"%s\" ", name);
		switch (type)
		{
		case ev_string: text = PR_GetString (*value); break;
		case ev_entity: entity = NUM_FOR_EDICT (PROG_TO_EDICT (*value)); break;
		case ev_function: text = PR_GetString (pr_functions[*value].s_name); break;
		case ev_field: text = PR_GetString (ED_FieldAtOfs (*value)->s_name); break;
		}
		VM_FormatSave (line, sizeof(line), type, value, text, entity, quake_first);
		fprintf (f, "\"%s\"\n", line);
	}
}
#endif

/*
=============
ED_Write

For savegames
=============
*/
void ED_Write (FILE *f, edict_t *ed)
{
#ifndef PR_EXEC_LIVE
	ddef_t	*d;
	int		*v;
	int		i, j;
	const char	*name;
	int		type;
#endif

	fprintf (f, "{\n");

	if (ed->free)
	{
		fprintf (f, "}\n");
		return;
	}

	RemoveBadReferences = true;

	if (ed->v.classname)
		q_strlcpy (class_name, PR_GetString(ed->v.classname), sizeof(class_name));
	else
		class_name[0] = 0;

#ifdef PR_EXEC_LIVE
	ED_WritePairs (f, pr_fielddefs, progs->numfielddefs, (const int *)&ed->v, false);
#else
	for (i = 1; i < progs->numfielddefs; i++)
	{
		d = &pr_fielddefs[i];
		name = PR_GetString(d->s_name);
		j = strlen(name) - 1;
		if (j > 0 && name[j-1] == '_' && name[j] >= 'x' && name[j] <= 'z')
			continue;	// skip _x, _y, _z vars

		v = (int *)((char *)&ed->v + d->ofs*4);

	// if the value is still all 0, skip the field
		type = d->type & ~DEF_SAVEGLOBAL;
		for (j = 0; j < type_size[type]; j++)
		{
			if (v[j])
				break;
		}
		if (j == type_size[type])
			continue;

		q_strlcpy(field_name, name, sizeof(field_name));
		fprintf (f, "\"%s\" ", name);
		fprintf (f, "\"%s\"\n", PR_UglyValueString(d->type, (eval_t *)v));
	}
#endif

	field_name[0] = 0;
	class_name[0] = 0;

	fprintf (f, "}\n");

	RemoveBadReferences = false;
}

void ED_PrintNum (int ent)
{
	ED_Print (EDICT_NUM(ent));
}

/*
=============
ED_PrintEdicts

For debugging, prints all the entities in the current server
=============
*/
void ED_PrintEdicts (void)
{
	int		i;

	if (!PR_ServerActive ())
		return;

	Con_Printf ("%i entities\n", sv.num_edicts);
	for (i = 0; i < sv.num_edicts; i++)
		ED_PrintNum (i);
}

/*
=============
ED_PrintEdict_f

For debugging, prints a single edicy
=============
*/
static void ED_PrintEdict_f (void)
{
	int		i;

	if (!PR_ServerActive ())
		return;

	i = atoi (Cmd_Argv(1));
	if (i < 0 || i >= sv.num_edicts)
	{
		Con_Printf("Bad edict number\n");
		return;
	}
	ED_PrintNum (i);
}

/*
=============
ED_Count

For debugging
=============
*/
static void ED_Count (void)
{
	edict_t	*ent;
	int	i, active, models, solid, step;

	if (!PR_ServerActive ())
		return;

	active = models = solid = step = 0;
	for (i = 0; i < sv.num_edicts; i++)
	{
		ent = EDICT_NUM(i);
		if (ent->free)
			continue;
		active++;
		if (ent->v.solid)
			solid++;
		if (ent->v.model)
			models++;
		if (ent->v.movetype == MOVETYPE_STEP)
			step++;
	}

	Con_Printf ("num_edicts:%3i\n", sv.num_edicts);
	Con_Printf ("active    :%3i\n", active);
	Con_Printf ("view      :%3i\n", models);
	Con_Printf ("touch     :%3i\n", solid);
	Con_Printf ("step      :%3i\n", step);
}


/*
==============================================================================

ARCHIVING GLOBALS

FIXME: need to tag constants, doesn't really work
==============================================================================
*/

#ifndef PR_EXEC_LIVE
/*
=============
ED_WriteGlobals
=============
*/
void ED_WriteGlobals (FILE *f)
{
	ddef_t		*def;
	int			i;
	const char		*name;
	int			type;

	fprintf (f, "{\n");
#ifndef H2W
	if (progs == pr_cross_image)
		fprintf (f, "\"qc.program\" \"%u:%u\"\n", pr_crc, pr_cross_crc);
	/* Its own key, so neither mode loads the other's saves. */
	if (progs == pr_qplayer_image)
		fprintf (f, "\"qc.player\" \"%u:%u\"\n", pr_crc, pr_cross_crc);
#endif
	for (i = 0; i < progs->numglobaldefs; i++)
	{
		def = &pr_globaldefs[i];
		type = def->type;
		if ( !(def->type & DEF_SAVEGLOBAL) )
			continue;
		type &= ~DEF_SAVEGLOBAL;

		if (type != ev_string && type != ev_float && type != ev_entity)
			continue;

		name = PR_GetString(def->s_name);
		fprintf (f, "\"%s\" ", name);
		fprintf (f, "\"%s\"\n", PR_UglyValueString(type, (eval_t *)&pr_globals[def->ofs]));
	}
	fprintf (f, "}\n");
}

/*
=============
ED_ParseGlobals
=============
*/
void ED_ParseGlobals (const char *data)
{
	char	keyname[64];
	ddef_t	*key;
#ifndef H2W
	qboolean crossover = false;
	qboolean qplayer = false;
#endif

	while (1)
	{
	// parse key
		data = COM_Parse (data);
		if (com_token[0] == '}')
			break;
		if (!data)
			Host_Error ("%s: EOF without closing brace", __thisfunc__);

		q_strlcpy (keyname, com_token, sizeof(keyname));

	// parse value
		data = COM_Parse (data);
		if (!data)
			Host_Error ("%s: EOF without closing brace", __thisfunc__);

		if (com_token[0] == '}')
			Host_Error ("%s: closing brace without data", __thisfunc__);

#ifndef H2W
		if (!strcmp (keyname, "qc.program"))
		{
			char expected[32];
			if (progs != pr_cross_image)
				Host_Error ("This save is from the Quake crossover mode (Mods > Quake, or -quakecross)");
			q_snprintf (expected, sizeof(expected), "%u:%u", pr_crc, pr_cross_crc);
			if (strcmp (com_token, expected))
				Host_Error ("Crossover save requires matching Hexen II and Quake gamecode");
			crossover = true;
			continue;
		}
		if (!strcmp (keyname, "qc.player"))
		{
			char expected[32];
			if (progs != pr_qplayer_image)
				Host_Error ("This save is from the Quake player mode (Mods > Quake > Reverse crossover, or -quakeplayer)");
			q_snprintf (expected, sizeof(expected), "%u:%u", pr_crc, pr_cross_crc);
			if (strcmp (com_token, expected))
				Host_Error ("Quake player save requires matching Hexen II and Quake gamecode");
			qplayer = true;
			continue;
		}
#endif
		key = ED_FindGlobal (keyname);
		if (!key)
		{
			Con_Printf ("'%s' is not a global\n", keyname);
			continue;
		}

		if (!ED_ParseEpair ((void *)pr_globals, key, com_token))
			Host_Error ("%s: parse error", __thisfunc__);
	}
#ifndef H2W
	if (progs == pr_cross_image && !crossover)
		Host_Error ("Not a crossover save; load it outside the Quake crossover mode");
	if (progs == pr_qplayer_image && !qplayer)
		Host_Error ("Not a Quake player save; load it outside the Quake player mode");
#endif
}

//============================================================================


/*
=============
ED_NewString
=============
*/
static string_t ED_NewString (const char *string)
{
	char	*new_p;
	int		i, l;
	string_t	num;

	l = strlen(string) + 1;
	num = PR_AllocString (l, &new_p);

	for (i = 0; i < l; i++)
	{
		if (string[i] == '\\' && i < l-1)
		{
			i++;
			if (string[i] == 'n')
				*new_p++ = '\n';
			else
				*new_p++ = '\\';
		}
		else
			*new_p++ = string[i];
	}

	return num;
}


/*
=============
ED_ParseEval

Can parse either fields or globals
returns false if error
=============
*/
static qboolean	ED_ParseEpair (void *base, ddef_t *key, const char *s)
{
	int		i;
	char	string[128];
	ddef_t	*def;
	char	*v, *w;
	char	*end;
	void	*d;
	dfunction_t	*func;

	d = (void *)((int *)base + key->ofs);

	switch (key->type & ~DEF_SAVEGLOBAL)
	{
	case ev_string:
		*(string_t *)d = ED_NewString(s);
		break;

	case ev_float:
		*(float *)d = atof (s);
		break;

	case ev_vector:
		q_strlcpy (string, s, sizeof(string));
		end = (char *)string + strlen(string);
		v = string;
		w = string;

		for (i = 0; i < 3 && (w <= end); i++) // ericw -- added (w <= end) check
		{
		// set v to the next space (or 0 byte), and change that char to a 0 byte
			while (*v && *v != ' ')
				v++;
			*v = 0;
			((float *)d)[i] = atof (w);
			w = v = v+1;
		}
		// ericw -- fill remaining elements to 0 in case we hit the end of string
		// before reading 3 floats.
		if (i < 3)
		{
			Con_DPrintf ("Avoided reading garbage for \"%s\" \"%s\"\n",
				     PR_GetString(key->s_name), s);
			for (; i < 3; i++)
				((float *)d)[i] = 0.0f;
		}
		break;

	case ev_entity:
		*(int *)d = EDICT_TO_PROG(EDICT_NUM(atoi (s)));
		break;

	case ev_field:
		def = ED_FindField (s);
		if (!def)
		{
			Con_Printf ("Can't find field %s\n", s);
			return false;
		}
		*(int *)d = G_INT(def->ofs);
		break;

	case ev_function:
#ifndef H2W
		if (PR_TwoImages () && !strncmp (s, "qc.", 3))
		{
			int i;
			func = NULL;
			for (i = pr_cross_first; i < progs->numfunctions; i++)
				if (!strcmp (s + 3, PR_GetString (pr_functions[i].s_name)))
				{
					func = &pr_functions[i];
					break;
				}
		}
		else
#endif
			func = ED_FindFunction (s);
		if (!func)
		{
			Con_Printf ("Can't find function %s\n", s);
			return false;
		}
		*(func_t *)d = func - pr_functions;
		break;

	default:
		break;
	}
	return true;
}

/*
====================
ED_IsEngineWorldspawnKey

True for worldspawn keys the engine reads straight out of the entity
lump (Sky_NewMap, Fog_ParseWorldspawn) and that the progs therefore has
no field for.  Callers must already have established that ED_FindField
failed, so a mod that does declare one of these keeps normal behaviour.

Engine-only keys should be spelled with a leading underscore (_sky,
_fog) per the FTE convention -- ED_ParseEdict drops those before it ever
gets here, and both worldspawn parsers strip the underscore.  This list
exists for the unprefixed spellings already baked into shipped maps.
====================
*/
static qboolean ED_IsEngineWorldspawnKey (const char *keyname)
{
	static const char *const engine_keys[] =
	{
		"sky",		/* QuakeSpasm / Quakespasm-spiked skybox */
		"skyname",	/* half-life */
		"qlsky",	/* quake lives */
		"skyfog",
		"fog",
		"wad",		/* editor bookkeeping, written by every compiler */
		"mapversion",
		NULL
	};
	int	i;

	for (i = 0; engine_keys[i]; i++)
	{
		if (!strcmp(engine_keys[i], keyname))
			return true;
	}

	return false;
}
#else
/* vm_dict_t carries only target facts, mutable destinations and the cursor.
 * COM_Parse is a returning leaf. Rust relinquishes the token before any
 * lookup, allocation or diagnostic which can transfer control to the host. */
typedef struct
{
	const char *data, *error, *fallback;
	char *midi;
	size_t midi_size;
	byte *cd;
	int *sounds, *worldtype;
	char *message;
	size_t message_size;
	int mode;
	unsigned int crc, cross_crc;
	int globals, world, quake_map, fixture, active;
	int init, image_seen, optional, angle;
	char key[256];
} vm_dict_t;

typedef enum
{
	STORE_DONE, STORE_STRING, STORE_ENTITY, STORE_FIELD, STORE_FUNCTION,
	STORE_QUAKE_FUNCTION, STORE_SHORT_VECTOR
} vm_store_t;

extern const char *VM_SaveImageKey (int mode);
extern int VM_NextPair (vm_dict_t *dict);
extern void VM_Unescape (char *dst, const char *src, size_t len);
extern vm_store_t VM_ParseValue (const vm_dict_t *dict, const ddef_t *def, int *dst, int *number);

static int ED_SaveMode (void)
{
#ifdef H2W
	return -1;
#else
	if (progs == pr_cross_image)
		return 1;
	if (progs == pr_qplayer_image)
		return 2;
	return 0;
#endif
}

void ED_WriteGlobals (FILE *f)
{
	fprintf (f, "{\n");
#ifndef H2W
	{
		const char *key = VM_SaveImageKey (ED_SaveMode ());
		if (key)
			fprintf (f, "\"%s\" \"%u:%u\"\n", key, pr_crc, pr_cross_crc);
	}
#endif
	ED_WritePairs (f, pr_globaldefs, progs->numglobaldefs, (const int *)pr_globals, true);
	fprintf (f, "}\n");
}

static string_t ED_NewString (const char *string)
{
	char *dst;
	size_t len = strlen (string) + 1;
	string_t num = PR_AllocString ((int)len, &dst);
	VM_Unescape (dst, string, len);
	return num;
}

static qboolean ED_ParseEpair (vm_dict_t *dict, int *base, ddef_t *key)
{
	int number, *dst = base + key->ofs;
	ddef_t *field;
	dfunction_t *func;
	vm_store_t action = VM_ParseValue (dict, key, dst, &number);
	switch (action)
	{
	case STORE_DONE:
		break;
	case STORE_SHORT_VECTOR:
		Con_DPrintf ("Avoided reading garbage for \"%s\" \"%s\"\n",
			     PR_GetString (key->s_name), com_token);
		break;
	case STORE_STRING:
		*dst = ED_NewString (com_token);
		break;
	case STORE_ENTITY:
		*dst = EDICT_TO_PROG (EDICT_NUM (number));
		break;
	case STORE_FIELD:
		field = ED_FindField (com_token);
		if (!field)
		{
			Con_Printf ("Can't find field %s\n", com_token);
			return false;
		}
		*dst = G_INT (field->ofs);
		break;
	case STORE_FUNCTION:
	case STORE_QUAKE_FUNCTION:
#ifndef H2W
		if (action == STORE_QUAKE_FUNCTION)
		{
			vm_strings_t table = PR_StringTable ();
			func = VM_FindFunction (&table, pr_functions + pr_cross_first,
					       progs->numfunctions - pr_cross_first,
					       com_token + 3, NULL, NULL, false);
			ED_CheckLookup (&table);
		}
		else
#endif
			func = ED_FindFunction (com_token);
		if (!func)
		{
			Con_Printf ("Can't find function %s\n", com_token);
			return false;
		}
		*dst = func - pr_functions;
		break;
	}
	return true;
}

void ED_ParseGlobals (const char *data)
{
	vm_dict_t dict = {0};
	dict.data = data;
	dict.mode = ED_SaveMode ();
	dict.globals = true;
#ifndef H2W
	dict.crc = pr_crc;
	dict.cross_crc = pr_cross_crc;
#endif
	while (VM_NextPair (&dict))
	{
		ddef_t *key = ED_FindGlobal (dict.key);
		if (!key)
			Con_Printf ("'%s' is not a global\n", dict.key);
		else if (!ED_ParseEpair (&dict, (int *)pr_globals, key))
			Host_Error ("%s: parse error", __thisfunc__);
	}
	if (dict.error)
		Host_Error ("%s", dict.error);
}
#endif

/* Keys ED_ParseEdict had to throw away because the loaded progs has no such
 * field.  Only the savegame loader consumes this -- see ED_DroppedFields().
 * uhexen2-acew. */
static int	ed_dropped_fields;

void ED_ResetDroppedFields (void)
{
	ed_dropped_fields = 0;
}

/*
====================
ED_DroppedFields

How many keys the last run of ED_ParseEdict calls silently discarded.

A savegame stores entity state as field-name/value text, and nothing in
Hexen II fingerprints the gamecode a save was written under -- Host_Loadgame_f
checks SAVEGAME_VERSION and nothing else, and progs->crc is never consulted on
load.  So a save written under one progs.dat and loaded under another with a
different field set does not fail; it succeeds with that state quietly gone.
Counting the drops is what lets the loader say so out loud.  uhexen2-acew.
====================
*/
int ED_DroppedFields (void)
{
	return ed_dropped_fields;
}

/*
====================
ED_ParseEdict

Parses an edict out of the given string, returning the new position
ed should be a properly initialized empty edict.
Used for initial level load and for savegames.
====================
*/
#ifndef H2W
/* Keys of the Quake entity being parsed that Hexen II has no field for,
 * or only a float field: Quake's "message" is text, Hexen II's a line of
 * strings.txt.  Collected by ED_ParseEdict during a mode-3 map load. */
static struct
{
	qboolean	active;
	int		sounds;
	char		message[1024];
} ed_qkeys;
static int	qm_worldtype;	/* Quake's worldspawn "worldtype" (ED_QuakeKeySound) */
#endif

#ifndef PR_EXEC_LIVE
const char *ED_ParseEdict (const char *data, edict_t *ent)
{
	ddef_t		*key;
	char		keyname[256];
	qboolean	anglehack, init;
	int		n;

	init = false;
#ifndef H2W
	ed_qkeys.sounds = 0;
	ed_qkeys.message[0] = 0;
#endif

	// clear it
	if (ent != sv.edicts)	// hack // we rely on this..
		memset (&ent->v, 0, progs->entityfields * 4);

	// go through all the dictionary pairs
	while (1)
	{
		// parse key
		data = COM_Parse (data);
		if (com_token[0] == '}')
			break;
		if (!data)
			Host_Error ("%s: EOF without closing brace", __thisfunc__);

		// anglehack is to allow QuakeEd to write single scalar angles
		// and allow them to be turned into vectors. (FIXME...)
		if (!strcmp(com_token, "angle"))
		{
			strcpy (com_token, "angles");
			anglehack = true;
		}
		else
			anglehack = false;

		// FIXME: change light to _light to get rid of this hack
		if (!strcmp(com_token, "light"))
			strcpy (com_token, "light_lev");	// hack for single light def

		q_strlcpy (keyname, com_token, sizeof(keyname));

		// another hack to fix keynames with trailing spaces
		n = strlen(keyname);
		while (n && keyname[n-1] == ' ')
		{
			keyname[n-1] = 0;
			n--;
		}

		// parse value
		data = COM_Parse (data);
		if (!data)
			Host_Error ("%s: EOF without closing brace", __thisfunc__);

		if (com_token[0] == '}')
			Host_Error ("%s: closing brace without data", __thisfunc__);

		init = true;

		// keynames with a leading underscore are used for utility comments,
		// and are immediately discarded by quake
		if (keyname[0] == '_')
			continue;

		if (q_strcasecmp(keyname,"MIDI") == 0)
		{
			q_strlcpy(sv.midi_name, com_token, sizeof(sv.midi_name));
			continue;
		}
		else if (q_strcasecmp(keyname,"CD") == 0)
		{
			sv.cd_track = (byte)atoi(com_token);
			continue;
		}
#ifndef H2W
		/* Quake's worldspawn names its CD track with "sounds" (Ironwail
		 * SV_SendServerinfo sends sv.edicts->v.sounds as svc_cdtrack).
		 * A map from the Quake PAK plays it in every mode, since the
		 * music belongs to the map.  The key still reaches the progs.
		 * #1212 */
		if (ent == sv.edicts && sv.worldmodel && sv.worldmodel->path_id == 0 &&
		    !strcmp (keyname, "sounds"))
			sv.cd_track = (byte)atoi(com_token);
#endif

#ifndef H2W
		/* Quake's key and texture theme: which key sound its doors make. */
		if (ent == sv.edicts && sv.worldmodel && sv.worldmodel->path_id == 0 &&
		    !strcmp (keyname, "worldtype"))
			qm_worldtype = atoi (com_token);
		/* quake-cross keeps Quake's text, not Hexen II's float
		 * (ED_TranslateQuakeSpawn). */
		if (qm_fixture_calls && progs == pr_cross_image && !strcmp (keyname, "message"))
			q_strlcpy (ed_qkeys.message, com_token, sizeof(ed_qkeys.message));
		if (ed_qkeys.active)
		{
			if (!strcmp (keyname, "sounds"))
			{
				ed_qkeys.sounds = atoi (com_token);
				continue;
			}
			if (!strcmp (keyname, "message"))
			{
				q_strlcpy (ed_qkeys.message, com_token, sizeof(ed_qkeys.message));
				continue;
			}
			/* Quake's key and texture theme; Hexen II has one look. */
			if (!strcmp (keyname, "worldtype"))
				continue;
		}
#endif
		key = ED_FindField (keyname);
#ifndef H2W
		/* Hexen II has no "sounds" field. Keep Quake's value in Quake's
		 * own field for ED_CrossSounds. */
		if (!key && progs == pr_cross_image && !strcmp (keyname, "sounds"))
			key = ED_FindField ("qc.sounds");
#endif
		if (!key)
		{
			/* Worldspawn keys the engine consumes itself are not progs
			 * fields and never will be, so don't nag the mapper about
			 * them.  The prefixed spellings (_sky, _fog) are already
			 * dropped by the leading-underscore rule above and are the
			 * form to prefer; these are the legacy unprefixed ones that
			 * shipping maps use.  uhexen2-9afp. */
			if (!(ent == sv.edicts && ED_IsEngineWorldspawnKey (keyname)))
			{
				Con_Printf ("'%s' is not a field\n", keyname);
				/* Counted so the savegame loader can say something a
				 * player will actually read.  Coming from a .bsp this
				 * is a mapper's typo and one line per key is the right
				 * volume; coming from a savegame it means the save was
				 * written under gamecode with a different field set and
				 * that entity is being restored with state missing, one
				 * quiet line at a time.  uhexen2-acew. */
				ed_dropped_fields++;
			}
			continue;
		}

		if (anglehack)
		{
			/* com_token holds up to 1023 chars of map/savegame
			 * text; a scalar angle needs a handful.  Copy
			 * bounded rather than trusting the value to be
			 * short -- an overlong one truncates and then
			 * fails to parse as a vector, instead of smashing
			 * this frame. */
			char	temp[32];
			q_strlcpy (temp, com_token, sizeof(temp));
			q_snprintf (com_token, sizeof(com_token),
				    "0 %s 0", temp);
		}

		if (!ED_ParseEpair ((void *)&ent->v, key, com_token))
			Host_Error ("%s: parse error", __thisfunc__);
	}

	if (!init)
		ent->free = true;

	return data;
}
#else
const char *ED_ParseEdict (const char *data, edict_t *ent)
{
	vm_dict_t dict = {0};
	dict.data = data;
	dict.mode = ED_SaveMode ();
	dict.world = ent == sv.edicts;
	dict.midi = sv.midi_name;
	dict.midi_size = sizeof(sv.midi_name);
	dict.cd = &sv.cd_track;
#ifndef H2W
	ed_qkeys.sounds = 0;
	ed_qkeys.message[0] = 0;
	dict.quake_map = sv.worldmodel && sv.worldmodel->path_id == 0;
	dict.fixture = qm_fixture_calls;
	dict.active = ed_qkeys.active;
	dict.sounds = &ed_qkeys.sounds;
	dict.worldtype = &qm_worldtype;
	dict.message = ed_qkeys.message;
	dict.message_size = sizeof(ed_qkeys.message);
#endif
	if (!dict.world)
		memset (&ent->v, 0, progs->entityfields * 4);
	while (VM_NextPair (&dict))
	{
		ddef_t *key = ED_FindField (dict.key);
		if (!key && dict.fallback)
			key = ED_FindField (dict.fallback);
		if (!key)
		{
			if (!dict.optional)
			{
				Con_Printf ("'%s' is not a field\n", dict.key);
				ed_dropped_fields++;
			}
		}
		else if (!ED_ParseEpair (&dict, (int *)&ent->v, key))
			Host_Error ("%s: parse error", __thisfunc__);
	}
	if (dict.error)
		Host_Error ("%s", dict.error);
	if (!dict.init)
		ent->free = true;
	return dict.data;
}
#endif

#ifndef H2W
/*
================
ED_IsSkillSelector

Ironwail's ED_IsSkillSelector, audited for Hexen II.

Upstream also matches target_setskill and an info_command whose message reads
"skill N"; both are Arcane Dimensions conventions with no counterpart here, so
they are dropped rather than carried as dead comparisons.  trigger_setskill
does survive the port -- Hexen II keeps the QUAKED comment in triggers.hc so
editors still offer it -- but note its implementation there is commented out,
which is why a Hexen II map that has one still gets "no spawn function".  It is
counted anyway: the checklist is asking what the AUTHOR expressed, not what the
progs will do with it.  uhexen2-a5nn.40
================
*/
static qboolean ED_IsSkillSelector (const edict_t *ent)
{
	const char *classname = PR_GetString (ent->v.classname);

	return strcmp (classname, "trigger_setskill") == 0;
}

/* Use the installed H2 puzzle models, HUD slots and save fields. The
 * pickup and both halves of a linked door must agree on the puzzle id. */
static void ED_CrossPuzzle (edict_t *ent, const char *field, const char *id)
{
	eval_t *value = GetEdictFieldValue (ent, field);
	if (!value)
		Host_Error ("-quakecross needs Hexen II puzzle field %s", field);
	value->string = PR_SetEngineString (id);
}

/* A Quake key door wants the key as a Hexen II puzzle piece; flags are
 * the door's Quake spawnflags.  ED_QuakeMover translates the bits. */
static void ED_CrossDoor (edict_t *ent, int flags)
{
	enum { Q_GOLD = 8, Q_SILVER = 16 };

	if (flags & Q_SILVER)
		ED_CrossPuzzle (ent, "puzzle_piece_1", "cskey");
	if (flags & Q_GOLD)
		ED_CrossPuzzle (ent, "puzzle_piece_2", "trkey");
}

/* H2's multi_trigger still counts and announces a trigger_secret by
 * classname; only the spawn function was commented out. Apply Quake's
 * defaults: fire once, secret.wav, string 400 "You found a secret area!".
 * Count after the skill filters, as Quake's spawn function does. */
static dfunction_t *ED_CrossSecret (edict_t *ent)
{
	dfunction_t *multiple = ED_FindFunction ("trigger_multiple");
	eval_t *wait = GetEdictFieldValue (ent, "wait");

	if (!multiple || !wait ||
	    (progs == pr_cross_image && multiple - pr_functions >= pr_cross_first))
		Host_Error ("-quakemaps needs Hexen II trigger_multiple");
	wait->_float = -1;
	if (!ent->v.soundtype)
		ent->v.soundtype = 1;
	if (!ent->v.message)
		ent->v.message = 400;
	*sv_globals.total_secrets += 1;
	return multiple;
}

/* Quake movers and triggers choose their sounds with "sounds", Hexen II's
 * with "soundtype", which Quake maps never set. After the Hexen II spawn
 * function has run, give the entity the files Quake's would have chosen.
 * NULL keeps the Hexen II value, as does a value Quake doesn't define.
 * These are a Quake map's fixtures, so they are Quake's files, under the
 * private name (quake_sound.h; #1168), even though Hexen II's code plays
 * them; misc/null.wav stays plain because the server reads it as "stop". */
#define	Q	QUAKE_SOUND_PREFIX
static void ED_CrossSounds (edict_t *ent, const char *spawnname)
{
	enum { NOISES = 4, VALUES = 5 };
	static const char *const fields[NOISES] = { "noise", "noise1", "noise2", "noise3" };
	static const struct {
		const char	*classname;
		int		zero;	/* what Quake's spawn function makes of 0 */
		const char	*noise[VALUES][NOISES];
	} table[] = {
		{ "func_door", 0, {
			{ NULL, "misc/null.wav", "misc/null.wav" },
			{ NULL, Q "doors/drclos4.wav", Q "doors/doormv1.wav" },
			{ NULL, Q "doors/hydro2.wav", Q "doors/hydro1.wav" },
			{ NULL, Q "doors/stndr2.wav", Q "doors/stndr1.wav" },
			{ NULL, Q "doors/ddoor2.wav", Q "doors/ddoor1.wav" } } },
		{ "func_door_secret", 3, {
			{ NULL },
			{ NULL, Q "doors/latch2.wav", Q "doors/winch2.wav", Q "doors/drclos4.wav" },
			{ NULL, Q "doors/airdoor2.wav", Q "doors/airdoor1.wav", Q "doors/airdoor2.wav" },
			{ NULL, Q "doors/basesec2.wav", Q "doors/basesec1.wav", Q "doors/basesec2.wav" } } },
		{ "func_button", 0, {
			{ Q "buttons/airbut1.wav" },
			{ Q "buttons/switch21.wav" },
			{ Q "buttons/switch02.wav" },
			{ Q "buttons/switch04.wav" } } },
		{ "func_plat", 2, {
			{ NULL },
			{ Q "plats/plat1.wav", Q "plats/plat2.wav" },
			{ Q "plats/medplat1.wav", Q "plats/medplat2.wav" } } },
		{ "func_train", 0, {
			{ "misc/null.wav", "misc/null.wav" },
			{ Q "plats/train2.wav", Q "plats/train1.wav" } } },
		{ "trigger_multiple", 0, {
			{ NULL },
			{ Q "misc/secret.wav" },
			{ Q "misc/talk.wav" },
			{ Q "misc/trigger1.wav" } } },
		{ "trigger_once", 0, {
			{ NULL },
			{ Q "misc/secret.wav" },
			{ Q "misc/talk.wav" },
			{ Q "misc/trigger1.wav" } } },
		{ "trigger_secret", 1, {
			{ NULL },
			{ Q "misc/secret.wav" },
			{ Q "misc/talk.wav" } } }
	};
	eval_t *sounds = GetEdictFieldValue (ent, "qc.sounds");
	size_t i;
	int value, j;

	for (i = 0; i < sizeof(table) / sizeof(table[0]); i++)
		if (!strcmp (spawnname, table[i].classname))
			break;
	if (i == sizeof(table) / sizeof(table[0]))
		return;
	value = sounds ? (int)sounds->_float : 0;
	if (!value)
		value = table[i].zero;
	if (value < 0 || value >= VALUES)
		return;
	for (j = 0; j < NOISES; j++)
	{
		const char *path = table[i].noise[value][j];
		eval_t *noise;

		if (!path)
			continue;
		noise = GetEdictFieldValue (ent, fields[j]);
		if (!noise)
			Host_Error ("-quakecross needs Hexen II field %s", fields[j]);
		PR_CrossPrecacheSound (path);
		noise->string = PR_SetEngineString (path);
	}
}
#undef	Q

/* The appended Quake definition, where both images have one. */
static dfunction_t *ED_FindCrossFunction (const char *name)
{
	int i;

	for (i = pr_cross_first; i < progs->numfunctions; i++)
		if (!strcmp (PR_GetString (pr_functions[i].s_name), name))
			return &pr_functions[i];
	Host_Error ("-quakecross needs Quake function %s", name);
	return NULL;
}

/* Quake spawn functions crossover runs. Ambient sounds only precache and
 * call ambientsound.  ambient_drip too: on a Quake map the client loads
 * Quake's looped ambience/drip1.wav, not Hexen II's unlooped one of the
 * same name: Quake's code precaches it under the private name (quake_sound.h,
 * #1168).  Exploding boxes die through
 * Hexen II's T_Damage into Quake's barrel_explode and T_RadiusDamage. */
static qboolean ED_IsCrossSpawn (const char *classname)
{
	static const char *const names[] = {
		"monster_army", "monster_dog", "monster_knight", "monster_demon1",
		"monster_ogre", "monster_wizard", "monster_zombie", "monster_shambler",
		"monster_boss",
		"ambient_comp_hum", "ambient_drip", "ambient_drone",
		"ambient_flouro_buzz", "ambient_light_buzz", "ambient_suck_wind",
		"ambient_swamp1", "ambient_swamp2", "ambient_thunder",
		"misc_explobox", "misc_explobox2"
	};
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (!strcmp (classname, names[i]))
			return true;
	return false;
}

#include "quakemap_spawn.h"
#include "quake_bosses.h"
#include "quake_tent.h"

/* -quakemaps with Hexen II's own gamecode: GitHub #1175's mode 3. */
static qboolean ED_QuakeMapMode (void)
{
	return FS_QuakeMode () == FS_QUAKE_MAPS && sv.worldmodel &&
	       sv.worldmodel->path_id == 0 && progs &&
	       progs != pr_cross_image && progs->crc != 5927;
}

/* Quake message texts, numbered after the last strings.txt line so that
 * getstring() finds them.  Rebuilt in the same order on every load of the
 * map, a savegame load included, so a saved number keeps its text.  A
 * Quake "\n" becomes '@', the line break of Hexen II's centerprint and
 * strings.txt (screen.c FindTextBreaks); a newline would be drawn as a
 * glyph, on one line (#1239). */
#define QM_MAX_STRINGS	512
static string_t	qm_strings[QM_MAX_STRINGS];
static int	qm_numstrings, qm_string_base;

static float ED_QuakeMapString (const char *text)
{
	char	buf[sizeof(ed_qkeys.message)], *copy;
	int	i, j;

	for (i = j = 0; text[i] && j < (int)sizeof(buf) - 1; i++)
	{
		if (text[i] == '\\' && text[i + 1] == 'n')
		{
			buf[j++] = '@';
			i++;
		}
		else
			buf[j++] = text[i];
	}
	buf[j] = 0;
	for (i = 0; i < qm_numstrings; i++)
		if (!strcmp (PR_GetString (qm_strings[i]), buf))
			return qm_string_base + 1 + i;
	if (qm_numstrings == QM_MAX_STRINGS)
	{
		Con_DPrintf ("Too many Quake messages, dropped \"%s\"\n", buf);
		return 0;
	}
	qm_strings[qm_numstrings] = PR_AllocString (j + 1, &copy);
	memcpy (copy, buf, j + 1);
	return qm_string_base + 1 + qm_numstrings++;
}

qboolean PR_QuakeMapString (int idx, string_t *out)
{
	idx -= qm_string_base + 1;
	if (idx < 0 || idx >= qm_numstrings || qm_string_base != host_string_count)
		return false;
	*out = qm_strings[idx];
	return true;
}

/* A Quake teleporter with a targetname only works for 0.2 seconds after
 * it fires, which keeps monsters in their closets until a trigger lets
 * them out.  Hexen II's teleport_touch dropped that test, but its
 * teleport_use still sets nextthink for the window, so the engine keeps
 * the trigger out of the world outside it.  0 outside mode 3. */
static func_t	qm_teleport_touch;

static void ED_QuakeTeleportGates (void)
{
	edict_t	*ent;
	int	i, solid;

	for (i = 1; i < sv.num_edicts; i++)
	{
		ent = EDICT_NUM (i);
		if (ent->free || ent->v.touch != qm_teleport_touch ||
		    !*PR_GetString (ent->v.targetname))
			continue;
		solid = ent->v.nextthink >= sv.time ? SOLID_TRIGGER : SOLID_NOT;
		if (ent->v.solid != solid)
		{
			ent->v.solid = solid;
			SV_LinkEdict (ent, false);
		}
	}
}

/* Quake fixtures Hexen II's code plays another way.  On a Quake map under
 * either crossover mode the engine watches three Hexen II functions as the
 * bytecode calls them, and does what Quake's own did there:
 *   door_fire    a key door opening plays Quake's key sound (#1228);
 *   train_wait   a train stopping at a "wait -1" corner plays its stop
 *                sound (#1229);
 *   multi_trigger  a trigger that fires once is removed 0.1 s later,
 *                where Hexen II keeps it (#1230), and quake-cross's
 *                trigger_setskill sets the skill (#1231).
 * The tests are on fields, not on load-time tables, so a savegame keeps
 * them.  qm_fixture_calls is false everywhere else. */
qboolean	qm_fixture_calls;
static int	qm_door_fire, qm_train_wait, qm_multi_trigger, qm_sub_null, qm_sub_remove;
static int	qm_centerprint, qm_sprint, qm_get_puzzle, qm_sound;
/* Chthon's electrodes (ED_QuakeLightningUse), and the Quake maps mode's
 * Chthon and Shub-Niggurath (ED_QuakeBossEnter).  qm_fixture_fn is an
 * empty Hexen II function: an entity's use, touch or th_die set to it is
 * one the engine answers. */
static int	qm_fixture_fn, qm_door_go_down, qm_t_damage, qm_t_radius_damage;
static int	qm_use_targets;
static int	qm_boss_shock[3];	/* Quake's boss_shocka1, b1, c1 */
static qboolean	qm_fixtures_pending;
static float	*qm_fired;	/* per edict: the time its multi_trigger ran */
static int	qm_fired_count;
static qboolean	qm_fired_pending;

void SV_QuakeTeleportGates (void)
{
	if (qm_teleport_touch && sv.active)
		ED_QuakeTeleportGates ();
	if (qm_fired_pending && sv.active)
	{
		/* Hexen II's multi_trigger leaves a fired once-trigger inert,
		 * nextthink -1 and nothing to touch, think or use; Quake's
		 * removes it 0.1 s after it fired. */
		int		i;
		qboolean	left = false;

		for (i = 1; i < sv.num_edicts && i < qm_fired_count; i++)
		{
			edict_t	*ent = EDICT_NUM (i);
			float	t = qm_fired[i];

			if (!t)
				continue;
			if (!ent->free && ent->v.nextthink == -1 && qm_sub_remove &&
			    ent->v.touch == qm_sub_null && ent->v.think == qm_sub_null &&
			    ent->v.use == qm_sub_null)
			{
				ent->v.think = qm_sub_remove;
				ent->v.nextthink = t + 0.1;
				qm_fired[i] = 0;
			}
			else if (ent->free || sv.time > t + 0.5)
				qm_fired[i] = 0;
			else
				left = true;
		}
		qm_fired_pending = left;
	}
}

/* A Hexen II function, not the appended Quake one of the same name. */
static int ED_FindH2Function (const char *name)
{
	int i, n = progs == pr_cross_image ? pr_cross_first : progs->numfunctions;

	for (i = 1; i < n; i++)
		if (!strcmp (PR_GetString (pr_functions[i].s_name), name))
			return i;
	return 0;
}

/* An appended Quake function, or 0 */
static int ED_FindQuakeFunction (const char *name)
{
	int i;

	if (progs != pr_cross_image)
		return 0;
	for (i = pr_cross_first; i < progs->numfunctions; i++)
		if (!strcmp (PR_GetString (pr_functions[i].s_name), name))
			return i;
	return 0;
}

/* Quake's message beep (ED_QuakeMessageBeep), Quake's file in both
 * modes (#1247): the Quake maps mode mounts it (quakefs.rs
 * FS_QUAKE_MAPS_SOUNDS). */
static const char *ED_QuakeTalkSound (void)
{
	return QUAKE_SOUND_PREFIX "misc/talk.wav";
}

/* Before the first entity of any map. */
static void ED_QuakeFixturesLoading (void)
{
	qm_fixture_calls = false;
	qm_fired_pending = false;
	qm_worldtype = 0;
	if (!sv.worldmodel || sv.worldmodel->path_id != 0 || !progs || progs->crc == 5927 ||
	    (progs != pr_cross_image && !ED_QuakeMapMode ()))
		return;
	qm_door_fire = ED_FindH2Function ("door_fire");
	qm_train_wait = ED_FindH2Function ("train_wait");
	qm_multi_trigger = ED_FindH2Function ("multi_trigger");
	qm_sub_null = ED_FindH2Function ("SUB_Null");
	qm_sub_remove = ED_FindH2Function ("SUB_Remove");
	qm_centerprint = ED_FindH2Function ("centerprint");
	qm_sprint = ED_FindH2Function ("sprint");
	qm_get_puzzle = ED_FindH2Function ("GetPuzzle");
	qm_sound = ED_FindH2Function ("sound");
	/* Hexen II's SUB_UseTargets passes over a use of SUB_Null; this
	 * one every progs has, and an empty body it must have. */
	qm_fixture_fn = ED_FindH2Function ("info_player_start");
	if (qm_fixture_fn && (pr_functions[qm_fixture_fn].first_statement <= 0 ||
	    pr_statements[pr_functions[qm_fixture_fn].first_statement].op != OP_DONE))
		qm_fixture_fn = 0;
	qm_door_go_down = ED_FindH2Function ("door_go_down");
	qm_t_damage = ED_FindH2Function ("T_Damage");
	qm_t_radius_damage = ED_FindH2Function ("T_RadiusDamage");
	qm_use_targets = ED_FindH2Function ("SUB_UseTargets");
	qm_boss_shock[0] = ED_FindQuakeFunction ("boss_shocka1");
	qm_boss_shock[1] = ED_FindQuakeFunction ("boss_shockb1");
	qm_boss_shock[2] = ED_FindQuakeFunction ("boss_shockc1");
	/* a savegame's bolt or boss, if one was saved mid-flight */
	qm_fixtures_pending = true;
	if (qm_fired_count < sv_max_edicts)
	{
		free (qm_fired);
		qm_fired_count = sv_max_edicts;
		qm_fired = (float *) malloc (qm_fired_count * sizeof(*qm_fired));
		if (!qm_fired)
			Sys_Error ("%s: out of memory", __thisfunc__);
	}
	memset (qm_fired, 0, qm_fired_count * sizeof(*qm_fired));
	/* ED_QuakeMessageBeep's */
	PR_CrossPrecacheSound (ED_QuakeTalkSound ());
	qm_fixture_calls = true;
}

static void ED_QuakeSoundOn (edict_t *ent, int channel, const char *sample)
{
	if (sv_enttrace_on)
		SV_EntTraceStartSound (ent, channel, sample, 255, 1 /* ATTN_NORM */);
	else
		SV_StartSound (ent, channel, sample, 255, 1 /* ATTN_NORM */);
}

static void ED_QuakeSound (edict_t *ent, const char *sample)
{
	ED_QuakeSoundOn (ent, 2 /* CHAN_VOICE */, sample);
}

/* Quake's func_door gives every door of the map its world's key sound,
 * Quake's file in both modes (#1247): the Quake maps mode mounts these
 * sounds alone of the PAK's (quakefs.rs FS_QUAKE_MAPS_SOUNDS). */
static const char *ED_QuakeKeySound (void)
{
	static const char *const use[3] = {
		QUAKE_SOUND_PREFIX "doors/meduse.wav",
		QUAKE_SOUND_PREFIX "doors/runeuse.wav",
		QUAKE_SOUND_PREFIX "doors/baseuse.wav"
	};

	return qm_worldtype >= 0 && qm_worldtype <= 2 ? use[qm_worldtype] : NULL;
}

/* And the sound of a key door tried without the key. */
static const char *ED_QuakeTrySound (void)
{
	static const char *const try_[3] = {
		QUAKE_SOUND_PREFIX "doors/medtry.wav",
		QUAKE_SOUND_PREFIX "doors/runetry.wav",
		QUAKE_SOUND_PREFIX "doors/basetry.wav"
	};

	return qm_worldtype >= 0 && qm_worldtype <= 2 ? try_[qm_worldtype] : NULL;
}

static qboolean ED_HasString (edict_t *ent, const char *field)
{
	eval_t *v = GetEdictFieldValue (ent, field);

	return v && v->string && *PR_GetString (v->string);
}

/* Quake's LinkDoors gives the master the key bits of every door linked
 * to it; ED_CrossDoor made those bits Hexen II puzzle pieces. */
static qboolean ED_QuakeKeyDoor (edict_t *master)
{
	edict_t	*e = master;
	int	n = 0;

	do
	{
		if (ED_HasString (e, "puzzle_piece_1") || ED_HasString (e, "puzzle_piece_2"))
			return true;
		e = PROG_TO_EDICT (e->v.enemy);
	} while (e != master && e != sv.edicts && ++n < 64);
	return false;
}

/* The Hexen II puzzle piece a Quake item_sigil became (qm_items). */
static qboolean ED_QuakeSigil (edict_t *ent)
{
	eval_t		*id = GetEdictFieldValue (ent, "puzzle_id");
	const qm_spawn_t *row;

	if (!id || !id->string || strcmp (PR_GetString (ent->v.classname), "puzzle_piece"))
		return false;
	for (row = qm_items; row->quake; row++)
		if (!strcmp (row->quake, "item_sigil") &&
		    !strcmp (row->puzzle, PR_GetString (id->string)))
			return true;
	return false;
}

/* PF_centerprint's message, sent for self. */
static void ED_QuakeCenterPrint (edict_t *self, edict_t *client, const char *text)
{
	int n = NUM_FOR_EDICT (client);

	if (n < 1 || n > svs.maxclients)
		return;
	if (sv_enttrace_on)
		SV_EntTraceCenterprint (self, text);
	MSG_WriteChar (&svs.clients[n - 1].message, svc_centerprint);
	MSG_WriteString (&svs.clients[n - 1].message, text);
}

/* A Quake message: a text ED_QuakeMapString keeps, not a strings.txt line. */
static qboolean ED_IsQuakeMessage (float message)
{
	string_t text;

	return message && PR_QuakeMapString ((int)message, &text);
}

/* The sound builtin, its parameters set; true skips it.  Hexen II beeps
 * misc/comm.wav on the player where a map fixture prints (#1255):
 *  - SUB_UseTargets and door_touch on CHAN_VOICE, secret_touch on
 *    CHAN_BODY: Quake's SUB_UseTargets, door_touch and fd_secret_touch
 *    beep misc/talk.wav on the same channels;
 *  - the unregistered gate's SUB_UseTargets: Quake's
 *    trigger_onlyregistered_touch beeps once, on CHAN_BODY;
 *  - counter_use's "Sequence completed!": Quake's is silent. */
static qboolean ED_QuakeMessageBeep (edict_t *self)
{
	int		to = G_INT(OFS_PARM0);
	edict_t		*owner;
	const char	*name;

	if (strcmp (G_STRING(OFS_PARM2), "misc/comm.wav") ||
	    to <= 0 || to >= sv.num_edicts * pr_edict_size ||
	    NUM_FOR_EDICT (PROG_TO_EDICT (to)) > svs.maxclients ||
	    NUM_FOR_EDICT (self) <= svs.maxclients)
		return false;
	name = PR_GetString (self->v.classname);
	if (!strcmp (name, "trigger_counter"))
		return true;
	owner = PROG_TO_EDICT (self->v.owner);
	if (!ED_IsQuakeMessage (self->v.message) && !ED_IsQuakeMessage (owner->v.message))
		return false;
	G_INT(OFS_PARM2) = PR_SetEngineString (ED_QuakeTalkSound ());
	if (!strcmp (name, "trigger_onlyregistered"))
		G_FLOAT(OFS_PARM1) = 4;	/* CHAN_BODY */
	return false;
}

/* Quake's event_lightning, Chthon's electrodes (boss.qc), on a Quake map
 * in either crossover mode (#1195).  Hexen II has no such entity, and
 * Quake's own cannot run in quake-cross: its lightning_use reads and moves
 * the electrodes through Quake's door fields, which the crossover image
 * keeps apart from the Hexen II doors' own (pr_cross_fields.h).  So the
 * entity keeps its classname, an empty use (qm_fixture_fn) that
 * ED_QuakeFixtureCall answers with lightning_use, and SV_QuakeFixturesFrame
 * runs the bolt as lightning_fire's think did.  Quake keeps the bolt's end
 * and electrodes in globals; the end and the next bolt are kept on the
 * entity instead, so a savegame holds them:
 *   attack_finished  lightning_end
 *   pausetime        when lightning_fire runs next, 0 for not at all
 * Chthon is Quake's own in quake-cross (ED_IsCrossSpawn), and the engine's
 * in quake-maps (ED_QuakeBossSpawn, #1275); in both, Quake's boss health
 * is the number of bolts he takes. */
#define	QM_STATE_TOP		0	/* both games' */
#define	QM_STATE_BOTTOM		1
#define	QM_TE_LIGHTNING3	9
#define	QM_TE_STREAM_LIGHTNING	28

static qboolean ED_IsQuakeLightning (edict_t *ent)
{
	return !ent->free && !strcmp (PR_GetString (ent->v.classname), "event_lightning");
}

/* QuakeC's find (from, target, name) */
static edict_t *ED_QuakeFindTarget (edict_t *from, const char *name)
{
	int	i;

	for (i = from ? NUM_FOR_EDICT (from) + 1 : 1; i < sv.num_edicts; i++)
	{
		edict_t *e = EDICT_NUM (i);

		if (!e->free && !strcmp (PR_GetString (e->v.target), name))
			return e;
	}
	return NULL;
}

static float ED_QuakeDoorState (edict_t *door)
{
	eval_t *state = GetEdictFieldValue (door, "state");

	return state ? state->_float : -1;
}

/* A call from inside ED_QuakeFixtureCall, which OP_CALL makes after it
 * has saved pr_xstatement for the function it is about to enter: left as
 * the nested call's last statement, that function would return there. */
static void ED_QuakeRun (int fnum, edict_t *self)
{
	int	oself = *sv_globals.self, oother = *sv_globals.other;
	int	ostatement = pr_xstatement, oargc = pr_argc;

	*sv_globals.self = EDICT_TO_PROG (self);
	PR_ExecuteProgram (fnum, "event_lightning");
	*sv_globals.self = oself;
	*sv_globals.other = oother;
	pr_xstatement = ostatement;
	pr_argc = oargc;
}

static int ED_QuakeActivator (void)
{
	ddef_t *activator = ED_FindGlobal ("activator");

	return activator ? G_INT(activator->ofs) : 0;
}

/* lightning_fire: a bolt between the electrodes every 0.1 seconds, and
 * when the second is up, the electrodes back where they came from. */
static void ED_QuakeLightningFire (edict_t *self, float t)
{
	eval_t	*end = GetEdictFieldValue (self, "attack_finished");
	eval_t	*next = GetEdictFieldValue (self, "pausetime");
	edict_t	*le1 = ED_QuakeFindTarget (NULL, "lightning");
	edict_t	*le2 = le1 ? ED_QuakeFindTarget (le1, "lightning") : NULL;
	vec3_t	p1, p2, dir;
	int	i;

	next->_float = 0;
	if (!le1 || !le2)
		return;
	if (t >= end->_float)
	{
		*sv_globals.time = t;
		if (qm_door_go_down)
		{
			ED_QuakeRun (qm_door_go_down, le1);
			ED_QuakeRun (qm_door_go_down, le2);
		}
		return;
	}
	/* mins and maxs, not absmin and absmax, as Quake's has it */
	for (i = 0; i < 3; i++)
	{
		p1[i] = (le1->v.mins[i] + le1->v.maxs[i]) * 0.5;
		p2[i] = (le2->v.mins[i] + le2->v.maxs[i]) * 0.5;
	}
	p1[2] = le1->v.absmin[2] - 16;
	p2[2] = le2->v.absmin[2] - 16;
	/* compensate for length of bolt */
	VectorSubtract (p2, p1, dir);
	VectorNormalize (dir);
	VectorMA (p2, -100, dir, p2);
	next->_float = t + 0.1f;
	qm_fixtures_pending = true;

	if (progs == pr_cross_image)
	{
		/* Quake's bolt3.mdl beam, as Quake's code sends it */
		MSG_WriteByte (&sv.reliable_datagram, svc_temp_entity);
		MSG_WriteByte (&sv.reliable_datagram, QM_TE_LIGHTNING3);
		MSG_WriteShort (&sv.reliable_datagram, 0);
		for (i = 0; i < 3; i++)
			MSG_WriteCoord (&sv.reliable_datagram, p1[i]);
		for (i = 0; i < 3; i++)
			MSG_WriteCoord (&sv.reliable_datagram, p2[i]);
	}
	else
	{
		/* The Quake maps mode has none of Quake's models: Hexen II's
		 * lightning stream, kept up for the 0.2 seconds a Quake
		 * beam lasts, as do_lightning sends it. */
		MSG_WriteByte (&sv.datagram, svc_temp_entity);
		MSG_WriteByte (&sv.datagram, QM_TE_STREAM_LIGHTNING);
		MSG_WriteShort (&sv.datagram, NUM_FOR_EDICT (self));
		MSG_WriteByte (&sv.datagram, 1);	/* tag */
		MSG_WriteByte (&sv.datagram, 4);	/* in 0.05 seconds */
		for (i = 0; i < 3; i++)
			MSG_WriteCoord (&sv.datagram, p1[i]);
		for (i = 0; i < 3; i++)
			MSG_WriteCoord (&sv.datagram, p2[i]);
	}
}

/* The boss the electrodes hurt: Quake's first monster_boss, Quake's own
 * in quake-cross and the engine's in the Quake maps mode (ED_QuakeBossSpawn). */
static edict_t *ED_QuakeBoss (void)
{
	int i;

	for (i = 1; i < sv.num_edicts; i++)
	{
		edict_t *e = EDICT_NUM (i);

		if (!e->free && !strcmp (PR_GetString (e->v.classname), "monster_boss"))
			return e;
	}
	return NULL;
}

static void ED_QuakeBossEnter (edict_t *self, int step);

/* lightning_use's "advance the boss pain if down" */
static void ED_QuakeLightningHit (edict_t *self, qboolean down)
{
	edict_t	*boss = ED_QuakeBoss ();
	int	shock, oself = *sv_globals.self;

	if (!boss)
		return;
	boss->v.enemy = ED_QuakeActivator ();
	if (!down || boss->v.health <= 0)
		return;
	/* Quake's lightning_use is the boss's self from here on */
	*sv_globals.self = EDICT_TO_PROG (boss);
	ED_QuakeSound (boss, QUAKE_SOUND_PREFIX "boss1/pain.wav");
	*sv_globals.self = oself;
	boss->v.health -= 1;
	shock = boss->v.health >= 2 ? 0 : boss->v.health == 1 ? 1 : boss->v.health == 0 ? 2 : -1;
	if (shock < 0)
		return;
	if (progs != pr_cross_image)
		ED_QuakeBossEnter (boss, QuakeBoss_Step (QB_SHOCKA + shock, 0));
	else if (qm_boss_shock[shock])
		ED_QuakeRun (qm_boss_shock[shock], boss);
}

/* lightning_use */
static void ED_QuakeLightningUse (edict_t *self)
{
	eval_t	*end = GetEdictFieldValue (self, "attack_finished");
	eval_t	*next = GetEdictFieldValue (self, "pausetime");
	edict_t	*le1, *le2;
	float	t = *sv_globals.time, s1, s2;

	if (!end || !next || end->_float >= t + 1.0f)
		return;
	le1 = ED_QuakeFindTarget (NULL, "lightning");
	le2 = le1 ? ED_QuakeFindTarget (le1, "lightning") : NULL;
	if (!le1 || !le2)
	{
		Con_DPrintf ("missing lightning targets\n");
		return;
	}
	s1 = ED_QuakeDoorState (le1);
	s2 = ED_QuakeDoorState (le2);
	if ((s1 != QM_STATE_TOP && s1 != QM_STATE_BOTTOM) ||
	    (s2 != QM_STATE_TOP && s2 != QM_STATE_BOTTOM) || s1 != s2)
		return;
	/* don't let the electrodes go back up until the bolt is done */
	le1->v.nextthink = -1;
	le2->v.nextthink = -1;
	end->_float = t + 1.0f;
	ED_QuakeSound (self, QUAKE_SOUND_PREFIX "misc/power.wav");
	ED_QuakeLightningFire (self, t);
	ED_QuakeLightningHit (self, s1 == QM_STATE_TOP);
}

/* An event_lightning's spawn function: the empty one, which leaves it as
 * it is. */
static dfunction_t *ED_QuakeLightning (edict_t *ent)
{
	if (!qm_fixture_fn)
	{
		Con_Printf ("event_lightning: no empty info_player_start in this progs\n");
		return NULL;
	}
	ent->v.use = qm_fixture_fn;
	PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "misc/power.wav");
	if (progs == pr_cross_image)
	{
		PR_CrossPrecacheModel ("progs/bolt3.mdl");
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss1/pain.wav");
	}
	return &pr_functions[qm_fixture_fn];
}

/* Quake's Chthon (boss.qc) and Shub-Niggurath (oldone.qc) in the Quake maps
 * mode (#1275).  The maintainer chose Quake's own bosses there, not Hexen
 * II stand-ins, and Quake's progs are not loaded, so the engine plays
 * them, step by step as quake_bosses.h numbers boss.qc's and oldone.qc's
 * frame functions.  The entities keep Quake's classnames.  What their
 * QuakeC "think" names is kept on the entity, so a savegame holds it:
 *   lip        the step to come (QuakeBoss_Step), Quake's .think
 *   pausetime  when it comes, Quake's .nextthink; 0 for never
 *   count      Shub's thrashes, Quake's .cnt
 * and SV_QuakeFixturesFrame runs each step after the frame's physics, as
 * SV_RunThink would have.  Hexen II's own think stays 0, so Hexen II's code
 * (Killed sets Shub's) cannot stop the chain.
 *
 * Their use, touch and th_die are qm_fixture_fn, which the engine answers:
 * through OP_CALL (ED_QuakeFixtureCall) for SUB_UseTargets's use and
 * Killed's th_die, and from the host (ED_QuakeFixtureEntry) for a touch.
 *
 * The models are Quake's files under private names (quakefs.rs
 * FS_QUAKE_MAPS_MODELS), and the sounds Quake's under "quake:" names
 * (FS_QUAKE_MAPS_SOUNDS), so neither can be a Hexen II file. */
#define	QM_BOSS_MDL		"quake/progs/boss.mdl"
#define	QM_LAVABALL_MDL		"quake/progs/lavaball.mdl"
#define	QM_EXPLOSION_SPR	"quake/progs/s_explod.spr"
#define	QM_OLDONE_MDL		"quake/progs/oldone.mdl"
#define	QM_FINALE		"quake_finale"	/* finale_1's timer */
#define	QM_CHAN_WEAPON		1	/* both games' */
#define	QM_CHAN_VOICE		2
#define	QM_CHAN_BODY		4
#define	QM_TE_EXPLOSION		3
#define	QM_TE_LAVASPLASH	10
#define	QM_TE_TELEPORT		11

static const char *const qm_gibs[3] =
{
	"quake/progs/gib1.mdl", "quake/progs/gib2.mdl", "quake/progs/gib3.mdl"
};

static qboolean ED_IsQuakeClass (edict_t *e, const char *name)
{
	return !e->free && !strcmp (PR_GetString (e->v.classname), name);
}

/* A lava ball, or the explosion it became */
static qboolean ED_IsQuakeLavaBall (edict_t *e)
{
	return ED_IsQuakeClass (e, "spike") && e->v.model &&
	       (!strcmp (PR_GetString (e->v.model), QM_LAVABALL_MDL) ||
		!strcmp (PR_GetString (e->v.model), QM_EXPLOSION_SPR));
}

/* An entity the engine plays boss steps for: Quake's own in quake-cross
 * are not. */
static qboolean ED_IsQuakeBossActor (edict_t *e)
{
	return progs != pr_cross_image &&
	       (ED_IsQuakeClass (e, "monster_boss") || ED_IsQuakeClass (e, "monster_oldone") ||
		ED_IsQuakeLavaBall (e));
}

static float *ED_QuakeFloat (edict_t *e, const char *field)
{
	eval_t *v = GetEdictFieldValue (e, field);

	return v ? &v->_float : NULL;
}

/* QuakeC's find (from, classname, name) */
static edict_t *ED_QuakeFindClass (edict_t *from, const char *name)
{
	int	i;

	for (i = from ? NUM_FOR_EDICT (from) + 1 : 1; i < sv.num_edicts; i++)
	{
		edict_t *e = EDICT_NUM (i);

		if (ED_IsQuakeClass (e, name))
			return e;
	}
	return NULL;
}

static void ED_QuakeBroadcastTEnt (int type, const vec3_t org)
{
	int i;

	MSG_WriteByte (&sv.datagram, svc_temp_entity);
	MSG_WriteByte (&sv.datagram, type);
	for (i = 0; i < 3; i++)
		MSG_WriteCoord (&sv.datagram, org[i]);
}

/* QuakeC's vectoangles, truncating as PF_vectoangles does */
static void ED_QuakeVecToAngles (const vec3_t v, vec3_t angles)
{
	float	yaw, pitch, forward;

	if (v[1] == 0 && v[0] == 0)
	{
		yaw = 0;
		pitch = v[2] > 0 ? 90 : 270;
	}
	else
	{
		yaw = (int) (atan2 (v[1], v[0]) * 180 / M_PI);
		if (yaw < 0)
			yaw += 360;
		forward = sqrt (v[0]*v[0] + v[1]*v[1]);
		pitch = (int) (atan2 (v[2], forward) * 180 / M_PI);
		if (pitch < 0)
			pitch += 360;
	}
	angles[0] = pitch;
	angles[1] = yaw;
	angles[2] = 0;
}

/* boss_face: another player now and then, and turn to him */
static void ED_QuakeBossFace (edict_t *self)
{
	edict_t	*enemy = PROG_TO_EDICT (self->v.enemy);
	float	r = PR_QuakeRandom ();	/* QuakeC's || evaluates both sides */
	vec3_t	dir;

	if (enemy->v.health <= 0 || r < 0.02f)
	{
		enemy = ED_QuakeFindClass (enemy == sv.edicts ? NULL : enemy, "player");
		if (!enemy)
			enemy = ED_QuakeFindClass (NULL, "player");
		if (!enemy)
			enemy = sv.edicts;
		self->v.enemy = EDICT_TO_PROG (enemy);
	}
	/* ai_face */
	VectorSubtract (enemy->v.origin, self->v.origin, dir);
	if (dir[1] == 0 && dir[0] == 0)
		self->v.ideal_yaw = 0;
	else
	{
		self->v.ideal_yaw = (int) (atan2 (dir[1], dir[0]) * 180 / M_PI);
		if (self->v.ideal_yaw < 0)
			self->v.ideal_yaw += 360;
	}
	PR_QuakeChangeYaw (self);
}

/* boss_missile: a lava ball at the enemy, led on hard skill */
static void ED_QuakeBossMissile (edict_t *self, float px, float py, float pz)
{
	edict_t	*enemy = PROG_TO_EDICT (self->v.enemy), *ball;
	vec3_t	offang, forward, right, up, org, vec, d;
	float	*next, *state;
	int	i;

	VectorSubtract (enemy->v.origin, self->v.origin, vec);
	ED_QuakeVecToAngles (vec, offang);
	AngleVectors (offang, forward, right, up);
	for (i = 0; i < 3; i++)
		org[i] = self->v.origin[i] + px * forward[i] + py * right[i];
	org[2] += pz;
	if (skill.value > 1)
	{
		float t;

		VectorSubtract (enemy->v.origin, org, vec);
		t = VectorLength (vec) / 300;
		VectorCopy (enemy->v.velocity, vec);
		vec[2] = 0;
		VectorMA (enemy->v.origin, t, vec, d);
	}
	else
		VectorCopy (enemy->v.origin, d);
	VectorSubtract (d, org, vec);
	VectorNormalize (vec);

	/* launch_spike, then boss_missile's own */
	ball = ED_Alloc ();
	ball->v.owner = EDICT_TO_PROG (self);
	ball->v.movetype = MOVETYPE_FLYMISSILE;
	ball->v.solid = SOLID_BBOX;
	ED_QuakeVecToAngles (vec, ball->v.angles);
	ball->v.touch = qm_fixture_fn;
	ball->v.classname = PR_SetEngineString ("spike");
	ball->v.think = qm_sub_remove;
	ball->v.nextthink = *sv_globals.time + 6;
	PR_QuakeSetModel (ball, QM_LAVABALL_MDL);
	PR_QuakeSetSize (ball, vec3_origin, vec3_origin);
	VectorCopy (org, ball->v.origin);
	SV_LinkEdict (ball, false);
	VectorSet (ball->v.avelocity, 200, 100, 300);
	VectorScale (vec, 300, ball->v.velocity);
	if ((next = ED_QuakeFloat (ball, "pausetime")) != NULL)
		*next = 0;
	if ((state = ED_QuakeFloat (ball, "lip")) != NULL)
		*state = 0;
	ED_QuakeSoundOn (self, QM_CHAN_WEAPON, QUAKE_SOUND_PREFIX "boss1/throw.wav");

	/* check for dead enemy */
	if (enemy->v.health <= 0)
		ED_QuakeBossEnter (self, QuakeBoss_Step (QB_IDLE, 0));
}

/* T_MissileTouch: the lava ball's, through Hexen II's T_Damage and
 * T_RadiusDamage, so the classes' armour and health take it. */
static void ED_QuakeLavaBallTouch (edict_t *self, edict_t *other)
{
	edict_t	*owner = PROG_TO_EDICT (self->v.owner);
	float	damg, *next, *state;
	vec3_t	dir;

	if (other == owner)
		return;
	if (SV_PointContents (self->v.origin) == CONTENTS_SKY)
	{
		ED_Free (self);
		return;
	}
	damg = 100 + PR_QuakeRandom () * 20;
	if (other->v.health && qm_t_damage)
	{
		G_INT(OFS_PARM0) = EDICT_TO_PROG (other);
		G_INT(OFS_PARM1) = EDICT_TO_PROG (self);
		G_INT(OFS_PARM2) = EDICT_TO_PROG (owner);
		G_FLOAT(OFS_PARM3) = damg;
		ED_QuakeRun (qm_t_damage, self);
	}
	if (self->free)
		return;
	if (qm_t_radius_damage)
	{
		G_INT(OFS_PARM0) = EDICT_TO_PROG (self);
		G_INT(OFS_PARM1) = EDICT_TO_PROG (owner);
		G_FLOAT(OFS_PARM2) = 120;
		G_INT(OFS_PARM3) = EDICT_TO_PROG (other);
		ED_QuakeRun (qm_t_radius_damage, self);
	}
	if (self->free)
		return;
	VectorCopy (self->v.velocity, dir);
	VectorNormalize (dir);
	VectorMA (self->v.origin, -8, dir, self->v.origin);
	/* Quake's code raised it, so the client plays Quake's r_exp3.wav */
	ED_QuakeBroadcastTEnt (QuakeTEnt_ToWire (QM_TE_EXPLOSION), self->v.origin);

	/* BecomeExplosion */
	self->v.movetype = MOVETYPE_NONE;
	VectorClear (self->v.velocity);
	self->v.touch = 0;
	PR_QuakeSetModel (self, QM_EXPLOSION_SPR);
	self->v.solid = SOLID_NOT;
	SV_LinkEdict (self, false);
	self->v.think = 0;
	self->v.nextthink = 0;
	self->v.frame = 0;	/* s_explode1 */
	if ((next = ED_QuakeFloat (self, "pausetime")) != NULL &&
	    (state = ED_QuakeFloat (self, "lip")) != NULL)
	{
		*state = 1;	/* s_explode2 */
		*next = *sv_globals.time + 0.1f;
		qm_fixtures_pending = true;
	}
	else
		ED_Free (self);
}

/* s_explode2..6, then SUB_Remove */
static void ED_QuakeExplosionStep (edict_t *self, float *state, float *next)
{
	if (*state < 1 || *state > 5)
	{
		ED_Free (self);
		return;
	}
	self->v.frame = *state;
	*state += 1;
	*next = *sv_globals.time + 0.1f;
}

static void ED_QuakeFinale4 (edict_t *self);

/* Enter a step: Quake's frame function, its frame, its next and its body */
static void ED_QuakeBossEnter (edict_t *self, int step)
{
	float	*state = ED_QuakeFloat (self, "lip"), *next = ED_QuakeFloat (self, "pausetime");
	int	seq = QuakeBoss_Seq (step), i = QuakeBoss_Index (step);
	float	*cnt;

	if (!state || !next || !QuakeBoss_Valid (step))
		return;
	self->v.frame = QuakeBoss_Frame (seq, i);
	*state = QuakeBoss_Next (seq, i);
	*next = *sv_globals.time + 0.1f;
	qm_fixtures_pending = true;

	switch (seq)
	{
	case QB_RISE:
		if (i == 0)
			ED_QuakeSoundOn (self, QM_CHAN_WEAPON, QUAKE_SOUND_PREFIX "boss1/out1.wav");
		else if (i == 1)
			ED_QuakeSoundOn (self, QM_CHAN_VOICE, QUAKE_SOUND_PREFIX "boss1/sight1.wav");
		break;
	case QB_IDLE:
		if (i > 0)
			ED_QuakeBossFace (self);
		break;
	case QB_MISSILE:
		if (i == 8)
			ED_QuakeBossMissile (self, 100, 100, 200);
		else if (i == 19)
			ED_QuakeBossMissile (self, 100, -100, 200);
		else
			ED_QuakeBossFace (self);
		break;
	case QB_DEATH:
		if (i == 0)
			ED_QuakeSoundOn (self, QM_CHAN_VOICE, QUAKE_SOUND_PREFIX "boss1/death.wav");
		else if (i == 8)
		{
			ED_QuakeSoundOn (self, QM_CHAN_BODY, QUAKE_SOUND_PREFIX "boss1/out1.wav");
			ED_QuakeBroadcastTEnt (QM_TE_LAVASPLASH, self->v.origin);
		}
		else if (i == 9)
		{
			/* boss_death10: the exit */
			*sv_globals.killed_monsters += 1;
			MSG_WriteByte (&sv.reliable_datagram, svc_killedmonster);
			if (qm_use_targets)
			{
				ddef_t	*activator = ED_FindGlobal ("activator");
				int	oactivator = activator ? G_INT(activator->ofs) : 0;

				ED_QuakeRun (qm_use_targets, self);
				if (activator)
					G_INT(activator->ofs) = oactivator;
			}
			ED_Free (self);
		}
		break;
	case QB_OLD_THRASH:
		if (i < 19)
			PR_QuakeLightStyle (0, qb_thrash_light[i]);
		if (i == 14 && (cnt = ED_QuakeFloat (self, "count")) != NULL)
		{
			*cnt += 1;
			if (*cnt != 3)
				*state = QuakeBoss_Step (QB_OLD_THRASH, 0);
		}
		else if (i == 19)
			ED_QuakeFinale4 (self);
		break;
	}
}

/* boss_awake: Chthon rises when the map uses him */
static void ED_QuakeBossAwake (edict_t *self)
{
	static const vec3_t mins = {-128, -128, -24}, maxs = {128, 128, 256};

	self->v.solid = SOLID_SLIDEBOX;
	self->v.movetype = MOVETYPE_STEP;
	self->v.takedamage = DAMAGE_NO;
	PR_QuakeSetModel (self, QM_BOSS_MDL);
	PR_QuakeSetSize (self, mins, maxs);
	self->v.health = skill.value == 0 ? 1 : 3;
	self->v.enemy = ED_QuakeActivator ();
	ED_QuakeBroadcastTEnt (QM_TE_LAVASPLASH, self->v.origin);
	self->v.yaw_speed = 20;
	ED_QuakeBossEnter (self, QuakeBoss_Step (QB_RISE, 0));
}

/* finale_1: Shub-Niggurath telefragged.  The players go to the
 * intermission spot and the end begins. */
static void ED_QuakeFinale1 (edict_t *self)
{
	edict_t	*pos, *pl, *timer;
	ddef_t	*g;
	eval_t	*mangle;
	float	*next, *state;

	if ((g = ED_FindGlobal ("intermission_exittime")) != NULL)
		G_FLOAT(g->ofs) = *sv_globals.time + 10000000;	/* never allow exit */
	if ((g = ED_FindGlobal ("intermission_running")) != NULL)
		G_FLOAT(g->ofs) = 1;
	/* Quake stops with an error for these; the game is over either way */
	pos = ED_QuakeFindClass (NULL, "info_intermission");
	if (!pos)
		Con_Printf ("finale_1: no info_intermission\n");
	if ((pl = ED_QuakeFindClass (NULL, "misc_teleporttrain")) != NULL)
		ED_Free (pl);
	MSG_WriteByte (&sv.reliable_datagram, svc_finale);
	MSG_WriteString (&sv.reliable_datagram, "");

	for (pl = ED_QuakeFindClass (NULL, "player"); pl; pl = ED_QuakeFindClass (pl, "player"))
	{
		VectorClear (pl->v.view_ofs);
		if (pos && (mangle = GetEdictFieldValue (pos, "mangle")) != NULL)
			VectorCopy (mangle->vector, pl->v.angles);
		pl->v.fixangle = 1;
		pl->v.takedamage = DAMAGE_NO;
		pl->v.solid = SOLID_NOT;
		pl->v.movetype = MOVETYPE_NONE;
		pl->v.modelindex = 0;
		if (pos)
			VectorCopy (pos->v.origin, pl->v.origin);
		SV_LinkEdict (pl, false);
	}

	/* wait for 1 second */
	timer = ED_Alloc ();
	timer->v.classname = PR_SetEngineString (QM_FINALE);
	if ((next = ED_QuakeFloat (timer, "pausetime")) != NULL &&
	    (state = ED_QuakeFloat (timer, "lip")) != NULL)
	{
		*state = 2;	/* finale_2 */
		*next = *sv_globals.time + 1;
		qm_fixtures_pending = true;
	}
}

/* finale_2 and finale_3, the timer's */
static void ED_QuakeFinaleStep (edict_t *self, float *state, float *next)
{
	edict_t	*shub = ED_QuakeFindClass (NULL, "monster_oldone");
	float	*sstate;
	vec3_t	o;

	if (*state == 2 && shub)
	{
		/* start a teleport splash inside shub */
		VectorCopy (shub->v.origin, o);
		o[1] -= 100;
		ED_QuakeBroadcastTEnt (QM_TE_TELEPORT, o);
		ED_QuakeSoundOn (shub, QM_CHAN_VOICE, QUAKE_SOUND_PREFIX "misc/r_tele1.wav");
		*state = 3;	/* finale_3 */
		*next = *sv_globals.time + 2;
		return;
	}
	if (*state == 3 && shub && (sstate = ED_QuakeFloat (shub, "lip")) != NULL)
	{
		/* start shub thrashing wildly: her think, not its time */
		*sstate = QuakeBoss_Step (QB_OLD_THRASH, 0);
		ED_QuakeSoundOn (shub, QM_CHAN_VOICE, QUAKE_SOUND_PREFIX "boss2/death.wav");
		PR_QuakeLightStyle (0, "abcdefghijklmlkjihgfedcb");
	}
	/* Quake's timer lingers with nothing to do */
	ED_Free (self);
}

/* finale_4: throw tons of meat chunks, and the end text */
static void ED_QuakeFinale4 (edict_t *self)
{
	edict_t	*n, *pl;
	vec3_t	oldo;
	float	x, y, z, r;
	int	i;

	ED_QuakeSoundOn (self, QM_CHAN_VOICE, QUAKE_SOUND_PREFIX "boss2/pop2.wav");
	VectorCopy (self->v.origin, oldo);
	for (z = 16; z <= 144; z += 96)
		for (x = -64; x <= 64; x += 32)
			for (y = -64; y <= 64; y += 32)
			{
				/* ThrowGib (..., -999) */
				r = PR_QuakeRandom ();
				n = ED_Alloc ();
				VectorSet (n->v.origin, oldo[0] + x, oldo[1] + y, oldo[2] + z);
				PR_QuakeSetModel (n, qm_gibs[r < 0.3f ? 0 : r < 0.6f ? 1 : 2]);
				PR_QuakeSetSize (n, vec3_origin, vec3_origin);
				/* VelocityForDamage (-999): crandom, crandom, random, times 10 */
				n->v.velocity[0] = 100 * (2 * (PR_QuakeRandom () - 0.5f));
				n->v.velocity[1] = 100 * (2 * (PR_QuakeRandom () - 0.5f));
				n->v.velocity[2] = 200 + 100 * PR_QuakeRandom ();
				VectorScale (n->v.velocity, 10, n->v.velocity);
				n->v.movetype = MOVETYPE_BOUNCE;
				n->v.solid = SOLID_NOT;
				for (i = 0; i < 3; i++)
					n->v.avelocity[i] = PR_QuakeRandom () * 600;
				n->v.think = qm_sub_remove;
				n->v.ltime = *sv_globals.time;
				n->v.nextthink = *sv_globals.time + 10 + PR_QuakeRandom () * 10;
				n->v.frame = 0;
				n->v.flags = 0;
			}
	/* start the end text */
	MSG_WriteByte (&sv.reliable_datagram, svc_finale);
	MSG_WriteString (&sv.reliable_datagram, QB_FINALE_TEXT);

	/* put a player model down: the player's own, a Hexen II class */
	if ((pl = ED_QuakeFindClass (NULL, "player")) != NULL && pl->v.model &&
	    *PR_GetString (pl->v.model))
	{
		n = ED_Alloc ();
		PR_QuakeSetModel (n, PR_GetString (pl->v.model));
		VectorSet (n->v.origin, oldo[0] - 32, oldo[1] - 264, oldo[2]);
		SV_LinkEdict (n, false);
		VectorSet (n->v.angles, 0, 290, 0);
		n->v.frame = 1;
	}

	ED_Free (self);

	/* switch cd track */
	MSG_WriteByte (&sv.reliable_datagram, svc_cdtrack);
	MSG_WriteByte (&sv.reliable_datagram, 3);
	MSG_WriteByte (&sv.reliable_datagram, 3);
	PR_QuakeLightStyle (0, "m");
}

/* Quake's monster_boss and monster_oldone in the Quake maps mode: the
 * empty spawn function, the entity set up as Quake's spawn left it.  NULL
 * in deathmatch, which removes them, as Quake's does. */
static dfunction_t *ED_QuakeBossSpawn (edict_t *ent)
{
	static const vec3_t mins = {-160, -128, -24}, maxs = {160, 128, 256};
	eval_t	*die;
	float	*next, *state;
	int	i;

	if (!qm_fixture_fn)
	{
		Con_Printf ("%s: no empty info_player_start in this progs\n", PR_GetString (ent->v.classname));
		return NULL;
	}
	if (*sv_globals.deathmatch)
		return NULL;
	if (ED_IsQuakeClass (ent, "monster_boss"))
	{
		PR_CrossPrecacheModel (QM_BOSS_MDL);
		PR_CrossPrecacheModel (QM_LAVABALL_MDL);
		PR_CrossPrecacheModel (QM_EXPLOSION_SPR);
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss1/out1.wav");
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss1/sight1.wav");
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss1/throw.wav");
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss1/pain.wav");
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss1/death.wav");
		/* boss_awake, when the map uses him */
		ent->v.use = qm_fixture_fn;
	}
	else
	{
		PR_CrossPrecacheModel (QM_OLDONE_MDL);
		for (i = 0; i < 3; i++)
			PR_CrossPrecacheModel (qm_gibs[i]);
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss2/death.wav");
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "boss2/pop2.wav");
		PR_CrossPrecacheSound (QUAKE_SOUND_PREFIX "misc/r_tele1.wav");
		ent->v.solid = SOLID_SLIDEBOX;
		ent->v.movetype = MOVETYPE_STEP;
		PR_QuakeSetModel (ent, QM_OLDONE_MDL);
		PR_QuakeSetSize (ent, mins, maxs);
		ent->v.health = 40000;	/* kill by telefrag */
		ent->v.takedamage = DAMAGE_YES;
		/* Hexen II's Killed calls it: finale_1 */
		if ((die = GetEdictFieldValue (ent, "th_die")) != NULL)
			die->function = qm_fixture_fn;
		if ((next = ED_QuakeFloat (ent, "pausetime")) != NULL &&
		    (state = ED_QuakeFloat (ent, "lip")) != NULL)
		{
			*state = QuakeBoss_Step (QB_OLD_IDLE, 0);
			*next = *sv_globals.time + 0.1f;
		}
	}
	*sv_globals.total_monsters += 1;
	return &pr_functions[qm_fixture_fn];
}

/* The engine's answer for an entity whose use, touch or th_die is
 * qm_fixture_fn; false for any other.  entry: called from the host (a
 * touch, or sv_entfire), not by the bytecode's OP_CALL. */
static qboolean ED_QuakeFixtureAnswer (edict_t *self, qboolean entry)
{
	eval_t *die;

	if (ED_IsQuakeLightning (self) && self->v.use == qm_fixture_fn)
	{
		if (!entry)
			ED_QuakeLightningUse (self);
		return !entry;
	}
	if (!ED_IsQuakeBossActor (self))
		return false;
	if (ED_IsQuakeLavaBall (self))
	{
		if (!entry || self->v.touch != qm_fixture_fn)
			return false;
		ED_QuakeLavaBallTouch (self, PROG_TO_EDICT (*sv_globals.other));
		return true;
	}
	if (ED_IsQuakeClass (self, "monster_boss"))
	{
		if (self->v.use != qm_fixture_fn)
			return false;
		ED_QuakeBossAwake (self);
		return true;
	}
	/* Shub-Niggurath */
	die = GetEdictFieldValue (self, "th_die");
	if (!die || die->function != qm_fixture_fn)
		return false;
	die->function = 0;	/* once */
	ED_QuakeFinale1 (self);
	return true;
}

/* pr_exec.c, at PR_ExecuteProgram: a call from the host, not the bytecode.
 * True: the engine has answered it, so the empty function is not run. */
qboolean ED_QuakeFixtureEntry (int fnum)
{
	int	s;

	if (fnum != qm_fixture_fn || !qm_fixture_fn || !sv_globals.self || !sv_globals.other)
		return false;	/* CSQC's VM has no sv_globals */
	/* ED_LoadFromFile runs it as the spawn function (ED_QuakeBossSpawn) */
	if (sv.state != ss_active)
		return false;
	s = *sv_globals.self;
	if (s <= 0 || s >= sv.num_edicts * pr_edict_size)
		return false;
	return ED_QuakeFixtureAnswer (PROG_TO_EDICT (s), true);
}

/* After the frame's physics: each bolt and boss step whose think time has
 * come, as SV_RunThink would have run lightning_fire or the step in the
 * same frame. */
void SV_QuakeFixturesFrame (void)
{
	int		i;
	qboolean	left = false;

	int		oself, oother;

	if (!qm_fixtures_pending || !qm_fixture_calls || !sv.active)
		return;
	oself = *sv_globals.self;
	oother = *sv_globals.other;
	for (i = 1; i < sv.num_edicts; i++)
	{
		edict_t	*e = EDICT_NUM (i);
		float	*next, *state, t;

		if ((!ED_IsQuakeLightning (e) && !ED_IsQuakeBossActor (e) &&
		     !ED_IsQuakeClass (e, QM_FINALE)) ||
		    (next = ED_QuakeFloat (e, "pausetime")) == NULL || *next <= 0)
			continue;
		if (*next <= sv.time)
		{
			t = *next;
			*sv_globals.time = t;
			*sv_globals.self = EDICT_TO_PROG (e);
			*sv_globals.other = EDICT_TO_PROG (sv.edicts);
			if (ED_IsQuakeLightning (e))
				ED_QuakeLightningFire (e, t);
			else if ((state = ED_QuakeFloat (e, "lip")) == NULL)
				*next = 0;
			else if (ED_IsQuakeClass (e, QM_FINALE))
				ED_QuakeFinaleStep (e, state, next);
			else if (ED_IsQuakeLavaBall (e))
				ED_QuakeExplosionStep (e, state, next);
			else if (!QuakeBoss_Valid ((int)*state))
				*next = 0;
			else
				ED_QuakeBossEnter (e, (int)*state);
		}
		if (!e->free && *next > 0)
			left = true;
	}
	*sv_globals.self = oself;
	*sv_globals.other = oother;
	qm_fixtures_pending = left;
}

/* pr_exec.c, at every call the bytecode makes while qm_fixture_calls.
 * True: skip the call, a builtin Hexen II makes where Quake does not. */
qboolean ED_QuakeFixtureCall (int fnum)
{
	edict_t		*self;
	eval_t		*v;
	int		s;
	const char	*sample;

	if (fnum != qm_door_fire && fnum != qm_train_wait && fnum != qm_multi_trigger &&
	    fnum != qm_centerprint && fnum != qm_sprint && fnum != qm_get_puzzle &&
	    fnum != qm_sound && fnum != qm_fixture_fn)
		return false;
	/* CSQC's VM runs through OP_CALL too, with sv_globals zeroed and
	 * function numbers of its own that can match these (#1282); and no
	 * hook is wanted while the map's spawn functions run. */
	if (!sv_globals.self || sv.state != ss_active)
		return false;
	s = *sv_globals.self;
	if (s <= 0 || s >= sv.num_edicts * pr_edict_size)
		return false;
	self = PROG_TO_EDICT (s);
	if (fnum == qm_fixture_fn)
	{
		/* SUB_UseTargets's self.use (), or Killed's self.th_die ().
		 * The calls the answer makes write the parameters and return
		 * value the bytecode's own call is about to read. */
		float parms[RESERVED_OFS - OFS_RETURN];

		memcpy (parms, &pr_globals[OFS_RETURN], sizeof(parms));
		ED_QuakeFixtureAnswer (self, false);
		memcpy (&pr_globals[OFS_RETURN], parms, sizeof(parms));
	}
	else if (fnum == qm_sound)
		return ED_QuakeMessageBeep (self);
	else if (fnum == qm_sprint || fnum == qm_get_puzzle)
	{
		/* Quake's sigil_touch centerprints "You got the rune!" and
		 * says nothing else; Hexen II's puzzle_touch sprints the
		 * piece's name, then calls GetPuzzle once it is taken.  The
		 * sprints go out empty (#1247). */
		int o = G_INT(OFS_PARM1);

		if (!ED_QuakeSigil (self))
			return false;
		if (fnum == qm_sprint)
			G_INT(OFS_PARM1) = PR_SetEngineString ("");
		else if (o > 0 && o < sv.num_edicts * pr_edict_size)
			ED_QuakeCenterPrint (self, PROG_TO_EDICT (o), "You got the rune!");
	}
	else if (fnum == qm_centerprint)
	{
		/* Quake's door_touch sounds noise3 as it names the missing
		 * key; Hexen II's prints its no_puzzle_msg in silence. */
		string_t text;

		v = GetEdictFieldValue (self, "no_puzzle_msg");
		if (v && v->_float && PR_QuakeMapString ((int)v->_float, &text) &&
		    G_INT(OFS_PARM1) == text && (sample = ED_QuakeTrySound ()) != NULL)
			ED_QuakeSound (self, sample);
	}
	else if (fnum == qm_door_fire)
	{
		/* Quake's door_fire: "play use key sound" */
		if (ED_QuakeKeyDoor (self) && (sample = ED_QuakeKeySound ()) != NULL)
			ED_QuakeSound (self, sample);
	}
	else if (fnum == qm_train_wait)
	{
		/* Quake's train_wait sounds the stop for any wait but 0;
		 * Hexen II's stops in silence at -1. */
		eval_t *decap = GetEdictFieldValue (self, "decap");

		v = GetEdictFieldValue (self, "wait");
		if (v && v->_float == -1 && (!decap || decap->_float != 2) &&
		    ED_HasString (self, "noise"))
			ED_QuakeSound (self, PR_GetString (GetEdictFieldValue (self, "noise")->string));
	}
	else
	{
		int n = NUM_FOR_EDICT (self);

		if (n < qm_fired_count)
		{
			qm_fired[n] = *sv_globals.time;
			qm_fired_pending = true;
		}
		/* Quake's trigger_skill_touch */
		if (!strcmp (PR_GetString (self->v.classname), "trigger_setskill") &&
		    ED_HasString (self, "netname"))
			Cvar_Set ("skill", PR_GetString (self->v.netname));
	}
	return false;
}

/*
==============================================================================

ENTITY TRACE (GitHub #1195)

tools/crossover_trace runs one Quake map under Quake's own progs and under
the crossover modes, then diffs what every map entity did.  sv_enttrace
names a file under the userdir; each server frame appends the map entities
whose state changed, the uses, the sounds and the player's inventory.
sv_entfire sets an entity off the way a player would, so every mode gets
the same stimulus.  The line format is in tools/crossover_trace/README.md.

An entity is keyed by the map, never by edict number: "*n" for a brush
entity (its model in the map), "@i" for the i-th entity of the entity lump.
Both name the same entity under every progs.  Set sv_enttrace before the
map loads to key point entities: the keys are taken as they spawn.

==============================================================================
*/

static cvar_t	sv_enttrace = {"sv_enttrace", "", CVAR_NONE};
qboolean	sv_enttrace_on;

typedef struct
{
	float	v[15];	/* origin, angles, velocity, absmin, absmax */
	int	solid, movetype, modelindex, model;
	int	key;	/* > 0 brush model n, < 0 lump index -(i + 1), 0 none */
} enttrace_state_t;

static FILE		*enttrace_fp;
static char		enttrace_file[MAX_OSPATH];
static enttrace_state_t	*enttrace_last;	/* per edict */
static int		*enttrace_key;	/* per edict, as enttrace_state_t.key */
static int		enttrace_count;
static char		enttrace_map[MAX_QPATH];
static double		enttrace_time;
static dprograms_t	*enttrace_progs;
/* Stage 3 (monsters): a monster's health, per edict, and the map's counts */
static float		*enttrace_health;
static qboolean		*enttrace_hseen;
static qboolean		*enttrace_dead;		/* Killed ran on it */
static float		enttrace_counts[4];
static int		enttrace_damage[2];	/* T_Damage: Hexen II's, Quake's */
static int		enttrace_killed[2];	/* Killed, the same */

/* The player's inventory, whichever game's: the fields this progs has. */
static const char *const enttrace_inv_names[] =
{
	"health", "armorvalue", "armortype", "items", "weapon",
	"ammo_shells", "ammo_nails", "ammo_rockets", "ammo_cells",
	"bluemana", "greenmana", "max_mana", "level", "experience",
	"armor_amulet", "armor_bracer", "armor_breastplate", "armor_helmet",
	"cnt_torch", "cnt_h_boost", "cnt_sh_boost", "cnt_mana_boost",
	"cnt_teleport", "cnt_tome", "cnt_summon", "cnt_invisibility",
	"cnt_glyph", "cnt_haste", "cnt_blast", "cnt_polymorph", "cnt_flight",
	"cnt_cubeofforce", "cnt_invincibility",
	"rings", "ring_water", "ring_flight", "ring_turning", "ring_regeneration",
	"puzzle_inv1", "puzzle_inv2", "puzzle_inv3", "puzzle_inv4",
	"puzzle_inv5", "puzzle_inv6", "puzzle_inv7", "puzzle_inv8"
};
#define ENTTRACE_INV	(int)(sizeof(enttrace_inv_names) / sizeof(enttrace_inv_names[0]))
static ddef_t	*enttrace_inv_def[ENTTRACE_INV];
static float	enttrace_inv_last[ENTTRACE_INV];
/* Quake's runes are bits of this global, not of the player. */
static ddef_t	*enttrace_sflags_def;
static float	enttrace_sflags_last;

static void SV_EntTraceClose (void)
{
	if (enttrace_fp)
		fclose (enttrace_fp);
	enttrace_fp = NULL;
	enttrace_file[0] = 0;
	enttrace_map[0] = 0;
	sv_enttrace_on = false;
}

static void SV_EntTraceAlloc (void)
{
	if (enttrace_last && enttrace_count >= sv_max_edicts)
		return;
	free (enttrace_last);
	free (enttrace_key);
	free (enttrace_health);
	free (enttrace_hseen);
	free (enttrace_dead);
	enttrace_count = sv_max_edicts;
	enttrace_last = (enttrace_state_t *) calloc (enttrace_count, sizeof(*enttrace_last));
	enttrace_key = (int *) calloc (enttrace_count, sizeof(*enttrace_key));
	enttrace_health = (float *) calloc (enttrace_count, sizeof(*enttrace_health));
	enttrace_hseen = (qboolean *) calloc (enttrace_count, sizeof(*enttrace_hseen));
	enttrace_dead = (qboolean *) calloc (enttrace_count, sizeof(*enttrace_dead));
	if (!enttrace_last || !enttrace_key || !enttrace_health || !enttrace_hseen || !enttrace_dead)
		Sys_Error ("%s: out of memory", __thisfunc__);
	enttrace_map[0] = 0;
}

/* ED_LoadFromFile, before the first entity. */
static void SV_EntTraceLoading (void)
{
	if (!sv_enttrace.string[0])
		return;
	SV_EntTraceAlloc ();
	memset (enttrace_key, 0, enttrace_count * sizeof(*enttrace_key));
}

/* ED_LoadFromFile, after a map entity's spawn function kept it. */
static void SV_EntTraceSpawned (edict_t *ent, int index, int brush)
{
	int n = NUM_FOR_EDICT (ent);

	if (enttrace_key && n > 0 && n < enttrace_count && !ent->free)
		enttrace_key[n] = brush > 0 ? brush : -(index + 1);
}

void SV_EntTraceFreed (edict_t *ent)
{
	int n = NUM_FOR_EDICT (ent);

	if (enttrace_key && n > 0 && n < enttrace_count)
	{
		enttrace_key[n] = 0;
		enttrace_hseen[n] = false;
		enttrace_dead[n] = false;
	}
}

static int SV_EntTraceBrush (edict_t *ent)
{
	const char *model;

	if (ent->free || !ent->v.model)
		return 0;
	model = PR_GetString (ent->v.model);
	return model[0] == '*' ? atoi (model + 1) : 0;
}

/* The map's name for an entity; without keys (sv_enttrace was set after
 * the map loaded) a brush entity is still found by its model. */
static int SV_EntTraceKeyOf (edict_t *ent)
{
	int n = NUM_FOR_EDICT (ent);

	if (ent->free)
		return 0;
	if (enttrace_key && n > 0 && n < enttrace_count && enttrace_key[n])
		return enttrace_key[n];
	return ent->v.modelindex ? SV_EntTraceBrush (ent) : 0;
}

static const char *SV_EntTraceName (edict_t *ent)
{
	static char	buf[4][32];
	static int	which;
	char		*s = buf[which++ & 3];
	int		n = NUM_FOR_EDICT (ent), key;

	if (n == 0)
		return "world";
	if (n <= svs.maxclients)
		return n == 1 ? "player" : (q_snprintf (s, 32, "player%d", n), s);
	key = SV_EntTraceKeyOf (ent);
	if (key > 0)
		q_snprintf (s, 32, "*%d", key);
	else if (key < 0)
		q_snprintf (s, 32, "@%d", -key - 1);
	else
		q_snprintf (s, 32, "#%d", n);	/* spawned at run time: no map name */
	return s;
}

static void SV_EntTraceKeyString (int key, char *s, size_t size)
{
	if (key > 0)
		q_snprintf (s, size, "*%d", key);
	else
		q_snprintf (s, size, "@%d", -key - 1);
}

static qboolean SV_EntTraceActive (void)
{
	return sv_enttrace_on && enttrace_fp && sv.active && progs == enttrace_progs;
}

/* pr_exec.c, at every call the bytecode makes: a call to the use function
 * of the entity in self is a use, and other is what set it off. */
void SV_EntTraceCall (int fnum)
{
	edict_t	*self, *other;
	int	s, o, limit = sv.num_edicts * pr_edict_size;

	/* CSQC's calls come through OP_CALL too, with sv_globals zeroed:
	 * SV_EntTraceActive turns them away (another progs), so read
	 * after it (#1282). */
	if (!SV_EntTraceActive () || !sv_globals.self || !sv_globals.other)
		return;
	s = *sv_globals.self;
	o = *sv_globals.other;
	if (fnum && (fnum == enttrace_damage[0] || fnum == enttrace_damage[1]))
	{
		/* T_Damage (targ, inflictor, attacker, damage), its parameters
		 * already in place: what it asks for, not what it takes */
		int t = G_INT(OFS_PARM0), a = G_INT(OFS_PARM2);

		if (t > 0 && t < limit && a >= 0 && a < limit)
			fprintf (enttrace_fp, "D\t%s\t%s\t%.9g\n", SV_EntTraceName (PROG_TO_EDICT (t)),
				 SV_EntTraceName (PROG_TO_EDICT (a)), G_FLOAT(OFS_PARM3));
	}
	else if (fnum && (fnum == enttrace_killed[0] || fnum == enttrace_killed[1]))
	{
		/* Killed (targ, attacker): a death, which the health may not
		 * show, since Hexen II's corpse and head get health again */
		int t = G_INT(OFS_PARM0), a = G_INT(OFS_PARM1);

		if (t > 0 && t < limit && a >= 0 && a < limit)
		{
			fprintf (enttrace_fp, "K\t%s\t%s\n", SV_EntTraceName (PROG_TO_EDICT (t)),
				 SV_EntTraceName (PROG_TO_EDICT (a)));
			if (t / pr_edict_size < enttrace_count)
				enttrace_dead[t / pr_edict_size] = true;
		}
	}
	if (s <= 0 || s >= limit || o < 0 || o >= limit)
		return;
	self = PROG_TO_EDICT (s);
	if (self->free || self->v.use != fnum)
		return;
	other = PROG_TO_EDICT (o);
	fprintf (enttrace_fp, "U\t%s\t%s\n", SV_EntTraceName (self), SV_EntTraceName (other));
}

/* PF_sound: the sample as played, after PR_SoundToPlay. */
/* SV_StartSound, and an S record only for what it sent.  It drops a
 * sound it has no precache for, or no room in the datagram for, without
 * a word to the caller: traced before the call, a sound that never
 * played looked like one that did (#1247). */
void SV_EntTraceStartSound (edict_t *ent, int channel, const char *sample,
			    int volume, float attenuation)
{
	int	before = sv.datagram.cursize;

	SV_StartSound (ent, channel, sample, volume, attenuation);
	if (sv.datagram.cursize == before || !SV_EntTraceActive ())
		return;
	/* and whose code played it: a map entity that makes the player
	 * beep is compared by that entity (#1255) */
	fprintf (enttrace_fp, "S\t%s\t%d\t%s\t%s\n", SV_EntTraceName (ent), channel, sample,
		 SV_EntTraceName (PROG_TO_EDICT (*sv_globals.self)));
}

/* PF_centerprint: what self printed to the player, one line, with its
 * line breaks as \n (Hexen II's '@' is one too). */
void SV_EntTraceCenterprint (edict_t *ent, const char *text)
{
	char	line[1024];
	size_t	i = 0;

	if (!SV_EntTraceActive ())
		return;
	for ( ; *text && i < sizeof(line) - 2; text++)
	{
		if (*text == '\n' || *text == '@')
		{
			line[i++] = '\\';
			line[i++] = 'n';
		}
		else
			line[i++] = (*text == '\t' || *text == '\r') ? ' ' : *text;
	}
	line[i] = 0;
	fprintf (enttrace_fp, "C\t%s\t%s\n", SV_EntTraceName (ent), line);
}

static void SV_EntTraceInventory (qboolean all)
{
	edict_t	*player;
	char	line[4096];	/* ~50 fields, each well under 64 */
	size_t	len = 0;
	int	i;

	if (svs.maxclients < 1 || !svs.clients[0].active)
		return;
	player = svs.clients[0].edict;
	line[0] = 0;
	for (i = 0; i < ENTTRACE_INV; i++)
	{
		ddef_t	*def = enttrace_inv_def[i];
		eval_t	*val;
		float	f;

		if (!def)
			continue;
		val = (eval_t *)((float *)&player->v + def->ofs);
		/* puzzle_inv* are strings: a held piece is "1" */
		f = (def->type & ~DEF_SAVEGLOBAL) == ev_string ?
			(val->string && *PR_GetString (val->string)) : val->_float;
		if (!all && f == enttrace_inv_last[i])
			continue;
		enttrace_inv_last[i] = f;
		len += q_snprintf (line + len, sizeof(line) - len, "\t%s=%.9g", enttrace_inv_names[i], f);
		if (len >= sizeof(line))
			break;
	}
	if (enttrace_sflags_def && len < sizeof(line))
	{
		float f = G_FLOAT (enttrace_sflags_def->ofs);

		if (all || f != enttrace_sflags_last)
			q_snprintf (line + len, sizeof(line) - len, "\tserverflags=%.9g", f);
		enttrace_sflags_last = f;
	}
	if (line[0])
		fprintf (enttrace_fp, "P%s\n", line);
}

/* Stage 3: H for a map monster's health as it changes, G for the map's
 * monster and secret counts. */
static void SV_EntTraceMonsters (void)
{
	float	counts[4];
	char	key[32];
	int	i, k;

	for (i = svs.maxclients + 1; i < sv.num_edicts && i < enttrace_count; i++)
	{
		edict_t	*ent = EDICT_NUM (i);

		/* once a monster, followed to the end: a dead Hexen II monster
		 * turns into its head, which keeps the health it died with */
		if (ent->free || !(k = SV_EntTraceKeyOf (ent)) ||
		    (!enttrace_hseen[i] && !((int)ent->v.flags & FL_MONSTER) &&
		     strncmp (PR_GetString (ent->v.classname), "monster_", 8)))
			continue;
		if (enttrace_hseen[i] && enttrace_health[i] == ent->v.health)
			continue;
		enttrace_hseen[i] = true;
		enttrace_health[i] = ent->v.health;
		SV_EntTraceKeyString (k, key, sizeof(key));
		fprintf (enttrace_fp, "H\t%s\t%.9g\n", key, ent->v.health);
	}
	counts[0] = *sv_globals.total_monsters;
	counts[1] = *sv_globals.killed_monsters;
	counts[2] = *sv_globals.total_secrets;
	counts[3] = *sv_globals.found_secrets;
	if (memcmp (counts, enttrace_counts, sizeof(counts)))
	{
		memcpy (enttrace_counts, counts, sizeof(counts));
		fprintf (enttrace_fp, "G\t%g\t%g\t%g\t%g\n", counts[0], counts[1], counts[2], counts[3]);
	}
}

void SV_EntTrace (void)
{
	enttrace_state_t	now, *last;
	edict_t	*ent;
	char	key[32];
	int	i, j, k;

	if (!sv_enttrace.string[0])
	{
		SV_EntTraceClose ();
		return;
	}
	if (!sv.active)
		return;
	if (!enttrace_fp || strcmp (enttrace_file, sv_enttrace.string))
	{
		char path[MAX_OSPATH];

		SV_EntTraceClose ();
		if (strstr (sv_enttrace.string, "..") ||
		    q_snprintf (path, sizeof(path), "%s/%s", host_parms->userdir,
				sv_enttrace.string) >= (int)sizeof(path) ||
		    !(enttrace_fp = Sys_fopen (path, "w")))
		{
			Con_Printf ("sv_enttrace: cannot write %s\n", sv_enttrace.string);
			Cvar_Set ("sv_enttrace", "");
			return;
		}
		q_strlcpy (enttrace_file, sv_enttrace.string, sizeof(enttrace_file));
		fprintf (enttrace_fp, "# enttrace 2\n");
	}
	SV_EntTraceAlloc ();
	if (strcmp (enttrace_map, sv.name) || sv.time < enttrace_time)
	{
		q_strlcpy (enttrace_map, sv.name, sizeof(enttrace_map));
		memset (enttrace_last, 0, enttrace_count * sizeof(*enttrace_last));
		for (i = 0; i < ENTTRACE_INV; i++)
		{
			ddef_t *def = ED_FindField (enttrace_inv_names[i]);
			int type = def ? def->type & ~DEF_SAVEGLOBAL : ev_void;

			enttrace_inv_def[i] = (type == ev_float || type == ev_string) ? def : NULL;
			enttrace_inv_last[i] = 0;
		}
		enttrace_sflags_def = ED_FindGlobal ("serverflags");
		enttrace_sflags_last = 0;
		enttrace_progs = progs;
		memset (enttrace_hseen, 0, enttrace_count * sizeof(*enttrace_hseen));
		memset (enttrace_dead, 0, enttrace_count * sizeof(*enttrace_dead));
		enttrace_counts[0] = enttrace_counts[1] = enttrace_counts[2] = enttrace_counts[3] = -1;
		enttrace_damage[0] = enttrace_damage[1] = 0;
		enttrace_killed[0] = enttrace_killed[1] = 0;
		for (i = 1, j = 0, k = 0; i < progs->numfunctions; i++)
		{
			const char *name = PR_GetString (pr_functions[i].s_name);

			if (j < 2 && !strcmp (name, "T_Damage"))
				enttrace_damage[j++] = i;
			else if (k < 2 && !strcmp (name, "Killed"))
				enttrace_killed[k++] = i;
		}
		fprintf (enttrace_fp, "M\t%s\t%u\t%d\n", sv.name, (unsigned)pr_crc,
			 (int)FS_QuakeMode ());
		fprintf (enttrace_fp, "T\t%.4f\n", sv.time);
		SV_EntTraceInventory (true);
	}
	else
		fprintf (enttrace_fp, "T\t%.4f\n", sv.time);
	enttrace_time = sv.time;
	sv_enttrace_on = true;

	for (i = 1; i < sv.num_edicts && i < enttrace_count; i++)
	{
		ent = EDICT_NUM (i);
		last = &enttrace_last[i];
		memset (&now, 0, sizeof(now));
		now.key = i <= svs.maxclients ? 0 : SV_EntTraceKeyOf (ent);
		if (!now.key)
		{
			if (last->key)
			{
				SV_EntTraceKeyString (last->key, key, sizeof(key));
				fprintf (enttrace_fp, "R\t%s\n", key);
			}
			last->key = 0;
			continue;
		}
		for (j = 0; j < 3; j++)
		{
			now.v[j] = ent->v.origin[j];
			now.v[3 + j] = ent->v.angles[j];
			now.v[6 + j] = ent->v.velocity[j];
			now.v[9 + j] = ent->v.absmin[j];
			now.v[12 + j] = ent->v.absmax[j];
		}
		now.solid = (int)ent->v.solid;
		now.movetype = (int)ent->v.movetype;
		now.modelindex = (int)ent->v.modelindex;
		now.model = now.modelindex ? ent->v.model : 0;
		if (!memcmp (&now, last, sizeof(now)))
			continue;
		if (last->key && last->key != now.key)
		{
			SV_EntTraceKeyString (last->key, key, sizeof(key));
			fprintf (enttrace_fp, "R\t%s\n", key);
		}
		*last = now;
		SV_EntTraceKeyString (now.key, key, sizeof(key));
		fprintf (enttrace_fp, "E\t%s\t%s\t%s\t%.2f %.2f %.2f\t%.2f %.2f %.2f\t%.2f %.2f %.2f\t%d\t%d\t%s\t%.2f %.2f %.2f\t%.2f %.2f %.2f\n",
			 key, PR_GetString (ent->v.classname), PR_GetString (ent->v.targetname),
			 now.v[0], now.v[1], now.v[2], now.v[3], now.v[4], now.v[5],
			 now.v[6], now.v[7], now.v[8], now.solid, now.movetype,
			 now.model ? PR_GetString (now.model) : "",
			 now.v[9], now.v[10], now.v[11], now.v[12], now.v[13], now.v[14]);
	}
	SV_EntTraceInventory (false);
	SV_EntTraceMonsters ();
	fflush (enttrace_fp);
}

/* sv_entfire <*n|@i|edict> <use|touch|trigger|die>: run the entity's use,
 * touch or th_die function, or the touch of the trigger it spawned (a
 * door's field, a plat's inside trigger), with the player as other and
 * activator.  sv_entfire <entity> damage <n>: the gamecode's T_Damage of
 * n, from the world, so that no class or powerup scales it; nothing for
 * one already dead (stage 3, the monsters). */
static void SV_EntFire_f (void)
{
	edict_t		*ent = NULL, *player, *e;
	const char	*what, *how;
	ddef_t		*activator;
	func_t		fn;
	int		i, want = 0;

	if (Cmd_Argc () != 3 && (Cmd_Argc () != 4 || strcmp (Cmd_Argv (2), "damage")))
	{
		Con_Printf ("usage: sv_entfire <*model|@index|edict> <use|touch|trigger|die>\n"
			    "       sv_entfire <*model|@index|edict> damage <amount>\n");
		return;
	}
	if (!sv.active || svs.maxclients < 1 || !svs.clients[0].active)
		return;
	what = Cmd_Argv (1);
	how = Cmd_Argv (2);
	if (what[0] == '*')
		want = atoi (what + 1);
	else if (what[0] == '@')
		want = -(atoi (what + 1) + 1);
	for (i = 1; i < sv.num_edicts; i++)
	{
		e = EDICT_NUM (i);
		if (e->free)
			continue;
		if (want ? (SV_EntTraceKeyOf (e) == want ||
			    (want > 0 && SV_EntTraceBrush (e) == want)) :
			   i == atoi (what))
		{
			ent = e;
			break;
		}
	}
	if (!ent)
	{
		Con_Printf ("sv_entfire: no entity %s\n", what);
		return;
	}
	player = svs.clients[0].edict;
	if (!strcmp (how, "trigger"))
	{
		for (i = 1, e = NULL; i < sv.num_edicts; i++)
		{
			e = EDICT_NUM (i);
			if (!e->free && e != ent && e->v.solid == SOLID_TRIGGER && e->v.touch &&
			    (e->v.owner == EDICT_TO_PROG (ent) || e->v.enemy == EDICT_TO_PROG (ent)))
				break;
		}
		if (i == sv.num_edicts)
		{
			Con_Printf ("sv_entfire: %s has no trigger\n", what);
			return;
		}
		ent = e;
		fn = ent->v.touch;
	}
	else if (!strcmp (how, "touch"))
		fn = ent->v.touch;
	else if (!strcmp (how, "use"))
		fn = ent->v.use;
	else if (!strcmp (how, "damage"))
	{
		dfunction_t *damage = ED_FindFunction ("T_Damage");

		/* a Hexen II corpse or head has health again; hit it and its
		 * Killed counts the monster twice */
		if (Cmd_Argc () != 4 || !damage || ent->v.health <= 0 ||
		    (enttrace_dead && NUM_FOR_EDICT (ent) < enttrace_count && enttrace_dead[NUM_FOR_EDICT (ent)]))
			return;
		if (enttrace_fp)
			fprintf (enttrace_fp, "F\t%.4f\t%s\tdamage\n", sv.time, what);
		*sv_globals.time = sv.time;
		*sv_globals.self = EDICT_TO_PROG (sv.edicts);
		*sv_globals.other = EDICT_TO_PROG (sv.edicts);
		G_INT(OFS_PARM0) = EDICT_TO_PROG (ent);
		G_INT(OFS_PARM1) = EDICT_TO_PROG (sv.edicts);
		G_INT(OFS_PARM2) = EDICT_TO_PROG (sv.edicts);
		G_FLOAT(OFS_PARM3) = atof (Cmd_Argv (3));
		/* engine-made, so the trace's D record is written here */
		if (sv_enttrace_on)
			SV_EntTraceCall (damage - pr_functions);
		PR_ExecuteProgram (damage - pr_functions, "sv_entfire");
		return;
	}
	else if (!strcmp (how, "die"))
	{
		/* th_die is gamecode's own field in both games: a shot that kills. */
		eval_t *die = GetEdictFieldValue (ent, "th_die");
		fn = die ? die->function : 0;
	}
	else
	{
		Con_Printf ("sv_entfire: %s is not use, touch, trigger or die\n", how);
		return;
	}
	if (!fn)
	{
		Con_Printf ("sv_entfire: %s has no %s\n", what, how);
		return;
	}
	if (enttrace_fp)
		fprintf (enttrace_fp, "F\t%.4f\t%s\t%s\n", sv.time, what, how);
	*sv_globals.time = sv.time;
	*sv_globals.self = EDICT_TO_PROG (ent);
	*sv_globals.other = EDICT_TO_PROG (player);
	if ((activator = ED_FindGlobal ("activator")) != NULL)
		G_INT(activator->ofs) = EDICT_TO_PROG (player);
	PR_ExecuteProgram (fn, "sv_entfire");
}

/* sv_entempty: the player down to 1 health and nothing else in the
 * inventory, so the next pickup is never refused for being full and what
 * it gives is all its own.  Fields this progs lacks are skipped. */
static void SV_EntEmpty_f (void)
{
	edict_t	*player;
	ddef_t	*def;
	int	i;

	if (!sv.active || svs.maxclients < 1 || !svs.clients[0].active || *sv_globals.deathmatch)
		return;
	player = svs.clients[0].edict;
	for (i = 0; i < ENTTRACE_INV; i++)
	{
		const char *name = enttrace_inv_names[i];

		/* the class's own limits and level, and the weapon in hand */
		if (!strcmp (name, "max_mana") || !strcmp (name, "level") ||
		    !strcmp (name, "experience") || !strcmp (name, "weapon"))
			continue;
		if (!(def = ED_FindField (name)))
			continue;
		if ((def->type & ~DEF_SAVEGLOBAL) == ev_string)
			((eval_t *)((float *)&player->v + def->ofs))->string = 0;
		else if ((def->type & ~DEF_SAVEGLOBAL) == ev_float)
			((eval_t *)((float *)&player->v + def->ofs))->_float = !strcmp (name, "health");
	}
}

static const qm_spawn_t *ED_QuakeRow (const qm_spawn_t *row, const char *name, int flags)
{
	for ( ; row->quake; row++)
		if (!strcmp (row->quake, name) && (flags & row->when) == row->when)
			return row;
	return NULL;
}

/* Rename the entity by its row.  False removes it quietly.  If the
 * gamecode defines none of the row's functions, the Quake name stays and
 * "No spawn function" reports it. */
static qboolean ED_ApplyQuakeRow (edict_t *ent, const qm_spawn_t *row)
{
	int i, flags;

	for (i = 0; i < 3 && row->h2[i]; i++)
	{
		if (!row->h2[i][0])	/* QM_REMOVE */
			return false;
		if (ED_FindFunction (row->h2[i]))
			break;
	}
	/* Nothing this gamecode defines: keep the Quake name, so the
	 * "No spawn function" line says which entity went missing. */
	if (i == 3 || !row->h2[i])
		return true;
	ent->v.classname = PR_SetEngineString (row->h2[i]);
	flags = (int)ent->v.spawnflags;
	ent->v.spawnflags = (flags & ~255) | (flags & row->keep) | row->add;
	if (row->place == QM_FEET)
		ent->v.origin[2] -= 24;
	else if (row->place == QM_CORNER)
	{
		ent->v.origin[0] += 16;
		ent->v.origin[1] += 16;
	}
	if (row->puzzle)
	{
		ED_CrossPuzzle (ent, "puzzle_id", row->puzzle);
		ent->v.netname = PR_SetEngineString (row->netname);
	}
	return true;
}

static void ED_SetFloat (edict_t *ent, const char *field, float value)
{
	eval_t *v = GetEdictFieldValue (ent, field);
	if (v)
		v->_float = value;
}

/* The start map's episode halls.  Quake opens them when it is the
 * registered game: cvar("registered"), which FS_QuakeRegistered answers. */
static void ED_QuakeOnlyRegistered (edict_t *ent)
{
	eval_t *kill;

	if (FS_QuakeRegistered ())
	{
		ent->v.classname = PR_SetEngineString ("trigger_once");
		ent->v.message = 0;
		return;
	}
	/* Hexen II's trigger_multiple under its own name, so that
	 * ED_QuakeFixtureCall can beep the toucher as Quake's does. */
	ent->v.classname = PR_SetEngineString ("trigger_onlyregistered");
	kill = GetEdictFieldValue (ent, "killtarget");
	ent->v.target = 0;
	if (kill)
		kill->string = 0;
	PR_CrossPrecacheSound (ED_QuakeTalkSound ());
	ED_SetFloat (ent, "wait", 2);
}

/* Quake's door_touch names the missing key by the world's look
 * (doors.qc); Hexen II's prints the door's no_puzzle_msg.  Hexen II's
 * door_fire clears it, so it is said only until the door opens. */
static void ED_QuakeKeyMessage (edict_t *ent, int flags)
{
	static const char *const kind[3] = { "key", "runekey", "keycard" };
	eval_t	*msg = GetEdictFieldValue (ent, "no_puzzle_msg");
	char	text[64];

	if (!msg || !(flags & (8 | 16)) || qm_worldtype < 0 || qm_worldtype > 2)
		return;
	q_snprintf (text, sizeof(text), "You need the %s %s",
		    (flags & 16) ? "silver" : "gold", kind[qm_worldtype]);
	msg->_float = ED_QuakeMapString (text);
	/* ED_QuakeFixtureCall plays them. */
	PR_CrossPrecacheSound (ED_QuakeKeySound ());
	PR_CrossPrecacheSound (ED_QuakeTrySound ());
}

/* Both crossover modes run Hexen II's movers on Quake's map: rebuild
 * spawnflags 1..128 from qm_mover_flags, and undo what else Hexen II
 * reads that Quake never did (GitHub #1193). */
static void ED_QuakeMover (edict_t *ent, const char *name)
{
	int flags = (int)ent->v.spawnflags, h2 = 0, i;
	qboolean listed = false;

	for (i = 0; qm_mover_flags[i].classname; i++)
	{
		if (strcmp (name, qm_mover_flags[i].classname))
			continue;
		listed = true;
		if (!qm_mover_flags[i].quake || (flags & qm_mover_flags[i].quake))
			h2 |= qm_mover_flags[i].h2;
	}
	if (listed)
		ent->v.spawnflags = (flags & ~255) | h2;
	/* Quake's trains ignore a path_corner's angle; Hexen II's turn by it. */
	if (!strcmp (name, "path_corner"))
		VectorClear (ent->v.angles);
	if (!strcmp (name, "func_button") && ent->v.health > 0)
		ent->v.spawnflags = (int)ent->v.spawnflags | QM_BUTTON_FIREONLY;
	if (!strcmp (name, "func_door"))
	{
		ED_CrossDoor (ent, flags);
		ED_QuakeKeyMessage (ent, flags);
	}
}

/* Mode 3: everything Hexen II's gamecode needs renamed, moved or set.
 * False removes the entity. */
static qboolean ED_TranslateQuakeMap (edict_t *ent, const char *name)
{
	const qm_spawn_t *row;
	int flags = (int)ent->v.spawnflags;
	int i;

	for (i = 0; qm_sounds[i].classname; i++)
		if (!strcmp (name, qm_sounds[i].classname))
		{
			if (ed_qkeys.sounds >= 0 && ed_qkeys.sounds < QM_SOUNDS &&
			    qm_sounds[i].soundtype[ed_qkeys.sounds] >= 0)
				ent->v.soundtype = qm_sounds[i].soundtype[ed_qkeys.sounds];
			break;
		}
	for (i = 0; qm_ambient[i].quake; i++)
		if (!strcmp (name, qm_ambient[i].quake))
			ent->v.soundtype = qm_ambient[i].soundtype;

	if (ent == sv.edicts)
	{
		/* SV_GetLevelname falls back to netname. */
		if (ed_qkeys.message[0])
			ent->v.netname = ED_NewString (ed_qkeys.message);
		return true;
	}
	/* The mission pack's trigger_setskill reads the skill from "noise". */
	if (!strcmp (name, "trigger_setskill"))
		ent->v.noise = ED_NewString (ed_qkeys.message);
	else if (ed_qkeys.message[0])
		ent->v.message = ED_QuakeMapString (ed_qkeys.message);

	if (!strcmp (name, "func_door"))
		return true;	/* its key message: ED_QuakeKeyMessage */
	if (!strcmp (name, "trigger_onlyregistered"))
	{
		ED_QuakeOnlyRegistered (ent);
		return true;
	}
	if (!strcmp (name, "trigger_secret"))
		return true;	/* ED_CrossSecret, at spawn */
	/* Quake's own (ED_QuakeBossSpawn, #1275) */
	if (!strcmp (name, "monster_boss") || !strcmp (name, "monster_oldone"))
		return true;

	if ((row = ED_QuakeRow (qm_monsters, name, flags)) != NULL ||
	    (row = ED_QuakeRow (qm_items, name, flags)) != NULL ||
	    (row = ED_QuakeRow (qm_world, name, flags)) != NULL)
		return ED_ApplyQuakeRow (ent, row);

	/* Quake places these origins 24 units above the feet. */
	if (!strncmp (name, "info_player_", 12) ||
	    !strcmp (name, "info_teleport_destination"))
		ent->v.origin[2] -= 24;
	return true;
}

/* Only the maps-only PAK mounted by -quakemaps has path_id zero.  False
 * removes the entity. */
static qboolean ED_TranslateQuakeSpawn (edict_t *ent)
{
	const char *name = PR_GetString(ent->v.classname);
	int flags = (int)ent->v.spawnflags;

	/* Quake's skill and deathmatch bits occupy Hexen II's class bits. */
	ent->v.spawnflags = (flags & 255) | ((flags & 0xf00) << 4);
	if (progs->crc == 5927)
	{
		if (ent == sv.edicts)
		{
			/* SV_GetLevelname falls back to netname. Quake stores a
			 * string in .message, not a Hexen II strings.txt index. */
			eval_t *title = GetEdictFieldValue (ent, "message");
			if (title)
				ent->v.netname = title->string;
		}
		return true;
	}
	if (progs == pr_cross_image)
	{
		const qm_spawn_t *row;

		/* Quake's text, where Hexen II's message is a strings.txt
		 * number (#1239): the level name, and what a trigger or door
		 * prints, as the Quake maps mode does. */
		if (ent == sv.edicts)
		{
			if (ed_qkeys.message[0])
				ent->v.netname = ED_NewString (ed_qkeys.message);
			return true;
		}
		ent->v.message = ed_qkeys.message[0] ? ED_QuakeMapString (ed_qkeys.message) : 0;
		ED_QuakeMover (ent, name);
		/* Hexen II has no start-map gates: the Quake maps mode's rows. */
		if ((!strcmp (name, "func_bossgate") || !strcmp (name, "func_episodegate")) &&
		    (row = ED_QuakeRow (qm_world, name, flags)) != NULL)
			return ED_ApplyQuakeRow (ent, row);
		if ((row = ED_QuakeRow (qm_items, name, flags)) != NULL)
			return ED_ApplyQuakeRow (ent, row);
		/* Hexen II has neither (#1231).  A setskill is Hexen II's
		 * trigger_multiple that ED_QuakeFixtureCall answers; the
		 * registered gate is the Quake maps mode's. */
		if (!strcmp (name, "trigger_setskill"))
		{
			ent->v.netname = ED_NewString (ed_qkeys.message);
			ent->v.message = 0;
			return true;
		}
		if (!strcmp (name, "trigger_onlyregistered"))
		{
			ED_QuakeOnlyRegistered (ent);
			if (!FS_QuakeRegistered () && ed_qkeys.message[0])
				ent->v.message = ED_QuakeMapString (ed_qkeys.message);
			else
				ent->v.message = 0;
			return true;
		}
		if (!strncmp (name, "info_player_", 12))
			ent->v.origin[2] -= 24;
		return true;
	}
	if (ed_qkeys.active)
	{
		/* After: the door's key message reads Quake's key bits. */
		if (!ED_TranslateQuakeMap (ent, name))
			return false;
		ED_QuakeMover (ent, name);
		return true;
	}
	/* Hexen II gamecode on a Quake map outside the Quake maps mode (a
	 * Quake map loaded in mode 2): only what it always had. */
	if (!strcmp (name, "monster_army"))
		ent->v.classname = PR_SetEngineString ("monster_archer");
	else if (!strcmp (name, "monster_dog"))
		ent->v.classname = PR_SetEngineString ("monster_spider_red_small");
	else if (strncmp (name, "info_player_", 12))
		return true;
	/* Quake places the origin 24 units above the feet. */
	ent->v.origin[2] -= 24;
	return true;
}

/* After each spawn function.  Hexen II's door_touch also answers
 * monsters and writes the door's owner; until LinkDoors runs a tick
 * later that owner is the world, and a Quake monster waiting against a
 * door touches it first.  Unlinked is how Quake's DOOR_DONT_LINK leaves
 * a door: its own owner. */
static void ED_QuakeMapSpawned (edict_t *ent, const char *spawnname)
{
	if (!ent->v.owner && !strcmp (spawnname, "func_door"))
		ent->v.owner = EDICT_TO_PROG (ent);
}

/* After the last spawn function: what needs the whole map. */
static void ED_QuakeMapLoaded (void)
{
	if (!ed_qkeys.active)
		return;
	ed_qkeys.active = false;
	if (qm_teleport_touch)
		ED_QuakeTeleportGates ();	/* closed before the settling frames */
}

/* Before the first entity of any map. */
static void ED_QuakeMapLoading (void)
{
	dfunction_t *touch;

	qm_numstrings = 0;
	qm_string_base = host_string_count;
	qm_teleport_touch = 0;
	memset (&ed_qkeys, 0, sizeof(ed_qkeys));
	if (!ED_QuakeMapMode ())
		return;
	ed_qkeys.active = true;
	if ((touch = ED_FindFunction ("teleport_touch")) != NULL)
		qm_teleport_touch = touch - pr_functions;
}
#endif

/* Only the listen server has a selected single-player class. The Quake
 * player has no Hexen II class, so every class's placements are his. */
static int ED_SinglePlayerExclusions (void)
{
#ifndef SERVERONLY
	if (progs != pr_qplayer_image)
	{
		switch (cl_playerclass.integer)
		{
		case CLASS_PALADIN: return SPAWNFLAG_NOT_PALADIN;
		case CLASS_CLERIC: return SPAWNFLAG_NOT_CLERIC;
		case CLASS_DEMON:
		case CLASS_NECROMANCER: return SPAWNFLAG_NOT_NECROMANCER;
		case CLASS_THEIF: return SPAWNFLAG_NOT_THEIF;
		}
	}
#endif
	return 0;
}

/*
================
ED_LoadFromFile

The entities are directly placed in the array, rather than allocated with
ED_Alloc, because otherwise an error loading the map would have entity
number references out of order.

Creates a server's entity / program execution context by
parsing textual entity definitions out of an ent file.

Used for both fresh maps and savegame loads.  A fresh map would also need
to call ED_CallSpawnFunctions () to let the objects initialize themselves.
================
*/
#ifdef VM_CALLBACKS
int ED_TryLoadFromFile (const char *data)
#else
void ED_LoadFromFile (const char *data)
#endif
{
	dfunction_t	*func;
	const char	*spawnname;
	edict_t		*ent = NULL;
	int		inhibit = 0;
#ifndef H2W
	int		mapindex = -1, brush;	/* the entity's map name, for sv_enttrace */
#endif
	#ifndef SERVERONLY
	int		start_amount = current_loading_size;
	const char	*orig = data;
	#endif

	*sv_globals.time = sv.time;
#ifndef H2W
	ED_QuakeMapLoading ();
	ED_QuakeFixturesLoading ();
	SV_EntTraceLoading ();
#endif

	// parse ents
	while (1)
	{
		// parse the opening brace
		data = COM_Parse (data);
		if (!data)
			break;

		#ifndef SERVERONLY
		if (entity_file_size)
		{
			current_loading_size = start_amount + ((data - orig) * 80 / entity_file_size);
			D_ShowLoadingSize();
		}
		#endif

		if (com_token[0] != '{')
			Host_Error ("%s: found %s when expecting {", __thisfunc__, com_token);

		if (!ent)
			ent = EDICT_NUM(0);
		else
			ent = ED_Alloc ();
		data = ED_ParseEdict (data, ent);
#ifndef H2W
		mapindex++;
		brush = SV_EntTraceBrush (ent);
		if (sv.worldmodel->path_id == 0 && ent->v.classname &&
		    !ED_TranslateQuakeSpawn (ent))
		{
			ED_Free (ent);
			continue;
		}
#endif

#if 0
		//jfm fuckup test
		//remove for final release
		if (ent->v.spawnflags > 1 && !strcmp("worldspawn", PR_GetString(ent->v.classname)))
		{
			Host_Error ("invalid SpawnFlags on World!!!\n");
		}
#endif

#if !defined(H2W)	/* map_checks is a Hexen II feature; HexenWorld has no sv.mapchecks */
		/* map_checks census.  Deliberately BEFORE the inhibit filters
		 * below: the checklist reports what the mapper put in the .bsp,
		 * and every filter under this comment is a reason an entity is
		 * absent from THIS session -- skill, class, coop, deathmatch.
		 * Counting after them would tell a mapper their coop spawns are
		 * missing because they happen to be playing single player.
		 *
		 * Ironwail's block from ED_LoadFromFile, with the classnames
		 * checked against Hexen II gamecode.  uhexen2-a5nn.40 */
		if (sv.mapchecks.active && ent->v.classname)
		{
			const char	*classname = PR_GetString (ent->v.classname);
			int		skillflags = (int)ent->v.spawnflags &
					(SPAWNFLAG_NOT_EASY|SPAWNFLAG_NOT_MEDIUM|SPAWNFLAG_NOT_HARD);

			if (!(skillflags & SPAWNFLAG_NOT_EASY))
				sv.mapchecks.skill_ents[0]++;
			if (!(skillflags & SPAWNFLAG_NOT_MEDIUM))
				sv.mapchecks.skill_ents[1]++;
			if (!(skillflags & SPAWNFLAG_NOT_HARD))
				sv.mapchecks.skill_ents[2]++;

			if (strcmp (classname, "trigger_changelevel") == 0)
			{
				ddef_t	*mapfield = ED_FindField ("map");

				sv.mapchecks.trigger_changelevel++;
				/* "map" is not an entvars_t field -- it is declared
				 * by the progs (entity.hc: `.string map;`), so it has
				 * to be looked up rather than read off ent->v. */
				if (mapfield && (mapfield->type & ~DEF_SAVEGLOBAL) == ev_string)
				{
					eval_t		*val = (eval_t *)((char *)&ent->v + mapfield->ofs * 4);
					const char	*map = PR_GetString (val->string);

					while (*map == ' ' || *map == '\t')
						map++;
					if (*map)
					{
						q_strlcpy (sv.mapchecks.changelevel, map,
							sizeof(sv.mapchecks.changelevel));
						/* Hexen II's changelevel_touch reads the
						 * startspot off "target", not off a key
						 * named "startspot" -- that is a QC global,
						 * not a field.  It is optional: with none,
						 * the destination spawns the player at the
						 * info_player_start carrying spawnflag 1. */
						q_strlcpy (sv.mapchecks.changespot,
							PR_GetString (ent->v.target),
							sizeof(sv.mapchecks.changespot));
						sv.mapchecks.valid_changelevel++;
					}
				}
			}
			else if (ED_IsSkillSelector (ent))
				sv.mapchecks.skill_triggers++;
			else if (strcmp (classname, "info_intermission") == 0)
				sv.mapchecks.intermission++;
			else if (strcmp (classname, "info_player_coop") == 0)
				sv.mapchecks.coop_spawns++;
			else if (strcmp (classname, "info_player_deathmatch") == 0)
				sv.mapchecks.dm_spawns++;
			else if (strcmp (classname, "info_player_start") == 0)
				sv.mapchecks.sp_spawns++;
		}
#endif	/* !H2W */

		// remove things from different skill levels or deathmatch
		if (deathmatch.integer)
		{
			if (((int)ent->v.spawnflags & SPAWNFLAG_NOT_DEATHMATCH))
			{
				ED_Free (ent);
				inhibit++;
				continue;
			}
		}
		else if (coop.integer)
		{
			if (((int)ent->v.spawnflags & SPAWNFLAG_NOT_COOP))
			{
				ED_Free (ent);
				inhibit++;
				continue;
			}
		}
		else
		{ // Gotta be single player
			if ((int)ent->v.spawnflags & (SPAWNFLAG_NOT_SINGLE | ED_SinglePlayerExclusions ()))
			{
				ED_Free (ent);
				inhibit++;
				continue;
			}
		}

		if ((SV_CURSKILL == 0 && ((int)ent->v.spawnflags & SPAWNFLAG_NOT_EASY)) ||
		    (SV_CURSKILL == 1 && ((int)ent->v.spawnflags & SPAWNFLAG_NOT_MEDIUM)) ||
		    (SV_CURSKILL >= 2 && ((int)ent->v.spawnflags & SPAWNFLAG_NOT_HARD)) ) {
			ED_Free (ent);
			inhibit++;
			continue;
		}

//
// immediately call spawn function
//
		if (!ent->v.classname)
		{
			Con_Printf ("No classname for:\n");
			ED_Print (ent);
			ED_Free (ent);
			continue;
		}

	// look for the spawn function
		func = ED_FindFunction ( PR_GetString(ent->v.classname) );
#ifndef H2W
		func = ED_QuakePlayerSpawn (ent, func);
		/* Do not expose the appended Quake player or world functions
		 * as map spawn entry points. */
		if (progs == pr_cross_image && func && func - pr_functions >= pr_cross_first &&
		    !ED_IsCrossSpawn (PR_GetString(ent->v.classname)))
			func = NULL;
		if ((progs == pr_cross_image || ed_qkeys.active) && !func &&
		    !strcmp (PR_GetString(ent->v.classname), "trigger_secret"))
			func = ED_CrossSecret (ent);
		/* H2's teleporter ignores Quake's rule that a targeted one works
		 * only for 0.2 seconds after it fires, which keeps monsters in
		 * their closets until a trigger releases them. */
		if (progs == pr_cross_image &&
		    !strcmp (PR_GetString(ent->v.classname), "trigger_teleport"))
			func = ED_FindCrossFunction ("trigger_teleport");
		/* Quake's start map: a Hexen II trigger, with the skill
		 * ED_QuakeFixtureCall sets when it fires (#1231). */
		if (progs == pr_cross_image && qm_fixture_calls &&
		    !strcmp (PR_GetString(ent->v.classname), "trigger_setskill"))
			func = ED_FindFunction ("trigger_multiple");
		/* The unregistered gate, in both crossover modes. */
		if (qm_fixture_calls &&
		    !strcmp (PR_GetString(ent->v.classname), "trigger_onlyregistered"))
			func = ED_FindFunction ("trigger_multiple");
		/* Chthon's electrodes, in both (ED_QuakeLightningUse). */
		if (qm_fixture_calls &&
		    !strcmp (PR_GetString(ent->v.classname), "event_lightning"))
			func = ED_QuakeLightning (ent);
		/* Quake's own bosses in the Quake maps mode (#1275) */
		if (qm_fixture_calls && progs != pr_cross_image &&
		    (!strcmp (PR_GetString(ent->v.classname), "monster_boss") ||
		     !strcmp (PR_GetString(ent->v.classname), "monster_oldone")))
		{
			func = ED_QuakeBossSpawn (ent);
			if (!func && *sv_globals.deathmatch)
			{
				ED_Free (ent);
				continue;
			}
		}
#endif

		if (!func)
		{
			/* A static trigger_fog is read from the BSP by the client.
			 * Still let mods with their own spawn function run it. */
			if (strcmp (PR_GetString (ent->v.classname), "trigger_fog") ||
			    !ent->v.model || PR_GetString (ent->v.model)[0] != '*')
			{
				Con_Printf ("No spawn function for:\n");
				ED_Print (ent);
			}
			ED_Free (ent);
			continue;
		}

		spawnname = PR_GetString (ent->v.classname);
		*sv_globals.self = EDICT_TO_PROG(ent);
#ifdef VM_CALLBACKS
		/* The spawn caller owns recovery. Never postprocess this entity
		 * or flush the partial HW signon after a cancelled program. */
		if (PR_TryExecuteProgram (func - pr_functions, spawnname))
			return 1;
#else
		PR_ExecuteProgram (func - pr_functions, spawnname);
#endif
#ifndef H2W
		if (progs == pr_qplayer_image && ent == sv.edicts)
			ED_QuakePlayerWorld ();
		if (progs == pr_cross_image && ent == sv.edicts)
			PR_CrossPrecache ();
		SV_EntTraceSpawned (ent, mapindex, brush);
		if (ed_qkeys.active && !ent->free)
			ED_QuakeMapSpawned (ent, spawnname);
		/* Hexen II movers rename themselves, so match the map's name. */
		if (progs == pr_cross_image && func - pr_functions < pr_cross_first && !ent->free)
			ED_CrossSounds (ent, spawnname);
		if (progs == pr_cross_image && func - pr_functions >= pr_cross_first && !ent->free &&
		    !strncmp (PR_GetString(ent->v.classname), "monster_", 8))
		{
			eval_t *kind = GetEdictFieldValue (ent, "thingtype");
			eval_t *rank = GetEdictFieldValue (ent, "monsterclass");
			if (kind)
				kind->_float = 4; /* THINGTYPE_FLESH */
			if (rank)
				rank->_float = 1; /* CLASS_GRUNT */
			ent->v.flags2 = (int)ent->v.flags2 | 8; /* FL_ALIVE */
			ent->v.experience_value = ent->v.health;
		}
#else
		SV_FlushSignon();
#endif
	}

#ifndef H2W
	ED_QuakeMapLoaded ();
#endif
	Con_DPrintf ("%i entities inhibited\n", inhibit);
#ifdef VM_CALLBACKS
	return 0;
#endif
}


/*
===============
PR_GetProgFilename

return the correct progs filename based on map name
by parsing maplist.txt
===============
*/
static const char *PR_GetProgFilename (void)
{
#if !USE_MULTIPLE_PROGS
	return def_progname;
#else
static const char maplist_name[] = "maplist.txt";
/* original format:
 * line #1 : <number of lines excluding this one>
 * line #2+: <map name><one space><prog filename>
 */
	static char	finalprogname[MAX_QPATH];
	unsigned int	id0, id1;
	fshandle_t	FH;

	FH.length = FS_OpenFileHandle (maplist_name, &FH, &id1);
	if (FH.length < 0)
		return def_progname;
	/* Portals ships an empty maplist. Without that loose file, do not
	 * let data1's list select progs2.dat over the bundled expansion VM. */
	else if ((FS_FileExists(def_progname, &id0) && id1 < id0) ||
		 (id1 == 1U && (gameflags & GAME_PORTALS) &&
		  !q_strcasecmp(fs_gamedir_nopath, "portals") &&
		  PR_GamecodeIsUpdated() && !COM_CheckParm("-vanillaprogs")))
	{
		Con_DPrintf("ignored %s from a gamedir with lower priority\n", maplist_name);
		goto _fail;
	}
	else
	{
		char	build[256], *test;
		int	entries;


		if (!FS_fgets(build, sizeof(build), &FH))
			goto _fail;
		entries = atoi(build);
		if (entries <= 0)
			goto _fail;

		while (--entries >= 0)
		{
			if (!(test = FS_fgets (build, sizeof(build), &FH)))
				goto _fail; /* unexpected EOF */
			while (*test)
			{
				if (*test == '\r' || *test == '\n')
				{
					*test = '\0';
					break;
				}
				if (*test == '\t')
					*test = ' ';
				++test;
			}
			while (--test > &build[0])
			{
				if (*test == ' ')
					*test = '\0';
				else
					break;
			}
			if (!(test = strchr(build, ' ')))
				continue;
			*test = 0;
			if (q_strcasecmp(build, sv.name) == 0)
			{
				FS_fclose (&FH);
				while (*(++test) == ' ')
					;
				q_strlcpy(finalprogname, test, sizeof(finalprogname));
				return finalprogname;
			}
		}
	}
_fail:
	FS_fclose (&FH);
	return def_progname;
#endif	/* end of USE_MULTIPLE_PROGS */
}

static void set_address (sv_def_t *def, void *address)
{
	switch (def->type) {
		case ev_void:
		case ev_bad:
			break;
		case ev_float:
		case ev_vector:
			*(float **)def->field = (float *) address;
			break;
		case ev_string:
		case ev_entity:
		case ev_field:
		case ev_function:
		case ev_pointer:
			*(int **)def->field = (int *) address;
			break;
	}
}

/*
===============
PR_ConvertV6Defs, PR_ConvertV6Stmts -- Pa3PyX

Convert ddef_v6_t and dstatement_v6_t arrays into _v7 format
with byte swapping.  See PR_ExecuteProgram() for more info.
===============
*/
static ddef_v7_t *PR_ConvertV6Defs (ddef_v6_t *v6defs, int numdefs)
{
#ifdef PR_EXEC_LIVE
	ddef_v7_t *v7defs = Hunk_AllocName(sizeof(*v7defs) * numdefs, "prog7defs");
	VM_DecodeDefs (v6defs, v7defs, numdefs);
#else
	int		i;
	ddef_v7_t	*v7defs, *v7ptr;
	ddef_v6_t	*v6ptr;

	v7defs = (ddef_v7_t *) Hunk_AllocName(sizeof(ddef_v7_t) * numdefs, "prog7defs");
	for (i = 0, v6ptr = v6defs, v7ptr = v7defs; i < numdefs; i++, v6ptr++, v7ptr++)
	{
		v7ptr->type = LittleShort(v6ptr->type);
		v7ptr->ofs = (unsigned short)LittleShort(v6ptr->ofs);
		v7ptr->s_name = LittleLong(v6ptr->s_name);
	}

#endif
	return v7defs;
}

static dstatement_v7_t *PR_ConvertV6Stmts (dstatement_v6_t *v6stmts, int numstmts)
{
#ifdef PR_EXEC_LIVE
	dstatement_v7_t *v7stmts = Hunk_AllocName(sizeof(*v7stmts) * numstmts, "prog7stmt");
	VM_DecodeStatements (v6stmts, v7stmts, numstmts);
#else
	int		i;
	dstatement_v7_t	*v7stmts, *v7ptr;
	dstatement_v6_t	*v6ptr;

	v7stmts = (dstatement_v7_t *) Hunk_AllocName(sizeof(dstatement_v7_t) * numstmts, "prog7stmt");
	for (i = 0, v6ptr = v6stmts, v7ptr = v7stmts; i < numstmts; i++, v6ptr++, v7ptr++)
	{
		v7ptr->op = LittleShort(v6ptr->op);
		v7ptr->a = (unsigned short)LittleShort(v6ptr->a);
		v7ptr->b = (unsigned short)LittleShort(v6ptr->b);
		v7ptr->c = (unsigned short)LittleShort(v6ptr->c);
	}

#endif
	return v7stmts;
}

/* Bundled gamecode: a drop-in engine brings its own progs.dat, so a player who
 * unzips a release gets our fixes without hand-copying anything into data1/.
 *
 * The whole feature is a narrow substitution of one filename inside
 * PR_LoadProgs(), never a searchpath entry: a searchpath entry is a standing
 * offer to shadow *any* file that ever lands in the bundle directory, and one
 * given a fresh path_id would additionally make PR_GetProgFilename() discard
 * data1's maplist.txt, killing progs2.dat on ten maps with no report outside
 * `developer 1'.  Design, findings and the verification matrix are in
 * docs/BUNDLED_GAMECODE.md.
 *
 * H2W shares the bundle directory but not the substitution: HexenWorld's
 * gamecode never shipped retail, so there is no Raven copy for ours to
 * supersede, and the player's gamedir copy simply wins.  hwsv reaches the
 * bundle only when the gamedir has no hwprogs.dat at all -- see
 * PR_LoadBundledHWProgs (#37).
 */

/*
===============
PR_FindBundleDir

Directory holding the gamecode shipped beside the engine, or NULL if none is
present.  Three layers, mirroring SF_FindSoundFont()'s: the portable/zip layout
first, then the FHS/Nix one, then a compile-time override for packagers.

Resolved through Sys_GetExeDir() and never through basedir: basedir is the
working directory the game was launched *from*, which for a desktop launcher or
a Steam shortcut is routinely not the install directory.  Sys_GetExeDir()
returns NULL where the platform cannot answer, which simply means the next
layer is tried.

Not cached: the answer is cheap, and recomputing it removes a whole class of
staleness bug for free.
===============
*/
static const char *PR_FindBundleDir (void)
{
	static char	dir[MAX_OSPATH];
	const char	*exedir;

	exedir = Sys_GetExeDir();
	if (exedir)
	{
		/* 1. <exedir>/gamecode/ -- portable/zip layout.  Already the
		 *    shipped path on Windows, whose release zip is flat. */
		q_snprintf (dir, sizeof(dir), "%s/gamecode", exedir);
		if (Sys_FileType(dir) == FS_ENT_DIRECTORY)
			return dir;

		/* 2. <exedir>/../share/hexenwail/ -- FHS/Nix layout, where the
		 *    binary sits in <platform>/bin/. */
		q_snprintf (dir, sizeof(dir), "%s/../share/hexenwail", exedir);
		if (Sys_FileType(dir) == FS_ENT_DIRECTORY)
			return dir;
	}

#ifdef BUNDLED_GAMECODE_DIR
	/* 3. compile-time path, for distribution packagers who put the data
	 *    somewhere neither of the above finds. */
	q_strlcpy (dir, BUNDLED_GAMECODE_DIR, sizeof(dir));
	if (Sys_FileType(dir) == FS_ENT_DIRECTORY)
		return dir;
#endif

	return NULL;
}

/* Public face of PR_FindBundleDir, for callers outside this file. */
const char *PR_BundleDir (void)
{
	return PR_FindBundleDir ();
}

#if !defined(H2W)

/*
===============
PR_BundledProgsPath

Decides whether the progs about to be loaded should come from the bundle
instead of the player's game directory, and if so writes its absolute path to
`out'.

Recomputed on every call.  PR_LoadProgs() runs per map spawn and the gamedir
can change at runtime through Host_Game_f (the Mods menu), so anything derived
from com_argv stops describing reality the moment the player switches -- in
both directions: launched into a mod and switched back to Hexen II, a
command-line gate would refuse to substitute forever; launched bare and
switched into a mod, it would substitute inside the mod.

Two independent conditions establish that the bundle MAY substitute, ANDed
because each alone has a reachable hole:

  - path_id answers "is this the base game's file?".  Alone it is not enough:
    a pure map pack that ships no gamecode of its own resolves progs.dat from
    portals (which -game pulls onto the path by itself) or from data1, i.e. at
    an id we ship a bundle for -- and substituting there would change the
    gamecode underneath a mod.

  - fs_gamedir_nopath answers "is the base game the game the player is in?".
    Alone it is not enough either: launch -portals against an install whose
    portals/ has no progs.dat and nopath reads "portals" while the file that
    actually resolves is data1's, so the portals bundle would be swapped in for
    a data1 file.

Both holes are reachable from the shipped Mods menu.  Do not reduce the AND.

A third condition then decides that it MUST NOT, giving the ordering

	user directory  >  bundle  >  install directory

The two losers are not symmetric, which is what makes this decidable at all.
The install's data1/PROGS.DAT is Raven's file and superseding it IS the
feature -- every retail tree has one, so ranking it above the bundle would
make the bundle dead code.  But nothing creates ~/.hexen2/data1/progs.dat:
not retail, not any installer.  A file there is a deliberate act, and it is
the only statement of intent the engine gets, so it wins.  Windows has no
user directory, so there the ordering is just bundle > install directory.

Only once all of that has said the bundle substitutes does the variant
(GAMECODE_JSHEXEN2) come in, and only to pick WHICH bundled file: the
variant's variants/<dir>/<gamedir>/<progname> if it ships one, else state 1's
flat <gamedir>/<progname>.  It is an addition to the path and never a change
to whether substitution happens, so none of the conditions above learns
about it.  The fallback is for gamedirs a variant does not cover --
jsHexen2-progs ships portals/ only, so the vanilla campaign gets it through
-portals and data1 gets our own gamecode -- and it falls back to Updated,
not to the install's file: a player who chose a bug-fix tree asked for fixes
over retail behaviour (GitHub #163).  Said out loud, because the menu row
cannot say it (see PR_GamecodeVariantAvailable), and the startup
"Gamecode:" line then names the file that really loaded.

When `out' is a variant image, `fallback' gets state 1's flat file for the
same gamedir and progname (empty if the bundle has none), so PR_LoadProgs can
take it if the variant image turns out to be unreadable or damaged.  That
failure, too, falls back to our gamecode before it falls back to the
install's.  Otherwise `fallback' is empty.
===============
*/
static void PR_NoteVariantFallback (int v, const char *gamedir, const char *progname);

static qboolean PR_BundledProgsPath (const char *progname, char *out, size_t outsz,
				     char *fallback, size_t fallbacksz)
{
	unsigned int	path_id, portals_id;
	const char	*bundle;
	const char	*gamedir;
	int		v;

	fallback[0] = '\0';

	/* Hard off switch, still command line only: it exists so a packager or a
	 * bug report can take the engine's gamecode out of the picture entirely,
	 * and it outranks the player's menu choice below. */
	if (COM_CheckParm("-vanillaprogs"))
		return false;

	/* The player's choice, latched at new-game time so a campaign cannot
	 * change gamecode between its own levels.  See sv_gamecode.  False for
	 * BOTH of the other two states: neither GAMECODE_INSTALL nor
	 * GAMECODE_PAKONLY wants the bundle, they differ only in which of the
	 * install's own copies they take, and that choice is made in
	 * PR_LoadProgs where the load actually happens. */
	if (!PR_GamecodeIsUpdated())
		return false;

	/* Our gamecode is built from the 1.11 tree.  The demo, the OEM release
	 * and mix'n'match installs are different versions of the game, so decline
	 * them wholesale.  Fingerprinted once in FS_Init; cannot change. */
	if (!(gameflags & GAME_REGISTERED))
		return false;

	if (!(bundle = PR_FindBundleDir()))
		return false;			/* nothing shipped, or not extracted */

	/* Condition 1 -- is this the BASE GAME's file?  Ask the filesystem where
	 * progname actually resolves rather than assuming; that is what makes
	 * this robust against searchpath arrangements nobody has thought of. */
	if (!FS_FileExists(progname, &path_id))
	{
		/* Supply only the programs missing from the active campaign.
		 * The gamedir and user override gates below still apply. */
		if ((gameflags & GAME_PORTALS) && !q_strcasecmp(fs_gamedir_nopath, "portals") &&
		    !q_strcasecmp(progname, "progs.dat"))
			path_id = FS_GetPortalsPathID();
		else if (!q_strcasecmp(progname, "progs.dat") || !q_strcasecmp(progname, "progs2.dat"))
			path_id = 1U;
		else
			return false;
	}

	portals_id = FS_GetPortalsPathID();
	if (path_id == 1U)			/* data1 is assigned 1U first */
		gamedir = "data1";
	else if (portals_id && path_id == portals_id)
		gamedir = "portals";
	else
		return false;			/* a mod owns this file */

	/* Condition 2 -- is that gamedir the one the PLAYER IS IN?  A Quake
	 * mode's gamedir counts as data1: it holds only that mode's saves and
	 * config, and plays data1's gamecode (#1176). */
	if (q_strcasecmp(fs_gamedir_nopath, gamedir) != 0 &&
	    !(path_id == 1U && FS_QuakeModeForGame (fs_gamedir_nopath) != FS_QUAKE_NONE))
		return false;

	/* Condition 3, a stand-down -- has the player installed their own copy?
	 * Asked of the user directory only.  path_id cannot answer this: a
	 * gamedir's basedir entry and its userdir entry get the SAME id from
	 * FS_AddGameDirectory, so both read 1U for data1. */
	if (FS_UserdirHasFile (gamedir, progname))
		return false;

	v = PR_GamecodeState ();
	if (pr_gamecode_packages[v].dir)
	{
		q_snprintf (out, outsz, "%s/variants/%s/%s/%s",
			    bundle, pr_gamecode_packages[v].dir, gamedir, progname);
		if (Sys_FileType(out) == FS_ENT_FILE)
		{
			PR_NoteVariantFallback (-1, NULL, NULL);
			q_snprintf (fallback, fallbacksz, "%s/%s/%s", bundle, gamedir, progname);
			if (Sys_FileType(fallback) != FS_ENT_FILE)
				fallback[0] = '\0';
			return true;
		}
		PR_NoteVariantFallback (v, gamedir, progname);
	}

	q_snprintf (out, outsz, "%s/%s/%s", bundle, gamedir, progname);

	/* Per-file, not per-install: a bundle carrying data1/progs.dat but not
	 * portals/progs.dat must degrade for portals alone. */
	return (Sys_FileType(out) == FS_ENT_FILE);
}

/*
===============
PR_NoteVariantFallback

Says once that variant `v' shipped nothing for this gamedir and the bundled
Updated file runs instead, with the variant's own account of what it covers --
or, where this build did not ship the variant at all, that it is not included,
since telling that player to launch with -portals would send them nowhere.
v < 0 records that a variant image did load, so the next fallback is said
again -- the same cadence as the "Gamecode:" line, which repeats only when
the gamecode really changes.
===============
*/
static void PR_NoteVariantFallback (int v, const char *gamedir, const char *progname)
{
	static char	last[MAX_QPATH * 2];
	char		note[MAX_QPATH * 2];

	if (v < 0)
	{
		last[0] = '\0';
		return;
	}
	q_snprintf (note, sizeof(note), "%s/%s/%s",
		    pr_gamecode_packages[v].dir, gamedir, progname);
	if (!strcmp (note, last))
		return;
	q_strlcpy (last, note, sizeof(last));

	if (!PR_GamecodeVariantAvailable (v))
	{
		Con_Printf ("Gamecode %s is not included in this build: running the bundled Updated copy.\n",
			    pr_gamecode_packages[v].menu.label);
		return;
	}
	Con_Printf ("Gamecode %s ships no %s for %s: running the bundled Updated copy.\n",
		    pr_gamecode_packages[v].menu.label, progname, gamedir);
	Con_Printf ("%s", pr_gamecode_packages[v].scope);
}
#endif	/* !H2W */

#if defined(H2W)
/*
===============
PR_LoadBundledHWProgs

hwsv's last resort when the gamedir holds no hwprogs.dat: the copy shipped
beside the engine (hwsv-bundled, the release zips), for the gamedir the
server is actually in -- never hw's bytecode under siege.  Before this, the
bundle's hwprogs.dat was unreachable and a correct pak4 install stopped at
"couldn't load hwprogs.dat", which reads as the wrong pak (#37).

Fallback only, never a substitution: HexenWorld's gamecode has no retail
copy to supersede, so any file the player put in the gamedir is the
statement of intent and wins.  -vanillaprogs takes the bundle out of the
picture here too.  Anything doubtful about the bundled file surrenders to
the unchanged "couldn't load" error, said out loud.
===============
*/
static dprograms_t *PR_LoadBundledHWProgs (const char *progname)
{
	char		path[MAX_OSPATH];
	const char	*bundle, *bad;
	int		hunkmark;
	dprograms_t	*p;

	if (COM_CheckParm("-vanillaprogs"))
		return NULL;
	if (!(bundle = PR_FindBundleDir()))
		return NULL;
	q_snprintf (path, sizeof(path), "%s/%s/%s", bundle, fs_gamedir_nopath, progname);
	if (Sys_FileType(path) != FS_ENT_FILE)
		return NULL;

	hunkmark = Hunk_LowMark ();
	p = (dprograms_t *) FS_LoadHunkFileFromOSPath (path);
	bad = p ? PR_CheckProgsExtents (p, fs_filesize) : "cannot be opened for reading";
	if (bad)
	{
		Con_Printf ("Ignoring bundled %s: %s\n", path, bad);
		Hunk_FreeToLowMark (hunkmark);
		return NULL;
	}
	return p;
}
#endif

#ifndef PR_EXEC_LIVE /* C validation oracle */
/*
===============
PR_LumpFits

Does `count' elements of `elemsize' starting at `ofs' lie inside `filelen'?
Written as a division so that neither the multiply nor the addition can
overflow on a header we have not vetted yet.
===============
*/
static qboolean PR_LumpFits (int ofs, int count, size_t elemsize, long filelen)
{
	if (ofs < 0 || count < 0 || (long)ofs > filelen)
		return false;
	return (long)count <= (filelen - (long)ofs) / (long)elemsize;
}

/*
===============
PR_CheckProgsExtents

Returns NULL if every lump the header describes lies inside `filelen', or a
reason string naming the first one that does not.

The byteswap loops at the bottom of PR_LoadProgs() write through each of these
lumps (a v6 image is read through instead and converted into fresh allocations),
so a header whose offsets or counts overrun the file turns those loops into
out-of-bounds writes -- for a plausibly truncated progs.dat, hundreds of KB of
them, into whatever the hunk happens to hold next.  Only the string pool was
checked before, and it is the lump least able to detect truncation because it
sits at the very front of the file.

The header is byteswapped into a local copy so this can run before PR_LoadProgs()
has committed to the image, which is what lets the bundled-progs path reject a
file and fall back rather than die.  CL_LoadCSProgs() relies on the same property
for csprogs.dat.

Fitting inside the file is not enough on its own: the lumps also have to be
disjoint from each other and from the header, and the word-sized ones 4-byte
aligned.  PR_LoadProgs() points pr_statements and pr_globals into the same
image and QC stores write through pr_globals in place, so an image that lays
the globals lump over the statements lump is self-modifying -- a validated
store rewrites the operand of a statement PR_ValidateBytecode() already
approved, and the rewritten statement then runs unchecked.  Overlap with the
header is the same trick against the counts themselves.  hcc writes the lumps
back to back after a string pool padded to a word boundary, so every real
image is already disjoint and aligned; an empty lump has no bytes to overlap
or misalign and is skipped, wherever its offset points.
===============
*/
const char *PR_CheckProgsExtents (const dprograms_t *raw, long filelen)
{
	static char	reason[128];
	dprograms_t	hdr;
	size_t		defsize, stmtsize;
	int		i;

	if (filelen < (long) sizeof(hdr))
	{
		q_snprintf (reason, sizeof(reason),
			    "file is %ld bytes, too short for a %d byte header",
			    filelen, (int) sizeof(hdr));
		return reason;
	}

	memcpy (&hdr, raw, sizeof(hdr));
	for (i = 0; i < (int) sizeof(hdr) / 4; i++)
		((int *)&hdr)[i] = LittleLong ( ((int *)&hdr)[i] );

	switch (hdr.version) {
	case PROG_VERSION_V6:
		defsize = sizeof(ddef_v6_t);
		stmtsize = sizeof(dstatement_v6_t);
		break;
	case PROG_VERSION_V7:
		defsize = sizeof(ddef_v7_t);
		stmtsize = sizeof(dstatement_v7_t);
		break;
	default:
		q_snprintf (reason, sizeof(reason),
			    "unsupported version (%d, should be %d or %d)",
			    hdr.version, PROG_VERSION_V6, PROG_VERSION_V7);
		return reason;
	}

	if (!PR_LumpFits (hdr.ofs_statements, hdr.numstatements, stmtsize, filelen))
		return "statements go past end of file";
	if (!PR_LumpFits (hdr.ofs_globaldefs, hdr.numglobaldefs, defsize, filelen))
		return "globaldefs go past end of file";
	if (!PR_LumpFits (hdr.ofs_fielddefs, hdr.numfielddefs, defsize, filelen))
		return "fielddefs go past end of file";
	if (!PR_LumpFits (hdr.ofs_functions, hdr.numfunctions, sizeof(dfunction_t), filelen))
		return "functions go past end of file";
	if (!PR_LumpFits (hdr.ofs_globals, hdr.numglobals, sizeof(int), filelen))
		return "globals go past end of file";
	/* Strings keep the strict end-of-pool test PR_LoadProgs() has always
	 * used: the pool has to stop short of EOF, not merely reach it.  The
	 * PR_LumpFits() call first is what makes the addition safe. */
	if (!PR_LumpFits (hdr.ofs_strings, hdr.numstrings, 1, filelen) ||
	    (long)hdr.ofs_strings + hdr.numstrings >= filelen)
		return "strings go past end of file";
	/* Every string in a progs image is reached as `pool + offset' and then
	 * handed straight to strcmp(), so keeping the offset in range is only
	 * half of what makes that read safe -- the walk still has to meet a
	 * terminator before the pool ends.  Requiring the pool's final byte to
	 * be NUL supplies that for every offset at once: a scan starting
	 * anywhere inside the pool stops at or before its last byte, whatever
	 * the offset was.  qcc emits each string NUL-terminated, so the last
	 * one ends the pool and every real image already satisfies this; an
	 * image with no NUL in its pool does not, and is the half of
	 * uhexen2-uglw that a range check alone cannot cover.  Callers still
	 * range-check the offset itself. */
	if (hdr.numstrings > 0 &&
	    ((const byte *)raw)[(long)hdr.ofs_strings + hdr.numstrings - 1] != 0)
		return "string pool is not null-terminated";

	/* Disjointness and alignment, per the header comment.  The fits checks
	 * above have already bounded every end by filelen, so the long long
	 * products below cannot overflow and the casts back to long are safe. */
	{
		struct {
			const char	*name;
			long		start, end;
			qboolean	align;
		} lumps[] = {
			{ "header", 0, (long)sizeof(hdr), false },
			{ "statements", hdr.ofs_statements,
			  (long)(hdr.ofs_statements +
				 (long long)hdr.numstatements * (long long)stmtsize),
			  true },
			{ "globaldefs", hdr.ofs_globaldefs,
			  (long)(hdr.ofs_globaldefs +
				 (long long)hdr.numglobaldefs * (long long)defsize),
			  true },
			{ "fielddefs", hdr.ofs_fielddefs,
			  (long)(hdr.ofs_fielddefs +
				 (long long)hdr.numfielddefs * (long long)defsize),
			  true },
			{ "functions", hdr.ofs_functions,
			  (long)(hdr.ofs_functions +
				 (long long)hdr.numfunctions *
				 (long long)sizeof(dfunction_t)),
			  true },
			{ "strings", hdr.ofs_strings,
			  (long)hdr.ofs_strings + hdr.numstrings, false },
			{ "globals", hdr.ofs_globals,
			  (long)(hdr.ofs_globals +
				 (long long)hdr.numglobals * (long long)sizeof(int)),
			  true },
		};
		int		j, nlumps = (int)(sizeof(lumps) / sizeof(lumps[0]));

		for (i = 0; i < nlumps; i++)
		{
			if (lumps[i].end == lumps[i].start)
				continue;	/* empty: nothing to overlap */
			if (lumps[i].align && (lumps[i].start & 3))
			{
				q_snprintf (reason, sizeof(reason),
					    "%s lump is not 4-byte aligned",
					    lumps[i].name);
				return reason;
			}
			for (j = i + 1; j < nlumps; j++)
			{
				if (lumps[j].end == lumps[j].start)
					continue;
				if (lumps[i].start < lumps[j].end &&
				    lumps[j].start < lumps[i].end)
				{
					q_snprintf (reason, sizeof(reason),
						    "%s lump overlaps %s lump",
						    lumps[i].name, lumps[j].name);
					return reason;
				}
			}
		}
	}

	return NULL;
}

/*
===============
PR_ValidateDefs

Returns NULL if every globaldef and fielddef names a type the engine knows and
a slot inside the lump it indexes, or a reason string naming the first one
that does not.  Call after the byteswap loops (and after the v6 conversion,
which produces this same ddef_t shape), like PR_ValidateBytecode().

Nothing checked these before beyond fielddefs not carrying DEF_SAVEGLOBAL, yet
the defs are dereferenced all over: ED_ParseEpair() writes a parsed map or
savegame value at (int *)&ent->v + key->ofs, ED_Write()/ED_Print() index
type_size[type] and scan from &ed->v + d->ofs, and the savegame globals path
does the same into pr_globals.  A forged ofs is therefore a write at an
attacker-chosen offset from every edict the map spawns, and a forged type an
out-of-bounds read of the eight-entry type_size table -- from an image whose
bytecode PR_ValidateBytecode() has just approved, because that walk never
looks at the defs.  Width counts: a vector def on the last slot reaches two
words past it, so ofs + type_size[type] has to fit, not just ofs.  hcc only
emits defs for slots it allocated, so real images pass by construction.
===============
*/
const char *PR_ValidateDefs (const ddef_t *globaldefs, int numglobaldefs,
			     const ddef_t *fielddefs, int numfielddefs,
			     int numglobals, int entityfields)
{
	static char	reason[128];
	const struct {
		const char	*name;
		const ddef_t	*defs;
		int		numdefs;
		int		limit;	/* words in the lump ofs indexes */
	} tables[] = {
		{ "globaldef", globaldefs, numglobaldefs, numglobals },
		{ "fielddef", fielddefs, numfielddefs, entityfields },
	};
	int		t, i;

	for (t = 0; t < 2; t++)
	{
		for (i = 0; i < tables[t].numdefs; i++)
		{
			const ddef_t	*d = &tables[t].defs[i];
			int		type = d->type & ~DEF_SAVEGLOBAL;

			if (type > ev_pointer)
			{
				q_snprintf (reason, sizeof(reason),
					    "%s %d has bad type %d",
					    tables[t].name, i, d->type);
				return reason;
			}
			if (d->ofs < 0 ||
			    d->ofs > tables[t].limit - type_size[type])
			{
				q_snprintf (reason, sizeof(reason),
					    "%s %d offset %d is outside its %d words",
					    tables[t].name, i, d->ofs,
					    tables[t].limit);
				return reason;
			}
		}
	}

	return NULL;
}

/* What PR_ExecuteProgram() does with each operand of a statement.  These are
 * roles, not QC types: a/b/c are raw int32s out of the image, and OPA/OPB/OPC
 * turn them into &pr_globals[x] with no check of any kind, so this table plus
 * the walk in PR_ValidateBytecode() is the only thing keeping the interpreter's
 * reads and writes inside the globals lump.  uhexen2-1p3o. */
enum {
	PRO_UNUSED = 0,	/* never dereferenced for this opcode */
	PRO_GLOBAL,	/* offset of one global */
	PRO_VECTOR,	/* offset of three consecutive globals */
	PRO_JUMP,	/* statement offset, relative to the statement itself */
	PRO_ARRAY	/* array base; its element count sits one global below */
};

/* Indexed by opcode, so the row order has to stay exactly the enum order in
 * common/pr_comp.h.  Read off PR_ExecuteProgram()'s case bodies one by one:
 * PRO_VECTOR is written wherever the body touches ->vector[], which is wider
 * than the QC type suggests in a few places -- OP_DONE/OP_RETURN copy three
 * globals out of `a' whatever the function returns, and OP_CALL1..8 copy three
 * out of `b' (and `c' from OP_CALL2 up) into the parameter block whether the
 * argument is a vector or a float. */
static const byte pr_operandrole[][3] =
{
	{ PRO_VECTOR, PRO_UNUSED, PRO_UNUSED },	/* OP_DONE */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_MUL_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_GLOBAL },	/* OP_MUL_V */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_MUL_FV */
	{ PRO_VECTOR, PRO_GLOBAL, PRO_VECTOR },	/* OP_MUL_VF */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_DIV_F */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_ADD_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_VECTOR },	/* OP_ADD_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_SUB_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_VECTOR },	/* OP_SUB_V */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_EQ_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_GLOBAL },	/* OP_EQ_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_EQ_S */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_EQ_E */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_EQ_FNC */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_NE_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_GLOBAL },	/* OP_NE_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_NE_S */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_NE_E */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_NE_FNC */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_LE */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_GE */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_LT */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_GT */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_LOAD_F */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_VECTOR },	/* OP_LOAD_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_LOAD_S */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_LOAD_ENT */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_LOAD_FLD */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_LOAD_FNC */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_ADDRESS */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STORE_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_UNUSED },	/* OP_STORE_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STORE_S */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STORE_ENT */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STORE_FLD */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STORE_FNC */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STOREP_F */
	{ PRO_VECTOR, PRO_GLOBAL, PRO_UNUSED },	/* OP_STOREP_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STOREP_S */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STOREP_ENT */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STOREP_FLD */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STOREP_FNC */

	{ PRO_VECTOR, PRO_UNUSED, PRO_UNUSED },	/* OP_RETURN */
	{ PRO_GLOBAL, PRO_UNUSED, PRO_GLOBAL },	/* OP_NOT_F */
	{ PRO_VECTOR, PRO_UNUSED, PRO_GLOBAL },	/* OP_NOT_V */
	{ PRO_GLOBAL, PRO_UNUSED, PRO_GLOBAL },	/* OP_NOT_S */
	{ PRO_GLOBAL, PRO_UNUSED, PRO_GLOBAL },	/* OP_NOT_ENT */
	{ PRO_GLOBAL, PRO_UNUSED, PRO_GLOBAL },	/* OP_NOT_FNC */
	{ PRO_GLOBAL, PRO_JUMP,   PRO_UNUSED },	/* OP_IF */
	{ PRO_GLOBAL, PRO_JUMP,   PRO_UNUSED },	/* OP_IFNOT */
	{ PRO_GLOBAL, PRO_UNUSED, PRO_UNUSED },	/* OP_CALL0 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_UNUSED },	/* OP_CALL1 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_CALL2 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_CALL3 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_CALL4 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_CALL5 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_CALL6 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_CALL7 */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_VECTOR },	/* OP_CALL8 */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_STATE */
	{ PRO_JUMP,   PRO_UNUSED, PRO_UNUSED },	/* OP_GOTO */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_AND */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_OR */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_BITAND */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_BITOR */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_MULSTORE_F */
	{ PRO_GLOBAL, PRO_VECTOR, PRO_UNUSED },	/* OP_MULSTORE_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_MULSTOREP_F */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_VECTOR },	/* OP_MULSTOREP_V */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_DIVSTORE_F */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_DIVSTOREP_F */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_ADDSTORE_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_UNUSED },	/* OP_ADDSTORE_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_ADDSTOREP_F */
	{ PRO_VECTOR, PRO_GLOBAL, PRO_VECTOR },	/* OP_ADDSTOREP_V */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_SUBSTORE_F */
	{ PRO_VECTOR, PRO_VECTOR, PRO_UNUSED },	/* OP_SUBSTORE_V */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_GLOBAL },	/* OP_SUBSTOREP_F */
	{ PRO_VECTOR, PRO_GLOBAL, PRO_VECTOR },	/* OP_SUBSTOREP_V */

	{ PRO_ARRAY,  PRO_GLOBAL, PRO_GLOBAL },	/* OP_FETCH_GBL_F */
	{ PRO_ARRAY,  PRO_GLOBAL, PRO_VECTOR },	/* OP_FETCH_GBL_V */
	{ PRO_ARRAY,  PRO_GLOBAL, PRO_GLOBAL },	/* OP_FETCH_GBL_S */
	{ PRO_ARRAY,  PRO_GLOBAL, PRO_GLOBAL },	/* OP_FETCH_GBL_E */
	{ PRO_ARRAY,  PRO_GLOBAL, PRO_GLOBAL },	/* OP_FETCH_GBL_FNC */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_CSTATE */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_CWSTATE */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_THINKTIME */

	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_BITSET */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_BITSETP */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_BITCLR */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_BITCLRP */

	{ PRO_UNUSED, PRO_UNUSED, PRO_UNUSED },	/* OP_RAND0 */
	{ PRO_GLOBAL, PRO_UNUSED, PRO_UNUSED },	/* OP_RAND1 */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_UNUSED },	/* OP_RAND2 */
	{ PRO_UNUSED, PRO_UNUSED, PRO_UNUSED },	/* OP_RANDV0 */
	{ PRO_VECTOR, PRO_UNUSED, PRO_UNUSED },	/* OP_RANDV1 */
	{ PRO_VECTOR, PRO_VECTOR, PRO_UNUSED },	/* OP_RANDV2 */

	{ PRO_GLOBAL, PRO_JUMP,   PRO_UNUSED },	/* OP_SWITCH_F */
	/* the other four switch types are PR_RunError()s in the interpreter,
	 * so they never reach an operand */
	{ PRO_UNUSED, PRO_UNUSED, PRO_UNUSED },	/* OP_SWITCH_V */
	{ PRO_UNUSED, PRO_UNUSED, PRO_UNUSED },	/* OP_SWITCH_S */
	{ PRO_UNUSED, PRO_UNUSED, PRO_UNUSED },	/* OP_SWITCH_E */
	{ PRO_UNUSED, PRO_UNUSED, PRO_UNUSED },	/* OP_SWITCH_FNC */

	{ PRO_GLOBAL, PRO_JUMP,   PRO_UNUSED },	/* OP_CASE */
	{ PRO_GLOBAL, PRO_GLOBAL, PRO_JUMP    }	/* OP_CASERANGE */
};

COMPILE_TIME_ASSERT(pr_operandrole,
		    sizeof(pr_operandrole) / sizeof(pr_operandrole[0]) == OP_CASERANGE + 1);

/*
===============
PR_ValidateBytecode

Returns NULL if the statement and function tables reach only memory the image
actually has, or a reason string naming the first place they do not.

PR_CheckProgsExtents() vets the container -- where each lump sits and how far it
runs.  It deliberately says nothing about what the bytecode inside those lumps
then asks the interpreter to do, and PR_ExecuteProgram() asks no questions of its
own: OPA/OPB/OPC are `&pr_globals[st->a]' with the operand a raw int32 out of the
file, and OPC is a write target (`c->_float = a->_float + b->_float').  A forged
operand is therefore an arbitrary read *and* write several GB either side of the
globals lump, which is a different class of bug from the header-field overreads
that hardening pass fixed -- and it is reachable from a player-supplied file,
because csprogs.dat arrives with downloaded mod or server content and runs every
frame once it exports CSQC_DrawHud.  uhexen2-1p3o.

The instruction pointer needs the same treatment for the same reason: the
dispatch loop is a bare `while (1) { st++; ... }' with nothing comparing st
against numstatements, so a function body that never meets a DONE/RETURN walks
straight off the end of the lump and executes whatever the hunk holds next.
uhexen2-im9e.  Three checks close that off between them, without costing the
interpreter's hot loop a single instruction:

  - every function's first_statement lands inside the lump, so execution starts
    in range;
  - every jump lands inside the lump, so it stays in range across a branch;
  - the last statement in the lump is DONE, RETURN or GOTO, so nothing can fall
    off the end -- falling through is the only remaining way past numstatements,
    and it can only happen from that one statement.

Call it once at load, after the byteswap loops and (for a v6 image) after the
statements have been converted, with the same is_v6 flag PR_ExecuteProgram()
would run under: v6 jump offsets are sign-extended from short at dispatch, and
the check has to extend them the same way to compute the same target.
===============
*/
const char *PR_ValidateBytecode (const dstatement_t *statements, int numstatements,
				 const dfunction_t *functions, int numfunctions,
				 int numglobals, qboolean v6, int tail_slack,
				 qboolean *needs_copy_tail)
{
	static char	reason[128];
	int		i, k;

	if (needs_copy_tail)
		*needs_copy_tail = false;

	if (numstatements <= 0 || numfunctions <= 0)
		return "image has no code";

	for (i = 0; i < numfunctions; i++)
	{
		const dfunction_t	*f = &functions[i];
		int			j, parmwords = 0;

		/* A negative first_statement is a builtin number, and the call
		 * site bounds -first_statement against pr_numbuiltins -- but it
		 * negates first, and INT_MIN has no positive counterpart to
		 * compare. */
		if (f->first_statement >= numstatements || f->first_statement == INT_MIN)
		{
			q_snprintf (reason, sizeof(reason),
				    "function %d starts at statement %d of %d",
				    i, f->first_statement, numstatements);
			return reason;
		}
		/* Only the upper end: HCC writes numparms -1 for a variadic builtin
		 * and retail data1/portals gamecode both do -- `starteffect' is
		 * builtin 88 with numparms -1 in every shipped Hexen II progs.dat.
		 * A negative count simply skips EnterFunction()'s copy loop, so it
		 * is the too-large one that walks the parameter block. */
		if (f->numparms > MAX_PARMS)
		{
			q_snprintf (reason, sizeof(reason), "function %d takes %d parameters",
				    i, f->numparms);
			return reason;
		}
		/* parm_size is a byte and the copy loop in EnterFunction() reads
		 * pr_globals[OFS_PARM0 + i*3 + j] for j < parm_size[i], so a size
		 * past a vector's three words walks out of the parameter block
		 * and into whatever global follows it. */
		for (j = 0; j < f->numparms; j++)
		{
			if (f->parm_size[j] > 3)
			{
				q_snprintf (reason, sizeof(reason),
					    "function %d parameter %d is %d words wide",
					    i, j, f->parm_size[j]);
				return reason;
			}
			parmwords += f->parm_size[j];
		}
		/* EnterFunction() saves locals[] off the globals lump starting at
		 * parm_start and LeaveFunction() writes them back, so both ends of
		 * that range have to exist.  Subtraction rather than addition:
		 * parm_start + locals is two attacker-chosen ints.
		 *
		 * Not for a builtin: EnterFunction never runs for one -- OP_CALL
		 * dispatches it first, and PR_ExecuteProgram refuses it -- so its
		 * parm_start is never read.  Older hcc builds put a builtin's at
		 * the end of the globals, which this used to refuse ("function 2
		 * has 0 locals at global 32 of 32").  GitHub #120. */
		if (f->first_statement < 0)
			continue;
		if (f->parm_start < 0 || f->locals < 0 ||
		    f->locals > numglobals - f->parm_start ||
		    parmwords > numglobals - f->parm_start)
		{
			q_snprintf (reason, sizeof(reason),
				    "function %d has %d locals at global %d of %d",
				    i, f->locals, f->parm_start, numglobals);
			return reason;
		}
	}

	for (i = 0; i < numstatements; i++)
	{
		const dstatement_t	*st = &statements[i];
		const int		operand[3] = { st->a, st->b, st->c };

		if (st->op > OP_CASERANGE)	/* the table's last row */
		{
			q_snprintf (reason, sizeof(reason), "statement %d has opcode %d",
				    i, st->op);
			return reason;
		}

		for (k = 0; k < 3; k++)
		{
			int	ofs = operand[k];
			int	width;

			switch (pr_operandrole[st->op][k])
			{
			case PRO_UNUSED:
				continue;

			case PRO_JUMP:
				/* the dispatch loop does `st += ofs - 1' and then
				 * the st++ at the top of the next pass, so the
				 * statement that runs next is at i + ofs */
				if (v6)
					ofs = (signed short) ofs;
				if (ofs < -i || ofs >= numstatements - i)
				{
					q_snprintf (reason, sizeof(reason),
						    "statement %d jumps to %d of %d",
						    i, i + ofs, numstatements);
					return reason;
				}
				continue;

			case PRO_ARRAY:
				/* OP_FETCH_GBL_* reads the element count from the
				 * global below the base before it indexes, so the
				 * base cannot be global 0.  How far the indexing
				 * itself may reach depends on that count, which is
				 * a global the program can write at runtime -- the
				 * interpreter bounds that one for itself. */
				if (ofs < 1 || ofs >= numglobals)
				{
					q_snprintf (reason, sizeof(reason),
						    "statement %d indexes an array at global %d of %d",
						    i, ofs, numglobals);
					return reason;
				}
				continue;

			case PRO_VECTOR:
				width = 3;
				break;

			default:
				width = 1;
				break;
			}

			/* A wide operand may run into the caller's zeroed tail
			 * (tail_slack), never start in it: the first word must be a
			 * real global.  (#120) */
			if (ofs < 0 || ofs > numglobals - width
					     + (tail_slack < width - 1 ? tail_slack : width - 1))
			{
				/* The call ABI copies three words even for scalars.
				 * Old hcc can put one in either final slot (#976).
				 * Only these reads can request padding; an operand
				 * must still start inside the declared globals. */
				if (needs_copy_tail && width == 3 && ofs >= 0 && ofs < numglobals &&
				    (st->op == OP_RETURN || st->op == OP_DONE ||
				     (st->op >= OP_CALL1 && st->op <= OP_CALL8)))
				{
					*needs_copy_tail = true;
					continue;
				}
				q_snprintf (reason, sizeof(reason),
					    "statement %d reaches global %d of %d",
					    i, ofs, numglobals);
				return reason;
			}
		}
	}

	switch (statements[numstatements - 1].op)
	{
	case OP_DONE:
	case OP_RETURN:
	case OP_GOTO:
		break;
	default:
		q_snprintf (reason, sizeof(reason),
			    "last statement is opcode %d, which falls off the end of the code",
			    statements[numstatements - 1].op);
		return reason;
	}

	return NULL;
}
#else
/* The validators in pr_validate.rs only read the image. Keep the lifetime
 * of each diagnostic independent, as callers may retain the first error. */
COMPILE_TIME_ASSERT(pr_validate_layout, sizeof(dprograms_t) == 15 * 4 &&
		    sizeof(dfunction_t) == 36 && MAX_PARMS == 8 &&
		    DEF_SAVEGLOBAL == 0x8000 && ev_pointer == 7 &&
		    OP_DONE == 0 && OP_RETURN == 43 && OP_CALL1 == 52 &&
		    OP_CALL8 == 59 && OP_GOTO == 61 && OP_CASERANGE == 104);

extern const char *VM_CheckProgsExtents (const dprograms_t *, long, char *, size_t);
extern const char *VM_ValidateDefs (const ddef_t *, int, const ddef_t *, int,
				    int, int, const int *, char *, size_t);
extern const char *VM_ValidateBytecode (const dstatement_t *, int, const dfunction_t *,
					int, int, int, int, qboolean *, char *, size_t);

const char *PR_CheckProgsExtents (const dprograms_t *raw, long filelen)
{
	static char	reason[128];

	return VM_CheckProgsExtents (raw, filelen, reason, sizeof(reason));
}

const char *PR_ValidateDefs (const ddef_t *globaldefs, int numglobaldefs,
			     const ddef_t *fielddefs, int numfielddefs,
			     int numglobals, int entityfields)
{
	static char	reason[128];

	return VM_ValidateDefs (globaldefs, numglobaldefs, fielddefs, numfielddefs,
				numglobals, entityfields, type_size, reason, sizeof(reason));
}

const char *PR_ValidateBytecode (const dstatement_t *statements, int numstatements,
				 const dfunction_t *functions, int numfunctions,
				 int numglobals, qboolean v6, int tail_slack,
				 qboolean *needs_copy_tail)
{
	static char	reason[128];

	return VM_ValidateBytecode (statements, numstatements, functions, numfunctions,
				    numglobals, v6, tail_slack, needs_copy_tail,
				    reason, sizeof(reason));
}
#endif /* PR_EXEC_LIVE validation */

#if !defined(H2W)
/*
===============
PR_LoadBundledImage

Loads a bundled gamecode image by absolute path and vets its extents, or
returns NULL with the hunk restored to `hunkmark'.

The bundle is only ever an optimization over a file that already works, so
anything doubtful about it surrenders -- to the next candidate, and in the
end to the player's copy -- instead of escalating to Host_Error.  Said out
loud because a silent fallback would leave a player whose bundle got
truncated or quarantined with no account of why their gamecode is not the
one they chose.  FS_LoadHunkFile() overwrites fs_filesize, file_from_pak and
FS_LastFileSource() wholesale, so the provenance line still names what
loaded.
===============
*/
static dprograms_t *PR_LoadBundledImage (const char *path, int hunkmark)
{
	dprograms_t	*p;
	const char	*bad;

	p = (dprograms_t *) FS_LoadHunkFileFromOSPath (path);
	if (!p)
		bad = "cannot be opened for reading";
	else
		bad = PR_CheckProgsExtents (p, fs_filesize);

	if (bad)
	{
		Con_Printf ("Ignoring bundled %s: %s\n", path, bad);
		Hunk_FreeToLowMark (hunkmark);
		return NULL;
	}
	return p;
}
#endif

#ifndef H2W
#include "pr_quake_abi.h"
#include "pr_cross.h"

static qboolean PR_UseQuakeProgs (void)
{
	char map[MAX_QPATH];
	unsigned int id;

	if (FS_QuakeMode () != FS_QUAKE_PROGS && FS_QuakeMode () != FS_QUAKE_CROSS)
		return false;
	q_snprintf (map, sizeof(map), "maps/%s.bsp", sv.name);
	return FS_FileExists (map, &id) && id == 0;
}

/* The Quake player mode on a Hexen II map: any map not from the Quake PAK. */
static qboolean PR_UseQuakePlayer (void)
{
	char map[MAX_QPATH];
	unsigned int id;

	if (FS_QuakeMode () != FS_QUAKE_PLAYER)
		return false;
	q_snprintf (map, sizeof(map), "maps/%s.bsp", sv.name);
	return FS_FileExists (map, &id) && id != 0;
}
#endif

/*
===============
PR_LoadProgs
===============
*/
void PR_LoadProgs (void)
{
	int			i;
	const char	*progname;
	const char	*progvstr;
	char		progsource[MAX_OSPATH];
	sv_def_t	*def;
#ifndef H2W
	const qboolean qplayer = PR_UseQuakePlayer ();
	qboolean quake = PR_UseQuakeProgs ();
	qboolean cross = quake && FS_QuakeMode () == FS_QUAKE_CROSS;
	pr_vmstate_t monster_vm;
	sv_def_t *layout;
	pr_cross_image = NULL;
	pr_qplayer_image = NULL;
	pr_quake_qex_effects = false;
	/* The Quake player links the same two images as crossover. */
	if (qplayer)
		quake = cross = true;
#else
	char		num[32];
	dfunction_t	*f;
#endif

	/* Once per local map, before either image of a crossover is loaded. */
	Con_ResetReport (CON_REPORT_MAP);

	/* A new image can reuse the previous tables' addresses. */
	indexed_functions = NULL;
	memset (field_cache, 0, sizeof(field_cache));

	/* What extensions a mod asks about is a property of that mod, so the
	 * "already reported this one" set does not survive the next one.
	 * uhexen2-a5nn.35 */
	PR_ResetExtensionQueries ();
#ifndef H2W
	SV_ClearPursuit (NULL);
load_image:
#endif
	progname = PR_GetProgFilename();
	progs = NULL;
#if !defined(H2W)
	if (quake)
	{
		unsigned int source;
		progname = "quake/progs.dat";
		progs = (dprograms_t *)FS_LoadHunkFile (progname, &source);
		if (!progs || source != 0)
			Host_Error ("Quake gamecode needs progs.dat from the mounted Quake PAK");
	}
	else
	{
		char	bundled[MAX_OSPATH];
		char	fallback[MAX_OSPATH];
		int	hunkmark = Hunk_LowMark ();

		/* Deliberately after PR_GetProgFilename() has returned: that
		 * function picks progs.dat vs progs2.dat by comparing
		 * maplist.txt's path_id against progs.dat's, and by now that
		 * comparison has already run against the real searchpath.  The
		 * bundle therefore cannot influence which file is wanted -- only
		 * where the bytes for it come from.  Keep it in this order. */
		if (PR_BundledProgsPath (progname, bundled, sizeof(bundled),
					 fallback, sizeof(fallback)))
		{
			/* A variant image first, then -- if it is unusable --
			 * state 1's flat file it was chosen over, so a player who
			 * picked a bug-fix variant lands on our fixes before
			 * Raven's (GitHub #163).  The install's own copy, below,
			 * only when both fail. */
			progs = PR_LoadBundledImage (bundled, hunkmark);
			if (!progs && fallback[0])
				progs = PR_LoadBundledImage (fallback, hunkmark);
		}
		else if (PR_GamecodeIsPakOnly ())
		{
			/* GAMECODE_PAKONLY.  Mutually exclusive with the bundle by
			 * construction -- PR_GamecodeState returns one state -- so the
			 * else is exhaustive rather than a priority.
			 *
			 * Generic over progname on purpose: whatever PR_GetProgFilename()
			 * settled on above is what gets looked up, so a data1 map that
			 * pulled progs2.dat via maplist.txt takes progs2.dat out of the
			 * pak, not progs.dat.  Nothing here knows or needs to know which
			 * file it is holding.
			 *
			 * Surrenders the same way the bundle does above: this state
			 * exists to reach a copy the player already has, so a pak that
			 * turns out not to hold one, or to hold a damaged one, falls back
			 * to normal resolution rather than refusing to start the map.
			 * Said out loud for the same reason -- the menu offered this and
			 * a silent no-op would look like the menu lying again.
			 * uhexen2-nt96. */
			const char	*bad;

			progs = (dprograms_t *) FS_LoadHunkFileFromPak (progname, NULL);
			if (!progs)
				bad = "no pak on the search path holds it";
			else
				bad = PR_CheckProgsExtents (progs, fs_filesize);

			if (bad)
			{
				Con_Printf ("Ignoring pak-only %s: %s\n", progname, bad);
				Hunk_FreeToLowMark (hunkmark);
				progs = NULL;
			}
		}
	}
#endif
	/* Normal resolution: no bundle, a gate declined, or one of the two
	 * special sources above was asked for and could not deliver. */
	if (!progs)
		progs = (dprograms_t *)FS_LoadHunkFile (progname, NULL);
#if defined(H2W)
	if (!progs)
		progs = PR_LoadBundledHWProgs (progname);
#endif
	if (!progs)
		Host_Error ("%s: couldn't load %s", __thisfunc__, progname);
	/* FS_LastFileSource() describes the last lookup only, so grab it before
	 * anything below touches the filesystem again. */
	q_strlcpy (progsource, FS_LastFileSource(), sizeof(progsource));
#if defined(SERVERONLY) || defined(H2W)
	Con_DPrintf ("Programs occupy %ldK.\n", fs_filesize / 1024);
#endif

	/* Before the header byteswap below, which is itself a write through
	 * `progs' and needs the header to be there at all. */
	{
		const char	*bad = PR_CheckProgsExtents (progs, fs_filesize);

		if (bad)
			Host_Error ("%s: %s", progname, bad);
	}

	pr_crc = CRC_Block ((byte *)progs, fs_filesize);
	#if defined(H2W) /* add prog crc to the serverinfo */
	sprintf (num, "%u", pr_crc);
	Info_SetValueForStarKey (svs.info, "*progs", num, MAX_SERVERINFO_STRING);
	#endif

	// byte swap the header
#ifdef PR_EXEC_LIVE
	VM_DecodeHeader (progs);
#else
	for (i = 0; i < (int) sizeof(*progs) / 4; i++)
		((int *)progs)[i] = LittleLong ( ((int *)progs)[i] );
#endif

	switch (progs->version) {
	case PROG_VERSION_V6:
		is_progs_v6 = true;
		break;
	case PROG_VERSION_V7:
		is_progs_v6 = false;
		break;
	default:
		Host_Error ("%s is of unsupported version (%d, should be %d or %d)",
			    progname, progs->version, PROG_VERSION_V6, PROG_VERSION_V7);
		return; /* silence compiler */
	}

	/* entityfields lies inside no lump, so PR_CheckProgsExtents() cannot
	 * speak for it, yet pr_edict_size below is computed straight from it,
	 * and every edict memset() in the engine -- ED_Alloc(),
	 * ED_ClearEdict(), the savegame loader -- is sized from the result.
	 * uhexen2-6z5o put a ceiling on it; the bounds that actually bite are
	 * tighter at both ends.  Below sizeof(entvars_t) the edict stride
	 * cuts through entvars_t itself -- v is edict_t's last member -- so
	 * engine e->v writes land in the next edict's header, and past the
	 * array for the last one.  Above INT_MAX/MAX_EDICTS the allocation
	 * product (sv_max_edicts, itself clamped to MAX_EDICTS, times
	 * pr_edict_size, an int product in both servers) wraps, and a
	 * wrapped-to-small allocation is then memset at the full stride.
	 * The progdefs CRC checked below already pins the entvars layout,
	 * so no image that passes it can legitimately declare fewer fields
	 * than entvars_t holds, and real gamecode declares a few hundred. */
	if (progs->entityfields < (int)((sizeof(entvars_t) + 3) / 4) ||
	    progs->entityfields >
		(INT_MAX / MAX_EDICTS - (int)sizeof(edict_t)) / 4)
		Host_Error ("%s has bad entityfields (%d)", progname, progs->entityfields);

	switch (progs->crc) {
	#if !defined(H2W) /* HEXEN2 PROGS: */
	case 5927:
		if (!quake || !is_progs_v6)
			Host_Error ("Quake v6 gamecode runs only in a Quake mode, on a map from its PAK");
		def = NULL;
		progvstr = "Quake/v6";
		break;
	case PROGS_V103_CRC:
		def = globals_v103;
		progvstr = "H2/v1.03";
		break;
	case PROGS_V111_CRC:
		def = globals_v111;
		progvstr = "H2/v1.11";
		break;
	case PROGS_V112_CRC:
		def = globals_v112;
		progvstr = "H2MP/v1.12";
		break;
	#else /* HEXENWORLD PROGS: */
	#if 0
	case PROGS_V009_CRC:
		def = globals_v009;
		progvstr = "HW/v0.09";
		break;
	#endif
	case PROGS_V011_CRC:
		def = globals_v011;
		progvstr = "HW/v0.11";
		break;
	case PROGS_V012_CRC:
		def = globals_v012;
		progvstr = "HW/v0.12";
		break;
	case PROGS_V014_CRC:
		def = globals_v014;
		progvstr = "HW/v0.14";
		break;
	case PROGS_V015_CRC:
		def = globals_v015;
		progvstr = "HW/v0.15";
		break;
	#endif
	default:
		Host_Error ("Unexpected crc ( %d ) for %s", progs->crc, progname);
		return; /* silence compiler */
	}
#ifndef H2W
	if (quake && progs->crc != 5927)
		Host_Error ("Not Quake gamecode in the mounted PAK");
#endif

	pr_functions = (dfunction_t *)((byte *)progs + progs->ofs_functions);
	pr_strings = (char *)progs + progs->ofs_strings;
	/* extents, strings included, were checked above before anything wrote
	 * through the header */

	// initialize the strings
	pr_numknownstrings = 0;
	pr_maxknownstrings = 0;
	pr_stringssize = progs->numstrings;
	free ((void *)pr_knownstrings);
	pr_knownstrings = NULL;
	PR_SetEngineString(pr_null_string);

	if (progs->version == PROG_VERSION_V6)
	{
		pr_globaldefs = PR_ConvertV6Defs ((ddef_v6_t *)((byte *)progs + progs->ofs_globaldefs), progs->numglobaldefs);
		pr_fielddefs  = PR_ConvertV6Defs ((ddef_v6_t *)((byte *)progs + progs->ofs_fielddefs),  progs->numfielddefs);
		pr_statements = PR_ConvertV6Stmts((dstatement_v6_t *)((byte *)progs + progs->ofs_statements), progs->numstatements);
	}
	else
	{
		pr_globaldefs = (ddef_t *)((byte *)progs + progs->ofs_globaldefs);
		pr_fielddefs = (ddef_t *)((byte *)progs + progs->ofs_fielddefs);
		pr_statements = (dstatement_t *)((byte *)progs + progs->ofs_statements);
	}

#if defined(SERVERONLY) || defined(H2W)
	Con_DPrintf ("Loaded %s, v%d, %d progdefs crc, %s structures\n",
			progname, progs->version, progs->crc, progvstr);
#endif

	/* Keep the full server log line as the repeat key. A change of path
	 * matters even when the file CRC and identity are the same. The client
	 * keeps the details for gamecode_info across unchanged map loads. */
	{
		static char	lastreport[MAX_OSPATH + MAX_QPATH + 128];
		char		report[MAX_OSPATH + MAX_QPATH + 128];
		const char	*source = progsource[0] ? progsource : "unknown";

#if !defined(H2W)
		static qboolean last_override;
		qboolean ours, override;
		/* PR_GamecodeIsUpdated can perform another file lookup. */
		const qboolean packed = file_from_pak != 0;
#if !defined(SERVERONLY)
		const long size_kib = fs_filesize / 1024;
#endif
		/* Latched for the menu before the report is built, so a caller that
		 * never reaches the print still gets a current answer. */
		pr_gamecode_ident = quake ? "Quake" : PR_ClassifyGamecode ();
		ours = !strncmp (pr_gamecode_ident, "hexenwail", 9);
		override = ours && (COM_CheckParm ("-vanillaprogs") || !PR_GamecodeIsUpdated ());
		/* A user copy can win for both Install and Bundled. */
		if (override != last_override)
		{
			last_override = override;
			lastreport[0] = '\0';
		}
		q_snprintf (report, sizeof(report), "Gamecode: %s from %s (%s, file crc %u) -- %s\n",
			    progname, source, progvstr, pr_crc, pr_gamecode_ident);
#else
		q_snprintf (report, sizeof(report), "Gamecode: %s from %s (%s, file crc %u)\n",
			    progname, source, progvstr, pr_crc);
#endif
		if (strcmp(report, lastreport) != 0)
		{
			q_strlcpy (lastreport, report, sizeof(lastreport));
			Con_ResetReport (CON_REPORT_GAMECODE);
#if defined(SERVERONLY) || defined(H2W)
			Con_Printf ("%s", report);
#endif
#if !defined(H2W)
			/* A hand-installed copy can shadow Raven's file. Name it once,
			 * and never tell the player to rename an entire pack. */
			if (override)
			{
				Con_Infof (GAMECODE, "WARNING: Original gamecode selected, but Hexenwail gamecode loaded.\n");
				Con_Infof (GAMECODE, "  File: %s\n", source);
				if (packed)
					Con_Infof (GAMECODE, "  Use the original game packs to run Raven's original gamecode.\n");
				else
					Con_Infof (GAMECODE, "  Rename this file to use Raven's original gamecode.\n");
				Con_Diagf (GAMECODE, "  Identity: Hexenwail (%s)\n", progname);
			}
#if !defined(SERVERONLY)
			else
			{
				Con_Infof (GAMECODE, "Gamecode: %s (%s)\n",
					   ours ? "Hexenwail" : pr_gamecode_ident, progname);
				Con_Diagf (GAMECODE, "  File: %s\n", source);
			}
			Con_Diagf (GAMECODE, "  Format: %s (v%d, progdefs CRC %d)\n",
				   progvstr, progs->version, progs->crc);
			Con_Diagf (GAMECODE, "  CRC: %u\n", pr_crc);
			if (ours)
				Con_Diagf (GAMECODE, "  Build date: %s\n",
					   pr_gamecode_ident[9] == '-' ? pr_gamecode_ident + 10 : "unknown");
			Con_Diagf (GAMECODE, "  Size: %ld KiB\n", size_kib);
#endif
#endif
		}
	}

	/* The walk below hands out the address of G_FLOAT(def->offset) for every
	 * entry in the table the progdefs CRC selected, and so trusts that CRC to
	 * guarantee numglobals covers the fixed globals block the table describes.
	 * A forged-large numglobals is refused by PR_CheckProgsExtents(), but a
	 * forged *small* one keeps the CRC of a layout the image no longer has and
	 * would place those pointers past the end of the globals lump -- where
	 * every later sv_globals read and write lands outside the image, for the
	 * whole life of the server.  Measure the table's own reach instead of
	 * trusting the CRC for it; `def' itself is the walk's cursor, so the
	 * measurement takes its own. Quake binds globals by name instead of
	 * using a table, but still needs the fixed return and parameter slots.
	 * uhexen2-w70p. */
	{
		const sv_def_t	*d;
		int		need = RESERVED_OFS;

		for (d = def; d && d->field; d++)
		{
			/* offsets come from offsetof() in the tables above, so the
			 * only question is how far past the last one the value it
			 * names extends: a vector is three globals wide. */
			int	end = d->offset + ((d->type == ev_vector) ? 3 : 1);

			if (end > need)
				need = end;
		}
		if (progs->numglobals < need)
			Host_Error ("%s declares %d globals, %s structures need %d",
				    progname, progs->numglobals, progvstr, need);
	}

	memset (&sv_globals, 0, sizeof(sv_globals));
	pr_globals = (float *)((byte *)progs + progs->ofs_globals);

	// byte swap the lumps
#ifdef PR_EXEC_LIVE
	VM_DecodeTables (progs, pr_globals);
#else
	for (i = 0; i < progs->numfunctions; i++)
	{
		pr_functions[i].first_statement = LittleLong (pr_functions[i].first_statement);
		pr_functions[i].parm_start = LittleLong (pr_functions[i].parm_start);
		pr_functions[i].s_name = LittleLong (pr_functions[i].s_name);
		pr_functions[i].s_file = LittleLong (pr_functions[i].s_file);
		pr_functions[i].numparms = LittleLong (pr_functions[i].numparms);
		pr_functions[i].locals = LittleLong (pr_functions[i].locals);
	}

	if (progs->version == PROG_VERSION_V7)
	{
		for (i = 0; i < progs->numstatements; i++)
		{
			pr_statements[i].op = LittleShort(pr_statements[i].op);
			pr_statements[i].a = LittleLong(pr_statements[i].a);
			pr_statements[i].b = LittleLong(pr_statements[i].b);
			pr_statements[i].c = LittleLong(pr_statements[i].c);
		}

		for (i = 0; i < progs->numglobaldefs; i++)
		{
			pr_globaldefs[i].type = LittleShort (pr_globaldefs[i].type);
			pr_globaldefs[i].ofs = LittleLong (pr_globaldefs[i].ofs);
			pr_globaldefs[i].s_name = LittleLong (pr_globaldefs[i].s_name);
		}

		for (i = 0; i < progs->numfielddefs; i++)
		{
			pr_fielddefs[i].type = LittleShort (pr_fielddefs[i].type);
			pr_fielddefs[i].ofs = LittleLong (pr_fielddefs[i].ofs);
			pr_fielddefs[i].s_name = LittleLong (pr_fielddefs[i].s_name);
		}
	}
#endif

	for (i = 0; i < progs->numfielddefs; i++)
	{
		if (pr_fielddefs[i].type & DEF_SAVEGLOBAL)
			Host_Error ("%s: pr_fielddefs[i].type & DEF_SAVEGLOBAL", __thisfunc__);
	}

#ifndef PR_EXEC_LIVE
	for (i = 0; i < progs->numglobals; i++)
		((int *)pr_globals)[i] = LittleLong (((int *)pr_globals)[i]);
#endif

	/* Last, because every table it reads has to be in host byte order first
	 * (and, for a v6 image, converted).  Fatal here rather than a fallback:
	 * unlike the bundled-progs check above there is no second copy left to
	 * try by this point, and the alternative to stopping is running bytecode
	 * that has been shown to index outside the image.  uhexen2-1p3o,
	 * uhexen2-im9e. */
	{
		qboolean	needs_copy_tail = false;
		const char	*bad = PR_ValidateDefs (pr_globaldefs, progs->numglobaldefs,
							pr_fielddefs, progs->numfielddefs,
							progs->numglobals,
							progs->entityfields);

		if (!bad)
			bad = PR_ValidateBytecode (pr_statements, progs->numstatements,
						   pr_functions, progs->numfunctions,
						   progs->numglobals, is_progs_v6, 0,
						   &needs_copy_tail);
		if (bad)
			Host_Error ("%s: %s", progname, bad);

		/* Keep ordinary progs in place. The globals lump need not be
		 * last in the file, so never borrow the bytes following it.
		 * Hunk_AllocName zeroes the extra words. */
		if (needs_copy_tail)
		{
			size_t	bytes = (size_t)progs->numglobals * sizeof(*pr_globals);
			float	*padded = (float *)Hunk_AllocName (
					bytes + PR_GLOBALS_TAIL_SLACK * sizeof(*pr_globals), "prglobals");
			memcpy (padded, pr_globals, bytes);
			pr_globals = padded;
		}
	}
#ifndef H2W
	/* Linking replaces the padded globals array. Retain the layout
	 * so the server pointers can be rebound to the joined image. */
	layout = def;
#endif
	for (; def && def->field; def++)
		set_address (def, &G_FLOAT(def->offset));

#ifndef H2W
	if (quake)
	{
		PR_BindQuakeABI ();
		if (cross)
		{
			/* Snapshot before loading H2. The second load owns the
			 * known-string pool, server entry points and VM identity. */
			PR_SaveVMState (&monster_vm);
			quake = false;
			goto load_image;
		}
	}
	else if (cross)
	{
		PR_CrossLink (&monster_vm, layout, qplayer);
		if (qplayer)
			PR_QuakePlayerLink ();
	}
#endif
	/* The final function table and its links live in the same map hunk. */
	ED_IndexFunctions (Hunk_AllocName (progs->numfunctions * sizeof(int), "prfuncs"));

	pr_edict_size = progs->entityfields * 4 + sizeof(edict_t) - sizeof(entvars_t);
	// round off to next highest whole word address (esp for Alpha)
	// this ensures that pointers in the engine data area are always
	// properly aligned
	pr_edict_size += sizeof(void *) - 1;
	pr_edict_size &= ~(sizeof(void *) - 1);

#if !defined(SERVERONLY)
	// set the cl_playerclass value after sv_globals has been created
	if (sv_globals.cl_playerclass)
		*sv_globals.cl_playerclass = cl_playerclass.value;
#endif
#if !defined(H2W)
	PR_ScanJspSwitches ();
#endif
#if defined(H2W)
	// Zoid, find the spectator functions
	SpectatorConnect = SpectatorThink = SpectatorDisconnect = 0;

	if ((f = ED_FindFunction ("SpectatorConnect")) != NULL)
		SpectatorConnect = (func_t)(f - pr_functions);
	if ((f = ED_FindFunction ("SpectatorThink")) != NULL)
		SpectatorThink = (func_t)(f - pr_functions);
	if ((f = ED_FindFunction ("SpectatorDisconnect")) != NULL)
		SpectatorDisconnect = (func_t)(f - pr_functions);
#endif
}


/*
===============
PR_Init
===============
*/
void PR_Init (void)
{
#ifdef H2W
	extern cvar_t	sv_gameplayfix_random;	/* pr_cmds.c */
#else
	int	i;
#endif

	Cmd_AddCommand ("edict", ED_PrintEdict_f);
	Cmd_AddCommand ("edicts", ED_PrintEdicts);
	Cmd_AddCommand ("edictcount", ED_Count);
	Cmd_AddCommand ("profile", PR_Profile_f);

	Cvar_RegisterVariable (&max_temp_edicts);
#ifdef H2W
	/* Hexen II registers these in SV_Init. */
	Cvar_RegisterVariable (&sv_gameplayfix_random);
	Cvar_RegisterVariable (&pr_checkextension);
#else
	Cvar_RegisterVariable (&sv_gamecode);
	Cvar_RegisterVariable (&sv_skullblinkcooldown);
	Cvar_RegisterVariable (&nomonsters);
	Cvar_RegisterVariable (&sv_enttrace);
	Cmd_AddCommand ("sv_entfire", SV_EntFire_f);
	Cmd_AddCommand ("sv_entempty", SV_EntEmpty_f);
	Cvar_RegisterVariable (&gamecfg);
	Cvar_RegisterVariable (&savedgamecfg);
	Cvar_RegisterVariable (&scratch1);
	Cvar_RegisterVariable (&scratch2);
	Cvar_RegisterVariable (&scratch3);
	Cvar_RegisterVariable (&scratch4);
	Cvar_RegisterVariable (&saved1);
	Cvar_RegisterVariable (&saved2);
	Cvar_RegisterVariable (&saved3);
	Cvar_RegisterVariable (&saved4);
	for (i = 0; i < (int)(sizeof(pr_jsp_switches) / sizeof(pr_jsp_switches[0])); i++)
		Cvar_RegisterVariable (&pr_jsp_switches[i]);
	Cmd_AddCommand (PR_JSP_REGISTER_CMD, PR_RegisterJspSwitch_f);
#endif
}

/*
==================
PR_SaveVMState / PR_RestoreVMState

Save and restore all progs VM state for CSQC VM switching.
This allows a second QC VM to run without disturbing the server VM.
==================
*/
#ifdef PR_EXEC_LIVE
/* Derive sizes and offsets from the target's actual globals table. */
#define BIND(member, live) { &(live), offsetof(pr_vmstate_t, member), sizeof(live) }
static const pr_binding_t image_bindings[] = {
	BIND(progs, progs),
	BIND(functions, pr_functions),
	BIND(statements, pr_statements),
	BIND(globals, pr_globals),
	BIND(sv_globals, sv_globals),
	BIND(edict_size, pr_edict_size),
	BIND(is_v6, is_progs_v6),
	BIND(crc, pr_crc),
	BIND(strings, pr_strings),
	BIND(stringssize, pr_stringssize),
	BIND(knownstrings, pr_knownstrings),
	BIND(maxknownstrings, pr_maxknownstrings),
	BIND(numknownstrings, pr_numknownstrings),
	BIND(fielddefs, pr_fielddefs),
	BIND(globaldefs, pr_globaldefs),
	BIND(builtins, pr_builtins),
	BIND(numbuiltins, pr_numbuiltins),
	BIND(xfunction, pr_xfunction),
	BIND(xstatement, pr_xstatement),
	BIND(argc, pr_argc),
	BIND(trace, pr_trace),
};
#undef BIND
#endif

void PR_SaveVMState (pr_vmstate_t *state)
{
#ifdef PR_EXEC_LIVE
	VM_TransferImage (state, image_bindings, sizeof(image_bindings) / sizeof(*image_bindings), 0);
#else
	state->progs = progs;
	state->functions = pr_functions;
	state->statements = pr_statements;
	state->globals = pr_globals;
	state->sv_globals = sv_globals;
	state->edict_size = pr_edict_size;
	state->is_v6 = is_progs_v6;
	state->crc = pr_crc;
	state->strings = pr_strings;
	state->stringssize = pr_stringssize;
	state->knownstrings = pr_knownstrings;
	state->maxknownstrings = pr_maxknownstrings;
	state->numknownstrings = pr_numknownstrings;
	state->fielddefs = pr_fielddefs;
	state->globaldefs = pr_globaldefs;
	state->builtins = pr_builtins;
	state->numbuiltins = pr_numbuiltins;
	state->xfunction = pr_xfunction;
	state->xstatement = pr_xstatement;
	state->argc = pr_argc;
	state->trace = pr_trace;
#endif
}

void PR_RestoreVMState (const pr_vmstate_t *state)
{
#ifdef PR_EXEC_LIVE
	VM_TransferImage ((void *)state, image_bindings, sizeof(image_bindings) / sizeof(*image_bindings), 1);
#else
	progs = state->progs;
	pr_functions = state->functions;
	pr_statements = state->statements;
	pr_globals = state->globals;
	sv_globals = state->sv_globals;
	pr_edict_size = state->edict_size;
	is_progs_v6 = state->is_v6;
	pr_crc = state->crc;
	pr_strings = state->strings;
	pr_stringssize = state->stringssize;
	pr_knownstrings = state->knownstrings;
	pr_maxknownstrings = state->maxknownstrings;
	pr_numknownstrings = state->numknownstrings;
	pr_fielddefs = state->fielddefs;
	pr_globaldefs = state->globaldefs;
	pr_builtins = state->builtins;
	pr_numbuiltins = state->numbuiltins;
	pr_xfunction = state->xfunction;
	pr_xstatement = state->xstatement;
	pr_argc = state->argc;
	pr_trace = state->trace;
#endif
}

//===========================================================================


edict_t *EDICT_NUM(int n)
{
	/* sv.edicts holds sv_max_edicts, not MAX_EDICTS: bounding by the macro
	 * let any max_edicts below the ceiling read past the allocation
	 * (GitHub #411).  HexenWorld keeps sv_max_edicts too. */
	if (n < 0 || n >= sv_max_edicts)
		Host_Error ("%s: bad number %i", __thisfunc__, n);
	return (edict_t *)((byte *)sv.edicts + (n)*pr_edict_size);
}

int NUM_FOR_EDICT(edict_t *e)
{
	int		b;

	b = (byte *)e - (byte *)sv.edicts;
	b = b / pr_edict_size;

	if (b < 0 || b >= sv.num_edicts)
	{
		if (!RemoveBadReferences)
		{
			Con_DPrintf ("%s: bad pointer, Class: %s Field: %s, Index %d, Total %d\n",
					__thisfunc__, class_name, field_name, b, sv.num_edicts);
		}
		return 0;
	}
	if (e->free && RemoveBadReferences)
	{
	//	Con_DPrintf ("%s: freed edict, Class: %s Field: %s, Index %d, Total %d\n",
	//			__thisfunc__, class_name, field_name, b, sv.num_edicts);
		return 0;
	}
	return b;
}

//===========================================================================


#define	PR_STRING_ALLOCSLOTS	256

/* libc realloc, not Z_Realloc: Z_Realloc frees first, and the block
 * Z_TagMalloc hands back can start earlier and get its split header written
 * into old slots before they are copied (GitHub #488, QuakeSpasm e1c94a0).
 * The new slots must be zeroed by hand: PR_AllocString hunts for NULLs. */
static void PR_AllocStringSlots (int capacity)
{
	const int old_maxknownstrings = pr_maxknownstrings;
	pr_maxknownstrings = capacity;
	Sys_DPrintf("%s: realloc'ing for %d slots\n", __thisfunc__, pr_maxknownstrings);
	pr_knownstrings = (const char **) realloc ((void *)pr_knownstrings, pr_maxknownstrings * sizeof(char *));
	if (!pr_knownstrings)
		Sys_Error ("%s: failed for %d slots", __thisfunc__, pr_maxknownstrings);
	memset ((void *)(pr_knownstrings + old_maxknownstrings), 0,
		(pr_maxknownstrings - old_maxknownstrings) * sizeof(char *));
}

/* A poll must return to C before a failed lookup can abort the host. */
#ifndef PR_EXEC_LIVE
static
#endif
const char *VM_TryString (int num)
{
#ifdef PR_EXEC_LIVE
	vm_strings_t table = PR_StringTable ();
	return VM_StringAt (&table, num);
#else
	if (num >= 0 && num < pr_stringssize)
		return pr_strings + num;
	if (num < 0 && num >= -pr_numknownstrings)
		return pr_knownstrings[-1 - num];
	return NULL;
#endif
}

const char *PR_GetString (int num)
{
	const char *s = VM_TryString (num);

	if (s)
		return s;
	if (num < 0 && num >= -pr_numknownstrings)
		Host_Error ("%s: attempt to get a non-existant string %d\n", __thisfunc__, num);
	Host_Error ("%s: invalid string offset %d\n", __thisfunc__, num);
}

int PR_SetEngineString (const char *s)
{
#ifdef PR_EXEC_LIVE
	vm_strings_t table = PR_StringTable ();
	vm_slot_t slot = VM_EngineString (&table, pr_maxknownstrings, s);
	if (!slot.capacity)
		return slot.handle;
	DEBUG_Printf ("%s: new engine string %p\n", __thisfunc__, s);
	if (slot.capacity != pr_maxknownstrings)
		PR_AllocStringSlots (slot.capacity);
	pr_numknownstrings++;
	return VM_StoreString (pr_knownstrings, slot.handle, s, NULL);
#else
	int		i;

	if (!s)
		return 0;
#if 0	/* can't: sv.model_precache & sv.sound_precache points to pr_strings */
	if (s >= pr_strings && s <= pr_strings + pr_stringssize)
		Host_Error ("%s: \"%s\" is in pr_strings area\n", __thisfunc__, s);
#else
	if (s >= pr_strings && s <= pr_strings + pr_stringssize - 2)
		return (int)(s - pr_strings);
#endif
	for (i = 0; i < pr_numknownstrings; i++)
	{
		if (pr_knownstrings[i] == s)
			return -1 - i;
	}
	// new unknown engine string
	DEBUG_Printf ("%s: new engine string %p\n", __thisfunc__, s);
#if 0
	for (i = 0; i < pr_numknownstrings; i++)
	{
		if (!pr_knownstrings[i])
			break;
	}
#endif
//	if (i >= pr_numknownstrings)
//	{
		if (i >= pr_maxknownstrings)
			PR_AllocStringSlots (pr_maxknownstrings + PR_STRING_ALLOCSLOTS);
		pr_numknownstrings++;
//	}
	pr_knownstrings[i] = s;
	return -1 - i;
#endif
}

int PR_AllocString (int size, char **ptr)
{
#ifdef PR_EXEC_LIVE
	vm_strings_t table = PR_StringTable ();
	vm_slot_t slot = VM_AllocString (&table, pr_maxknownstrings, size);
	if (!slot.capacity)
		return slot.handle;
	if (slot.capacity != pr_maxknownstrings)
		PR_AllocStringSlots (slot.capacity);
	/* The count advances before hunk allocation, even when reusing a hole. */
	pr_numknownstrings++;
	return VM_StoreString (pr_knownstrings, slot.handle, Hunk_AllocName (size, "string"), ptr);
#else
	int		i;

	if (!size)
		return 0;
	for (i = 0; i < pr_numknownstrings; i++)
	{
		if (!pr_knownstrings[i])
			break;
	}
//	if (i >= pr_numknownstrings)
//	{
		if (i >= pr_maxknownstrings)
			PR_AllocStringSlots (pr_maxknownstrings + PR_STRING_ALLOCSLOTS);
		pr_numknownstrings++;
//	}
	pr_knownstrings[i] = (char *)Hunk_AllocName(size, "string");
	if (ptr)
		*ptr = (char *) pr_knownstrings[i];
	return -1 - i;
#endif
}


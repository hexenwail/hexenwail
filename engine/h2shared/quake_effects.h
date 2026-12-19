/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * quake_effects.h -- the 2021 Quake rerelease's quad and pent lights (#1291)
 *
 * The rerelease's progs sets effects 16 (EF_QUADLIGHT) and 32
 * (EF_PENTALIGHT) on a player with the Quad Damage or the Pentagram, and
 * defines 64 (EF_CANDLELIGHT).  Ironwail (d5979e28) draws 16 as a blue and
 * 32 as a red light, and only for the rerelease's progs: PR_FindSupportedEffects
 * keeps those three bits only when the progs defines EF_QUADLIGHT 16 and
 * EF_PENTLIGHT or EF_PENTALIGHT 32, and SV_WriteEntitiesToClient sends
 * every other progs' effects with them masked off (Arcane Dimensions uses
 * 32 for its explosions).  Its client never draws 64.
 *
 * Hexen II's client reads the same bits as EF_DARKLIGHT, EF_DARKFIELD and
 * EF_LIGHT, and the effects byte has no bit to spare, so which reading
 * applies is decided by entity:
 *
 *  - The server sends a Quake-image entity's effects with 16, 32 and 64
 *    masked, as Ironwail does, except 16 and 32 from the rerelease's progs
 *    on an entity the client knows to be Quake's (QuakeEffects_Wire).
 *  - The client knows that of every entity in pure Quake, where all of them
 *    are Quake's, and of the players in the quake-player mode, where only
 *    they run Quake's code (QuakeEffects_ClientLights).  There it draws 16
 *    and 32 as Ironwail's lights; everywhere else they keep Hexen II's
 *    meaning, so Hexen II entities in the cross and quake-player modes are
 *    unchanged.
 *
 * Header-only and engine-free, so tools/test_quake_effects.py compiles it.
 */
#ifndef QUAKE_EFFECTS_H
#define QUAKE_EFFECTS_H

#define	QEX_EF_QUADLIGHT	16
#define	QEX_EF_PENTALIGHT	32
#define	QEX_EF_CANDLELIGHT	64
#define	QEX_EF_ALL		(QEX_EF_QUADLIGHT | QEX_EF_PENTALIGHT | QEX_EF_CANDLELIGHT)

/* Values of the FS_QUAKE_* modes of quakefs.h. */
#define	QEX_MODE_PROGS		2
#define	QEX_MODE_PLAYER		4

/* Whether the client draws 16 and 32 on entity `entnum' as the rerelease's
 * quad and pent lights in Quake mode `mode'. */
static inline int QuakeEffects_ClientLights (int mode, int entnum, int maxclients)
{
	if (mode == QEX_MODE_PROGS)
		return entnum > 0;
	if (mode == QEX_MODE_PLAYER)
		return entnum >= 1 && entnum <= maxclients;
	return 0;
}

/* The effects a Quake-image entity sends: Ironwail's mask, where `qex' is
 * whether the Quake image is the rerelease's (its PR_FindSupportedEffects)
 * and `drawn' whether the client draws the lights on this entity
 * (QuakeEffects_ClientLights).  64 never goes out: Ironwail's client does
 * not draw it, and Hexen II's would draw a torch. */
static inline int QuakeEffects_Wire (int effects, int qex, int drawn)
{
	int keep = qex && drawn ? QEX_EF_QUADLIGHT | QEX_EF_PENTALIGHT : 0;

	return effects & ~(QEX_EF_ALL & ~keep);
}

#endif	/* QUAKE_EFFECTS_H */

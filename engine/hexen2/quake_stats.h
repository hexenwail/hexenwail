/*
 * quake_stats.h -- the stats Quake's status bar reads, and how a Quake
 * player's entity fills them (#997)
 *
 * Hexen II's svc_clientdata carries Hexen II's player state: mana, the
 * class stats, the artifact counts.  It has no slot for Quake's ammo, the
 * current-ammo counter or Quake's item bits.  So when the server runs
 * Quake's player code it sends these as svc_updatestat, on the reliable
 * channel and only when a value changes -- QuakeWorld's SV_UpdateClientStats
 * scheme.  Every Hexen II client already parses svc_updatestat into
 * cl.stats[], on every protocol from 18 up.
 *
 * The indices are Quake's own (Ironwail Quake/quakedef.h), plus STAT_ITEMS
 * at QuakeWorld's 15 -- the same index engine/hexenworld/shared/quakedef.h
 * uses -- because NetQuake sent items inside svc_clientdata.  STAT_QUAKEHUD
 * is ours: a server that sends it as 1 runs Quake's player code, so the
 * client draws Quake's HUD (sbar_quake.c) and reads svc_intermission and
 * svc_finale in Quake's format.  cl.stats[] is cleared with the rest of cl
 * on every server signon, so a Hexen II map that follows never inherits it.
 *
 * Values are cut to the width Quake's protocol 15 gave them (health a short,
 * ammo a byte) so the HUD shows exactly what Quake's would.
 *
 * sv_quakestats.rs writes these indices; the C HUD reads them here.
 */
#ifndef H2_QUAKE_STATS_H
#define H2_QUAKE_STATS_H

#define	STAT_HEALTH		0
#define	STAT_AMMO		3
#define	STAT_SHELLS		6
#define	STAT_NAILS		7
#define	STAT_ROCKETS		8
#define	STAT_CELLS		9
#define	STAT_ACTIVEWEAPON	10
#define	STAT_ITEMS		15
#define	STAT_QUAKEHUD		31

/* STAT_QUAKEHUD's values.  The bar is Quake's in both; what differs is
 * whose world sends the intermission.  On Hexen II's maps (-quakeplayer,
 * #1174) Hexen II's gamecode does, in Hexen II's format, with Hexen II's
 * screens. */
#define	QHUD_QUAKE		1	/* Quake's player code on Quake's maps */
#define	QHUD_HEXEN2_WORLD	2	/* the Quake player on Hexen II's maps */

#endif	/* H2_QUAKE_STATS_H */

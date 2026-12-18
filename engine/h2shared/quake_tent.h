/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * quake_tent.h -- temp entities raised by Quake's gamecode (#1213)
 *
 * A temp entity's sound is played by the client, so #1168's rule (every
 * sound from its source's game) needs the client to know which game raised
 * it.  When Quake's code writes svc_temp_entity followed by one of the
 * types below, the server sends the type as QUAKE_TENT_BASE + type, and the
 * client plays Quake's files for it ("quake:" names, quake_sound.h).  Hexen
 * II's code, Hexen II maps and HexenWorld never send these values, so no
 * existing stream changes.  A Quake mode is only playable by this engine's
 * client (it needs the Quake PAK), which is why private values are safe
 * there without a protocol bump.
 *
 * TE_TAREXPLOSION is included although Hexen II's client never knew it:
 * Quake's tarbaby sends it, and an unknown type left its coordinates
 * unread.  Header-only and engine-free for engine/tests/quake_tent_test.c.
 */
#ifndef QUAKE_TENT_H
#define QUAKE_TENT_H

#define	QUAKE_TENT_BASE		128

/* Quake's ids (Ironwail Quake/protocol.h), the same values in Hexen II */
#define	QTE_SPIKE		0
#define	QTE_SUPERSPIKE		1
#define	QTE_EXPLOSION		3
#define	QTE_TAREXPLOSION	4
#define	QTE_WIZSPIKE		7
#define	QTE_KNIGHTSPIKE		8

/* the types whose client side plays a sound (or, for the tarbaby, that
 * Hexen II's client cannot parse) */
static inline int QuakeTEnt_Sounds (int type)
{
	return type == QTE_SPIKE || type == QTE_SUPERSPIKE || type == QTE_EXPLOSION ||
		type == QTE_TAREXPLOSION || type == QTE_WIZSPIKE || type == QTE_KNIGHTSPIKE;
}

/* server: the type byte to send for a type Quake's code wrote */
static inline int QuakeTEnt_ToWire (int type)
{
	return QuakeTEnt_Sounds (type) ? QUAKE_TENT_BASE + type : type;
}

/* client: the type off the wire, and whether Quake's code raised it */
static inline int QuakeTEnt_FromWire (int wire, int *quake)
{
	*quake = wire >= QUAKE_TENT_BASE && QuakeTEnt_Sounds (wire - QUAKE_TENT_BASE);
	return *quake ? wire - QUAKE_TENT_BASE : wire;
}

#endif	/* QUAKE_TENT_H */

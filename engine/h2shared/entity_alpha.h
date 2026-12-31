/* SPDX-License-Identifier: GPL-2.0-or-later
 * Entity alpha encoding from the Hexen II and HexenWorld protocols.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Alpha encoding by John Fitzgibbons (FitzQuake).
 */
#ifndef H2_ENTITY_ALPHA_H
#define H2_ENTITY_ALPHA_H

/* Only the negotiated Hexenwail protocols use bit 20 for alpha. */
#define U_ALPHA			(1<<20)

#ifndef CLAMP
#define CLAMP(minval,x,maxval) ((x) < (minval) ? (minval) : ((x) > (maxval) ? (maxval) : (x)))
#endif

/* Zero-initialized entities inherit the default, not invisibility. */
#define ENTALPHA_DEFAULT	0
#define ENTALPHA_ZERO		1
#define ENTALPHA_ONE		255
#define ENTALPHA_ENCODE(a)	(((a)==0)?ENTALPHA_DEFAULT:Q_rint(CLAMP(1,(a)*254.0f+1,255)))
#define ENTALPHA_DECODE(a)	(((a)==ENTALPHA_DEFAULT)?1.0f:((float)(a)-1)/(254))

#endif /* H2_ENTITY_ALPHA_H */

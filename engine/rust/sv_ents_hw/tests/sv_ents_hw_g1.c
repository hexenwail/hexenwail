/*
 * sv_ents_hw_g1.c -- the C original of HexenWorld's fat PVS and packed
 * missile and raven updates, moved verbatim out of
 * engine/hexenworld/server/sv_ents.c: SV_AddToFatPVS, SV_FatPVS,
 * SV_AddMissileUpdate, SV_EmitMissileUpdate, SV_EmitRavenUpdate and
 * SV_EmitPackedEntities, with the file-scope state they keep and the
 * commented-out nail code that sat among them.  The differential harness
 * beside this file includes it; no engine target compiles it.  The engine's
 * implementation is engine/rust/src/sv_ents_hw.rs (#469 slice G1).
 *
 * (from sv_ents.c -- server entities handling)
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

/* sv_ents.c's own include, quakedef.h, comes from the harness, and so do sv,
 * the model indices and the engine functions these call. */

/*
=============================================================================

The PVS must include a small area around the client to allow head bobbing
or other small motion on the client side.  Otherwise, a bob might cause an
entity that should be visible to not show up, especially when the bob
crosses a waterline.

=============================================================================
*/

static int	fatbytes;
static byte	fatpvs[MAX_MAP_LEAFS/8];

static void SV_AddToFatPVS (vec3_t org, mnode_t *node)
{
	int		i;
	byte	*pvs;
	mplane_t	*plane;
	float	d;

	while (1)
	{
	// if this is a leaf, accumulate the pvs bits
		if (node->contents < 0)
		{
			if (node->contents != CONTENTS_SOLID)
			{
				pvs = Mod_LeafPVS ( (mleaf_t *)node, sv.worldmodel);
				for (i = 0; i < fatbytes; i++)
					fatpvs[i] |= pvs[i];
			}
			return;
		}

		plane = node->plane;
		d = DotProduct (org, plane->normal) - plane->dist;
		if (d > 8)
			node = node->children[0];
		else if (d < -8)
			node = node->children[1];
		else
		{	// go down both
			SV_AddToFatPVS (org, node->children[0]);
			node = node->children[1];
		}
	}
}

/*
=============
SV_FatPVS

Calculates a PVS that is the inclusive or of all leafs within 8 pixels of the
given point.
=============
*/
static byte *SV_FatPVS (vec3_t org)
{
	fatbytes = (sv.worldmodel->numleafs+31)>>3;
	memset (fatpvs, 0, fatbytes);
	SV_AddToFatPVS (org, sv.worldmodel->nodes);
	return fatpvs;
}

//=============================================================================
/*
// because there can be a lot of nails, there is a special
// network protocol for them

	RDM: changed to use packed missiles, this code left here in case we
	decide to pack missiles which require a velocity as well

#define	MAX_NAILS	32
edict_t	*nails[MAX_NAILS];
int		numnails;

extern	int	sv_nailmodel, sv_supernailmodel, sv_playermodel[MAX_PLAYER_CLASS];

qboolean SV_AddNailUpdate (edict_t *ent)
{
	if (ent->v.modelindex != sv_nailmodel
		&& ent->v.modelindex != sv_supernailmodel)
		return false;
	if (numnails == MAX_NAILS)
		return true;
	nails[numnails] = ent;
	numnails++;
	return true;
}

void SV_EmitNailUpdate (sizebuf_t *msg)
{
	byte	bits[6];	// [48 bits] xyzpy 12 12 12 4 8 
	int		n, i;
	edict_t	*ent;
	int		x, y, z, p, yaw;

	if (!numnails)
		return;

	MSG_WriteByte (msg, svc_nails);
	MSG_WriteByte (msg, numnails);

	for (n = 0; n < numnails; n++)
	{
		ent = nails[n];
		x = (int)(ent->v.origin[0] + 4096) >> 1;
		y = (int)(ent->v.origin[1] + 4096) >> 1;
		z = (int)(ent->v.origin[2] + 4096) >> 1;
		p = (int)(16 * ent->v.angles[0] / 360) & 15;
		yaw = (int)(256 * ent->v.angles[1] / 360) & 255;

		bits[0] = x;
		bits[1] = (x>>8) | (y<<4);
		bits[2] = (y>>4);
		bits[3] = z;
		bits[4] = (z>>8) | (p<<4);
		bits[5] = yaw;

		for (i = 0; i < 6; i++)
			MSG_WriteByte (msg, bits[i]);
	}
}
*/

#define	MAX_MISSILES	32
static	edict_t	*missiles[MAX_MISSILES];
static	edict_t	*ravens[MAX_MISSILES];
static	edict_t	*raven2s[MAX_MISSILES];
static	int	nummissiles, numravens, numraven2s;
extern	int	sv_magicmissmodel, sv_playermodel[MAX_PLAYER_CLASS], sv_ravenmodel, sv_raven2model;

static qboolean SV_AddMissileUpdate (edict_t *ent)
{
	if (ent->v.modelindex == sv_magicmissmodel)
	{
		if (nummissiles == MAX_MISSILES)
			return true;
		missiles[nummissiles] = ent;
		nummissiles++;
		return true;
	}
	if (ent->v.modelindex == sv_ravenmodel)
	{
		if (numravens == MAX_MISSILES)
			return true;
		ravens[numravens] = ent;
		numravens++;
		return true;
	}
	if (ent->v.modelindex == sv_raven2model)
	{
		if (numraven2s == MAX_MISSILES)
			return true;
		raven2s[numraven2s] = ent;
		numraven2s++;
		return true;
	}
	return false;
}

static void SV_EmitMissileUpdate (sizebuf_t *msg)
{
	byte	bits[5];	// [40 bits] xyz type 12 12 12 4
	int		n, i;
	edict_t	*ent;
	int		x, y, z, type;

	if (!nummissiles)
		return;

	MSG_WriteByte (msg, svc_packmissile);
	MSG_WriteByte (msg, nummissiles);

	for (n = 0; n < nummissiles; n++)
	{
		ent = missiles[n];
		x = (int)(ent->v.origin[0] + 4096) >> 1;
		y = (int)(ent->v.origin[1] + 4096) >> 1;
		z = (int)(ent->v.origin[2] + 4096) >> 1;
		if (fabs(ent->v.scale - 0.1) < 0.05)
			type = 1;	//assume ice mace
		else
			type = 2;	//assume magic missile

		bits[0] = x;
		bits[1] = (x>>8) | (y<<4);
		bits[2] = (y>>4);
		bits[3] = z;
		bits[4] = (z>>8) | (type<<4);

		for (i = 0; i < 5; i++)
			MSG_WriteByte (msg, bits[i]);
	}
}

static void SV_EmitRavenUpdate (sizebuf_t *msg)
{
	byte	bits[6];	// [48 bits] xyzpy 12 12 12 4 8
	int		n, i;
	edict_t	*ent;
	int		x, y, z, p, yaw, frame;

	if ((!numravens) && (!numraven2s))
		return;

	MSG_WriteByte (msg, svc_nails);	//svc nails overloaded for ravens
	MSG_WriteByte (msg, numravens);

	for (n = 0; n < numravens; n++)
	{
		ent = ravens[n];
		x = (int)(ent->v.origin[0] + 4096) >> 1;
		y = (int)(ent->v.origin[1] + 4096) >> 1;
		z = (int)(ent->v.origin[2] + 4096) >> 1;
		p = (int)(16 * ent->v.angles[0] / 360) & 15;
		frame = (int)(ent->v.frame) & 7;
		yaw = (int)(32 * ent->v.angles[1] / 360) & 31;

		bits[0] = x;
		bits[1] = (x>>8) | (y<<4);
		bits[2] = (y>>4);
		bits[3] = z;
		bits[4] = (z>>8) | (p<<4);
		bits[5] = yaw | (frame<<5);

		for (i = 0; i < 6; i++)
			MSG_WriteByte (msg, bits[i]);
	}
	MSG_WriteByte (msg, numraven2s);

	for (n = 0; n < numraven2s; n++)
	{
		ent = raven2s[n];
		x = (int)(ent->v.origin[0] + 4096) >> 1;
		y = (int)(ent->v.origin[1] + 4096) >> 1;
		z = (int)(ent->v.origin[2] + 4096) >> 1;
		p = (int)(16 * ent->v.angles[0] / 360) & 15;
		yaw = (int)(256 * ent->v.angles[1] / 360) & 255;

		bits[0] = x;
		bits[1] = (x>>8) | (y<<4);
		bits[2] = (y>>4);
		bits[3] = z;
		bits[4] = (z>>8) | (p<<4);
		bits[5] = yaw;

		for (i = 0; i < 6; i++)
			MSG_WriteByte (msg, bits[i]);
	}
}

static void SV_EmitPackedEntities(sizebuf_t *msg)
{
	SV_EmitMissileUpdate(msg);
	SV_EmitRavenUpdate(msg);
}

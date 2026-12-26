/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 * Private C side of rust/src/pr_effects.rs. */
#ifndef PR_EFFECTS_H
#define PR_EFFECTS_H

int VM_EffectPrecache (const char *name, const char *const *names, int first, int count);
int VM_EffectSlot (float raw, int count, void *slots, size_t stride, size_t kind,
		   const float *expected, int end);
void VM_EndEffect (sizebuf_t *msg, int opcode, int index);

#ifdef H2W
_Static_assert (CLASS_DEMON == 5 && CLASS_PALADIN == 1, "VM_HWClass");
_Static_assert (svc_updatepclass == 74 && svc_updatesiegeinfo == 76 && svc_updatesiegeteam == 77,
		"HW class and Siege messages");
_Static_assert (sizeof(client_state_t) == sizeof(int), "VM_UpdateSiegeInfo state");
float VM_HWClass (float requested, int siege_mode, int siege_fields);
void VM_WriteClass (sizebuf_t *msg, int slot, int playerclass, float level);
void VM_WriteSiegeTeam (sizebuf_t *msg, int slot, int team);
void VM_UpdateSiegeInfo (void *clients, size_t count, size_t stride, size_t state,
			 int connected, size_t message, float time, float frags);

_Static_assert (svc_turn_effect == 62 && svc_update_effect == 63, "HW effect messages");
void VM_TurnEffect (sizebuf_t *msg, int index, float time, float *origin, float *velocity,
		    const float *pos, const float *dir);
typedef struct {
	size_t owner, material, state, active, turned, vel, origin, missile_angle, missile_origin;
} pr_effect_fields_t;
/* A nonzero return requests a fallible host edict lookup before the final short. */
int VM_UpdateEffect (sizebuf_t *msg, int index, const pr_effect_fields_t *fields,
		     void *slot, int kind, const float *parm2);
void VM_EffectEntity (sizebuf_t *msg, int entity);
#endif
#endif

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Fallible host-callback ABI, harness-only (#1669). A nonzero result means
 * the call was cancelled; output parameters must remain untouched. */
#ifndef CALLBACK_TEST_H
#define CALLBACK_TEST_H
#include "quakedef.h"

int World_TryLinkEdict(edict_t *ent, qboolean touch_triggers);
int Move_TryStep(edict_t *ent, vec3_t move, qboolean relink, qboolean noenemy, qboolean set_trace, int *result);
int Move_TryMoveToGoal(void);
int Move_TryPursueGoal(edict_t *ent, edict_t *enemy, float dist, int visible, const float *destination, int *result);
int Phys_TryRunThink(edict_t *ent, int *result);
int Phys_TryImpact(edict_t *e1, edict_t *e2);
int Phys_TryFlyMove(edict_t *ent, float time, trace_t *steptrace, int *result);
int Phys_TryPushEntity(edict_t *ent, const vec3_t push, trace_t *result);
#endif

/*
 * cl_muzzle.h -- your own new missiles drawn from the gun, GitHub #567
 *
 * Purely cosmetic and client-side: see cl_muzzle.c.
 */
#ifndef H2_CL_MUZZLE_H
#define H2_CL_MUZZLE_H

void CL_Muzzle_Init (void);
void CL_Muzzle_Clear (void);

/* The attack bit went to the server (CL_GetButtonBits). */
void CL_Muzzle_Attack (void);

/* svc_clear_edicts removed slot num; CL_ParseUpdate asks, once, whether it
 * was removed since its last update. */
void CL_Muzzle_Removed (int num);
qboolean CL_Muzzle_TakeRemoved (int num);
/* CL_ParseUpdate: slot num holds an entity the client did not have. */
void CL_Muzzle_NewEntity (int num);
/* CL_ParseEffect: a client-simulated projectile effect was started. */
void CL_Muzzle_NewEffect (int idx, entity_t *ent);

/* CL_RelinkEntities: once before the entity loop, then per entity after its
 * origin is lerped and before its lights and trail.  trailstart is the
 * entity's previous origin on the way in and where its trail must start on
 * the way out.  False: leave the entity undrawn this frame. */
void CL_Muzzle_BeginFrame (void);
qboolean CL_Muzzle_Apply (entity_t *ent, vec3_t trailstart);
/* After CL_UpdateEffects has moved the effects. */
void CL_Muzzle_ApplyEffects (void);
/* V_RenderView, after this frame's view and gun are placed. */
void CL_Muzzle_ViewReady (void);

/* Demo rewind (cl_demo.c, GitHub #76). */
void CL_Muzzle_SaveState (demostate_t *s);
void CL_Muzzle_RestoreState (const byte **cur);

#endif	/* H2_CL_MUZZLE_H */

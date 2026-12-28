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

/* HexenWorld, under cl_muzzle_hw (#574); each returns at once with it 0.
 * CL_ParseHWEffect: effect idx was started.  CL_UpdateHWEffect and
 * CL_TurnHWEffect: the server is about to move ent, of effect idx.
 * HWCL_SendCmd: packet sequence went out.  HWCL_Frame: the server has
 * acknowledged packet ack. */
void CL_Muzzle_NewHWEffect (int idx);
void CL_Muzzle_HWEffectMoved (int idx, const entity_t *ent);
void CL_Muzzle_HWSent (int sequence);
void CL_Muzzle_HWAck (int ack);
/* HWCL_TEntEffect: a temp-entity flyer of TE type `type` was made in
 * explosion slot `slot` (allocation gen), drawn with ent, at origin, flying
 * at velocity.  HWCL_UpdateTempEntities, once it has moved that explosion to
 * origin (its real position) from oldorg: while it slides, origin and oldorg
 * become where it is drawn now and was drawn last frame, for its think's
 * trail and the entity, the real origin is left in real for the caller to
 * put back after the think, and the return is true. */
void CL_Muzzle_NewHWTEnt (int type, int slot, unsigned int gen, entity_t *ent,
			  const vec3_t origin, const vec3_t velocity);
qboolean CL_Muzzle_HWTEntSlide (int slot, unsigned int gen, entity_t *ent,
				vec3_t origin, vec3_t oldorg, vec3_t real);
/* HWCL_LinkPackedProjectiles: one server message's pooled flyers (its
 * svc_packmissile missiles, then its svc_nails ravens), handed over once
 * per message, before any is drawn; then, as entry `entry` is drawn with
 * ent, its origin set, ent is moved where the slide draws it. */
typedef struct
{
	vec3_t		origin;
	int		nails;		/* 0 svc_packmissile, 1 svc_nails */
	int		type;		/* the packed type, or the nails group */
	qmodel_t	*model;		/* what it is drawn with; may be NULL */
} mz_hwpooled_t;
void CL_Muzzle_HWPool (const mz_hwpooled_t *pooled, int count);
void CL_Muzzle_HWPoolSlide (int entry, entity_t *ent);
void CL_Muzzle_NewHWEntity (int num);
void CL_Muzzle_HWEntities (void);
/* CL_UpdateEffects: where ent's trail or particles go while it slides
 * (from and to are rewritten); 0 as given, 1 moved, -1 skip this frame. */
int CL_Muzzle_EffectTrail (const entity_t *ent, vec3_t from, vec3_t to);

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
/* The renderers, per entity: ent is a shot sliding from the gun in view and
 * still within the gun's reach, so it is drawn in the view model's depth
 * slice (GitHub #1197, MZ_InGunReach). */
qboolean CL_Muzzle_InGunSpace (const entity_t *ent);

/* Demo rewind (cl_demo.c, GitHub #76). */
#ifdef DEMO_ORACLE
void CL_Muzzle_SaveState (demostate_t *s);
void CL_Muzzle_RestoreState (const byte **cur);
#else
void CL_Muzzle_AfterRestore (void);
#endif

#endif	/* H2_CL_MUZZLE_H */

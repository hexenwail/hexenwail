/*
 * model.h -- header for model loading and caching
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

#ifndef H2_MODEL_H
#define H2_MODEL_H

#include "genmodel.h"
#include "spritegn.h"

/* MAX_SKIN_HEIGHT, MAXALIASVERTS and ALIAS_BASE_SIZE_RATIO deliberately are
 * NOT redefined here (alextnewman/hexenwail 0b1906add does, because its web
 * build has no software-renderer headers).  They belong to the rasterizer:
 * d_iface.h caps skin height at 480, which is the limit the restored skin
 * cache was written against, and r_local.h owns the rest. */
#define ALIAS_VERSION_H2	8
/* "IDP3".  Was ('3'<<24)+('D'<<16)+('M'<<8)+'M' -- "MMD3" -- so the switch in
 * model.c that refuses an .md3 never actually fired on one; an .md3 handed to
 * the software loader fell through to Mod_LoadBrushModel instead.  Corrected
 * alongside the GL-side loader (uhexen2-2ah9); the refusal here stands, the
 * classic rasterizer has no MD3 path. */
#define MD3_IDENT		(('3'<<24)+('P'<<16)+('D'<<8)+'I')

/*

d*_t structures are on-disk representations
m*_t structures are in-memory

*/

/*
==============================================================================

BRUSH MODELS

==============================================================================
*/


//
// in memory representation
//
// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct
{
	vec3_t		position;
} mvertex_t;

#define	SIDE_FRONT	0
#define	SIDE_BACK	1
#define	SIDE_ON		2


// plane_t structure
// !!! if this is changed, it must be changed in asm_i386.h too !!!
typedef struct mplane_s
{
	vec3_t	normal;
	float	dist;
	byte	type;			// for texture axis selection and fast side tests
	byte	signbits;		// signx + signy<<1 + signz<<1
	byte	pad[2];
} mplane_t;

typedef struct texture_s
{
	char		name[16];
	unsigned int	width, height;
	int		anim_total;		// total tenths in sequence ( 0 = no)
	int		anim_min, anim_max;	// time for this frame min <=time< max
	struct texture_s *anim_next;		// in the animation sequence
	struct texture_s *alternate_anims;	// bmodels in frmae 1 use these
	unsigned int	offsets[MIPLEVELS];	// four mip maps stored
	int		content_class;	// CONTENTS_WATER/LAVA/SLIME, 0=unknown
} texture_t;


#define	SURF_PLANEBACK		2
#define	SURF_DRAWSKY		4
#define SURF_DRAWSPRITE		8
#define SURF_DRAWTURB		0x10
#define SURF_DRAWTILED		0x20
#define SURF_DRAWBACKGROUND	0x40
#define SURF_TRANSLUCENT	0x80	/* r_edge.asm checks this */
#define SURF_DRAWBLACK		0x100
#define SURF_DRAWSOLID		0x200

// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct
{
	unsigned int	v[2];
	unsigned int	cachededgeoffset;
} medge_t;

typedef struct
{
	float		vecs[2][4];
	float		mipadjust;
	texture_t	*texture;
	int		flags;
} mtexinfo_t;

typedef struct msurface_s
{
	int		visframe;	// should be drawn when node is crossed

	int		dlightframe;
	unsigned int		dlightbits[4];	/* one bit per dlight, MAX_DLIGHTS bits; see DLIGHTBIT_* in client.h. uhexen2-liqz */
	const struct entity_s	*dlightent;	/* whose model space dlightbits' lights are measured in, NULL
					 * for the world: set by R_MarkLights with them, read by
					 * R_AddDynamicLights.  GitHub #495 */
	struct dlightmark_s	*dlightmarks;	/* when entities sharing a submodel marked it: which
					 * entity brought which light (r_dlightmark.c).  #496 */

	mplane_t	*plane;
	int		flags;

	int		firstedge;	// look up in model->surfedges[], negative numbers
	int		numedges;	// are backwards edges

// surface generation data
	struct surfcache_s	*cachespots[MIPLEVELS];

	int		texturemins[2];
	int		extents[2];

	mtexinfo_t	*texinfo;

// lighting info
	byte		styles[MAXLIGHTMAPS];
	byte		*samples;		// [numstyles*surfsize]
} msurface_t;

typedef struct mnode_s
{
// common with leaf
	int		contents;		// 0, to differentiate from leafs
	int		visframe;		// node needs to be traversed if current

	float		minmaxs[6];		// for bounding box culling

	struct mnode_s	*parent;

// node specific
	mplane_t	*plane;
	struct mnode_s	*children[2];	

	unsigned int	firstsurface;
	unsigned int	numsurfaces;
} mnode_t;


typedef struct mleaf_s
{
// common with node
	int		contents;		// wil be a negative contents number
	int		visframe;		// node needs to be traversed if current

	float		minmaxs[6];		// for bounding box culling

	struct mnode_s	*parent;

// leaf specific
	byte		*compressed_vis;
	struct efrag_s	*efrags;

	msurface_t	**firstmarksurface;
	int		nummarksurfaces;
	int		key;			// BSP sequence number for leaf's contents
	byte		ambient_sound_level[NUM_AMBIENTS];
} mleaf_t;

#ifdef ENABLE_BSP2
typedef dclipnode2_t	mclipnode_t;
#else
typedef dclipnode_t	mclipnode_t;
#endif

// !!! if this is changed, it must be changed in asm_i386.h too !!!
typedef struct
{
	mclipnode_t	*clipnodes;
	mplane_t	*planes;
	int		firstclipnode;
	int		lastclipnode;
	vec3_t		clip_mins;
	vec3_t		clip_maxs;
} hull_t;

#define HULL_IMPLICIT	0	// Choose the hull based on bounding box- like in Quake
#define HULL_POINT	1	// 0 0 0, 0 0 0
#define HULL_PLAYER	2	// '-16 -16 0', '16 16 56'
#define HULL_SCORPION	3	// '-24 -24 -20', '24 24 20'
#define HULL_CROUCH	4	// '-16 -16 0', '16 16 28'
#define HULL_HYDRA	5	// '-28 -28 -24', '28 28 24'
#define HULL_GOLEM	6	// ???,???

/*
==============================================================================

SPRITE MODELS

==============================================================================
*/


// FIXME: shorten these?
typedef struct mspriteframe_s
{
	short		width;
	short		height;
	//void		*pcachespot;	// remove?
	float		up, down, left, right;
	byte		pixels[4];
} mspriteframe_t;

typedef struct
{
	short		numframes;
	float		*intervals;
	mspriteframe_t	*frames[1];
} mspritegroup_t;

typedef struct
{
	spriteframetype_t	type;
	mspriteframe_t		*frameptr;
} mspriteframedesc_t;

typedef struct
{
	short			type;
	short			maxwidth;
	short			maxheight;
	short			numframes;
	float			beamlength;		// remove?
	//void			*cachespot;		// remove?
	mspriteframedesc_t	frames[1];
} msprite_t;


/*
==============================================================================

ALIAS MODELS

Alias models are position independent, so the cache manager can move them.
==============================================================================
*/

typedef struct
{
	aliasframetype_t	type;
	trivertx_t		bboxmin;
	trivertx_t		bboxmax;
	int			frame;
	char			name[16];
} maliasframedesc_t;

typedef struct
{
	aliasskintype_t		type;
	void			*pcachespot;
	int			skin;
} maliasskindesc_t;

typedef struct
{
	trivertx_t		bboxmin;
	trivertx_t		bboxmax;
	int			frame;
} maliasgroupframedesc_t;

typedef struct
{
	int			numframes;
	int			intervals;
	maliasgroupframedesc_t	frames[1];
} maliasgroup_t;

typedef struct
{
	int			numskins;
	int			intervals;
	maliasskindesc_t	skindescs[1];
} maliasskingroup_t;

// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct mtriangle_s {
	int			facesfront;
	unsigned short		vertindex[3];
	unsigned short		stindex[3];
} mtriangle_t;

typedef struct {
	int			model;
	int			stverts;
	int			skindesc;
	int			triangles;
	maliasframedesc_t	frames[1];
} aliashdr_t;

//===================================================================

//
// entity effects
//
#ifndef H2W /* see below for hexenworld */
#define	EF_BRIGHTFIELD			0x00000001
#endif
#define	EF_MUZZLEFLASH			0x00000002
#define	EF_BRIGHTLIGHT			0x00000004
#define	EF_DIMLIGHT			0x00000008
#define	EF_DARKLIGHT			0x00000010
#define	EF_DARKFIELD			0x00000020
#define	EF_LIGHT			0x00000040
#define	EF_NODRAW			0x00000080

#ifdef H2W
/* The only difference between Raven's hw-0.15 binary release and the
 * later HexenC source release is the EF_BRIGHTFIELD and EF_ONFIRE values:
 * the original binary releases had them as 1 and 1024 respectively, but
 * the later hcode src releases have them flipped: EF_BRIGHTFIELD = 1024
 * and EF_ONFIRE = 1, which is a BIG BOO BOO. (On the other hand, Siege
 * binary and source releases have EF_BRIGHTFIELD and EF_ONFIRE values as
 * 1 and 1024, which makes the mess even messier.. Sigh..)
 * The hexenworld engine src release also have EF_BRIGHTFIELD as 1024 and
 * EF_ONFIRE as 1, therefore uHexen2 sticks to those values.
 */
#define	EF_ONFIRE			0x00000001
#define	EF_BRIGHTFIELD			0x00000400
#define	EF_POWERFLAMEBURN		0x00000800
#define	EF_UPDATESOUND			0x00002000

#define	EF_POISON_GAS			0x00200000
#define	EF_ACIDBLOB			0x00400000
//#define	EF_PURIFY2_EFFECT		0x00200000
//#define	EF_AXE_EFFECT			0x00400000
//#define	EF_SWORD_EFFECT			0x00800000
//#define	EF_TORNADO_EFFECT		0x01000000
#define	EF_ICESTORM_EFFECT		0x02000000
//#define	EF_ICEBALL_EFFECT		0x04000000
//#define	EF_METEOR_EFFECT		0x08000000
#define	EF_HAMMER_EFFECTS		0x10000000
#define	EF_BEETLE_EFFECTS		0x20000000
#endif /* H2W */

//===================================================================

//
// Whole model
//

typedef enum {mod_brush, mod_sprite, mod_alias} modtype_t;

/* EF_ changes must also be made in both model.h and gl_model.h
   and you MUST check with the constants in gamecode, as well. */

#define	EF_ROCKET		(1 << 0 )	/* leave a trail				*/
#define	EF_GRENADE		(1 << 1 )	/* leave a trail				*/
#define	EF_GIB			(1 << 2 )	/* leave a trail				*/
#define	EF_ROTATE		(1 << 3 )	/* rotate (bonus items)				*/
#define	EF_TRACER		(1 << 4 )	/* green split trail				*/
#define	EF_ZOMGIB		(1 << 5 )	/* small blood trail				*/
#define	EF_TRACER2		(1 << 6 )	/* orange split trail + rotate			*/
#define	EF_TRACER3		(1 << 7 )	/* purple trail					*/
#define	EF_FIREBALL		(1 << 8 )	/* Yellow transparent trail in all directions	*/
#define	EF_ICE			(1 << 9 )	/* Blue-white transparent trail, with gravity	*/
#define	EF_MIP_MAP		(1 << 10)	/* This model has mip-maps			*/
#define	EF_SPIT			(1 << 11)	/* Black transparent trail with negative light	*/
#define	EF_TRANSPARENT		(1 << 12)	/* Transparent sprite				*/
#define	EF_SPELL		(1 << 13)	/* Vertical spray of particles			*/
#define	EF_HOLEY		(1 << 14)	/* Solid model with color 0			*/
#define	EF_SPECIAL_TRANS	(1 << 15)	/* Translucency through the particle table	*/
#define	EF_FACE_VIEW		(1 << 16)	/* Poly Model always faces you			*/
#define	EF_VORP_MISSILE		(1 << 17)	/* leave a trail at top and bottom of model	*/
#define	EF_SET_STAFF		(1 << 18)	/* slowly move up and left/right		*/
#define	EF_MAGICMISSILE		(1 << 19)	/* a trickle of blue/white particles with gravity	*/
#define	EF_BONESHARD		(1 << 20)	/* a trickle of brown particles with gravity		*/
#define	EF_SCARAB		(1 << 21)	/* white transparent particles with little gravity	*/
#define	EF_ACIDBALL		(1 << 22)	/* Green drippy acid shit				*/
#define	EF_BLOODSHOT		(1 << 23)	/* Blood rain shot trail				*/

#define	EF_MIP_MAP_FAR		(1 << 24)	/* Set per frame, this model will use the far mip map	*/

#define	EF_SPIN				(1 << 4)	/* Inky: Rotate without floating upside down */
#define	EF_FLOAT			(1 << 5)	/* Inky: Float upside down without rotating */
#define	EF_GLOW				(1 << 6)	/* Inky: Feature a custom glowing orb around the model, override the various XF_*GLOW presets */
#define	EF_ILLUMINATE		(1 << 7)	/* Inky: Cast light dynamically around */

   // slots for qmodel_t->glow_settings
#define	GLOW_SETTINGS_COUNT 10
#define	COLOR_R 0
#define	COLOR_G 1
#define	COLOR_B 2
#define	COLOR_A 3
#define	ORB_OFFSET_X 4
#define	ORB_OFFSET_Y 5
#define	ORB_OFFSET_Z 6
#define	ORB_RADIUS 7
#define	LIGHT_STYLE 8
#define	LIGHT_RADIUS 9

// Per-entity PimpModel overrides, applied by the pimpmodel() builtin
// (PF_pimpmodel).  The renderer owns the table; see R_GetPimpOverride.
typedef struct {
	qboolean	active;
	int		ex_flags;
	int		trail_flags;	// per-entity model flags (EF_ROCKET, EF_GIB, etc.)
	qboolean	trail_override;	// true if trail_flags should replace model->flags
	/* spawnflags 4+16: R_DrawAllGlows draws the orb at origin itself.  The
	 * controller is EF_NODRAW, which the server never sends, so there is no
	 * client entity to draw it from.  #518 */
	qboolean	self_orb;
	/* spawnflags 8+16: the cast light, from origin, by CL_PimpSelfLights,
	 * for the same reason.  #522 */
	qboolean	self_light;
	vec3_t		origin;		// the pimped edict's, at the last pimpmodel call
	struct qmodel_s	*model;
	float		glow_settings[GLOW_SETTINGS_COUNT];
} pimp_override_t;

void R_ClearPimpOverrides (void);
pimp_override_t *R_GetPimpOverride (int entnum);
void R_AddPimpSelfOnly (int entnum);	/* #518, #522 */
int R_GetPimpSelfOnly (const int **list);
int R_GetEntityModelFlags (entity_t *e);
int R_GetPimpFlags (entity_t *e, float **gsettings_out);

// XF_ Extra model effects set by engine: qmodel_t->ex_flags
// effects are model name dependent
#define XF_TORCH_GLOW		(1 << 0 )	/* glowing torches				*/
#define XF_TORCH_GLOW_EGYPT	(1 << 30)	/* glowing torches, egypt			*/
#define XF_GLOW			(1 << 1 )	/* other glows					*/
#define XF_MISSILE_GLOW		(1 << 2 )	/* missile glows				*/
/* Suppress the dynamic light a placed light-source model would otherwise cast.
 * Set from misc_modelpimp spawnflag 64.  Kept in step with gl_model.h -- the
 * software/WebAssembly build reads this header, the GL build reads that one,
 * and cl_main.c is shared between them.  uhexen2-kd3g */
#define XF_NO_DLIGHT		(1 << 8 )	/* don't cast a dynamic light			*/
/* Reflect the skybox cubemap (r_skychrome, #31).  Set from misc_modelpimp
 * spawnflag 128.  GL only; the software renderer ignores it.  Kept in step
 * with gl_model.h for the same reason as XF_NO_DLIGHT. */
#define XF_ENVMAP		(1 << 9 )	/* cubemap chrome				*/

typedef struct qmodel_s
{
	char		name[MAX_QPATH];
	unsigned int	path_id;		// path id of the game directory
							// that this model came from
	int		needload;		// bmodels and sprites don't cache normally

	modtype_t	type;
	int		numframes;
	synctype_t	synctype;

	int		flags;

//
// volume occupied by the model graphics
//
	vec3_t		mins, maxs;
	float		radius;

//
// brush model
//
	int		firstmodelsurface, nummodelsurfaces;

	int		numsubmodels;
	dmodel_t	*submodels;

	int		numplanes;
	mplane_t	*planes;

	int		numleafs;		// number of visible leafs, not counting 0
	mleaf_t		*leafs;

	int		numvertexes;
	mvertex_t	*vertexes;

	int		numedges;
	medge_t		*edges;

	int		numnodes;
	mnode_t		*nodes;

	int		numtexinfo;
	mtexinfo_t	*texinfo;

	int		numsurfaces;
	msurface_t	*surfaces;

	int		numsurfedges;
	int		*surfedges;

	int		numclipnodes;
	mclipnode_t	*clipnodes;

	int		nummarksurfaces;
	msurface_t	**marksurfaces;

	hull_t		hulls[MAX_MAP_HULLS];

	int		numtextures;
	texture_t	**textures;

	byte		*visdata;
	byte		*lightdata;
	char		*entities;

//
// additional model data
//
	int		ex_flags;
	float		glow_settings[GLOW_SETTINGS_COUNT];

	/* Snapshot of the model's load-time flags / ex_flags / glow_settings,
	 * captured at the end of Mod_LoadAliasModel{,New}.  PimpModel writes
	 * through to mod->flags etc. so misc_modelpimp can change rendering
	 * for every entity sharing this model on the current map; on map
	 * change Mod_RestoreAliasModelDefaults walks mod_known[] and resets
	 * to these snapshots so the next map starts from MDL defaults.
	 * uhexen2-oq0a. */
	int		orig_flags;
	int		orig_ex_flags;
	float		orig_glow_settings[GLOW_SETTINGS_COUNT];
	qboolean	orig_state_saved;

	/* This slot stands in for a file that is not on disk.  Set by
	 * Mod_ForNamePlaceholder and honoured by Mod_LoadModel so that a cache
	 * eviction regenerates the mesh instead of retrying the missing file. */
	qboolean	is_placeholder;
	const struct model_light_s *light_profile;

	cache_user_t	cache;		// only access through Mod_Extradata
} qmodel_t;

// values for qmodel_t->needload
#define	NL_PRESENT		0
#define	NL_NEEDS_LOADED		1
#define	NL_UNREFERENCED		2

//============================================================================

void	Mod_Init (void);
void	Mod_ClearAll (void);
void	Mod_SaveAliasModelDefaults (qmodel_t *mod);
void	Mod_RestoreAliasModelDefaults (void);
qmodel_t *Mod_ForName (const char *name, qboolean crash);
/* For gamecode-driven precaches only: substitutes a checkerboard box and
 * warns instead of dying when the file is absent.  Engine assets keep
 * Mod_ForName(..., true) -- see the note on the definition. */
qmodel_t *Mod_ForNamePlaceholder (const char *name);
qmodel_t *Mod_FindName (const char *name);
qmodel_t *Mod_FindExisting (const char *name);	/* never allocates, #801 */
void	*Mod_Extradata (qmodel_t *mod);	// handles caching
void	Mod_TouchModel (const char *name);

mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *model);
byte	*Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model);

#endif	/* H2_MODEL_H */

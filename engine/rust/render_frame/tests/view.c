/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
/* Record backend calls and live state at each pass, including recovery
 * from the reflected view and the error path before a valid scene. */
#include "record.h"
#ifndef FREEZE
#include "render_frame.h"
#endif
#include <math.h>
#include <setjmp.h>

#define __thisfunc__ __func__
#define VectorCopy(a,b) memcpy((b),(a),sizeof(vec3_t))
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
#define VectorMA(a,s,b,c) do { for(int j=0;j<3;j++) (c)[j]=(a)[j]+(s)*(b)[j]; } while(0)
enum { CONTENTS_EMPTY=-1, CONTENTS_WATER=-3, CONTENTS_SLIME=-4, CONTENTS_LAVA=-5 };
typedef float vec3_t[3];
typedef struct { int contents; } mleaf_t;
typedef struct surface { struct surface *texturechain; } msurface_t;
typedef struct { msurface_t *texturechain; } texture_t;
typedef struct { texture_t *textures[1]; } model_t;
typedef struct { model_t *model; int effects; } entity_t;
static entity_t r_worldentity;
static model_t world;
static mleaf_t leaves[2], *r_viewleaf, *r_oldviewleaf;
static vec3_t r_origin, vpn, vright, vup;
typedef int cshift_t;
static struct { model_t *worldmodel; int maxclients, viewentity; double time; cshift_t cshifts[1]; } cl;
static struct { vec3_t vieworg, viewangles; vrect_t vrect; float fov_x, fov_y; int ambientlight; } r_refdef;
static int r_framecount, r_cache_thrash, pass;
static cvar_t r_speeds, r_wholeframe, r_fullbright;
static float r_time1, r_lasttime1=42;
static jmp_buf stop;
static _Noreturn void Sys_Error (const char *fmt, ...) {
	va_list ap;
	va_start (ap, fmt); printf (" ERROR:"); vprintf (fmt,ap); va_end (ap);
	longjmp (stop, 1);
}
DRAW(CL_VisEdictsForRender)
DRAW(R_PrintTimes)
DRAW(R_DrawViewModel)
DRAW(R_DrawParticles)
DRAW(S_ExtraUpdate)
static void R_MarkLeaves (void) { printf (" mark:%d,%d", r_framecount, r_viewleaf->contents); }
static void R_AnimateLight (void) { printf (" light:%d,%d", r_framecount, r_fullbright.integer); }
static void AngleVectors (float *a, float *f, float *r, float *u) {
	printf (" camera:%g,%g,%g,%g,%g,%g", a[0],a[1],a[2],r_origin[0],r_origin[1],r_origin[2]);
	f[0] = 0.8f; f[1] = 0; f[2] = 0.6f; r[1] = a[1]; u[2] = a[2];
}
static mleaf_t *Mod_PointInLeaf (float *pos, model_t *m) {
	printf (" leaf:%g,%d", pos[2], m != NULL); return leaves + (pass != 0);
}
static void V_SetContentsColor (int contents) { printf (" color:%d", contents); cl.cshifts[0] = contents; }

#ifdef GLQUAKE
typedef int GLint, GLenum, sortedent_t;
typedef double GLdouble;
enum { GL_MAT_PROJECTION=1, GL_MAT_MODELVIEW, GL_BACK, GL_FRONT, GL_GEQUAL, GL_LEQUAL,
       GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_COLOR_BUFFER_BIT=1, GL_DEPTH_BUFFER_BIT=2,
       GL_STENCIL_BUFFER_BIT=4, WATER_PHASE_ALL=0, WATER_PHASE_OPAQUE, WATER_PHASE_TRANSLUCENT,
       RPROF_WORLD, RPROF_PARTICLES, RPROF_WATER, RPROF_TRANS, RPROF_VM, RPROF_MIRROR, RPROF_COUNT,
       CSHIFT_CONTENTS=0, MAX_VISEDICTS=8, EF_NODRAW=4 };
static struct { vec3_t normal; float dist; } plane, *mirror_plane=&plane;
static int mirror, r_waterpass, r_waterpass_entities, refract, scenario, repeats, mirrortexturenum;
static int glx=2, gly=4, glwidth=640, glheight=480, have_stencil, gl_clipcontrol_able;
static int c_brush_polys, c_alias_polys, c_texbinds, alias_light_count;
static int rprof_wpoly, rprof_epoly, rprof_texbinds;
static double rprof_cpu_world, rprof_cpu_marklv, rprof_cpu_drawworld, rprof_cpu_sky, rprof_cpu_ents, rprof_cpu_dlights;
static int cl_numvisedicts, cl_numtransvisedicts, cl_numtranswateredicts;
static entity_t cl_entities[1], *cl_visedicts[MAX_VISEDICTS];
static sortedent_t cl_transvisedicts[MAX_VISEDICTS], cl_transwateredicts[MAX_VISEDICTS];
static float r_world_matrix[16], v_blend[4], gldepthmin, gldepthmax;
static cvar_t gl_clear, gl_finish, gl_cull, gl_farclip, r_js_display, waterscreendeform;
static cvar_t r_norefresh, r_wateralpha, r_mirroralpha, chase_active;
static int viewport[4];
static msurface_t surfaces[2];
static texture_t texture;
static int gpu;
#ifdef USE_SDL_GPU
TEST(R_GPU, gpu)
DRAW(RG_Finish)
#endif
ARG(GL_WarmupShaders)
DRAW(R_ProfileInit)
DRAW(R_ProfileReport)
DRAW(R_ProfileBeginFrame)
DRAW(R_ProfileEndFrame)
ARG(R_ProfileTimestamp)
ARG(R_ProfileShadowTimestamp)
DRAW(R_Shadow_Prepare)
DRAW(R_Shadow_Draw)
DRAW(R_Shadow_DrawDebug)
DRAW(R_LightCluster_BindForWorld)
DRAW(R_LightCluster_BindForAlias)
DRAW(R_LightStyles_FrameSetup)
DRAW(Fog_EnableGFog)
DRAW(Fog_DisableGFog)
DRAW(R_DrawDecals)
DRAW(R_SSAO_CaptureWorld)
DRAW(R_SSAO_Apply)
DRAW(Sky_DrawSky)
DRAW(R_RenderDlights)
DRAW(R_DrawAllGlows)
DRAW(R_DrawCoronas)
DRAW(R_ShowBoundingBoxes)
DRAW(R_RTLights_DrawDebug)
DRAW(R_ShowSkeletons)
DRAW(R_ShowTris)
DRAW(R_ShowPointFile)
DRAW(OIT_BeginTranslucency)
ARG(OIT_EndTranslucency)
TEST(GL_GetSceneFBO, 7)
TEST(R_Coronas_WantDepth, scenario % 2)
ARG(GL_SoftDepth_Capture)
ARG(R_SetDepthMask)
ARG(R_SetDepthFunc)
ARG(R_SetClearStencil)
ARG(R_ClearBuffers)
ARG(R_SetCullFace)
ARG(R_SetCull)
ARG(R_SetBlend)
ARG(R_SetDepthTest)
ARG(GL_MatrixMode)
DRAW(GL_LoadIdentity)
DRAW(R_WaterReflect_BeginFrame)
DRAW(R_WaterReflect_Stash)
DRAW(R_WaterReflect_Unstash)
DRAW(R_WaterReflect_Oblique)
TEST(R_WaterReflect_WantRefraction, scenario == 4)
TEST(R_WaterReflect_RefractPass, refract)
static void Mod_WaterAlphaFrame (void) { printf (" alpha:%g,%d", r_wateralpha.value,alias_light_count); }
static void Cvar_SetQuick (cvar_t *cv, const char *s) { printf (" clamp:%s",s); cv->integer=atoi(s); }
static void V_CalcBlend (void) { v_blend[0]=cl.cshifts[0]*0.25f; printf (" blend:%g",v_blend[0]); }
static void R_SetupWorldFrame (void) { printf (" world:%d,%d",r_viewleaf->contents,r_framecount); }
static void R_SetFrustum (void) { printf (" frustum:%g,%g,%g,%g",r_origin[2],vpn[0],vright[1],vup[2]); }
static void Fog_SetupFrame (void) { printf (" fog:%d,%g",r_viewleaf->contents,v_blend[0]); }
static void GL_SetAlphaThreshold (float a) { printf (" threshold:%g",a); }
static void GL_SetForceOpaqueAlpha (float a) { printf (" opaque:%g",a); }
static void GL_ImmColor4f (float r,float g,float b,float a) { printf (" rgba:%g,%g,%g,%g",r,g,b,a); }
static void R_RenderBrushPoly (entity_t *e,msurface_t *s,int override) { printf (" glass:%d,%td,%d",e==&r_worldentity,s-surfaces,override); }
static void R_SetBlendFunc (int a,int b) { printf (" blendfn:%d,%d",a,b); }
static void R_SetDepthRange (float lo,float hi) { printf (" depth:%g,%g",lo,hi); }
static void R_SetViewport (int x,int y,int w,int h) {
	printf (" vp:%d,%d,%d,%d", x,y,w,h); viewport[0]=x;viewport[1]=y;viewport[2]=w;viewport[3]=h;
}
static void R_GetViewport (int *v) { printf (" getvp:%d",viewport[2]); memcpy(v,viewport,sizeof(viewport)); }
static void R_WaterReflect_Viewport (int x,int y,int w,int h) { R_SetViewport(x,y,w/2,h/2); }
static void JS_DeformProjection (double t,float a,float y,int n,double *x,double *h) { printf (" deform:%g,%g,%g,%d,%g,%g",t,a,y,n,*x,*h); }
static void GL_Frustum (double a,double b,double c,double d,double n,double f) { printf (" proj:%g,%g,%g,%g,%g,%g",a,b,c,d,n,f); }
static void GL_Scalef (float x,float y,float z) { printf (" flip:%g,%g,%g",x,y,z); }
static void GL_Rotatef (float a,float x,float y,float z) { printf (" rot:%g,%g,%g,%g",a,x,y,z); }
static void GL_Translatef (float x,float y,float z) { printf (" tr:%g,%g,%g",x,y,z); }
static void GL_GetModelview (float *m) { m[0] = 12 + pass; printf (" getmodel:%g",m[0]); }
static void GL_GetProjection (float *m) { m[0] = 20 + pass; printf (" getproj:%g",m[0]); }
static void GL_LoadMatrixf (const float *m) { printf (" matrix:%g",m[0]); }
static void R_LightCluster_Update (void) { printf (" grid:%g,%g",r_origin[2],r_world_matrix[0]); }
static void R_DrawWorld (void) {
	printf (" draw:%d,%d,%d,%d,%d",r_framecount,mirror,r_waterpass,cl_numvisedicts,c_brush_polys);
	if (scenario >= 5) { mirror=1;pass=1; }
	c_brush_polys += 15;
}
static void R_DrawEntitiesOnList (void) {
	printf (" ents:%d,%d",cl_numvisedicts,r_waterpass_entities);
	cl_numtransvisedicts=1+pass; cl_numtranswateredicts=2+pass;
	cl_transvisedicts[0]=101+pass; cl_transwateredicts[0]=202+pass;
	cl_numvisedicts++; c_alias_polys+=5;
}
static void R_DrawTransEntitiesOnList (int water) {
	printf (" trans:%d,%d,%d,%d,%d",water,cl_numtransvisedicts,cl_numtranswateredicts,cl_transvisedicts[0],cl_transwateredicts[0]);
}
static void R_DrawWaterSurfaces (int phase) { printf (" water:%d,%d,%d",phase,r_waterpass,viewport[2]); }
static int OIT_NextPass (void) { printf (" next:%d",repeats); return repeats-- > 0; }
static int R_WaterReflect_Choose (float *o,float *h,float *scale,int *ents) {
	printf (" choose:%g",o[2]); *h=2; *scale=0.5f; *ents=scenario==3; return scenario != 0;
}
static int R_WaterReflect_Begin (void) {
	printf (" target"); if (scenario==1) return 0;
	pass=1; r_waterpass=1; viewport[2]=111; return 1;
}
static void WaterReflect_MirrorView (float *o,float *a,float h,float *v,float *b) {
	VectorCopy(o,v); VectorCopy(a,b); v[2]=2*h-o[2]; b[0]=-a[0]; b[2]=-a[2];
}
static void R_WaterReflect_BeginRefraction (void) { printf (" refract"); pass=2; refract=1; }
static void R_WaterReflect_End (void) { printf (" end-target"); pass=r_waterpass=refract=0; }
static void R_PolyBlend (void) {
	printf (" final:%g,%g,%g,%g,%g,%g,%g,%d,%d,%g,%g,%d",r_refdef.vieworg[0],r_refdef.vieworg[2],
		r_refdef.viewangles[1],vpn[0],vright[1],vup[2],r_world_matrix[0],r_viewleaf->contents,
		cl.cshifts[0],v_blend[0],gldepthmin,texture.texturechain!=NULL);
}
#ifdef FREEZE
#include "original_gl_rmain.inc"
#else
#include "gl.inc"
#endif
static void configure (int i)
{
	scenario = i % 7;
	if (i % 5 == 0) {
		r_refdef.vrect.x = r_refdef.vrect.y = 0;
		r_refdef.vrect.width = vid.width;
		r_refdef.vrect.height = vid.height;
	} else if (i % 5 == 1) {
		r_refdef.vrect.height = vid.height;
	}
	world.textures[0] = &texture;
	texture.texturechain = surfaces;
	surfaces[0].texturechain = &surfaces[1];
	cl_numvisedicts = i % 13 == 1 ? MAX_VISEDICTS : 2;
	cl_entities[0].model = i % 8 == 2 ? NULL : &world;
	cl_entities[0].effects = i % 8 == 5 ? EF_NODRAW : 0;
	chase_active.integer = i % 9 == 2;
	plane.dist = 11;
	plane.normal[0] = scenario == 5;
	plane.normal[2] = scenario != 5;
	mirror = r_waterpass = refract = r_waterpass_entities = 0;
	repeats = i % 2;
	gpu = i % 3 == 1;
	r_norefresh.integer = i == 0;
	gl_finish.value = i % 4 ? 0.5f : 0;
	gl_cull.integer = i % 2;
	gl_clear.integer = i % 2;
	have_stencil = i % 3;
	gl_clipcontrol_able = i % 2;
	gl_farclip.value = i % 3 == 1 ? 80 : i % 3 == 2 ? 1e6f : 8192;
	r_js_display.integer = i % 5 != 3;
	waterscreendeform.value = i % 3;
	r_wateralpha.value = i % 3 == 1 ? 0.35f : i % 3 == 2 ? 3 : -2;
	r_mirroralpha.value = scenario >= 5 || i % 2 ? 0.7f : 1.0f;
	c_brush_polys = 120; c_alias_polys = 30; c_texbinds = 17;
}
static void report (void)
{
	printf (" profile:%d,%d,%d,%d,%d,%g,%g,%g,%g,%g,%g,%g vis:%d",rprof_wpoly,rprof_epoly,
		rprof_texbinds,c_brush_polys,c_alias_polys,rprof_cpu_world,rprof_cpu_marklv,rprof_cpu_drawworld,
		rprof_cpu_sky,rprof_cpu_ents,rprof_cpu_dlights,rprof_cpu_shadow,cl_numvisedicts);
}
#else

typedef unsigned char byte;
enum { WARP_WIDTH=320, WARP_HEIGHT=200 };
static struct { int active; } sv;
static int hunk, r_maxsurfsseen, r_maxedgesseen, r_numallocatededges=123, r_dowarp, r_dowarpold, r_viewchanged;
static int c_faceclip, d_spanpixcount, r_polycount, r_drawnpolycount, r_wholepolycount, r_amodels_drawn;
static int r_outofsurfaces, r_outofedges, TransCount, AllowTranslucency, allow, overflow;
static int edges[50], surfaces[50], *surface_p=surfaces+13, *surf_max=surfaces+49, *r_edges=edges, *edge_p=edges+15;
static vec3_t modelorg, base_modelorg, base_vpn, base_vright, base_vup;
static cvar_t r_draworder, r_ambient, r_drawflat, r_numsurfs, r_numedges, r_waterwarp;
static cvar_t r_showfields, r_dspeeds, r_timegraph, r_aliasstats, r_reportsurfout, r_reportedgeout;
static float se_time2, de_time1, de_time2, dv_time1, dv_time2, dp_time1, dp_time2;
static byte *r_warpbuffer;
TEST(Hunk_LowMark,hunk)
DRAW(R_CheckVariables)
DRAW(R_TransformFrustum)
DRAW(R_SetSkyFrame)
DRAW(R_SetUpFrustumIndexes)
DRAW(Sys_LowFPPrecision)
DRAW(Sys_HighFPPrecision)
DRAW(VID_LockBuffer)
DRAW(VID_UnlockBuffer)
DRAW(R_DrawEntitiesOnList)
DRAW(D_WarpScreen)
DRAW(R_TimeGraph)
DRAW(R_PrintAliasStats)
DRAW(R_PrintDSpeeds)
static void Con_Printf (const char *fmt, ...) {
	va_list ap; va_start (ap,fmt); vprintf(fmt,ap); va_end (ap);
}
static void R_PickEdict (int a, void *p) { printf (" pick:%d,%d",a,p!=NULL); }
static void R_SetVrect (vrect_t *src,vrect_t *dst,int lines) {
	printf (" vrect:%d,%d,%d",src->width,src->height,lines);
	dst->width=src->width;dst->height=src->height;
}
static void R_ViewChanged (float aspect) { printf (" changed:%a,%d,%d",aspect,r_refdef.vrect.width,r_refdef.vrect.height); }
static void D_SetupFrame (void) {
	printf (" setup:%d,%d,%d,%d,%d,%d,%d,%d,%g",r_refdef.ambientlight,r_ambient.integer,
		r_drawflat.integer,r_draworder.integer,r_dowarp,r_dowarpold,r_viewchanged,r_polycount,base_vright[1]);
}
static void R_EdgeDrawing (int trans) {
	printf (" edges:%d",trans); AllowTranslucency=allow;
	r_outofedges=overflow*5;r_outofsurfaces=overflow*2;
}
#ifdef FREEZE
static int numbtofpolys;
#include "original_r_misc.inc"
#include "original_r_main.inc"
#else
#include "soft.inc"
#endif
static void configure (int i)
{
	hunk = i == 3 ? 1 : 8;
	vid.width = i % 4 == 1 ? 160 : 811;
	vid.height = i % 3 == 0 ? 241 : 650;
	vid.maxwarpwidth=320;vid.maxwarpheight=300;vid.aspect=1.25f;
	sv.active = i % 5;
	r_viewchanged = i % 2;
	r_dowarp = i % 3 == 0;
	r_waterwarp.integer = i % 5;
	r_showfields.integer = i % 2;
	r_numedges.integer = i % 13 == 1;
	r_numsurfs.integer = i % 11 == 1;
	r_ambient.integer = i % 3 ? 37 : -10;
	r_drawflat.integer = r_draworder.integer = 1;
	r_dspeeds.integer = i % 3 == 2;
	r_timegraph.integer = i % 4 == 2;
	r_aliasstats.integer = i % 7 == 3;
	r_reportsurfout.integer = i % 2;
	r_reportedgeout.integer = i % 5;
	TransCount = i % 4;
	allow = i % 3;
	overflow = i % 6 == 5;
	r_polycount = 23;
}
static void report (void)
{
	printf (" timings:%g,%g,%g,%g,%g,%g,%g",se_time2,de_time1,de_time2,dv_time1,dv_time2,dp_time1,dp_time2);
}
#endif

static void run (int i)
{
	printf ("%d:",i);
	pass=tick=0;
	vid.width=800;vid.height=600;
	cl.worldmodel = i == 1 ? NULL : &world;
	r_worldentity.model = i == 2 ? NULL : &world;
	cl.maxclients = i % 4 == 1 ? 4 : 1;
	leaves[0].contents = i % 2 ? CONTENTS_EMPTY : CONTENTS_WATER;
	leaves[1].contents = CONTENTS_SLIME;
	r_viewleaf = &leaves[0];
	r_framecount = 10;
	r_cache_thrash = r_fullbright.integer = 1;
	r_refdef.vieworg[0]=17;r_refdef.vieworg[2]=23;
	r_refdef.viewangles[0]=7;r_refdef.viewangles[1]=32;r_refdef.viewangles[2]=6;
	r_refdef.fov_x=90; r_refdef.fov_y=75; r_refdef.vrect=scr_vrect;
	r_speeds.integer = i % 3;
	r_wholeframe.integer = i % 2;
	r_time1 = -1;
	configure(i);
	if (!setjmp(stop)) R_RenderView ();
	report ();
	printf (" time:%g,frame:%d,cache:%d\n",r_time1,r_framecount,r_cache_thrash);
}
int main (void)
{
	for (int i=0;i<84;i++) run(i);
	return 0;
}

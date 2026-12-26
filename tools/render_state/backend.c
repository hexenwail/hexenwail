/* SPDX-License-Identifier: GPL-2.0-or-later
 * Exercise the public draw adapters against a recording GL/SDL_GPU boundary.
 * Compile twice: frozen C policies and today's adapters with the Rust archive. */
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include "q_stdinc.h"
typedef unsigned GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef unsigned char GLboolean;
typedef intptr_t GLintptr, GLsizeiptr;
#include "../../engine/h2shared/gl_pipeline.h"
#include "../../engine/h2shared/gl_texbind.h"

enum {
    GL_ONE = 1, GL_ZERO = 0, GL_TRUE = 1, GL_FALSE = 0,
    GL_LESS = 0x201, GL_ALWAYS = 0x207, GL_BACK = 0x405, GL_KEEP = 0x1e00,
    GL_FILL = 0x1b02, GL_FRONT_AND_BACK, GL_BLEND, GL_CULL_FACE, GL_DEPTH_TEST,
    GL_POLYGON_OFFSET_FILL, GL_POLYGON_OFFSET_LINE, GL_SAMPLE_ALPHA_TO_COVERAGE,
    GL_STENCIL_TEST, GL_SAMPLE_SHADING,
    GL_TEXTURE0 = 0x84c0, GL_TEXTURE_2D = 0xde1, GL_TEXTURE_3D = 0x806f,
    GL_TEXTURE_CUBE_MAP = 0x8513, GL_TEXTURE_CUBE_MAP_POSITIVE_X = 0x8515,
    GL_TEXTURE_CUBE_MAP_NEGATIVE_Z = 0x851a, GL_UNIFORM_BUFFER = 0x8a11,
    GL_SHADER_STORAGE_BUFFER = 0x90d2,
};
#define GL_TEXTURE_2D_MULTISAMPLE 0x9100
#define GL_UNUSED_TEXTURE (~0u)
static int c_texbinds, rg_active;
static qboolean gl_multi_bind_able;
#define R_GPU() (rg_active)
#define RG_NoteUnhandled(msg) puts(msg)
#define glEnable_fp(x) printf("enable %u\n", (unsigned)(x))
#define glDisable_fp(x) printf("disable %u\n", (unsigned)(x))
#define glBlendFunc_fp(s,d) printf("blend %u %u\n", s,d)
#define glDepthMask_fp(v) printf("mask %d\n", v)
#define glDepthFunc_fp(f) printf("depth %u\n", (unsigned)(f))
#define glDepthRange_fp(n,f) printf("range %a %a\n", n,f)
#define glCullFace_fp(f) printf("face %u\n", (unsigned)(f))
#define glPolygonOffset_fp(f,u) printf("offset %a %a\n", (double)(f),(double)(u))
#define glStencilFunc_fp(f,r,m) printf("stencil %u %d %u\n", (unsigned)(f),r,m)
#define glStencilOp_fp(a,b,c) printf("ops %u %u %u\n", a,b,c)
#define glColorMask_fp(r,g,b,a) printf("rgba %d%d%d%d\n", r,g,b,a)
#define glUseProgram_fp(p) printf("program %u\n", p)
#define glMinSampleShading_fp(f) printf("shading %a\n", (double)(f))
#define glActiveTexture_fp(u) printf("active %u\n", u)
#define glBindTexture_fp(t,n) printf("texture %u %u\n", t,n)
#define glDeleteTextures_fp(n,p) printf("delete %d %u\n", n,*(p))
#define RG_BindTexture(u,t,n) printf("gpu texture %u %u %u\n", u,t,n)
#define RG_DeleteTextures(n,p) printf("gpu delete %d %u\n", n,*(p))
#define glBindBufferBase_fp(t,i,b) printf("base %u %u %u\n", t,i,b)
#define glBindBufferRange_fp(t,i,b,o,s) printf("range %u %u %u %zd %zd\n", t,i,b,o,s)
#define glBindBuffersRange_fp(t,i,count,b,o,s) printf("multi %u %u %d %u %zd %zd\n", t,i,count,*b,*o,*s)
#define RG_BindBufferBase(t,i,b) printf("gpu base %u %u %u\n", t,i,b)
#define RG_BindBufferRange(t,i,b,o,s) printf("gpu range %u %u %u %zd %zd\n", t,i,b,o,s)
#ifndef USE_GLES
#define glPolygonMode_fp(f,m) printf("polygon %u %u\n", f,m)
static void indexed(GLuint i, GLenum s, GLenum d) { printf("indexed %u %u %u\n", i,s,d); }
static void (*glBlendFunci_fp)(GLuint, GLenum, GLenum) = indexed;
#else
#define glPolygonMode_fp(f,m) ((void)0)
#define glBlendFunci_fp(i,s,d) ((void)0)
#endif

#ifdef ORIGINAL
#include "original_backend.inc"
#else
#include "pipeline.inc"
#include "texture.inc"
#ifndef USE_GLES
#define bindings range_bindings
#include "buffer.inc"
#undef bindings
#endif
#endif

static void snapshot(void)
{
    const rpipestate_t *s = R_PipelineState();
    printf("state %d", s->blend);
    for (int i = 0; i < 2; i++)
        printf(" %u/%u %u/%u", s->blend_src[i], s->blend_dst[i], s->blend_eff_src[i], s->blend_eff_dst[i]);
    printf(" %d %d %u %a %a %d %u %u %d %d %a %a", s->depth_test, s->depth_mask,
        s->depth_func, s->depth_near, s->depth_far, s->cull, s->cull_face, s->polygon_mode,
        s->poly_offset_fill, s->poly_offset_line, (double)s->poly_factor, (double)s->poly_units);
    printf(" %d %u %d %u %u %u %u %d%d%d%d %d %u %d\n", s->stencil_test, s->stencil_func,
        s->stencil_ref, s->stencil_mask, s->stencil_sfail, s->stencil_dpfail, s->stencil_dppass,
        s->color_mask[0], s->color_mask[1], s->color_mask[2], s->color_mask[3], s->alpha_to_coverage,
        s->program, s->program_known);
}

static void draw(void)
{
    snapshot();
    R_PipelineResetState();
    R_SetBlendFuncIndexed(1, 0, 0x301);
    R_SetBlend(true);
    snapshot();
    R_SetBlendFuncIndexed(1, 0, 0x301);
    R_SetBlendFuncIndexed(1, 0, 0x301);
    R_SetBlendFuncIndexed(9, 0, 0x301);
    R_SetBlendFuncIndexed(9, 0, 0x301);
#ifndef USE_GLES
    glBlendFunci_fp = NULL;
    R_SetBlendFuncIndexed(0, 0, 1);
    glBlendFunci_fp = indexed;
#endif
    snapshot();
    R_SetBlendFunc(1, 0);
    R_SetBlendFunc(1, 0);
    R_SetDepthRange(1.0, 0.0);
    R_SetDepthRange(1.0, -0.0);
    R_SetDepthRange(NAN, 1.0);
    R_SetDepthRange(NAN, 1.0);
    R_SetPolygonOffsetFill(true, -1.25f, 3);
    R_SetPolygonOffsetLine(true, -1.25f, 3);
    R_SetPolygonOffsetFill(false, 8, 5);
    R_SetPolygonOffsetLine(false, 8, 5);
    R_SetPolygonOffsetLine(true, 2, -1);
    R_SetPolygonMode(0x1b01);
    R_SetStencilTest(true);
    R_SetStencilFunc(GL_LESS, -7, 0xf0000010u);
    R_SetStencilOp(1, 2, 3);
    R_SetColorMask(true, false, false, true);
    R_UseProgram(8);
    R_PipelineForgetProgram();
    snapshot();
    R_UseProgram(8);
    R_UseProgram(8);
    GL_SetSampleShading(0.75f);
    GL_SetSampleShading(0);
    for (unsigned i = 0; i < 256; i++) {
        rpipeline_t p = {i / 32, !!(i & 1), i & 1, 0, !!(i & 2), !!(i & 4),
            i & 8 ? 0x206 : RP_KEEP_ENUM, !!(i & 16), i & 32 ? 0x404 : RP_KEEP_ENUM,
            i & 64 ? GL_FILL : RP_KEEP_ENUM, !!(i & 128)};
        R_BindPipeline(&p);
        R_BindPipeline(&p);
        snapshot();
        R_SetBlend(p.blend);
        R_SetCull(p.cull);
        R_SetCullFace(GL_BACK);
        R_SetDepthTest(!p.depth_test);
        R_SetDepthFunc(GL_LESS);
        R_SetDepthMask(p.depth_write);
        R_SetAlphaToCoverage(!p.alpha_to_coverage);
        R_SetStencilTest(p.blend);
        R_SetStencilOp(i / 32, 1, i / 16);
        R_SetStencilFunc(GL_ALWAYS, i / 4, i / 8);
        R_SetColorMask(p.blend, p.depth_write, p.depth_test, p.cull);
        snapshot();
    }
    R_PipelineResetState();
    snapshot();
}

static void resources(void)
{
    const GLuint names[] = {1, 7, 7, 2};
    R_TexBind_Init();
    R_BindTextures(0, 4, names);
    R_BindTextureSlot(1, 7);
    R_BindTextureTarget(1, GL_TEXTURE_3D, 7);
    R_BindTextureTarget(20, GL_TEXTURE_2D_MULTISAMPLE, 7);
    R_BindTextureTarget(21, GL_TEXTURE_2D, 7);
    R_BindTextureTarget(21, GL_TEXTURE_2D, 7);
    R_BindTextureForEdit(GL_TEXTURE_CUBE_MAP, 2);
    R_BindTextureForEdit(0x9009, 2);
    R_BindTextureForEdit(0x9009, 2);
    printf("cube %u unknown %u\n", R_EditBinding(GL_TEXTURE_CUBE_MAP_NEGATIVE_Z), R_EditBinding(0x9009));
    R_DeleteTextures(1, names);
    printf("after deletion %u\n", R_EditBinding(GL_TEXTURE_2D));
    R_BindTextures(0, 4, names);
    R_TexBind_Shutdown();
    printf("binds %d\n", c_texbinds);
#ifndef USE_GLES
    const GLintptr offsets[] = {0, 128, 256, 512};
    const GLsizeiptr sizes[] = {128, 64, 32, 16};
    for (int multi = 0; multi < 2; multi++) {
        gl_multi_bind_able = multi;
        GL_ClearBufferBindings();
        const GLenum targets[] = {GL_UNIFORM_BUFFER, GL_SHADER_STORAGE_BUFFER, 0x8892};
        for (int t = 0; t < 3; t++) {
            GLenum target = targets[t];
            GL_BindBuffersRange(target, 5, 4, names, offsets, sizes);
            for (GLuint j = 0; j < 4; j++)
                GL_BindBufferRange(target, 5+j, names[j], offsets[j], sizes[j]);
            GL_BindBufferBase(target, 6, 7);
            GL_BindBufferRange(target, 6, 7, 128, 64);
            GL_BindBufferRange(target, 6, 7, 128, 64);
        }
        GL_ForgetBuffer(0);
        GL_ForgetBuffer(7);
        GL_BindBufferRange(GL_UNIFORM_BUFFER, 6, 7, 128, 64);
        GL_BindBufferRange(GL_SHADER_STORAGE_BUFFER, 7, 7, 256, 32);
    }
#endif
}

int main(void)
{
    draw();
    resources();
#ifdef USE_SDL_GPU
    rg_active = 1;
    draw();
    resources();
#endif
    return 0;
}

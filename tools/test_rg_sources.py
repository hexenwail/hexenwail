#!/usr/bin/env python3
"""The SDL_GPU backend stays inside the desktop GL client (GitHub #340 P0).

engine/h2shared/rg_*.c is the SDL_GPU backend.  It must never reach the
GLES tier, the browser builds (WebGL2 and the WEBSOFT rasterizer) or the
dedicated servers: on WEBSOFT a stray reference is a link error, on GLES it
would pull SDL_GPU into a build that has no GL_DLSYM loader table for
rg_null.c to fill, and on h2ded/hwsv it would drag SDL into a server.

Checked, from the sources (stock python3, lint.yml):

  engine/CMakeLists.txt
    * rg_*.c is named only inside `if(USE_SDL_GPU)`, collected into
      RG_SOURCES, and RG_SOURCES feeds only the client's ALL_SOURCES;
    * USE_SDL_GPU is forced OFF for USE_GLES, EMSCRIPTEN, any build
      without GL_DLSYM and SDL older than 3.4, BEFORE anything tests it;
    * USE_SDL_GPU reaches the compiler only through CLIENT_DEFINITIONS --
      never add_definitions() / a -D flag, which would leak it into h2ded
      and hwsv.
  every other engine C source and header
    * each RG_* / rg_* identifier, R_GPU() and #include "rg_device.h" sits
      inside an `#ifdef USE_SDL_GPU` (or `#if defined(USE_SDL_GPU)`) region,
      comments excluded -- so with the option off, no translation unit names
      a symbol only rg_*.c defines.
  every engine C source
    * no SDL_GL_GetProcAddress load can run under -gpu: outside gl_vidsdl.c's
      own loaders each sits in an `if (!R_GPU())` block, GL_Init returns into
      GL_Init_NullGL before its first load, and the loaders are called from
      GL_Init alone.  -gpu loads no GL library, so a load writes NULL over a
      null-GL stub.
  engine/h2shared/rg_*.c / rg_*.h
    * each refuses to compile without USE_SDL_GPU (#error), so a CMake slip
      that compiled one anyway fails loudly instead of linking half a
      backend.
    * rg_internal.h, the backend's private header, is included by rg_*.c
      alone; every seam sees rg_device.h only (#340 P1c).
  the SDL_GPU seams (#340 P1c) -- gl_texcreate.c, gl_texbind.c,
  gl_pipeline.c, gl_uniforms.c, gl_vbo.c and gl_shader.c's R_Program_Create
  and R_ProgramSamplerLoc / R_ProgramSamplerUnit
    * every GL call in them is one -gpu cannot reach: in the body of an
      `if (!R_GPU ())`, in the else of an `if (R_GPU ())`, after an
      `if (R_GPU ())` that returns (in a block still open at the call), or
      wrapped in gl_pipeline.c's RP_GL(), whose USE_SDL_GPU arm must skip the
      call under R_GPU() and whose other arm must be the bare call.  An
      arm compiled out by `#if 0` does not count, and "returns" means the
      arm's last statement is an unconditional return.  Calls made through
      helpers in other files (GL_Upload, GL_BindBuffer, GL_ForgetBuffer)
      are not followed: an arm has to sit in the seam itself.  Under -gpu an unarmed call lands in the
      null table: the frame draws nothing and gpu_unrouted counts it.  The
      two shutdown functions that make GL calls only on names -gpu never
      creates are listed, with that reason, in UNARMED_OK.
  engine/CMakeLists.txt, decision 6 on #340 (the client embeds the SPIR-V)
    * glslangValidator is required where USE_SDL_GPU is on and nowhere
      else: find_program is never REQUIRED, and the configure error for a
      missing glslang sits inside `if(USE_SDL_GPU)` and names
      -DUSE_SDL_GPU=OFF as the way out;
    * under USE_SDL_GPU only: CompileSpirv.cmake writes ${SPIRV_STAMP},
      depending on ${SHADERS_GEN_H} and ${SHADER_SOURCES} (shaders_gen.h is
      rewritten only when its text changes); EmbedSpirv.cmake alone writes
      ${SPIRV_GEN_C}, depending on the stamp, so `--target shaders_spirv`
      still only compiles; ${SPIRV_GEN_C} reaches the client only through
      that arm's RG_SOURCES;
    * shaders_spirv / shaders_cross are never in ALL, nothing but
      shaders_cross DEPENDS on shaders_spirv, and the targets sharing those
      rules are ordered shaders_gen <- shaders_spirv <- spirv_embed <- the
      client (unordered, make -j runs a shared rule twice at once).
  flake.nix
    * .#nixos and .#win64 (host pkgs, not pkgsCross64) carry glslang in
      nativeBuildInputs; linuxBuildAttrs, gles, h2ded, hwsv, h2ded-win64 and
      wasm do not, and the three server builds configure -DUSE_SDL_GPU=OFF.
  engine/h2shared/rg_shader.c
    * blobs come from -gpushaders <dir> first, then the embedded table, and
      no implicit directory (SDL_GetBasePath, FS_GetBasedir, RG_SPIRV_DIR)
      is searched.
  tools/test_embed_spirv.py checks what EmbedSpirv.cmake writes.
  the 3D world under -gpu (#340 P2b), which tools/sweep-world-gpu.steps
  checks frame by frame; these pin the source it rests on:
    * depth: GL_Init_NullGL turns gl_clipcontrol_able on (SDL_GPU clips to
      [0,1], GL_ZERO_TO_ONE's space) with the GL_GEQUAL test and a 0.0
      clear depth GL_Init gives reversed-Z, and never sets it false;
      rg_pipeline.c clips depth exactly when the draw tests it, and keeps the
      clockwise front face (GL_CCW seen through VK_FLIP_Y and SDL's
      negative-height viewport); rg_frame.c clears to the depth RG_Clear was
      handed, never a literal;
    * the clear seam: glClear, glClearColor, glClearDepth and glClearStencil
      appear only in gl_pipeline.c, apart from gl_vidsdl.c's FBO self-test
      (GL only, it reads pixels back) and the loader table; there each GL
      arm is the bare call -- glClear_fp (mask) after R_ClearBuffers'
      -gpu arm returns, the value setters' RP_GL (glClear*_fp (...)) with
      their own arguments -- and R_ClearBuffers' -gpu arm hands RG_Clear
      the mask and the three values;
    * R_BuildWorldCull does not return under R_GPU () before its programs
      (the cull runs under -gpu since P5c); alias instancing and GL_DrawAliasSkeletal need
      gl_renderer_caps.shader_storage, which GL_Init_NullGL leaves false.
      (Through P2c R_BuildWorldVBO and R_BuildSkyStencilVBO returned too, and
      the world took the GL_ImmEnd fallbacks; P2d below turns that round.)
  stencil under -gpu (#340 P2c), which tools/sweep-skybox-gpu.steps checks
  frame by frame:
    * GL_Init_NullGL sets have_stencil = RG_DepthHasStencil () and nothing
      else, and that is RG_FormatHasStencil (rgf_depth_fmt): the two packed
      formats, which rg_frame.c tries first, in that order, for the scene's
      depth target;
    * the stencil seam's GL arms are the bare calls, RP_GL (glEnable_fp /
      glDisable_fp (GL_STENCIL_TEST)), RP_GL (glStencilFunc_fp (func, ref,
      mask)), RP_GL (glStencilOp_fp (sfail, dpfail, dppass)), and
      gl_pipeline.c never calls glStencilMask or a *Separate (the -gpu arm
      writes glStencilMask's default 0xFF to both faces; every other file is
      kept off all stencil state by tools/test_draw_state_routing.py);
    * rg_pipeline.c maps every GL compare func and stencil op to its own
      SDL_GPU value, keys func, ops and compare mask from the shadow only
      where the depth format has stencil, never keys the reference, and
      builds one SDL_GPUStencilOpState for both faces; rg_frame.c records
      the shadow's reference per draw and sets it with
      SDL_SetGPUStencilReference, and a stencil clear becomes the pass's
      stencil load op with RG_Clear's value.
  buffers, vertex arrays and indexed draws under -gpu (#340 P2d), the world,
  brush-model and sky VBO paths, which both sweeps draw:
    * each seam -- gl_buffer.c's GL_BindBuffer, R_GenBuffers,
      R_DeleteBuffers, R_BufferData, R_BufferSubData, R_GenVertexArrays,
      R_DeleteVertexArrays, R_BindVertexArray, R_Enable/
      DisableVertexAttribArray, R_VertexAttribPointer, R_VertexAttribIPointer,
      R_VertexAttrib4f and gl_vbo.c's R_DrawElements / Instanced -- is
      exactly `#ifdef USE_SDL_GPU / if (R_GPU ()) { RG_x (...); return; } /
      #endif / glX_fp (...);` with the seam's own parameters, so GL is
      call-for-call what the call sites made (BUFFER_SEAMS);
    * R_BuildWorldVBO and R_BuildSkyStencilVBO no longer test R_GPU (),
      make no raw GL call, and make their VAO and buffers through the seams;
    * rg_buffer.c: a respecify (glBufferData) ends a segment that reads the
      buffer and queues the whole store with cycling on, a sub-update ends
      it and queues without, each upload is issued with the cycle it was
      queued with, and the disabled standard inputs ATTR_POSITION ..
      ATTR_COLOR are an instance-rate FLOAT4 slot of glVertexAttrib4f's
      values; rg_frame.c takes the index width from GL's type (2 / 4 bytes),
      the first index from the byte offset divided by it, records both and
      replays them, and draws with the pipeline of the VAO's interned
      layout; rg_pipeline.c keys the pipeline on that layout id and builds
      the vertex input from it; the hazard's other half -- a recorded draw,
      only once recorded, stamps its element and vertex buffers -- a delete
      that lets go of the name in every VAO, the upload list's tail
      re-derived after the name table moves, retired buffers released at
      submit (BUFFER_PINS).  tools/test_buffer_routing.py keeps every other
      file off the raw calls; tools/test_rg_buffer_shadow.py runs
      rg_buffer.c itself against a fake SDL_GPU.
  storage buffers under -gpu (#340 P2e), what instanced and skeletal alias
  models read, which tools/sweep-alias-gpu.steps draws:
    * gl_buffer.c's GL_BindBufferBase, GL_BindBufferRange,
      GL_BindBuffersRange and GL_Upload have an SDL_GPU arm ahead of every
      GL call (SEAMS);
    * rg_shader.c's block-name table (RG_StoragePoint) is exactly the GL
      binding point of every storage block a graphics stage in
      engine/shaders declares -- VERT_SSBO / FRAG_SSBO's `gl`, or a plain
      layout(std430, binding = N) -- each name one point everywhere, and
      no entry without a declaration; RG_CheckStage numbers each block's
      slot past the stage's sampled and storage textures;
    * rg_buffer.c makes every buffer with graphics storage-read usage,
      refuses a storage range at a non-zero offset (SDL_GPU binds whole
      buffers) and hands GL_Upload's arm back at offset 0, queued with
      cycling on; rg_frame.c binds each storage slot to RG_Buf_Storage's
      buffer for the block's point, or the stand-in, and replays the
      draw's own slots;
    * GL_Init_NullGL turns on shader_storage and skeletal_animation and no
      other capability: compute_shaders stays false, so the light cluster,
      culling, SSAO and GPU particles (P5) stay off;
    * GL_DrawAliasSkeletal and use_instancing test shader_storage alone,
      with no -gpu note left behind.
    * the stand-in is counted as unhandled unless the draw provably does
      not read the slot (#520): rg_storage_points gives each block a kind
      and pose format (STANDIN_KINDS; any other block is NEEDED), and
      RGF_StandinExpected excuses a COMPUTE_FED block only while
      compute_shaders is off, a POSE block only while the draw's flushed
      VertParams u_poseverttype is another pose block's format in the same
      stage.  Shader side: no COMPUTE_FED member is named outside a function
      (no macro, no global), every read reaches main() only through a call
      that is the whole of an `if (<gate>) ...;` line, gate from
      STANDIN_GATES, and v_dlightscale is u_alias_dlight or 0; in a stage
      that selects by u_poseverttype, each pose block is read only inside
      `if (u_poseverttype == N)` / else regions that do not run at the
      types it is excused at.  C side: the chain from compute_shaders to
      each gate (STANDIN_PINS), each gate's one writer in gl_uniforms.c
      (STANDIN_WRITERS), the setters' callers (STANDIN_CALLERS), and every
      R_/GL_SetAliasDlight in engine/ taking R_AliasDlightScale or 0.
  liquids and the translucent world under -gpu (#340 P3a), which
  tools/sweep-liquid-gpu.steps draws: they go through GL_ImmEnd and the P2
  seams, and three GL-only paths stay off under -gpu, each by
  `#ifdef USE_SDL_GPU / if (R_GPU ()) return[ false];` at the body's own
  level, ahead of the first thing the path does (GPU_GATES):
    * (OIT: OIT_CreateFBO, OIT_BeginTranslucency, OIT_EndTranslucency and
      OIT_Active were gated here until P6c lifted them: check_p6c);
    * (the soft-particle depth snapshot, GL_SoftDepth_Capture, was gated
      here until P4b lifted it: check_soft_particles);
    * the GPU particle buffers: R_GPU_Particles_Init makes none, where it
      made raw GL into the null table for an SSBO path nothing draws.
  and one SDL workaround the sweep's map changes found: rg_resource.c's
  RGT_CreateLevels creates a 3D texture with the levels GL defined, not the
  full chain -- SDL 3.4's Vulkan defragmenter copies every level of a 3D
  texture at level 0's depth, out of bounds past level 0.
  particles, sprites and glows under -gpu (#340 P3b), which
  tools/sweep-particles-gpu.steps draws (check_points):
    * gl_particles 0 draws GL_POINTS at GL_SetPointSize's one size, a no-op
      under -gpu.  spart_vert.glsl writes that size to gl_PointSize under
      `#ifdef VULKAN` alone (GL keeps glPointSize, and its preprocessed program
      is unchanged), and
      every point draw is R_DrawParticles_Real's, on the two programs whose
      vertex stage is spart_vert; a second size needs a uniform instead.  The
      draw pin is textual: GL_POINTS is 0, and a draw whose mode reaches 0
      without spelling it would get a POINTLIST pipeline unseen;
    * testparticles and testentity, the sweep's fixed content, are behind
      CL_TestFixtureAllowed (noclip's conditions plus a server in this
      process), which runs before either command touches anything.
  fog under -gpu (#340 P3c), which tools/sweep-fog-gpu.steps draws
  (check_fog).  Fog is uniforms only -- FragParams' u_ffogv and u_fskyfog,
  which R_FlushUniforms hands SDL_GPU like any block -- so the pin is that it
  stays that way: no shader stage reads fog inside a VULKAN, GL_SPIRV or
  __VERSION__ conditional, and a fogged program's stages hold directives only
  there (spart_vert's gl_PointSize the one statement); v_fogdist sits at one
  location per program family (Vulkan links varyings by location); the five
  fogged programs keep their blend; FragParams keeps its fog members, is
  registered with the backend whole and snapshotted whole; R_SetFog and
  R_SetSkyFog write it on both backends; gl_fog.c never names the backend;
  and no engine C function that touches fog (the flat fog passes, r_fastsky's
  colour, the glows' attenuation, the additive black fog, every R_SetFog /
  R_SetWorldFrag caller) names the backend or is compiled under a backend
  conditional.
  the post-process chain's GL calls through seams (#340 P4a-1,
  check_postprocess):
    * gl_fbo.c is a seam (SEAMS), in the client's source list beside
      gl_texbind.c, each of its GL arms is the one bare call it is named
      for, its parameters passed through in order, and each SDL_GPU arm is
      the one rg_target.c call of the same name, its parameters in order
      (P4a-2; P4a-1's arms noted the call and answered neutrally);
    * no gl*_fp call is left in gl_postprocess.c (the GPU palette-LUT
      builder through gl_compute.h since P5a-1, check_compute; the OIT
      functions and MSAA's multisampled storage since P6a, check_p6a),
      except where an SDL_GPU arm excludes it and PP_RAW_OK's few, each
      counted: shutdown's program and buffer deletes (bloom's three
      bufferless draws are R_DrawArrays since P4e); a function GPU_GATES
      gates whole gets no credit for its gate;
    * the gates: OIT_InitShader returns false (GPU_GATES),
      PP_SceneSamples (PP_CreateFBO's sample count) rounds to a count the
      device has for every scene format after the gl_max_samples clamp
      (RG_SceneSamples; it forced 0 until P6d), and an FBO failure under -gpu returns from BeginFrame
      before the copyback fallback turns post-process on; the soft-particle
      snapshot is valid only if R_BlitFramebuffer says the copy was made;
    * PpVert (pp_vert_mvp, float[16]), PpParams (pp_params) and, since P4e,
      BloomParams (bloom_params) are registered as mirrors in PP_InitShader's
      SDL_GPU arms, PP_PushParams flushes the first two after GL_GetMVP and
      returns, PP_BindUniformBlock returns under -gpu before any GL call,
      and the blocks registered engine-wide, BloomParams among them, fit
      under RG_MAX_BLOCKS.
  the shadow, OIT and MSAA GL calls through seams (#340 P6a, check_p6a),
  GL unchanged and every -gpu gate kept:
    * the new seams are each GL arm the one bare call, parameters in
      order, and each -gpu arm exactly `RG_NoteUnhandled ("... (P6x)")`
      with a neutral answer: R_FramebufferTextureLayer, R_ClearBufferfv and
      R_RenderbufferStorageMultisample (gl_fbo.c), R_MultiDrawElements
      (gl_vbo.c, under #ifndef USE_GLES), R_GetScissor (gl_pipeline.c;
      glIsEnabled then GL_SCISSOR_BOX, off and a zeroed box under -gpu) and
      R_MaxCubeMapSize (gl_texcreate.c, #ifndef USE_GLES; 0, no cap);
    * gl_shadow.c makes no gl*_fp call -gpu can reach: SH_GPU () is R_GPU ()
      under USE_SDL_GPU and false otherwise, and every call is in a GL arm
      an `if (SH_GPU ())` / `if (R_GPU ())` excludes, but the program
      deletes under `if (sh_*prog)` (SHADOW_RAW_OK, counted; graphics
      programs are restart-only under -gpu and RG_ProgramDelete is the
      compute passes');
    * ShadowPass is a registered mirror, sh_pass_mirror (an r_shadowpass_t
      under USE_SDL_GPU), registered in SH_BuildPrograms' R_GPU () arm in
      place of the GL block lookup; SH_Pass copies the pass into it and
      flushes it under -gpu ahead of GL's GL_Upload, which is unchanged;
    * OitParams is a registered mirror, oit_params (a file-scope
      oit_params_t), registered in OIT_InitShader's R_GPU () arm in place
      of oit_ubo's creation; OIT_EndTranslucency fills it, then flushes it
      (-gpu) or uploads it into oit_ubo (GL), before the resolve's draw;
    * the gates stay: R_Shadow_Prepare and the five OIT gates (GPU_GATES),
      PP_SceneSamples (check_postprocess); RG_MAX_BLOCKS is at least the
      24 P6 needs, with ShadowPass and OitParams among the blocks counted.
      (P6b lifted the first, P6c the OIT five.)
  MRT and OIT under -gpu, no MSAA (#340 P6c, check_p6c):
    * the OIT gates are gone; OIT_CreateFBO refuses only samples > 1 under
      -gpu, said, before it makes a target, and sends r_oit 2 to 1, said
      and counted, on a device that cannot blend into R32F / RGBA32F;
      OIT_InitShader builds no MSAA resolve there;
    * up to RG_MAX_COLOR (2 .. 8) colour targets: glDrawBuffers takes
      ATT0 .. n-1 in order; each target is keyed with its own format and
      blend (draw buffer i's blend_eff_*), begun with its own clear
      (glClear's into all, glClearBufferfv (GL_COLOR, i) into i's), and
      RG_Frame_TargetHolds looks at all of them;
    * the device is asked COLOR_ATTACHMENT_BLEND (0x100) for R32F and
      RGBA32F; renderer_status reads P6c.
  MSAA under -gpu (#340 P6d, check_p6d):
    * R_RenderbufferStorageMultisample's -gpu arm is rg_target.c's
      (P6D_SEAMS), which defines the hidden texture and hands its sample
      count to RG_Res_TargetOnly; that rounds up to a count the device has
      for the format (RGT_SamplesFor, SDL_GPUTextureSupportsSampleCount)
      and re-creates the texture when the count changes; RGT_Realize makes
      it with RG_SampleCount (t->samples);
    * rgtarget_t ends in `int samples` with no tail padding (a
      COMPILE_TIME_ASSERT), as RG_Frame_BindTarget compares targets as
      bytes; RGTG_Complete sets it and says
      GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE for counts that differ, colour
      or depth; framebuffer 0 is 1;
    * the pipeline key has the target's samples and a2c, alpha to coverage
      only where samples > 1 and there is colour; the pipeline's
      multisample_state takes both;
    * RG_BlitFramebuffer resolves a multisampled colour blit as an empty
      render pass, LOAD and RESOLVE_AND_STORE into the 1x texture, nothing
      cycled, counted, checked (RGTG_Resolvable) before RG_Frame_Break;
      a depth blit with a multisampled side is declined;
    * GL_Init_NullGL takes gl_max_samples from RG_MaxSamples (), which asks
      RGBA8, RGBA16F and DEPTH24_STENCIL8, not the null table's 0;
      PP_NeedsPostProcess has the one -gpu arm P6D_NEEDS_PP (MSAA raises
      the chain: framebuffer 0 is single-sample);
    * vid_fsaamode under -gpu is counted (GL_SetSampleShading's arm,
      reached from PP_ApplySampleShading's); SSAO steps down under -gpu
      MSAA (SS_MsaaHeld in SS_Active) and SS_Blit's false stops both
      passes; OIT_CreateFBO's MSAA refusal (check_p6c) stays for P6e;
    * every tools/sweep-*-gpu.steps documents -fsaa, sweep-2d-gpu.steps
      both lines at -fsaa 0 (top risk 4); renderer_status reads P6d.
  the post-process chain on SDL_GPU render targets (#340 P4a-2,
  check_render_targets), which tools/sweep-pp-gpu.steps and tools/pp-diff.sh
  draw:
    * the chain runs under -gpu: PP_NeedsPostProcess names no backend, and
      GL_Init_NullGL reports the postprocess capability as
      GL_PostProcess_Available () says, not false;
    * every "is bloom on" in gl_postprocess.c is PP_BloomOn (), which is
      r_bloom.integer != 0 on both backends since P4e (it returned false
      under R_GPU () until then), so GL asks what it asked before;
    * rg_target.c is in RG_SOURCES; glCheckFramebufferStatus says
      GL_FRAMEBUFFER_UNSUPPORTED for a second colour attachment before it
      can say COMPLETE (OIT's MRT, P6: never silently one attachment);
      framebuffer 0 resolves to the scene target; a renderbuffer's texture
      drops SAMPLER; a blit ends the segment before it records, its colour
      half is SDL_BlitGPUTexture with a flip only for a rectangle given
      backwards, its depth half SDL_CopyGPUTextureToTexture between one
      format, and nothing after the blit marks the scene written: the
      segment's end before it is the scene's first pass, which already
      cleared every aspect (the old RG_Frame_SceneWritten call was dead,
      #548; tools/test_rg_target.py runs the rest of rg_target.c);
    * GL_DEPTH24_STENCIL8 is the scene's own depth format (RGT_Format), the
      scene's depth format is chosen sampler-capable first (RG_Frame_Init),
      a new render target is cleared once (RGT_Realize marks it unwritten,
      an issued upload unmarks it, RG_Res_RenderTarget queues the clear and
      RGF_EndSegment issues it before the copy pass), an upload into the
      bound target ends a segment that draws into or clears it (#548), and
      a draw samples a placeholder, not the texture it draws into;
    * rg_frame.c draws into the current target: RGF_BeginDraw takes the
      pipeline formats and the scissor clamp from rgf_tgt, and the
      first-pass clear is the scene's alone, a pass of its own even with
      nothing drawn or asked for; RG_Clear resolves a dirty target before
      it records the clear (#548).
  soft particles under -gpu (#340 P4b, check_soft_particles), which
  tools/sweep-softpart-gpu.steps and tools/softpart-diff.sh draw, and
  tools/test_soft_depth_gpu.py runs against rg_target.c:
    * GL_SoftDepth_Capture has no -gpu gate, and under -gpu its snapshot is
      GL_DEPTH24_STENCIL8 whatever the source -- the scene's own depth
      format there (RGT_Format), framebuffer 0's as much as pp_fbo's, and
      rg_target.c copies depth only between one format -- while GL keeps
      GL_DEPTH_COMPONENT24 for framebuffer 0; and under -gpu none is taken
      when the scene's depth format cannot be sampled (RG_DepthSampled):
      the placeholder bound for it reads as the near plane, which would
      fade every sprite out;
    * it reads the framebuffer bound for drawing (pp_fbo or framebuffer 0),
      not a fixed one;
    * it is taken after the opaque world and before the first translucent
      draw, in the view and in R_Mirror's reflected pass, which has a depth
      range of its own;
    * R_SoftParticleParams names no backend and folds glDepthRange in, so
      the shader's raw gl_FragCoord.z and the snapshot agree in the
      mirror's split ranges; salias_frag.glsl reads the snapshot with
      texelFetch at gl_FragCoord, under no backend conditional.
  the underwater screen warp and motion blur under -gpu (#340 P4c,
  check_screen_warp), which tools/sweep-warp-gpu.steps and
  tools/warp-diff.sh draw (tools/test_pp_time.py pins r_pp_time, the clock
  that makes them repeatable):
    * PP_BlitWith3DEffects, GL_PostProcess_End3D and PP_Time name no
      backend: one path, compared frame by frame;
    * PP_NeedsPostProcess raises the chain on r_waterwarp and r_motionblur
      alone, and gl_rsurf.c's legacy vertex wobble stays `r_waterwarp &&
      !GL_PostProcess_Active()` at its three sites, naming no backend: the
      fallback for no chain, which under -gpu before P4a-2 was every frame.
  bloom and HDR under -gpu (#340 P4e, check_bloom), which
  tools/sweep-bloom-gpu.steps and tools/bloom-diff.sh draw:
    * PP_BloomOn names no backend; PP_PushBloomParams writes the static
      bloom_params mirror and, under -gpu, flushes "BloomParams" and
      returns before any GL call; each of the three passes (bright,
      downsample, upsample) sets its viewport, binds its pyramid level and
      pushes its parameters before its R_DrawArrays (GL_TRIANGLES, 0, 3),
      and the upsamples draw between R_SetBlend (true) / R_SetBlendFunc
      (GL_ONE, GL_ONE) and the resting pair;
    * the pyramid levels are colour-only (no depth attachment), and
      RG_MakeKey turns the depth test off for a target with no depth, as GL
      runs none there;
    * RG_DrawArrays records from an empty VAO alone (RG_Buf_Bufferless)
      with the RG_VL_NONE layout, which RG_Pipeline_Init interns second,
      and the replay draws from the recorded first vertex and binds no
      vertex buffer for a draw with none;
    * GL_Init_NullGL turns float_color_buffer on before
      GL_PostProcess_Init, and RGT_Format maps GL_RGBA16F to
      R16G16B16A16_FLOAT (a colour target SDL_GPU guarantees).
  the compute passes' GL calls through seams (#340 P5a-1, check_compute),
  compute still off under -gpu:
    * gl_compute.c is a seam (SEAMS), after gl_fbo.c in the client's source
      list and inside `#ifndef USE_GLES` (the ES tier has no compute), and
      each of R_DispatchCompute, R_MemoryBarrier, R_DeleteProgram,
      R_MaxStorageBindings, R_ReadBuffer, R_ReadTexImage and
      R_StorageFormatOk has the GL arm it is named for, its parameters in
      order (COMPUTE_SEAMS); each SDL_GPU arm notes the call ("... (compute
      is P5a-2)") and answers neutrally, except R_MaxStorageBindings
      (RG_MaxStorageBindings, RGB_SSBO_POINTS, above LIGHT_SSBO_BINDING) and
      R_StorageFormatOk (false until P5a-2 probes the formats);
    * gl_pipeline.c's R_GetViewport is glGetIntegerv (GL_VIEWPORT) and,
      under -gpu, rg_frame.c's shadowed viewport, (0, 0, the frame) before
      one is set; gl_vbo.c's R_DrawElementsIndirect is the bare call, its
      -gpu arm RG_DrawElementsIndirect (P5c), under `#ifndef USE_GLES`;
    * gl_lightcluster.c, gl_worldcull.c, gl_ssao.c and the palette LUT's
      builder and free make no GL call an SDL_GPU arm does not exclude (the
      uniform-block bindings return under R_GPU (): the SPIR-V fixes the
      slots), each dispatch is followed at once by its barrier, groups and
      bits as before (COMPUTE_DISPATCHES), the binds the readback and the
      indirect draw read through stay right before them (COMPUTE_BINDS), the
      storage-format probes sit ahead of what they guard (COMPUTE_FORMATS),
      no other file reaches R_DeleteProgram or a dispatch, barrier or
      readback seam, and R_DrawWorldCulled alone R_DrawElementsIndirect;
    * the gates that keep the passes off stay, ahead of what they guard
      (COMPUTE_GATES, besides
      caps.compute_shaders, R_BuildWorldCull's and the light cluster's
      STANDIN_PINS), and R_Shadow_Prepare returns under R_GPU () before the
      cube maps (GPU_GATES), which the cluster, running under -gpu since
      P5b, would otherwise wake.
  the compute backend and the GPU palette LUT under -gpu (#340 P5a-2,
  check_compute_backend), which tools/sweep-lut-gpu.steps and
  tools/lut-diff.sh check:
    * each compute seam's SDL_GPU arm is the backend call of its name, its
      parameters in order (COMPUTE_SEAMS), and R_BindImageTexture's is
      RG_BindImageTexture: the image units are shadowed, not noted;
    * GL_Init_NullGL turns compute_shaders and indirect_draw on before
      GL_PostProcess_Init (which builds the LUT); the cull, Hi-Z and SSAO
      gates stay (the light cluster's lifted in P5b); RGF_StandinExpected excuses
      LightBuffer while R_LightCluster_Available () is false, the per-frame
      truth, which is lc_valid_this_frame;
    * RG_CheckStage reads a compute stage's set 1 (RG_MakeCompute passes
      it, the graphics stages -1): its storage images at 0..n-1 and its
      read-write buffers after them, held to the reflection row's counts;
      every image in engine/shaders/*_comp.glsl is IMGBIND(b, fmt), one
      number for the GL image unit and the Vulkan set-1 binding (layout.inc
      spells both arms with b), dense from 0 in each file, and rg_compute.c
      binds stage image N from image unit N;
    * rg_compute_points is exactly the GL point of every SSBO_RO / SSBO_RW
      block a compute stage declares that rg_storage_points lacks;
    * rg_compute.c: one compute pass per dispatch, begun after
      RG_Frame_ComputeBegin (the segment's draws land first, or its uploads
      alone in a copy pass), every read-write buffer bound with cycle false,
      an image cycled only when RG_Res_StorageImage says the dispatch
      overwrites all of it (write-only, one level, one layer, every texel
      covered); each uniform block pushed from its flushed mirror;
    * RG_BindImageTexture adds the storage usage before the texture is
      made, and re-creates (counted) one made without it; RG_TexImage keeps
      it across a re-definition;
    * the readbacks: RG_Frame_Readback lands what is recorded first and
      submits through RGF_SubmitMidFrame, which waits on a fence and runs
      none of the end-of-frame work (RG_Buf_EndFrame would rewind the
      storage stream mid-frame); RGF_CopyOnly runs no render pass;
    * sync validation's two read-after-write hazards stay fixed: an element
      buffer is made without VERTEX usage (SDL returns a buffer to its first
      usage after a copy, vertex before index), and the stream's indices
      are drawn from an INDEX-only copy of the stream, rgf_ibuf;
    * gl_postprocess.c's builder names u_palette's unit (R_ProgramSamplerUnit)
      before it dispatches, and r_softemu_lutcheck reads the LUT through
      R_ReadTexImage and no GL entry point.
  clustered dynamic lights and GPU lightstyles under -gpu (#340 P5b,
  check_light_cluster), which tools/sweep-dlight-gpu.steps and
  tools/dlight-diff.sh check:
    * no function in gl_lightcluster.c but LC_BindParamsBlock and
      LC_UploadAndDispatch names R_GPU: R_LightCluster_Build's gate and
      R_LightCluster_ShadesWorld's went together (a yes from ShadesWorld
      with no grid stands the CPU dlights down and the world goes unlit; a
      grid with ShadesWorld still no lights it twice);
    * LcParams is a registered mirror under -gpu: LC_BindParamsBlock
      registers lc_params by the name lightcluster_comp.glsl gives the
      block, and LC_UploadAndDispatch fills every member, then flushes it
      (-gpu) or uploads it (GL), the light buffer's styles and lights land
      and are bound at LIGHT_SSBO_BINDING, and only then the grid is bound
      and the pass dispatched;
    * the pass samples nothing, so its dispatch never pays the submit and
      fence wait a sampling one does (RG_Frame_ComputeBegin), and
      RGF_SubmitMidFrame counts every wait it makes (renderer_status);
    * R_Shadow_Prepare's -gpu gate (GPU_GATES) stays until P6.
  the GPU world cull and its indirect draws under -gpu, Hi-Z still off
  (#340 P5c, check_world_cull), which tools/sweep-cull-gpu.steps and
  tools/cull-diff.sh check:
    * R_BuildWorldCull no longer returns under R_GPU (); CullParams is a
      registered mirror (WC_BindCullParamsBlock registers cull_params, a
      file-scope cull_params_t, by the name cull.inc gives the block, ahead
      of every GL call), and u_hiz_pyramid is named unit 1 for -gpu
      through R_ProgramSamplerUnit;
    * R_DispatchWorldCull, in order: the dropped-dispatch count read; the
      PVS streamed and bound at point 2; the clear's CullParams filled, then
      flushed (-gpu) or uploaded (GL), the indirect buffer bound and the
      clear dispatched; the mark's: unit 1 emptied under -gpu when Hi-Z is
      off (a sampled placeholder costs no submit and wait), the counters
      zeroed, the block filled -- framecount among it -- and flushed or
      uploaded, the dispatch; whether either dispatch was dropped; the
      counters read (GL: R_ReadBuffer, -gpu: RG_ReadBufferAsync) and, under
      -gpu, every landed read collected and printed in order;
    * R_DrawWorldCulled draws nothing on a frame a cull dispatch was dropped
      (WC_CullRan, ahead of its first bind), and under -gpu the destination
      index buffer is made through the element target with VAO 0 bound;
    * the backend: RG_DrawElementsIndirect takes the bound
      GL_DRAW_INDIRECT_BUFFER's command (RG_Buf_Indirect, inside the
      buffer) and the VAO's element buffer, stamps both read and records an
      RGD_INDIRECT draw, which the replay draws with
      SDL_DrawGPUIndexedPrimitivesIndirect, one command; renderer_status
      counts them per frame, with the dispatches dropped in it;
    * the asynchronous readbacks: a request lands what is recorded first
      and downloads in the frame's command buffer; the frame's submit takes
      a fence only when one is aboard, a mid-frame submit marks them done
      once its wait returns (and failed when it fails), each frame's start
      ages them, a collect maps only a completed one, and shutdown waits
      for the device before releasing them;
    * a dispatch waits for the queue only when a sampler would read an
      engine texture rather than a placeholder (RG_Res_UnitHolds, exactly
      RG_Res_ForDraw's first test).
  the Hi-Z pyramid under -gpu (#340 P5d, check_hiz), which
  tools/sweep-hiz-gpu.steps and tools/hiz-diff.sh check:
    * R_HiZ_Available's -gpu arm answers no only on a device whose scene
      depth cannot be sampled (RG_DepthSampled), and R_HiZ_EnsureResources
      asks R_StorageFormatOk (GL_R32F) before it makes the programs
      (COMPUTE_GATES, COMPUTE_FORMATS);
    * HizParams is a registered mirror (WC_BindHizParamsBlock registers
      hiz_params, a file-scope hiz_params_t, ahead of every GL call);
      R_BuildHiZForNextFrame fills it and flushes (-gpu) or uploads (GL) it
      before the copy's dispatch, and each level's CullParams the same way
      in the cull's own mirror; the dropped-dispatch count is read before
      the first dispatch, and a pyramid with a dropped level is not valid;
    * both programs name their sampler's unit, 0, through
      R_ProgramSamplerUnit; the standalone depth copy is made in the
      scene's own depth format under -gpu (GL_DEPTH24_STENCIL8 on its
      depth-stencil attachment), and a copy the backend declines leaves no
      pyramid;
    * a frame whose cull dispatch was dropped forgets the kept view
      (R_HiZ_ForgetView) as it skips its indirect draws;
    * the backend: a storage image whose texture one of the stage's
      samplers reads (RGC_ImageSampled) is written through a scratch
      texture (RG_Res_StorageScratch: storage usage alone, never cycled,
      the level's texels copied in first unless a write-only dispatch
      covers the level), copied into the level after the pass;
    * worldcull_verify runs cull_mark's Hi-Z test on the CPU, against the
      pyramid read back (R_ReadTexImage, each level held to the reduce of
      the one below); asked with Hi-Z on, it runs right after the next mark
      dispatch, before the frame's end rebuilds the pyramid it read.
  SSAO under -gpu (#340 P5e, check_ssao), which tools/sweep-ssao-gpu.steps
  and tools/ssao-diff.sh check:
    * R_SSAO_WantsSceneFBO has no -gpu gate; it asks SS_DeviceWhy, which
      probes the device once (under -gpu a scene depth the device cannot
      sample ahead of the storage probes: COMPUTE_GATES) and keeps the
      answer; a failure is printed once, R_SSAO_CaptureWorld counts the
      scenes it held off, and renderer_status asks the device whatever
      r_ssao is (R_SSAO_Status);
    * SsaoParams is a registered mirror (SS_BuildPrograms registers
      ss_params, a file-scope ssao_params_t, in place of ss_ubo), and
      SS_Upload flushes it, ahead of every GL call, each time: the prepare,
      both filters and the composite each get their own;
    * the compute stages' samplers get, under -gpu alone, the units their
      shaders' TEXBIND2 give GL (SS_BindSamplers), so GL's calls are what
      they were; Hi-Z's (R_HiZ_EnsureResources) likewise;
    * the mip pass binds mip 0 and the tile tags read-write (SIMULTANEOUS
      storage under -gpu) and clears the tags before its dispatch;
    * under -gpu the Hilbert table is R32UI: SDL_GPU refuses SAMPLER on an
      8- or 16-bit integer format.

Usage: test_rg_sources.py [--root DIR]
"""
from pathlib import Path
import argparse
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
errors = []


def fail(msg):
    errors.append(msg)


def strip_c_comments(text):
    out, i, n = [], 0, len(text)
    while i < n:
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text[i] == '"':
            # keep string literals (an #include "rg_device.h" is one) but do
            # not let a quote inside a comment desync anything
            j = i + 1
            while j < n and text[j] != '"' and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


GUARD = re.compile(r"#\s*(?:ifdef\s+USE_SDL_GPU\b|if\s+defined\s*\(\s*USE_SDL_GPU\s*\)\s*$)")
SYMBOL = re.compile(r"\b(?:RG_\w+|rg_\w+|R_GPU)\b|\"rg_device\.h\"")


def check_c(path, rel):
    """Every backend reference is under an #ifdef USE_SDL_GPU arm."""
    stack = []  # per open conditional: True if this arm is a USE_SDL_GPU arm
    for ln, line in enumerate(strip_c_comments(path.read_text(errors="replace")).splitlines(), 1):
        s = line.strip()
        d = re.match(r"#\s*(if|ifdef|ifndef|elif|else|endif)\b", s)
        if d:
            kw = d.group(1)
            if kw in ("if", "ifdef", "ifndef"):
                stack.append(bool(GUARD.match(s)))
            elif kw in ("elif", "else"):
                if stack:
                    stack[-1] = False   # the other arm of `#ifdef USE_SDL_GPU`
            elif stack:
                stack.pop()
        for m in SYMBOL.finditer(line):
            tok = m.group(0)
            if tok.startswith("R_GPU") and re.match(r"R_GPU\w", line[m.start():m.start() + 6]):
                continue
            if not any(stack):
                fail("%s:%d: `%s` outside #ifdef USE_SDL_GPU -- builds without the SDL_GPU "
                     "backend (GLES, WEBSOFT, dedicated) would not compile or link" % (rel, ln, tok))


def functions(code):
    """[(name, open, close)] for each top-level function body in comment-
    stripped C: the name is the last identifier before the header's '('."""
    out, depth, i, n = [], 0, 0, len(code)
    start = None
    while i < n:
        c = code[i]
        if c == '"' or c == "'":
            j = i + 1
            while j < n and code[j] != c and code[j] != "\n":
                j += 2 if code[j] == "\\" else 1
            i = j + 1
            continue
        if c == "{":
            if depth == 0:
                head = code[max(0, i - 400):i]
                m = re.search(r"(\w+)\s*\([^;{}]*\)\s*$", head)
                start = (m.group(1) if m else None, i)
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0 and start:
                out.append((start[0], start[1], i))
                start = None
        i += 1
    return out


# The loaders SDL_GPU mode never reaches: GL_Init returns into GL_Init_NullGL
# before calling either of the first two, and before its own loads.
VIDSDL_LOADERS = ("GL_Init_Functions", "GL_LoadFunctionPointers", "GL_Init")
GPU_SKIP = re.compile(r"if\s*\(\s*!\s*R_GPU\s*\(\s*\)\s*\)\s*(?:#\s*endif\s*)?$")


def check_proc_loads(root):
    """No SDL_GL_GetProcAddress load runs under -gpu.  rg_null.c's stubs fill
    every gl_func.h pointer; a later load finds no GL library and writes NULL
    over one, which crashes on the first call far from the load (a stray
    reload in GL_PostProcess_Init did exactly that, #340 P0)."""
    vid = root / "engine/h2shared/gl_vidsdl.c"
    for p in sorted((root / "engine").rglob("*.c")):
        rel = p.relative_to(root)
        if re.match(r"rg_\w+\.c$", p.name) or ("rust" in rel.parts and "target" in rel.parts):
            continue
        code = strip_c_comments(p.read_text(errors="replace"))
        if "SDL_GL_GetProcAddress" not in code:
            continue
        funcs = functions(code)
        for m in re.finditer(r"\bSDL_GL_GetProcAddress\b", code):
            ln = code.count("\n", 0, m.start()) + 1
            fn = next((f for f in funcs if f[1] < m.start() < f[2]), None)
            if p == vid and fn and fn[0] in VIDSDL_LOADERS:
                continue
            # walk outwards through the enclosing blocks for an `if (!R_GPU())`
            ok, pos, depth = False, m.start(), 0
            while pos > (fn[1] if fn else 0):
                pos -= 1
                if code[pos] == "}":
                    depth += 1
                elif code[pos] == "{":
                    if depth:
                        depth -= 1
                    elif GPU_SKIP.search(code[max(0, pos - 200):pos].rstrip()):
                        ok = True
                        break
            if not ok:
                fail("%s:%d: SDL_GL_GetProcAddress outside an `if (!R_GPU())` block -- under -gpu "
                     "there is no GL library, and the NULL it returns overwrites rg_null.c's stub"
                     % (rel, ln))
    # GL_Init has to leave for GL_Init_NullGL before any load, and the two
    # loader functions have to be called from GL_Init alone.
    code = strip_c_comments(vid.read_text())
    funcs = {f[0]: f for f in functions(code)}
    gi = funcs.get("GL_Init")
    if not gi:
        fail("gl_vidsdl.c: no GL_Init")
        return
    body = code[gi[1]:gi[2]]
    arm = re.search(r"if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*\{\s*GL_Init_NullGL\s*\(\s*\)\s*;\s*return\s*;", body)
    first = min([body.find(s) for s in ("SDL_GL_GetProcAddress", "GL_Init_Functions",
                                          "GL_LoadFunctionPointers") if s in body] or [len(body)])
    if not arm or arm.start() > first:
        fail("gl_vidsdl.c: GL_Init does not return into GL_Init_NullGL under R_GPU() before its "
             "first GL load")
    for name in ("GL_Init_Functions", "GL_LoadFunctionPointers"):
        for m in re.finditer(r"\b%s\s*\(" % name, code):
            fn = next((f for f in funcs.values() if f[1] < m.start() < f[2]), None)
            if fn and fn[0] != "GL_Init":
                fail("gl_vidsdl.c:%d: %s called from %s, not GL_Init -- a path SDL_GPU mode "
                     "may reach" % (code.count("\n", 0, m.start()) + 1, name, fn[0]))


def cmake_blocks(text):
    """(line, kind, condition, depth-stack-of-conditions) for each line."""
    stack, out = [], []
    for ln, raw in enumerate(text.splitlines(), 1):
        line = raw.split("#", 1)[0]
        m = re.match(r"\s*(if|elseif|else|endif)\s*\((.*)\)\s*$", line, re.I)
        if m:
            kw, cond = m.group(1).lower(), " ".join(m.group(2).split())
            if kw == "if":
                stack.append(cond)
            elif kw in ("elseif", "else"):
                if stack:
                    stack[-1] = "NOT(%s)" % stack[-1] if kw == "else" else cond
            elif stack:
                stack.pop()
            out.append((ln, line, list(stack)))
            continue
        out.append((ln, line, list(stack)))
    return out


def message_lines(text):
    """Line numbers spanned by message(...) calls (string arguments only)."""
    out = set()
    for m in re.finditer(r'\bmessage\s*\((?:[^()"]|"(?:[^"\\]|\\.)*")*\)', text):
        first = text.count("\n", 0, m.start()) + 1
        out.update(range(first, first + m.group(0).count("\n") + 1))
    return out


def check_cmake(root):
    path = root / "engine/CMakeLists.txt"
    text = path.read_text()
    rows = cmake_blocks(text)
    first_test = None
    force_line = None
    rg_named = 0
    in_message = message_lines(text)
    for ln, line, stack in rows:
        if re.search(r"\brg_\w+\.c\b", line):
            rg_named += 1
            if not stack or stack[-1] != "USE_SDL_GPU":
                fail("CMakeLists.txt:%d: rg_*.c named outside `if(USE_SDL_GPU)`" % ln)
        if re.search(r"\bRG_SOURCES\b", line) and not re.search(r"set\s*\(\s*RG_SOURCES\b", line):
            if not re.match(r"\s*\$\{RG_SOURCES\}\s*$", line):
                fail("CMakeLists.txt:%d: RG_SOURCES used other than as a line of ALL_SOURCES" % ln)
        # A message() may tell the user to pass -DUSE_SDL_GPU=OFF; that
        # defines nothing.
        if ln not in in_message and re.search(
                r"add_definitions\s*\([^)]*USE_SDL_GPU|-DUSE_SDL_GPU\b|"
                r"add_compile_definitions\s*\([^)]*USE_SDL_GPU", line):
            fail("CMakeLists.txt:%d: USE_SDL_GPU as a directory-wide definition; it must reach "
                 "only the client, through CLIENT_DEFINITIONS" % ln)
        if re.match(r"\s*if\s*\(\s*USE_SDL_GPU\s+AND\s*\(.*USE_GLES.*EMSCRIPTEN.*GL_DLSYM", line):
            force_line = ln
            # rg_device.c calls SDL_GetGPUDeviceProperties, new in SDL 3.4
            if not re.search(r"SDL3_VERSION\s+VERSION_LESS\s+3\.4", line):
                fail("CMakeLists.txt:%d: USE_SDL_GPU is not forced off below SDL 3.4" % ln)
        elif re.search(r"\bif\s*\(\s*USE_SDL_GPU\b", line) and first_test is None:
            first_test = ln
    if not rg_named:
        fail("CMakeLists.txt: no rg_*.c source listed -- the SDL_GPU backend is never built")
    if force_line is None:
        fail("CMakeLists.txt: no `if(USE_SDL_GPU AND (USE_GLES OR EMSCRIPTEN OR NOT \"GL_DLSYM\" "
             "IN_LIST CLIENT_DEFINITIONS))` forcing the option off")
    elif first_test is not None and first_test < force_line:
        fail("CMakeLists.txt:%d: USE_SDL_GPU tested before it is forced off for GLES/web (line %d)"
             % (first_test, force_line))
    else:
        nxt = [l for n, l, _ in rows if n == force_line + 1]
        if not nxt or not re.match(r"\s*set\s*\(\s*USE_SDL_GPU\s+OFF\s*\)", nxt[0]):
            fail("CMakeLists.txt:%d: the forcing `if` must be followed by set(USE_SDL_GPU OFF)"
                 % force_line)
    if not re.search(r"list\s*\(\s*APPEND\s+CLIENT_DEFINITIONS\s+USE_SDL_GPU\s*\)", text):
        fail("CMakeLists.txt: USE_SDL_GPU never appended to CLIENT_DEFINITIONS")
    # RG_SOURCES must be in the client's ALL_SOURCES and no server list
    m = re.search(r"set\s*\(\s*ALL_SOURCES\b(.*?)\)", text, re.S)
    if not m or "${RG_SOURCES}" not in m.group(1):
        fail("CMakeLists.txt: ${RG_SOURCES} missing from ALL_SOURCES")
    for lst in ("SERVER_SOURCES", "HWSV_SOURCES"):
        for mm in re.finditer(r"(?:set|list)\s*\(\s*(?:APPEND\s+)?%s\b(.*?)\)" % lst, text, re.S):
            if "RG_SOURCES" in mm.group(1) or re.search(r"\brg_\w+\.c", mm.group(1)):
                fail("CMakeLists.txt: %s carries the SDL_GPU backend" % lst)


# The seams that carry SDL_GPU arms, and the functions in each the arm rule
# covers (None: every function in the file).
SEAMS = {
    "engine/h2shared/gl_texcreate.c": None,
    "engine/h2shared/gl_texbind.c": None,
    # framebuffers and renderbuffers (#340 P4a-1)
    "engine/h2shared/gl_fbo.c": None,
    # compute dispatch, barriers, readback (#340 P5a-1)
    "engine/h2shared/gl_compute.c": None,
    "engine/h2shared/gl_pipeline.c": None,
    "engine/h2shared/gl_uniforms.c": None,
    "engine/h2shared/gl_vbo.c": None,
    # The rest of gl_shader.c is GL program set-up the seam calls into;
    # only the creation entry point and the sampler-unit pair (#340 P2a)
    # are the seam.
    "engine/h2shared/gl_shader.c": {"R_Program_Create", "R_ProgramSamplerLoc",
                                    "R_ProgramSamplerUnit"},
    # The rest of gl_buffer.c is the GL 4.3 frame ring and the indexed
    # binding cache, which -gpu leaves on the null table; the buffer and
    # vertex-array entry points (#340 P2d), the indexed bindings and
    # GL_Upload (P2e) are the seam.
    "engine/h2shared/gl_buffer.c": {"GL_BindBuffer", "R_GenBuffers", "R_DeleteBuffers", "R_BufferData",
                                    "R_BufferSubData", "R_GenVertexArrays", "R_DeleteVertexArrays",
                                    "R_BindVertexArray", "R_EnableVertexAttribArray",
                                    "R_DisableVertexAttribArray", "R_VertexAttribPointer",
                                    "R_VertexAttribIPointer", "R_VertexAttrib4f",
                                    # the indexed bindings and the stream (#340 P2e)
                                    "GL_BindBufferBase", "GL_BindBufferRange", "GL_BindBuffersRange",
                                    "GL_Upload"},
}
# Functions that make GL calls with no arm, and why that is safe under -gpu.
UNARMED_OK = {
    ("engine/h2shared/gl_uniforms.c", "R_Uniforms_Shutdown"):
        (r"ubo_\w+", "every call is under `if (ubo_*)`; R_Uniforms_Init's arm creates no buffer, "
                     "so each is 0"),
    ("engine/h2shared/gl_vbo.c", "GL_VBO_Shutdown"):
        (r"imm_\w+", "every call is under `if (imm_*)`; GL_VBO_Init's arm returns before creating any"),
}
GL_CALL = re.compile(r"\bgl[A-Z]\w*_fp\s*\(")


def skip_ws_pp(s, i):
    """Past whitespace and whole preprocessor lines (#endif between an arm's
    statement and its else, say)."""
    while i < len(s):
        if s[i].isspace():
            i += 1
        elif s[i] == "#" and (i == 0 or s.rfind("\n", 0, i) == i - 1 or not s[s.rfind("\n", 0, i) + 1:i].strip()):
            j = s.find("\n", i)
            i = len(s) if j < 0 else j + 1
        else:
            break
    return i


def stmt_end(s, i):
    """End of the statement starting at s[i]: a balanced block, or up to the
    first `;` outside parentheses."""
    i = skip_ws_pp(s, i)
    # `if (...) stmt [else stmt]`, as an arm's else often is: the whole
    # statement, not up to the first `;` inside its body.
    m = re.match(r"if\s*\(", s[i:])
    if m:
        depth, j = 0, i + m.end() - 1
        for j in range(j, len(s)):
            depth += {"(": 1, ")": -1}.get(s[j], 0)
            if depth == 0:
                break
        e = stmt_end(s, j + 1)
        k = skip_ws_pp(s, e)
        if re.match(r"else\b", s[k:]):
            e = stmt_end(s, k + 4)
        return e
    if i < len(s) and s[i] == "{":
        depth = 0
        for j in range(i, len(s)):
            depth += {"{": 1, "}": -1}.get(s[j], 0)
            if depth == 0:
                return j + 1
        return len(s)
    depth = 0
    for j in range(i, len(s)):
        if s[j] == "(":
            depth += 1
        elif s[j] == ")":
            depth -= 1
        elif s[j] == ";" and depth == 0:
            return j + 1
    return len(s)


def dead_spans(s):
    """[(begin, end)] of text inside `#if 0` (until its #else / #endif)."""
    spans, stack = [], []
    for m in re.finditer(r"^[ \t]*#\s*(if|ifdef|ifndef|elif|else|endif)\b([^\n]*)", s, re.M):
        kw, rest = m.group(1), m.group(2).strip()
        if kw in ("if", "ifdef", "ifndef"):
            stack.append([kw == "if" and rest == "0", m.end()])
        elif not stack:
            continue
        elif kw in ("else", "elif"):
            if stack[-1][0]:
                spans.append((stack[-1][1], m.start()))
                stack[-1][0] = False
        else:
            top = stack.pop()
            if top[0]:
                spans.append((top[1], m.start()))
    return spans


def returns_always(s, b, e):
    """The statement s[b:e] ends in an unconditional return."""
    body = s[b:e].strip()
    if body.startswith("{"):
        body = body[1:-1]
        depth, last = 0, 0
        for i, ch in enumerate(body):
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    last = i + 1
            elif ch == ";" and depth == 0:
                nxt = body[i + 1:].strip()
                if nxt:
                    last = i + 1
        body = body[last:]
    return re.fullmatch(r"\s*return\b[^;{}]*;\s*", body) is not None


def gpu_arms(s):
    """Each `if (R_GPU ())` / `if (!R_GPU ())`: (start, negated, then, else),
    then/else as (begin, end) spans, else None when there is no else."""
    out = []
    dead = dead_spans(s)
    for m in ARM.finditer(s):
        if any(a <= m.start() < z for a, z in dead):
            continue
        neg = "!" in m.group(0)
        b = skip_ws_pp(s, m.end())
        e = stmt_end(s, b)
        k = skip_ws_pp(s, e)
        els = None
        if re.match(r"else\b", s[k:]):
            eb = skip_ws_pp(s, k + 4)
            els = (eb, stmt_end(s, eb))
        out.append((m.start(), neg, (b, e), els))
    return out


def excluded(s, arms, c):
    """A GL call at s[c] that -gpu cannot reach: in an `if (!R_GPU ())` body,
    in the else of an `if (R_GPU ())`, or after an `if (R_GPU ())` whose body
    returns, with the block that arm sits in still open at the call."""
    for start, neg, (tb, te), els in arms:
        if neg and tb <= c < te:
            return True
        if not neg and els and els[0] <= c < els[1]:
            return True
        if not neg and te <= c and returns_always(s, tb, te):
            depth = 0
            for ch in s[te:c]:
                depth += {"{": 1, "}": -1}.get(ch, 0)
                if depth < 0:
                    break
            else:
                return True
    return False


def in_name_guard(code, pos, name_rx):
    """True if the innermost block around `pos` is the body of `if (name)`,
    name matching name_rx."""
    depth = 0
    while pos > 0:
        pos -= 1
        if code[pos] == "}":
            depth += 1
        elif code[pos] == "{":
            if depth:
                depth -= 1
            else:
                return re.search(r"\bif\s*\(\s*(?:%s)\s*\)\s*$" % name_rx,
                                 code[max(0, pos - 120):pos]) is not None
    return False
ARM = re.compile(r"\bif\s*\(\s*!?\s*R_GPU\s*\(\s*\)\s*\)")


def check_seams(root):
    """Every GL call in a seam has an SDL_GPU arm ahead of it."""
    seen_ok = set()
    nfuncs = 0
    for rel, only in SEAMS.items():
        path = root / rel
        if not path.exists():
            fail("%s: seam file missing" % rel)
            continue
        code = strip_c_comments(path.read_text(errors="replace"))
        if rel != "engine/h2shared/gl_pipeline.c" and re.search(r"#\s*define\s+RP_GL\b", code):
            fail("%s: defines RP_GL -- the skip-under-R_GPU wrapper is gl_pipeline.c's, and only "
                 "its definition is checked" % rel)
        funcs = functions(code)
        names = {f[0] for f in funcs}
        for want in (only or ()):
            if want not in names:
                fail("%s: no %s -- the seam this check covers is gone" % (rel, want))
        for name, start, end in funcs:
            if only is not None and name not in only:
                continue
            body = code[start:end]
            # RP_GL(...) wraps a call in its own arm: blank those calls out,
            # keeping offsets so a line number still lands on the source.
            # Only gl_pipeline.c's RP_GL, whose definition is checked below.
            bare = body
            if rel == "engine/h2shared/gl_pipeline.c":
                bare = re.sub(r"\bRP_GL\s*\((?:[^()]|\([^()]*(?:\([^()]*\))*[^()]*\))*\)",
                              lambda m: re.sub(r"[^\n]", " ", m.group(0)), body)
            calls = [m.start() for m in GL_CALL.finditer(bare)]
            if not calls:
                continue
            nfuncs += 1
            if (rel, name) in UNARMED_OK:
                seen_ok.add((rel, name))
                name_rx, why = UNARMED_OK[(rel, name)]
                guarded = all(in_name_guard (bare, c, name_rx) for c in calls)
                if not guarded:
                    fail("%s: %s makes a GL call outside an `if (%s)` guard -- UNARMED_OK no longer "
                         "holds (%s)" % (rel, name, name_rx, why))
                continue
            arms = gpu_arms(bare)
            for c in calls:
                if not excluded(bare, arms, c):
                    ln = code.count("\n", 0, start + c) + 1
                    fail("%s:%d: %s makes a GL call no SDL_GPU arm excludes -- under -gpu it lands "
                         "in the null table (#340 P1c)" % (rel, ln, name))
                    break
    for key in UNARMED_OK:
        if key not in seen_ok:
            fail("%s: UNARMED_OK names %s, which makes no GL call any more -- drop the entry"
                 % key)
    # RP_GL's SDL_GPU arm must skip the call under R_GPU().
    pipe = strip_c_comments((root / "engine/h2shared/gl_pipeline.c").read_text())
    m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*#\s*define\s+RP_GL\s*\(\s*call\s*\)([^\n]*)\n"
                  r"\s*#\s*else\s*\n\s*#\s*define\s+RP_GL\s*\(\s*call\s*\)([^\n]*)\n", pipe)
    if not m:
        fail("gl_pipeline.c: no `#ifdef USE_SDL_GPU / #define RP_GL(call) ... / #else / #define "
             "RP_GL(call) ...` pair")
    else:
        if not re.search(r"if\s*\(\s*!\s*R_GPU\s*\(\s*\)\s*\)\s*\{?\s*call\s*;", m.group(1)):
            fail("gl_pipeline.c: RP_GL's USE_SDL_GPU arm does not skip `call` under R_GPU ()")
        if not re.fullmatch(r"\s*(?:do\s*\{\s*call\s*;\s*\}\s*while\s*\(\s*0\s*\)|call)\s*", m.group(2)):
            fail("gl_pipeline.c: RP_GL's other arm must be the bare call, `do { call; } while (0)`")
    return nfuncs


def check_internal_header(root):
    """rg_internal.h is the backend's own; only rg_*.c include it."""
    n = 0
    for p in sorted((root / "engine").rglob("*")):
        if p.suffix not in (".c", ".h") or not p.is_file():
            continue
        rel = p.relative_to(root)
        if "rust" in rel.parts and "target" in rel.parts:
            continue
        code = strip_c_comments(p.read_text(errors="replace"))
        if re.search(r'#\s*include\s*"rg_internal\.h"', code):
            if re.match(r"rg_\w+\.c$", p.name):
                n += 1
            else:
                fail("%s: includes rg_internal.h, the SDL_GPU backend's private header -- a seam "
                     "includes rg_device.h" % rel)
    if not n:
        fail("no rg_*.c includes rg_internal.h -- the backend split is gone")


def strip_cmake_comments(text):
    """text with every `# ...` comment blanked, a # inside "..." kept."""
    out, quoted = [], False
    for line in text.splitlines():
        res, i = [], 0
        while i < len(line):
            c = line[i]
            if quoted:
                if c == "\\":
                    res.append(line[i:i + 2])
                    i += 2
                    continue
                if c == '"':
                    quoted = False
            elif c == '"':
                quoted = True
            elif c == "#":
                break
            res.append(c)
            i += 1
        out.append("".join(res))
    return "\n".join(out)


def cmake_statements(text):
    """(first line, command name, argument text, stack at that line) for each
    top-level CMake command call, comments stripped."""
    code = strip_cmake_comments(text)
    stacks = {ln: stack for ln, _, stack in cmake_blocks(text)}
    out = []
    for m in re.finditer(r"\b(\w+)\s*\(((?:[^()\"]|\"[^\"]*\"|\([^()]*\))*)\)", code):
        ln = code.count("\n", 0, m.start()) + 1
        out.append((ln, m.group(1).lower(), m.group(2), stacks.get(ln, [])))
    return out


def check_spirv_build(root):
    """Decision 6: the client embeds the SPIR-V, so glslangValidator is
    required with USE_SDL_GPU and with it alone."""
    text = (root / "engine/CMakeLists.txt").read_text()
    stmts = cmake_statements(text)
    on = lambda stack: "USE_SDL_GPU" in stack
    rule = "#340 decision 6: glslangValidator is required only where USE_SDL_GPU is on"

    fps = [s for s in stmts if s[1] == "find_program" and re.match(r"\s*GLSLANG_VALIDATOR\b", s[2])]
    if not fps:
        fail("CMakeLists.txt: no find_program(GLSLANG_VALIDATOR ...)")
    for ln, _, args, _ in fps:
        if re.search(r"\bREQUIRED\b", args):
            fail("CMakeLists.txt:%d: find_program(GLSLANG_VALIDATOR ... REQUIRED) -- GLES, web and "
                 "server builds would need glslang (%s)" % (ln, rule))

    # Every configure error about a missing glslang sits in the USE_SDL_GPU arm,
    # and there is one there that tells the user the way out.
    code = strip_cmake_comments(text)
    required = False
    for m in re.finditer(r"\bif\s*\(\s*NOT\s+GLSLANG_VALIDATOR\s*\)(.*?)\bendif\s*\(", code, re.S):
        ln = code.count("\n", 0, m.start()) + 1
        stack = [s for l, _, s in cmake_blocks(text) if l == ln][0][:-1]
        if re.search(r"FATAL_ERROR|SEND_ERROR", m.group(1)):
            if not on(stack):
                fail("CMakeLists.txt:%d: a missing glslangValidator fails configure outside "
                     "`if(USE_SDL_GPU)` (%s)" % (ln, rule))
            elif re.search(r"USE_SDL_GPU=OFF", m.group(1)):
                required = True
    if not required:
        fail("CMakeLists.txt: no `if(NOT GLSLANG_VALIDATOR)` FATAL_ERROR under `if(USE_SDL_GPU)` "
             "naming -DUSE_SDL_GPU=OFF -- an SDL_GPU build without glslang would fail late, or "
             "link no shaders")

    # Two custom commands, both under USE_SDL_GPU: CompileSpirv writes the
    # stamp, depending on the shader sources; EmbedSpirv writes spirv_gen.c,
    # depending on the stamp.  Only RG_SOURCES carries spirv_gen.c.
    def p_script(name, args):
        return re.search(r"-P\s+\S*/%s\.cmake" % name, args)
    embeds = [s for s in stmts if p_script("EmbedSpirv", s[2])]
    if not embeds:
        fail("CMakeLists.txt: EmbedSpirv.cmake is never run -- the client would embed no SPIR-V")
    for ln, cmd, args, stack in embeds:
        if not on(stack):
            fail("CMakeLists.txt:%d: EmbedSpirv.cmake runs outside `if(USE_SDL_GPU)` (%s)" % (ln, rule))
        if cmd != "add_custom_command" or not re.search(r"\bOUTPUT\s+\$\{SPIRV_GEN_C\}", args):
            fail("CMakeLists.txt:%d: EmbedSpirv.cmake must run from the add_custom_command whose "
                 "OUTPUT is ${SPIRV_GEN_C}" % ln)
        elif p_script("CompileSpirv", args):
            fail("CMakeLists.txt:%d: the embed command also compiles; then `--target shaders_spirv` "
                 "cannot produce the .spv a stale gl_progid_refl.h is regenerated from" % ln)
        elif not re.search(r"\bDEPENDS\b[^)]*\$\{SPIRV_STAMP\}", args):
            fail("CMakeLists.txt:%d: the embed command does not DEPEND on ${SPIRV_STAMP}, so it "
                 "can embed before (or without) the compile" % ln)
    stamps = [s for s in stmts if s[1] == "add_custom_command" and
              re.search(r"\bOUTPUT\s+\$\{SPIRV_STAMP\}", s[2])]
    if not stamps:
        fail("CMakeLists.txt: no add_custom_command(OUTPUT ${SPIRV_STAMP} ...) compiling the SPIR-V")
    for ln, cmd, args, stack in stamps:
        if not on(stack):
            fail("CMakeLists.txt:%d: the SPIR-V stamp command is outside `if(USE_SDL_GPU)` (%s)"
                 % (ln, rule))
        if not p_script("CompileSpirv", args):
            fail("CMakeLists.txt:%d: the stamp command does not run CompileSpirv.cmake" % ln)
        for dep in ("SHADERS_GEN_H", "SHADER_SOURCES"):
            if not re.search(r"\bDEPENDS\b[^)]*\$\{%s\}" % dep, args):
                fail("CMakeLists.txt:%d: the SPIR-V compile does not DEPEND on ${%s}; EmbedShaders "
                     "rewrites shaders_gen.h only when its text changes, so a variants.txt edit "
                     "would leave stale blobs embedded" % (ln, dep))
    for ln, cmd, args, stack in stmts:
        if "SPIRV_STAMP" in args and not (cmd == "set" and re.match(r"\s*SPIRV_STAMP\b", args)) \
                and not on(stack):
            fail("CMakeLists.txt:%d: ${SPIRV_STAMP} used outside `if(USE_SDL_GPU)` (%s)" % (ln, rule))
    for ln, cmd, args, stack in stmts:
        if "SPIRV_GEN_C" not in args:
            continue
        if cmd == "set" and re.match(r"\s*SPIRV_GEN_C\b", args):
            continue
        if not on(stack):
            fail("CMakeLists.txt:%d: ${SPIRV_GEN_C} used outside `if(USE_SDL_GPU)` (%s)" % (ln, rule))
        if cmd == "set" and re.match(r"\s*RG_SOURCES\b", args):
            continue
        if cmd in ("add_custom_command", "add_custom_target"):
            continue
        fail("CMakeLists.txt:%d: ${SPIRV_GEN_C} reaches %s(); the generated file is compiled "
             "through RG_SOURCES alone" % (ln, cmd))
    rgset = [s for s in stmts if s[1] == "set" and re.match(r"\s*RG_SOURCES\b", s[2]) and on(s[3])]
    if not any("${SPIRV_GEN_C}" in s[2] for s in rgset):
        fail("CMakeLists.txt: ${SPIRV_GEN_C} is not in the USE_SDL_GPU arm's RG_SOURCES -- the "
             "embedded table would not be linked")

    # shaders_spirv: never ALL; with USE_SDL_GPU the client depends on it,
    # without it nothing does.
    for ln, cmd, args, stack in stmts:
        if cmd == "add_custom_target" and re.match(r"\s*shaders_(?:spirv|cross)\b", args):
            if re.search(r"\bALL\b", args):
                fail("CMakeLists.txt:%d: %s is part of ALL -- a build without SDL_GPU would need "
                     "glslang" % (ln, args.split()[0]))
        if cmd in ("add_custom_target", "add_custom_command"):
            name = args.split()[0] if args.split() else ""
            if name != "shaders_cross" and re.search(r"\bDEPENDS\b[^)]*\bshaders_spirv\b", args):
                fail("CMakeLists.txt:%d: `%s(%s ... DEPENDS shaders_spirv)` makes a build step need "
                     "glslangValidator" % (ln, cmd, name))
    # The dependency edges.  A custom command's output listed by several
    # targets is a rule copied into each, and unordered copies run at once
    # under make -j, so every target that shares one is ordered:
    # shaders_gen <- shaders_spirv <- spirv_embed <- the client.
    need = {
        ("shaders_spirv", "shaders_gen"): False,
        ("spirv_embed", "shaders_spirv"): False,
        ("${EXECUTABLE_NAME}", "spirv_embed"): False,
    }
    for ln, cmd, args, stack in stmts:
        if cmd != "add_dependencies":
            continue
        words = tuple(args.split())
        shown = " ".join(words)
        if "shaders_cross" in words:
            fail("CMakeLists.txt:%d: `add_dependencies(%s)` makes a build need shadercross" % (ln, shown))
            continue
        if not ({"shaders_spirv", "spirv_embed"} & set(words)):
            continue
        if words == ("shaders_spirv", "shaders_gen"):
            if on(stack):
                need[words] = True
            continue
        if words not in need:
            fail("CMakeLists.txt:%d: `add_dependencies(%s)`: the only edges on the SPIR-V targets "
                 "are shaders_spirv <- spirv_embed <- the client" % (ln, shown))
        elif not on(stack):
            fail("CMakeLists.txt:%d: `add_dependencies(%s)` outside `if(USE_SDL_GPU)` (%s)"
                 % (ln, shown, rule))
        else:
            need[words] = True
    for (a, b), seen in sorted(need.items()):
        if not seen:
            fail("CMakeLists.txt: no `add_dependencies(%s %s)` under `if(USE_SDL_GPU)` -- unordered, "
                 "make -j can run a shared custom-command rule twice at once" % (a, b))


def nix_attr_block(text, name):
    """The `name = ... ;` binding's text in flake.nix, brace-matched, or None."""
    m = re.search(r"^\s*%s\s*=\s*" % re.escape(name), text, re.M)
    if not m:
        return None
    i, depth, start = m.end(), 0, m.end()
    while i < len(text):
        c = text[i]
        if c == "#":
            i = text.find("\n", i)
            if i < 0:
                break
            continue
        if text.startswith("''", i):
            j = i + 2
            while True:
                j = text.find("''", j)
                if j < 0 or text[j + 2:j + 3] not in ("$", "'", "\\"):
                    break
                j += 3	# ''$ ''' ''\ are escapes, not the end
            i = len(text) if j < 0 else j + 2
            continue
        if c == '"':
            j = i + 1
            while j < len(text) and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            i = j + 1
            continue
        w = re.match(r"[A-Za-z_][\w'-]*", text[i:i + 64]) if (c.isalpha() or c == "_") and \
            (i == 0 or not (text[i - 1].isalnum() or text[i - 1] in "_'-.")) else None
        if w and w.group(0) == "with":
            # `with pkgs;` scopes an expression; its `;` ends nothing.
            j = text.find(";", i)
            i = len(text) if j < 0 else j + 1
            continue
        if w:
            # `let ... in` brackets bindings whose `;` must not end this one.
            depth += {"let": 1, "in": -1}.get(w.group(0), 0)
            i += len(w.group(0))
            continue
        if c in "{[(":
            depth += 1
        elif c in "}])":
            depth -= 1
        elif c == ";" and depth == 0:
            return text[start:i]
        i += 1
    return None


def check_flake_glslang(root):
    """glslang is a native input of the SDL_GPU client builds only; the server
    builds turn the client-only option off so their configure never needs it."""
    text = (root / "flake.nix").read_text()
    # The package bindings; the devShells and apps reuse some of the names.
    pk = text.find("packages = let")
    text = text[pk:] if pk >= 0 else text
    nocomment = lambda s: re.sub(r"(?m)(^|\s)#.*$", r"\1", s or "")
    for name in ("nixos", "win64"):
        b = nix_attr_block(text, name)
        nbi = nocomment(nix_attr_block(b or "", "nativeBuildInputs"))
        if b is None:
            fail("flake.nix: no packages.%s" % name)
        elif not re.search(r"\bglslang\b", nbi):
            fail("flake.nix: .#%s builds with USE_SDL_GPU but has no glslang in nativeBuildInputs "
                 "(#340 decision 6)" % name)
        elif re.search(r"pkgsCross64\.glslang|with\s+pkgsCross64\s*;[^]]*\bglslang\b", nbi):
            fail("flake.nix: .#%s takes glslang from pkgsCross64; the compiler runs on the "
                 "build machine (pkgs.glslang)" % name)
    for name in ("linuxBuildAttrs", "gles", "h2ded", "hwsv", "h2ded-win64", "wasm"):
        b = nix_attr_block(text, name)
        if b is None:
            fail("flake.nix: no %s" % name)
        elif re.search(r"\bglslang\b", nocomment(b)):
            fail("flake.nix: %s pulls in glslang; only the SDL_GPU client builds need it "
                 "(#340 decision 6)" % name)
    for name in ("h2ded", "hwsv", "h2ded-win64"):
        b = nix_attr_block(text, name)
        if b is not None and "-DUSE_SDL_GPU=OFF" not in nocomment(nix_attr_block(b, "cmakeFlags")):
            fail("flake.nix: .#%s does not configure with -DUSE_SDL_GPU=OFF, so its configure "
                 "needs glslang for a client it never builds" % name)


def check_blob_source(root):
    """rg_shader.c: -gpushaders first, then the embedded table, nothing else."""
    path = root / "engine/h2shared/rg_shader.c"
    code = strip_c_comments(path.read_text())
    m = re.search(r"\bstatic\s+void\s+RG_FindShaders\s*\(\s*void\s*\)\s*\{", code)
    if not m:
        fail("rg_shader.c: no RG_FindShaders()")
        return
    body = code[m.end():code.find("\n}", m.end())]
    flag = body.find('COM_CheckParm ("-gpushaders")')
    table = body.find("RG_EmbeddedBlob")
    if flag < 0 or table < 0:
        fail("rg_shader.c: RG_FindShaders must consult -gpushaders and the embedded table")
    elif table < flag:
        fail("rg_shader.c: RG_FindShaders looks at the embedded table before -gpushaders -- the "
             "developer override could never win")
    for bad in ("SDL_GetBasePath", "FS_GetBasedir", "RG_SPIRV_DIR"):
        if re.search(r"\b%s\b" % bad, code):
            fail("rg_shader.c: %s -- an implicit on-disk SPIR-V search could put a stale "
                 "directory ahead of the blobs this binary was built with" % bad)
    m = re.search(r"\bRG_LoadBlob\s*\([^)]*\)\s*\{", code)
    if not m:
        fail("rg_shader.c: no RG_LoadBlob()")
        return
    body = code[m.end():code.find("\n}", m.end())]
    d = re.search(r"\bif\s*\(\s*rg_spv_fromdir\s*\)", body)
    e = body.find("RG_EmbeddedBlob")
    if not d or e < 0 or e < d.start():
        fail("rg_shader.c: RG_LoadBlob must read the -gpushaders directory when one was picked, "
             "and the embedded table otherwise")


# GL clear entry points outside gl_pipeline.c: (file, function name) -> count.
# gl_vidsdl.c's FBO self-test runs on a real context only and puts the clear
# colour back with the same call.  Exempt: gl_func.h and rg_null.c, the loader
# table and its null stubs, and web_canvas_gl2.c, the software renderer's raw
# WebGL2 canvas (test_draw_state_routing.py exempts it the same way).
CLEAR_RAW_OK = {
    ("engine/h2shared/gl_vidsdl.c", "glClearColor_fp"): 2,
    ("engine/h2shared/gl_vidsdl.c", "glClear_fp"): 1,
}
CLEAR_RAW = re.compile(r"\b(glClear(?:Color|Depth|Stencil)?(?:f)?(?:_fp)?)\s*\(")
CLEAR_EXEMPT = {"engine/h2shared/gl_func.h", "engine/h2shared/rg_null.c",
                "engine/h2shared/gl_pipeline.c", "engine/h2shared/web_canvas_gl2.c"}


def body_named(root, rel, name, nth=0):
    if not (root / rel).is_file():
        fail("%s: missing -- the #340 check that pins %s has nothing to read" % (rel, name))
        return None
    code = strip_c_comments((root / rel).read_text(errors="replace"))
    found = [code[b:e] for n, b, e in functions(code) if n == name]
    if len(found) <= nth:
        fail("%s: no %s -- the #340 check that pins it has nothing to read" % (rel, name))
        return None
    return found[nth]


def gpu_return_before(body, first_rx):
    """`#ifdef USE_SDL_GPU / if (R_GPU ()) return;` ahead of the first match of
    first_rx (and that match exists)."""
    g = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*return\s*;", body)
    f = re.search(first_rx, body)
    if g is None or f is None or g.start() > f.start():
        return False
    # at the body's own level, not inside a loop or a branch
    head = body[:g.start()]
    return head.count("{") - head.count("}") == 1


def check_world_imm(root):
    """#340 P2b: reversed-Z under -gpu, the clear seam, and the 3D world on
    the GL_ImmEnd fallbacks."""
    vid = "engine/h2shared/gl_vidsdl.c"
    b = body_named(root, vid, "GL_Init_NullGL")
    if b is not None:
        if [v.strip() for v in re.findall(r"\bgl_clipcontrol_able\s*=\s*([^;=][^;]*);", b)] != ["true"]:
            fail("%s: GL_Init_NullGL must set gl_clipcontrol_able = true and nothing else -- SDL_GPU "
                 "clips to [0,1], so -gpu runs the reversed-Z path (#340 P2b)" % vid)
        if not re.search(r"\bR_SetDepthFunc\s*\(\s*GL_GEQUAL\s*\)\s*;", b):
            fail("%s: GL_Init_NullGL must set the reversed-Z test, R_SetDepthFunc (GL_GEQUAL)" % vid)
        if not re.search(r"\bR_SetClearDepth\s*\(\s*0(?:\.0*)?f?\s*\)\s*;", b):
            fail("%s: GL_Init_NullGL must clear depth to 0, R_SetClearDepth (0.0): reversed-Z's far "
                 "plane (#340 P2b)" % vid)

    pipe = strip_c_comments((root / "engine/h2shared/rg_pipeline.c").read_text())
    if not re.search(r"\benable_depth_clip\s*=\s*k->depth_test\s*\?\s*true\s*:\s*false\s*;", pipe):
        fail("rg_pipeline.c: enable_depth_clip must follow the depth test, `k->depth_test ? true : "
             "false` -- 3D clips at the near and far planes as GL does, 2D clamps (#340 P2b)")
    if len(re.findall(r"\bfront_face\s*=", pipe)) != 1 or \
       not re.search(r"\bfront_face\s*=\s*SDL_GPU_FRONTFACE_CLOCKWISE\s*;", pipe):
        fail("rg_pipeline.c: the front face is SDL_GPU_FRONTFACE_CLOCKWISE, set once -- GL's GL_CCW "
             "through VK_FLIP_Y and SDL's negative-height viewport (#340 P2b)")
    frame = strip_c_comments((root / "engine/h2shared/rg_frame.c").read_text())
    if not re.search(r"\bds\.load_op\s*=\s*\(\s*\(\s*rgf_clear_mask\s*&\s*GL_DEPTH_BUFFER_BIT\s*\)\s*"
                     r"\|\|\s*first\s*\)\s*\?\s*SDL_GPU_LOADOP_CLEAR\s*:\s*SDL_GPU_LOADOP_LOAD\s*;", frame):
        fail("rg_frame.c: the depth load op must clear when a clear asked for depth or the scene has "
             "not started, `ds.load_op = ((rgf_clear_mask & GL_DEPTH_BUFFER_BIT) || first) ? "
             "SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;` (#340 P2b; `first` since P4a-2)")
    # Since P6b a pass whose mask asks for depth clears to the value its own
    # clear was handed (glClearBufferfv's does not outlive its pass), and a
    # first pass nothing asked of to glClear's last (check_p6b pins which).
    cd = [re.sub(r"\s+", " ", c) for c in re.findall(r"\bclear_depth\s*=\s*([^;]+);", frame)]
    if cd != ["(rgf_clear_mask & GL_DEPTH_BUFFER_BIT) ? rgf_pass_clear_depth : rgf_clear_depth"]:
        fail("rg_frame.c: the render pass must clear depth to what RG_Clear or RG_ClearBuffer was handed, "
             "`ds.clear_depth = (rgf_clear_mask & GL_DEPTH_BUFFER_BIT) ? rgf_pass_clear_depth : "
             "rgf_clear_depth;` alone (found %s) -- a literal 1.0 under reversed-Z's GL_GEQUAL draws no 3D "
             "at all (#340 P2b, P6b)" % (cd or "none"))

    # The clear seam's GL arms, call for call what R_Clear and its neighbours made.
    gp = "engine/h2shared/gl_pipeline.c"
    arms = {
        "R_SetClearColor": r"RP_GL\s*\(\s*glClearColor_fp\s*\(\s*r\s*,\s*g\s*,\s*b\s*,\s*a\s*\)\s*\)\s*;",
        "R_SetClearDepth": r"RP_GL\s*\(\s*glClearDepth_fp\s*\(\s*depth\s*\)\s*\)\s*;",
        "R_SetClearStencil": r"RP_GL\s*\(\s*glClearStencil_fp\s*\(\s*s\s*\)\s*\)\s*;",
    }
    for fn, rx in arms.items():
        b = body_named(root, gp, fn)
        if b is not None and (len(re.findall(r"\bgl\w+_fp\s*\(", b)) != 1 or not re.search(rx, b)):
            fail("%s: %s's GL arm must be the one bare call, %s" % (gp, fn, rx.replace("\\s*", "")))
    b = body_named(root, gp, "R_ClearBuffers")
    if b is not None:
        if len(re.findall(r"\bgl\w+_fp\s*\(", b)) != 1 or \
           not re.search(r"\}\s*#\s*endif\s*glClear_fp\s*\(\s*mask\s*\)\s*;\s*$", b):
            fail("%s: R_ClearBuffers' GL arm must be the bare `glClear_fp (mask);` after its -gpu arm" % gp)
        if not re.search(r"RG_Clear\s*\(\s*mask\s*,\s*rp_clear_color\s*,\s*\(float\)\s*rp_clear_depth\s*,"
                         r"\s*rp_clear_stencil\s*\)\s*;\s*return\s*;", b):
            fail("%s: R_ClearBuffers' -gpu arm must hand RG_Clear the mask and the three clear values, "
                 "then return" % gp)
    seen = {}
    for p in sorted((root / "engine").rglob("*")):
        if p.suffix not in (".c", ".h", ".inc") or not p.is_file():
            continue
        rel = str(p.relative_to(root))
        if rel in CLEAR_EXEMPT or ("rust" in p.parts and "target" in p.parts):
            continue
        code = strip_c_comments(p.read_text(errors="replace"))
        for m in CLEAR_RAW.finditer(code):
            key = (rel, m.group(1))
            seen[key] = seen.get(key, 0) + 1
            if key not in CLEAR_RAW_OK:
                fail("%s:%d: %s outside gl_pipeline.c -- clear through R_ClearBuffers / "
                     "R_SetClear*, or -gpu never sees it (#340 P2b)"
                     % (rel, code.count("\n", 0, m.start()) + 1, m.group(1)))
    for key, n in CLEAR_RAW_OK.items():
        if seen.get(key, 0) != n:
            fail("%s: CLEAR_RAW_OK expects %d %s, found %d -- update the entry with the code"
                 % (key[0], n, key[1], seen.get(key, 0)))

    # The world and sky VBOs are built under -gpu too, through gl_buffer.c's
    # seams (#340 P2d): no R_GPU () return, no raw GL, the objects each path
    # draws from made by the seams.
    rs = "engine/hexen2/gl_rsurf.c"
    for fn, want in (("R_BuildWorldVBO", ("R_GenVertexArrays(1, &world_vao);", "R_GenBuffers(1, &world_vbo);",
                                          "R_GenBuffers(1, &world_ibo);")),
                     ("R_BuildSkyStencilVBO", ("R_GenVertexArrays(1, &sky_stencil_vao);",
                                               "R_GenBuffers(1, &sky_stencil_vbo);",
                                               "R_GenBuffers(1, &sky_stencil_ibo);"))):
        b = body_named(root, rs, fn)
        if b is None:
            continue
        if re.search(r"\bR_GPU\s*\(", b):
            fail("%s: %s tests R_GPU () -- since P2d -gpu builds the VBO through the seams, and the "
                 "world, brush entities and sky draw from it as on GL (#340 P2d)" % (rs, fn))
        if re.search(r"\bgl[A-Z]\w*_fp\s*\(", b):
            fail("%s: %s makes a raw GL call -- buffers and vertex state go through gl_buffer.c's "
                 "seams, or -gpu never sees them (#340 P2d)" % (rs, fn))
        for w in want:
            if w not in b:
                fail("%s: %s no longer makes its objects through the seams, `%s` (#340 P2d)" % (rs, fn, w))
    b = body_named(root, "engine/h2shared/gl_worldcull.c", "R_BuildWorldCull")
    if b is not None and gpu_return_before(b, r"\bR_Program_Create\s*\("):
        fail("gl_worldcull.c: R_BuildWorldCull returns under R_GPU () before its programs -- P5c routes "
             "the cull's dispatches, readback and indirect draws, and lifted that gate (#340 P5c)")
    rm = "engine/hexen2/gl_rmain.c"
    code = strip_c_comments((root / rm).read_text(errors="replace"))
    ui = re.findall(r"\buse_instancing\s*=\s*([^;]*);", code)
    terms = []
    if len(ui) == 1:
        e = re.sub(r"\s+", " ", ui[0]).strip()
        while e.startswith("(") and e.endswith(")"):
            e = e[1:-1].strip()
        terms = [t.strip() for t in e.split("&&")] if "||" not in e else []
    if "gl_renderer_caps.shader_storage" not in terms:
        fail("%s: use_instancing must require gl_renderer_caps.shader_storage -- instanced alias "
             "models read storage buffers (#340 P2b)" % rm)
    b = body_named(root, rm, "GL_DrawAliasSkeletal")
    if b is not None:
        g = re.search(r"if\s*\(\s*!\s*gl_renderer_caps\.shader_storage\s*\)\s*"
                      r"(?:return\s*;|\{[^{}]*\breturn\s*;\s*\})", b)
        f = re.search(r"\bGL_GetAliasGPUMesh\s*\(", b)
        if not g or not f or g.start() > f.start():
            fail("%s: GL_DrawAliasSkeletal must return without shader storage before it touches the "
                 "mesh -- its bones are a storage buffer (#340 P2b)" % rm)
        if re.search(r"\bRG_NoteUnhandled\s*\(", b):
            fail("%s: GL_DrawAliasSkeletal still notes skeletal models as undrawn -- -gpu draws them "
                 "since P2e" % rm)
    return 0


def norm(s):
    return re.sub(r"\s+", " ", s).strip()


def case_map(body, prefix):
    """{GL_X: SDL_..._Y} from `case GL_X: return <prefix>Y;` lines."""
    return dict(re.findall(r"case\s+(GL_\w+)\s*:\s*return\s+(" + prefix + r"\w+)\s*;", body))


COMPARE_MAP = {
    "GL_NEVER": "SDL_GPU_COMPAREOP_NEVER", "GL_LESS": "SDL_GPU_COMPAREOP_LESS",
    "GL_EQUAL": "SDL_GPU_COMPAREOP_EQUAL", "GL_LEQUAL": "SDL_GPU_COMPAREOP_LESS_OR_EQUAL",
    "GL_GREATER": "SDL_GPU_COMPAREOP_GREATER", "GL_NOTEQUAL": "SDL_GPU_COMPAREOP_NOT_EQUAL",
    "GL_GEQUAL": "SDL_GPU_COMPAREOP_GREATER_OR_EQUAL", "GL_ALWAYS": "SDL_GPU_COMPAREOP_ALWAYS",
}
STENCIL_OP_MAP = {
    "GL_KEEP": "SDL_GPU_STENCILOP_KEEP", "GL_ZERO": "SDL_GPU_STENCILOP_ZERO",
    "GL_REPLACE": "SDL_GPU_STENCILOP_REPLACE", "GL_INCR": "SDL_GPU_STENCILOP_INCREMENT_AND_CLAMP",
    "GL_DECR": "SDL_GPU_STENCILOP_DECREMENT_AND_CLAMP", "GL_INVERT": "SDL_GPU_STENCILOP_INVERT",
    "GL_INCR_WRAP": "SDL_GPU_STENCILOP_INCREMENT_AND_WRAP",
    "GL_DECR_WRAP": "SDL_GPU_STENCILOP_DECREMENT_AND_WRAP",
}
STENCIL_FORMATS = ["SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT", "SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT"]


def check_stencil(root):
    """#340 P2c: stencil under -gpu -- have_stencil, the scene's depth
    format, the seam's GL arms, and the -gpu arm's pipeline key, reference
    and clear."""
    vid = "engine/h2shared/gl_vidsdl.c"
    b = body_named(root, vid, "GL_Init_NullGL")
    if b is not None:
        hs = [norm(v) for v in re.findall(r"\bhave_stencil\s*=\s*([^;=][^;]*);", b)]
        if hs != ["RG_DepthHasStencil ()"]:
            fail("%s: GL_Init_NullGL must set have_stencil = RG_DepthHasStencil () and nothing else "
                 "(found %s) -- without it -gpu skips the sky pre-pass and draws the skybox over "
                 "whatever sky brushes hide (#340 P2c)" % (vid, hs or "none"))

    rf = "engine/h2shared/rg_frame.c"
    frame = strip_c_comments((root / rf).read_text())
    b = body_named(root, rf, "RG_FormatHasStencil")
    if b is not None:
        named = re.findall(r"SDL_GPU_TEXTUREFORMAT_\w+", b)
        if sorted(named) != sorted(STENCIL_FORMATS):
            fail("%s: RG_FormatHasStencil must name exactly the packed formats %s (found %s) (#340 P2c)"
                 % (rf, " and ".join(STENCIL_FORMATS), named))
    b = body_named(root, rf, "RG_DepthHasStencil")
    if b is not None and not re.search(r"\breturn\s+rg_dev\s*!=\s*NULL\s*&&\s*RG_FormatHasStencil\s*\(\s*"
                                       r"rgf_depth_fmt\s*\)\s*;", b):
        fail("%s: RG_DepthHasStencil must be `return rg_dev != NULL && RG_FormatHasStencil "
             "(rgf_depth_fmt);` -- the format the scene's depth target is made in (#340 P2c)" % rf)
    m = re.search(r"\brgf_depth_formats\s*\[\s*\]\s*=\s*\{([^}]*)\}", frame)
    if not m or [x.strip() for x in m.group(1).split(",") if x.strip()][:2] != STENCIL_FORMATS:
        fail("%s: rgf_depth_formats must try %s first, in that order: SDL guarantees one of them, "
             "and the sky needs the scene's stencil (#340 P2c)" % (rf, " then ".join(STENCIL_FORMATS)))
    b = body_named(root, rf, "RG_Frame_Init")
    if b is not None and not re.search(r"\brgf_depth_fmt\s*=\s*rgf_depth_formats\s*\[\s*i\s*\]\s*;", b):
        fail("%s: RG_Frame_Init must take the scene's depth format from rgf_depth_formats (#340 P2c)" % rf)
    b = body_named(root, rf, "RGF_EnsureScene")
    if b is not None and not re.search(r"\brgf_depth\s*=\s*RGF_MakeTarget\s*\(\s*rgf_depth_fmt\s*,", b):
        fail("%s: RGF_EnsureScene must make the depth target in rgf_depth_fmt (#340 P2c)" % rf)
    # Every draw is committed through RGF_CommitDraw (#340 P2d), which records
    # the dynamic state the pipeline does not carry.
    b = body_named(root, rf, "RGF_CommitDraw")
    if b is not None and not re.search(r"\bd->stencil_ref\s*=\s*\(Uint8\)\s*CLAMP\s*\(\s*0\s*,\s*ps->stencil_ref\s*,"
                                       r"\s*255\s*\)\s*;", b):
        fail("%s: RGF_CommitDraw must record the shadow's reference, `d->stencil_ref = (Uint8) CLAMP (0, "
             "ps->stencil_ref, 255);` -- GL clamps it to the buffer's 8 bits (#340 P2c)" % rf)
    # RGF_DrawIndexed (RG_DrawIndexed's work since #340 P6h) hands back the
    # committed draw, its element buffer's size and index width after it.
    for fn, tail in (("RG_DrawImm", r""),
                     ("RGF_DrawIndexed", r"\*ib_count\s*=\s*\(Uint32\)\s*in\.ib_count\s*;\s*"
                                         r"\*index_size\s*=\s*isize\s*;\s*return\s+d\s*;\s*")):
        b = body_named(root, rf, fn)
        if b is not None and not re.search(r"\bRGF_CommitDraw\s*\(\s*d\s*,\s*ps\s*\)\s*;\s*" + tail + r"$", b):
            fail("%s: %s must end in RGF_CommitDraw (d, ps), which records its viewport, depth range "
                 "and stencil reference (#340 P2c, P2d)" % (rf, fn))
    b = body_named(root, rf, "RGF_Replay")
    if b is not None and not re.search(r"if\s*\(\s*d->stencil_ref\s*!=\s*ref\s*\)\s*\{\s*ref\s*=\s*d->stencil_ref\s*;"
                                       r"\s*SDL_SetGPUStencilReference\s*\(\s*pass\s*,\s*\(Uint8\)\s*ref\s*\)\s*;", b):
        fail("%s: RGF_Replay must set each draw's reference, SDL_SetGPUStencilReference (pass, "
             "(Uint8) ref) whenever d->stencil_ref changes -- the pipeline does not carry it (#340 P2c)" % rf)
    b = body_named(root, rf, "RGF_EndSegment")
    if b is not None:
        if not re.search(r"\bds\.stencil_load_op\s*=\s*\(\s*\(\s*rgf_clear_mask\s*&\s*GL_STENCIL_BUFFER_BIT\s*\)\s*"
                         r"\|\|\s*first\s*\)\s*\?\s*SDL_GPU_LOADOP_CLEAR\s*:\s*SDL_GPU_LOADOP_LOAD\s*;", b):
            fail("%s: the stencil load op must clear when a clear asked for stencil or the scene has not "
                 "started, `ds.stencil_load_op = ((rgf_clear_mask & GL_STENCIL_BUFFER_BIT) || "
                 "first) ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;` (#340 P2c; `first` since P4a-2)" % rf)
        if [norm(v) for v in re.findall(r"\bclear_stencil\s*=\s*([^;]+);", b)] != ["rgf_clear_stencil"]:
            fail("%s: the render pass must clear stencil to what RG_Clear was handed, "
                 "`ds.clear_stencil = rgf_clear_stencil;` alone (#340 P2c)" % rf)
        if not re.search(r"\bds\.stencil_store_op\s*=\s*SDL_GPU_STOREOP_STORE\s*;", b):
            fail("%s: the stencil must be stored, ds.stencil_store_op = SDL_GPU_STOREOP_STORE -- the "
                 "pre-pass and the skybox can land in different passes (#340 P2c)" % rf)
    b = body_named(root, rf, "RGF_QueueClear")	# RG_Clear's body since #340 P6b
    if b is not None:
        km = re.search(r"\bmask\s*&=\s*([^;]*);", b)
        if not km or "GL_STENCIL_BUFFER_BIT" not in km.group(1):
            fail("%s: RG_Clear must keep GL_STENCIL_BUFFER_BIT in the mask it records (#340 P2c)" % rf)
        if not re.search(r"if\s*\(\s*mask\s*&\s*GL_STENCIL_BUFFER_BIT\s*\)\s*rgf_clear_stencil\s*=\s*"
                         r"\(Uint8\)\s*stencil\s*;", b):
            fail("%s: RG_Clear must take the stencil value it is handed, `if (mask & "
                 "GL_STENCIL_BUFFER_BIT) rgf_clear_stencil = (Uint8) stencil;` (#340 P2c)" % rf)

    gp = "engine/h2shared/gl_pipeline.c"
    arms = {
        "R_SetStencilTest": [r"RP_GL\s*\(\s*glEnable_fp\s*\(\s*GL_STENCIL_TEST\s*\)\s*\)\s*;",
                             r"RP_GL\s*\(\s*glDisable_fp\s*\(\s*GL_STENCIL_TEST\s*\)\s*\)\s*;"],
        "R_SetStencilFunc": [r"RP_GL\s*\(\s*glStencilFunc_fp\s*\(\s*func\s*,\s*ref\s*,\s*mask\s*\)\s*\)\s*;"],
        "R_SetStencilOp": [r"RP_GL\s*\(\s*glStencilOp_fp\s*\(\s*sfail\s*,\s*dpfail\s*,\s*dppass\s*\)\s*\)\s*;"],
    }
    for fn, rxs in arms.items():
        b = body_named(root, gp, fn)
        if b is None:
            continue
        if len(re.findall(r"\bgl\w+_fp\s*\(", b)) != len(rxs) or not all(re.search(r, b) for r in rxs):
            fail("%s: %s's GL arm must be the bare call%s, %s (#340 P2c)"
                 % (gp, fn, "s" if len(rxs) > 1 else "", " / ".join(r.replace("\\s*", "") for r in rxs)))
    shadow = {"R_SetStencilFunc": (("stencil_func", "func"), ("stencil_ref", "ref"), ("stencil_mask", "mask")),
              "R_SetStencilOp": (("stencil_sfail", "sfail"), ("stencil_dpfail", "dpfail"),
                                 ("stencil_dppass", "dppass"))}
    for fn, pairs in shadow.items():
        b = body_named(root, gp, fn)
        if b is None:
            continue
        for f, a in pairs:
            if not re.search(r"\brp\.%s\s*=\s*%s\s*;" % (f, a), b):
                fail("%s: %s must shadow rp.%s = %s -- the shadow is the -gpu arm's whole draw state "
                     "(#340 P2c)" % (gp, fn, f, a))
    gpc = strip_c_comments((root / gp).read_text())
    m = re.search(r"\bglStencil(?:Mask|FuncSeparate|OpSeparate)\w*\s*\(", gpc)
    if m:
        fail("%s: %s -- the -gpu arm writes glStencilMask's default 0xFF to both faces; a write mask "
             "or a per-face stencil needs its own shadow and key first (#340 P2c)" % (gp, m.group(0)))

    rp = "engine/h2shared/rg_pipeline.c"
    for fn, want, prefix in (("RG_CompareOp", COMPARE_MAP, "SDL_GPU_COMPAREOP_"),
                             ("RG_StencilOp", STENCIL_OP_MAP, "SDL_GPU_STENCILOP_")):
        b = body_named(root, rp, fn)
        if b is None:
            continue
        got = case_map(b, prefix)
        if got != want:
            bad = sorted(set(want.items()) ^ set(got.items()))
            fail("%s: %s must map each GL value to its own SDL_GPU one; differs at %s (#340 P2c)"
                 % (rp, fn, bad[:4]))
    pipe = strip_c_comments((root / rp).read_text())
    km = re.search(r"typedef\s+struct\s*\{([^}]*)\}\s*rgpipekey_t\s*;", pipe)
    if not km or re.search(r"\b\w*ref\b", km.group(1)):
        fail("%s: rgpipekey_t must not carry the stencil reference -- it is dynamic state "
             "(SDL_SetGPUStencilReference), and keying it would multiply the pipelines (#340 P2c)" % rp)
    b = body_named(root, rp, "RG_MakeKey")
    if b is not None:
        if not re.search(r"if\s*\(\s*s->stencil_test\s*&&\s*RG_FormatHasStencil\s*\(\s*depth\s*\)\s*\)", b):
            fail("%s: RG_MakeKey must key the stencil when the shadow tests it and the depth format has "
                 "stencil, `if (s->stencil_test && RG_FormatHasStencil (depth))` (#340 P2c)" % rp)
        for f, src in (("stencil_func", r"s->stencil_func"), ("stencil_mask", r"s->stencil_mask\s*&\s*0xFF"),
                       ("sfail", r"s->stencil_sfail"), ("dpfail", r"s->stencil_dpfail"),
                       ("dppass", r"s->stencil_dppass")):
            if len(re.findall(r"\bk->%s\s*=" % f, b)) != 1 or not re.search(r"\bk->%s\s*=\s*%s\s*;" % (f, src), b):
                fail("%s: RG_MakeKey must set k->%s from the shadow, once (#340 P2c)" % (rp, f))
    b = body_named(root, rp, "RG_CreatePipeline")
    if b is not None:
        need = [
            (r"\bst\.compare_op\s*=\s*RG_CompareOp\s*\(\s*k->stencil_func\s*\)\s*;", "st.compare_op = RG_CompareOp (k->stencil_func)"),
            (r"\bst\.fail_op\s*=\s*RG_StencilOp\s*\(\s*k->sfail\s*\)\s*;", "st.fail_op = RG_StencilOp (k->sfail)"),
            (r"\bst\.depth_fail_op\s*=\s*RG_StencilOp\s*\(\s*k->dpfail\s*\)\s*;", "st.depth_fail_op = RG_StencilOp (k->dpfail)"),
            (r"\bst\.pass_op\s*=\s*RG_StencilOp\s*\(\s*k->dppass\s*\)\s*;", "st.pass_op = RG_StencilOp (k->dppass)"),
            (r"\bfront_stencil_state\s*=\s*st\s*;", "ci.depth_stencil_state.front_stencil_state = st"),
            (r"\bback_stencil_state\s*=\s*st\s*;", "ci.depth_stencil_state.back_stencil_state = st"),
            (r"\benable_stencil_test\s*=\s*true\s*;", "ci.depth_stencil_state.enable_stencil_test = true"),
            (r"\bcompare_mask\s*=\s*\(Uint8\)\s*k->stencil_mask\s*;", "ci.depth_stencil_state.compare_mask = (Uint8) k->stencil_mask"),
            (r"\bwrite_mask\s*=\s*0xFF\s*;", "ci.depth_stencil_state.write_mask = 0xFF"),
        ]
        for rx, what in need:
            if not re.search(rx, b):
                fail("%s: RG_CreatePipeline must set `%s;` (#340 P2c)" % (rp, what))
    return 0


# The buffer, vertex-array and indexed-draw seams (#340 P2d): function ->
# (file, its GL arm, its SDL_GPU arm), each the one call, with the seam's own
# parameters in GL's order.
BUFFER_SEAMS = {
    "GL_BindBuffer": ("gl_buffer.c", "glBindBuffer_fp (target, buffer)", "RG_BindBuffer (target, buffer)"),
    "R_GenBuffers": ("gl_buffer.c", "glGenBuffers_fp (n, buffers)", "RG_GenBuffers (n, buffers)"),
    "R_DeleteBuffers": ("gl_buffer.c", "glDeleteBuffers_fp (n, buffers)", "RG_DeleteBuffers (n, buffers)"),
    "R_BufferData": ("gl_buffer.c", "glBufferData_fp (target, size, data, usage)",
                     "RG_BufferData (target, size, data, usage)"),
    "R_BufferSubData": ("gl_buffer.c", "glBufferSubData_fp (target, offset, size, data)",
                        "RG_BufferSubData (target, offset, size, data)"),
    "R_GenVertexArrays": ("gl_buffer.c", "glGenVertexArrays_fp (n, arrays)", "RG_GenVertexArrays (n, arrays)"),
    "R_DeleteVertexArrays": ("gl_buffer.c", "glDeleteVertexArrays_fp (n, arrays)",
                             "RG_DeleteVertexArrays (n, arrays)"),
    "R_BindVertexArray": ("gl_buffer.c", "glBindVertexArray_fp (array)", "RG_BindVertexArray (array)"),
    "R_EnableVertexAttribArray": ("gl_buffer.c", "glEnableVertexAttribArray_fp (index)",
                                  "RG_EnableVertexAttribArray (index, true)"),
    "R_DisableVertexAttribArray": ("gl_buffer.c", "glDisableVertexAttribArray_fp (index)",
                                   "RG_EnableVertexAttribArray (index, false)"),
    "R_VertexAttribPointer": ("gl_buffer.c",
                              "glVertexAttribPointer_fp (index, size, type, normalized, stride, pointer)",
                              "RG_VertexAttribPointer (index, size, type, normalized, false, stride, pointer)"),
    "R_VertexAttribIPointer": ("gl_buffer.c", "glVertexAttribIPointer_fp (index, size, type, stride, pointer)",
                               "RG_VertexAttribPointer (index, size, type, GL_FALSE, true, stride, pointer)"),
    "R_VertexAttrib4f": ("gl_buffer.c", "glVertexAttrib4f_fp (index, x, y, z, w)",
                         "RG_VertexAttrib4f (index, x, y, z, w)"),
    "R_DrawElements": ("gl_vbo.c", "glDrawElements_fp (mode, count, type, indices)",
                       "RG_DrawIndexed (mode, count, type, indices, 1)"),
    "R_DrawElementsInstanced": ("gl_vbo.c",
                                "glDrawElementsInstanced_fp (mode, count, type, indices, instancecount)",
                                "RG_DrawIndexed (mode, count, type, indices, instancecount)"),
    # bloom's bufferless fullscreen triangles (#340 P4e)
    "R_DrawArrays": ("gl_vbo.c", "glDrawArrays_fp (mode, first, count)", "RG_DrawArrays (mode, first, count)"),
}

# rg_*.c lines P2d rests on: (file, function or None for the file, regex, why).
BUFFER_PINS = (
    ("rg_buffer.c", "RG_BufferData", r"\bRGB_FlushIfRead\s*\(\s*b\s*\)\s*;\s*RGB_DropUploads\s*\(\s*b\s*\)\s*;"
     r".*\bRGB_Queue\s*\(\s*b\s*,\s*0\s*,\s*\(Uint32\)\s*size\s*,\s*data\s*,\s*true\s*\)\s*;",
     "a respecify ends a segment that reads the buffer before it drops or re-targets anything, then "
     "queues the whole store with cycling on: draws still in flight keep the old contents"),
    ("rg_buffer.c", "RGB_FlushIfRead", r"^\s*\{\s*if\s*\(\s*b->read_ever\s*&&\s*b->read_segment\s*==\s*"
     r"RG_Frame_Segment\s*\(\s*\)\s*&&\s*RG_Frame_SegmentHasDraws\s*\(\s*\)\s*\)\s*RG_Frame_Flush\s*\(\s*\)\s*;\s*$",
     "the hazard: a buffer a draw of the open segment reads ends the segment"),
    ("rg_buffer.c", "RG_Buf_ForDraw", r"\bin->reads\[in->nreads\+\+\]\s*=\s*b\s*;.*"
     r"\bin->reads\[in->nreads\+\+\]\s*=\s*used\[s\]\s*;",
     "the draw's element buffer and every vertex buffer are the ones it marks read"),
    ("rg_buffer.c", "RG_Buf_MarkRead", r"for\s*\(\s*i\s*=\s*0\s*;\s*i\s*<\s*in->nreads\s*;\s*i\+\+\s*\)\s*"
     r"RGB_Stamp\s*\(\s*\(rgbuf_t\s*\*\)\s*in->reads\[i\]\s*\)\s*;",
     "marking a draw's buffers read stamps every one with the open segment"),
    ("rg_buffer.c", "RGB_Stamp", r"\bb->read_ever\s*=\s*true\s*;\s*b->read_segment\s*=\s*RG_Frame_Segment\s*\(\s*\)\s*;",
     "a stamp is the open segment"),
    ("rg_buffer.c", "RG_DeleteBuffers", r"for\s*\(\s*k\s*=\s*1\s*;\s*k\s*<=\s*rgb_vaonames\.used\s*;\s*k\+\+\s*\)"
     r"\s*\{\s*if\s*\(\s*RGB_VAOS\[k\]\.alive\s*\)\s*RGB_Detach\s*\(\s*&RGB_VAOS\[k\]\s*,\s*buffers\[i\]\s*\)\s*;",
     "a deleted buffer's name leaves every VAO: the name is reused, and a stale VAO would draw from its successor"),
    ("rg_buffer.c", "RGB_Queue", r"if\s*\(\s*!\s*b->uploads\s*\)\s*b->uploads_tail\s*=\s*&b->uploads\s*;\s*"
     r"\*b->uploads_tail\s*=\s*u\s*;",
     "an empty upload list's tail is re-derived: the name table may have moved under it"),
    ("rg_frame.c", "RGF_DrawIndexed", r"\bd\s*=\s*RGF_BeginDraw\s*\(\s*prog\s*,\s*prim\s*,\s*layout\s*\)\s*;\s*"
     r"if\s*\(\s*!\s*d\s*\)\s*return\s*(?:NULL\s*)?;\s*RG_Buf_MarkRead\s*\(\s*&in\s*\)\s*;",
     "a recorded draw, and only a recorded one, marks its buffers read"),
    ("rg_frame.c", "RGF_EndOfFrame", r"\bRG_Buf_EndFrame\s*\(\s*\)\s*;",
     "retired buffers are released after the frame's command buffer is submitted"),
    ("rg_frame.c", "RGF_Submit", r"\bSDL_SubmitGPUCommandBufferAndAcquireFence\s*\(\s*rgf_cmd\s*\).*"
     r"\brgf_cmd\s*=\s*NULL\s*;\s*RGF_EndOfFrame\s*\(\s*\)\s*;",
     "the end-of-frame work runs after the frame's command buffer is submitted"),
    ("rg_buffer.c", "RG_BufferSubData", r"\bRGB_FlushIfRead\s*\(\s*b\s*\)\s*;\s*RGB_Queue\s*\(\s*b\s*,\s*"
     r"\(Uint32\)\s*offset\s*,\s*\(Uint32\)\s*size\s*,\s*data\s*,\s*false\s*\)\s*;",
     "a partial update ends a segment that reads the buffer, then queues without cycling: a cycled "
     "buffer loses the rest of its contents"),
    ("rg_buffer.c", "RG_Buf_IssueUploads", r"\bSDL_UploadToGPUBuffer\s*\(\s*copy\s*,\s*&src\s*,\s*&dst\s*,"
     r"\s*u->cycle\s*\)\s*;", "each upload cycles exactly when it was queued to"),
    ("rg_buffer.c", None, r"#define\s+RGB_CONST_FIRST\s+ATTR_POSITION\s*\n\s*#define\s+RGB_CONST_LAST\s+ATTR_COLOR\b",
     "every standard input, ATTR_POSITION .. ATTR_COLOR, has a value when its array is off"),
    ("rg_buffer.c", "RG_Buf_ForDraw", r"for\s*\(\s*i\s*=\s*RGB_CONST_FIRST\s*;\s*i\s*<=\s*RGB_CONST_LAST\s*;\s*i\+\+\s*\)"
     r"\s*\{[^{}]*?if\s*\(\s*v->attr\[i\]\.enabled\s*\)\s*continue\s*;",
     "the disabled standard inputs are fed their current value (glVertexAttrib4f): a vertex input the "
     "pipeline does not supply is an error"),
    ("rg_buffer.c", "RG_Buf_ForDraw", r"\bin->layout\.slot\[nslots\]\.instance\s*=\s*1\s*;.*"
     r"\bla->format\s*=\s*SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4\s*;.*"
     r"\bmemcpy\s*\(\s*in->consts\[in->nconst\]\s*,\s*rgb_current\[i\]\s*,",
     "the constants are an instance-rate FLOAT4 slot holding glVertexAttrib4f's values"),
    ("rg_frame.c", "RGF_DrawIndexed", r"case\s+GL_UNSIGNED_SHORT\s*:\s*isize\s*=\s*2\s*;\s*break\s*;\s*"
     r"case\s+GL_UNSIGNED_INT\s*:\s*isize\s*=\s*4\s*;\s*break\s*;",
     "the index width is GL's type: 2 bytes for GL_UNSIGNED_SHORT, 4 for GL_UNSIGNED_INT"),
    ("rg_frame.c", "RGF_DrawIndexed", r"\bfirst\s*=\s*\(Uint32\)\s*\(\s*\(uintptr_t\)\s*indices\s*/\s*isize\s*\)\s*;",
     "GL's byte offset becomes SDL_GPU's first index, divided by the index width"),
    ("rg_frame.c", "RGF_DrawIndexed", r"\bd->ib_size\s*=\s*\(\s*isize\s*==\s*4\s*\)\s*\?\s*"
     r"SDL_GPU_INDEXELEMENTSIZE_32BIT\s*:\s*SDL_GPU_INDEXELEMENTSIZE_16BIT\s*;\s*d->first_index\s*=\s*first\s*;",
     "the recorded index size and first index are the ones computed from GL's type and offset"),
    ("rg_frame.c", "RGF_DrawIndexed", r"\blayout\s*=\s*RG_LayoutIntern\s*\(\s*&in\.layout\s*\)\s*;\s*"
     r"d\s*=\s*RGF_BeginDraw\s*\(\s*prog\s*,\s*prim\s*,\s*layout\s*\)\s*;",
     "the pipeline is the one for this VAO's interned layout"),
    ("rg_frame.c", "RGF_Replay", r"\bSDL_BindGPUIndexBuffer\s*\(\s*pass\s*,\s*&ib\s*,\s*d->ib_size\s*\)\s*;\s*"
     r"if\s*\(\s*d->indexed\s*==\s*RGD_INDIRECT\s*\)\s*"
     r"SDL_DrawGPUIndexedPrimitivesIndirect\s*\(\s*pass\s*,\s*d->indirect\s*,\s*d->indirect_ofs\s*,\s*1\s*\)\s*;\s*"
     r"else\s*\{?\s*SDL_DrawGPUIndexedPrimitives\s*\(\s*pass\s*,\s*d->count\s*,\s*d->instances\s*,\s*d->first_index\s*,",
     "the replay binds the recorded index size and draws from the recorded first index, or (#340 P5c) "
     "the one command at the recorded offset of the recorded indirect buffer"),
    ("rg_pipeline.c", "RG_MakeKey", r"\bk->layout\s*=\s*layout\s*;",
     "the vertex layout id is part of the pipeline key: two layouts never share a pipeline"),
    ("rg_pipeline.c", "RG_CreatePipeline", r"\bconst\s+rgvlayout_t\s*\*\s*l\s*=\s*&rg_layouts\s*\[\s*k->layout\s*\]\s*;",
     "the pipeline's vertex input is the key's layout"),
)


def check_buffers(root):
    """#340 P2d: the buffer, vertex-array and indexed-draw seams' arms, and
    the backend lines the sweeps rest on."""
    for fn, (f, gl, rg) in BUFFER_SEAMS.items():
        rel = "engine/h2shared/" + f
        b = body_named(root, rel, fn)
        if b is None:
            continue
        glrx = re.escape(gl).replace(r"\ ", r"\s*").replace(r"\(", r"\s*\(\s*").replace(",", r"\s*,\s*")
        rgrx = re.escape(rg).replace(r"\ ", r"\s*").replace(r"\(", r"\s*\(\s*").replace(",", r"\s*,\s*")
        shape = (r"^\s*#\s*ifdef\s+USE_SDL_GPU\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*\{\s*" + rgrx +
                 r"\s*;\s*return\s*;\s*\}\s*#\s*endif\s*" + glrx + r"\s*;\s*$")
        if not re.match(r"\s*\{", b) or not re.search(shape, b[1:]):
            fail("%s: %s must be `#ifdef USE_SDL_GPU / if (R_GPU ()) { %s; return; } / #endif / %s;` "
                 "-- the GL arm the one bare call, so GL is call-for-call unchanged (#340 P2d)"
                 % (rel, fn, rg, gl))
    # The GL 4.3 ring binds raw: through the seam, a GL_Upload to a vertex
    # target would write a null-table name into rg_buffer.c's bindings.
    for fn in ("GL_Upload", "GL_AllocFrameHostBuffers", "GL_DeleteFrameResources"):
        b = body_named(root, "engine/h2shared/gl_buffer.c", fn)
        if b is not None and re.search(r"\bGL_BindBuffer\s*\(", b):
            fail("engine/h2shared/gl_buffer.c: %s binds through GL_BindBuffer -- the ring is GL-only and "
                 "binds with the bare glBindBuffer_fp, or -gpu's buffer shadow takes its names (#340 P2d)" % fn)
    for f, fn, rx, why in BUFFER_PINS:
        rel = "engine/h2shared/" + f
        if fn is None:
            if not (root / rel).is_file():
                fail("%s: missing -- %s (#340 P2d)" % (rel, why))
                continue
            code = strip_c_comments((root / rel).read_text(errors="replace"))
        else:
            code = body_named(root, rel, fn)
            if code is None:
                continue
        if not re.search(rx, code, re.S):
            fail("%s: %s: %s (#340 P2d)" % (rel, fn or "file", why))
    return 0


# Storage blocks: VERT_SSBO / FRAG_SSBO (layout.inc), or a plain std430
# block with its GL binding spelled (spart_gpu_vert.glsl).
SSBO_DECL = re.compile(r"\b(?:VERT_SSBO|FRAG_SSBO)\s*\(\s*(\w+)\s*,\s*\w+\s*\)[^;{]*?\bbuffer\s+(\w+)\s*\{")
SSBO_PLAIN = re.compile(r"layout\s*\(\s*std430\s*,\s*binding\s*=\s*(\w+)\s*\)[^;{]*?\bbuffer\s+(\w+)\s*\{")
STORAGE_PINS = (
    ("rg_buffer.c", "RGB_Create", r"\bci\.usage\s*=\s*RGB_Usage\s*\(\s*target\s*\)\s*;",
     "every buffer is made with RGB_Usage's flags for the target that made it"),
    ("rg_buffer.c", "RGB_Usage", r"^\{\s*SDL_GPUBufferUsageFlags\s+usage\s*=\s*SDL_GPU_BUFFERUSAGE_VERTEX\s*\|"
     r"\s*SDL_GPU_BUFFERUSAGE_INDEX\s*\|\s*SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ\s*\|"
     r"\s*SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ\s*\|\s*SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE\s*\|"
     r"\s*SDL_GPU_BUFFERUSAGE_INDIRECT\s*;\s*if\s*\(\s*target\s*==\s*GL_ELEMENT_ARRAY_BUFFER\s*\)\s*"
     r"usage\s*&=\s*~\s*SDL_GPU_BUFFERUSAGE_VERTEX\s*;\s*"
     r"else\s+if\s*\(\s*target\s*==\s*GL_DRAW_INDIRECT_BUFFER\s*\)\s*"
     r"usage\s*&=\s*~\s*\(\s*SDL_GPU_BUFFERUSAGE_VERTEX\s*\|\s*SDL_GPU_BUFFERUSAGE_INDEX\s*\)\s*;\s*"
     r"return\s+usage\s*;\s*\}?\s*$",
     "every buffer is made with graphics and compute storage and indirect usage, index unless it is an "
     "indirect buffer, and vertex unless it is that or an element buffer: GL does not say which a name "
     "will be, a slot bound to a buffer without the usage is a validation error, and SDL returns a "
     "buffer to its first usage -- vertex, index, indirect -- after a copy or a compute pass, which a "
     "draw's vertex, index and indirect reads never barrier, so an element buffer with vertex usage is "
     "read as indices unsynced (#340 P5a-2), and an indirect buffer with either as commands (P5c)"),
    ("rg_buffer.c", "RG_BufferData", r"if\s*\(\s*\(\s*!\s*b->buf\s*\|\|\s*b->size\s*!=\s*\(Uint32\)\s*size\s*\|\|"
     r"\s*b->usage\s*!=\s*RGB_Usage\s*\(\s*target\s*\)\s*\)\s*&&\s*!\s*RGB_Create\s*\(\s*b\s*,"
     r"\s*\(Uint32\)\s*size\s*,\s*target\s*\)\s*\)",
     "a respecify through a target that wants other usage makes the buffer again (#340 P5a-2)"),
    ("rg_buffer.c", "RG_Buf_Storage", r"if\s*\(\s*p->offset\s*!=\s*0\s*\)\s*\{[^{}]*\breturn\s+NULL\s*;\s*\}",
     "a storage range at a non-zero offset is refused: SDL_GPU binds the buffer whole, and the "
     "shader would read from its start"),
    ("rg_buffer.c", "RG_Buf_Storage", r"\*read\s*=\s*b\s*;\s*return\s+b->buf\s*;",
     "a binding point's buffer is what the slot gets, and what the draw stamps as read"),
    ("rg_buffer.c", "RG_Upload", r"\bname\s*=\s*rgb_stream\[rgb_stream_used\+\+\]\s*;.*"
     r"\bRGB_Queue\s*\(\s*b\s*,\s*0\s*,\s*\(Uint32\)\s*numbytes\s*,\s*data\s*,\s*true\s*\)\s*;"
     r"\s*\*outbuf\s*=\s*name\s*;",
     "each upload lands at offset 0 of a buffer of its own, cycled: last frame's draws keep their bytes"),
    ("rg_buffer.c", "RG_BindBufferRange", r"\brgb_points\[index\]\.buffer\s*=\s*buffer\s*;\s*"
     r"rgb_points\[index\]\.offset\s*=\s*buffer\s*\?\s*offset\s*:\s*0\s*;",
     "the binding point records the buffer and the offset it was bound at"),
    ("rg_frame.c", "RGF_RecordStage", r"\bSDL_GPUBuffer\s*\*buf\s*=\s*RG_Buf_Storage\s*\(\s*sb->point\s*,"
     r"\s*RGF_StandinExpected\s*\(\s*st\s*,\s*sb\s*\)\s*,\s*&read\s*\)\s*;"
     r".*\bslots\[sb->slot\]\s*=\s*buf\s*;.*\bslots\[sb->slot\]\s*=\s*rgf_ssbo\s*;",
     "each storage slot gets the buffer at its block's GL binding point, the stand-in when none"),
    ("rg_frame.c", "RGF_Replay", r"\bSDL_BindGPUVertexStorageBuffers\s*\(\s*pass\s*,\s*0\s*,\s*d->vssbo\s*,\s*d->nvssbo\s*\)\s*;"
     r".*\bSDL_BindGPUFragmentStorageBuffers\s*\(\s*pass\s*,\s*0\s*,\s*d->fssbo\s*,\s*d->nfssbo\s*\)\s*;",
     "the replay binds the draw's own storage slots"),
    ("rg_frame.c", "RGF_CommitDraw", r"\bRG_Buf_StampRead\s*\(",
     "a committed draw stamps the storage buffers it reads, so an upload into one ends the segment"),
    ("rg_shader.c", "RG_CheckStage", r"\bfirst\s*=\s*refl->samplers\s*\+\s*refl->ro_storage_textures\s*;.*"
     r"\bslot\s*=\s*\(int\)\s*out->ssbos\[i\]\.slot\s*-\s*first\s*;.*"
     r"\bout->ssbos\[i\]\.slot\s*=\s*\(Uint8\)\s*slot\s*;",
     "a storage block's slot is its binding past the stage's sampled and storage textures, and that "
     "is what the stage keeps (a fragment stage's raw binding counts its samplers)"),
)


def check_storage(root):
    """#340 P2e: storage buffers for instanced and skeletal alias models."""
    # The block-name table against every graphics stage's declarations.
    defs = {}
    for h in ("engine/h2shared/gl_lightcluster.h",):
        for m in re.finditer(r"^\s*#\s*define\s+(\w+)\s+(\d+)\b", (root / h).read_text(), re.M):
            defs[m.group(1)] = int(m.group(2))

    def value(tok, where):
        if tok.isdigit():
            return int(tok)
        if tok in defs:
            return defs[tok]
        fail("%s: storage binding %s is neither a number nor a gl_lightcluster.h #define" % (where, tok))
        return None
    declared = {}
    for p in sorted((root / "engine/shaders").glob("*")):
        if p.suffix not in (".glsl", ".inc") or p.name.endswith("_comp.glsl"):
            continue
        code = strip_c_comments(p.read_text(errors="replace"))
        code = re.sub(r"^\s*#\s*define\b.*$", "", code, flags=re.M)
        for rx in (SSBO_DECL, SSBO_PLAIN):
            for m in rx.finditer(code):
                v = value(m.group(1), p.name)
                prev = declared.setdefault(m.group(2), (v, p.name))
                if prev[0] != v:
                    fail("engine/shaders: storage block %s is GL binding %s in %s and %s in %s -- the "
                         "SDL_GPU backend finds the point by name (#340 P2e)"
                         % (m.group(2), prev[0], prev[1], v, p.name))
    if not declared:
        fail("engine/shaders: no storage block found -- the P2e table check has nothing to hold")
    rs = "engine/h2shared/rg_shader.c"
    code = strip_c_comments((root / rs).read_text(errors="replace"))
    m = re.search(r"\brg_storage_points\s*\[\s*\]\s*=\s*\{(.*?)\};", code, re.S)
    table = {}
    if not m:
        fail("%s: no rg_storage_points[] table (#340 P2e)" % rs)
    else:
        for e in re.finditer(r"\{\s*\"(\w+)\"\s*,\s*(\w+)\s*,\s*\w+\s*,\s*-?\w+\s*\}", m.group(1)):
            table[e.group(1)] = value(e.group(2), rs)
    for name, (v, where) in sorted(declared.items()):
        if name not in table:
            fail("%s: rg_storage_points has no %s (%s, GL binding %s) -- under -gpu its slot reads the "
                 "zeroed stand-in (#340 P2e)" % (rs, name, where, v))
        elif table[name] != v:
            fail("%s: rg_storage_points maps %s to %s, %s binds it at %s -- under -gpu the slot would "
                 "read another block's buffer (#340 P2e)" % (rs, name, table[name], where, v))
    for name in sorted(set(table) - set(declared)):
        fail("%s: rg_storage_points names %s, which no graphics stage declares -- drop it" % (rs, name))

    # Capabilities: storage on, compute off.
    b = body_named(root, "engine/h2shared/gl_vidsdl.c", "GL_Init_NullGL")
    if b is not None:
        on = sorted(set(re.findall(r"\bgl_renderer_caps\.(\w+)\s*=\s*true\s*;", b)))
        if on != ["anisotropy", "compute_shaders", "float_color_buffer", "indexed_blending", "indirect_draw",
                  "oit", "shader_storage", "skeletal_animation", "texture_lod_bias"]:
            fail("engine/h2shared/gl_vidsdl.c: GL_Init_NullGL turns on %s; under -gpu exactly "
                 "shader_storage, skeletal_animation (#340 P2e), texture_lod_bias (sampler "
                 "mip_lod_bias, GitHub #521), anisotropy (sampler max_anisotropy, cap "
                 "RG_MaxAnisotropy), float_color_buffer (r_hdr's RGBA16F targets, P4e), "
                 "compute_shaders and indirect_draw (P5a-2: rg_compute.c, each pass not routed yet "
                 "behind a gate of its own), indexed_blending and oit (a blend per colour target, "
                 "P6c) are real" % (on or "nothing"))
        on = re.search(r"\bgl_renderer_caps\.compute_shaders\s*=\s*true\s*;", b)
        init = re.search(r"\bGL_PostProcess_Init\s*\(\s*\)\s*;", b)
        if not (on and init and on.end() <= init.start()):
            fail("engine/h2shared/gl_vidsdl.c: GL_Init_NullGL must set compute_shaders before "
                 "GL_PostProcess_Init () -- it builds the palette LUT (#340 P5a-2)")
        # postprocess is the one that follows the chain (#340 P4a-2, check_render_targets).
        other = [c for c in re.findall(r"\bgl_renderer_caps\.(\w+)\s*=\s*([^;]+);", b)
                 if c[1].strip() not in ("true", "false", "GL_RENDERER_DESKTOP_43", '"SDL_GPU"')
                 and c != ("postprocess", "GL_PostProcess_Available()")]
        if other:
            fail("engine/h2shared/gl_vidsdl.c: GL_Init_NullGL sets %s from an expression -- every "
                 "capability there but postprocess is a constant (#340 P2e)" % ", ".join(c[0] for c in other))

    for f, fn, rx, why in STORAGE_PINS:
        rel = "engine/h2shared/" + f
        body = body_named(root, rel, fn)
        if body is not None and not re.search(rx, body, re.S):
            fail("%s: %s: %s (#340 P2e)" % (rel, fn, why))
    return 0


# The block kinds rg_shader.c may give, and which blocks hold which (#520):
# name -> (kind, pose format).  A block not listed must be (NEEDED, -1), so
# a new block reads as a routing gap until someone proves otherwise.
STANDIN_KINDS = {
    "PoseBuffer": ("RG_SSBO_POSE", "PV_QUAKE1"),
    "MD3PoseBuffer": ("RG_SSBO_POSE", "PV_MD3"),
    "BoneBuffer": ("RG_SSBO_POSE", "PV_IQM"),
    "LightBuffer": ("RG_SSBO_COMPUTE_FED", "-1"),
}
PV_VALUE = {"PV_QUAKE1": 0, "PV_MD3": 1, "PV_IQM": 2}
# The uniform-static compares a read of a COMPUTE_FED block may sit behind,
# whitespace dropped: each is 0 unless the light cluster ran this frame.
STANDIN_GATES = ("u_lmstyles.x>0.5", "u_dlight_scale>0.0", "v_dlightscale>0.0")
# Why those gates are 0 without compute: the C chain from the capability to
# each uniform.  (file, function, regex, why).
STANDIN_PINS = (
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_Build",
     r"^\s*if\s*\(\s*lc_failed\s*\)\s*return\s+false\s*;\s*"
     r"if\s*\(\s*!\s*gl_renderer_caps\.compute_shaders\s*\|\|\s*!\s*gl_renderer_caps\.shader_storage\s*\)"
     r"\s*return\s+false\s*;",
     "the grid's buffer exists only with compute"),
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_Update",
     r"^\s*float\b[^;]*;\s*float\b[^;]*;\s*GLint\b[^;]*;\s*int\b[^;]*;\s*"
     r"lc_valid_this_frame\s*=\s*false\s*;\s*if\s*\(\s*!\s*r_lightclusters\.integer\s*\)\s*return\s*;\s*"
     r"if\s*\(\s*!\s*lc_ready\s*&&\s*!\s*R_LightCluster_Build\s*\(\s*\)\s*\)\s*return\s*;",
     "the grid is valid for a frame only once Build succeeded"),
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_ShadesWorld",
     r"^\s*return\s+r_lightclusters\.integer\s*!=\s*0\s*&&\s*!\s*lc_failed\s*&&\s*"
     r"gl_renderer_caps\.compute_shaders\s*&&\s*gl_renderer_caps\.shader_storage\s*;\s*$",
     "GPU lightstyles (u_lmstyles.x) and alias dlights need compute"),
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_ShadesAlias",
     r"^\s*return\s+r_lightclusters_models\.integer\s*!=\s*0\s*&&\s*R_LightCluster_ShadesWorld\s*\(\s*\)\s*;\s*$",
     "alias dlights need what the world's need"),
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_AliasActive",
     r"^\s*return\s+R_LightCluster_ShadesAlias\s*\(\s*\)\s*&&\s*lc_valid_this_frame\s*&&[^;|]*;\s*$",
     "an alias dlight scale needs a valid grid"),
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_BindForWorld",
     r"\bscale\s*=\s*0\.0f\s*;\s*if\s*\(\s*lc_valid_this_frame\s*&&[^)|]*\)\s*\{.*?\}\s*"
     r"R_SetWorldDlight\s*\(\s*scale\s*,",
     "u_dlight_scale is 0 unless the grid is valid"),
    ("engine/hexen2/gl_rsurf.c", "LM_GpuStylesWanted",
     r"#\s*else\s*return\s+r_gpulightstyles\.integer\s*!=\s*0\s*&&\s*lm_atlas_enabled\s*&&\s*"
     r"R_LightCluster_ShadesWorld\s*\(\s*\)\s*;",
     "u_lmstyles.x is 1 only while the light cluster shades the world"),
    ("engine/hexen2/gl_rsurf.c", "R_LightStyles_FrameSetup",
     r"\bwant\s*=\s*LM_GpuStylesWanted\s*\(\s*\)\s*&&[^;|]*;.*"
     r"\bR_SetWorldLMStyles\s*\(\s*lm_gpu_styles\s*\?\s*1\.0f\s*:\s*0\.0f\s*,",
     "u_lmstyles.x is lm_gpu_styles, which follows LM_GpuStylesWanted"),
    ("engine/hexen2/gl_rmain.c", "R_AliasDlightScale",
     r"^\s*if\s*\(\s*!\s*want\s*\|\|\s*!\s*R_LightCluster_AliasActive\s*\(\s*\)\s*\)\s*return\s+0\.0f\s*;",
     "u_alias_dlight is 0 unless the grid is live"),
    ("engine/h2shared/rg_buffer.c", "RG_Buf_Storage",
     r"if\s*\(\s*!p\s*\|\|\s*!p->buffer\s*\)\s*\{\s*if\s*\(\s*!unbound_ok\s*\)\s*RG_NoteUnhandled\s*\("
     r"[^;]*;\s*return\s+NULL\s*;\s*\}",
     "nothing bound is counted unless the caller proved the slot unread"),
    ("engine/h2shared/rg_frame.c", "RGF_StandinExpected",
     r"^\s*int\s+i\s*,\s*pv\s*;\s*switch\s*\(\s*sb->kind\s*\)\s*\{\s*"
     r"case\s+RG_SSBO_COMPUTE_FED\s*:\s*return\s+!\s*R_LightCluster_Available\s*\(\s*\)\s*;\s*"
     r"case\s+RG_SSBO_POSE\s*:\s*pv\s*=\s*RGF_PoseVertType\s*\(\s*st\s*\)\s*;\s*"
     r"if\s*\(\s*pv\s*<\s*0\s*\|\|\s*pv\s*==\s*sb->format\s*\)\s*return\s+false\s*;\s*"
     r"for\s*\(\s*i\s*=\s*0\s*;\s*i\s*<\s*st->num_ssbos\s*;\s*i\+\+\s*\)\s*\{\s*"
     r"const\s+rgssbo_t\s*\*o\s*=\s*&st->ssbos\[i\]\s*;\s*"
     r"if\s*\(\s*o\s*!=\s*sb\s*&&\s*o->kind\s*==\s*RG_SSBO_POSE\s*&&\s*o->format\s*==\s*pv\s*\)\s*return\s+true\s*;\s*\}\s*"
     r"return\s+false\s*;\s*default\s*:\s*return\s+false\s*;\s*\}\s*$",
     "a compute-fed block is excused only while the light cluster has no grid this frame (#340 "
     "P5a-2), a pose block only while the draw's pose type is another pose block's of the same "
     "stage, and nothing else ever"),
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_Available",
     r"^\s*\{\s*return\s+lc_valid_this_frame\s*;\s*\}?\s*$",
     "the per-frame truth: the grid was built and dispatched for this frame"),
    ("engine/h2shared/rg_frame.c", "RGF_PoseVertType",
     r"RGF_StageHasBlock\s*\(\s*st\s*,\s*\"VertParams\"\s*\)\s*\)\s*\{\s*name\s*=\s*\"VertParams\"\s*;\s*"
     r"ofs\s*=\s*\(int\)\s*\(\s*offsetof\s*\(\s*r_vertparams_t\s*,\s*posei\s*\)\s*\+\s*2\s*\*\s*sizeof\s*\(\s*int\s*\)\s*\)\s*;\s*"
     r"need\s*=\s*\(int\)\s*sizeof\s*\(\s*r_vertparams_t\s*\)\s*;.*"
     r"\bb\s*=\s*RG_Frame_BlockIndex\s*\(\s*name\s*\)\s*;\s*"
     r"if\s*\(\s*b\s*<\s*0\s*\|\|\s*rgb_blocks\[b\]\.size\s*<\s*need\s*\)\s*return\s+-1\s*;\s*"
     r"memcpy\s*\(\s*&v\s*,\s*rgb_blocks\[b\]\.flushed\s*\+\s*ofs\s*,",
     "the pose type is the stage's own VertParams as flushed, u_vposei.z (uniforms.inc), or for a "
     "shadow caster its ShadowPass u_shadowpose.z (#340 P6b)"),
)
# The one writer of each gate uniform's C mirror (gl_uniforms.c), and who
# calls it: (regex over gl_uniforms.c, the function it must sit in).
STANDIN_WRITERS = (
    (r"\bvertparams\.alias\s*\[\s*0\s*\]\s*=", "R_SetAliasDlight"),
    (r"\bworldframe\.lmstyles\b", "R_SetWorldLMStyles"),
    (r"\bworldframe\.gridz\b(?!\s*\[\s*3\s*\])", "R_SetWorldDlight"),
)
STANDIN_CALLERS = {
    # setter -> {file: functions allowed to call it}
    "R_SetWorldDlight": {"engine/h2shared/gl_lightcluster.c": {"R_LightCluster_BindForWorld"}},
    "R_SetWorldLMStyles": {"engine/hexen2/gl_rsurf.c": {"R_LightStyles_FrameSetup"}},
}


def gl_regions(body, rx_if):
    """[(N, if_span, else_span or None)] for each `if (<sel> == N) {` in body."""
    out = []
    for m in rx_if.finditer(body):
        o = body.index("{", m.start())
        c = match_brace(body, o)
        if c < 0:
            continue
        e = re.match(r"\s*else\s*\{", body[c + 1:])
        es = None
        if e:
            eo = c + 1 + e.end() - 1
            ec = match_brace(body, eo)
            if ec >= 0:
                es = (eo, ec)
        out.append((int(m.group(1)), (o, c), es))
    return out


def match_brace(text, o):
    d = 0
    for i in range(o, len(text)):
        if text[i] == "{":
            d += 1
        elif text[i] == "}":
            d -= 1
            if d == 0:
                return i
    return -1


def check_standin(root):
    """#520: the zeroed storage stand-in is counted unless provably unread."""
    rs = "engine/h2shared/rg_shader.c"
    code = strip_c_comments((root / rs).read_text(errors="replace"))
    m = re.search(r"\brg_storage_points\s*\[\s*\]\s*=\s*\{(.*?)\};", code, re.S)
    kinds = {}
    if m:
        for e in re.finditer(r"\{\s*\"(\w+)\"\s*,\s*\w+\s*,\s*(\w+)\s*,\s*(-?\w+)\s*\}", m.group(1)):
            kinds[e.group(1)] = (e.group(2), e.group(3))
    if not kinds:
        fail("%s: rg_storage_points has no kind and pose-format columns -- every unbound storage slot "
             "is counted as a routing gap, the expected ones included (#520)" % rs)
        return 0
    for name, kf in sorted(kinds.items()):
        want = STANDIN_KINDS.get(name, ("RG_SSBO_NEEDED", "-1"))
        if kf != want:
            fail("%s: rg_storage_points gives %s %s, the proof in tools/test_rg_sources.py covers %s "
                 "(#520)" % (rs, name, kf, want))
    if not re.search(r"\bsb->kind\s*=\s*\(Uint8\)\s*RG_StorageKind\s*\(\s*sb->name\s*,\s*&format\s*\)\s*;"
                     r"\s*sb->format\s*=\s*\(Sint8\)\s*format\s*;", code):
        fail("%s: the reflection does not record each storage block's kind and format (#520)" % rs)

    files = {}
    for p in sorted((root / "engine/shaders").glob("*")):
        if p.suffix in (".glsl", ".inc") and not p.name.endswith("_comp.glsl"):
            files[p.name] = strip_c_comments(p.read_text(errors="replace"))

    # COMPUTE_FED: every read of the block's members is in a function, and
    # reaches main() only through a call that is the whole of an
    # `if (<gate>) ...;` line.
    for block in sorted(b for b, k in kinds.items() if k[0] == "RG_SSBO_COMPUTE_FED"):
        members = set()
        for code in files.values():
            for d in re.finditer(r"\bbuffer\s+%s\s*\{([^}]*)\}" % block, code):
                members |= set(re.findall(r"(\w+)\s*\[", d.group(1)))
        if not members:
            fail("engine/shaders: no array member found in storage block %s (#520)" % block)
            continue
        mrx = re.compile(r"\b(%s)\s*\[" % "|".join(sorted(members)))
        for fname, code in sorted(files.items()):
            outside = re.sub(r"\bbuffer\s+%s\s*\{[^}]*\}" % block, "", code)
            for n, b, e in reversed(functions(outside)):
                outside = outside[:b] + outside[e + 1:]
            hit = mrx.search(outside)
            if hit:
                fail("engine/shaders/%s: %s[] named outside a function (a macro or a global) -- the #520 "
                     "proof follows reads through functions only" % (fname, hit.group(1)))

        def ungated(body, rx):
            for c in rx.finditer(body):
                ls = body.rfind("\n", 0, c.start()) + 1
                le = body.find("\n", c.start())
                line = re.sub(r"\s+", "", body[ls:le if le >= 0 else len(body)])
                g = re.match(r"if\((.*?)\)", line)
                if not g or g.group(1) not in STANDIN_GATES or "else" in line or ";" not in line \
                        or line.index(";") != len(line) - 1:
                    return c.group(1)
                prev = body[:ls].rstrip()
                if prev.endswith("else"):
                    return c.group(1)
            return None
        readers, why = set(), {}
        while True:
            rx = re.compile(r"\b(%s)\s*[\[(]" % "|".join(sorted(members | readers)))
            grew = False
            for fname, code in files.items():
                for n, b, e in functions(code):
                    if not n or n in readers:
                        continue
                    hit = ungated(code[b:e], rx)
                    if hit:
                        readers.add(n)
                        why[n] = (fname, hit)
                        grew = True
            if not grew:
                break
        if not readers:
            fail("engine/shaders: no function reads %s -- the #520 proof has nothing to hold" % block)
        if "main" in readers:
            fname, hit = why["main"]
            fail("engine/shaders/%s: main() reaches %s (through %s) outside a whole-line `if (<gate>) ...;` "
                 "with a gate from %s -- under -gpu that read is the zeroed stand-in, which rg_frame.c "
                 "does not count (#520)" % (fname, block, hit, ", ".join(STANDIN_GATES)))
    # The alias gate's varying is the batch scale or 0, nothing else.
    for fname, code in sorted(files.items()):
        for a in re.finditer(r"\bv_dlightscale\s*=\s*([^;]*);", code):
            rhs, prev = a.group(1), None
            while rhs != prev:
                prev, rhs = rhs, re.sub(r"\([^()]*\)", "", rhs)
            if not re.fullmatch(r"\s*(?:\?\s*)?u_alias_dlight(?:\s*:\s*0\.0)?\s*", rhs):
                fail("engine/shaders/%s: v_dlightscale = %s -- the #520 proof takes it to be "
                     "u_alias_dlight or 0" % (fname, a.group(1).strip()))
    # Each gate uniform's mirror has one writer, called only from the chain.
    gu = "engine/h2shared/gl_uniforms.c"
    gcode = strip_c_comments((root / gu).read_text(errors="replace"))
    gfun = functions(gcode)
    for rx, fn in STANDIN_WRITERS:
        for w in re.finditer(rx, gcode):
            owner = [n for n, b, e in gfun if b < w.start() < e]
            if owner != [fn]:
                fail("%s: %s written in %s -- the #520 proof takes %s to be its only writer"
                     % (gu, w.group(0), owner[0] if owner else "file scope", fn))
    srcs = sorted(p for p in (root / "engine").rglob("*.c")
                  if not ("rust" in p.parts and "target" in p.parts))
    for p in srcs:
        rel = str(p.relative_to(root))
        src = strip_c_comments(p.read_text(errors="replace"))
        fun = None
        for a in re.finditer(r"\b(?:R|GL)_SetAliasDlight\s*\(([^;]*)\)\s*;", src):
            arg = a.group(1).strip()
            if not re.fullmatch(r"R_AliasDlightScale\s*\([^()]*\)|0\.0f|GL_GetAliasDlight\s*\(\s*\)|"
                                r"imm_alias_dlight", arg):
                fail("%s: %s -- u_alias_dlight must come from R_AliasDlightScale or be 0 (#520)"
                     % (rel, a.group(0)))
        for setter, allowed in STANDIN_CALLERS.items():
            for a in re.finditer(r"\b%s\s*\(" % setter, src):
                if rel == gu:
                    continue
                fun = fun or functions(src)
                owner = [n for n, b, e in fun if b < a.start() < e]
                if not owner or owner[0] not in allowed.get(rel, ()):
                    fail("%s: %s called from %s -- the #520 proof takes %s to be its only caller"
                         % (rel, setter, owner[0] if owner else "file scope",
                            " / ".join(sorted(f for s in allowed.values() for f in s))))

    # POSE: in a stage that picks its pose block by u_poseverttype (the
    # only selector RGF_PoseVertType reads), each pose block's reads must
    # lie in regions that do not run at any other pose block's format --
    # the types at which rg_frame.c excuses it.
    poses = {b: PV_VALUE[k[1]] for b, k in kinds.items() if k[0] == "RG_SSBO_POSE" and k[1] in PV_VALUE}
    rx_if = re.compile(r"\bif\s*\(\s*u_poseverttype\s*==\s*(\d+)\s*\)\s*\{")
    for fname, code in sorted(files.items()):
        decl = {}
        for b in poses:
            d = re.search(r"\bbuffer\s+%s\s*\{([^}]*)\}" % b, code)
            if d:
                decl[b] = set(re.findall(r"(\w+)\s*\[", d.group(1)))
        if len(decl) < 2 or "u_poseverttype" not in code:
            continue
        for n, fb, fe in (f for f in functions(code) if f[0]):
            body = code[fb:fe]
            regions = gl_regions(body, rx_if)
            for b, mem in decl.items():
                for r in re.finditer(r"\b(%s)\s*\[" % "|".join(sorted(mem)), body):
                    for o in decl:
                        if o == b:
                            continue
                        at = poses[o]
                        runs = True     # unconditional: runs at every type
                        for N, (io, ic), es in regions:
                            if io < r.start() < ic:
                                runs = (N == at)
                            elif es and es[0] < r.start() < es[1]:
                                runs = (N != at)
                        if runs:
                            fail("engine/shaders/%s: %s reads %s[] where it runs at u_poseverttype %d, "
                                 "%s's format -- rg_frame.c excuses %s unbound at that type (#520)"
                                 % (fname, n, r.group(1), at, o, b))

    for rel, fn, rx, why in STANDIN_PINS:
        body = body_named(root, rel, fn)
        if body is not None and not re.search(rx, body, re.S | re.M):
            fail("%s: %s: %s (#520)" % (rel, fn, why))
    return 0


# (file, function, what the gate returns, the first thing it must come before,
#  what must come before the gate or None, why).  #340 P3a.
GPU_GATES = (
    ("engine/hexen2/r_part.c", "R_GPU_Particles_Init", "",
     r"\bGL_CreateParticleResources\s*\(", None,
     "the GPU particle buffers are raw GL, into the null table, for a path nothing draws"),
)


def check_translucency(root):
    """#340 P3a: the GL-only paths beside the liquids and translucents stay
    off under -gpu."""
    for rel, name, ret, first_rx, after_rx, why in GPU_GATES:
        if not (root / rel).is_file():
            fail("%s: missing -- the #340 P3a gate on %s has nothing to read" % (rel, name))
            continue
        code = strip_c_comments((root / rel).read_text(errors="replace"))
        bodies = [code[b:e] for n, b, e in functions(code) if n == name]
        # the real definition, not a tier's empty stub
        bodies = [b for b in bodies if re.search(first_rx, b)]
        if len(bodies) != 1:
            fail("%s: %d definitions of %s doing what the #340 P3a gate guards -- the check pins "
                 "exactly one" % (rel, len(bodies), name))
            continue
        body = bodies[0]
        gates = list(re.finditer(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*"
                                 r"return\s*%s\s*;\s*#\s*endif" % (re.escape(ret) if ret else ""), body))
        first = re.search(first_rx, body)
        ok = bool(gates) and first is not None and gates[0].start() < first.start()
        if ok:
            head = body[:gates[0].start()]
            ok = head.count("{") - head.count("}") == 1
            # and not inside a conditional the body opened (#if 0 hides it)
            opened = len(re.findall(r"^\s*#\s*if(?:def|ndef)?\b", head, re.M)) - \
                len(re.findall(r"^\s*#\s*endif\b", head, re.M))
            ok = ok and opened == 0
        if ok and after_rx:
            a = re.search(after_rx, body)
            ok = a is not None and a.end() <= gates[0].start()
        if not ok:
            want = "`#ifdef USE_SDL_GPU / if (R_GPU ()) return%s; / #endif`" % (" " + ret if ret else "")
            where = " after `%s`" % after_rx.replace("\\b", "").replace("\\s*", " ") if after_rx else ""
            fail("%s: %s needs %s%s at the body's own level, ahead of what it guards -- %s "
                 "(#340 P3a)" % (rel, name, want, where, why))
    rr = "engine/h2shared/rg_resource.c"
    b = body_named(root, rr, "RGT_CreateLevels")
    shape = (r"^\{\s*int\s+full\s*=\s*RGT_FullChain\s*\(\s*t\s*\)\s*;"
             r"\s*if\s*\(\s*t->usage\s*&\s*\(\s*SDL_GPU_TEXTUREUSAGE_COLOR_TARGET\s*\|\s*"
             r"SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET\s*\)\s*\)\s*return\s+q_min\s*\(\s*t->levels\s*,\s*full\s*\)\s*;"
             r"\s*if\s*\(\s*t->type\s*==\s*RG_TT_3D\s*\)\s*return\s+q_min\s*\(\s*t->levels\s*,\s*full\s*\)\s*;"
             r"\s*return\s+full\s*;\s*\}?$")
    if b is not None and not re.match(shape, b.strip()):
        fail("%s: RGT_CreateLevels must be exactly: the full chain, render targets and then 3D textures "
             "with the levels GL defined (`if (t->type == RG_TT_3D) return q_min (t->levels, full);`), "
             "everything else the full chain -- SDL 3.4.12's Vulkan defragmenter copies each level of a "
             "3D texture at level 0's depth, out of bounds past level 0 (#340 P3a)" % rr)
    # That workaround is only free while every 3D texture defines level 0
    # alone: a level defined after first use re-creates the texture and loses
    # its contents (counted in gpu_unrouted, caught by nothing else).
    for p in sorted((root / "engine").rglob("*.c")):
        if "rust" in p.parts:
            continue
        code = strip_c_comments(p.read_text(errors="replace"))
        for m in re.finditer(r"\bR_TexImage3D\s*\(\s*GL_TEXTURE_3D\s*,\s*[^,]+,\s*([^,]+?)\s*,", code):
            if m.group(1) != "0":
                fail("%s:%d: R_TexImage3D (GL_TEXTURE_3D, ...) at level `%s` -- under -gpu a 3D texture "
                     "gets only the levels it defines before first use (rg_resource.c "
                     "RGT_CreateLevels, the SDL 3.4.12 defragmenter workaround); a mipped 3D texture "
                     "needs that revisited first (#340 P3a)"
                     % (p.relative_to(root), code.count("\n", 0, m.start()) + 1, m.group(1)))

POINT_SIZE = re.compile(r"\bGL_SetPointSize\s*\(\s*([^)]*?)\s*\)")


def num(v):
    try:
        return float(v.rstrip("fF"))
    except ValueError:
        return None


def check_points(root):
    """#340 P3b: square particles keep their size under -gpu, and the sweep's
    test fixtures are cheat-gated."""
    sh = "engine/shaders/spart_vert.glsl"
    size = None
    if not (root / sh).is_file():
        fail("%s: missing -- the #340 P3b point-size pin has nothing to read" % sh)
    else:
        src = strip_c_comments((root / sh).read_text())
        writes = re.findall(r"\bgl_PointSize\b", src)
        m = re.search(r"#\s*(?:ifdef\s+VULKAN|if\s+defined\s*(?:\(\s*VULKAN\s*\)|\s+VULKAN))[ \t]*\n"
                      r"\s*gl_PointSize\s*=\s*([0-9.]+)[fF]?\s*;\s*\n\s*#\s*endif\b"
                      r"\s*VK_FLIP_Y\s*\(\s*\)\s*\}\s*$", src)
        opened = 1
        if m:
            head = src[:m.start()]
            opened = len(re.findall(r"^\s*#\s*if(?:def|ndef)?\b", head, re.M)) - \
                len(re.findall(r"^\s*#\s*endif\b", head, re.M))
        if len(writes) != 1 or m is None or opened != 0 or num(m.group(1)) is None:
            fail("%s: main() must end `#ifdef VULKAN / gl_PointSize = <size>; / #endif / VK_FLIP_Y()`, "
                 "the file's one gl_PointSize, under no other conditional -- SDL_GPU has no point-size "
                 "state, so a point-list pipeline takes it from the vertex stage (and Vulkan requires the "
                 "write), while GL keeps glPointSize and its preprocessed program (#340 P3b)" % sh)
        else:
            size = num(m.group(1))

    # Every size GL_SetPointSize is handed, outside its own definition.
    sizes = {}
    for p in sorted((root / "engine").rglob("*.c")):
        if "rust" in p.parts:
            continue
        rel = str(p.relative_to(root))
        code = strip_c_comments(p.read_text(errors="replace"))
        for m in POINT_SIZE.finditer(code):
            if re.match(r"float\s+\w+$", m.group(1)):
                continue        # the definition, gl_pipeline.c
            v = num(m.group(1))
            if v is None:
                fail("%s:%d: GL_SetPointSize (%s) -- not a literal, so the Vulkan stage's size cannot be "
                     "held to it; a size that varies needs a uniform in spart_vert.glsl (#340 P3b)"
                     % (rel, code.count("\n", 0, m.start()) + 1, m.group(1)))
            elif v != 1.0:
                sizes.setdefault(v, set()).add(rel)
    if len(sizes) != 1:
        fail("GL_SetPointSize: %d point sizes besides the 1.0 reset (%s) -- spart_vert.glsl writes one "
             "literal under VULKAN, right only while every point batch uses one size; more than one "
             "needs a uniform (#340 P3b)" % (len(sizes), sorted(sizes) or "none"))
    elif size is not None and next(iter(sizes)) != size:
        v = next(iter(sizes))
        fail("%s: gl_PointSize = %g under VULKAN, but GL_SetPointSize sets %g (%s) -- -gpu would draw "
             "square particles at a size GL does not (#340 P3b)" % (sh, size, v, ", ".join(sorted(sizes[v]))))

    # Every point draw is the square-particle batch, on a spart_vert program.
    rp = "engine/hexen2/r_part.c"
    for p in sorted((root / "engine").rglob("*.c")):
        if "rust" in p.parts or re.match(r"rg_\w+\.c$", p.name):
            continue
        rel = str(p.relative_to(root))
        code = strip_c_comments(p.read_text(errors="replace"))
        for n, b, e in functions(code):
            if re.search(r"\bGL_POINTS\b", code[b:e]) and (rel, n) != (rp, "R_DrawParticles_Real"):
                fail("%s: %s draws GL_POINTS -- under -gpu a point's size comes from the vertex stage, "
                     "and only spart_vert.glsl writes one (R_DrawParticles_Real's batch, #340 P3b)"
                     % (rel, n))
    b = body_named(root, rp, "R_DrawParticles_Real")
    if b is not None:
        pts = re.findall(r"\bGL_ImmEnd\s*\(\s*GL_POINTS\s*,\s*(\w+)\s*\)", b)
        sq = re.search(r"\bsquare\s*=\s*!\s*gl_particles\.integer\s*&&\s*!\s*showtris\s*;", b)
        pr = re.search(r"\bprog\s*=\s*showtris\s*\?\s*&gl_shader_flat\s*:\s*OIT_InPass\s*\(\s*\)\s*\?\s*"
                       r"&gl_shader_particle_oit\s*:\s*&gl_shader_particle\s*;", b)
        if not pts or set(pts) != {"prog"} or not sq or not pr or \
           len(re.findall(r"\bGL_POINTS\b", b)) != len(pts):
            fail("%s: R_DrawParticles_Real's points must be GL_ImmEnd (GL_POINTS, prog) alone, with "
                 "`square = !gl_particles.integer && !showtris;` and prog gl_shader_particle or its OIT "
                 "twin outside showtris -- the programs whose vertex stage writes gl_PointSize "
                 "(#340 P3b)" % rp)
    gs = strip_c_comments((root / "engine/h2shared/gl_shader.c").read_text(errors="replace"))
    for prog in ("RPROG_PARTICLE", "RPROG_PARTICLE_OIT"):
        if not re.search(r"\[\s*%s\s*\]\s*=\s*\{[^{}]*\{\s*\{\s*GLSL_VERT_HEADER\s*,\s*spart_vert\s*," % prog, gs):
            fail("engine/h2shared/gl_shader.c: %s's vertex stage must be spart_vert, the one that writes "
                 "gl_PointSize for -gpu's square particles (#340 P3b)" % prog)

    # The fixtures' gate, noclip's.
    cm = "engine/hexen2/cl_main.c"
    g = body_named(root, cm, "CL_TestFixtureAllowed")
    if g is not None:
        cond = re.search(r"\bif\s*\((.*?)\)\s*\{", g, re.S)
        terms = {re.sub(r"\s+", "", t) for t in cond.group(1).split("||")} if cond else set()
        want = {"cls.state!=ca_connected", "!cl.worldmodel", "!sv.active", "*sv_globals.deathmatch",
                "*sv_globals.coop", "skill.integer>2"}
        if terms != want or not re.search(r"return\s+false\s*;\s*\}\s*return\s+true\s*;\s*\}?$", g.strip()):
            fail("%s: CL_TestFixtureAllowed must refuse unless this process serves the map, with no "
                 "deathmatch or coop and skill 2 or under -- noclip's conditions plus a local server "
                 "(`%s`) -- and allow nothing else: testparticles and testentity are cheats (#340 P3b)"
                 % (cm, " || ".join(sorted(want))))
    for rel, name, first in ((rp, "R_TestParticles_f", r"\bAllocParticle\s*\(|\bAngleVectors\s*\("),
                             (cm, "CL_TestEntity_f",
                              r"\bcl_static_entities\b|\bMod_ForName\s*\(|\bcl\.num_statics\b|"
                              r"\bFS_OpenFileHandle\s*\(")):
        b = body_named(root, rel, name)
        if b is None:
            continue
        gate = re.search(r"\bif\s*\(\s*!\s*CL_TestFixtureAllowed\s*\(\s*\)\s*\)\s*return\s*;", b)
        f = re.search(first, b)
        head = b[:gate.start()] if gate else ""
        # at the body's own level, and not inside a conditional it opened (#if 0)
        opened = len(re.findall(r"^\s*#\s*if(?:def|ndef)?\b", head, re.M)) - \
            len(re.findall(r"^\s*#\s*endif\b", head, re.M))
        if not gate or not f or gate.start() > f.start() or \
           head.count("{") - head.count("}") != 1 or opened != 0:
            fail("%s: %s must return on `!CL_TestFixtureAllowed ()` at the body's own level before it "
                 "touches anything -- the gate is what makes it a cheat (#340 P3b)" % (rel, name))
    for rel, cmd, name in ((rp, "testparticles", "R_TestParticles_f"), (cm, "testentity", "CL_TestEntity_f")):
        code = strip_c_comments((root / rel).read_text(errors="replace"))
        if not re.search(r'\bCmd_AddCommand\s*\(\s*"%s"\s*,\s*%s\s*\)' % (cmd, name), code):
            fail('%s: Cmd_AddCommand ("%s", %s) -- tools/sweep-particles-gpu.steps runs it (#340 P3b)'
                 % (rel, cmd, name))


# Every fog read in a shader, the eye distance the stages hand on included.
FOG_READ = re.compile(r"\b(?:u_fog_density|u_fog_color|u_skyfog|u_ffogv|u_fskyfog|v_fogdist)\b")
# What tells the two compiles apart: the macros only the SPIR-V compile
# defines (glslang predefines both), and the version (the GL tier header is
# 430, the Vulkan copy 450).
BACKEND_MACRO = re.compile(r"\b(?:VULKAN|GL_SPIRV|__VERSION__)\b")
# The fogged programs' stages.  Inside a backend conditional these may hold
# directives only (the gl_VertexID aliases), plus the one statement allowed
# below: anything else there could change what fog does on one backend
# without naming fog -- a write to a local after the blend, say.
FOG_STAGES = ("sworld_vert.glsl", "sworld_frag.glsl", "sworld_opaque_frag.glsl",
              "salias_vert.glsl", "salias_inst_vert.glsl", "sskeletal_vert.glsl", "salias_frag.glsl",
              "spart_vert.glsl", "spart_gpu_vert.glsl", "spart_frag.glsl",
              "ssky_layers_vert.glsl", "ssky_layers_frag.glsl")
FOG_STAGE_OK = {("spart_vert.glsl", "gl_PointSize = 2.0;")}     # check_points' write
# The stages that hand v_fogdist on, one location per family: GL links
# varyings by name, Vulkan by location, so a mismatch is invisible on GL and
# leaves -gpu's fog reading another varying.
FOG_VARYING_FAMILIES = (
    ("sworld_vert.glsl", "sworld_frag.glsl", "sworld_opaque_frag.glsl"),
    ("salias_vert.glsl", "salias_inst_vert.glsl", "sskeletal_vert.glsl", "salias_frag.glsl"),
    ("spart_vert.glsl", "spart_gpu_vert.glsl", "spart_frag.glsl"),
)
# Each fogged program's blend, which must stay: (file, the blend).
FOG_BLENDS = (
    ("sworld_frag.glsl", r"\bcolor\.rgb\s*=\s*mix\s*\(\s*u_fog_color\s*,\s*color\.rgb\s*,"),
    ("sworld_opaque_frag.glsl", r"\bcolor\.rgb\s*=\s*mix\s*\(\s*u_fog_color\s*,\s*color\.rgb\s*,"),
    ("salias_frag.glsl", r"\bcolor\.rgb\s*=\s*mix\s*\(\s*u_fog_color\s*,\s*color\.rgb\s*,"),
    ("spart_frag.glsl", r"\bcolor\.rgb\s*=\s*mix\s*\(\s*u_fog_color\s*,\s*color\.rgb\s*,"),
    ("ssky_layers_frag.glsl", r"\bcolor\s*=\s*mix\s*\(\s*color\s*,\s*u_skyfog\.rgb\s*,\s*u_skyfog\.a\s*\)"),
)
# A C function that touches fog in any of these ways never names the backend.
FOG_C_SYMBOL = re.compile(r"\b(?:Fog_\w+|r_skyfog|skyfog|fogdensity|r_fog_density|r_fog_color|R_SetFog|"
                          r"R_SetSkyFog|R_SetWorldFrag|Sky_LayerFogAlpha|Sky_LayerFogColor|Sky_FastColor)\b")
BACKEND_C = re.compile(r"\bR_GPU\b|\brg_active\b|\bUSE_SDL_GPU\b")


def pp_backend_spans(code, rx):
    """[(start, end)] of the text inside a preprocessor conditional whose
    condition (or an #elif of it) matches rx -- the #else arms included."""
    spans, stack, pos = [], [], 0
    for line in code.splitlines(True):
        d = re.match(r"\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)", line)
        if d:
            k, rest = d.group(1), d.group(2)
            if k in ("ifdef", "ifndef", "if"):
                stack.append([bool(rx.search(rest)), pos + len(line)])
            elif k == "elif" and stack:
                stack[-1][0] = stack[-1][0] or bool(rx.search(rest))
            elif k == "endif" and stack:
                hit, start = stack.pop()
                if hit:
                    spans.append((start, pos))
        pos += len(line)
    return spans


def check_fog(root):
    """#340 P3c: fog is the same uniforms on both backends -- no shader stage
    fogs under one compile only, and nothing on the C side decides fog by
    backend."""
    sd = root / "engine/shaders"
    for p in sorted(sd.glob("*")):
        if p.suffix not in (".glsl", ".inc"):
            continue
        stack = []
        for ln, line in enumerate(strip_c_comments(p.read_text(errors="replace")).splitlines(), 1):
            d = re.match(r"\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)", line)
            if d:
                k, rest = d.group(1), d.group(2)
                if k in ("ifdef", "ifndef", "if"):
                    stack.append(bool(BACKEND_MACRO.search(rest)))
                elif k == "elif" and stack:
                    stack[-1] = stack[-1] or bool(BACKEND_MACRO.search(rest))
                elif k == "endif" and stack:
                    stack.pop()
                continue
            if not any(stack) or not line.strip() or re.match(r"\s*#", line):
                continue
            if FOG_READ.search(line):
                fail("engine/shaders/%s:%d: a fog read inside a VULKAN / GL_SPIRV / __VERSION__ conditional "
                     "-- fog is FragParams' u_ffogv / u_fskyfog on both backends, and a stage that fogs under "
                     "one compile only draws fog on GL and not under -gpu, or the reverse (#340 P3c)"
                     % (p.name, ln))
            elif p.name in FOG_STAGES and (p.name, " ".join(line.split())) not in FOG_STAGE_OK:
                fail("engine/shaders/%s:%d: a statement inside a VULKAN / GL_SPIRV / __VERSION__ conditional "
                     "in a fogged program's stage (`%s`) -- it can change the fog one backend draws without "
                     "naming fog; directives only there (#340 P3c)" % (p.name, ln, " ".join(line.split())[:60]))
    for fam in FOG_VARYING_FAMILIES:
        locs = {}
        for f in fam:
            src = strip_c_comments((sd / f).read_text(errors="replace")) if (sd / f).is_file() else ""
            m = re.findall(r"\b(?:VERT_OUT|FRAG_IN)\s*\(\s*(\d+)\s*\)\s*(?:out|in)\s+(?:\w+\s+)?float\s+v_fogdist\s*;", src)
            locs[f] = m[0] if len(m) == 1 else None
        if None in locs.values() or len(set(locs.values())) != 1:
            fail("engine/shaders: v_fogdist must be declared once per stage, at one location, across %s (%s) "
                 "-- Vulkan links varyings by location, so a mismatch leaves -gpu's fog reading another "
                 "varying while GL, linking by name, looks right (#340 P3c)"
                 % (", ".join(fam), ", ".join("%s=%s" % (f, locs[f]) for f in fam)))
    for f, rx in FOG_BLENDS:
        if not (sd / f).is_file():
            fail("engine/shaders/%s: missing -- the #340 P3c fog pin has nothing to read" % f)
        elif not re.search(rx, strip_c_comments((sd / f).read_text(errors="replace"))):
            fail("engine/shaders/%s: its fog blend (`%s`) is gone -- tools/sweep-fog-gpu.steps holds "
                 "this program's fog against GL (#340 P3c)" % (f, re.sub(r"\\[bs]\*?", " ", rx).replace("\\", "").strip()))
    un = sd / "uniforms.inc"
    if un.is_file():
        src = strip_c_comments(un.read_text(errors="replace"))
        blk = re.search(r"FRAG_UBO\s*\(\s*0\s*\)\s*uniform\s+FragParams\s*\{([^}]*)\}", src)
        defs = all(re.search(r"#\s*define\s+%s\s+%s\s*$" % (a, re.escape(b)), src, re.M)
                   for a, b in (("u_fog_color", "u_ffogv.xyz"), ("u_fog_density", "u_ffogv.w"),
                                ("u_skyfog", "u_fskyfog")))
        if not blk or not re.search(r"\bvec4\s+u_ffogv\s*;", blk.group(1)) or \
           not re.search(r"\bvec4\s+u_fskyfog\s*;", blk.group(1)) or not defs:
            fail("engine/shaders/uniforms.inc: u_ffogv and u_fskyfog must be FragParams members, with "
                 "u_fog_color / u_fog_density / u_skyfog their #defines -- the block R_FlushUniforms "
                 "hands SDL_GPU, and the only route fog has to a -gpu draw (#340 P3c)")
    else:
        fail("engine/shaders/uniforms.inc: missing -- the #340 P3c fog pin has nothing to read")

    gu = "engine/h2shared/gl_uniforms.c"
    for name, member in (("R_SetFog", "fog"), ("R_SetSkyFog", "skyfog")):
        b = body_named(root, gu, name)
        if b is not None and (BACKEND_C.search(b) or "return" in b or
                              not re.search(r"\bRU_Set4\s*\(\s*fragparams\.%s\s*," % member, b) or
                              not re.search(r"\bfrag_dirty\s*=\s*true\s*;", b)):
            fail("%s: %s must write fragparams.%s and mark FragParams dirty on both backends, with no "
                 "backend test and no early return (#340 P3c)" % (gu, name, member))
    b = body_named(root, gu, "RU_FlushToBackend")
    if b is not None and not re.search(r"\{\s*&\s*frag_dirty\s*,\s*RU_NAME_FRAG\s*\}", b):
        fail("%s: RU_FlushToBackend's rows must hand FragParams over (`{ &frag_dirty, RU_NAME_FRAG }`) "
             "-- the fog and sky-fog uniforms under -gpu (#340 P3c)" % gu)
    if (root / gu).is_file() and not re.search(
            r"\bRG_UniformBlockRegister\s*\(\s*RU_NAME_FRAG\s*,\s*&\s*fragparams\s*,\s*sizeof\s*\(\s*fragparams\s*\)\s*\)",
            strip_c_comments((root / gu).read_text(errors="replace"))):
        fail("%s: FragParams must be registered with the backend whole "
             "(`RG_UniformBlockRegister (RU_NAME_FRAG, &fragparams, sizeof(fragparams))`) -- unregistered, "
             "RG_UniformBlockFlushed drops its flushes and -gpu draws with no fog (#340 P3c)" % gu)
    b = body_named(root, "engine/h2shared/rg_frame.c", "RG_UniformBlockFlushed")
    if b is not None and not re.search(r"\bmemcpy\s*\(\s*rgb_blocks\s*\[\s*i\s*\]\s*\.\s*flushed\s*,\s*"
                                       r"rgb_blocks\s*\[\s*i\s*\]\s*\.\s*mirror\s*,\s*"
                                       r"rgb_blocks\s*\[\s*i\s*\]\s*\.\s*size\s*\)", b):
        fail("engine/h2shared/rg_frame.c: RG_UniformBlockFlushed must snapshot the whole registered mirror "
             "(`memcpy (rgb_blocks[i].flushed, rgb_blocks[i].mirror, rgb_blocks[i].size)`) -- a partial copy "
             "leaves FragParams' fog members stale under -gpu (#340 P3c)")
    gf = "engine/h2shared/gl_fog.c"
    if (root / gf).is_file():
        code = strip_c_comments((root / gf).read_text(errors="replace"))
        if BACKEND_C.search(code):
            fail("%s: names the backend -- fog is computed once for both, and P3c's sweep holds -gpu "
                 "to GL's fog (#340 P3c)" % gf)
    else:
        fail("%s: missing -- the #340 P3c fog pin has nothing to read" % gf)
    # The fog decisions made on the CPU (the skybox's and the two-pass sky's
    # flat fog passes, r_fastsky's colour, the glows' attenuation, the
    # additive black) never ask which backend draws them.
    for p in sorted((root / "engine").rglob("*.c")):
        if "rust" in p.parts or re.match(r"rg_\w+\.c$", p.name):
            continue
        code = strip_c_comments(p.read_text(errors="replace"))
        spans = pp_backend_spans(code, BACKEND_C)
        for n, b, e in functions(code):
            body = code[b:e]
            if not FOG_C_SYMBOL.search(body):
                continue
            ln = code.count("\n", 0, b) + 1
            if BACKEND_C.search(body):
                fail("%s:%d: %s touches fog and names the backend (`%s`) -- fog draws the same under -gpu as "
                     "on GL; a backend decision belongs outside the functions that compute or draw fog "
                     "(#340 P3c)" % (p.relative_to(root), ln, n, BACKEND_C.search(body).group(0)))
            elif any(s0 <= b < s1 for s0, s1 in spans):
                fail("%s:%d: %s touches fog and is compiled under a backend conditional -- fog draws the "
                     "same under -gpu as on GL (#340 P3c)" % (p.relative_to(root), ln, n))


def and_terms(expr):
    """The top-level && operands of a C expression, outer parentheses
    peeled, each with its whitespace collapsed."""
    expr = expr.strip()
    while expr.startswith("(") and expr.endswith(")"):
        depth = 0
        for i, c in enumerate(expr):
            depth += {"(": 1, ")": -1}.get(c, 0)
            if depth == 0 and i < len(expr) - 1:
                break
        else:
            expr = expr[1:-1].strip()
            continue
        break
    out, depth, cur, i = [], 0, "", 0
    while i < len(expr):
        c = expr[i]
        depth += {"(": 1, ")": -1}.get(c, 0)
        if depth == 0 and expr.startswith("&&", i):
            out.append(" ".join(cur.split()))
            cur, i = "", i + 2
            continue
        cur += c
        i += 1
    out.append(" ".join(cur.split()))
    return out


def mirror_cull_term(t):
    """`!mirror`: the compute cull off for the reflected view (#517)."""
    return re.fullmatch(r"!\s*(?:mirror|\(\s*mirror\s*\))", t) is not None


def mirror_nocull_term(t):
    """`!(mirrortexturenum >= 0 && r_mirroralpha.value != 1.0 && !gl_cull.integer)`,
    its three terms in any order, either side of each comparison: off on a
    mirror map at gl_cull 0, where the compute filter's back faces cover the
    reflection (#517)."""
    m = re.fullmatch(r"!\s*(\(.*\))", t, re.S)
    if not m:
        return False
    inner = and_terms(m.group(1))
    if len(inner) != 3:
        return False
    one = r"1(?:\.0*)?f?"
    pats = (r"mirrortexturenum\s*>=\s*0|0\s*<=\s*mirrortexturenum",
            r"r_mirroralpha\s*\.\s*value\s*!=\s*%s|%s\s*!=\s*r_mirroralpha\s*\.\s*value" % (one, one),
            r"!\s*gl_cull\s*\.\s*integer")
    return sorted(i for t2 in inner for i, rx in enumerate(pats) if re.fullmatch(rx, t2.strip())) == [0, 1, 2]


MIRROR_VIEW = (("r_refdef.vieworg", r"r_refdef\s*\.\s*vieworg"), ("r_refdef.viewangles", r"r_refdef\s*\.\s*viewangles"),
               ("r_origin", r"r_origin"), ("vpn", r"vpn"), ("vright", r"vright"), ("vup", r"vup"))


def check_mirror_body(rm, b):
    """R_Mirror's order: the view saved, reflected, drawn, put back after the
    last reflected draw, then the mirror's own surfaces at r_mirroralpha."""
    reflect = re.search(r"\bVectorMA\s*\(\s*r_refdef\s*\.\s*vieworg\s*,", b)
    scene = [m.end() for m in re.finditer(r"\bR_RenderScene\s*\(\s*\)\s*;", b)]
    loops = list(re.finditer(r"\bR_RenderBrushPoly\s*\(\s*&\s*r_worldentity\s*,\s*s\s*,\s*true\s*\)\s*;", b))
    loop = loops[0] if len(loops) == 1 else None
    # The reflected particles, translucent entities and water: the view must
    # stay reflected until the last of them.
    refl = [m.end() for m in re.finditer(r"\b(?:R_DrawParticles|R_DrawTransEntitiesOnList|R_DrawWaterSurfaces)"
                                         r"\s*\([^;]*\)\s*;", b)]
    ok = reflect is not None and len(scene) == 1 and loop is not None and bool(refl) and \
        all(scene[0] <= e <= loop.start() for e in refl)
    last = max(refl) if refl else 0
    missing = []
    if ok:
        pairs = [(n, r"\bVectorCopy\s*\(\s*%s\s*,\s*(\w+)\s*\)\s*;" % rx,
                  r"\bVectorCopy\s*\(\s*{0}\s*,\s*%s\s*\)\s*;" % rx) for n, rx in MIRROR_VIEW]
        pairs += [("r_viewleaf", r"\b(\w+)\s*=\s*r_viewleaf\s*;", r"\br_viewleaf\s*=\s*{0}\s*;"),
                  ("cl.cshifts[CSHIFT_CONTENTS]", r"\b(\w+)\s*=\s*cl\s*\.\s*cshifts\s*\[\s*CSHIFT_CONTENTS\s*\]\s*;",
                   r"\bcl\s*\.\s*cshifts\s*\[\s*CSHIFT_CONTENTS\s*\]\s*=\s*{0}\s*;"),
                  ("v_blend", r"\b(?:memcpy\s*\(\s*(\w+)\s*,\s*v_blend\s*,[^;]*|Vector4Copy\s*\(\s*v_blend\s*,\s*(\w+)\s*)\)\s*;",
                   r"\b(?:memcpy\s*\(\s*v_blend\s*,\s*{0}\s*,[^;]*|Vector4Copy\s*\(\s*{0}\s*,\s*v_blend\s*)\)\s*;")]
        for n, save_rx, back_rx in pairs:
            sv = re.search(save_rx, b)
            name = sv and next(g for g in sv.groups() if g)
            back = re.search(back_rx.replace("{0}", re.escape(name)), b) if sv else None
            if not (sv and back and sv.end() <= reflect.start() and last <= back.start()
                    and back.end() <= loop.start()):
                missing.append(n)
    if not ok or missing:
        fail("%s: R_Mirror must copy the view aside before reflecting it -- r_refdef.vieworg and .viewangles, and "
             "what R_SetupFrame derives from them: r_origin, vpn, vright, vup, r_viewleaf, the contents colour "
             "shift and v_blend -- and copy each back after the last reflected draw (particles, translucent "
             "entities, water), ahead of the mirror's own surfaces%s.  While paused V_RenderView does not "
             "recompute r_refdef, and every other frame rendered the reflection full screen; the rest feed the "
             "listener, the motion blur, the water warp, R_PolyBlend and the next R_MarkLeaves (#340 P3d)"
             % (rm, " (wrong: %s)" % ", ".join(missing) if missing else ""))
    blend = [m.end() for m in re.finditer(r"\bR_SetBlend\s*\(\s*true\s*\)\s*;", b)]
    good = loop is not None and bool(blend) and blend[-1] <= loop.start()
    if good:
        # Between turning blending on and the loop, exactly these, once each,
        # and nothing else that sets blend, colour or the alpha override.
        seg = b[blend[-1]:loop.start()]
        want = (r"\bR_SetBlendFunc\s*\(\s*GL_SRC_ALPHA\s*,\s*GL_ONE_MINUS_SRC_ALPHA\s*\)\s*;",
                r"\bGL_ImmColor4f\s*\(\s*1(?:\.0*)?f?\s*,\s*1(?:\.0*)?f?\s*,\s*1(?:\.0*)?f?\s*,\s*"
                r"r_mirroralpha\s*\.\s*value\s*\)\s*;",
                r"\bGL_SetForceOpaqueAlpha\s*\(\s*0(?:\.0*)?f?\s*\)\s*;")
        good = all(len(re.findall(rx, seg)) == 1 for rx in want) and \
            len(re.findall(r"\b(?:R_SetBlend|R_SetBlendFunc|GL_ImmColor4f|GL_SetForceOpaqueAlpha)\s*\(", seg)) == 3
        # The colour put back after the loop, the next colour set.
        tail = b[loop.end():]
        reset = re.search(r"\bGL_ImmColor4f\s*\(\s*1(?:\.0*)?f?\s*,\s*1(?:\.0*)?f?\s*,\s*1(?:\.0*)?f?\s*,\s*"
                          r"1(?:\.0*)?f?\s*\)\s*;", tail)
        good = good and reset is not None and not re.search(r"\bGL_ImmColor4f\s*\(", tail[:reset.start()])
    if not good:
        fail("%s: R_Mirror must turn blending on and then set, once each and nothing else between them and "
             "the loop, R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA), GL_ImmColor4f (1, 1, 1, "
             "r_mirroralpha.value) and GL_SetForceOpaqueAlpha (0.0f), draw the mirror's surfaces with "
             "R_RenderBrushPoly (&r_worldentity, s, true), and put the colour back to (1, 1, 1, 1) after -- the "
             "alpha the modernization dropped, without which the mirror's texture covers the reflection whole; "
             "the override reset holds it there whatever the reflection drew last (#340 P3d)" % rm)


MIRROR_FUNCS = (("engine/hexen2/gl_rmain.c", "R_Mirror"), ("engine/hexen2/gl_rmain.c", "R_Clear"),
                ("engine/hexen2/gl_rmain.c", "R_SetupGL"), ("engine/hexen2/gl_rsurf.c", "R_MirrorChain"),
                ("engine/hexen2/gl_rsurf.c", "R_RenderBrushPoly"))


def check_mirror(root):
    """#340 P3d: the mirror draws the same on both backends -- the path
    names no backend, the depth range and cull face it switches reach
    SDL_GPU, and the GL fixes the sweep needed stay in."""
    for rel, name in MIRROR_FUNCS:
        if not (root / rel).is_file():
            fail("%s: missing -- the #340 P3d mirror pin has nothing to read" % rel)
            continue
        code = strip_c_comments((root / rel).read_text(errors="replace"))
        spans = pp_backend_spans(code, BACKEND_C)
        found = [(b, e) for n, b, e in functions(code) if n == name]
        if len(found) != 1:
            fail("%s: %d definitions of %s, the #340 P3d mirror pin reads exactly one" % (rel, len(found), name))
            continue
        b, e = found[0]
        if BACKEND_C.search(code[b:e]) or any(s0 <= b < s1 for s0, s1 in spans):
            fail("%s: %s names the backend or is compiled under a backend conditional -- the mirror "
                 "(the reflected view, the depth-range split, the cull flip, the blend over it) draws the "
                 "same under -gpu as on GL, and tools/sweep-mirror-gpu.steps holds it there (#340 P3d)"
                 % (rel, name))

    rm = "engine/hexen2/gl_rmain.c"
    b = body_named(root, rm, "R_Mirror")
    if b is not None:
        check_mirror_body(rm, b)
    rs = "engine/hexen2/gl_rsurf.c"
    b = body_named(root, rs, "R_RenderBrushPoly")
    if b is not None:
        # The colour, under `if (!override)`, bare or braced.
        col = r"GL_ImmColor4f\s*\(\s*intensity\s*,\s*intensity\s*,\s*intensity\s*,\s*alpha_val\s*\)\s*;"
        guarded = list(re.finditer(r"\bif\s*\(\s*!\s*override\s*\)\s*(?:\{\s*%s\s*\}|%s)" % (col, col), b))
        # After the guard, a mirror surface (a plain wall: not sky, not turb)
        # must meet no other colour; the turb branch, which sets its own, is
        # the one block a mirror never enters.
        rest = b[guarded[0].end():] if len(guarded) == 1 else ""
        for m in list(re.finditer(r"\bif\s*\(\s*fa->flags\s*&\s*SURF_DRAWTURB\s*\)\s*\{", rest))[::-1]:
            depth, i = 0, m.end() - 1
            while i < len(rest):
                depth += {"{": 1, "}": -1}.get(rest[i], 0)
                if depth == 0:
                    break
                i += 1
            rest = rest[:m.start()] + rest[i + 1:]
        if len(guarded) != 1 or "EmitBothSkyLayers" not in rest or re.search(r"\bGL_ImmColor4f\s*\(", rest):
            fail("%s: R_RenderBrushPoly's colour (`GL_ImmColor4f (intensity, intensity, intensity, "
                 "alpha_val)`) must be set under `if (!override)` once, ahead of the sky, with no other colour "
                 "after it outside the turb branch -- override is R_Mirror keeping r_mirroralpha (#340 P3d)" % rs)
    b = body_named(root, rs, "R_DrawWorld")
    if b is not None:
        m = re.search(r"\bgpu_cull_active\s*=\s*([^;]*);", b)
        terms = and_terms(m.group(1)) if m else []
        named = [t for t in terms if re.search(r"\bmirrortexturenum\b|\br_mirroralpha\b", t)]
        if not m or not any(mirror_cull_term(t) for t in terms) or len(named) != 1 or \
                not mirror_nocull_term(named[0]):
            fail("%s: R_DrawWorld's GL compute cull must be off for the reflected view (`&& !mirror`) -- the "
                 "reflected MVP would be the one R_DrawWorldCulled keeps for the next frame's Hi-Z -- and on a "
                 "mirror map only at gl_cull 0 (`&& !(mirrortexturenum >= 0 && r_mirroralpha.value != 1.0 && "
                 "!gl_cull.integer)`), where its back faces cover the reflection; not for every frame of a "
                 "mirror map, as before #517 (#340 P3d, #517)" % rs)
    # The compute filter leaves the mirror's surfaces to the chain pass, and
    # it can only tell which they are if R_NewMap has found the texture first.
    wc = "engine/h2shared/gl_worldcull.c"
    b = body_named(root, wc, "R_BuildWorldCull")
    if b is not None and not re.search(
            r"\bif\s*\(\s*mirrortexturenum\s*>=\s*0\s*&&[^;{]*"
            r"surf\s*->\s*texinfo\s*->\s*texture\s*==\s*m\s*->\s*textures\s*\[\s*mirrortexturenum\s*\]\s*\)\s*"
            r"gpu_surfs\s*\[\s*i\s*\]\s*\.\s*flags\s*\|=\s*SURF_DRAWTILED\s*;", b):
        fail("%s: R_BuildWorldCull must mark the mirror's surfaces SURF_DRAWTILED (skipped by cull_mark_comp) "
             "-- a cull draw of them is the mirror opaque over the reflection, which -gpu (no compute) never "
             "does, so GL and -gpu part on every mirror frame (#340 P3d, #517)" % wc)
    nm = body_named(root, "engine/hexen2/gl_rmisc.c", "R_NewMap")
    if nm is not None:
        found = re.search(r"\bmirrortexturenum\s*=\s*i\s*;", nm)
        build = re.search(r"\bR_BuildWorldCull\s*\(\s*\)\s*;", nm)
        resets = [r.start() for r in re.finditer(r"\bmirrortexturenum\s*=\s*-\s*1\s*;", nm)]
        if not found or not build or found.start() > build.start() or len(resets) != 1 or \
                resets[0] > found.start():
            fail("engine/hexen2/gl_rmisc.c: R_NewMap must find mirrortexturenum ahead of R_BuildWorldCull, "
                 "which reads it to leave the mirror's surfaces out of the compute cull (#517)")
    # override = true is R_Mirror's alone: any other caller would draw with
    # whatever colour was left over.
    for p in sorted((root / "engine").rglob("*.c")):
        if "rust" in p.parts:
            continue
        code = strip_c_comments(p.read_text(errors="replace"))
        for m in re.finditer(r"\bR_RenderBrushPoly\s*\(([^;]*)\)\s*;", code):
            last = m.group(1).rsplit(",", 1)[-1].strip()
            # A prototype names the parameter; false, FALSE and 0 all leave the colour to it.
            if last not in ("false", "FALSE", "0") and not re.search(r"\bqboolean\b", m.group(1)) and \
               not (p.name == "gl_rmain.c" and any(n == "R_Mirror" and b0 <= m.start() < e0
                                                    for n, b0, e0 in functions(code))):
                fail("%s:%d: R_RenderBrushPoly (%s) passes override outside R_Mirror -- override keeps the "
                     "caller's colour, which only R_Mirror sets (#340 P3d)"
                     % (p.relative_to(root), code.count("\n", 0, m.start()) + 1, m.group(1).strip()))

    # The mirror is where the player's own model is first seen: its skin is a
    # texture made at init and filled after a map has grown the name table.
    for rel, fn, var, tail in (("engine/h2shared/rg_resource.c", "RGT_QueueUpload", "t", "uploads"),
                               ("engine/h2shared/rg_buffer.c", "RGB_Queue", "b", "uploads")):
        b = body_named(root, rel, fn)
        if b is None:
            continue
        rederive = re.search(r"\bif\s*\(\s*!\s*%s->%s\s*\)\s*%s->%s_tail\s*=\s*&\s*%s->%s\s*;"
                             % (var, tail, var, tail, var, tail), b)
        append = re.search(r"\*\s*%s->%s_tail\s*=\s*u\s*;" % (var, tail), b)
        if not rederive or not append or rederive.end() > append.start():
            fail("%s: %s must re-derive an empty list's tail (`if (!%s->%s) %s->%s_tail = &%s->%s;`) before "
                 "appending -- the tail of an empty list points into the name table, which growing it "
                 "moves, and the upload was written into the freed array and lost (#340 P3d)"
                 % (rel, fn, var, tail, var, tail, var, tail))

    # What the mirror switches mid-frame, and how it reaches SDL_GPU.
    rf = "engine/h2shared/rg_frame.c"
    b = body_named(root, rf, "RGF_CommitDraw")
    if b is not None and not (re.search(r"\bd->vp\.min_depth\s*=\s*\(float\)\s*ps->depth_near\s*;", b) and
                              re.search(r"\bd->vp\.max_depth\s*=\s*\(float\)\s*ps->depth_far\s*;", b)):
        fail("%s: RGF_CommitDraw must give each draw's viewport the shadow's depth range, "
             "`d->vp.min_depth = (float) ps->depth_near;` and `d->vp.max_depth = (float) ps->depth_far;` -- "
             "the mirror draws the reflection into one half of it and the view into the other (#340 P3d)" % rf)
    rp = "engine/h2shared/rg_pipeline.c"
    if (root / rp).is_file():
        pipe = strip_c_comments((root / rp).read_text(errors="replace"))
        if not re.search(r"\bif\s*\(\s*s->cull\s*\)\s*\{\s*if\s*\(\s*s->cull_face\s*==\s*GL_FRONT_AND_BACK\s*\)\s*"
                         r"return\s+false\s*;\s*k->cull_face\s*=\s*\(\s*s->cull_face\s*==\s*GL_FRONT\s*\)\s*\?\s*"
                         r"GL_FRONT\s*:\s*GL_BACK\s*;\s*\}", pipe) or \
           not re.search(r"\bcull_mode\s*=\s*\(\s*k->cull_face\s*==\s*GL_FRONT\s*\)\s*\?\s*SDL_GPU_CULLMODE_FRONT\s*:"
                         r"\s*\(\s*k->cull_face\s*==\s*GL_BACK\s*\)\s*\?\s*SDL_GPU_CULLMODE_BACK\s*:\s*"
                         r"SDL_GPU_CULLMODE_NONE\s*;", pipe):
            fail("%s: the pipeline key must take the shadow's cull face only while culling is on (GL_FRONT "
                 "or GL_BACK, GL_FRONT_AND_BACK refused) and map GL_FRONT / GL_BACK / none to "
                 "SDL_GPU_CULLMODE_FRONT / BACK / NONE -- the mirror's reflected view culls GL_BACK, its "
                 "projection flipped (#340 P3d)" % rp)
    else:
        fail("%s: missing -- the #340 P3d mirror pin has nothing to read" % rp)


# gl_postprocess.c functions that stay raw GL, and why.  Empty since P5a-1:
# the GPU palette-LUT builder and its free go through gl_compute.h
# (check_compute).
PP_RAW_FUNCS = {}
# (function, GL entry point) -> (calls, why) that stay raw in the rest.
PP_RAW_OK = {
    ("GL_PostProcess_Shutdown", "glDeleteProgram"):
        (4, "programs at shutdown, restart-only under -gpu (P4 decision 9); r_dof's is desktop GL only (#181)"),
    ("GL_PostProcess_Shutdown", "glDeleteBuffers"):
        (5, "each under `if (*_ubo)`: -gpu creates none of the five (dof_ubo: desktop GL only, #181)"),
}
# The GL entry point each gl_fbo.c seam is the bare call to.
FBO_SEAMS = ("GenFramebuffers", "DeleteFramebuffers", "BindFramebuffer", "FramebufferTexture2D",
             "FramebufferRenderbuffer", "CheckFramebufferStatus", "DrawBuffers",
             "GenRenderbuffers", "DeleteRenderbuffers", "BindRenderbuffer",
             "RenderbufferStorage", "BlitFramebuffer")


# The gl_fbo.c seams P6a adds: (the -gpu arm's answer, its note).  Until
# P6b-d builds them each counts itself and does nothing.  Empty since P6d:
# multisampled storage is rg_target.c's (P6D_SEAMS).
P6A_FBO_SEAMS = {}
# The P6a seams whose -gpu arm P6b made real: (file, function, the -gpu arm
# exactly, the GL arm exactly; whitespace dropped).  The GL arms are P6a's,
# unchanged.
P6B_SEAMS = (
    ("engine/h2shared/gl_fbo.c", "R_FramebufferTextureLayer",
     "if(R_GPU()){RG_FramebufferTextureLayer(target,attachment,texture,level,layer);return;}",
     "{glFramebufferTextureLayer_fp(target,attachment,texture,level,layer);}"),
    ("engine/h2shared/gl_fbo.c", "R_ClearBufferfv",
     "if(R_GPU()){RG_ClearBuffer(buffer,drawbuffer,value);return;}",
     "{glClearBufferfv_fp(buffer,drawbuffer,value);}"),
    ("engine/h2shared/gl_vbo.c", "R_MultiDrawElements",
     "if(R_GPU()){RG_MultiDrawIndexed(mode,counts,type,offsets,drawcount);return;}",
     "{glMultiDrawElements_fp(mode,counts,type,offsets,drawcount);}"),
    ("engine/h2shared/gl_pipeline.c", "R_GetScissor",
     "if(R_GPU()){returnRG_GetScissor(box);}",
     "{if(!glIsEnabled_fp(GL_SCISSOR_TEST))returnfalse;glGetIntegerv_fp(GL_SCISSOR_BOX,box);returntrue;}"),
    ("engine/h2shared/gl_texcreate.c", "R_MaxCubeMapSize",
     "if(R_GPU()){returnRG_MaxTextureSize();}",
     "{GLintsize=0;glGetIntegerv_fp(GL_MAX_CUBE_MAP_TEXTURE_SIZE,&size);returnsize;}"),
)
# The P6a seam whose -gpu arm P6d made real, as P6B_SEAMS: multisampled
# storage, rg_target.c's.  The GL arm is P6a's, unchanged.
P6D_SEAMS = (
    ("engine/h2shared/gl_fbo.c", "R_RenderbufferStorageMultisample",
     "if(R_GPU()){RG_RenderbufferStorageMultisample(target,samples,internalformat,width,height);return;}",
     "{glRenderbufferStorageMultisample_fp(target,samples,internalformat,width,height);}"),
)


def check_p6a_seam(rel, code, heads, bodies, fn, glcall, ret, note, gl_body=None, gpu_extra=""):
    """A P6a seam: the GL arm exactly the bare call (or gl_body), the -gpu
    arm exactly the note, gpu_extra, then the neutral answer."""
    if fn not in bodies or fn not in heads:
        fail("%s: no %s -- the #340 P6a seam is gone" % (rel, fn))
        return
    params = [re.findall(r"[A-Za-z_]\w*", re.sub(r"\[[^\]]*\]", "", a))[-1]
              for a in heads[fn].split(",") if a.strip() and a.strip() != "void"]
    got = re.sub(r"\s+", "", gl_arm(bodies[fn]))
    want = gl_body if gl_body is not None else "{%s(%s);}" % (glcall, ",".join(params))
    if got != want:
        fail("%s: %s's GL arm must be exactly `%s`, found `%s` (whitespace dropped; #340 P6a)"
             % (rel, fn, want, got))
    arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", bodies[fn], re.S)
    arm = re.sub(r"\s+", "", arm.group(1)) if arm else ""
    want = "if(R_GPU()){RG_NoteUnhandled(\"%s\");%sreturn%s;}" % (note.replace(" ", ""), gpu_extra,
                                                                 (" " + ret).rstrip())
    want = want.replace("return ", "return")
    if re.sub(r"\s+", "", arm) != re.sub(r"\s+", "", want):
        fail("%s: %s's SDL_GPU arm must be exactly `%s` -- the call counted and a neutral answer "
             "until its sub-phase (#340 P6a); found `%s`" % (rel, fn, want, arm))


def gl_arm(body):
    """A seam body with its `#ifdef USE_SDL_GPU ... #endif` blanked."""
    return re.sub(r"#\s*ifdef\s+USE_SDL_GPU\b.*?#\s*endif", " ", body, flags=re.S)


def check_fbo_seam(root):
    rel = "engine/h2shared/gl_fbo.c"
    path = root / rel
    if not path.is_file():
        fail("%s: missing -- the #340 P4a-1 FBO seam" % rel)
        return
    code = strip_c_comments(path.read_text(errors="replace"))
    heads = {m.group(1): m.group(2) for m in
             re.finditer(r"^\w[\w \t\*]*?\b(R_\w+)\s*\(([^;{}]*)\)\s*\{", code, re.M)}
    bodies = {n: code[b:e + 1] for n, b, e in functions(code)}
    for name in FBO_SEAMS + ("FramebufferBinding",):
        fn = "R_" + name
        if fn not in bodies or fn not in heads:
            fail("%s: no %s -- gl_fbo.h's seam is gone" % (rel, fn))
            continue
        params = [re.findall(r"\w+", a)[-1] for a in heads[fn].split(",") if a.strip()]
        got = re.sub(r"\s+", "", gl_arm(bodies[fn]))
        if name == "FramebufferBinding":
            want = "{GLintfbo=0;glGetIntegerv_fp(pname,&fbo);return(GLuint)fbo;}"
        else:
            call = "gl%s_fp(%s);" % (name, ",".join(params))
            want = {"CheckFramebufferStatus": "{return%s}" % call,
                    "BlitFramebuffer": "{%sreturntrue;}" % call}.get(name, "{%s}" % call)
        if got != want:
            fail("%s: %s's GL arm must be exactly the bare call, its parameters in order: want `%s`, "
                 "found `%s` (whitespace dropped; #340 P4a-1)" % (rel, fn, want, got))
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", bodies[fn], re.S)
        arm = re.sub(r"\s+", "", arm.group(1)) if arm else ""
        call = "RG_%s(%s)" % (name, ",".join(params))
        want = ("{return%s;}" if name in ("CheckFramebufferStatus", "BlitFramebuffer",
                                          "FramebufferBinding") else "{%s;return;}") % call
        if arm != "if(R_GPU())" + want:
            fail("%s: %s's SDL_GPU arm must be exactly rg_target.c's %s, its parameters in order: want "
                 "`if(R_GPU())%s`, found `%s` (whitespace dropped; #340 P4a-2)"
                 % (rel, fn, "RG_" + name, want, arm))
    if any(re.search(r"\bRG_NoteUnhandled\b|\bRG_FboZeroNames\b", bodies.get("R_" + n, ""))
           for n in FBO_SEAMS + ("FramebufferBinding",)) or re.search(r"\bRG_FboZeroNames\b", code):
        fail("%s: P4a-1's neutral -gpu answers are back -- every arm is rg_target.c's (#340 P4a-2)" % rel)
    for name, (ret, note) in P6A_FBO_SEAMS.items():
        check_p6a_seam(rel, code, heads, bodies, "R_" + name, "gl%s_fp" % name, ret, note)
    cm = (root / "engine/CMakeLists.txt").read_text()
    if not re.search(r"\$\{COMMONDIR\}/gl_texbind\.c\s*\n\s*\$\{COMMONDIR\}/gl_fbo\.c\b", cm):
        fail("engine/CMakeLists.txt: gl_fbo.c must follow gl_texbind.c in the client's source list (#340 P4a-1)")


def check_postprocess(root):
    """#340 P4a-1: the chain names no GL entry point the seams cover."""
    check_fbo_seam(root)
    rel = "engine/h2shared/gl_postprocess.c"
    if not (root / rel).is_file():
        fail("%s: missing -- the #340 P4a-1 pins have nothing to read" % rel)
        return
    code = strip_c_comments((root / rel).read_text(errors="replace"))
    gated = {name for r, name, *_ in GPU_GATES if r == rel}
    seen = {}
    names = set()
    for name, b, e in functions(code):
        if not name:
            continue
        names.add(name)
        if name in PP_RAW_FUNCS:
            continue
        body = code[b:e + 1]
        arms = [] if name in gated else gpu_arms(body)
        for m in re.finditer(r"\b(gl[A-Z]\w*)_fp\s*\(", body):
            if arms and excluded(body, arms, m.start()):
                continue
            key = (name, m.group(1))
            if key in PP_RAW_OK:
                seen[key] = seen.get(key, 0) + 1
                if key[1] == "glDeleteBuffers" and not in_name_guard(body, m.start(), r"\w+_ubo"):
                    fail("%s: %s calls glDeleteBuffers outside an `if (*_ubo)` guard" % (rel, name))
                continue
            ln = code.count("\n", 0, b + m.start()) + 1
            fail("%s:%d: %s calls %s_fp raw -- the post-process chain goes through gl_fbo.h, "
                 "R_SetViewport, R_ProgramSamplerLoc / R_ProgramSamplerUnit and the VAO seams, or an "
                 "SDL_GPU arm excludes the call (#340 P4a-1; the OIT functions and MSAA storage P6a)"
                 % (rel, ln, name, m.group(1)))
    for f in PP_RAW_FUNCS:
        if f not in names:
            fail("%s: PP_RAW_FUNCS names %s, which is gone -- drop the entry" % (rel, f))
    for key, (n, why) in PP_RAW_OK.items():
        if seen.get(key, 0) != n:
            fail("%s: %s makes %d raw %s calls, PP_RAW_OK expects %d (%s) -- route the new one or fix "
                 "the count" % (rel, key[0], seen.get(key, 0), key[1], n, why))

    def body(name):
        return body_named(root, rel, name)

    gate = r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*%s\s*#\s*endif"
    # The sample count lives in PP_SceneSamples so gl_lodbias auto reads the
    # same number the FBO is built with (GitHub #521).
    b = body("PP_SceneSamples")
    cb = body("PP_CreateFBO")
    if b is not None and cb is not None:
        g = re.search(gate % r"samples\s*=\s*RG_SceneSamples\s*\(\s*samples\s*\)\s*;", b)
        clamp = re.search(r"samples\s*=\s*gl_max_samples\s*;", b)
        ret = re.search(r"\breturn\s+samples\s*;", b)
        take = re.search(r"\bint\s+samples\s*=\s*PP_SceneSamples\s*\(\s*\)\s*;", cb)
        msaa = re.search(r"\bif\s*\(\s*samples\s*>\s*1\b", cb)
        if not (g and clamp and ret and clamp.end() < g.start() < ret.start()):
            fail("%s: PP_SceneSamples needs `#ifdef USE_SDL_GPU / if (R_GPU ()) samples = RG_SceneSamples "
                 "(samples); / #endif` after the gl_max_samples clamp and before it returns -- the colour "
                 "and depth renderbuffers at one count the device has (#340 P4a-1, P6d)" % rel)
        elif b[:g.start()].count("{") - b[:g.start()].count("}") != 1:
            fail("%s: PP_SceneSamples's samples gate must sit at the body's own level" % rel)
        if not (take and msaa and take.start() < msaa.start()):
            fail("%s: PP_CreateFBO must take `int samples = PP_SceneSamples ();` before the MSAA "
                 "branch (#340 P4a-1, GitHub #521)" % rel)
        elif re.search(r"\bvid_config_fsaa\b", cb):
            fail("%s: PP_CreateFBO reads vid_config_fsaa itself; go through PP_SceneSamples" % rel)
    b = body("GL_PostProcess_BeginFrame")
    if b is not None:
        m = re.search(r"\bif\s*\(\s*pp_fbo_failed\s*\)\s*\{", b)
        blk = b[m.end() - 1:stmt_end(b, m.end() - 1)] if m else ""
        on = re.search(r"\bpp_active\s*=\s*true\b", blk)
        # an `if (R_GPU ())` whose body always returns, under #ifdef USE_SDL_GPU,
        # at the block's own level, ahead of the copyback turning the chain on
        g = [(st, tb, te) for st, neg, (tb, te), els in gpu_arms(blk)
             if not neg and returns_always(blk, tb, te)
             and re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*$", blk[:st].rstrip())
             and blk[:st].count("{") - blk[:st].count("}") == 1]
        if not (m and g and on and g[0][2] <= on.start()):
            fail("%s: GL_PostProcess_BeginFrame's `if (pp_fbo_failed)` block needs `#ifdef "
                 "USE_SDL_GPU / if (R_GPU ()) { ... return; } / #endif` at its own level before "
                 "`pp_active = true` -- the copyback reads the framebuffer, which -gpu does not do "
                 "(#340 P4a-1)" % rel)
    b = body("GL_SoftDepth_Capture")
    if b is not None and (not re.search(r"\bsoft_depth_valid\s*=\s*R_BlitFramebuffer\s*\(", b)
                          or re.search(r"\bsoft_depth_valid\s*=\s*true\b", b)):
        fail("%s: GL_SoftDepth_Capture must set soft_depth_valid from R_BlitFramebuffer's result and "
             "nowhere to true -- a blit the -gpu arm declines must not leave sprites sampling a "
             "snapshot nothing wrote (#340 P4a-1, P4b)" % rel)
    decl = re.search(r"\bstatic\s+float\s+pp_vert_mvp\s*\[\s*16\s*\]\s*;", code)
    if not decl:
        fail("%s: pp_vert_mvp is not `static float pp_vert_mvp[16];` -- PpVert's mirror is 64 bytes"
             % rel)
    b = body("PP_InitShader")
    if b is not None:
        reg = [(m.start(), m.group(1), re.sub(r"\s+", "", m.group(2)), re.sub(r"\s+", "", m.group(3)))
               for m in re.finditer(r"\bRG_UniformBlockRegister\s*\(\s*\"(\w+)\"\s*,\s*([^,]+),\s*"
                                    r"sizeof\s*\(([^)]*)\)\s*\)", b)]
        want = {("PpVert", "pp_vert_mvp", "pp_vert_mvp"), ("PpParams", "&pp_params", "pp_params"),
                ("BloomParams", "&bloom_params", "bloom_params")}
        arms = gpu_arms(b)
        inarm = all(any(not neg and tb <= pos < te for _, neg, (tb, te), _ in arms)
                    for pos, *_ in reg)
        if {r[1:] for r in reg} != want or len(reg) != 3 or not inarm:
            fail("%s: PP_InitShader must register exactly RG_UniformBlockRegister (\"PpVert\", "
                 "pp_vert_mvp, sizeof(pp_vert_mvp)), (\"PpParams\", &pp_params, sizeof(pp_params)) "
                 "(#340 P4a-1) and (\"BloomParams\", &bloom_params, sizeof(bloom_params)) (P4e), each "
                 "inside an `if (R_GPU ())` arm" % rel)
    b = body("PP_PushParams")
    if b is not None:
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*\{\s*"
                        r"RG_UniformBlockFlushed\s*\(\s*\"PpVert\"\s*\)\s*;\s*"
                        r"RG_UniformBlockFlushed\s*\(\s*\"PpParams\"\s*\)\s*;\s*return\s*;\s*\}\s*#\s*endif", b)
        mvp = re.search(r"\bGL_GetMVP\s*\(\s*pp_vert_mvp\s*\)", b)
        if not (arm and mvp and mvp.end() <= arm.start()):
            fail("%s: PP_PushParams needs GL_GetMVP (pp_vert_mvp) and then `#ifdef USE_SDL_GPU / if "
                 "(R_GPU ()) { RG_UniformBlockFlushed (\"PpVert\"); RG_UniformBlockFlushed "
                 "(\"PpParams\"); return; } / #endif` -- a flush before the MVP is written pushes last "
                 "draw's matrix (#340 P4a-1)" % rel)
    b = body("PP_BindUniformBlock")
    if b is not None and not gpu_return_before(b, r"\bgl\w+_fp\s*\("):
        fail("%s: PP_BindUniformBlock must return under R_GPU () before any GL call: the program's "
             "reflection fixes the slots, and the null glGetUniformBlockIndex answers 0, so its size "
             "query warned at every -gpu boot (#340 P4a-1)" % rel)
    # RG_MAX_BLOCKS: what is registered, BloomParams (P4e) among it.
    fr = (root / "engine/h2shared/rg_frame.c").read_text(errors="replace")
    mx = re.search(r"#\s*define\s+RG_MAX_BLOCKS\s+(\d+)", fr)
    blocks = set()
    for pth in sorted((root / "engine").rglob("*.c")):
        if "rust" in pth.parts or pth.name.startswith("rg_"):
            continue
        for m in re.finditer(r"\bRG_UniformBlockRegister\s*\(\s*([^,]+?)\s*,",
                             strip_c_comments(pth.read_text(errors="replace"))):
            blocks.add(m.group(1))
    if not mx:
        fail("rg_frame.c: no #define RG_MAX_BLOCKS")
    elif len(blocks) < 10 or not {'"BloomParams"', '"ShadowPass"', '"OitParams"'} <= blocks \
            or len(blocks) > int(mx.group(1)) or int(mx.group(1)) < 24:
        fail("RG_MAX_BLOCKS is %s and %d distinct blocks are registered (%s): every one needs a slot, "
             "BloomParams (#340 P4e), ShadowPass and OitParams (P6a) among them, the cap at least the 24 "
             "P6 needs (Q7), and fewer than 10 means the scan is broken (#340 P4a-1)"
             % (mx.group(1), len(blocks), ", ".join(sorted(blocks))))


# gl_shadow.c's raw GL that -gpu can still reach, and why: (entry point)
# -> (calls, why).  Graphics programs are restart-only under -gpu (P4
# decision 9) and RG_ProgramDelete releases compute pipelines alone, so the
# deletes stay raw, each under `if (sh_*prog)`.
SHADOW_RAW_OK = {
    "glDeleteProgram": (6, "SH_Fail's and R_Shadow_Shutdown's program deletes, each under "
                           "`if (sh_*prog)`: graphics programs are restart-only under -gpu, so "
                           "these reach the null table's no-op, at shutdown or after a failed build"),
}


def check_p6a(root):
    """#340 P6a: the shadow, OIT and MSAA GL calls through seams."""
    vbo, pipe, tc = ("engine/h2shared/gl_vbo.c", "engine/h2shared/gl_pipeline.c",
                     "engine/h2shared/gl_texcreate.c")
    sh, pp = "engine/h2shared/gl_shadow.c", "engine/h2shared/gl_postprocess.c"
    for rel in (vbo, pipe, tc, sh, pp):
        if not (root / rel).is_file():
            fail("%s: missing -- the #340 P6a pins have nothing to read" % rel)
            return
    head_rx = r"^\w[\w \t\*]*?\b(R_\w+)\s*\(([^;{}]*)\)\s*\{"
    for rel, fn, glcall, ret, note, gl_body, extra, gles in (
            (vbo, "R_MultiDrawElements", "glMultiDrawElements_fp", "", "R_MultiDrawElements (P6b)",
             None, "", True),
            (pipe, "R_GetScissor", None, "false", "R_GetScissor (P6b)",
             "{if(!glIsEnabled_fp(GL_SCISSOR_TEST))returnfalse;glGetIntegerv_fp(GL_SCISSOR_BOX,box);"
             "returntrue;}", "box[0]=box[1]=box[2]=box[3]=0;", False),
            (tc, "R_MaxCubeMapSize", None, "0", "R_MaxCubeMapSize (P6b)",
             "{GLintsize=0;glGetIntegerv_fp(GL_MAX_CUBE_MAP_TEXTURE_SIZE,&size);returnsize;}", "", True)):
        code = strip_c_comments((root / rel).read_text(errors="replace"))
        heads = {m.group(1): m.group(2) for m in re.finditer(head_rx, code, re.M)}
        bodies = {n: code[b:e + 1] for n, b, e in functions(code)}
        # the arms themselves are P6b's now: check_p6b, P6B_SEAMS
        m = re.search(r"\b%s\s*\(" % fn, code)
        if gles and m:
            stack = []
            for f in re.finditer(r"^\s*#\s*(if|ifdef|ifndef|else|elif|endif)\b([^\n]*)", code[:m.start()], re.M):
                kw, rest = f.group(1), f.group(2).strip()
                if kw in ("if", "ifdef", "ifndef"):
                    stack.append(kw == "ifndef" and rest == "USE_GLES")
                elif kw in ("else", "elif") and stack:
                    stack[-1] = False
                elif kw == "endif" and stack:
                    stack.pop()
            if not any(stack):
                fail("%s: %s must sit under #ifndef USE_GLES -- its only caller is the desktop shadow "
                     "maps, and the ES tier has no %s (#340 P6a)" % (rel, fn, glcall or "such query"))

    # gl_shadow.c: nothing raw -gpu can reach
    raw = strip_c_comments((root / sh).read_text(errors="replace"))
    if not re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*#\s*include\s+\"rg_device\.h\"[^\n]*\n\s*"
                     r"#\s*define\s+SH_GPU\s*\(\s*\)\s+R_GPU\s*\(\s*\)\s*\n\s*#\s*else\s*\n\s*"
                     r"#\s*define\s+SH_GPU\s*\(\s*\)\s+false\s*\n\s*#\s*endif", raw):
        fail("%s: SH_GPU () must be `R_GPU ()` under USE_SDL_GPU and `false` otherwise -- the raw-GL "
             "rule below reads it as R_GPU () (#340 P6a)" % sh)
    code = re.sub(r"\bSH_GPU\s*\(\s*\)", "R_GPU ()", raw)
    seen = {}
    for name, b, e in functions(code):
        body = code[b:e + 1]
        arms = gpu_arms(body)
        for m in re.finditer(r"\b(gl[A-Z]\w*)_fp\s*\(", body):
            if excluded(body, arms, m.start()):
                continue
            if m.group(1) in SHADOW_RAW_OK and in_name_guard(body, m.start(), r"sh_\w*prog"):
                seen[m.group(1)] = seen.get(m.group(1), 0) + 1
                continue
            ln = code.count("\n", 0, b + m.start()) + 1
            fail("%s:%d: %s calls %s_fp where -gpu reaches it -- route it through gl_fbo.h, gl_vbo.h, "
                 "gl_buffer.c's seams, R_SetViewport / R_GetViewport / R_GetScissor or R_MaxCubeMapSize, "
                 "or put it in a GL arm (#340 P6a)" % (sh, ln, name, m.group(1)))
    for key, (n, why) in SHADOW_RAW_OK.items():
        if seen.get(key, 0) != n:
            fail("%s: %d raw %s calls under `if (sh_*prog)`, SHADOW_RAW_OK expects %d (%s)"
                 % (sh, seen.get(key, 0), key, n, why))

    def body(rel, name):
        return body_named(root, rel, name)

    # ShadowPass, the mirror
    if not re.search(r"#\s*ifdef\s+USE_SDL_GPU\b[^#]*?\bstatic\s+r_shadowpass_t\s+sh_pass_mirror\s*;[^#]*#\s*endif",
                     raw):
        fail("%s: ShadowPass's mirror must be `static r_shadowpass_t sh_pass_mirror;` under USE_SDL_GPU "
             "(#340 P6a)" % sh)
    bp = body(sh, "SH_BuildPrograms")
    if bp is not None:
        reg = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*"
                        r"RG_UniformBlockRegister\s*\(\s*\"ShadowPass\"\s*,\s*&sh_pass_mirror\s*,\s*"
                        r"sizeof\s*\(\s*sh_pass_mirror\s*\)\s*\)\s*;\s*else\s*#\s*endif\s*\{\s*"
                        r"blk\s*=\s*glGetUniformBlockIndex_fp\s*\(\s*sh_prog\s*,\s*\"ShadowPass\"\s*\)", bp)
        link = re.search(r"\bsh_dbgprog\s*=\s*SH_LinkProgram\s*\(", bp)
        if not (reg and link and link.end() < reg.start()):
            fail("%s: SH_BuildPrograms must register ShadowPass (`RG_UniformBlockRegister (\"ShadowPass\", "
                 "&sh_pass_mirror, sizeof(sh_pass_mirror))`) in an `if (R_GPU ())` arm whose else is "
                 "the GL block lookup, after the programs link (#340 P6a)" % sh)
    if len(re.findall(r"\bRG_UniformBlock(?:Register|Flushed)\s*\(\s*\"ShadowPass\"", raw)) != 2:
        fail("%s: ShadowPass must be registered once and flushed once, in SH_Pass (#340 P6a)" % sh)
    sp = body(sh, "SH_Pass")
    if sp is not None:
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*\{\s*"
                        r"sh_pass_mirror\s*=\s*\*\s*pass\s*;\s*RG_UniformBlockFlushed\s*\(\s*\"ShadowPass\"\s*\)"
                        r"\s*;\s*return\s*;\s*\}\s*#\s*endif\s*GL_Upload\s*\(\s*GL_UNIFORM_BUFFER\s*,\s*pass\s*,"
                        r"\s*sizeof\s*\(\s*\*\s*pass\s*\)\s*,\s*&buf\s*,\s*&ofs\s*\)\s*;\s*"
                        r"GL_BindBufferRange\s*\(\s*GL_UNIFORM_BUFFER\s*,\s*UBO_BINDING_SHADOW_PASS\s*,\s*buf\s*,"
                        r"\s*ofs\s*,\s*sizeof\s*\(\s*\*\s*pass\s*\)\s*\)\s*;\s*\}?$", sp.strip())
        if not arm:
            fail("%s: SH_Pass must be `#ifdef USE_SDL_GPU / if (R_GPU ()) { sh_pass_mirror = *pass; "
                 "RG_UniformBlockFlushed (\"ShadowPass\"); return; } / #endif` and then GL's GL_Upload "
                 "and GL_BindBufferRange of the same bytes, nothing else (#340 P6a)" % sh)

    # OitParams, the mirror
    pcode = strip_c_comments((root / pp).read_text(errors="replace"))
    if not re.search(r"^static\s+oit_params_t\s+oit_params\s*;", pcode, re.M):
        fail("%s: OitParams' mirror must be the file-scope `static oit_params_t oit_params;` (#340 P6a)" % pp)
    ib = body(pp, "OIT_InitShader")
    if ib is not None:
        reg = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*"
                        r"RG_UniformBlockRegister\s*\(\s*\"OitParams\"\s*,\s*&oit_params\s*,\s*"
                        r"sizeof\s*\(\s*oit_params\s*\)\s*\)\s*;\s*else\s*#\s*endif\s*if\s*\(\s*!\s*oit_ubo\s*\)",
                        ib)
        if not reg:
            fail("%s: OIT_InitShader must register OitParams (`RG_UniformBlockRegister (\"OitParams\", "
                 "&oit_params, sizeof(oit_params))`) in an `if (R_GPU ())` arm whose else creates oit_ubo "
                 "(#340 P6a)" % pp)
    eb = body(pp, "OIT_EndTranslucency")
    if eb is not None:
        fill = re.search(r"\boit_params\.p\[0\]\s*=\s*mboit\s*\?\s*1\s*:\s*0\s*;\s*"
                         r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*"
                         r"RG_UniformBlockFlushed\s*\(\s*\"OitParams\"\s*\)\s*;\s*else\s*#\s*endif\s*\{\s*"
                         r"GL_BindBuffer\s*\(\s*GL_UNIFORM_BUFFER\s*,\s*oit_ubo\s*\)\s*;\s*"
                         r"R_BufferSubData\s*\(\s*GL_UNIFORM_BUFFER\s*,\s*0\s*,\s*sizeof\s*\(\s*oit_params\s*\)\s*,"
                         r"\s*&oit_params\s*\)\s*;", eb)
        draw = re.search(r"\bR_DrawArrays\s*\(\s*GL_TRIANGLES\s*,\s*0\s*,\s*3\s*\)", eb)
        if not (fill and draw and fill.end() < draw.start()):
            fail("%s: OIT_EndTranslucency must set oit_params.p[0] from mboit, then flush OitParams (-gpu) "
                 "or upload oit_params into oit_ubo (GL), before the resolve's R_DrawArrays (#340 P6a)" % pp)
    # The re-routed call sites keep GL's arguments (review, P6a): what the
    # seams are called with, spelled out, so "GL unchanged" is a test and
    # not a reading.
    for rel, fn, want in (
            (sh, "SH_DrawMap", ("R_BindFramebuffer (GL_FRAMEBUFFER, sh_fbos[slot * 6 + f]);",
                                "R_ClearBufferfv (GL_DEPTH, 0, &one);",
                                "R_MultiDrawElements (GL_TRIANGLES, &sh_counts[d->wfirst[f]], GL_UNSIGNED_INT, "
                                "&sh_offsets[d->wfirst[f]], d->wcount[f]);",
                                "R_MultiDrawElements (GL_TRIANGLES, &sh_ecounts[sh_ents[i].first], GL_UNSIGNED_INT, "
                                "&sh_eoffsets[sh_ents[i].first], sh_ents[i].runs);")),
            (sh, "SH_EnsureTexture", ("maxsize = R_MaxCubeMapSize ();",
                                      "prevfbo = R_FramebufferBinding (GL_FRAMEBUFFER_BINDING);",
                                      "R_GenFramebuffers (maps * 6, sh_fbos);",
                                      "status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);",
                                      "R_BindFramebuffer (GL_FRAMEBUFFER, prevfbo);")),
            (sh, "SH_SaveState", ("s->fbo = R_FramebufferBinding (GL_FRAMEBUFFER_BINDING);",
                                  "R_GetViewport (s->vp);", "s->scissor = R_GetScissor (s->scissor_box);")),
            (sh, "SH_RestoreState", ("R_BindVertexArray (0);", "R_BindFramebuffer (GL_FRAMEBUFFER, s->fbo);",
                                     "R_SetViewport (s->vp[0], s->vp[1], s->vp[2], s->vp[3]);")),
            (sh, "SH_PassState", ("R_SetViewport (0, 0, sh_res, sh_res);", "R_BindVertexArray (world_vao);")),
            (pp, "OIT_BeginTranslucency", ("R_ClearBufferfv(GL_COLOR, 0, zeroes);R_ClearBufferfv(GL_COLOR, 1, zeroes);",
                                           "R_ClearBufferfv(GL_COLOR, 0, zeroes);R_ClearBufferfv(GL_COLOR, 1, ones);")),
            (pp, "OIT_NextPass", ("R_DrawBuffers(1, &one);R_ClearBufferfv(GL_COLOR, 0, zeroes);",)),
            (pp, "OIT_EndTranslucency", (
                'if (OIT_MsTextures ()){'
                'R_ProgramSamplerUnit(oit_resolve_prog_msaa, oit_resolve_msaa_loc_accum, "TexAccum", 0);'
                'R_ProgramSamplerUnit(oit_resolve_prog_msaa, oit_resolve_msaa_loc_reveal, "TexReveal", 1);'
                '}else{'
                'R_ProgramSamplerUnit(oit_resolve_prog, oit_resolve_loc_accum, "TexAccum", 0);'
                'R_ProgramSamplerUnit(oit_resolve_prog, oit_resolve_loc_reveal, "TexReveal", 1);}',
                "prog = OIT_MsTextures () ? oit_resolve_prog_msaa : oit_resolve_prog;",
                "R_GetViewport(saved_viewport);",
                "R_BindVertexArray(oit_resolve_vao);R_DrawArrays(GL_TRIANGLES, 0, 3);R_BindVertexArray(0);")),
            (pp, "PP_CreateFBO", (
                "R_RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, color_fmt, width, height);",
                "R_RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, width, height);"))):
        b = body(rel, fn)
        if b is None:
            continue
        flat = re.sub(r"\s+", "", b)
        for w in want:
            if re.sub(r"\s+", "", w) not in flat:
                fail("%s: %s no longer makes `%s` -- the GL arguments the re-routed call had (#340 P6a)"
                     % (rel, fn, w))
    if len(re.findall(r"\bRG_UniformBlock(?:Register|Flushed)\s*\(\s*\"OitParams\"", pcode)) != 2:
        fail("%s: OitParams must be registered once and flushed once, at the resolve (#340 P6a)" % pp)


def check_p6b(root):
    """#340 P6b: the cube shadow maps under -gpu."""
    def code_of(rel):
        path = root / rel
        if not path.is_file():
            fail("%s: missing -- the #340 P6b pins have nothing to read" % rel)
            return None
        return strip_c_comments(path.read_text(errors="replace"))

    head_rx = r"^\w[\w \t\*]*?\b(R_\w+)\s*\(([^;{}]*)\)\s*\{"
    # The P6a seams' real arms; GL's arms are the bare calls P6a pinned.
    for rel, fn, gpu, gl in P6B_SEAMS:
        code = code_of(rel)
        if code is None:
            continue
        bodies = {n: code[b:e + 1] for n, b, e in functions(code)}
        if fn not in bodies:
            fail("%s: no %s -- the #340 P6a seam is gone" % (rel, fn))
            continue
        got = re.sub(r"\s+", "", gl_arm(bodies[fn]))
        if got != gl:
            fail("%s: %s's GL arm must be exactly `%s`, found `%s` (whitespace dropped; #340 P6a)"
                 % (rel, fn, gl, got))
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", bodies[fn], re.S)
        arm = re.sub(r"\s+", "", arm.group(1)) if arm else ""
        if arm != gpu:
            fail("%s: %s's SDL_GPU arm must be exactly `%s` (whitespace dropped; #340 P6b), found `%s`"
                 % (rel, fn, gpu, arm))

    # Top risk 1: nothing that begins a render pass ever cycles.  A cycled
    # write on the shadow maps' array swaps the whole texture for a fresh
    # one, and every cached map with it.
    fr = code_of("engine/h2shared/rg_frame.c")
    rs = code_of("engine/h2shared/rg_resource.c")
    for rel, code in (("engine/h2shared/rg_frame.c", fr), ("engine/h2shared/rg_resource.c", rs),
                      ("engine/h2shared/rg_target.c", code_of("engine/h2shared/rg_target.c"))):
        if code is None:
            continue
        for m in re.finditer(r"\b(ds|ct)\.cycle\s*=\s*([^;]+);", code):
            if m.group(2).strip() != "false":
                fail("%s: `%s` -- a render pass's target never cycles: the shadow maps' cube-map array "
                     "would lose every cached map at the first face drawn (#340 P6b, top risk 1)"
                     % (rel, m.group(0)))
    if fr is not None:
        b = body_named(root, "engine/h2shared/rg_frame.c", "RGF_EndSegment") or ""
        need = ("ct[i].cycle = false;", "ds.cycle = false;", "ds.layer = (Uint8) rgf_tgt.dlayer;")
        for w in need:
            if squash(w) not in squash(b):
                fail("rg_frame.c: RGF_EndSegment must set `%s` on the pass it begins (#340 P6b; per colour target "
                     "since P6c)" % w)
        cd = re.search(r"ds\.clear_depth\s*=\s*\(\s*rgf_clear_mask\s*&\s*GL_DEPTH_BUFFER_BIT\s*\)\s*\?\s*"
                       r"rgf_pass_clear_depth\s*:\s*rgf_clear_depth\s*;", b)
        if not cd:
            fail("rg_frame.c: RGF_EndSegment must clear depth to rgf_pass_clear_depth when the pass's "
                 "mask asks, and to rgf_clear_depth (glClearDepth's) on a first pass nothing asked of: "
                 "glClearBufferfv's value is its own pass's alone (#340 P6b)")
        if not re.search(r"\bpass\s*=\s*SDL_BeginGPURenderPass\s*\(\s*rgf_cmd\s*,\s*rgf_tgt\.ncolor\s*\?\s*ct\s*:"
                         r"\s*NULL\s*,\s*\(\s*Uint32\s*\)\s*rgf_tgt\.ncolor\s*,\s*rgf_tgt\.depth\s*\?\s*&ds\s*:"
                         r"\s*NULL\s*\)", b):
            fail("rg_frame.c: RGF_EndSegment must begin a pass with the target's ncolor colour targets, "
                 "none for a depth-only one (#340 P6b, P6c)")
        bd = body_named(root, "engine/h2shared/rg_frame.c", "RGF_BeginDraw") or ""
        if not re.search(r"if\s*\(\s*!rgf_tgt_ok\s*\|\|\s*\(\s*!rgf_tgt\.ncolor\s*&&\s*!rgf_tgt\.depth\s*\)\s*\)", bd):
            fail("rg_frame.c: RGF_BeginDraw must draw into a depth-only target and drop only an incomplete "
                 "one or one with neither (#340 P6b: the shadow maps; ncolor since P6c)")
        qc = body_named(root, "engine/h2shared/rg_frame.c", "RGF_QueueClear") or ""
        cb = body_named(root, "engine/h2shared/rg_frame.c", "RG_ClearBuffer") or ""
        if not re.search(r"rgf_pass_clear_depth\s*=\s*depth\s*;\s*if\s*\(\s*keep\s*\)\s*rgf_clear_depth\s*=\s*depth\s*;", qc):
            fail("rg_frame.c: RGF_QueueClear must set the pass's depth, and glClearDepth's only when `keep` "
                 "(#340 P6b)")
        if not re.search(r"if\s*\(\s*buffer\s*==\s*GL_DEPTH\s*&&\s*drawbuffer\s*==\s*0\s*\)\s*\{\s*"
                         r"RGF_QueueClear\s*\(\s*GL_DEPTH_BUFFER_BIT\s*,\s*NULL\s*,\s*value\s*\[\s*0\s*\]\s*,"
                         r"\s*0\s*,\s*false\s*,\s*-1\s*\)\s*;\s*return\s*;\s*\}\s*"
                         r"if\s*\(\s*buffer\s*==\s*GL_COLOR\s*&&\s*drawbuffer\s*>=\s*0\s*&&\s*drawbuffer\s*<\s*RG_MAX_COLOR\s*\)"
                         r"\s*\{\s*RGF_QueueClear\s*\(\s*GL_COLOR_BUFFER_BIT\s*,\s*value\s*,\s*0\.0f\s*,\s*0\s*,\s*false\s*,"
                         r"\s*drawbuffer\s*\)\s*;\s*return\s*;\s*\}\s*RG_NoteUnhandled\s*\(", cb):
            fail("rg_frame.c: RG_ClearBuffer must queue GL_DEPTH's clear of draw buffer 0 without touching "
                 "glClearDepth's value, GL_COLOR i's into draw buffer i alone, and count everything else "
                 "(#340 P6b, P6c)")
        rc = body_named(root, "engine/h2shared/rg_frame.c", "RG_Clear") or ""
        if squash("RGF_QueueClear (mask, color, depth, stencil, true, -1);") not in squash(rc):
            fail("rg_frame.c: RG_Clear must be RGF_QueueClear (..., true, -1): glClear's depth is the first "
                 "pass's from then on, its colour every target's (#340 P6b, P6c)")
        gs = body_named(root, "engine/h2shared/rg_frame.c", "RG_GetScissor") or ""
        if squash(gs).strip("{}") != squash("memcpy (box, rgf_scissor, sizeof(rgf_scissor));return rgf_scissor_on;"):
            fail("rg_frame.c: RG_GetScissor must hand back RG_SetScissor's box and switch (#340 P6b)")
        pv = body_named(root, "engine/h2shared/rg_frame.c", "RGF_PoseVertType") or ""
        if not re.search(r'RGF_StageHasBlock\s*\(\s*st\s*,\s*"VertParams"\s*\).*?'
                         r'else\s+if\s*\(\s*RGF_StageHasBlock\s*\(\s*st\s*,\s*"ShadowPass"\s*\)\s*\)\s*\{\s*'
                         r'name\s*=\s*"ShadowPass"\s*;\s*ofs\s*=\s*SHADOWPASS_POSE_FORMAT_OFS\s*;\s*'
                         r'need\s*=\s*SHADOWPASS_SIZE\s*;', pv, re.S):
            fail("rg_frame.c: RGF_PoseVertType must read VertParams' pose type, or for a stage with "
                 "ShadowPass and no VertParams (sshadow_alias_vert) u_shadowpose.z at "
                 "SHADOWPASS_POSE_FORMAT_OFS: without it every alias caster reports its other pose "
                 "buffers unbound (#340 P6b, top risk 6)")
    # A vertex input the VAO leaves off past the standard constants
    # (sshadow_alias_vert's a_indices from a Quake mesh's VAO) is fed one:
    # the stage's inputs reflected by location, each indexed draw feeding
    # what its layout lacks before the layout is interned.
    if fr is not None:
        for fn in ("RGF_DrawIndexed", "RG_DrawElementsIndirect"):
            b = body_named(root, "engine/h2shared/rg_frame.c", fn) or ""
            m = re.search(r"[;}]\s*RG_Buf_FeedInputs\s*\(\s*&in\s*,\s*prog->stage\[RPROG_STAGE_VERTEX\]\.in_mask\s*,"
                          r"\s*prog->stage\[RPROG_STAGE_VERTEX\]\.in_int_mask\s*,\s*prog->stage\[RPROG_STAGE_VERTEX\]\.in_sint_mask\s*\)\s*;", b)
            li = re.search(r"\blayout\s*=\s*RG_LayoutIntern\s*\(\s*&in\.layout\s*\)", b)
            if not (m and li and m.start() < li.start()):
                fail("rg_frame.c: %s must RG_Buf_FeedInputs the vertex stage's in_mask before it interns "
                     "the layout: an input the pipeline does not supply is VUID-...-Input-07904 (#340 P6b)" % fn)
    sc = code_of("engine/h2shared/rg_shader.c")
    if sc is not None:
        rf = body_named(root, "engine/h2shared/rg_shader.c", "RG_Reflect") or ""
        if not re.search(r"w\s*\[\s*p\s*\+\s*2\s*\]\s*==\s*SPV_DecLocation\s*&&\s*wc\s*>=\s*4\s*\)\s*"
                         r"d->location\s*=\s*w\s*\[\s*p\s*\+\s*3\s*\]\s*,\s*d->has_location\s*=\s*true\s*;", rf) or \
                not re.search(r"v->b\s*==\s*SPV_ScInput\s*&&\s*v->has_location", rf) or \
                not re.search(r"out->in_int_mask\s*\|=", rf) or not re.search(r"out->in_sint_mask\s*\|=", rf) or \
                not re.search(r"SPV_DecLocation\s*=\s*30\b", sc) or not re.search(r"SPV_ScInput\s*=\s*1\b", sc) \
                or not re.search(r"SPV_OpTypeVector\s*=\s*23\b", sc):
            fail("rg_shader.c: RG_Reflect must record each Input variable's Location in in_mask, and the "
                 "integer ones in in_int_mask (#340 P6b)")
    sh_h = (root / "engine/h2shared/gl_shadow.h").read_text(errors="replace")
    sh_c = (root / "engine/h2shared/gl_shadow.c").read_text(errors="replace")
    if not (re.search(r"#define\s+SHADOWPASS_SIZE\s+160\b", sh_h) and
            re.search(r"#define\s+SHADOWPASS_POSE_FORMAT_OFS\s+152\b", sh_h) and
            squash("COMPILE_TIME_ASSERT(shadowpass_pose_format, offsetof(r_shadowpass_t, pose) + 2 * sizeof(int) "
                   "== SHADOWPASS_POSE_FORMAT_OFS);") in squash(sh_c) and
            squash("COMPILE_TIME_ASSERT(shadowpass_size_h, sizeof(r_shadowpass_t) == SHADOWPASS_SIZE);")
            in squash(sh_c)):
        fail("gl_shadow.h must define SHADOWPASS_SIZE 160 and SHADOWPASS_POSE_FORMAT_OFS 152, and gl_shadow.c "
             "assert both against r_shadowpass_t: rg_frame.c reads the pose type there (#340 P6b)")
    if rs is not None:
        ct = body_named(root, "engine/h2shared/rg_resource.c", "RG_Res_ClearTargets") or ""
        for w in ("ds.layer = (Uint8) c->layer;", "ds.cycle = false;", "ct.cycle = false;",
                  "ct.layer_or_depth_plane = (Uint32) c->layer;"):
            if squash(w) not in squash(ct):
                fail("rg_resource.c: RG_Res_ClearTargets must set `%s`: a layered target's first clears are "
                     "one pass per layer, none cycled (#340 P6b)" % w)
        rt = body_named(root, "engine/h2shared/rg_resource.c", "RG_Res_RenderTarget") or ""
        if not re.search(r"for\s*\(\s*k\s*=\s*0\s*;\s*k\s*<\s*n\s*;\s*k\+\+\s*\)", rt) or \
                "RGT_Layers (t) > 255" not in rt or \
                not re.search(r"rgt_clears\s*\[\s*rgt_numclears\s*\]\s*\.\s*layer\s*=\s*k\s*;", rt):
            fail("rg_resource.c: RG_Res_RenderTarget must queue a clear per layer of a new layered target "
                 "and refuse a layer past SDL's Uint8 (#340 P6b)")
        if not re.search(r"if\s*\(\s*layer\s*<\s*0\s*\?\s*t->type\s*!=\s*RG_TT_2D\s*:\s*\(\s*t->type\s*!=\s*"
                         r"RG_TT_2D_ARRAY\s*&&\s*t->type\s*!=\s*RG_TT_CUBE\s*&&\s*t->type\s*!=\s*RG_TT_CUBE_ARRAY\s*\)"
                         r"\s*\)\s*return\s+false\s*;\s*if\s*\(\s*layer\s*>=\s*RGT_Layers\s*\(\s*t\s*\)", rt):
            fail("rg_resource.c: RG_Res_RenderTarget must take a 2D texture whole (layer -1) and only a "
                 "layer it has of a 2D array, cube or cube-map array, as GL's two attach calls do (#340 P6b)")
        sm = body_named(root, "engine/h2shared/rg_resource.c", "RGT_Sampler") or ""
        if not re.search(r"if\s*\(\s*RGT_IsDepth\s*\(\s*t->fmt\s*\)\s*&&\s*!RG_DepthFiltersLinear\s*\(\s*t->fmt\s*\)"
                         r"\s*&&[^{]*\{\s*info\.min_filter\s*=\s*info\.mag_filter\s*=\s*SDL_GPU_FILTER_NEAREST\s*;"
                         r"\s*rgs_depth_nearest\+\+\s*;", sm):
            fail("rg_resource.c: RGT_Sampler must make a depth sampler NEAREST, counted, on a device that "
                 "cannot filter that format linearly (#340 P6b, top risk 7)")
    dv = code_of("engine/h2shared/rg_device.c")
    if dv is not None:
        if not re.search(r"if\s*\(\s*fp\.optimal\s*&\s*RGV_FILTER_LINEAR\s*\)", dv) or \
                not re.search(r"#define\s+RGV_FILTER_LINEAR\s+0x00001000u", dv):
            fail("rg_device.c: the depth linear-filter probe must read optimal-tiling "
                 "VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT (0x1000) (#340 P6b)")
        if not re.search(r'"\[RENDERER\] SDL_GPU P6[b-z]: ', dv):
            fail("rg_device.c: the renderer_status phase line must read P6b or later (#340 P6b)")
    pp = code_of("engine/h2shared/rg_pipeline.c")
    if pp is not None:
        if not re.search(r"if\s*\(\s*k->ncolor\s*\)\s*\{\s*"
                         r"ci\.target_info\.color_target_descriptions\s*=\s*ct\s*;\s*"
                         r"ci\.target_info\.num_color_targets\s*=\s*k->ncolor\s*;\s*\}", pp) or \
                len(re.findall(r"num_color_targets\s*=", pp)) != 1:
            fail("rg_pipeline.c: a pipeline has the target's ncolor colour targets, a depth-only one none, "
                 "or SDL refuses it and every shadow draw drops (#340 P6b, P6c)")
    # The gate and the menu's -gpu ceiling are gone.
    prep = body_named(root, "engine/h2shared/gl_shadow.c", "R_Shadow_Prepare") or ""
    if re.search(r"if\s*\(\s*(?:R|SH)_GPU\s*\(\s*\)\s*\)\s*return\b", prep):
        fail("gl_shadow.c: R_Shadow_Prepare returns under -gpu again -- P6b lifted that gate (#340)")
    menu = code_of("engine/hexen2/menu.c")
    if menu is not None and re.search(r"\bR_GPU\s*\(", menu):
        fail("engine/hexen2/menu.c: the occlusion row's -gpu ceiling is back (#340 P6b lifted it)")


def check_p7a(root):
    """#340 P7a: screenshot and screenhash read the frame under -gpu."""
    scr = "engine/h2shared/gl_screen.c"
    for fn, what in (("SCR_TakeScreenShot", "Screenshot"), ("SCR_ScreenHash_f", "screenhash")):
        b = body_named(root, scr, fn) or ""
        if not b:
            continue
        # The null-GL table answers glReadPixels with zeros: a -gpu shot that
        # reaches it saves a black file, which is what P7a fixed.
        if re.search(r"\bglReadPixels_fp\b|\bglPixelStorei_fp\b", b):
            fail("%s: %s calls glReadPixels_fp / glPixelStorei_fp again -- under -gpu that is the null "
                 "table's zeros, a black shot; read through R_ReadPixels (#340 P7a)" % (scr, fn))
        if not re.search(r"if\s*\(\s*!\s*R_ReadPixels\s*\(", b):
            fail("%s: %s must read through R_ReadPixels and stop when it reads nothing (#340 P7a)" % (scr, fn))
        elif not re.search(r'Con_Printf\s*\(\s*"%s: could not read the frame\\n"\s*\)' % what, b):
            fail("%s: %s must say it could not read the frame, not save or hash zeros (#340 P7a)" % (scr, fn))
    fbo = "engine/h2shared/gl_fbo.c"
    b = body_named(root, fbo, "R_ReadPixels") or ""
    # The -gpu arm exactly: a swapped width/height or x/y would hand the
    # backend another rectangle, and a non-square window would decline every
    # shot or read the wrong region with no other gate noticing.
    if b and "if(R_GPU()){returnRG_ReadPixels(x,y,width,height,format,type,pixels);}" \
            not in re.sub(r"\s+", "", b):
        fail("%s: R_ReadPixels' -gpu arm must be exactly `return RG_ReadPixels (x, y, width, height, "
             "format, type, pixels);` (#340 P7a)" % fbo)
    # The orientation a -gpu shot rests on.  RG_ReadPixels hands the scene's
    # rows out as they are, which is GL's bottom-up order only because the
    # Vulkan stages negate y and the present is the one flip back.  Drop
    # both and the screen still looks right while every shot is upside down.
    inc = root / "engine/shaders/layout.inc"
    if not inc.is_file() or not re.search(r"#\s*define\s+VK_FLIP_Y\(\)\s+gl_Position\.y\s*=\s*-gl_Position\.y\s*;",
                                         inc.read_text(errors="replace")):
        fail("engine/shaders/layout.inc: VK_FLIP_Y must negate gl_Position.y under VULKAN -- the scene holds "
             "GL's rows only through it, and -gpu screenshots read the scene as it is (#340 P7a)")
    end = re.sub(r"\s+", "", body_named(root, "engine/h2shared/rg_frame.c", "RG_Frame_End") or "")
    if end and not ("bi.source.texture=rgf_color;" in end and "bi.flip_mode=SDL_FLIP_VERTICAL;" in end):
        fail("engine/h2shared/rg_frame.c: RG_Frame_End's present must blit rgf_color flipped "
             "(SDL_FLIP_VERTICAL), the one flip -- otherwise the scene is not in GL's row order and "
             "-gpu screenshots come out upside down (#340 P7a)")
    if b and not re.search(r"glGetIntegerv_fp\s*\(\s*GL_PACK_ALIGNMENT\s*,\s*&prev_pack\s*\)\s*;\s*"
                           r"glPixelStorei_fp\s*\(\s*GL_PACK_ALIGNMENT\s*,\s*1\s*\)\s*;\s*"
                           r"glReadPixels_fp\s*\([^;]*\)\s*;\s*"
                           r"glPixelStorei_fp\s*\(\s*GL_PACK_ALIGNMENT\s*,\s*prev_pack\s*\)\s*;", b):
        fail("%s: R_ReadPixels' GL arm must read with GL_PACK_ALIGNMENT 1 and put the caller's back "
             "(#340 P7a)" % fbo)
    tgt = "engine/h2shared/rg_target.c"
    b = body_named(root, tgt, "RG_ReadPixels") or ""
    if b:
        if not re.search(r"RGTG_Resolve\s*\(\s*rgfb_read\s*,\s*false\s*,", b):
            fail("%s: RG_ReadPixels must read the READ framebuffer, resolved read-side (#340 P7a)" % tgt)
        if not re.search(r"\bRG_Frame_Readback\s*\(", b):
            fail("%s: RG_ReadPixels must download through RG_Frame_Readback, which lands what is "
                 "recorded first (#340 P7a)" % tgt)


def check_large_points(root):
    """The square particles' gl_PointSize 2 on Vulkan needs the largePoints
    feature, which SDL enables only when asked.  RG_TryDevice asks only when
    every physical device has it (asking otherwise could move the run to
    another GPU), retries without it, and the squares are quads whenever the
    device was not made with it."""
    rd, rp = "engine/h2shared/rg_device.c", "engine/h2shared/rg_pipeline.c"
    dv = (root / rd).read_text(errors="replace")
    if not re.search(r"#define\s+RGV_FEAT_LARGE_POINTS\s+16\b", dv) or \
            not re.search(r"#define\s+RGV_NUM_FEATURES\s+55\b", dv):
        fail("%s: largePoints is VkPhysicalDeviceFeatures' 17th VkBool32 (index 16) of 55 -- any other "
             "index asks SDL for the wrong feature" % rd)
    if not re.search(r"#define\s+RGV_API_1_0\s+0x00400000u?\b", dv):
        fail("%s: RGV_API_1_0 must be 0x00400000 (Vulkan 1.0, SDL's own default): a higher version raises "
             "the instance's API and switches SDL to its features2 path" % rd)
    tw = squash(body_named(root, rd, "RG_TryDeviceWith") or "")
    if "Uint32vkfeat[RGV_NUM_FEATURES];" not in tw:
        fail("%s: RG_TryDeviceWith's vkfeat must hold all RGV_NUM_FEATURES VkBool32s: SDL reads the whole "
             "VkPhysicalDeviceFeatures from it" % rd)
    pa0 = squash(body_named(root, rd, "RG_VulkanLargePointsAll") or "")
    if "Uint32f[RGV_NUM_FEATURES];" not in pa0:
        fail("%s: RG_VulkanLargePointsAll's f must hold all RGV_NUM_FEATURES VkBool32s: the driver writes "
             "the whole VkPhysicalDeviceFeatures into it" % rd)
    if "info.flags=RGV_ENUMERATE_PORTABILITY;info.nexts=1;info.exts=portability;" not in pa0 or \
            not re.search(r'#define\s+RGV_PORTABILITY_EXT\s+"VK_KHR_portability_enumeration"', dv) or \
            not re.search(r"#define\s+RGV_ENUMERATE_PORTABILITY\s+0x00000001u?\b", dv):
        fail("%s: RG_VulkanLargePointsAll must enable portability enumeration when the loader offers it, as "
             "SDL does, or a portability-only driver SDL could pick is unseen by the probe" % rd)
    pc = (root / "engine/hexen2/r_part.c").read_text(errors="replace")
    if not re.search(r"#ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*square\s*&&\s*R_GPU\s*\(\s*\)\s*&&\s*RG_PointsUnsized\s*\(\s*\)\s*\)"
                     r"(?:(?!#endif).)*?GL_ImmEnd\s*\(\s*GL_TRIANGLES\s*,\s*prog\s*\)\s*;\s*\}\s*else\s*#endif\s*"
                     r"if\s*\(\s*square\s*\)", pc, re.S):
        fail("engine/hexen2/r_part.c: the square particles must draw as triangles (quads) under "
             "`#ifdef USE_SDL_GPU / if (square && R_GPU () && RG_PointsUnsized ())` -- without it D3D12 draws "
             "them 1 px and Vulkan without largePoints out of spec")
    for need in ("vkfeat[RGV_FEAT_LARGE_POINTS]=1;", "vkopts.vulkan_api_version=RGV_API_1_0;",
                 "vkopts.vulkan_10_physical_device_features=vkfeat;",
                 "SDL_SetPointerProperty(props,SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER,&vkopts);"):
        if need not in tw:
            fail("%s: RG_TryDeviceWith must ask SDL for largePoints alone, at Vulkan 1.0 (SDL's own "
                 "default), through SDL_GPUVulkanOptions -- missing `%s`" % (rd, need))
    if re.search(r"vkopts\.(feature_list|device_extension|instance_extension)", tw):
        fail("%s: RG_TryDeviceWith must ask for no feature list or extensions: each is another way for "
             "SDL to refuse a device" % rd)
    td = squash(body_named(root, rd, "RG_TryDevice") or "")
    ask = 'if(driver&&!SDL_strcasecmp(driver,"vulkan")&&!COM_CheckParm("-gpunolargepoints")&&RG_VulkanLargePointsAll()==1){'
    ok = "dev=RG_TryDeviceWith(driver,debug,software,true);if(dev){rg_vk_large_points=true;returndev;}"
    rt = "returnRG_TryDeviceWith(driver,debug,software,false);"
    a, o, r = td.find(ask), td.find(ok), td.rfind(rt)
    if not td.startswith("{SDL_GPUDevice*dev;rg_vk_large_points=false;") or not (0 <= a < o < r):
        fail("%s: RG_TryDevice must clear rg_vk_large_points, ask for largePoints only on Vulkan when "
             "every device has it (RG_VulkanLargePointsAll () == 1) and -gpunolargepoints is absent, "
             "set the flag only when that device was made, and otherwise retry without it" % rd)
    pa = squash(body_named(root, rd, "RG_VulkanLargePointsAll") or "")
    if "enumerate(inst,&n,devs)==0&&n>0&&n<=16" not in pa or "if(!f[RGV_FEAT_LARGE_POINTS])all=0;" not in pa:
        fail("%s: RG_VulkanLargePointsAll must see every physical device (VK_SUCCESS, not VK_INCOMPLETE) "
             "and answer 1 only when all of them have largePoints" % rd)
    cd = squash(body_named(root, rd, "RG_CreateDevice") or "")
    pinit, say = cd.find("RG_Pipeline_Init();"), cd.find('squareparticlesas%s\\n",RG_PointsModeName());')
    if not (0 <= pinit < say):
        fail("%s: RG_CreateDevice must print the square-particle mode after RG_Pipeline_Init, which decides "
             "it -- before, it reads the flag's stale value" % rd)
    pi = squash(body_named(root, rp, "RG_Pipeline_Init") or "")
    if 'rg_points_unsized=!strcmp(RG_DriverName(),"direct3d12")||(!strcmp(RG_DriverName(),"vulkan")&&!RG_VulkanLargePoints());' not in pi:
        fail("%s: RG_Pipeline_Init must draw the squares as quads on D3D12 and on a Vulkan device made "
             "without largePoints" % rp)


def check_renderer_menu(root):
    """GitHub #103: r_renderer picks the backend at startup -- OpenGL or one of
    SDL_GPU's drivers -- and the Rendering menu's Renderer row cycles it."""
    rd, mn = "engine/h2shared/rg_device.c", "engine/hexen2/menu.c"
    ini = squash(body_named(root, rd, "RG_Init") or "")
    if 'constchar*renderer[]={"r_renderer"};' not in ini or "CFG_ReadCvars(renderer,1);" not in ini \
            or "CFG_ReadCvarOverrides(renderer,1);" not in ini:
        fail("%s: RG_Init must read r_renderer from config.cfg and the command line before RG_Requested runs "
             "(#103)" % rd)
    # The renderer is the machine's, not the mod's: one shared file read over
    # config.cfg, the command line over both, then held through the startup
    # exec so a gamedir's stale copy cannot move it.
    order = ["CFG_ReadCvars(renderer,1);", "have=RG_ReadSharedRenderer(shared,sizeof(shared));",
             'if(have)Cvar_Set("r_renderer",shared);', "CFG_ReadCvarOverrides(renderer,1);",
             'Cvar_LockVar("r_renderer");', "Cvar_SetCallback(var,RG_Renderer_f);"]
    at = [ini.find(s) for s in order]
    if -1 in at or at != sorted(at):
        fail("%s: RG_Init must read config.cfg, then the shared renderer.cfg over it, then the command line, "
             "then lock r_renderer and install the saving callback, in that order (renderer per machine)" % rd)
    vl = squash(body_named(root, "engine/h2shared/gl_vidsdl.c", "VID_Lock") or "")
    vu = squash(body_named(root, "engine/h2shared/gl_vidsdl.c", "VID_Unlock_f") or "")
    if 'Cvar_LockVar("r_renderer");' not in vl or 'Cvar_UnlockVar("r_renderer");' not in vu:
        fail("engine/h2shared/gl_vidsdl.c: VID_Lock must hold r_renderer across a game switch's config.cfg "
             "exec, and vid_unlock release it (renderer per machine)")
    dv = squash(body_named(root, rd, "RG_RendererDriver") or "")
    if 'if(!strcmp(r,"vulkan")||!strcmp(r,"direct3d12")||!strcmp(r,"metal"))returnr;returnNULL;' not in dv:
        fail("%s: RG_RendererDriver must name SDL_GPU's drivers alone (#103)" % rd)
    cd = squash(body_named(root, rd, "RG_CreateDevice") or "")
    h = cd.find("if(!driver&&hint&&*hint)driver=hint;")
    r = cd.find("if(!driver)driver=RG_RendererDriver();")
    if h < 0 or r < 0 or r < h:
        fail("%s: RG_CreateDevice must take r_renderer's driver only when neither -gpudriver nor the hint names "
             "one (#103)" % rd)
    code = (root / mn).read_text(errors="replace")
    m = re.search(r"static const char \*available_renderers\[\] = \{(.*?)\};", code, re.S)
    if not m or not re.search(r'#ifdef USE_SDL_GPU\s*#ifdef RG_ONLY\s*"metal",.*?#else\s*"opengl",\s*"vulkan",',
                              m.group(1), re.S):
        fail("%s: available_renderers must offer OpenGL and Vulkan (and Direct3D 12 on Windows) on a desktop "
             "SDL_GPU build, and Metal alone under RG_ONLY (#103)" % mn)
    if 'if(!strcmp(cur,VID_RendererName()))' not in squash(code):
        fail("%s: the Renderer row must compare r_renderer with what this run draws with (VID_RendererName) "
             "(#103)" % mn)


def check_vid_restart_gpu(root):
    """vid_restart under -gpu (#340, decision 5): the window's size and
    fullscreen changed in place, nothing torn down, no GL touched."""
    vs = "engine/h2shared/gl_vidsdl.c"
    if not (root / vs).is_file():
        fail("%s: missing -- the vid_restart pins have nothing to read" % vs)
        return
    rf = squash(body_named(root, vs, "VID_Restart_f") or "")
    if "#ifdefUSE_SDL_GPUif(R_GPU())VID_ChangeVideoMode_GPU(newmode);else#endifVID_ChangeVideoMode(newmode);" not in rf:
        fail("%s: VID_Restart_f must take VID_ChangeVideoMode_GPU under -gpu and VID_ChangeVideoMode otherwise "
             "(#340)" % vs)
    if "notavailableunder-gpu" in rf:
        fail("%s: VID_Restart_f refuses -gpu again (#340)" % vs)
    g = squash(body_named(root, vs, "VID_ChangeVideoMode_GPU") or "")
    if "VID_ApplyFullscreen(newmode);VID_AdoptWindowSize(newmode);vid.recalc_refdef=1;" not in g:
        fail("%s: VID_ChangeVideoMode_GPU must apply the fullscreen and adopt the size through the helpers "
             "VID_SetMode uses (#340)" % vs)
    if re.search(r"SDL_GL_|GL_OpenLibrary|SDL_DestroyWindow|_Shutdown\(|ContextLost", g):
        fail("%s: VID_ChangeVideoMode_GPU must tear nothing down and touch no GL: the window SDL_GPU claimed "
             "stays (#340)" % vs)
    sm = squash(body_named(root, vs, "VID_SetMode") or "")
    if "VID_ApplyFullscreen(modenum);" not in sm or "VID_AdoptWindowSize(modenum);" not in sm:
        fail("%s: VID_SetMode must use the same two helpers, so the two paths cannot drift (#340)" % vs)


def check_p7b(root):
    """#340 P7b: DXIL / MSL embedded where SDL has D3D12 / Metal, the
    device offered them, each stage handed its driver's format, and Vulkan
    kept as the driver nobody asked to change."""
    def code_of(rel, c=True):
        p = root / rel
        if not p.is_file():
            fail("%s: missing -- the #340 P7b pins have nothing to read" % rel)
            return ""
        t = p.read_text(errors="replace")
        return strip_c_comments(t) if c else t

    # The driver policy: Vulkan when nothing is asked for, then D3D12 where
    # the binary carries DXIL (since P7c the world draws there), never a
    # swap of a driver that was asked for.
    cd = squash(body_named(root, "engine/h2shared/rg_device.c", "RG_CreateDevice") or "")
    tv = cd.find('rg_dev=RG_TryDevice(driver?driver:RG_DEFAULT_DRIVER,debug,software);')
    fb = cd.find('if(!rg_dev&&!driver&&!rg_auto_decided&&(RG_EmbeddedFormats()&SDL_GPU_SHADERFORMAT_DXIL)){')
    td = cd.find('rg_dev=RG_TryDevice("direct3d12",debug,software);if(rg_dev)driver="direct3d12";}')
    sw = cd.find("if(rg_dev&&driver&&SDL_strcasecmp(SDL_GetGPUDeviceDriver(rg_dev),driver))")
    if not (0 <= tv < fb < td < sw):
        fail("engine/h2shared/rg_device.c: RG_CreateDevice must start Vulkan unless a driver is asked for, "
             "then, with nothing asked for, r_renderer not auto and DXIL embedded, try D3D12 before the GL "
             "fallback, and still refuse a swap of an asked-for driver (#340 P7b, P7c, #103)")

    cm = code_of("engine/CMakeLists.txt", c=False)
    cm_nc = re.sub(r"#[^\n]*", "", cm)
    if not re.search(r"if\s*\(\s*WIN32\s*\)\s*list\s*\(\s*APPEND\s+RG_NATIVE_KINDS\s+DXIL\s*\)\s*endif\s*\(\s*\)", cm_nc):
        fail("engine/CMakeLists.txt: a WIN32 client must embed DXIL (RG_NATIVE_KINDS), for SDL_GPU's "
             "D3D12 driver (#340 P7b)")
    if not re.search(r"if\s*\(\s*APPLE\s*\)\s*list\s*\(\s*APPEND\s+RG_NATIVE_KINDS\s+MSL\s*\)\s*endif\s*\(\s*\)", cm_nc):
        fail("engine/CMakeLists.txt: an APPLE client must embed MSL (RG_NATIVE_KINDS) (#340 P7b)")
    if not re.search(r"if\s*\(\s*RG_NATIVE_KINDS\s*\)\s*if\s*\(\s*NOT\s+SHADERCROSS\s*\)\s*"
                     r"string\s*\([^)]*\)\s*message\s*\(\s*FATAL_ERROR", cm_nc):
        fail("engine/CMakeLists.txt: a client that embeds DXIL/MSL must refuse to configure without "
             "shadercross, not ship a -gpu that cannot start its native driver (#340 P7b)")
    if not re.search(r"-DOUT_FILE=\$\{SPIRV_GEN_C\}\s*\$\{RG_EMBED_ARGS\}", cm_nc):
        fail("engine/CMakeLists.txt: EmbedSpirv.cmake must be handed RG_EMBED_ARGS (the DXIL_DIR / "
             "MSL_DIR) (#340 P7b)")
    # The embed waits for the cross step: without the edge a shader edit
    # re-embeds the old DXIL, or races the cross step under -j.
    if not re.search(r"OUTPUT\s+\$\{SPIRV_GEN_C\}.*?DEPENDS\s+\$\{SPIRV_STAMP\}\s*\$\{RG_EMBED_DEPENDS\}", cm_nc, re.S):
        fail("engine/CMakeLists.txt: spirv_gen.c must DEPEND on RG_EMBED_DEPENDS (the native stamp) "
             "(#340 P7b)")
    if not re.search(r"set\s*\(\s*RG_EMBED_DEPENDS\s+\$\{RG_NATIVE_STAMP\}\s*\)", cm_nc):
        fail("engine/CMakeLists.txt: RG_EMBED_DEPENDS must be the native stamp when a format is "
             "embedded (#340 P7b)")

    flake = code_of("flake.nix", c=False)
    w = re.search(r"\n\s*win64 = pkgsCross64\.stdenv\.mkDerivation \{(.*?)\n\s*buildInputs", flake, re.S)
    if not w or "self.packages.${system}.sdl3-shadercross" not in re.sub(r"#[^\n]*", "", w.group(1)):
        fail("flake.nix: .#win64's nativeBuildInputs must carry sdl3-shadercross: the .exe embeds "
             "DXIL (#340 P7b)")
    n = re.search(r"\n\s*nixos = pkgs\.stdenv\.mkDerivation \(linuxBuildAttrs // \{(.*?)\n\s*\}\);", flake, re.S)
    if n and "shadercross" in re.sub(r"#[^\n]*", "", n.group(1)):
        fail("flake.nix: .#nixos takes no shadercross -- SDL on Linux has Vulkan alone, so the Linux "
             "client embeds no DXIL/MSL (#340 P7b)")

    td = body_named(root, "engine/h2shared/rg_device.c", "RG_TryDeviceWith") or ""
    for prop, bit in (("DXIL", "SDL_GPU_SHADERFORMAT_DXIL"), ("MSL", "SDL_GPU_SHADERFORMAT_MSL")):
        if not re.search(r"SDL_PROP_GPU_DEVICE_CREATE_SHADERS_%s_BOOLEAN\s*,\s*\(\s*fmts\s*&\s*%s\s*\)\s*!=\s*0"
                         % (prop, bit), td):
            fail("rg_device.c: RG_TryDevice must offer SDL %s exactly when the binary embeds it "
                 "(RG_EmbeddedFormats) (#340 P7b)" % prop)
    cd = body_named(root, "engine/h2shared/rg_device.c", "RG_CreateDevice") or ""
    pol = re.sub(r"\s+", "", cd)
    if "COM_CheckParm(\"-gpudriver\")" not in pol or \
            "rg_dev=RG_TryDevice(driver?driver:RG_DEFAULT_DRIVER,debug,software);" not in pol:
        fail("rg_device.c: the device must be the driver asked for (-gpudriver or the hint), else "
             "RG_DEFAULT_DRIVER (#340 P7b)")
    # RG_DEFAULT_DRIVER: Vulkan, every phase's, except macOS, which has Metal
    # alone (RG_ONLY).
    dv = (root / "engine/h2shared/rg_device.c").read_text(errors="replace")
    if not re.search(r'#ifdef\s+__APPLE__\s*#define\s+RG_DEFAULT_DRIVER\s+"metal"\s*#else\s*'
                     r'#define\s+RG_DEFAULT_DRIVER\s+"vulkan"\s*#endif', dv):
        fail("rg_device.c: RG_DEFAULT_DRIVER must be \"metal\" on __APPLE__ and \"vulkan\" elsewhere (#340)")
    # RG_ONLY (macOS): -gpu is always requested, and a device that will not
    # start is fatal, never a fallback to a GL that cannot be created there.
    rq = squash(body_named(root, "engine/h2shared/rg_device.c", "RG_Requested") or "")
    if rq != '{#ifdefRG_ONLYreturntrue;#elsereturnCOM_CheckParm("-gpu")!=0||RG_RendererDriver()!=NULL||' \
             'RG_RendererAuto();#endif':
        fail("rg_device.c: RG_Requested must be true under RG_ONLY, and elsewhere for -gpu, an r_renderer "
             "naming an SDL_GPU driver, or r_renderer auto (#340, #103)")
    vs = squash(body_named(root, "engine/h2shared/gl_vidsdl.c", "VID_SetMode") or "")
    a, b = vs.find("if(!RG_CreateDevice(window,vid_vsync.integer)){#ifdefRG_ONLYSys_Error("), \
        vs.find('Con_SafePrintf("SDL_GPUunavailable,fallingbacktoOpenGL\\n");')
    if a < 0 or b < 0 or a > b:
        fail("gl_vidsdl.c: VID_SetMode must Sys_Error under RG_ONLY when SDL_GPU will not start, ahead of "
             "the GL fallback (#340, Metal-only macOS)")
    cmk = re.sub(r"#[^\n]*", "", (root / "engine/CMakeLists.txt").read_text(errors="replace"))
    if not re.search(r"elseif\s*\(\s*APPLE\s*\)\s*set\s*\(\s*CLIENT_DEFINITIONS\s+GLQUAKE\s+SDLQUAKE\s+"
                     r"GL_DLSYM\s+RG_ONLY\s*\)", cmk):
        fail("engine/CMakeLists.txt: the APPLE client is the desktop tier with RG_ONLY, not the GLES tier "
             "(#340, Metal-only macOS)")
    if not re.search(r'if\s*\(\s*"RG_ONLY"\s+IN_LIST\s+CLIENT_DEFINITIONS\s+AND\s+NOT\s+USE_SDL_GPU\s*\)\s*'
                     r"message\s*\(\s*FATAL_ERROR", cmk):
        fail("engine/CMakeLists.txt: an RG_ONLY client without USE_SDL_GPU must refuse to configure (#340)")
    if re.search(r"RG_TryDevice\(NULL,", pol):
        fail("rg_device.c: no SDL-picked fallback -- asked for nothing, a machine without Vulkan "
             "falls back to GL, not to D3D12, which draws no world until P7c (#340 P7b)")
    if not re.search(r"if\(driver&&hint&&\*hint&&SDL_strcasecmp\(driver,hint\)\)\{[^}]*returnfalse;", pol):
        fail("rg_device.c: -gpudriver and SDL_GPU_DRIVER disagreeing must be refused -- SDL ranks the "
             "hint above the name property and would swap silently (#340 P7b)")
    if not re.search(r"if\(rg_dev&&driver&&SDL_strcasecmp\(SDL_GetGPUDeviceDriver\(rg_dev\),driver\)\)\{"
                     r"[^}]*SDL_DestroyGPUDevice\(rg_dev\);rg_dev=NULL;returnfalse;", pol):
        fail("rg_device.c: a device on another driver than the one asked for must be refused "
             "(#340 P7b)")

    sh = "engine/h2shared/rg_shader.c"
    for fn in ("RG_MakeShader", "RG_MakeCompute"):
        b = re.sub(r"\s+", "", body_named(root, sh, fn) or "")
        if b and not ("ci.format=rg_fmt;" in b and "ci.entrypoint=entry;" in b and "RG_NativeBlob(" in b):
            fail("%s: %s must hand SDL the driver's format (rg_fmt, RG_NativeBlob's code and entry "
                 "point), reflecting the SPIR-V either way (#340 P7b)" % (sh, fn))
    nb = body_named(root, sh, "RG_NativeBlob") or ""
    if not re.search(r'SDL_GPU_SHADERFORMAT_MSL\s*\)\s*\?\s*"main0"\s*:\s*"main"', nb):
        fail("%s: RG_NativeBlob: MSL's entry point is main0 (SPIRV-Cross renames main), DXIL's and "
             "SPIR-V's main (#340 P7b)" % sh)


def check_p7c(root):
    """#340 P7c: integer textures are read-only storage textures under -gpu,
    never samplers -- D3D12 samples no integer format (and SDL's validation
    refuses SAMPLER on the 8- and 16-bit ones everywhere), so on D3D12 a
    usampler dropped every draw that declared it."""
    inc = root / "engine/shaders/lightgrid.inc"
    t = strip_c_comments(inc.read_text(errors="replace")) if inc.is_file() else ""
    if not re.search(r"#\s*ifdef\s+VULKAN\s*\n\s*layout\s*\(\s*set\s*=\s*2\s*,\s*binding\s*=\s*"
                     r"LIGHTGRID_SET2_SLOT\s*-\s*1\s*\)\s*uniform\s+utexture3D\s+u_lightgrid\s*;", t):
        fail("engine/shaders/lightgrid.inc: under VULKAN u_lightgrid must be a utexture3D at "
             "LIGHTGRID_SET2_SLOT - 1, the read-only storage slot after the samplers (#340 P7c)")
    for st in ("sworld_frag.glsl", "sworld_opaque_frag.glsl", "salias_frag.glsl", "ssao_evaluate_comp.glsl"):
        p = root / "engine/shaders" / st
        s = strip_c_comments(p.read_text(errors="replace")) if p.is_file() else ""
        if not re.search(r"#\s*ifdef\s+VULKAN\s*\n\s*#\s*extension\s+GL_EXT_samplerless_texture_functions"
                         r"\s*:\s*require\s*\n\s*#\s*endif", s):
            fail("engine/shaders/%s: reads an integer texture with texelFetch on a utexture under VULKAN, "
                 "so it must enable GL_EXT_samplerless_texture_functions there (#340 P7c)" % st)
    rr = "engine/h2shared/rg_resource.c"
    ru = squash(body_named(root, rr, "RGT_ReadUsage") or "")
    if "if(!RGT_IsDepth(fmt)&&RGT_FormatClass(fmt)!=RG_SC_FLOAT)returnSDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ" \
            "|SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ;returnSDL_GPU_TEXTUREUSAGE_SAMPLER;" not in ru:
        fail("%s: RGT_ReadUsage must give an integer format both storage reads and no SAMPLER, every "
             "other format SAMPLER (#340 P7c)" % rr)
    ok = squash(body_named(root, rr, "RG_StorageFormatOk") or "")
    if "RGT_ReadUsage(fmt)|RGT_StorageUsage(access)" not in ok:
        fail("%s: RG_StorageFormatOk must ask about the usage the texture is made with (RGT_ReadUsage): "
             "asked with SAMPLER, D3D12 refuses RGBA32UI and the light cluster turns itself off (#340 P7c)" % rr)
    cp = squash(body_named(root, rr, "RGT_CreatePlaceholders") or "")
    if "RGT_MakePlaceholder(i,fmts[c],RGT_ReadUsage(fmts[c]));" not in cp:
        fail("%s: the int / uint placeholders must be made with RGT_ReadUsage, never SAMPLER (#340 P7c)" % rr)
    rf = "engine/h2shared/rg_frame.c"
    rs = squash(body_named(root, rf, "RGF_RecordStage") or "")
    if "RG_Res_StorageRead(s->unit,(rg_textype_t)s->type,(rg_sampclass_t)s->sclass,true,&rot[s->binding])" not in rs:
        fail("%s: RGF_RecordStage must bind a graphics stage's read-only storage textures (#340 P7c)" % rf)
    rp = squash(body_named(root, rf, "RGF_Replay") or "")
    if "if(d->nfrot)SDL_BindGPUFragmentStorageTextures(pass,0,d->frot,d->nfrot);" not in rp or \
       "if(d->nvrot)SDL_BindGPUVertexStorageTextures(pass,0,d->vrot,d->nvrot);" not in rp:
        fail("%s: RGF_Replay must bind the recorded storage textures of both stages (#340 P7c)" % rf)
    sh = strip_c_comments((root / "engine/h2shared/rg_shader.c").read_text(errors="replace"))
    if not re.search(r"if\s*\(\s*s->sclass\s*!=\s*RG_SC_FLOAT\s*\)\s*\{[^}]*integer sampler[^}]*return\s+false\s*;", sh):
        fail("engine/h2shared/rg_shader.c: RG_Reflect must refuse an integer sampler, which SDL_GPU can "
             "never bind (#340 P7c)")


def check_prewarm(root):
    """#340 decision 7: SDL_GPU pipelines made on demand are recorded, and
    the recorded ones made when their program is created."""
    rp = "engine/h2shared/rg_pipeline.c"
    pf = squash(body_named(root, rp, "RG_PipelineFor") or "")
    # The key is made before anything reads it.  body_named strips comments,
    # so a comment left open over this line (as one edit once did, and every
    # draw then read an uninitialised key) fails here, not at the first draw.
    mk = pf.find("if(!RG_MakeKey(&k,prog,prim,layout,tgt))returnNULL;")
    if mk < 0 or any(0 <= pf.find(use) < mk for use in ("RG_KeyHash(", "rg_last_key", "memcmp(&k")):
        fail("%s: RG_PipelineFor must build its key with RG_MakeKey, in live code, before anything reads "
             "it (#340)" % rp)
    if "if(p->pipe)RG_PrewarmRecord(&k,prog);returnp->pipe;" not in pf:
        fail("%s: RG_PipelineFor must record a pipeline it made on demand (and only one that was made) "
             "in the pre-warm list (#340 decision 7)" % rp)
    if "rg_pipes_demand++;" not in pf:
        fail("%s: RG_PipelineFor must count what on-demand pipelines cost, for renderer_status "
             "(#340 decision 7)" % rp)
    init = squash(body_named(root, rp, "RG_Pipeline_Init") or "")
    if not re.search(r"RG_PrewarmLoad\(\);\}?$", init):
        fail("%s: RG_Pipeline_Init must load the list last, after the two fixed layouts are interned "
             "(#340 decision 7)" % rp)
    pc = squash(body_named(root, "engine/h2shared/rg_shader.c", "RG_ProgramCreate") or "")
    if "RG_Pipeline_Prewarm(rg_progs[rg_numprogs-1]);returnp.name;" not in pc:
        fail("engine/h2shared/rg_shader.c: RG_ProgramCreate must pre-warm the program's recorded pipelines, "
             "from rg_progs' own copy, once it is registered (#340 decision 7)")
    st = squash(body_named(root, "engine/h2shared/rg_device.c", "RG_Status") or "")
    if "RG_Pipeline_Status();" not in st:
        fail("engine/h2shared/rg_device.c: renderer_status must print the pipeline line (#340 decision 7)")


def check_p6c(root):
    """#340 P6c: MRT and OIT (r_oit 1 and 2) under -gpu, no MSAA."""
    def code_of(rel):
        p = root / rel
        if not p.is_file():
            fail("%s: missing -- the #340 P6c pins have nothing to read" % rel)
            return None
        return strip_c_comments(p.read_text(errors="replace"))

    pp = "engine/h2shared/gl_postprocess.c"
    if code_of(pp) is None:
        return
    # The five gates are gone: OIT draws under -gpu.
    for fn in ("OIT_BeginTranslucency", "OIT_EndTranslucency", "OIT_Active", "OIT_InitShader"):
        b = body_named(root, pp, fn) or ""
        if not b:
            fail("%s: no %s (#340 P6c)" % (pp, fn))
        elif re.search(r"if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*(?:/\*.*?\*/\s*)?return\b", b, re.S):
            fail("%s: %s returns under -gpu again -- P6c lifted the OIT gates (#340)" % (pp, fn))
    cf = body_named(root, pp, "OIT_CreateFBO") or ""
    # P6c's MSAA refusal is gone: P6e resolves the targets (check_p6e).
    if re.search(r"if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*return\s+false\s*;", cf):
        fail("%s: OIT_CreateFBO refuses -gpu outright again -- P6c lifted that gate (#340)" % pp)
    if not re.search(r"else\s+if\s*\(\s*R_GPU\s*\(\s*\)\s*&&\s*!\s*\(\s*RG_TargetFormatBlends\s*\(\s*GL_R32F\s*\)\s*&&\s*"
                     r"RG_TargetFormatBlends\s*\(\s*GL_RGBA32F\s*\)\s*\)\s*\)\s*\{\s*mboit_available\s*=\s*false\s*;\s*"
                     r'Con_SafePrintf\s*\(\s*"OIT: the device cannot blend into the MBOIT moment targets', cf):
        fail("%s: OIT_CreateFBO must send r_oit 2 to 1, said, when the device cannot blend into R32F or "
             "RGBA32F (optional in Vulkan; RG_TargetFormatBlends counts it) (#340 P6c, top risk 7)" % pp)
    ib = body_named(root, pp, "OIT_InitShader") or ""
    if not re.search(r"#\s*ifdef\s+USE_SDL_GPU\s+if\s*\(\s*!\s*R_GPU\s*\(\s*\)\s*\)\s*#\s*endif\s+"
                     r"oit_resolve_prog_msaa\s*=\s*R_Program_Create\s*\(\s*RPROG_OIT_RESOLVE_MSAA\s*\)", ib):
        fail("%s: OIT_InitShader must not build RPROG_OIT_RESOLVE_MSAA under -gpu: its sampler2DMS can "
             "never be bound (#340 P6c)" % pp)
    # The pass state -gpu builds each OIT pipeline from (the plan's proxies
    # 6-9): GL's own code, pinned here because -gpu's frames rest on it.
    bt = squash(body_named(root, pp, "OIT_BeginTranslucency") or "")
    if bt.count("R_SetDepthMask(false);") != 2:
        fail("%s: OIT_BeginTranslucency must turn depth writes off in both arms (MBOIT's moments, WBOIT): "
             "a translucent that writes depth hides the ones behind it (#340 P6c, proxy 9)" % pp)
    nb = squash(body_named(root, pp, "OIT_NextPass") or "")
    for w in ("R_DrawBuffers(1,&one);", "R_SetDepthMask(false);",
              "R_BindTextureTarget(OIT_MsTextures()?MBOIT_TMU_B0_MS:MBOIT_TMU_B0,textarget,mboit_b0_tex);",
              "R_BindTextureTarget(OIT_MsTextures()?MBOIT_TMU_MOM_MS:MBOIT_TMU_MOM,textarget,mboit_mom_tex);"):
        if w not in nb:
            fail("%s: OIT_NextPass must make `%s`: the composite draws accum alone, reading the moment "
                 "targets (#340 P6c, proxies 5-6)" % (pp, w))
    eb = squash(body_named(root, pp, "OIT_EndTranslucency") or "")
    cull = eb.find("R_SetCull(false);")
    draw = eb.find("R_DrawArrays(GL_TRIANGLES,0,3);")
    vp = eb.find("R_SetViewport(saved_viewport[0],saved_viewport[1],saved_viewport[2],saved_viewport[3]);")
    if not (0 <= cull < draw < vp and "R_GetViewport(saved_viewport);" in eb):
        fail("%s: OIT_EndTranslucency must turn culling off before the resolve's draw and put the saved "
             "viewport back after it (uhexen2-z4r1, uhexen2-osya; #340 P6c, proxies 7-8)" % pp)

    # The pipeline: N colour targets, each its own blend.
    pl = code_of("engine/h2shared/rg_pipeline.c")
    if pl is not None:
        mk = body_named(root, "engine/h2shared/rg_pipeline.c", "RG_MakeKey") or ""
        if not re.search(r"int\s+b\s*=\s*q_min\s*\(\s*i\s*,\s*RP_MAX_BLEND_TARGETS\s*-\s*1\s*\)\s*;\s*"
                         r"k->blend_src\s*\[\s*i\s*\]\s*=\s*s->blend_eff_src\s*\[\s*b\s*\]\s*;\s*"
                         r"k->blend_dst\s*\[\s*i\s*\]\s*=\s*s->blend_eff_dst\s*\[\s*b\s*\]\s*;", mk):
            fail("rg_pipeline.c: RG_MakeKey must key draw buffer i's blend from blend_eff_*[i] (the last "
                 "indexed one past them): WBOIT's revealage blends ZERO, ONE_MINUS_SRC_COLOR beside "
                 "accum's ONE, ONE (#340 P6c)")
        if not re.search(r"k->color_fmt\s*\[\s*i\s*\]\s*=\s*tgt->cfmt\s*\[\s*i\s*\]\s*;", mk):
            fail("rg_pipeline.c: RG_MakeKey must key every colour target's format (#340 P6c)")
        cp = body_named(root, "engine/h2shared/rg_pipeline.c", "RG_CreatePipeline") or ""
        if not re.search(r"for\s*\(\s*i\s*=\s*0\s*;\s*i\s*<\s*k->ncolor\s*;\s*i\+\+\s*\)\s*\{\s*"
                         r"ct\s*\[\s*i\s*\]\s*\.format\s*=\s*\(SDL_GPUTextureFormat\)\s*k->color_fmt\s*\[\s*i\s*\]\s*;", cp) or \
                not re.search(r"RG_BlendFactor\s*\(\s*k->blend_src\s*\[\s*i\s*\]\s*\)", cp) or \
                not re.search(r"RG_BlendFactor\s*\(\s*k->blend_dst\s*\[\s*i\s*\]\s*\)", cp):
            fail("rg_pipeline.c: RG_CreatePipeline must describe each colour target with its own format "
                 "and blend (#340 P6c)")
    ri = code_of("engine/h2shared/rg_internal.h")
    if ri is not None:
        m = re.search(r"#define\s+RG_MAX_COLOR\s+(\d+)", ri)
        if not m or not (2 <= int(m.group(1)) <= 8):
            fail("rg_internal.h: RG_MAX_COLOR must be 2 .. 8: OIT needs 2, SDL_GPU takes 8 (#340 P6c)")
    # The pass: a clear per colour target.
    fr = code_of("engine/h2shared/rg_frame.c")
    if fr is not None:
        es = body_named(root, "engine/h2shared/rg_frame.c", "RGF_EndSegment") or ""
        if not re.search(r"for\s*\(\s*i\s*=\s*0\s*;\s*i\s*<\s*rgf_tgt\.ncolor\s*;\s*i\+\+\s*\)\s*\{\s*"
                         r"ct\s*\[\s*i\s*\]\s*\.texture\s*=\s*rgf_tgt\.color\s*\[\s*i\s*\]\s*;", es) or \
                not re.search(r"if\s*\(\s*rgf_clear_cbits\s*&\s*\(\s*1u\s*<<\s*i\s*\)\s*\)\s*\{\s*"
                              r"ct\s*\[\s*i\s*\]\s*\.load_op\s*=\s*SDL_GPU_LOADOP_CLEAR\s*;\s*"
                              r"ct\s*\[\s*i\s*\]\s*\.clear_color\.r\s*=\s*rgf_clear_rgba\s*\[\s*i\s*\]\s*\[\s*0\s*\]\s*;", es):
            fail("rg_frame.c: RGF_EndSegment must begin each colour target with its own clear: WBOIT clears "
                 "accum to 0 and revealage to 1 (#340 P6c)")
        qc = body_named(root, "engine/h2shared/rg_frame.c", "RGF_QueueClear") or ""
        if not re.search(r"if\s*\(\s*drawbuffer\s*>=\s*0\s*&&\s*rgf_tgt_ok\s*&&\s*drawbuffer\s*>=\s*rgf_tgt\.ncolor\s*\)\s*"
                         r"return\s*;", qc) or \
                not re.search(r"if\s*\(\s*drawbuffer\s*<\s*0\s*\|\|\s*drawbuffer\s*==\s*i\s*\)\s*\{\s*"
                              r"memcpy\s*\(\s*rgf_clear_rgba\s*\[\s*i\s*\]\s*,\s*color\s*,", qc):
            fail("rg_frame.c: RGF_QueueClear must clear glClear's colour into every target and "
                 "glClearBufferfv's into its draw buffer alone, none past the target's (#340 P6c)")
        th = body_named(root, "engine/h2shared/rg_frame.c", "RG_Frame_TargetHolds") or ""
        if not re.search(r"for\s*\(\s*i\s*=\s*0\s*;\s*i\s*<\s*rgf_tgt\.ncolor\s*;\s*i\+\+\s*\)", th):
            fail("rg_frame.c: RG_Frame_TargetHolds must look at every colour target: the second is a "
                 "texture a draw into the pass must not sample (#340 P6c)")
    tg = code_of("engine/h2shared/rg_target.c")
    if tg is not None:
        db = body_named(root, "engine/h2shared/rg_target.c", "RG_DrawBuffers") or ""
        if not re.search(r"if\s*\(\s*bufs\s*\[\s*i\s*\]\s*!=\s*GL_COLOR_ATTACHMENT0\s*\+\s*\(GLenum\)\s*i\s*\)\s*break\s*;", db) or \
                not re.search(r"if\s*\(\s*n\s*>=\s*1\s*&&\s*n\s*<=\s*RG_MAX_COLOR\s*&&\s*i\s*==\s*n\s*\)", db):
            fail("rg_target.c: RG_DrawBuffers must take GL_COLOR_ATTACHMENT0 .. n-1 in order, n up to "
                 "RG_MAX_COLOR, and refuse anything else (#340 P6c)")
    # The device is asked what it blends into.
    dv = code_of("engine/h2shared/rg_device.c")
    if dv is not None:
        if not re.search(r"#define\s+RGV_BLEND\s+0x00000100u", dv) or \
                not re.search(r"if\s*\(\s*fp\.optimal\s*&\s*RGV_BLEND\s*\)", dv):
            fail("rg_device.c: the blend probe must read optimal-tiling "
                 "VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT (0x100) (#340 P6c)")
        for fmt, vk in (("R32_FLOAT", 100), ("R32G32B32A32_FLOAT", 109)):
            if not re.search(r"\{\s*SDL_GPU_TEXTUREFORMAT_%s\s*,\s*%d\s*\}" % (fmt, vk), dv):
                fail("rg_device.c: RGV_BLEND_FORMATS must ask about %s (VkFormat %d) (#340 P6c)" % (fmt, vk))
        if not re.search(r'"\[RENDERER\] SDL_GPU P6[c-z]: ', dv):
            fail("rg_device.c: the renderer_status phase line must read P6c or later (#340 P6c)")


def squash(s):
    return re.sub(r"\s+", "", s)


# PP_NeedsPostProcess's one -gpu arm (#340 P6d): MSAA raises the chain,
# framebuffer 0 being single-sample under -gpu.
P6D_NEEDS_PP = (r"#\s*ifdef\s+USE_SDL_GPU\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*&&\s*PP_SceneSamples\s*\(\s*\)\s*>\s*1"
                r"\s*\)\s*return\s+true\s*;\s*#\s*endif")


def check_p6h(root):
    """#340 P6h: RGF_RecordStage reuses a stage's last sampler resolution while
    rg_bind_gen, the segment and the target are unchanged.  The memo is only as
    good as its invalidation, so every writer of what RG_Res_ForDraw reads must
    bump rg_bind_gen: pinned per function, and a scan of rg_resource.c fails
    any function that writes that state and bumps nothing."""
    rr, rf, rs, rd, ri = ("engine/h2shared/rg_resource.c", "engine/h2shared/rg_frame.c", "engine/h2shared/rg_shader.c",
                          "engine/h2shared/rg_device.c", "engine/h2shared/rg_internal.h")
    for rel in (rr, rf, rs, rd, ri):
        if not (root / rel).is_file():
            fail("%s: missing -- the #340 P6h pins have nothing to read" % rel)
            return

    def body(rel, name):
        return squash(body_named(root, rel, name) or "")

    hdr = (root / ri).read_text(errors="replace")
    if "extern unsigned int rg_bind_gen;" not in hdr or "#define RG_BIND_CHANGED()\t(rg_bind_gen++)" not in hdr:
        fail("%s: rg_bind_gen and RG_BIND_CHANGED () must be declared (#340 P6h)" % ri)
    if "rg_unhandled_calls++;" not in body(rd, "RG_NoteUnhandled"):
        fail("%s: RG_NoteUnhandled must count every call: the memo never skips a noted resolution (#340 P6h)" % rd)

    # Each writer, and what must hold of its bump.
    for rel, fn, piece, why in (
            (rr, "RG_BindTexture", "if(rgt_units[unit][type]!=tex){rgt_units[unit][type]=tex;RG_BIND_CHANGED();}",
             "a unit bound to another texture (and only then: the world rebinds the same one per chain)"),
            (rr, "RG_DeleteTextures", "RG_BIND_CHANGED();", "a texture deleted (its units are cleared)"),
            (rr, "RG_TexImage", "RG_BIND_CHANGED();", "a texture (re)defined: type, format, levels"),
            (rr, "RG_TexParameter", "RG_BIND_CHANGED();", "sampler state or the compare mode"),
            (rr, "RG_Res_TargetOnly", "RG_BIND_CHANGED();", "a texture made target-only"),
            (rr, "RGT_Retire", "RG_BIND_CHANGED();", "an SDL texture released"),
            (rr, "RGT_AddStorage", "RG_BIND_CHANGED();", "a texture re-created with storage usage"),
            (rr, "RGT_Realize", "RG_BIND_CHANGED();t->tex=SDL_CreateGPUTexture(rg_dev,&ci);",
             "a texture's SDL object made, or failed"),
            (rr, "RGT_MakePlaceholder", "RG_BIND_CHANGED();tex=SDL_CreateGPUTexture(rg_dev,&ci);",
             "a placeholder a draw may resolve to"),
            (rs, "RG_ProgramCreate", "RG_BIND_CHANGED();", "a stage at an address a freed one had"),
            (rs, "RG_ProgramSamplerUnit",
             "if(!strcmp(p->stage[s].samplers[i].name,name)&&p->stage[s].samplers[i].unit!=(Uint8)unit)"
             "{p->stage[s].samplers[i].unit=(Uint8)unit;RG_BIND_CHANGED();}",
             "a program sampler pointed at another unit")):
        if piece not in body(rel, fn):
            fail("%s: %s must bump rg_bind_gen -- %s (#340 P6h)" % (rel, fn, why))

    # The scan: a function in rg_resource.c that writes a unit binding, a
    # texture's SDL object, definition, sampler or compare state, and neither
    # bumps nor retires, would let a stale memo bind a dead texture.
    code = strip_c_comments((root / rr).read_text(errors="replace"))
    writes = re.compile(r"rgt_units\s*\[[^]]*\]\s*\[[^]]*\]\s*=[^=]|->\s*(?:tex|sampler|defined|compare_mode|"
                        r"compare_func|min_filter|mag_filter|wrap_[str]|lod_bias|anisotropy|max_level|type|fmt)\s*=[^=]")
    # RGT_Reset initialises a fresh name (RG_GenTextures), which no unit
    # names yet; RGT_Sampler fills t->sampler from the state it caches;
    # RGT_Scratch's textures are compute scratch, never a unit's;
    # RG_Res_ForDraw's writes are its output; RG_BindImageTexture sets an
    # image unit, which no draw's sampler reads (a re-creation it causes is
    # RGT_AddStorage's, which bumps).
    exempt = {"RGT_Reset", "RGT_Sampler", "RGT_Scratch", "RG_Res_ForDraw", "RG_BindImageTexture"}
    for m in re.finditer(r"^(?:static\s+)?[A-Za-z_][\w\s\*]*?\b(\w+)\s*\([^;{]*\)\s*\{", code, re.M):
        name = m.group(1)
        if name in exempt:
            continue
        b = body_named(root, rr, name) or ""
        if writes.search(b) and "RG_BIND_CHANGED" not in b and "RGT_Retire" not in b:
            fail("%s: %s writes state RG_Res_ForDraw reads and bumps no rg_bind_gen: RGF_RecordStage's memo "
                 "would hand a draw stale bindings (#340 P6h)" % (rr, name))

    rec = body(rf, "RGF_RecordStage")
    for piece, why in (
            ("if(st->num_samplers&&!RGF_SamplersFromMemo(st,stage,out,&n))", "the memo is asked first"),
            ("unsignedlongnotes=rg_unhandled_calls;m->st=NULL;", "a resolution starts by dropping the memo"),
            ("if(rg_unhandled_calls==notes){m->st=st;m->gen=rg_bind_gen;m->segment=rgf_segment;m->tgt=rgf_tgt_serial;",
             "kept only when nothing was noted, keyed on all three")):
        if piece not in rec:
            fail("%s: RGF_RecordStage: %s (#340 P6h)" % (rf, why))
    if ("if(m->st!=st||m->gen!=rg_bind_gen||m->segment!=rgf_segment||m->tgt!=rgf_tgt_serial)returnfalse;"
            not in body(rf, "RGF_SamplersFromMemo")):
        fail("%s: RGF_SamplersFromMemo must match the stage, generation, segment and target (#340 P6h)" % rf)
    if "rgf_tgt_serial++;" not in body(rf, "RGF_ResolveTarget"):
        fail("%s: RGF_ResolveTarget must bump the target serial the memo keys on (#340 P6h)" % rf)

    # Round 2: a multi-draw is one recorded draw and a run list.
    rg = body(rf, "RG_DrawIndexed")
    if rg != "{Uint32ibn,isz;RGF_DrawIndexed(mode,count,type,indices,instances,&ibn,&isz);":
        fail("%s: RG_DrawIndexed must be RGF_DrawIndexed and nothing else (#340 P6h)" % rf)
    md = body(rf, "RG_MultiDrawIndexed")
    for piece, why in (
            ("if(counts[i]<=0)continue;", "an empty run draws nothing, as GL's"),
            ("if(d&&seg==rgf_segment&&at==rgf_numdraws-1&&rgf_numruns<RGF_MAX_RUNS&&(uintptr_t)offsets[i]%isz==0)",
             "a run joins only the segment's last draw, made by this call, while the list has room and the "
             "offset is a whole index"),
            ("if((Uint64)first+(Uint64)counts[i]>ibn){RG_NoteUnhandled(\"indexeddrawpasttheendofitselement"
             "buffer(dropped)\");rgf_dropped++;continue;}", "each run is checked against the element buffer"),
            ("if(!d->nruns)d->run0=(Uint32)rgf_numruns;", "the draw's runs start where the list is"),
            ("nd=RGF_DrawIndexed(mode,counts[i],type,offsets[i],1,&ibn2,&isz2);if(nd){d=nd;ibn=ibn2;isz=isz2;"
             "seg=rgf_segment;at=rgf_numdraws-1;}",
             "otherwise the run is recorded whole and, if it records a draw, becomes the one later runs join")):
        if piece not in md:
            fail("%s: RG_MultiDrawIndexed: %s (#340 P6h)" % (rf, why))
    rp = body(rf, "RGF_Replay")
    if ("for(k=0;k<(int)d->nruns;k++)SDL_DrawGPUIndexedPrimitives(pass,rgf_runs[d->run0+k].count,d->instances,"
            "rgf_runs[d->run0+k].first,0,0);") not in rp:
        fail("%s: RGF_Replay must draw a multi-draw's runs after its own, with its state (#340 P6h)" % rf)
    # Round 3: a draw's runs are one indirect draw of nruns commands, which
    # the copy pass writes from rgf_runs; the loop is the fallback only.
    if ("if(d->nruns&&rgf_runs_indirect){SDL_DrawGPUIndexedPrimitivesIndirect(pass,rgf_runbuf,"
            "d->run0*RGF_RUN_CMD_BYTES,d->nruns);") not in rp:
        fail("%s: RGF_Replay must draw a multi-draw's runs as one indirect draw when they were uploaded "
             "(#340 P6h round 3)" % rf)
    cp = body(rf, "RGF_CopyPass")
    for piece, why in (
            ("rgf_runs_indirect=false;", "every copy pass starts with no runs uploaded"),
            ("cmd[0]=rgf_runs[i].count;cmd[1]=1;cmd[2]=rgf_runs[i].first;cmd[3]=0;cmd[4]=0;",
             "each run is an SDL_GPUIndexedIndirectDrawCommand: count, one instance, first index"),
            ("SDL_UploadToGPUBuffer(copy,&src,&dst,true);rgf_runs_indirect=true;",
             "the commands are uploaded cycled, and only then marked usable")):
        if piece not in cp:
            fail("%s: RGF_CopyPass: %s (#340 P6h round 3)" % (rf, why))
    if "rgf_numruns=0;" not in body(rf, "RGF_ResetSegment"):
        fail("%s: RGF_ResetSegment must empty the run list with the segment (#340 P6h)" % rf)
    code_rf = (root / rf).read_text(errors="replace")
    zi, ri = code_rf.find("RGD_ZERO_END: nothing below is cleared"), code_rf.find("Uint32\t\t\t\trun0, nruns;")
    if ri < 0 or zi < 0 or ri > zi:
        fail("%s: rgdraw_t's run0 and nruns must sit above RGD_ZERO_END: a new record has none (#340 P6h)" % rf)
    rs_ = "engine/hexen2/gl_rsurf.c"
    fb = squash(body_named(root, rs_, "DrawTextureChains_FlushBatch") or "")
    if ("#ifndefUSE_GLESR_MultiDrawElements(GL_TRIANGLES,fb_counts,GL_UNSIGNED_INT,fb_offsets,fb_nruns);#else"
            not in fb or "R_DrawElements(GL_TRIANGLES," in fb.split("#ifndefUSE_GLES")[0]):
        fail("%s: DrawTextureChains_FlushBatch must collect its runs and issue them as one multi-draw (a loop "
             "on the ES tier) (#340 P6h)" % rs_)
    if "if(batch_count>DTC_FLUSH_MAX)Sys_Error(" not in fb:
        fail("%s: DrawTextureChains_FlushBatch must refuse a batch past its run arrays (#340 P6h)" % rs_)


def check_p6e(root):
    """#340 P6e: OIT under MSAA on -gpu.  SDL_GPU samples no multisampled
    texture, so the four OIT targets are multisampled renderbuffers there,
    each resolved into its 1x texture before anything reads it, and the 1x
    readers run unchanged."""
    pp, rd, ph = "engine/h2shared/gl_postprocess.c", "engine/h2shared/rg_device.c", "engine/h2shared/gl_postprocess.h"
    for rel in (pp, rd, ph):
        if not (root / rel).is_file():
            fail("%s: missing -- the #340 P6e pins have nothing to read" % rel)
            return
    code = strip_c_comments((root / pp).read_text(errors="replace"))

    def body(name):
        return squash(body_named(root, pp, name) or "")

    if "unavailable with MSAA under -gpu" in code:
        fail("%s: OIT under -gpu MSAA is refused again -- P6e resolves the targets instead (#340)" % pp)
    if not re.search(r"enum\s*\{\s*OIT_RB_ACCUM\s*,\s*OIT_RB_REVEAL\s*,\s*OIT_RB_B0\s*,\s*OIT_RB_MOM\s*,\s*"
                     r"OIT_NUM_RB\s*\}", code):
        fail("%s: the -gpu MSAA OIT targets are indexed OIT_RB_ACCUM, _REVEAL, _B0, _MOM (#340 P6e)" % pp)

    ms = body("OIT_MsTextures")
    if ms != "{#ifdefUSE_SDL_GPUif(oit_gpu_resolve)returnfalse;#endifreturnoit_samples>1;":
        fail("%s: OIT_MsTextures must be oit_samples > 1, false while the -gpu resolve is in use: the "
             "readers see 1x textures there (#340 P6e)" % pp)
    # Every reader picks its target, sampler units and program by it, never by oit_samples.
    for fn in ("OIT_NextPass", "OIT_EndTranslucency", "OIT_BeginTranslucency"):
        b = body(fn)
        if "oit_samples" in b:
            fail("%s: %s must choose MS or 1x by OIT_MsTextures (), not oit_samples: under -gpu MSAA the "
                 "readers see the 1x resolves (#340 P6e)" % (pp, fn))

    cf = body("OIT_CreateFBO")
    if "oit_gpu_resolve=R_GPU()&&oit_samples>1;" not in cf:
        fail("%s: OIT_CreateFBO must take the resolve path exactly under -gpu at samples > 1 (#340 P6e)" % pp)
    i_set = cf.find("oit_gpu_resolve=R_GPU()")
    i_tgt = cf.find("textarget=OIT_MsTextures()?GL_TEXTURE_2D_MULTISAMPLE:GL_TEXTURE_2D;")
    if i_tgt < 0 or i_set < 0 or i_tgt < i_set:
        fail("%s: OIT_CreateFBO must pick textarget by OIT_MsTextures () after it sets oit_gpu_resolve: the "
             "1x textures are the resolves' destinations (#340 P6e)" % pp)
    for k, fmt, tex in (("OIT_RB_ACCUM", "GL_RGBA16F", "oit_accum_tex"),
                        ("OIT_RB_REVEAL", "GL_RGBA16F", "oit_revealage_tex")):
        if "OIT_GpuTarget(%s,%s,width,height,%s)" % (k, fmt, tex) not in cf:
            fail("%s: OIT_CreateFBO must make %s's multisampled target, %s, resolving into %s (#340 P6e)"
                 % (pp, k, fmt, tex))
    if "OIT_GpuTarget(OIT_RB_B0+k,fmts[k],width,height,*texs[k]);" not in cf:
        fail("%s: OIT_CreateFBO must make the moment targets' multisampled pairs too, in their formats "
             "(#340 P6e)" % pp)
    if "mboit_available=(status==GL_FRAMEBUFFER_COMPLETE)&&targets;" not in cf:
        fail("%s: an incomplete moment pair must send r_oit 2 to 1, as an incomplete mboit_fbo does "
             "(#340 P6e)" % pp)
    for att, k in (("GL_COLOR_ATTACHMENT0", "OIT_RB_ACCUM"), ("GL_COLOR_ATTACHMENT1", "OIT_RB_REVEAL")):
        if "R_FramebufferRenderbuffer(GL_FRAMEBUFFER,%s,GL_RENDERBUFFER,oit_ms_rb[%s]);" % (att, k) not in cf:
            fail("%s: oit_fbo's %s must be the multisampled %s under the -gpu resolve (#340 P6e)" % (pp, att, k))

    gt = body("OIT_GpuTarget")
    for piece, why in (
            ("R_RenderbufferStorageMultisample(GL_RENDERBUFFER,oit_samples,fmt,width,height);",
             "the target is multisampled at the scene's count"),
            ("R_FramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,oit_ms_rb[k]);",
             "the read side holds the multisampled target alone"),
            ("R_FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);",
             "the draw side holds the 1x texture alone"),
            ("if(rd!=GL_FRAMEBUFFER_COMPLETE||rs!=GL_FRAMEBUFFER_COMPLETE)", "both sides are checked complete")):
        if piece not in gt:
            fail("%s: OIT_GpuTarget: %s (#340 P6e)" % (pp, why))

    gr = body("OIT_GpuResolve")
    if ("R_BindFramebuffer(GL_READ_FRAMEBUFFER,oit_rd_fbo[k]);R_BindFramebuffer(GL_DRAW_FRAMEBUFFER,oit_rs_fbo[k]);"
            "if(R_BlitFramebuffer(0,0,oit_width,oit_height,0,0,oit_width,oit_height,GL_COLOR_BUFFER_BIT,GL_NEAREST))"
            "oit_gpu_resolves++;elseoit_gpu_resolves_declined++;") not in gr:
        fail("%s: OIT_GpuResolve must blit the whole target, 1:1, read pair to draw pair, and count a declined "
             "resolve (rg_target.c resolves only a whole 1:1 rectangle) (#340 P6e)" % pp)

    nx = body("OIT_NextPass")
    r1, bind = nx.find("OIT_GpuResolve(OIT_RB_B0);OIT_GpuResolve(OIT_RB_MOM);"), nx.find("R_BindTextureTarget(")
    if r1 < 0 or bind < 0 or r1 > bind:
        fail("%s: OIT_NextPass must resolve b0 and the moments before it binds them for the composite pass "
             "(#340 P6e)" % pp)
    if "R_SetOITMode(2,OIT_MsTextures());" not in nx:
        fail("%s: OIT_NextPass must read the moments through the 1x samplers under the -gpu resolve "
             "(#340 P6e)" % pp)

    et = body("OIT_EndTranslucency")
    r2 = et.find("OIT_GpuResolve(OIT_RB_ACCUM);if(!mboit)OIT_GpuResolve(OIT_RB_REVEAL);")
    sc = et.find("R_BindFramebuffer(GL_FRAMEBUFFER,scene_fbo);")
    mb = et.find("mboit_pass=0;")
    if r2 < 0 or sc < 0 or r2 > sc or mb < 0 or r2 < mb:
        fail("%s: OIT_EndTranslucency must resolve accum (and revealage, which r_oit 2 does not read: its b0 "
             "stands in, resolved by OIT_NextPass) after the composite pass ends and before the scene is "
             "bound (#340 P6e)" % pp)
    if "prog=OIT_MsTextures()?oit_resolve_prog_msaa:oit_resolve_prog;" not in et:
        fail("%s: OIT_EndTranslucency must composite the resolves with the 1x program under -gpu (#340 P6e)" % pp)

    dl = body("OIT_DeleteFBO")
    for piece in ("R_DeleteFramebuffers(1,&oit_rd_fbo[k]);", "R_DeleteFramebuffers(1,&oit_rs_fbo[k]);",
                  "R_DeleteRenderbuffers(1,&oit_ms_rb[k]);", "oit_gpu_resolve=false;"):
        if piece not in dl:
            fail("%s: OIT_DeleteFBO must free the -gpu MSAA targets and their pairs: `%s` (#340 P6e)" % (pp, piece))

    if "void OIT_GpuStatus (void);" not in (root / ph).read_text(errors="replace"):
        fail("%s: OIT_GpuStatus must be declared (#340 P6e)" % ph)
    st = squash(body_named(root, rd, "RG_Status") or "")
    if "RG_MsaaStatus();OIT_GpuStatus();" not in st:
        fail("%s: renderer_status must print the OIT resolve line after the MSAA one (#340 P6e)" % rd)


def check_p6d(root):
    """#340 P6d: MSAA under -gpu."""
    def code_of(rel):
        p = root / rel
        if not p.is_file():
            fail("%s: missing -- the #340 P6d pins have nothing to read" % rel)
            return None
        return strip_c_comments(p.read_text(errors="replace"))

    def body(rel, name):
        return body_named(root, rel, name) or ""

    rt, rr, rf = "engine/h2shared/rg_target.c", "engine/h2shared/rg_resource.c", "engine/h2shared/rg_frame.c"
    rp, rd, ri = "engine/h2shared/rg_pipeline.c", "engine/h2shared/rg_device.c", "engine/h2shared/rg_internal.h"
    pp, vid = "engine/h2shared/gl_postprocess.c", "engine/h2shared/gl_vidsdl.c"
    gp, ss = "engine/h2shared/gl_pipeline.c", "engine/h2shared/gl_ssao.c"

    # The seam's real arm (GL's arm is P6a's bare call).
    for rel, fn, gpu, gl in P6D_SEAMS:
        b = body(rel, fn)
        if not b:
            continue
        if squash(gl_arm(b)) + "}" != gl:	# body_named stops before the closing brace
            fail("%s: %s's GL arm must be exactly `%s` (whitespace dropped; #340 P6a)" % (rel, fn, gl))
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", b, re.S)
        if not arm or squash(arm.group(1)) != gpu:
            fail("%s: %s's SDL_GPU arm must be exactly `%s` (whitespace dropped; #340 P6d)" % (rel, fn, gpu))

    # Multisampled storage: the count reaches the texture.
    b = squash(body(rt, "RG_RenderbufferStorageMultisample"))
    ti, to = b.find("RG_TexImage(GL_TEXTURE_2D,r->tex,"), b.find("RG_Res_TargetOnly(r->tex,(int)samples);")
    if ti < 0 or to < ti:
        fail("%s: RG_RenderbufferStorageMultisample must define the hidden texture (RG_TexImage) and then "
             "hand RG_Res_TargetOnly its sample count, `(int) samples` (#340 P6d)" % rt)
    b = squash(body(rr, "RG_Res_TargetOnly"))
    if "n=RGT_SamplesFor(t->fmt,samples);" not in b or b.count("RGT_Retire(t->tex);") != 2 or \
            "t->samples=n;" not in b or not re.search(r"if\(n==0\)\{RG_NoteUnhandled\(", b):
        fail("%s: RG_Res_TargetOnly must round the count up to one the device has for the texture's format "
             "(RGT_SamplesFor), refuse one it has none of (noted, the old texture retired with it), and "
             "re-create the texture when the count changes (#340 P6d)" % rr)
    b = squash(body(rr, "RGT_SamplesFor"))
    if "SDL_GPUTextureSupportsSampleCount(rg_dev,fmt,RG_SampleCount(counts[i]))" not in b or \
            "counts[i]>=want" not in b:
        fail("%s: RGT_SamplesFor must ask SDL_GPUTextureSupportsSampleCount for the smallest of 2/4/8 at "
             "least the count asked (#340 P6d)" % rr)
    b = squash(body(rr, "RGT_Realize"))
    if "ci.sample_count=RG_SampleCount(t->samples);" not in b or "SAMPLECOUNT_1" in b:
        fail("%s: RGT_Realize must make the texture with RG_SampleCount (t->samples) -- a renderbuffer's "
             "samples (#340 P6d)" % rr)
    b = squash(body(rr, "RG_Res_RenderTarget"))
    if "*samples=q_max(t->samples,1);" not in b:
        fail("%s: RG_Res_RenderTarget must return the texture's sample count, 1 for none (#340 P6d)" % rr)

    # The target carries the count, with nothing for the memcmp to trip on.
    h = code_of(ri)
    if h is not None:
        m = re.search(r"typedef struct \{([^{}]*)\} rgtarget_t;", h)
        last = re.findall(r"([^;]+);", m.group(1)) if m else []
        if not last or squash(last[-1]) != "intsamples":
            fail("%s: rgtarget_t's last member must be `int samples` (#340 P6d)" % ri)
        if "COMPILE_TIME_ASSERT(rgtarget_unpadded,sizeof(rgtarget_t)==offsetof(rgtarget_t,samples)+sizeof(int));" \
                not in squash(h):
            fail("%s: rgtarget_t must be pinned free of tail padding: RG_Frame_BindTarget memcmps two of them, "
                 "and padding a struct copy leaves undefined would split segments (#340 P6d)" % ri)
    b = squash(body(rt, "RGTG_Complete"))
    if b.count("if(samples&&s!=samples)returnGL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE;") != 2 or \
            "t.samples=samples?samples:1;" not in b:
        fail("%s: RGTG_Complete must give GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE for a colour or a depth "
             "attachment whose count differs, and the target the count (#340 P6d)" % rt)
    tg = code_of(rt)
    if tg is not None and not re.search(r"#define\s+GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE\s+0x8D56\b", tg):
        fail("%s: GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE needs its 0x8D56 fallback (mingw's headers) (#340 P6d)" % rt)
    if "out->samples=1;" not in squash(body(rf, "RG_Frame_SceneTarget")):
        fail("%s: RG_Frame_SceneTarget must say framebuffer 0 is single-sample, out->samples = 1 (#340 P6d, "
             "Q5)" % rf)

    # The pipeline: keyed, and made, at the target's count.
    pc = code_of(rp)
    if pc is not None:
        k = re.search(r"typedef struct \{([^{}]*)\} rgpipekey_t;", pc)
        if not k or not re.search(r"Uint32\s+samples\s*,\s*a2c\s*;", k.group(1)):
            fail("%s: rgpipekey_t must key the target's samples and alpha to coverage (#340 P6d)" % rp)
    b = squash(body(rp, "RG_MakeKey"))
    if "k->samples=(Uint32)q_max(tgt->samples,1);" not in b or \
            "k->a2c=(s->alpha_to_coverage&&k->samples>1&&k->ncolor)?1:0;" not in b:
        fail("%s: RG_MakeKey must take the target's samples, and alpha to coverage only where it acts "
             "(samples > 1, a colour target) (#340 P6d)" % rp)
    b = squash(body(rp, "RG_CreatePipeline"))
    if "ci.multisample_state.sample_count=RG_SampleCount((int)k->samples);" not in b or \
            "ci.multisample_state.enable_alpha_to_coverage=k->a2c?true:false;" not in b:
        fail("%s: RG_CreatePipeline's multisample_state must be the key's samples and a2c (#340 P6d)" % rp)

    # The resolve.
    b = squash(body(rt, "RGTG_ResolveColor"))
    for want in ("ct.texture=src->color[0];", "ct.load_op=SDL_GPU_LOADOP_LOAD;",
                 "ct.store_op=SDL_GPU_STOREOP_RESOLVE_AND_STORE;", "ct.resolve_texture=dst->color[0];",
                 "ct.cycle=false;", "ct.cycle_resolve_texture=false;",
                 "pass=SDL_BeginGPURenderPass(cmd,&ct,1,NULL);", "RG_Frame_CountResolve();"):
        if want not in b:
            fail("%s: RGTG_ResolveColor must make `%s` -- an empty render pass on the MS texture that loads it "
                 "and stores it resolved, keeping it for EndFrame's second resolve (#340 P6d)" % (rt, want))
    b = squash(body(rt, "RGTG_Resolvable"))
    for want in ("if(dst->samples>1)", "src->cfmt[0]!=dst->cfmt[0]", "src->w!=dst->w", "src->h!=dst->h",
                 "sx1!=src->w", "sy1!=src->h", "dx1!=dst->w", "dy1!=dst->h"):
        if want not in b:
            fail("%s: RGTG_Resolvable must refuse `%s`'s case: SDL_GPU resolves only whole, 1:1, into one "
                 "format (#340 P6d)" % (rt, want))
    b = squash(body(rt, "RG_BlitFramebuffer"))
    pre = b.find("if((mask&GL_COLOR_BUFFER_BIT)&&(src.samples>1||dst.samples>1)&&!RGTG_Resolvable(")
    brk = b.find("cmd=RG_Frame_Break();")
    arm = b.find("if(src.samples>1||dst.samples>1){if(!RGTG_Resolvable(")
    res = b.find("!RGTG_ResolveColor(cmd,&src,&dst))")
    if not (0 <= pre < brk < arm < res):
        fail("%s: RG_BlitFramebuffer must check a multisampled colour blit (RGTG_Resolvable) before "
             "RG_Frame_Break, then resolve it (RGTG_ResolveColor) rather than SDL_BlitGPUTexture (#340 P6d)" % rt)
    b = squash(body(rt, "RGTG_DepthCopyable"))
    if "if(src->samples!=dst->samples||src->samples>1){" not in b:
        fail("%s: RGTG_DepthCopyable must decline a depth blit with a multisampled side: SDL_GPU has no "
             "depth resolve (#340 P6d)" % rt)

    # gl_max_samples is the device's.
    b = squash(body(vid, "GL_Init_NullGL"))
    if "gl_max_samples=RG_MaxSamples();" not in b or "GL_MAX_SAMPLES" in b:
        fail("%s: GL_Init_NullGL must take gl_max_samples from RG_MaxSamples (), not the null table's 0: "
             "the menu's Antialiasing row and PP_SceneSamples' clamp read it (#340 P6d)" % vid)
    dv = code_of(rd)
    if dv is not None:
        for fmt in ("GL_RGBA8", "GL_RGBA16F", "GL_DEPTH24_STENCIL8"):
            if not re.search(r"\{\s*%s\s*," % fmt, dv):
                fail("%s: RGV_MSAA_FORMATS must ask about %s, a format of the MSAA scene (#340 P6d)" % (rd, fmt))
        if not re.search(r'"\[RENDERER\] SDL_GPU P6[d-z]: ', dv):
            fail("%s: the renderer_status phase line must read P6d or later (#340 P6d)" % rd)
    b = squash(body(rd, "RG_MaxSamples"))
    if "RG_SupportedSamples(RGV_MSAA_FORMATS[i].gl,counts[k])==counts[k]" not in b or \
            "if(RG_MsaaCommon()&(1<<k))rg_max_samples=counts[k];" not in b:
        fail("%s: RG_MaxSamples must be the largest of 2/4/8 every scene format offers (#340 P6d)" % rd)

    # The chain: MSAA raises it under -gpu, and the gate on the count is gone.
    b = body(pp, "PP_NeedsPostProcess")
    if b and not re.search(P6D_NEEDS_PP, b):
        fail("%s: PP_NeedsPostProcess must raise the chain under -gpu when PP_SceneSamples () > 1: framebuffer "
             "0 is single-sample there, so MSAA is the chain's scene FBO (#340 P6d, Q5)" % pp)
    b = squash(body(pp, "PP_SceneSamples"))
    if re.search(r"if\(R_GPU\(\)\)samples=0;", b):
        fail("%s: PP_SceneSamples forces 0 under -gpu again -- P6d lifted that gate (#340)" % pp)

    # vid_fsaamode is counted, never silently dropped.
    b = squash(body(gp, "GL_SetSampleShading"))
    if '#ifdefUSE_SDL_GPUif(R_GPU()){if(frac>0.0f)RG_NoteUnhandled("vid_fsaamode(SDL_GPUhasnosample-rateshading)");return;}#endif' \
            not in b:
        fail("%s: GL_SetSampleShading's -gpu arm must count vid_fsaamode (no sample-rate shading in SDL_GPU) "
             "and return (#340 P6d, Q10)" % gp)
    b = squash(body(pp, "PP_ApplySampleShading"))
    if "if(R_GPU()){if(pp_samples>1&&vid_fsaamode.value>0.0f)GL_SetSampleShading(" not in b:
        fail("%s: PP_ApplySampleShading's -gpu arm must reach GL_SetSampleShading under MSAA with "
             "vid_fsaamode on, so the ask is counted (#340 P6d)" % pp)

    # SSAO steps down under -gpu MSAA, and a declined snapshot stops the pass.
    b = squash(body(ss, "SS_Active"))
    if b and "returnR_SSAO_WantsSceneFBO()&&GL_GetSceneFBO()!=0&&!SS_MsaaHeld();" not in b:
        fail("%s: SS_Active must hold SSAO off under -gpu MSAA (SS_MsaaHeld) (#340 P6d, Q9)" % ss)
    b = squash(body(ss, "SS_MsaaHeld"))
    if "if(R_GPU()&&GL_PostProcess_SceneFBOSamples()>1){ss_msaa_scenes++;" not in b:
        fail("%s: SS_MsaaHeld must count the -gpu MSAA scenes it holds off (#340 P6d)" % ss)
    b = squash(body(ss, "SS_Blit"))
    if "ok=R_BlitFramebuffer(" not in b or "returnok;" not in b:
        fail("%s: SS_Blit must return R_BlitFramebuffer's answer (#340 P6d, Q9)" % ss)
    for fn, fbo in (("R_SSAO_CaptureWorld", "ss_world_fbo"), ("R_SSAO_Apply", "ss_scene_fbo")):
        if "if(!SS_Blit(%s))return;" % fbo not in squash(body(ss, fn)):
            fail("%s: %s must stop when its depth snapshot was not made (#340 P6d)" % (ss, fn))

    # Top risk 4: the existing sweeps keep MSAA off.
    for steps in sorted((root / "tools").glob("sweep-*-gpu.steps")):
        head = "\n".join(l for l in steps.read_text().splitlines() if l.startswith("#"))
        if "-fsaa" not in head:
            fail("%s: its documented command line must pin -fsaa: vid_fsaa 4 is the default, and since P6d "
                 "-gpu draws MSAA at it (#340 P6d, top risk 4)" % steps.relative_to(root))
    s2 = root / "tools/sweep-2d-gpu.steps"
    if s2.is_file():
        lines = [l for l in s2.read_text().splitlines() if "headless-drive.sh script" in l or
                 l.lstrip("# ").startswith("$DATA")]
        if len(re.findall(r"-fsaa 0\b", "\n".join(lines))) < 2:
            fail("tools/sweep-2d-gpu.steps: both documented runs must pin -fsaa 0 (#340 P6d)")


def check_render_targets(root):
    """#340 P4a-2: the post-process chain on SDL_GPU render targets."""
    pp = "engine/h2shared/gl_postprocess.c"
    rt = "engine/h2shared/rg_target.c"
    rr = "engine/h2shared/rg_resource.c"
    rf = "engine/h2shared/rg_frame.c"
    vid = "engine/h2shared/gl_vidsdl.c"

    # The gate is lifted, and bloom has one of its own.
    b = body_named(root, pp, "PP_NeedsPostProcess")
    if b is not None:
        # One -gpu arm since P6d (check_p6d): MSAA raises the chain, framebuffer
        # 0 being single-sample there.  Nothing else may name the backend.
        rest = re.sub(P6D_NEEDS_PP, "", b, count=1)
        if re.search(r"\bR_GPU\b|\bUSE_SDL_GPU\b", rest):
            fail("%s: PP_NeedsPostProcess names the backend -- the chain runs under -gpu since P4a-2; "
                 "what -gpu cannot do yet is gated where it is done (#340 P4a-2); the one arm is P6d's "
                 "MSAA wake" % pp)
        if not re.search(r"\bif\s*\(\s*PP_BloomOn\s*\(\s*\)\s*\)\s*return\s+true\s*;", b):
            fail("%s: PP_NeedsPostProcess must wake the chain for bloom through PP_BloomOn () "
                 "(#340 P4a-2)" % pp)
    b = body_named(root, pp, "PP_BloomOn")
    if b is not None and squash(b).rstrip("}") != squash("{return r_bloom.integer != 0;"):
        fail("%s: PP_BloomOn must be exactly `return r_bloom.integer != 0;` -- bloom runs under -gpu "
             "since P4e, and on GL it must ask what r_bloom.integer asked (#340 P4a-2, P4e)" % pp)
    if (root / pp).is_file():
        code = strip_c_comments((root / pp).read_text(errors="replace"))
        uses = [code.count("\n", 0, m.start()) + 1 for m in re.finditer(r"\br_bloom\s*\.\s*(?:integer|value)\b", code)]
        if len(uses) != 1:
            fail("%s: r_bloom is read at lines %s; only PP_BloomOn may read it, so the wake, the "
                 "pyramid, the passes and the composite agree (#340 P4a-2)"
                 % (pp, ", ".join(map(str, uses)) or "none"))
        if len(re.findall(r"\bPP_BloomOn\s*\(\s*\)", code)) < 5:
            fail("%s: fewer than five callers of PP_BloomOn -- the wake, the pyramid, the passes, the "
                 "composite's texture and its strength each ask it (#340 P4a-2)" % pp)
    b = body_named(root, vid, "GL_Init_NullGL")
    if b is not None:
        if not re.search(r"\bgl_renderer_caps\.postprocess\s*=\s*GL_PostProcess_Available\s*\(\s*\)\s*;", b) \
                or re.search(r"\bgl_renderer_caps\.postprocess\s*=\s*false\b", b):
            fail("%s: GL_Init_NullGL must set gl_renderer_caps.postprocess = GL_PostProcess_Available (), "
                 "not false: the chain runs under -gpu (#340 P4a-2)" % vid)

    # rg_target.c is built.
    cm = (root / "engine/CMakeLists.txt").read_text()
    m = re.search(r"set\s*\(\s*RG_SOURCES\b(.*?)\)", cm, re.S)
    if not m or not re.search(r"\$\{COMMONDIR\}/rg_target\.c\b", m.group(1)):
        fail("engine/CMakeLists.txt: rg_target.c is not in RG_SOURCES -- gl_fbo.c's -gpu arms have "
             "nothing to link (#340 P4a-2)")

    # Complete only for what a render pass takes: never one of two colours.
    b = body_named(root, rt, "RGTG_Complete")
    if b is not None:
        ex = re.search(r"\bif\s*\(\s*RGTG_HasExtra\s*\(\s*f\s*\)\s*\)\s*return\s+GL_FRAMEBUFFER_UNSUPPORTED\s*;", b)
        ok = re.search(r"\breturn\s+GL_FRAMEBUFFER_COMPLETE\s*;", b)
        if not (ex and ok and ex.start() < ok.start()):
            fail("%s: RGTG_Complete must return GL_FRAMEBUFFER_UNSUPPORTED for a colour attachment past "
                 "RG_MAX_COLOR before it can return COMPLETE -- never one silently dropped from the pass "
                 "(#340 P4a-2, P6c)" % rt)
        for asp, usage in ((r"RGTG_Color\s*\(\s*f\s*,\s*i\s*\)", "COLOR_TARGET"), (r"f->depth", "DEPTH_STENCIL_TARGET")):
            if not re.search(r"\bRG_Res_RenderTarget\s*\(\s*%s\s*,\s*SDL_GPU_TEXTUREUSAGE_%s\b" % (asp, usage), b):
                fail("%s: RGTG_Complete must realize the %s attachment through RG_Res_RenderTarget "
                     "with SDL_GPU_TEXTUREUSAGE_%s (#340 P4a-2; every colour attachment since P6c)" % (rt, asp, usage))
    b = body_named(root, rt, "RGTG_Resolve")
    if b is not None and not re.search(r"\bif\s*\(\s*fbo\s*==\s*0\s*\)\s*\{\s*RG_Frame_SceneTarget\s*\(\s*out\s*\)\s*;"
                                       r"\s*return\s+true\s*;", b):
        fail("%s: RGTG_Resolve (RG_Target_Resolve's body) must answer framebuffer 0 with the scene "
             "target (#340 P4a-2)" % rt)
    b = body_named(root, rt, "RG_Target_Resolve")
    if b is not None and not re.search(r"\breturn\s+RGTG_Resolve\s*\(\s*fbo\s*,\s*true\s*,\s*out\s*\)\s*;", b):
        fail("%s: RG_Target_Resolve is the frame's, so the draw side: `return RGTG_Resolve (fbo, true, "
             "out);` (#548)" % rt)
    b = body_named(root, rt, "RG_RenderbufferStorage")
    if b is not None:
        ti = re.search(r"\bRG_TexImage\s*\(", b)
        to = re.search(r"\bRG_Res_TargetOnly\s*\(\s*r->tex\s*,\s*1\s*\)", b)
        if not (ti and to and ti.start() < to.start()):
            fail("%s: RG_RenderbufferStorage must define the hidden texture (RG_TexImage) and then drop "
                 "its SAMPLER (RG_Res_TargetOnly, single-sample: `r->tex, 1`) (#340 P4a-2, P6d)" % rt)
    b = body_named(root, rt, "RG_BlitFramebuffer")
    if b is not None:
        br = re.search(r"\bcmd\s*=\s*RG_Frame_Break\s*\(\s*\)\s*;", b)
        col = re.search(r"\bRGTG_BlitColor\s*\(", b)
        dep = re.search(r"\bRGTG_CopyDepth\s*\(", b)
        pre = re.search(r"\bRGTG_DepthCopyable\s*\(", b)
        if not (pre and br and pre.start() < br.start()):
            fail("%s: RG_BlitFramebuffer must check a depth blit (RGTG_DepthCopyable) before it ends the "
                 "segment -- a declined blit must cost no pass (#340 P4a-2)" % rt)
        if not (br and col and dep and br.end() <= min(col.start(), dep.start())):
            fail("%s: RG_BlitFramebuffer must end the segment (cmd = RG_Frame_Break ()) before the colour "
                 "blit and the depth copy -- the draws so far land first, and into the scene the segment's "
                 "end is its first pass, which the blit then writes over (#340 P4a-2, #548)" % rt)
        if re.search(r"\bRG_Frame_SceneWritten\b", b):
            fail("%s: RG_BlitFramebuffer must not mark the scene written -- RG_Frame_Break already gave it "
                 "its clearing first pass; the call was dead and removed (#548)" % rt)
    b = body_named(root, rt, "RGTG_BlitColor")
    if b is not None:
        flips = re.findall(r"\bSDL_FLIP_(?:VERTICAL|HORIZONTAL)\b", b)
        v = re.search(r"\bif\s*\(\s*sby\s*!=\s*dby\s*\)\s*flip\s*\|=\s*SDL_FLIP_VERTICAL\s*;", b)
        h = re.search(r"\bif\s*\(\s*sbx\s*!=\s*dbx\s*\)\s*flip\s*\|=\s*SDL_FLIP_HORIZONTAL\s*;", b)
        if not (re.search(r"\bSDL_BlitGPUTexture\s*\(\s*cmd\s*,", b) and v and h and len(flips) == 2):
            fail("%s: RGTG_BlitColor must be SDL_BlitGPUTexture with a flip only where GL's rectangles "
                 "run opposite ways -- every render target holds GL's row order (VK_FLIP_Y), so a flip "
                 "of its own turns the 3D upside down (#340 P4a-2)" % rt)
        if not re.search(r"\bSDL_GPU_TEXTUREUSAGE_SAMPLER\b", b):
            fail("%s: RGTG_BlitColor must decline a source without SAMPLER usage (a renderbuffer) -- "
                 "SDL_BlitGPUTexture samples it (#340 P4a-2)" % rt)
    b = body_named(root, rt, "RGTG_CopyDepth")
    c = body_named(root, rt, "RGTG_DepthCopyable")
    if b is not None and c is not None:
        if not (re.search(r"\bSDL_CopyGPUTextureToTexture\s*\(", b) and re.search(r"\bRGTG_DepthCopyable\s*\(", b)
                and re.search(r"\bsrc->dfmt\s*!=\s*dst->dfmt\b", c)
                and re.search(r"\bsx1\s*!=\s*src->w\b", c) and re.search(r"\bdy1\s*!=\s*dst->h\b", c)):
            fail("%s: RGTG_CopyDepth must be SDL_CopyGPUTextureToTexture, declining anything but a whole "
                 "1:1 copy between one format (#340 P4a-2)" % rt)

    # rg_resource.c: formats, the creation clear, the feedback check.
    b = body_named(root, rr, "RGT_Format")
    if b is not None and not re.search(r"\bcase\s+GL_DEPTH24_STENCIL8\s*:\s*\*fmt\s*=\s*RG_Frame_DepthFormat\s*\(\s*\)\s*;", b):
        fail("%s: RGT_Format must map GL_DEPTH24_STENCIL8 to RG_Frame_DepthFormat () -- a depth copy "
             "is between one format, and D24S8 is missing on Apple silicon and AMD (#340 P4a-2)" % rr)
    b = body_named(root, rr, "RGT_Realize")
    if b is not None and not re.search(r"\bt->unwritten\s*=\s*true\s*;", b):
        fail("%s: RGT_Realize must mark a new texture unwritten -- a never-written Vulkan image loads "
             "undefined, where GL gives zeros (#340 P4a-2)" % rr)
    b = body_named(root, rr, "RG_Res_IssueUploads")
    if b is not None and not re.search(r"\bSDL_UploadToGPUTexture\s*\(\s*copy\s*,\s*&src\s*,\s*&dst\s*,\s*false\s*\)\s*;"
                                       r"\s*t->unwritten\s*=\s*false\s*;", b):
        fail("%s: RG_Res_IssueUploads must unmark a texture an upload was issued into -- or its "
             "creation clear wipes the upload (#340 P4a-2)" % rr)
    b = body_named(root, rr, "RG_Res_RenderTarget")
    if b is not None and not re.search(r"\bif\s*\(\s*t->unwritten\s*\)\s*\{.*?\brgt_clears\s*\[\s*rgt_numclears\s*\]\.tex\s*=\s*t->tex\s*;"
                                       r".*?\brgt_numclears\s*\+\+\s*;.*?t->unwritten\s*=\s*false\s*;", b, re.S):
        fail("%s: RG_Res_RenderTarget must queue an unwritten target's one clear (#340 P4a-2)" % rr)
    b = body_named(root, rr, "RG_Res_ForDraw")
    if b is not None:
        # a dispatch's bindings excepted: no render pass is open then (#340 P5d)
        fb = re.search(r"\belse\s+if\s*\(\s*RG_Frame_TargetHolds\s*\(\s*t->tex\s*\)\s*&&\s*"
                       r"!\s*RG_Frame_ComputeBinding\s*\(\s*\)\s*\)", b)
        bind = re.search(r"\bout->texture\s*=\s*t->tex\s*;", b)
        if not (fb and bind and fb.start() < bind.start()):
            fail("%s: RG_Res_ForDraw must bind a placeholder, not a texture the draw renders into "
                 "(RG_Frame_TargetHolds) -- Vulkan faults the feedback GL leaves undefined (#340 P4a-2)" % rr)

    b = body_named(root, rr, "RG_DeleteTextures")
    if b is not None and not (re.search(r"\bRG_Frame_ReleaseTarget\s*\(\s*t->tex\s*\)", b)
                              and re.search(r"\bRG_Target_TextureDeleted\s*\(\s*textures\s*\[\s*i\s*\]\s*\)", b)):
        fail("%s: RG_DeleteTextures must let the draws into the texture land (RG_Frame_ReleaseTarget) and "
             "drop it from every framebuffer (RG_Target_TextureDeleted) -- the name is handed out again "
             "(#340 P4a-2)" % rr)
    b = body_named(root, rr, "RGT_FlushIfRead")
    if b is not None and not re.search(r"\bRG_Frame_TargetHolds\s*\(\s*t->tex\s*\)\s*&&\s*RG_Frame_SegmentWritesTarget\s*\(", b):
        fail("%s: RGT_FlushIfRead must flush for a texture the open segment draws into or clears too "
             "(RG_Frame_SegmentWritesTarget) -- its copy pass runs ahead of the draws and of the load op "
             "that is the clear (#340 P4a-2, #548)" % rr)
    for fn, rx in (("RG_Res_RenderTarget", r"!\s*\(\s*t->tex_usage\s*&\s*usage\s*\)"),
                   ("RG_Res_ForDraw", r"!\s*\(\s*t->tex_usage\s*&\s*SDL_GPU_TEXTUREUSAGE_SAMPLER\s*\)")):
        b = body_named(root, rr, fn)
        if b is not None and (not re.search(rx, b) or re.search(r"\bt->usage\b", b)):
            fail("%s: %s must test the usage the texture was created with (t->tex_usage), not the "
                 "definition's, which a same-size re-definition changes (#340 P4a-2)" % (rr, fn))

    # rg_frame.c: draws go to the current target.
    b = body_named(root, rf, "RGF_EndSegment")
    if b is not None:
        cl = re.search(r"\bRG_Res_ClearTargets\s*\(\s*rgf_cmd\s*\)\s*;", b)
        cp = re.search(r"\bRGF_CopyPass\s*\(\s*\)", b)
        if not (cl and cp and cl.start() < cp.start()):
            fail("%s: RGF_EndSegment must issue the creation clears (RG_Res_ClearTargets) before the copy "
                 "pass -- after it, an upload queued into a new target is cleared away (#340 P4a-2)" % rf)
        if not re.search(r"\bfirst\s*=\s*\(\s*rgf_fbo\s*==\s*0\s*&&\s*!\s*rgf_cleared\s*\)\s*;", b):
            fail("%s: RGF_EndSegment's first-pass clear must be the scene's alone (`first = (rgf_fbo == 0 "
                 "&& !rgf_cleared);`) -- a framebuffer loads what it holds, as GL's does (#340 P4a-2)" % rf)
        if not re.search(r"\bif\s*\(\s*rgf_active\s*&&\s*\(\s*rgf_numdraws\s*\|\|\s*first\s*\|\|\s*rgf_clear_mask\s*\)\s*\)", b):
            fail("%s: RGF_EndSegment must begin the scene's first pass even with nothing drawn or asked for "
                 "(`if (rgf_active && (rgf_numdraws || first || rgf_clear_mask))`) -- a blit into the scene "
                 "relies on RG_Frame_Break having cleared every aspect before it writes (#548)" % rf)
    b = body_named(root, rf, "RGF_QueueClear")	# RG_Clear's body since #340 P6b
    if b is not None:
        rs = re.search(r"\bif\s*\(\s*rgf_tgt_dirty\s*\)\s*RGF_ResolveTarget\s*\(\s*\)\s*;", b)
        mk = re.search(r"\brgf_clear_mask\s*\|=\s*mask\s*;", b)
        if not (rs and mk and rs.start() < mk.start()):
            fail("%s: RG_Clear must resolve a dirty target (`if (rgf_tgt_dirty) RGF_ResolveTarget ();`) "
                 "before it records the clear -- else the clear lands on whatever the target resolves to "
                 "later, and RG_Frame_TargetHolds misses the re-created texture an upload goes into, so "
                 "the clear wipes it (#548)" % rf)
    b = body_named(root, rf, "RGF_BeginDraw")
    if b is not None:
        if not re.search(r"\bRG_PipelineFor\s*\(\s*prog\s*,\s*prim\s*,\s*layout\s*,\s*&rgf_tgt\s*\)", b):
            fail("%s: RGF_BeginDraw must build the pipeline for the current target's formats (&rgf_tgt) -- "
                 "the scene's fail r_hdr's RGBA16F, a colour-only target and OIT's two (#340 P4a-2, P6c)" % rf)
        if re.search(r"\brgf_t[wh]\b", b) or not re.search(r"\bsc_x1\s*=\s*rgf_tgt\.w\s*;\s*sc_y1\s*=\s*rgf_tgt\.h\s*;", b):
            fail("%s: RGF_BeginDraw must clamp the scissor to the current target (rgf_tgt.w / .h), not the "
                 "scene's size (#340 P4a-2)" % rf)
    b = body_named(root, rf, "RG_Frame_Init")
    if b is not None and not re.search(r"usage\s*\[\s*2\s*\]\s*=\s*\{\s*SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET\s*\|"
                                       r"\s*SDL_GPU_TEXTUREUSAGE_SAMPLER\s*,\s*SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET\s*\}", b):
        fail("%s: RG_Frame_Init must try every depth format with SAMPLER usage before any without -- "
             "pp_fbo's depth is the scene's format and is sampled (#340 P4a-2)" % rf)


def check_soft_particles(root):
    """#340 P4b: the soft-particle depth snapshot runs under -gpu."""
    pp = "engine/h2shared/gl_postprocess.c"
    rm = "engine/hexen2/gl_rmain.c"
    b = body_named(root, pp, "GL_SoftDepth_Capture")
    if b is not None:
        if re.search(r"\bif\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*return\b", b):
            fail("%s: GL_SoftDepth_Capture returns under -gpu -- P4b lifted that gate; the copy runs on "
                 "rg_target.c's depth arm (#340 P4b)" % pp)
        init = re.search(r"\bpacked\s*=\s*GL_GetSceneFBO\s*\(\s*\)\s*!=\s*0\s*;", b)
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*\{\s*"
                        r"if\s*\(\s*!\s*RG_DepthSampled\s*\(\s*\)\s*\)\s*return\s*;\s*"
                        r"packed\s*=\s*true\s*;\s*\}\s*#\s*endif", b)
        pick = re.search(r"\bif\s*\(\s*packed\s*\)\s*\{\s*fmt\s*=\s*GL_DEPTH24_STENCIL8\s*;\s*"
                         r"attach\s*=\s*GL_DEPTH_STENCIL_ATTACHMENT\s*;\s*\}\s*"
                         r"else\s*\{\s*fmt\s*=\s*GL_DEPTH_COMPONENT24\s*;\s*attach\s*=\s*GL_DEPTH_ATTACHMENT\s*;\s*\}", b)
        if not (init and arm and pick and init.end() <= arm.start() and arm.end() <= pick.start()):
            fail("%s: GL_SoftDepth_Capture must take `packed = GL_GetSceneFBO () != 0;`, then `#ifdef "
                 "USE_SDL_GPU / if (R_GPU ()) { if (!RG_DepthSampled ()) return; packed = true; } / #endif`, then `if (packed) { fmt = "
                 "GL_DEPTH24_STENCIL8; attach = GL_DEPTH_STENCIL_ATTACHMENT; } else { fmt = "
                 "GL_DEPTH_COMPONENT24; attach = GL_DEPTH_ATTACHMENT; }` -- under -gpu framebuffer 0's "
                 "depth is the scene's format, which GL_DEPTH24_STENCIL8 names, and the depth copy is "
                 "between one format, and a format the device cannot sample takes no snapshot (its "
                 "placeholder reads as the near plane); GL keeps DEPTH_COMPONENT24 for framebuffer 0 "
                 "(#340 P4b)" % pp)
        lab = b.find("blit:")
        tail = b[lab:] if lab >= 0 else ""
        q = re.search(r"\bprev_draw\s*=\s*R_FramebufferBinding\s*\(\s*GL_DRAW_FRAMEBUFFER_BINDING\s*\)\s*;", tail)
        rd = re.search(r"\bR_BindFramebuffer\s*\(\s*GL_READ_FRAMEBUFFER\s*,\s*prev_draw\s*\)\s*;", tail)
        bl = re.search(r"\bsoft_depth_valid\s*=\s*R_BlitFramebuffer\s*\(", tail)
        if not (q and rd and bl and q.start() < rd.start() < bl.start()):
            fail("%s: GL_SoftDepth_Capture's copy must read the framebuffer bound for drawing (`prev_draw "
                 "= R_FramebufferBinding (GL_DRAW_FRAMEBUFFER_BINDING)`, then `R_BindFramebuffer "
                 "(GL_READ_FRAMEBUFFER, prev_draw)`) after `blit:` and before the copy -- pp_fbo when "
                 "the chain is up, framebuffer 0 otherwise (#340 P4b)" % pp)
    # Where it is taken: after the opaque world, before the first translucent.
    if (root / rm).is_file():
        code = strip_c_comments((root / rm).read_text(errors="replace"))
        callers = [(n, code[bb:e]) for n, bb, e in functions(code)
                   if re.search(r"\bGL_SoftDepth_Capture\s*\(", code[bb:e])]
        want = {"R_Mirror": (r"\bR_RenderScene\s*\(\s*\)\s*;", "R_RenderScene ();"),
                "R_RenderView": (r"\bR_DrawWaterSurfaces\s*\(\s*WATER_PHASE_OPAQUE\s*\)\s*;",
                                 "R_DrawWaterSurfaces (WATER_PHASE_OPAQUE);")}
        trans = (r"\bR_DrawParticles\s*\(|\bR_DrawTransEntitiesOnList\s*\(|\bOIT_BeginTranslucency\s*\("
                 r"|\bWATER_PHASE_TRANSLUCENT\b|\bR_DrawAllGlows\s*\(")
        names = sorted(n for n, _ in callers)
        if names != sorted(want):
            fail("%s: GL_SoftDepth_Capture is called from %s; the pin expects R_Mirror and R_RenderView "
                 "(the reflected pass and the view) -- a new caller needs its place pinned (#340 P4b)"
                 % (rm, ", ".join(names) or "nowhere"))
        for name, body in callers:
            if name not in want:
                continue
            caps = list(re.finditer(r"\bGL_SoftDepth_Capture\s*\(", body))
            opaque = [m.end() for m in re.finditer(want[name][0], body)]
            first_t = re.search(trans, body)
            ok = len(caps) == 1 and bool(opaque) and first_t is not None
            ok = ok and opaque[0] <= caps[0].start() < first_t.start()
            if not ok:
                fail("%s: %s must take the snapshot once, after its opaque pass (`%s`) and before its "
                     "first translucent draw -- after them the fade would read the translucents' own "
                     "depth (#340 P4b)" % (rm, name, want[name][1]))
    b = body_named(root, rm, "R_SoftParticleParams")
    if b is not None:
        if re.search(r"\bR_GPU\b|\bUSE_SDL_GPU\b|\brg_\w+", b):
            fail("%s: R_SoftParticleParams names the backend -- one expression covers both, -gpu through "
                 "gl_clipcontrol_able's [0,1] branch (#340 P4b)" % rm)
        if not (re.search(r"\brange\s*=\s*gldepthmax\s*-\s*gldepthmin\s*;", b)
                and re.search(r"\*\s*za\s*=\s*a\s*\*\s*range\s*\+\s*gldepthmin\s*;", b)
                and re.search(r"\*\s*zb\s*=\s*b\s*\*\s*range\s*;", b)
                and re.search(r"\bif\s*\(\s*gl_clipcontrol_able\s*\)", b)):
            fail("%s: R_SoftParticleParams must fold glDepthRange into za / zb (`range = gldepthmax - "
                 "gldepthmin;`, `*za = a * range + gldepthmin;`, `*zb = b * range;`) beside its "
                 "gl_clipcontrol_able branch -- the mirror's reflected pass draws into half the range, "
                 "and the shader feeds raw gl_FragCoord.z (#340 P4b)" % rm)
    sh = root / "engine/shaders/salias_frag.glsl"
    if not sh.is_file():
        fail("engine/shaders/salias_frag.glsl: missing -- the #340 P4b pin has nothing to read")
    else:
        text = strip_c_comments(sh.read_text(errors="replace"))
        # The one VULKAN conditional allowed: the samplerless-texture
        # extension the light grid needs (#340 P7c), which encloses nothing
        # but itself.
        text = re.sub(r"^\s*#\s*ifdef\s+VULKAN\s*\n\s*#\s*extension\s+GL_EXT_samplerless_texture_functions"
                      r"\s*:\s*require\s*\n\s*#\s*endif\s*$", "", text, flags=re.M)
        reads = re.findall(r"\bu_soft_depth\b", text)
        fetch = re.search(r"\btexelFetch\s*\(\s*u_soft_depth\s*,\s*ivec2\s*\(\s*gl_FragCoord\.xy\s*\)\s*,\s*0\s*\)", text)
        cond = any(re.search(r"VULKAN|GL_SPIRV|__VERSION__", t) for t in
                   re.findall(r"^\s*#\s*(?:if|elif).*$", text, re.M))
        if not fetch or len(reads) != 2 or cond:
            fail("engine/shaders/salias_frag.glsl: the snapshot must be declared once and read once, as "
                 "`texelFetch (u_soft_depth, ivec2 (gl_FragCoord.xy), 0)`, under no VULKAN / GL_SPIRV / "
                 "__VERSION__ conditional -- render targets hold GL's rows under -gpu (VK_FLIP_Y), so "
                 "gl_FragCoord addresses the same texel on both backends (#340 P4b)")


def check_screen_warp(root):
    """#340 P4c: the underwater screen warp and motion blur run under -gpu,
    the same code as GL, and the legacy vertex wobble stays the no-chain
    fallback it is on GL."""
    pp = "engine/h2shared/gl_postprocess.c"
    rs = "engine/hexen2/gl_rsurf.c"
    rx_backend = re.compile(r"\bR_GPU\s*\(|\bUSE_SDL_GPU\b|\brg_active\b")
    for name in ("PP_BlitWith3DEffects", "GL_PostProcess_End3D", "PP_Time"):
        b = body_named(root, pp, name)
        if b is not None and rx_backend.search(b):
            fail("%s: %s names the backend -- the 3D-effects pass is one path for GL and -gpu, which "
                 "tools/sweep-warp-gpu.steps compares frame by frame (#340 P4c)" % (pp, name))
    b = body_named(root, pp, "PP_NeedsPostProcess")
    if b is not None:
        for cv in (r"r_waterwarp\.value\s*>\s*0", r'Cvar_VariableValue\s*\(\s*"r_motionblur"\s*\)\s*>\s*0'):
            if not re.search(r"\bif\s*\(\s*%s\s*\)\s*return\s+true\s*;" % cv, b):
                fail("%s: PP_NeedsPostProcess must raise the chain on `%s` alone -- without it "
                     "r_waterwarp falls back to gl_rsurf.c's vertex wobble (#340 P4c)" % (pp, cv))
    if (root / rs).is_file():
        code = strip_c_comments((root / rs).read_text(errors="replace"))
        sites = re.findall(r"r_waterwarp\.integer\s*&&\s*([^)]*\))", code)
        if len(sites) != 3 or any(not re.fullmatch(r"!\s*GL_PostProcess_Active\s*\(\s*\)", s.strip())
                                  for s in sites):
            fail("%s: the legacy underwater wobble must stay `r_waterwarp.integer && "
                 "!GL_PostProcess_Active()` at its three sites (DrawGLWaterPoly, "
                 "DrawGLWaterPolyMTexLM, DrawTextureChains_DrawDeferred), found %r: it is the "
                 "fallback when no chain is up, on either backend (#340 P4c)" % (rs, sites))
        for name in ("DrawGLWaterPoly", "DrawGLWaterPolyMTexLM", "DrawTextureChains_DrawDeferred"):
            b = body_named(root, rs, name)
            if b is not None and rx_backend.search(b):
                fail("%s: %s names the backend; the wobble's fallback is the chain's, not the "
                     "backend's (#340 P4c)" % (rs, name))
    else:
        fail("%s: missing -- the #340 P4c check has nothing to read" % rs)


def check_bloom(root):
    """#340 P4e: bloom and HDR under -gpu."""
    pp = "engine/h2shared/gl_postprocess.c"
    rf = "engine/h2shared/rg_frame.c"
    rb = "engine/h2shared/rg_buffer.c"
    rp = "engine/h2shared/rg_pipeline.c"
    rr = "engine/h2shared/rg_resource.c"
    vid = "engine/h2shared/gl_vidsdl.c"
    ri = "engine/h2shared/rg_internal.h"

    if (root / pp).is_file():
        code = strip_c_comments((root / pp).read_text(errors="replace"))
        if not re.search(r"^static\s+bloom_params_t\s+bloom_params\s*;", code, re.M):
            fail("%s: no `static bloom_params_t bloom_params;` -- the BloomParams mirror -gpu registers "
                 "must outlive the push that fills it (#340 P4e)" % pp)
    b = body_named(root, pp, "PP_PushBloomParams")
    if b is not None:
        fills = [re.search(r"\bbloom_params\.p\[%d\]\s*=\s*%s\s*;" % (i, v), b)
                 for i, v in enumerate(("rcp_w", "rcp_h", "threshold", r"0\.0f"))]
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*\{\s*"
                        r"RG_UniformBlockFlushed\s*\(\s*\"BloomParams\"\s*\)\s*;\s*return\s*;\s*\}\s*#\s*endif", b)
        gl = re.search(r"\bglBufferSubData_fp\s*\(\s*GL_UNIFORM_BUFFER\s*,\s*0\s*,\s*sizeof\s*\(\s*bloom_params\s*\)"
                       r"\s*,\s*&\s*bloom_params\s*\)", b)
        if not (all(fills) and arm and gl and max(f.end() for f in fills) <= arm.start() < gl.start()) \
                or re.search(r"\bRG_NoteUnhandled\b", b):
            fail("%s: PP_PushBloomParams must fill bloom_params.p[0..3] (rcp_w, rcp_h, threshold, 0), then "
                 "`#ifdef USE_SDL_GPU / if (R_GPU ()) { RG_UniformBlockFlushed (\"BloomParams\"); return; } / "
                 "#endif`, then upload the same bytes to bloom_ubo -- a flush before the fill pushes the last "
                 "pass's step and threshold (#340 P4e)" % pp)
    b = body_named(root, pp, "GL_PostProcess_EndFrame")
    if b is not None:
        m = re.search(r"\bif\s*\(\s*PP_BloomOn\s*\(\s*\)\s*&&\s*bloom_fbo\s*\[\s*0\s*\]\s*&&\s*bloom_bright_prog\s*&&"
                      r"\s*bloom_down_prog\s*&&\s*bloom_up_prog\s*\)\s*\{", b)
        if not m:
            fail("%s: GL_PostProcess_EndFrame's bloom block must be `if (PP_BloomOn () && bloom_fbo[0] && "
                 "bloom_bright_prog && bloom_down_prog && bloom_up_prog)` -- PP_InitShader stops at the first "
                 "program that fails, before the VAO and BloomParams exist (#340 P4e)" % pp)
        blk = b[m.end() - 1:stmt_end(b, m.end() - 1)] if m else ""
        draws = [d.start() for d in re.finditer(r"\bR_DrawArrays\s*\(\s*GL_TRIANGLES\s*,\s*0\s*,\s*3\s*\)\s*;", blk)]
        if len(draws) != 3 or len(re.findall(r"\bR_DrawArrays\s*\(", b)) != 3 or re.search(r"\bglDrawArrays", b):
            fail("%s: GL_PostProcess_EndFrame's bloom block must make exactly three `R_DrawArrays "
                 "(GL_TRIANGLES, 0, 3);` (the bright pass, the downsample and the upsample loops) and no "
                 "raw glDrawArrays (#340 P4e)" % pp)
        else:
            prev = 0
            for i, d in enumerate(draws):
                seg = blk[prev:d]
                for what, rx in (("R_SetViewport", r"\bR_SetViewport\s*\(\s*0\s*,\s*0\s*,\s*bloom_w\s*\[\s*i?0?\s*\]\s*,"
                                                    r"\s*bloom_h\s*\[\s*i?0?\s*\]\s*\)"),
                                 ("R_BindFramebuffer", r"\bR_BindFramebuffer\s*\(\s*GL_FRAMEBUFFER\s*,\s*bloom_fbo\s*\["),
                                 ("R_BindTextureSlot (0", r"\bR_BindTextureSlot\s*\(\s*0\s*,"),
                                 ("PP_PushBloomParams", r"\bPP_PushBloomParams\s*\(")):
                    if not re.search(rx, seg):
                        fail("%s: bloom pass %d sets no %s before its R_DrawArrays -- the pyramid level's "
                             "viewport, target, source and parameters are each pass's own (#340 P4e)"
                             % (pp, i + 1, what))
                prev = d
            up = blk[draws[1]:draws[2]]
            on = re.search(r"\bR_SetBlend\s*\(\s*true\s*\)\s*;\s*R_SetBlendFunc\s*\(\s*GL_ONE\s*,\s*GL_ONE\s*\)\s*;", up)
            rest = re.search(r"\bR_SetBlendFunc\s*\(\s*GL_SRC_ALPHA\s*,\s*GL_ONE_MINUS_SRC_ALPHA\s*\)\s*;\s*"
                             r"R_SetBlend\s*\(\s*false\s*\)\s*;", blk[draws[2]:])
            if not (on and rest):
                fail("%s: the bloom upsamples must draw under `R_SetBlend (true); R_SetBlendFunc (GL_ONE, "
                     "GL_ONE);` and put back `R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); "
                     "R_SetBlend (false);` after them -- additive into the level below (#340 P4e, #547)" % pp)
        if re.search(r"\bR_GPU\s*\(|\bUSE_SDL_GPU\b", blk):
            fail("%s: the bloom passes name the backend -- one path, which tools/sweep-bloom-gpu.steps "
                 "compares frame by frame (#340 P4e)" % pp)
    b = body_named(root, pp, "PP_CreateBloomFBOs")
    if b is not None and (re.search(r"\bR_FramebufferRenderbuffer\s*\(|GL_DEPTH", b) or
                          len(re.findall(r"\bR_FramebufferTexture2D\s*\(\s*GL_FRAMEBUFFER\s*,\s*GL_COLOR_ATTACHMENT0\b", b)) != 1):
        fail("%s: PP_CreateBloomFBOs must attach one colour texture per level and no depth: the "
             "pyramid's pipelines are keyed colour-only (#340 P4e)" % pp)

    b = body_named(root, rp, "RG_MakeKey")
    if b is not None and not re.search(
            r"\bif\s*\(\s*depth\s*==\s*SDL_GPU_TEXTUREFORMAT_INVALID\s*\)\s*\{\s*k->depth_test\s*=\s*k->depth_write\s*=\s*0\s*;"
            r"\s*k->depth_func\s*=\s*GL_LESS\s*;\s*\}", b):
        fail("%s: RG_MakeKey must turn the depth test and write off for a target with no depth "
             "(`if (depth == SDL_GPU_TEXTUREFORMAT_INVALID) { k->depth_test = k->depth_write = 0; "
             "k->depth_func = GL_LESS; }`): GL runs none there (#340 P4e)" % rp)
    b = body_named(root, rp, "RG_Pipeline_Init")
    if b is not None and not re.search(
            r"!=\s*RG_VL_IMM\s*\)\s*Sys_Error\s*\([^;]*;\s*memset\s*\(\s*&imm\s*,\s*0\s*,\s*sizeof\s*\(\s*imm\s*\)\s*\)\s*;"
            r"\s*if\s*\(\s*RG_LayoutIntern\s*\(\s*&imm\s*\)\s*!=\s*RG_VL_NONE\s*\)\s*Sys_Error", b):
        fail("%s: RG_Pipeline_Init must intern the empty layout right after the immediate one and check "
             "it is RG_VL_NONE (#340 P4e)" % rp)
    if (root / ri).is_file():
        hdr = strip_c_comments((root / ri).read_text(errors="replace"))
        if not re.search(r"#\s*define\s+RG_VL_IMM\s+0u\b", hdr) or not re.search(r"#\s*define\s+RG_VL_NONE\s+1u\b", hdr):
            fail("%s: RG_VL_IMM must be 0u and RG_VL_NONE 1u, the order RG_Pipeline_Init interns them" % ri)
    b = body_named(root, rf, "RG_DrawArrays")
    if b is None:
        fail("%s: no RG_DrawArrays -- R_DrawArrays's -gpu arm (#340 P4e)" % rf)
    else:
        guard = re.search(r"\bif\s*\(\s*!\s*RG_Buf_Bufferless\s*\(\s*\)\s*\)\s*\{\s*rgf_dropped\+\+\s*;\s*return\s*;\s*\}", b)
        begin = re.search(r"\bd\s*=\s*RGF_BeginDraw\s*\(\s*prog\s*,\s*prim\s*,\s*RG_VL_NONE\s*\)\s*;", b)
        rec = re.search(r"\bd->nvb\s*=\s*0\s*;\s*d->indexed\s*=\s*RGD_ARRAYS\s*;\s*d->first_vertex\s*=\s*\(Uint32\)\s*first\s*;"
                        r"\s*d->count\s*=\s*\(Uint32\)\s*count\s*;\s*RGF_CommitDraw\s*\(\s*d\s*,\s*ps\s*\)\s*;", b)
        if not (guard and begin and rec and guard.end() <= begin.start() < rec.start()):
            fail("%s: RG_DrawArrays must drop (counted) unless RG_Buf_Bufferless (), then record through "
                 "RGF_BeginDraw (prog, prim, RG_VL_NONE) with no vertex buffer, RGD_ARRAYS, the first "
                 "vertex and the count (#340 P4e)" % rf)
    b = body_named(root, rf, "RGF_Replay")
    if b is not None and not (
            re.search(r"\bif\s*\(\s*d->nvb\s*\)\s*SDL_BindGPUVertexBuffers\s*\(", b) and
            re.search(r"\bSDL_DrawGPUPrimitives\s*\(\s*pass\s*,\s*d->count\s*,\s*d->instances\s*,\s*d->first_vertex\s*,\s*0\s*\)", b)):
        fail("%s: RGF_Replay must bind vertex buffers only when the draw has some and draw an array "
             "draw from d->first_vertex (#340 P4e)" % rf)
    b = body_named(root, rb, "RG_Buf_Bufferless")
    if b is None or not re.search(r"\bif\s*\(\s*v->attr\s*\[\s*i\s*\]\.enabled\s*\)", b) or \
            not re.search(r"\(\s*rgb_vao\s*!=\s*0\s*\)\s*\?\s*RGB_Vao\s*\(\s*rgb_vao\s*\)\s*:\s*NULL", b):
        fail("%s: RG_Buf_Bufferless must refuse VAO 0, a VAO SDL_GPU never made, and one with any "
             "attribute enabled (#340 P4e)" % rb)

    b = body_named(root, vid, "GL_Init_NullGL")
    if b is not None:
        on = re.search(r"\bgl_renderer_caps\.float_color_buffer\s*=\s*true\s*;", b)
        init = re.search(r"\bGL_PostProcess_Init\s*\(\s*\)\s*;", b)
        if not (on and init and on.end() <= init.start()):
            fail("%s: GL_Init_NullGL must set gl_renderer_caps.float_color_buffer = true before "
                 "GL_PostProcess_Init () -- r_hdr's RGBA16F targets (#340 P4e)" % vid)
    b = body_named(root, rr, "RGT_Format")
    if b is not None and not re.search(r"\bcase\s+GL_RGBA16F\s*:\s*\*fmt\s*=\s*SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT\s*;", b):
        fail("%s: RGT_Format must map GL_RGBA16F to SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT -- an 8-bit "
             "target clips r_hdr's overbright scene (#340 P4e)" % rr)


# The compute seams (#340 P5a-1): gl_compute.c's, whitespace dropped.  Each
# entry: (parameters, the GL arm, the SDL_GPU arm as a regex).  Since P5a-2
# each SDL_GPU arm is the backend call of the seam's name.
COMPUTE_SEAMS = {
    "R_DispatchCompute": ("groups_x,groups_y,groups_z",
                          "{glDispatchCompute_fp(groups_x,groups_y,groups_z);}",
                          r"if\(R_GPU\(\)\)\{RG_DispatchCompute\(groups_x,groups_y,groups_z\);return;\}"),
    "R_MemoryBarrier": ("barriers", "{glMemoryBarrier_fp(barriers);}",
                        r"if\(R_GPU\(\)\)\{RG_MemoryBarrier\(barriers\);return;\}"),
    "R_DeleteProgram": ("program", "{glDeleteProgram_fp(program);}",
                        r"if\(R_GPU\(\)\)\{RG_ProgramDelete\(program\);return;\}"),
    "R_MaxStorageBindings": ("", "{GLintn=0;glGetIntegerv_fp(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS,&n);"
                                 "return(int)n;}",
                             r"if\(R_GPU\(\)\)\{returnRG_MaxStorageBindings\(\);\}"),
    "R_ReadBuffer": ("target,offset,size,data",
                     "{if(!glGetBufferSubData_fp)returnfalse;"
                     "glGetBufferSubData_fp(target,offset,size,data);returntrue;}",
                     r"if\(R_GPU\(\)\)\{returnRG_ReadBuffer\(target,offset,size,data\);\}"),
    "R_ReadTexImage": ("target,texture,level,format,type,pixels",
                       "{if(!glGetTexImage_fp)returnfalse;R_BindTextureForEdit(target,texture);"
                       "glGetTexImage_fp(target,level,format,type,pixels);"
                       "R_BindTextureForEdit(target,0);returntrue;}",
                       r"if\(R_GPU\(\)\)\{returnRG_ReadTexture\(target,texture,level,format,type,pixels\);\}"),
    "R_StorageFormatOk": ("internalformat,target,access",
                          "{(void)internalformat;(void)target;(void)access;returntrue;}",
                          r"if\(R_GPU\(\)\)\{returnRG_StorageFormatOk\(internalformat,target,access\);\}"),
}
# Where the compute passes live: the whole of each file, or the functions named.
COMPUTE_FILES = {
    "engine/h2shared/gl_lightcluster.c": None,
    "engine/h2shared/gl_worldcull.c": None,
    "engine/h2shared/gl_ssao.c": None,
    "engine/h2shared/gl_postprocess.c": {"PP_BuildPaletteLUT_GPU", "PP_FreePaletteGPU", "PP_LutCheck_f"},
}
# Each file's dispatches in source order, each followed at once by its
# barrier: (the dispatch's groups, the barrier's bits), whitespace dropped.  A
# dispatch lost in the routing is a pass that silently stops running, a bit
# lost a pass that reads stale data (cull_mark's GL_COMMAND_BARRIER_BIT is
# what the indirect draw waits on); P5a-2 turns each barrier into a pass
# boundary, so the pairing is what it reads.
COMPUTE_DISPATCHES = {
    "engine/h2shared/gl_postprocess.c": [		# the softemu palette LUT
        ("PP_LUT_DIM/8,PP_LUT_DIM/8,PP_LUT_DIM/4", "GL_TEXTURE_FETCH_BARRIER_BIT")],
    "engine/h2shared/gl_lightcluster.c": [		# the froxel grid
        ("LIGHT_TILES_X/8,LIGHT_TILES_Y/8,LIGHT_TILES_Z",
         "GL_TEXTURE_FETCH_BARRIER_BIT|GL_SHADER_IMAGE_ACCESS_BARRIER_BIT")],
    "engine/h2shared/gl_worldcull.c": [		# hiz_copy, hiz_reduce, cull_clear, cull_mark
        ("(scene_w+7)/8,(scene_h+7)/8,1", "GL_TEXTURE_FETCH_BARRIER_BIT|GL_SHADER_IMAGE_ACCESS_BARRIER_BIT"),
        ("(dst_w+7)/8,(dst_h+7)/8,1", "GL_TEXTURE_FETCH_BARRIER_BIT|GL_SHADER_IMAGE_ACCESS_BARRIER_BIT"),
        ("(cull_num_buckets+63)/64,1,1", "GL_SHADER_STORAGE_BARRIER_BIT"),
        ("(cull_num_marksurfs+63)/64,1,1",
         "GL_COMMAND_BARRIER_BIT|GL_ELEMENT_ARRAY_BARRIER_BIT|GL_SHADER_STORAGE_BARRIER_BIT")],
    "engine/h2shared/gl_ssao.c": [			# prepare, mip, evaluate, filter x2 (the composite draws)
        ("(ss_aow+7)/8,(ss_aoh+7)/8,1", "GL_SHADER_IMAGE_ACCESS_BARRIER_BIT"),
        ("(ss_aow+15)/16,(ss_aoh+15)/16,1", "GL_TEXTURE_FETCH_BARRIER_BIT|GL_SHADER_IMAGE_ACCESS_BARRIER_BIT"),
        ("(ss_aow+7)/8,(ss_aoh+7)/8,1", "GL_TEXTURE_FETCH_BARRIER_BIT|GL_SHADER_IMAGE_ACCESS_BARRIER_BIT"),
        ("(ss_aow+15)/16,(ss_aoh+7)/8,1", "GL_TEXTURE_FETCH_BARRIER_BIT|GL_SHADER_IMAGE_ACCESS_BARRIER_BIT"),
        ("(ss_aow+15)/16,(ss_aoh+7)/8,1", "GL_TEXTURE_FETCH_BARRIER_BIT")],
}
# The storage-format probes, each ahead of what it guards: (file, function,
# the probe whitespace dropped, what it must precede or None).  True on GL;
# under -gpu, from P5a-2, the probe is what holds a pass off on a device
# without the format (decision 12), so losing one is a pass run on a format
# the device cannot write.
COMPUTE_FORMATS = (
    ("engine/h2shared/gl_postprocess.c", "PP_BuildPaletteLUT_GPU",
     "R_StorageFormatOk(GL_RGBA8,GL_TEXTURE_3D,GL_WRITE_ONLY)", r"\bR_Program_Create\s*\("),
    ("engine/h2shared/gl_lightcluster.c", "R_LightCluster_Build",
     "R_StorageFormatOk(GL_RGBA32UI,GL_TEXTURE_3D,GL_WRITE_ONLY)", r"\bR_Program_Create\s*\("),
    ("engine/h2shared/gl_worldcull.c", "R_HiZ_EnsureResources",
     "R_StorageFormatOk(GL_R32F,GL_TEXTURE_2D,GL_WRITE_ONLY)", r"\bR_Program_Create\s*\("),
    ("engine/h2shared/gl_ssao.c", "SS_DeviceWhy",
     "R_StorageFormatOk(GL_RG16F,GL_TEXTURE_2D,GL_READ_WRITE)", None),
    ("engine/h2shared/gl_ssao.c", "SS_DeviceWhy",
     "R_StorageFormatOk(GL_R8,GL_TEXTURE_2D,GL_WRITE_ONLY)", None),
    ("engine/h2shared/gl_ssao.c", "SS_DeviceWhy",
     "R_StorageFormatOk(GL_R32UI,GL_TEXTURE_2D,GL_READ_WRITE)", None),
)
# The buffers each compute file makes (check_compute holds each to
# gen, bind, fill).
COMPUTE_BUFFERS = {
    "engine/h2shared/gl_lightcluster.c": ["lc_ssbo"],
    "engine/h2shared/gl_worldcull.c": ["cull_surf_ssbo", "cull_marksurf_ssbo", "cull_indirect_buf",
                                       "cull_src_ibo", "cull_dst_ibo", "cull_dedup_ssbo", "cull_stats_ssbo"],
    "engine/h2shared/gl_ssao.c": ["ss_ubo"],
}
# Binds a routed call reads through, each right before it in its function:
# (file, function, the bind, the call it precedes), whitespace dropped.
COMPUTE_BINDS = (
    ("engine/h2shared/gl_worldcull.c", "R_DispatchWorldCull",
     "GL_BindBuffer(GL_SHADER_STORAGE_BUFFER,cull_stats_ssbo);", "if(R_ReadBuffer(GL_SHADER_STORAGE_BUFFER,"),
    ("engine/h2shared/gl_worldcull.c", "R_DrawWorldCulled",
     "R_BindVertexArray(world_vao);GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER,cull_dst_ibo);",
     "R_VertexAttrib4f(ATTR_COLOR,"),
    ("engine/h2shared/gl_worldcull.c", "R_DrawWorldCulled",
     "GL_BindBuffer(GL_DRAW_INDIRECT_BUFFER,cull_indirect_buf);", "for(i=0;i<cull_num_buckets;i++)"),
)
# The gates each pass keeps under -gpu: (file, function, regex, what it must
# precede, why).  Each sub-phase of P5 lifted its blanket gate, and what is
# left holds the pass off on a device that cannot run it.
COMPUTE_GATES = (
    ("engine/h2shared/gl_postprocess.c", "PP_BuildPaletteLUT_GPU",
     r"if\s*\(\s*!\s*gl_renderer_caps\.compute_shaders\s*\|\|[^)]*\)\s*return\s+false\s*;",
     r"\bR_Program_Create\s*\(|\bR_DispatchCompute\s*\(",
     "the palette LUT: a GL without compute (and -gpu before P5a-2) takes the CPU builder"),
    ("engine/h2shared/gl_worldcull.c", "R_HiZ_Available",
     r"\s*#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*&&\s*!\s*RG_DepthSampled\s*\(\s*\)\s*\)"
     r"\s*return\s+false\s*;\s*#\s*endif", r"\breturn\s*\(",
     "Hi-Z off under -gpu only where the scene depth cannot be sampled (P5d): a placeholder seeds a "
     "pyramid that culls nothing"),
    ("engine/h2shared/gl_ssao.c", "SS_DeviceWhy",
     r"\s*#\s*ifdef\s+USE_SDL_GPU\s*\n\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*&&\s*!\s*RG_DepthSampled\s*\(\s*\)\s*\)"
     r"\s*ss_unsupported\s*=", r"\bR_StorageFormatOk\s*\(",
     "SSAO off under -gpu only on a device that cannot sample the scene depth or lacks a storage format "
     "(P5e): the snapshots would read as placeholders"),
)


def check_compute(root):
    """#340 P5a-1: the compute passes name no GL entry point; the seams' GL
    arms are the bare calls; nothing they route is reachable under -gpu."""
    rel = "engine/h2shared/gl_compute.c"
    path = root / rel
    if not path.is_file():
        fail("%s: missing -- the #340 P5a-1 compute seam" % rel)
        return
    raw = path.read_text(errors="replace")
    code = strip_c_comments(raw)
    heads = {m.group(1): m.group(2) for m in
             re.finditer(r"^\w[\w \t\*]*?\b(R_\w+)\s*\(([^;{}]*)\)\s*\{", code, re.M)}
    bodies = {n: code[b:e + 1] for n, b, e in functions(code)}
    for fn, (params, gl, arm_rx) in COMPUTE_SEAMS.items():
        if fn not in bodies or fn not in heads:
            fail("%s: no %s -- gl_compute.h's seam is gone" % (rel, fn))
            continue
        got = [re.findall(r"\w+", a)[-1] for a in heads[fn].split(",") if a.strip() and a.strip() != "void"]
        if ",".join(got) != params:
            fail("%s: %s takes (%s), the seam is (%s)" % (rel, fn, ",".join(got), params))
        g = re.sub(r"\s+", "", gl_arm(bodies[fn]))
        if g != gl:
            fail("%s: %s's GL arm must be exactly the bare call, its parameters in order: want `%s`, "
                 "found `%s` (whitespace dropped; #340 P5a-1)" % (rel, fn, gl, g))
        m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", bodies[fn], re.S)
        a = re.sub(r"\s+(?=[^\"]*(?:\"[^\"]*\"[^\"]*)*$)", "", m.group(1)) if m else ""
        if not re.fullmatch(arm_rx, a):
            fail("%s: %s's SDL_GPU arm must be `%s` (#340 P5a-1, P5a-2), found `%s`" % (rel, fn, arm_rx, a))
    extra = set(heads) - set(COMPUTE_SEAMS)
    if extra:
        fail("%s: %s not in COMPUTE_SEAMS -- pin its arms" % (rel, ", ".join(sorted(extra))))
    # all of it desktop-only: the ES tier has no compute entry points
    g = re.search(r"^#\s*ifndef\s+USE_GLES\s*$", code, re.M)
    at = [code.index(bodies[f]) for f in bodies]
    if not g or not at or min(at) < g.end() or code.rfind("#endif") < max(at):
        fail("%s: every seam must sit inside `#ifndef USE_GLES` -- the ES tier has no compute (#340 P5a-1)" % rel)
    hdr = strip_c_comments((root / "engine/h2shared/gl_compute.h").read_text(errors="replace"))
    if not re.search(r"#\s*ifndef\s+USE_GLES\b(?:(?!#\s*endif).)*\bR_DispatchCompute\b.*?R_StorageFormatOk\b"
                     r"(?:(?!#\s*if).)*#\s*endif", hdr, re.S):
        fail("engine/h2shared/gl_compute.h: the seams must be declared inside `#ifndef USE_GLES` (#340 P5a-1)")
    cm = (root / "engine/CMakeLists.txt").read_text()
    if not re.search(r"\$\{COMMONDIR\}/gl_fbo\.c\s*\n\s*\$\{COMMONDIR\}/gl_compute\.c\b", cm):
        fail("engine/CMakeLists.txt: gl_compute.c must follow gl_fbo.c in the client's source list (#340 P5a-1)")
    if "engine/h2shared/gl_compute.c" not in SEAMS:
        fail("SEAMS: gl_compute.c is a seam (#340 P5a-1)")

    # The two seams that live beside their siblings.
    b = body_named(root, "engine/h2shared/gl_pipeline.c", "R_GetViewport")
    if b is not None:
        if re.sub(r"\s+", "", gl_arm(b + "}")) != "{glGetIntegerv_fp(GL_VIEWPORT,vp);}":
            fail("gl_pipeline.c: R_GetViewport's GL arm must be exactly `glGetIntegerv_fp (GL_VIEWPORT, vp);` "
                 "(#340 P5a-1)")
        m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", b, re.S)
        if not m or re.sub(r"\s+", "", m.group(1)) != "if(R_GPU()){RG_GetViewport(vp);return;}":
            fail("gl_pipeline.c: R_GetViewport's SDL_GPU arm must be `RG_GetViewport (vp); return;` -- "
                 "the viewport R_SetViewport shadowed (#340 P5a-1)")
    b = body_named(root, "engine/h2shared/rg_frame.c", "RG_GetViewport")
    if b is not None and not re.search(
            r"if\s*\(\s*rgf_vp_set\s*\)\s*\{\s*vp\[0\]\s*=\s*rgf_vp\[0\]\s*;\s*vp\[1\]\s*=\s*rgf_vp\[1\]\s*;\s*"
            r"vp\[2\]\s*=\s*rgf_vp\[2\]\s*;\s*vp\[3\]\s*=\s*rgf_vp\[3\]\s*;\s*return\s*;\s*\}\s*"
            r"vp\[0\]\s*=\s*0\s*;\s*vp\[1\]\s*=\s*0\s*;\s*vp\[2\]\s*=\s*rgf_w\s*;\s*vp\[3\]\s*=\s*rgf_h\s*;", b):
        fail("rg_frame.c: RG_GetViewport must answer the shadowed viewport, or (0, 0, the frame's size) "
             "before one is set -- what RGF_BeginDraw draws with (#340 P5a-1)")
    b = body_named(root, "engine/h2shared/rg_buffer.c", "RG_MaxStorageBindings")
    rb = strip_c_comments((root / "engine/h2shared/rg_buffer.c").read_text(errors="replace"))
    lh = (root / "engine/h2shared/gl_lightcluster.h").read_text(errors="replace")
    pts = re.search(r"#\s*define\s+RGB_SSBO_POINTS\s+(\d+)", rb)
    lsb = re.search(r"#\s*define\s+LIGHT_SSBO_BINDING\s+(\d+)", lh)
    if b is not None and re.sub(r"\s+", "", b) != "{returnRGB_SSBO_POINTS;":
        fail("rg_buffer.c: RG_MaxStorageBindings must return RGB_SSBO_POINTS, the points it shadows (#340 P5a-1)")
    if not pts or not lsb or int(pts.group(1)) <= int(lsb.group(1)):
        fail("rg_buffer.c: RGB_SSBO_POINTS must exceed LIGHT_SSBO_BINDING, or R_LightCluster_Build refuses "
             "the cluster under -gpu (#340 P5a-1)")
    b = body_named(root, "engine/h2shared/gl_vbo.c", "R_DrawElementsIndirect")
    if b is not None:
        if re.sub(r"\s+", "", gl_arm(b + "}")) != "{glDrawElementsIndirect_fp(mode,type,indirect);}":
            fail("gl_vbo.c: R_DrawElementsIndirect's GL arm must be exactly "
                 "`glDrawElementsIndirect_fp (mode, type, indirect);` (#340 P5a-1)")
        m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", b, re.S)
        if not m or re.sub(r"\s+", "", m.group(1)) != "if(R_GPU()){RG_DrawElementsIndirect(mode,type,indirect);return;}":
            fail("gl_vbo.c: R_DrawElementsIndirect's SDL_GPU arm must be `RG_DrawElementsIndirect (mode, type, "
                 "indirect); return;` -- SDL_DrawGPUIndexedPrimitivesIndirect (#340 P5c)")
        vbo = strip_c_comments((root / "engine/h2shared/gl_vbo.c").read_text(errors="replace"))
        at = vbo.find(b)
        head = vbo[:at]
        if not re.search(r"#\s*ifndef\s+USE_GLES\s*\n(?:(?!#\s*(?:if|endif)).)*$", head, re.S):
            fail("gl_vbo.c: R_DrawElementsIndirect must sit inside `#ifndef USE_GLES` (#340 P5a-1)")

    # The consumers: no GL call -gpu could reach, every dispatch through the
    # seam and followed by its barrier, R_DeleteProgram nowhere else.
    for crel, only in COMPUTE_FILES.items():
        cpath = root / crel
        if not cpath.is_file():
            fail("%s: missing -- the #340 P5a-1 compute pins have nothing to read" % crel)
            continue
        ccode = strip_c_comments(cpath.read_text(errors="replace"))
        names = set()
        disp = []
        for name, b, e in functions(ccode):
            if only is not None and name not in only:
                continue
            names.add(name)
            body = ccode[b:e + 1]
            arms = gpu_arms(body)
            for m in GL_CALL.finditer(body):
                if excluded(body, arms, m.start()):
                    continue
                ln = ccode.count("\n", 0, b + m.start()) + 1
                fail("%s:%d: %s calls %s raw -- the compute passes go through gl_compute.h, gl_fbo.h, "
                     "gl_buffer.c's and gl_vbo.c's seams, or an SDL_GPU arm excludes the call (#340 P5a-1)"
                     % (crel, ln, name, m.group(0).rstrip("( ")))
            for m in re.finditer(r"\bR_DispatchCompute\s*\(", body):
                e = stmt_end(body, m.start())
                nxt = body[e:]
                bm = re.match(r"\s*R_MemoryBarrier\s*\(", nxt)
                if not bm:
                    ln = ccode.count("\n", 0, b + m.start()) + 1
                    fail("%s:%d: %s's R_DispatchCompute is not followed at once by its R_MemoryBarrier "
                         "(#340 P5a-1)" % (crel, ln, name))
                    disp.append((squash(body[m.end():e]).rstrip(";").rstrip(")"), None))
                    continue
                be = stmt_end(nxt, bm.start())
                disp.append((squash(body[m.end():e]).rstrip(";")[:-1],
                             squash(nxt[bm.end():be]).rstrip(";")[:-1]))
        for want in (only or ()):
            if want not in names:
                fail("%s: no %s -- the compute pin has nothing to read" % (crel, want))
        if disp != COMPUTE_DISPATCHES[crel]:
            fail("%s: the dispatches and their barriers are %s, COMPUTE_DISPATCHES says %s -- a pass or a "
                 "barrier bit lost or added in the routing (#340 P5a-1)" % (crel, disp, COMPUTE_DISPATCHES[crel]))
        if re.search(r"\bgl(?:DispatchCompute|MemoryBarrier)_fp\s*\(", ccode):
            fail("%s: a raw glDispatchCompute / glMemoryBarrier is left (#340 P5a-1)" % crel)
    for p in sorted((root / "engine").rglob("*.c")):
        prel = p.relative_to(root).as_posix()
        if "rust" in p.parts or prel in COMPUTE_FILES or prel == rel:
            continue
        pc = strip_c_comments(p.read_text(errors="replace"))
        if re.search(r"\bR_DeleteProgram\s*\(", pc):
            fail("%s: calls R_DeleteProgram -- RG_ProgramDelete releases compute pipelines alone, so "
                 "only the compute passes may (#340 P5a-2)" % prel)
        if re.search(r"\bR_(?:DispatchCompute|MemoryBarrier|ReadBuffer|ReadTexImage)\s*\(", pc):
            fail("%s: reaches a compute seam outside the compute passes (#340 P5a-1)" % prel)
        # the indirect draw: the cull's alone (its -gpu arm is P5c's)
        if prel == "engine/h2shared/gl_vbo.c":	# the definition, and its note
            pc = re.sub(r"\bvoid\s+R_DrawElementsIndirect\s*\([^)]*\)\s*\{.*?\n\}", "", pc, flags=re.S)
        if re.search(r"\bR_DrawElementsIndirect\s*\(", pc):
            fail("%s: calls R_DrawElementsIndirect -- only gl_worldcull.c's R_DrawWorldCulled may: "
                 "RG_DrawElementsIndirect draws GL_TRIANGLES alone, the cull's (#340 P5a-1, P5c)" % prel)
    wcode = strip_c_comments((root / "engine/h2shared/gl_worldcull.c").read_text(errors="replace"))
    owners = {n for n, b, e in functions(wcode) if re.search(r"\bR_DrawElementsIndirect\s*\(", wcode[b:e])}
    if owners != {"R_DrawWorldCulled"}:
        fail("gl_worldcull.c: R_DrawElementsIndirect is called from %s, R_DrawWorldCulled alone may "
             "(#340 P5a-1)" % (sorted(owners) or "nowhere"))
    for grel, fn, rx, first_rx, why in COMPUTE_GATES:
        b = body_named(root, grel, fn)
        if b is None:
            continue
        g = re.search(rx, b)
        f = re.search(first_rx, b)
        head = b[:g.start()] if g else ""
        if not g or not f or g.start() > f.start() or head.count("{") - head.count("}") != 1:
            fail("%s: %s lost the gate that keeps it off under -gpu, or moved it below what it guards: "
                 "%s (#340 P5a-1)" % (grel, fn, why))
    for frel, fn, probe, before in COMPUTE_FORMATS:
        b = body_named(root, frel, fn)
        if b is None:
            continue
        lim = re.search(before, b) if before else None
        if probe not in squash(b[:lim.start()] if lim else b) or (before and not lim):
            fail("%s: %s must ask %s%s -- under -gpu it is what holds the pass off on a device "
                 "without the format (#340 P5a-1, decision 12)"
                 % (frel, fn, probe, " before " + before.replace("\\b", "").replace("\\s*", " ")
                    if before else ""))
    # every buffer a pass makes: named, bound, filled through the target it
    # was bound to, in that order and nothing between (GL fills what is
    # bound; rg_buffer.c fills what its shadow says is bound)
    for crel, want in COMPUTE_BUFFERS.items():
        cc = squash(strip_c_comments((root / crel).read_text(errors="replace")))
        got = re.findall(r"R_GenBuffers\(1,&(\w+)\);", cc)
        if sorted(got) != sorted(want):
            fail("%s: the passes make buffers %s, COMPUTE_BUFFERS says %s (#340 P5a-1)" % (crel, got, want))
        for name in got:
            if not re.search(r"R_GenBuffers\(1,&%s\);GL_BindBuffer\((\w+),%s\);R_BufferData\(\1,"
                             % (name, name), cc):
                fail("%s: %s is not `R_GenBuffers (1, &%s); GL_BindBuffer (T, %s); R_BufferData (T, ...)` "
                     "-- a fill through another binding fills another buffer (#340 P5a-1)"
                     % (crel, name, name, name))
    for brel, fn, bind, call in COMPUTE_BINDS:
        b = body_named(root, brel, fn)
        if b is not None and squash(bind) + call not in squash(b):
            fail("%s: %s must make `%s` right before `%s...` -- the routed call reads through it "
                 "(#340 P5a-1)" % (brel, fn, bind, call))


# rg_compute.c, whitespace dropped (#340 P5a-2): what each dispatch does, in
# this order inside RG_DispatchCompute.
COMPUTE_DISPATCH_ORDER = (
    "samples|=RG_Res_UnitHolds(st->samplers[i].unit,(rg_textype_t)st->samplers[i].type);",
    "cmd=RG_Frame_ComputeBegin(target,samples,(Uint32)st->num_samplers,(Uint32)(st->num_images+st->num_rwssbos+st->num_samplers+st->num_rotex+st->num_ssbos));",
    "if(!RGC_Bind(st,cover,img,rw,smp,ro,rot,sc,&nsc))",
    "for(i=0;i<nsc;i++){if(!sc[i].preload)continue;copy=SDL_BeginGPUCopyPass(cmd);",
    "SDL_CopyGPUTextureToTexture(copy,&sc[i].home,&sc[i].scratch,sc[i].size[0],sc[i].size[1],sc[i].size[2],false);",
    "pass=SDL_BeginGPUComputePass(cmd,img,(Uint32)st->num_images,rw,(Uint32)st->num_rwssbos);",
    "SDL_BindGPUComputePipeline(pass,prog->cs);",
    "SDL_BindGPUComputeSamplers(pass,0,smp,(Uint32)st->num_samplers);",
    "if(st->num_rotex)SDL_BindGPUComputeStorageTextures(pass,0,rot,(Uint32)st->num_rotex);",
    "SDL_BindGPUComputeStorageBuffers(pass,0,ro,(Uint32)st->num_ssbos);",
    "SDL_PushGPUComputeUniformData(cmd,u->binding,data,(Uint32)size);",
    "SDL_DispatchGPUCompute(pass,groups_x,groups_y,groups_z);",
    "SDL_EndGPUComputePass(pass);",
    "if(nsc){copy=SDL_BeginGPUCopyPass(cmd);RG_Frame_CountCopyPass();if(!copy)rgc_dropped++;"
    "for(i=0;copy&&i<nsc;i++)",
    "SDL_CopyGPUTextureToTexture(copy,&sc[i].scratch,&sc[i].home,sc[i].size[0],sc[i].size[1],sc[i].size[2],false);",
    "RG_Frame_ComputeEnd(true);",
)
COMPUTE_BIND_PINS = (
    ("SDL_GPUStorageTextureReadWriteBinding*b=&img[im->binding];"
     "if(!RG_Res_StorageImage(im->binding,(rg_textype_t)im->type,cover,b))returnfalse;",
     "storage image N is what image unit N holds: IMGBIND gives GL and Vulkan one number"),
    ("if(!RGC_ImageSampled(st,im))continue;if(!RG_Res_StorageScratch(im->binding,cover,b,&sc[*nsc].home,"
     "sc[*nsc].size,&sc[*nsc].preload))returnfalse;",
     "an image a sampler of the stage also reads is written through a scratch: its level in the storage "
     "layout under the sampler's read-only view of every level is VUID-vkCmdDispatch-imageLayout-00344 "
     "(#340 P5d)"),
    ("rw[sb->slot].buffer=buf;rw[sb->slot].cycle=false;",
     "a read-write buffer never cycles: the cull's indirect buffer keeps the first index written at "
     "creation, its dedup buffer the frame count"),
    ("SDL_GPUBuffer*buf=RG_Buf_Storage(sb->point,false,&read);if(!buf)returnfalse;",
     "a read-write buffer with nothing SDL_GPU can bind at its point drops the dispatch"),
    ("ro[sb->slot]=buf?buf:RG_Frame_Standin();",
     "a read-only buffer is its point's, or the zeroed stand-in"),
    ("RG_Res_ForDraw(s->unit,(rg_textype_t)s->type,(rg_sampclass_t)s->sclass,s->shadow,&smp[s->binding])",
     "the samplers are bound as a draw's are"),
)
# RG_Res_StorageImage's cycle rule, whitespace dropped.
CYCLE_RULE = ("out->cycle=(u->access==GL_WRITE_ONLY&&t->tex_levels==1&&(type==RG_TT_3D||(type==RG_TT_2D&&"
              "t->d==1))&&cover[0]>=(Uint32)lw&&cover[1]>=(Uint32)lh&&cover[2]>=(Uint32)ld);")
IMG_DECL = re.compile(r"\buniform\s+(?:\w+\s+)*[iu]?image(?:1D|2D|3D|Cube|2DArray|CubeArray)\b")


def check_compute_backend(root):
    """#340 P5a-2: the SDL_GPU compute backend and the GPU palette LUT."""
    rc = "engine/h2shared/rg_compute.c"
    if not (root / rc).is_file():
        fail("%s: missing -- the #340 P5a-2 compute backend" % rc)
        return
    cm = (root / "engine/CMakeLists.txt").read_text()
    if not re.search(r"\$\{COMMONDIR\}/rg_buffer\.c\s*\n\s*\$\{COMMONDIR\}/rg_compute\.c\b", cm):
        fail("engine/CMakeLists.txt: rg_compute.c must be in RG_SOURCES, after rg_buffer.c (#340 P5a-2)")
    b = body_named(root, rc, "RG_DispatchCompute")
    if b is not None:
        s = squash(b)
        at = 0
        for step in COMPUTE_DISPATCH_ORDER:
            i = s.find(step, at)
            if i < 0:
                fail("%s: RG_DispatchCompute must make `%s` after the steps before it -- the order is "
                     "the segment's end, the bindings, then one pass holding one dispatch (#340 P5a-2)"
                     % (rc, step))
                break
            at = i + len(step)
        for n in ("SDL_BeginGPUComputePass(", "SDL_DispatchGPUCompute(", "SDL_EndGPUComputePass("):
            if s.count(n) != 1:
                fail("%s: RG_DispatchCompute has %d `%s` -- exactly one dispatch per compute pass: two "
                     "in a pass are unordered (#340 P5a-2)" % (rc, s.count(n), n))
    b = body_named(root, rc, "RGC_Bind")
    if b is not None:
        s = squash(b)
        for pin, why in COMPUTE_BIND_PINS:
            if pin not in s:
                fail("%s: RGC_Bind must make `%s` -- %s (#340 P5a-2)" % (rc, pin, why))
        if "cycle=true" in s:
            fail("%s: RGC_Bind cycles something -- buffers never, images by RG_Res_StorageImage's rule "
                 "(#340 P5a-2)" % rc)
    code = strip_c_comments((root / rc).read_text(errors="replace"))
    for m in re.finditer(r"[\w\]\)]\s*(?:\.|->)\s*cycle\s*=\s*([^;]+);", code):
        if m.group(1).strip() != "false":
            fail("%s: a binding cycled from `%s` -- only RG_Res_StorageImage decides an image's "
                 "(#340 P5a-2)" % (rc, m.group(0)))
    b = body_named(root, rc, "RG_MemoryBarrier")
    if b is not None and re.search(r"\bSDL_\w+\s*\(", b):
        fail("%s: RG_MemoryBarrier calls SDL -- every dispatch is a pass of its own, so a barrier is "
             "already met and only counted (#340 P5a-2)" % rc)

    rr = "engine/h2shared/rg_resource.c"
    b = body_named(root, rr, "RG_Res_StorageImage")
    if b is not None and CYCLE_RULE not in squash(b):
        fail("%s: RG_Res_StorageImage must cycle exactly `%s` -- cycling discards what the texture held, "
             "so only a write-only dispatch over all of a one-level, one-layer texture may (#340 P5a-2)"
             % (rr, CYCLE_RULE))
    if b is not None:
        s = squash(b)
        for pin, why in (
                ("if(type==RG_TT_3D?!u->layered:(u->layered&&type!=RG_TT_2D))",
                 "SDL_GPU binds a 3D level whole and one layer of anything else: GL's layered bind is a 3D "
                 "texture's, and one slice of a 3D texture or every layer of an array is refused"),
                ("out->layer=(type==RG_TT_3D||type==RG_TT_2D)?0:(Uint32)u->layer;",
                 "a 3D texture is bound at layer 0, which is all of its depth"),
                ("if(!RGT_Format((GLint)u->format,&fmt,&bpp,&rgb,&depth)||fmt!=t->fmt||rgb)",
                 "the image's GL format must be its texture's: SDL_GPU views a storage image in its own")):
            if pin not in s:
                fail("%s: RG_Res_StorageImage must make `%s` -- %s (#340 P5a-2)" % (rr, pin, why))
    b = body_named(root, rr, "RG_BindImageTexture")
    if b is None or "if(t)RGT_AddStorage(t,RGT_StorageUsage(access));" not in squash(b):
        fail("%s: RG_BindImageTexture must give the texture its storage usage through RGT_AddStorage "
             "(#340 P5a-2, P5f)" % rr)
    b = body_named(root, rr, "RGT_AddStorage")
    if b is not None:
        s = squash(b)
        for pin in ("t->storage|=want;", "t->usage|=t->storage;",
                    "if(t->tex&&!RGT_HasStorage(t->tex_usage,t->storage))", "RGT_Retire(t->tex);t->tex=NULL;",
                    "rgt_storage_recreated++;"):
            if pin not in s:
                fail("%s: RG_BindImageTexture must make `%s` -- the storage usage goes on before the "
                     "texture is made, and one made without it is made again, counted (#340 P5a-2)"
                     % (rr, pin))
    b = body_named(root, rr, "RGT_StorageUsage")
    if b is not None and not re.search(r"GL_READ_WRITE\s*\)\s*return\s+SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_"
                                       r"SIMULTANEOUS_READ_WRITE\s*;", b):
        fail("%s: a GL_READ_WRITE image needs COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE: SDL_GPU reads a "
             "texture in the pass that writes it with nothing else (#340 P5a-2)" % rr)
    b = body_named(root, rr, "RG_TexImage")
    if b is not None and "t->usage=RGT_ReadUsage(fmt)|t->storage;" not in squash(b):
        fail("%s: RG_TexImage must keep the storage usage across a re-definition, beside the format's "
             "read usage (`t->usage = RGT_ReadUsage (fmt) | t->storage;`, #340 P5a-2, P7c)" % rr)

    # set 1 in the reflection
    rs = "engine/h2shared/rg_shader.c"
    b = body_named(root, rs, "RG_MakeCompute")
    if b is not None and "RG_CheckStage(id,RPROG_STAGE_COMPUTE,code,size,0,2,1,out)" not in squash(b):
        fail("%s: RG_MakeCompute must check set 1 (`RG_CheckStage (..., 0, 2, 1, out)`) -- the read-write "
             "images and buffers a compute pass binds (#340 P5a-2)" % rs)
    b = body_named(root, rs, "RG_MakeShader")
    if b is not None and not re.search(r"\?\s*1\s*:\s*3\s*,\s*-1\s*,\s*out\s*\)", b):
        fail("%s: RG_MakeShader must pass rw_set -1: a graphics stage has no read-write set (#340 P5a-2)" % rs)
    b = body_named(root, rs, "RG_CheckStage")
    if b is not None:
        s = squash(b)
        for pin in ("out->num_images!=refl->rw_storage_textures||out->num_rwssbos!=refl->rw_storage_buffers",
                    "if(b>=out->num_images||(seen&(1u<<b)))",
                    "intslot=(int)out->rwssbos[i].slot-out->num_images;"):
            if pin not in s:
                fail("%s: RG_CheckStage must make `%s` -- set 1 is the images at 0..n-1, then the "
                     "read-write buffers, held to the reflection row (#340 P5a-2)" % (rs, pin))
    # rg_compute_points against the compute stages
    code = strip_c_comments((root / rs).read_text(errors="replace"))
    m = re.search(r"\brg_compute_points\s*\[\s*\]\s*=\s*\{(.*?)\};", code, re.S)
    table = {e.group(1): int(e.group(2)) for e in re.finditer(r"\{\s*\"(\w+)\"\s*,\s*(\d+)\s*\}",
                                                               m.group(1))} if m else {}
    gtab = re.search(r"\brg_storage_points\s*\[\s*\]\s*=\s*\{(.*?)\};", code, re.S)
    graphics = set(re.findall(r"\{\s*\"(\w+)\"", gtab.group(1))) if gtab else set()
    if not m:
        fail("%s: no rg_compute_points[] (#340 P5a-2)" % rs)
    defs = {}
    for mm in re.finditer(r"^\s*#\s*define\s+(\w+)\s+(\d+)\b",
                          (root / "engine/h2shared/gl_lightcluster.h").read_text(), re.M):
        defs[mm.group(1)] = int(mm.group(2))
    declared = {}
    images = {}
    for p in sorted((root / "engine/shaders").glob("*_comp.glsl")):
        src = strip_c_comments(p.read_text(errors="replace"))
        for d in re.finditer(r"\bSSBO_R[OW]\s*\(\s*(\w+)\s*,\s*\w+\s*\)[^;{]*?\bbuffer\s+(\w+)\s*\{", src):
            v = int(d.group(1)) if d.group(1).isdigit() else defs.get(d.group(1))
            prev = declared.setdefault(d.group(2), (v, p.name))
            if prev[0] != v:
                fail("engine/shaders: compute block %s is GL point %s in %s and %s in %s (#340 P5a-2)"
                     % (d.group(2), prev[0], prev[1], v, p.name))
        nums = []
        for line in src.splitlines():
            if IMG_DECL.search(line):
                g = re.match(r"\s*IMGBIND\s*\(\s*(\d+)\s*,\s*\w+\s*\)", line)
                if not g:
                    fail("engine/shaders/%s: storage image `%s` is not IMGBIND(b, fmt) -- one number is "
                         "what makes image unit N the set-1 binding N rg_compute.c binds (#340 P5a-2)"
                         % (p.name, line.strip()))
                    continue
                nums.append(int(g.group(1)))
        images[p.name] = nums
        if sorted(nums) != list(range(len(nums))):
            fail("engine/shaders/%s: storage images at IMGBIND %s, not 0..%d each once -- set 1 numbers "
                 "them densely, so image unit N has to be the N-th (#340 P5a-2)"
                 % (p.name, nums, len(nums) - 1))
    for name, (v, where) in sorted(declared.items()):
        if name in graphics:
            continue
        if name not in table:
            fail("%s: rg_compute_points has no %s (%s, GL point %s) -- its compute slot would find no "
                 "buffer (#340 P5a-2)" % (rs, name, where, v))
        elif table[name] != v:
            fail("%s: rg_compute_points maps %s to %s, %s binds it at %s (#340 P5a-2)"
                 % (rs, name, table[name], where, v))
    for name in sorted(set(table) - set(declared)):
        fail("%s: rg_compute_points names %s, which no compute stage declares -- drop it" % rs)
    if not images:
        fail("engine/shaders: no *_comp.glsl -- the P5a-2 image check has nothing to hold")
    lay = strip_c_comments((root / "engine/shaders/layout.inc").read_text(errors="replace"))
    arms = re.findall(r"#\s*define\s+IMGBIND\s*\(\s*b\s*,\s*fmt\s*\)\s*layout\s*\(([^)]*)\)", lay)
    if len(arms) != 3 or not re.fullmatch(r"\s*set\s*=\s*1\s*,\s*binding\s*=\s*b\s*,\s*fmt\s*", arms[0]) or \
            any(not re.fullmatch(r"\s*binding\s*=\s*b\s*,\s*fmt\s*", a) for a in arms[1:]):
        fail("engine/shaders/layout.inc: IMGBIND must be `set = 1, binding = b` under VULKAN and "
             "`binding = b` in the other two arms -- one number for the GL unit and the set-1 binding "
             "(#340 P5a-2)")

    # the frame: readbacks and copy-only passes
    rf = "engine/h2shared/rg_frame.c"
    b = body_named(root, rf, "RGF_SubmitMidFrame")
    if b is not None:
        s = squash(b)
        if "SDL_SubmitGPUCommandBufferAndAcquireFence(rgf_cmd)" not in s or \
                "SDL_WaitForGPUFences(rg_dev,true,&fence,1)" not in s:
            fail("%s: RGF_SubmitMidFrame must submit with a fence and wait on it (#340 P5a-2)" % rf)
        if re.search(r"\bRGF_EndOfFrame\b|\bRG_Buf_EndFrame\b|\bRG_Res_EndFrame\b|\brgf_active\s*=", b):
            fail("%s: RGF_SubmitMidFrame runs end-of-frame work -- RG_Buf_EndFrame would rewind the "
                 "storage stream the frame's later draws take buffers from (#340 P5a-2)" % rf)
    b = body_named(root, rf, "RG_Frame_Readback")
    if b is not None:
        s = squash(b)
        order = ["RGF_EndSegment();", "SDL_BeginGPUCopyPass(rgf_cmd)", "SDL_EndGPUCopyPass(copy);",
                 "ok=RGF_SubmitMidFrame();", "SDL_MapGPUTransferBuffer(rg_dev,tb,false)"]
        at = 0
        for step in order:
            i = s.find(step, at)
            if i < 0:
                fail("%s: RG_Frame_Readback must make `%s` in order: what is recorded lands, the "
                     "download, the submit and wait, then the map (#340 P5a-2)" % (rf, step))
                break
            at = i + len(step)
        if "if(!rgf_active)RGF_EndOfFrame();" not in s:
            fail("%s: RG_Frame_Readback outside a frame must finish as RG_Frame_Flush does "
                 "(RGF_EndOfFrame) (#340 P5a-2)" % rf)
    b = body_named(root, rf, "RGF_CopyOnly")
    if b is not None and (re.search(r"\bSDL_BeginGPURenderPass\b|\bRGF_EndSegment\b|\brgf_clear_mask\b", b)
                          or "RGF_CopyPass()" not in squash(b)):
        fail("%s: RGF_CopyOnly must run the copy pass and no render pass, leaving the pending clear "
             "(#340 P5a-2)" % rf)
    b = body_named(root, rf, "RG_Frame_ComputeBegin")
    if b is not None and "if(rgf_numdraws||(rgf_clear_mask&&touches_target))RGF_EndSegment();" \
            "elseif(!RGF_CopyOnly())returnNULL;if(samples&&!RGF_SubmitMidFrame())returnNULL;" not in squash(b):
        fail("%s: RG_Frame_ComputeBegin must end the segment when it has draws (or a clear of what the "
             "dispatch touches), otherwise run its copy pass alone, and submit and wait before a dispatch "
             "that samples: SDL 3.4.12 syncs a texture's return to SAMPLER for the graphics stages only "
             "(#340 P5a-2)" % rf)
    b = body_named(root, rf, "RGF_SubmitMidFrame")
    if b is not None and not re.search(r"\bok\s*=\s*SDL_WaitForGPUFences\s*\([^;]*\)\s*;[^{}]*"
                                       r"if\s*\(\s*!\s*ok\s*\)\s*\{[^}]*return\s+false\s*;", b):
        fail("%s: RGF_SubmitMidFrame must answer false when the wait fails -- a readback would map "
             "unfinished data (#340 P5a-2)" % rf)
    b = body_named(root, rr, "RGT_HasStorage")
    if b is None or "if(have&SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE)have|=" \
            "SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;return(have&want)==want;" not in squash(b):
        fail("%s: RGT_HasStorage must count SIMULTANEOUS_READ_WRITE as WRITE: a texture bound both ways "
             "would otherwise be re-created and lose what the first pass wrote (#340 P5a-2)" % rr)
    b = body_named(root, rc, "RG_DispatchCompute")
    if b is not None and "RG_Res_StorageImageWritten(st->images[i].binding);" not in squash(b):
        fail("%s: RG_DispatchCompute must mark each image written once the dispatch is recorded "
             "(#340 P5a-2)" % rc)
    b = body_named(root, rf, "RG_Frame_ComputeEnd")
    if b is not None and "if(!rgf_active)RGF_Submit();" not in squash(b):
        fail("%s: RG_Frame_ComputeEnd outside a frame must submit -- the boot-time LUT is otherwise "
             "never run (#340 P5a-2)" % rf)
    # sync validation: the stream's indices from an INDEX-only buffer
    b = body_named(root, rf, "RGF_CopyPass")
    if b is not None:
        s = squash(b)
        if "RGF_EnsureBuffer(&rgf_vbuf,&rgf_vbuf_size,svb,SDL_GPU_BUFFERUSAGE_VERTEX)" not in s or \
                "RGF_EnsureBuffer(&rgf_ibuf,&rgf_ibuf_size,svb,SDL_GPU_BUFFERUSAGE_INDEX)" not in s or \
                "dst.buffer=rgf_ibuf;SDL_UploadToGPUBuffer(copy,&src,&dst,true);" not in s:
            fail("%s: the stream must be a VERTEX-only buffer and its indices an INDEX-only copy, "
                 "rgf_ibuf: SDL syncs a copy for the first usage alone (#340 P5a-2, sync validation)" % rf)
        # the stream written in place (#340 per-draw cost): its transfer
        # buffer is unmapped before anything in the pass, uploaded from when
        # mapped, and staged in rgf_tbuf only on the CPU fallback
        for piece, why in (
                ("Uint32svb=(rgf_streamlen+15)&~15u;qbooleaninplace=(rgf_stream_mode==RGS_MAPPED);"
                 "Uint32stream=inplace?0:svb;", "the stream is in rgf_tbuf only when it is not in place"),
                ("Uint8*cpu=rgf_stream;", "the fallback arena's pointer is taken before the unmap clears it"),
                ("rgf_runs_indirect=false;RGF_StreamUnmap();", "the stream's mapping ends before anything else"),
                ("src.transfer_buffer=inplace?rgf_stbuf:rgf_tbuf;src.offset=0;dst.buffer=rgf_vbuf;",
                 "an in-place stream uploads from its own transfer buffer"),
                ("if(stream&&rgf_streamlen)memcpy(map,cpu,rgf_streamlen);",
                 "only the CPU fallback is copied into rgf_tbuf")):
            if piece not in s:
                fail("%s: RGF_CopyPass: %s (#340 per-draw cost)" % (rf, why))
    for fn in ("RGF_ResetSegment", "RGF_CopyOnly"):
        b = body_named(root, rf, fn)
        if b is not None and "RGF_StreamUnmap();rgf_streamlen=0;" not in squash(b):
            fail("%s: %s must end the stream's mapping as it drops the stream (#340 per-draw cost)" % (rf, fn))
    b = body_named(root, rf, "RGF_StreamAlloc")
    if b is not None and ("if(rgf_stream_mode==RGS_NONE||need>rgf_streammax){if(rgf_stream_mode==RGS_CPU||rgf_stream_force_cpu||"
                          "!RGF_StreamMap(rgf_streamlen,need))RGF_StreamToCpu(rgf_streamlen,need);}") not in squash(b):
        fail("%s: RGF_StreamAlloc must map the stream at a segment's first allocation and on growth, falling "
             "back to the CPU arena, and never leave CPU mode within a segment (#340 per-draw cost)" % rf)
    b = body_named(root, rf, "RGF_StreamToCpu")
    if b is not None and "if(rgf_stream_mode==RGS_MAPPED)SDL_UnmapGPUTransferBuffer(rg_dev,rgf_stbuf);" not in squash(b):
        fail("%s: RGF_StreamToCpu must unmap a mapped stream it copies out (#340 per-draw cost)" % rf)
    b = body_named(root, rf, "RGF_StreamMap")
    if b is not None and "map=(Uint8*)SDL_MapGPUTransferBuffer(rg_dev,rgf_stbuf,true);" not in squash(b):
        fail("%s: RGF_StreamMap must map the reused transfer buffer cycled: an earlier segment's copy may "
             "still read it (#340 per-draw cost)" % rf)
    if b is not None:
        sm = squash(b)
        for piece, why in (
                ("map=(Uint8*)SDL_MapGPUTransferBuffer(rg_dev,nb,false);", "a brand-new buffer is mapped uncycled"),
                ("if(keep&&rgf_stream)memcpy(map,rgf_stream,keep);", "growing keeps the bytes already written"),
                ("if(rgf_stream_mode==RGS_MAPPED)SDL_UnmapGPUTransferBuffer(rg_dev,rgf_stbuf);"
                 "SDL_ReleaseGPUTransferBuffer(rg_dev,rgf_stbuf);", "the old buffer is unmapped before its release")):
            if piece not in sm:
                fail("%s: RGF_StreamMap: %s (#340 per-draw cost)" % (rf, why))
    b = body_named(root, rf, "RGF_StreamUnmap")
    if b is not None and squash(b) != ("{if(rgf_stream_mode==RGS_MAPPED)SDL_UnmapGPUTransferBuffer(rg_dev,rgf_stbuf);"
                                       "rgf_stream=NULL;rgf_streammax=0;rgf_stream_mode=RGS_NONE;"):
        fail("%s: RGF_StreamUnmap must unmap a mapped stream and leave no pointer, room or mode behind "
             "(#340 per-draw cost)" % rf)
    b = body_named(root, rf, "RGF_StreamToCpu")
    if b is not None and "if(keep&&old&&rgf_stream_mode==RGS_MAPPED)memcpy(rgf_stream_cpu,old,keep);" not in squash(b):
        fail("%s: RGF_StreamToCpu must copy out of a mapping only: when the arena itself grows, realloc has "
             "moved the bytes and freed the old block (#340 per-draw cost)" % rf)
    b = body_named(root, rf, "RGF_StreamAlloc")
    if b is not None and "if(rgf_stream_mode==RGS_NONE&&rgf_streamlen)Sys_Error(" not in squash(b):
        fail("%s: RGF_StreamAlloc must refuse an allocation between a segment's copy pass and its reset "
             "(#340 per-draw cost)" % rf)
    code_rf = (root / rf).read_text(errors="replace")
    if not re.search(r"RGF_StreamUnmap \(\);\s*if \(rgf_stbuf\)\s*SDL_ReleaseGPUTransferBuffer \(rg_dev, rgf_stbuf\);", code_rf):
        fail("%s: shutdown must unmap the stream before releasing its transfer buffer (#340 per-draw cost)" % rf)
    b = body_named(root, rf, "RGF_Replay")
    if b is not None and "(d->indexed==RGD_BUFFER||d->indexed==RGD_INDIRECT)?d->ib:rgf_ibuf;" not in squash(b):
        fail("%s: RGF_Replay must draw the stream's indices from rgf_ibuf, a buffer draw's and an indirect "
             "one's from their element buffer (#340 P5a-2, P5c)" % rf)

    # the LUT
    pp = "engine/h2shared/gl_postprocess.c"
    b = body_named(root, pp, "PP_BuildPaletteLUT_GPU")
    if b is not None:
        s = squash(b)
        u = s.find('loc=R_ProgramSamplerLoc(pp_palette_init_prog[metric],"u_palette");'
                   'R_ProgramSamplerUnit(pp_palette_init_prog[metric],loc,"u_palette",0);')
        d = s.find("R_DispatchCompute(")
        if u < 0 or d < 0 or u > d:
            fail("%s: PP_BuildPaletteLUT_GPU must name u_palette's unit 0 (R_ProgramSamplerUnit) before "
                 "its dispatch -- the Vulkan SPIR-V keeps only the slot, and -gpu would bind a white "
                 "placeholder (#340 P5a-2)" % pp)
    b = body_named(root, pp, "PP_LutCheck_f")
    if b is None or "R_ReadTexImage(GL_TEXTURE_3D,pp_palette_lut,0,GL_RGBA,GL_UNSIGNED_BYTE,live)" \
            not in squash(b) or "PP_FillPaletteGrid(pp_lut_metric,palcolors,255,grid);" not in squash(b):
        fail("%s: PP_LutCheck_f must read the live LUT through R_ReadTexImage and compare it with "
             "PP_FillPaletteGrid's table for the same metric (#340 P5a-2)" % pp)
    if not re.search(r'Cmd_AddCommand\s*\(\s*"r_softemu_lutcheck"\s*,\s*PP_LutCheck_f\s*\)',
                     strip_c_comments((root / pp).read_text(errors="replace"))):
        fail("%s: r_softemu_lutcheck is not registered (#340 P5a-2)" % pp)
    tb = body_named(root, "engine/h2shared/gl_texbind.c", "R_BindImageTexture")
    if tb is not None:
        m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", tb, re.S)
        if not m or squash(m.group(1)) != ("if(R_GPU()){RG_BindImageTexture(unit,texture,level,layered,"
                                           "layer,access,format);return;}"):
            fail("gl_texbind.c: R_BindImageTexture's SDL_GPU arm must be exactly "
                 "`RG_BindImageTexture (unit, texture, level, layered, layer, access, format); return;` "
                 "-- the image unit, shadowed (#340 P5a-2)")


# LC_UploadAndDispatch, whitespace dropped (#340 P5b): what reaches the
# dispatch, in this order.  The styles and the lights land in the light
# buffer and it is bound at its point before the pass reads it; every
# LcParams member is written, then the mirror flushed (-gpu) or uploaded
# (GL), before the grid is bound and the pass dispatched.
LC_DISPATCH_ORDER = (
    "GL_BindBuffer(GL_SHADER_STORAGE_BUFFER,lc_ssbo);",
    # one string: the styles land every frame, straight after the loop that
    # fills them, not only when there are lights
    "styles[i]=d_lightstylevalue[i]*(1.0f/256.0f);"
    "R_BufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(styles),styles);if(lc_numlights>0)"
    "R_BufferSubData(GL_SHADER_STORAGE_BUFFER,sizeof(styles),(GLsizeiptr)(lc_numlights*sizeof(gpulight_t)),"
    "lc_lights);",
    "GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER,LIGHT_SSBO_BINDING,lc_ssbo);",
    "R_UseProgram(lc_prog);",
    "memset(&lc_params,0,sizeof(lc_params));",
    "memcpy(lc_params.view,lc_view,sizeof(lc_params.view));",
    "memcpy(lc_params.tproj,lc_tproj,sizeof(lc_params.tproj));",
    "lc_params.zlog[0]=lc_zlogscale;",
    "lc_params.zlog[1]=lc_zlogbias;",
    "lc_params.count[0]=lc_numlights;",
    "#ifdefUSE_SDL_GPUif(R_GPU())RG_UniformBlockFlushed(\"LcParams\");else#endif{",
    "GL_Upload(GL_UNIFORM_BUFFER,&lc_params,sizeof(lc_params),&ubo,&ofs);",
    "GL_BindBufferRange(GL_UNIFORM_BUFFER,LC_PARAMS_UBO_BINDING,ubo,ofs,sizeof(lc_params));",
    "R_BindImageTexture(0,lc_grid,0,GL_TRUE,0,GL_WRITE_ONLY,GL_RGBA32UI);",
    "R_DispatchCompute(LIGHT_TILES_X/8,LIGHT_TILES_Y/8,LIGHT_TILES_Z);",
)


def check_light_cluster(root):
    """#340 P5b: clustered dynamic lights and GPU lightstyles under -gpu."""
    rel = "engine/h2shared/gl_lightcluster.c"
    if not (root / rel).is_file():
        fail("%s: missing -- the #340 P5b pins have nothing to read" % rel)
        return
    code = strip_c_comments((root / rel).read_text(errors="replace"))
    named = sorted({n for n, b, e in functions(code) if re.search(r"\bR_GPU\s*\(", code[b:e])})
    if named != ["LC_BindParamsBlock", "LC_UploadAndDispatch"]:
        fail("%s: R_GPU () is named in %s; only LC_BindParamsBlock and LC_UploadAndDispatch may (the "
             "LcParams mirror) -- a gate left in R_LightCluster_Build without ShadesWorld's stands the CPU "
             "dlights down with no grid, one left in ShadesWorld without Build's lights the world twice "
             "(#340 P5b)" % (rel, named))
    b = body_named(root, rel, "LC_BindParamsBlock")
    if b is not None:
        m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", b, re.S)
        g = re.search(r"\bgl\w+_fp\b", b)
        if not m or squash(m.group(1)) != ('if(R_GPU()){RG_UniformBlockRegister("LcParams",&lc_params,'
                                           'sizeof(lc_params));returntrue;}') or not g or g.start() < m.start():
            fail("%s: LC_BindParamsBlock's SDL_GPU arm must be exactly `if (R_GPU ()) { "
                 "RG_UniformBlockRegister (\"LcParams\", &lc_params, sizeof(lc_params)); return true; }`, "
                 "ahead of every GL call -- the dispatch pushes the block by name from its flushed mirror "
                 "(#340 P5b)" % rel)
    if not re.search(r"^static\s+lc_params_t\s+lc_params\s*;", code, re.M):
        fail("%s: lc_params must be a file-scope lc_params_t: the registered mirror outlives the call "
             "(#340 P5b)" % rel)
    sh = "engine/shaders/lightcluster_comp.glsl"
    if (root / sh).is_file():
        src = strip_c_comments((root / sh).read_text(errors="replace"))
        if not re.search(r"\bUBO\s*\(\s*0\s*\)\s*uniform\s+LcParams\s*\{", src):
            fail("%s: the pass's uniform block must be `UBO(0) uniform LcParams` -- the name the mirror is "
                 "registered by (#340 P5b)" % sh)
        if re.search(r"\b[iu]?sampler\w*\s+\w+\s*;", src):
            fail("%s: the light cluster samples a texture -- under -gpu every dispatch that samples pays a "
                 "submit and a fence wait (RG_Frame_ComputeBegin), once a frame and once more per mirror "
                 "(#340 P5b)" % sh)
    else:
        fail("%s: missing -- the #340 P5b pins have nothing to read" % sh)
    b = body_named(root, rel, "LC_UploadAndDispatch")
    if b is not None:
        s = squash(b)
        at = 0
        for step in LC_DISPATCH_ORDER:
            i = s.find(step, at)
            if i < 0:
                fail("%s: LC_UploadAndDispatch must make `%s` after the steps before it -- the light "
                     "buffer lands and is bound, LcParams is filled and flushed, then the grid is bound "
                     "and dispatched (#340 P5b)" % (rel, step))
                break
            at = i + len(step)
        if len(re.findall(r"\bRG_UniformBlockFlushed\s*\(", b)) != 1 or \
                len(re.findall(r"\bR_DispatchCompute\s*\(", b)) != 1:
            fail("%s: LC_UploadAndDispatch flushes LcParams once and dispatches once (#340 P5b)" % rel)
    b = body_named(root, rel, "R_LightCluster_Update")
    if b is not None and (not re.search(r"\bR_GetViewport\s*\(\s*vp\s*\)\s*;", b) or
                          re.search(r"\bglGetIntegerv", b)):
        fail("%s: R_LightCluster_Update reads the viewport through R_GetViewport -- a raw glGetIntegerv "
             "answers zeros under -gpu and the update returns with nothing lit (#340 P5b)" % rel)
    rf = "engine/h2shared/rg_frame.c"
    b = body_named(root, rf, "RGF_SubmitMidFrame")
    if b is not None and "rgf_frame_waits++;rgf_waits++;fence=SDL_SubmitGPUCommandBufferAndAcquireFence(rgf_cmd);" \
            not in squash(b):
        fail("%s: RGF_SubmitMidFrame must count each wait (rgf_frame_waits, rgf_waits) as it submits -- the "
             "stall renderer_status reports (#340 P5b)" % rf)
    b = body_named(root, rf, "RG_Frame_Status")
    if b is not None and not all(k in squash(b) for k in (
            "%dreadbacks,%dfencewaits;", "%lureadbacks,%lufencewaits",
            "rgf_last_cpasses,rgf_last_reads,rgf_last_waits,rgf_cpasses,rgf_reads,rgf_waits);")):
        fail("%s: RG_Frame_Status must print the last frame's fence waits and the boot's, beside the "
             "readbacks (#340 P5b)" % rf)


# gl_worldcull.c R_DispatchWorldCull, whitespace dropped (#340 P5c): what each
# frame's cull does, in this order.
WC_DISPATCH_ORDER = (
    "dropped=RG_ComputeDropped();",
    "GL_Upload(GL_SHADER_STORAGE_BUFFER,vis_bits,vis_bytes,&vis_buf,&vis_ofs);"
    "GL_BindBufferRange(GL_SHADER_STORAGE_BUFFER,2,vis_buf,vis_ofs,vis_bytes);",
    "R_UseProgram(cull_clear_prog);memset(&cull_params,0,sizeof(cull_params));"
    "cull_params.counts0[2]=cull_num_buckets;",
    'if(R_GPU())RG_UniformBlockFlushed("CullParams");else',
    "GL_Upload(GL_UNIFORM_BUFFER,&cull_params,sizeof(cull_params),&ubo,&ofs);",
    "GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER,3,cull_indirect_buf);"
    "R_DispatchCompute((cull_num_buckets+63)/64,1,1);",
    "R_UseProgram(cull_mark_prog);",
    "if(hiz_on)R_BindTextureSlot(1,hiz_pyramid_tex);",
    "elseif(R_GPU())R_BindTextureSlot(1,0);",
    "R_BufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(zeros),zeros);",
    "memset(&cull_params,0,sizeof(cull_params));cull_params.counts0[0]=framecount;",
    'if(R_GPU())RG_UniformBlockFlushed("CullParams");else',
    "GL_Upload(GL_UNIFORM_BUFFER,&cull_params,sizeof(cull_params),&ubo,&ofs);",
    "R_DispatchCompute((cull_num_marksurfs+63)/64,1,1);",
    "if(R_GPU())wc_cull_ran=(RG_ComputeDropped()==dropped);",
    "if(R_GPU())WC_StatsRequest();else",
    "GL_BindBuffer(GL_SHADER_STORAGE_BUFFER,cull_stats_ssbo);"
    "if(R_ReadBuffer(GL_SHADER_STORAGE_BUFFER,0,sizeof(counts),counts))WC_PrintStats(counts);",
    "if(R_GPU())WC_StatsCollect();",
    "R_UseProgram(0);",
)
# rg_frame.c RG_DrawElementsIndirect, whitespace dropped.
RG_INDIRECT_ORDER = (
    "cmdbuf=RG_Buf_Indirect((GLintptr)(uintptr_t)indirect,RG_INDIRECT_CMD_BYTES,&cmdread);",
    "if(!cmdbuf||!RG_Buf_ForDraw((int)isize,&in))",
    "if(in.ib_usage&SDL_GPU_BUFFERUSAGE_VERTEX)",
    "d=RGF_BeginDraw(prog,SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,layout);",
    "RG_Buf_MarkRead(&in);RG_Buf_StampRead(cmdread);",
    "d->vb_ofs[in.const_slot]=RGF_ConstRecord(&in,1);",
    "d->indexed=RGD_INDIRECT;d->ib=in.ib;",
    "d->indirect=cmdbuf;d->indirect_ofs=(Uint32)(uintptr_t)indirect;RGF_CommitDraw(d,ps);",
)
# (function, what it must hold, whitespace dropped, why) in rg_frame.c.
RG_READBACK_PINS = (
    ("RG_BeginFrame", "RGF_ReadbacksAge();", "each frame's start finds the reads whose fence signalled"),
    ("RGF_Submit", "if(rgf_cmd){fence=SDL_SubmitGPUCommandBufferAndAcquireFence(rgf_cmd);",
     "every submit takes a fence: the reads it carried wait on it, and the frames after it (#340 P5f)"),
    ("RGF_Submit", "if(rgf_numfences==RGF_FENCES)RGF_FencesWait(RGF_FENCES-1);rgf_fences[rgf_numfences++]=fence;",
     "the frame fences keep it, waiting for the oldest when they are full (#340 P5f)"),
    ("RGF_FencesWait", "RGF_ReadbackFenceDone(rgf_fences[i],ok?RGR_READY:RGR_FAILED);SDL_ReleaseGPUFence(rg_dev,rgf_fences[i]);",
     "a fence that signalled completes the reads it carried, a failed wait fails them, then it is released, "
     "once (#340 P5f)"),
    ("RG_BeginFrame", "rgf_t_begin=SDL_GetTicksNS();RGF_FencesWait(1);",
     "a frame starts once the frame before last is done: two in flight, as a swapchain allows (#340 P5f)"),
    ("RGF_Submit", "RGF_ReadbacksSubmitted(fence,false);",
     "the reads it carried wait on that fence (none: they failed)"),
    ("RGF_ReadbacksSubmitted", "if(waited)RGF_ReadbackDone(r,RGR_READY);elseif(!fence)RGF_ReadbackDone(r,RGR_FAILED);"
     "else{r->state=RGR_SUBMITTED;r->fence=fence;}",
     "a read the submit carried is done only when the submit waited; otherwise it waits on the fence, "
     "and with none it failed -- mapped any sooner it holds whatever the transfer buffer held"),
    ("RGF_SubmitMidFrame", "SDL_ReleaseGPUFence(rg_dev,fence);RGF_ReadbacksSubmitted(NULL,true);returntrue;",
     "a mid-frame submit waits on its own fence, so what it carried is complete when the wait returns"),
    ("RG_Frame_ReadbackRequest", "if(!rgf_active||!buf||!buf->size){rgr_refused++;return0;}",
     "outside a frame there is no frame fence to read by"),
    ("RG_Frame_ReadbackRequest", "if(rgf_numdraws)RGF_EndSegment();elseif(!RGF_CopyOnly())",
     "what is recorded lands before the download, as RG_Frame_Readback's: queued uploads into the read "
     "buffer included"),
    ("RG_Frame_ReadbackRequest", "SDL_DownloadFromGPUBuffer(copy,buf,&d);SDL_EndGPUCopyPass(copy);",
     "the download is recorded into the frame's command buffer"),
    ("RG_Frame_ReadbackRequest", "r->state=RGR_RECORDED;", "a request is in rgf_cmd until it is submitted"),
    ("RG_ReadbackCollect", "if(r->state==RGR_RECORDED||r->state==RGR_SUBMITTED)return0;",
     "a read in flight is not mapped: its transfer buffer is still being written"),
    ("RG_Frame_Shutdown", "SDL_WaitForGPUIdle(rg_dev);RGF_FencesWait(0);RGF_ReadbacksShutdown();",
     "the download buffers are released only after the device is idle"),
    ("RGF_EndSegment", "rgf_frame_indirect+=(rgf_draws[i].indexed==RGD_INDIRECT);",
     "renderer_status counts the indirect draws each frame replays"),
    ("RG_Frame_End", "rgf_last_cdropped=RG_ComputeDropped()-rgf_cdropped_base;",
     "renderer_status shows the dispatches a frame dropped"),
    ("RG_Frame_Status", "%dindirectdraws,%ludispatchesdropped,",
     "renderer_status prints the last frame's indirect draws and dropped dispatches"),
)


def check_world_cull(root):
    """#340 P5c: the GPU world cull and its indirect draws under -gpu."""
    rel = "engine/h2shared/gl_worldcull.c"
    if not (root / rel).is_file():
        fail("%s: missing -- the #340 P5c pins have nothing to read" % rel)
        return
    code = strip_c_comments((root / rel).read_text(errors="replace"))
    if not re.search(r"^static\s+cull_params_t\s+cull_params\s*;", code, re.M):
        fail("%s: cull_params must be a file-scope cull_params_t: the registered mirror outlives the call "
             "(#340 P5c)" % rel)
    b = body_named(root, rel, "WC_BindCullParamsBlock")
    if b is not None:
        m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", b, re.S)
        g = re.search(r"\bgl\w+_fp\b", b)
        if not m or squash(m.group(1)) != ('if(R_GPU()){RG_UniformBlockRegister("CullParams",&cull_params,'
                                           'sizeof(cull_params));return;}') or not g or g.start() < m.start():
            fail("%s: WC_BindCullParamsBlock's SDL_GPU arm must be exactly `if (R_GPU ()) { "
                 "RG_UniformBlockRegister (\"CullParams\", &cull_params, sizeof(cull_params)); return; }`, "
                 "ahead of every GL call -- each dispatch pushes the block by name from its flushed mirror "
                 "(#340 P5c)" % rel)
    inc = "engine/shaders/cull.inc"
    if (root / inc).is_file():
        if not re.search(r"\bUBO\s*\(\s*0\s*\)\s*uniform\s+CullParams\s*\{",
                         strip_c_comments((root / inc).read_text(errors="replace"))):
            fail("%s: the cull's uniform block must be `UBO(0) uniform CullParams` -- the name the mirror is "
                 "registered by (#340 P5c)" % inc)
    else:
        fail("%s: missing -- the #340 P5c pins have nothing to read" % inc)
    b = body_named(root, rel, "R_BuildWorldCull")
    if b is not None:
        sb = squash(b)
        if 'loc=R_ProgramSamplerLoc(cull_mark_prog,"u_hiz_pyramid");' \
           'R_ProgramSamplerUnit(cull_mark_prog,loc,"u_hiz_pyramid",1);' not in sb:
            fail("%s: R_BuildWorldCull must name u_hiz_pyramid's unit, 1, through R_ProgramSamplerUnit -- the "
                 "Vulkan SPIR-V keeps only its slot, and an unmapped sampler is counted every dispatch "
                 "(#340 P5c)" % rel)
        if "if(R_GPU()){dst_target=GL_ELEMENT_ARRAY_BUFFER;R_BindVertexArray(0);}#endif" \
           "R_GenBuffers(1,&cull_dst_ibo);GL_BindBuffer(dst_target,cull_dst_ibo);R_BufferData(dst_target," \
           not in sb or "GLenumdst_target=GL_SHADER_STORAGE_BUFFER;" not in sb:
            fail("%s: under -gpu cull_dst_ibo must be made through GL_ELEMENT_ARRAY_BUFFER with VAO 0 bound, "
                 "on GL through GL_SHADER_STORAGE_BUFFER as always -- SDL reads a buffer as its first usage "
                 "after a compute pass, and one with vertex usage is read as indices unsynced (#340 P5c)"
                 % rel)
    b = body_named(root, rel, "R_DispatchWorldCull")
    if b is not None:
        sb = squash(b)
        at = 0
        for step in WC_DISPATCH_ORDER:
            i = sb.find(step, at)
            if i < 0:
                fail("%s: R_DispatchWorldCull must make `%s` after the steps before it -- the PVS lands, "
                     "each pass's CullParams is filled and flushed before its dispatch, the counters are "
                     "zeroed before the mark and read after it, a dropped dispatch is noticed (#340 P5c)"
                     % (rel, step))
                break
            at = i + len(step)
        if sb.count('RG_UniformBlockFlushed("CullParams")') != 2:
            fail("%s: R_DispatchWorldCull must flush CullParams once per dispatch, twice (#340 P5c)" % rel)
    b = body_named(root, rel, "R_DrawWorldCulled")
    if b is not None:
        sb = squash(b)
        g, f = sb.find("if(!WC_CullRan()){R_HiZ_ForgetView();return;}"), sb.find("R_BindVertexArray(world_vao);")
        if g < 0 or f < 0 or g > f:
            fail("%s: R_DrawWorldCulled must ask WC_CullRan () before its first bind, and forget the kept "
                 "view when it says no -- a dropped dispatch leaves the indirect buffer as an older frame "
                 "left it, and keeps no MVP for the pyramid this frame builds (#340 P5c, P5d)" % rel)
    b = body_named(root, rel, "WC_CullRan")
    if b is not None and "if(R_GPU()&&!wc_cull_ran)" not in squash(b):
        fail("%s: WC_CullRan must answer no under -gpu when the frame's cull dispatches did not both run "
             "(#340 P5c)" % rel)
    b = body_named(root, rel, "WC_StatsRequest")
    if b is not None and "GL_BindBuffer(GL_SHADER_STORAGE_BUFFER,cull_stats_ssbo);" \
            "t=RG_ReadBufferAsync(GL_SHADER_STORAGE_BUFFER,0,8*sizeof(unsignedint));" not in squash(b):
        fail("%s: WC_StatsRequest must read the eight counters of cull_stats_ssbo asynchronously (#340 P5c, "
             "open question 5)" % rel)
    b = body_named(root, rel, "WC_StatsCollect")
    if b is not None and "RG_ReadbackCollect(wc_stats_ticket[0],counts,sizeof(counts));" not in squash(b):
        fail("%s: WC_StatsCollect must collect the oldest read first, so the lines print in frame order "
             "(#340 P5c)" % rel)
    b = body_named(root, rel, "R_FreeWorldCull")
    if b is not None:
        sb = squash(b)
        for prog in ("cull_clear_prog", "cull_mark_prog"):
            if "R_DeleteProgram(%s);" % prog not in sb:
                fail("%s: R_FreeWorldCull must delete %s through R_DeleteProgram -- it runs at every map "
                     "load, and a raw delete under -gpu is a routed call left behind (#340 P5c)" % (rel, prog))
        if "while(wc_stats_npending>0)RG_ReadbackDiscard(wc_stats_ticket[--wc_stats_npending]);" not in sb:
            fail("%s: R_FreeWorldCull must discard the gl_hiz_stats reads in flight -- left to the ring's abandon "
                 "timeout they hold slots the new map's requests are refused for (#340 P5c)" % rel)
        for kept in ("cull_cpu_surfs", "cull_cpu_marks", "cull_bucket_first"):
            if not re.search(r"\bfree\(%s\);%s=NULL;" % (kept, kept), sb):
                fail("%s: R_FreeWorldCull must free %s, what worldcull_verify reads -- it runs at every map "
                     "load (#340 P5c)" % (rel, kept))
        for buf in COMPUTE_BUFFERS[rel]:
            if "R_DeleteBuffers(1,&%s);" % buf not in sb:
                fail("%s: R_FreeWorldCull must delete %s through R_DeleteBuffers (#340 P5c)" % (rel, buf))

    rf = "engine/h2shared/rg_frame.c"
    b = body_named(root, rf, "RG_DrawElementsIndirect")
    if b is not None:
        sb = squash(b)
        at = 0
        for step in RG_INDIRECT_ORDER:
            i = sb.find(step, at)
            if i < 0:
                fail("%s: RG_DrawElementsIndirect must make `%s` after the steps before it -- the command is "
                     "inside the bound indirect buffer, both buffers are stamped read, the draw is RGD_INDIRECT "
                     "(#340 P5c)" % (rf, step))
                break
            at = i + len(step)
    fr = strip_c_comments((root / rf).read_text(errors="replace"))
    if not re.search(r"#\s*define\s+RG_INDIRECT_CMD_BYTES\s+20u\b", fr):
        fail("%s: RG_INDIRECT_CMD_BYTES must be 20, GL's DrawElementsIndirectCommand and "
             "SDL_GPUIndexedIndirectDrawCommand (#340 P5c)" % rf)
    wc = strip_c_comments((root / rel).read_text(errors="replace"))
    if not re.search(r"\}\s*gpu_indirect_cmd_t\s*;\s*/\*\s*20 bytes", (root / rel).read_text(errors="replace")) or \
            len(re.findall(r"\bunsigned\s+int\s+\w+\s*;", wc[wc.find("typedef struct {\n\tunsigned int\tcount;"):
                                                             wc.find("gpu_indirect_cmd_t;")])) != 5:
        fail("%s: gpu_indirect_cmd_t must be five unsigned ints, 20 bytes -- what RG_DrawElementsIndirect "
             "hands SDL as a command (#340 P5c)" % rel)
    for fn, want, why in RG_READBACK_PINS:
        b = body_named(root, rf, fn)
        if b is not None and want not in squash(b):
            fail("%s: %s must make `%s` -- %s (#340 P5c)" % (rf, fn, want, why))
    b = body_named(root, rf, "RGF_SubmitMidFrame")
    if b is not None and squash(b).count("RGF_ReadbacksSubmitted(NULL,false);") != 2:
        fail("%s: RGF_SubmitMidFrame must fail the reads it carried on each failure, the submit's and the "
             "wait's (#340 P5c)" % rf)
    rr = "engine/h2shared/rg_resource.c"
    b = body_named(root, rr, "RG_Res_UnitHolds")
    fd = body_named(root, rr, "RG_Res_ForDraw")
    if b is not None and fd is not None and (
            "returnt&&t->defined&&t->type==type;" not in squash(b) or
            "if(t&&t->defined&&t->type==type)" not in squash(fd)):
        fail("%s: RG_Res_UnitHolds must be RG_Res_ForDraw's first test, `t && t->defined && t->type == "
             "type`: a dispatch skips the submit and wait only when every sampler gets a placeholder "
             "(#340 P5c)" % rr)
    rb = "engine/h2shared/rg_buffer.c"
    b = body_named(root, rb, "RG_Buf_Indirect")
    if b is not None and "if(offset<0||offset%4||(Uint64)offset+bytes>b->size)" not in squash(b):
        fail("%s: RG_Buf_Indirect must refuse a command outside its buffer or off 4-byte alignment -- "
             "GL draws nothing then, a Vulkan read past the buffer is undefined (#340 P5c)" % rb)
    b = body_named(root, rb, "RG_ReadBufferAsync")
    if b is not None and "returnRG_Frame_ReadbackRequest(&r);" not in squash(b):
        fail("%s: RG_ReadBufferAsync must hand the region to RG_Frame_ReadbackRequest (#340 P5c)" % rb)


# R_BuildHiZForNextFrame, whitespace dropped (#340 P5d): in this order.
HIZ_BUILD_ORDER = (
    "hiz_pyramid_valid=false;",
    "if(R_GPU()){dropped=RG_ComputeDropped();drawsdropped=RG_DrawsDropped();"
    "WC_HiZCopyDraw(scene_depth_tex,scene_w,scene_h);}else#endif{",
    "R_UseProgram(hiz_copy_prog);R_BindTextureSlot(0,scene_depth_tex);",
    "hiz_params.size[0]=scene_w;hiz_params.size[1]=scene_h;hiz_params.size[2]=0;hiz_params.size[3]=0;",
    "GL_Upload(GL_UNIFORM_BUFFER,&hiz_params,sizeof(hiz_params),&ubo,&ofs);",
    "R_DispatchCompute((scene_w+7)/8,(scene_h+7)/8,1);",
    "R_UseProgram(hiz_reduce_prog);R_BindTextureSlot(0,hiz_pyramid_tex);",
    "memset(&cull_params,0,sizeof(cull_params));",
    "cull_params.reduce2[1]=gl_clipcontrol_able?1:0;",
    'if(R_GPU())RG_UniformBlockFlushed("CullParams");else',
    "GL_Upload(GL_UNIFORM_BUFFER,&cull_params,sizeof(cull_params),&ubo,&ofs);",
    "R_DispatchCompute((dst_w+7)/8,(dst_h+7)/8,1);",
    "if(R_GPU()&&(RG_ComputeDropped()!=dropped||RG_DrawsDropped()!=drawsdropped))return;",
    "hiz_pyramid_valid=true;",
)


def check_hiz(root):
    """#340 P5d: the Hi-Z pyramid under -gpu."""
    rel = "engine/h2shared/gl_worldcull.c"
    if not (root / rel).is_file():
        fail("%s: missing -- the #340 P5d pins have nothing to read" % rel)
        return
    code = strip_c_comments((root / rel).read_text(errors="replace"))
    if not re.search(r"^static\s+hiz_params_t\s+hiz_params\s*;", code, re.M):
        fail("%s: hiz_params must be a file-scope hiz_params_t: the registered mirror outlives the call "
             "(#340 P5d)" % rel)
    b = body_named(root, rel, "WC_BindHizParamsBlock")
    if b is not None:
        m = re.search(r"#\s*ifdef\s+USE_SDL_GPU\b(.*?)#\s*endif", b, re.S)
        g = re.search(r"\bgl\w+_fp\b", b)
        if not m or squash(m.group(1)) != ('if(R_GPU()){RG_UniformBlockRegister("HizParams",&hiz_params,'
                                           'sizeof(hiz_params));return;}') or not g or g.start() < m.start():
            fail("%s: WC_BindHizParamsBlock's SDL_GPU arm must be exactly `if (R_GPU ()) { "
                 "RG_UniformBlockRegister (\"HizParams\", &hiz_params, sizeof(hiz_params)); return; }`, "
                 "ahead of every GL call (#340 P5d)" % rel)
    red = root / "engine/shaders/hiz_reduce_comp.glsl"
    rs = squash(strip_c_comments(red.read_text(errors="replace"))) if red.is_file() else ""
    if "if(u_creduce2.y!=0)r=min(min(va,vb),min(vc,vd));elser=max(max(va,vb),max(vc,vd));" not in rs:
        fail("engine/shaders/hiz_reduce_comp.glsl: the reduce must keep the farthest depth -- min under "
             "reversed-Z (u_creduce2.y), max forward -- or the pyramid occludes what is in front of it "
             "(#340 P5d)")
    shader = root / "engine/shaders/hiz_copy_comp.glsl"
    if not shader.is_file() or not re.search(r"\bUBO\s*\(\s*0\s*\)\s*uniform\s+HizParams\s*\{",
                                             strip_c_comments(shader.read_text(errors="replace"))):
        fail("engine/shaders/hiz_copy_comp.glsl: the copy's block must be `UBO(0) uniform HizParams` -- the "
             "name the mirror is registered by (#340 P5d)")
    b = body_named(root, rel, "R_BuildHiZForNextFrame")
    if b is not None:
        sb = squash(b)
        at = 0
        for step in HIZ_BUILD_ORDER:
            i = sb.find(step, at)
            if i < 0:
                fail("%s: R_BuildHiZForNextFrame must make `%s` after the steps before it -- the pyramid "
                     "invalid until the end, each dispatch's block filled and flushed or uploaded before it, "
                     "a dropped level noticed (#340 P5d)" % (rel, step))
                break
            at = i + len(step)
        if sb.count('RG_UniformBlockFlushed("CullParams")') != 1:
            fail("%s: R_BuildHiZForNextFrame must flush CullParams in one place (#340 P5d)" % rel)
        if 'RG_UniformBlockFlushed("HizParams")' in sb:
            fail("%s: R_BuildHiZForNextFrame flushes HizParams, which only GL's compute copy reads -- -gpu's "
                 "copy is a draw (#340 P5f)" % rel)
    b = body_named(root, rel, "R_HiZ_EnsureResources")
    if b is not None:
        sb = squash(b)
        for prog, name in (("hiz_reduce_prog", "u_src"),):
            if ('R_UseProgram(%s);loc=R_ProgramSamplerLoc(%s,"%s");R_ProgramSamplerUnit(%s,loc,"%s",0);'
                    % (prog, prog, name, prog, name)) not in sb:
                fail("%s: R_HiZ_EnsureResources must name %s's unit, 0, through R_ProgramSamplerUnit -- the "
                     "Vulkan SPIR-V keeps only its slot, and an unmapped sampler reads a placeholder "
                     "(#340 P5d)" % (rel, name))
    b = body_named(root, rel, "R_HiZ_ResolveStandaloneDepth")
    if b is not None:
        sb = squash(b)
        for pin, why in (
                ("GLenumfmt=GL_DEPTH_COMPONENT24,attach=GL_DEPTH_ATTACHMENT;", "GL keeps its depth-only copy"),
                ("#ifdefUSE_SDL_GPUif(R_GPU()){fmt=GL_DEPTH24_STENCIL8;attach=GL_DEPTH_STENCIL_ATTACHMENT;}#endif",
                 "-gpu copies depth only between textures of the scene's own format"),
                ("ok=R_BlitFramebuffer(0,0,scene_w,scene_h,0,0,scene_w,scene_h,GL_DEPTH_BUFFER_BIT,GL_NEAREST);",
                 "the copy's answer is kept"),
                ("returnok?hiz_resolve_depth_tex:0;", "a declined copy leaves no pyramid, not an older "
                 "frame's depth")):
            if pin not in sb:
                fail("%s: R_HiZ_ResolveStandaloneDepth must make `%s` -- %s (#340 P5d)" % (rel, pin, why))
    b = body_named(root, rel, "WC_ReadPyramid")
    if b is not None:
        sb = squash(b)
        if "R_ReadTexImage(GL_TEXTURE_2D,hiz_pyramid_tex,mip,GL_RED,GL_FLOAT,p->lv[mip])" not in sb or \
                "*off+=WC_PyramidOff(p,mip);" not in sb:
            fail("%s: WC_ReadPyramid must read each level back through R_ReadTexImage and hold it to the "
                 "reduce of the one below (#340 P5d)" % rel)
    else:
        fail("%s: no WC_ReadPyramid -- worldcull_verify cannot follow Hi-Z (#340 P5d)" % rel)
    b = body_named(root, rel, "R_DispatchWorldCull")
    if b is not None:
        sb = squash(b)
        m, v = sb.find("R_DispatchCompute((cull_num_marksurfs+63)/64,1,1);"), \
            sb.find("if(wc_verify_pending){wc_verify_pending=false;WC_Verify();}")
        if m < 0 or v < m:
            fail("%s: R_DispatchWorldCull must run a pending worldcull_verify after the mark dispatch -- the "
                 "pyramid it read is rebuilt at the frame's end (#340 P5d)" % rel)
    b = body_named(root, rel, "R_WorldCull_Verify_f")
    if b is not None and "if(cull_initialized&&gl_hiz_cull.integer&&wc_last_hiz)wc_verify_pending=true;" \
            "elseWC_Verify();" not in squash(b):
        fail("%s: worldcull_verify with Hi-Z on must wait for the next mark dispatch (#340 P5d)" % rel)
    b = body_named(root, rel, "WC_CpuAccepts")
    if b is not None:
        sb = squash(b)
        h, f, d = sb.find("if(p){inth=WC_CpuHiZ(s,p);"), sb.find("<-512.0f"), sb.find("if(seen[ms->surf_idx])")
        if h < 0 or f < 0 or d < 0 or not f < h < d:
            fail("%s: WC_CpuAccepts must run the Hi-Z test between the frustum's and the dedup, as "
                 "cull_mark_comp does (#340 P5d)" % rel)

    rc = "engine/h2shared/rg_compute.c"
    b = body_named(root, rc, "RGC_ImageSampled")
    if b is None or "if(RG_Res_ImageSampled(im->binding,st->samplers[i].unit,(rg_textype_t)st->samplers[i].type))" \
            not in squash(b):
        fail("%s: RGC_ImageSampled must ask every sampler of the stage whether it reads the image's texture "
             "(RG_Res_ImageSampled, #340 P5d)" % rc)
    b = body_named(root, rc, "RG_DispatchCompute")
    if b is not None and "target|=RG_Res_UnitIsTarget(st->samplers[i].unit,(rg_textype_t)st->samplers[i].type);" \
            not in squash(b):
        fail("%s: RG_DispatchCompute must end the segment when a sampler reads the target's texture, so a "
             "clear pending on it lands before the dispatch reads it (#340 P5d)" % rc)
    rf = "engine/h2shared/rg_frame.c"
    b, e = body_named(root, rf, "RG_Frame_ComputeBegin"), body_named(root, rf, "RG_Frame_ComputeEnd")
    if b is None or e is None or not squash(b).endswith("rgf_compute_bind=true;returnrgf_cmd;") or \
            not squash(e).startswith("{rgf_compute_bind=false;"):
        fail("%s: RG_Frame_ComputeBinding must be true from RG_Frame_ComputeBegin's success to "
             "RG_Frame_ComputeEnd alone -- a draw sampling its own target must still get the placeholder "
             "(#340 P5d)" % rf)
    rr = "engine/h2shared/rg_resource.c"
    b = body_named(root, rr, "RG_Res_ImageSampled")
    if b is not None and "returnname&&sunit<RT_MAX_TEXTURE_UNITS&&(int)type<RG_TT_COUNT&&" \
            "rgt_units[sunit][type]==name;" not in squash(b):
        fail("%s: RG_Res_ImageSampled must compare the image unit's texture with the sampler unit's, for "
             "the sampler's dimensionality (#340 P5d)" % rr)
    b = body_named(root, rr, "RG_Res_StorageScratch")
    if b is not None:
        sb = squash(b)
        for pin, why in (
                ("sc=RGT_Scratch(is3d?SDL_GPU_TEXTURETYPE_3D:SDL_GPU_TEXTURETYPE_2D,t->fmt,"
                 "RGT_StorageUsage(u->access),size[0],size[1],size[2]);",
                 "a scratch of the level's size and format, with the storage usage the bind asked for"),
                ("*preload=!(u->access==GL_WRITE_ONLY&&cover[0]>=size[0]&&cover[1]>=size[1]&&"
                 "cover[2]>=size[2]);", "GL keeps what a dispatch does not store"),
                ("b->texture=sc;b->mip_level=0;b->layer=0;b->cycle=false;", "the pass writes the scratch"),
                ("home->texture=t->tex;home->mip_level=b->mip_level;home->layer=b->layer;",
                 "the level the scratch is copied back to is the one GL bound")):
            if pin not in sb:
                fail("%s: RG_Res_StorageScratch must make `%s` -- %s (#340 P5d)" % (rr, pin, why))
    else:
        fail("%s: no RG_Res_StorageScratch (#340 P5d)" % rr)
    b = body_named(root, rr, "RGT_Scratch")
    su = body_named(root, rr, "RGT_StorageUsage")
    if b is not None and ("ci.usage=usage;ci.width=w;" not in squash(b) or "SAMPLER" in squash(b) or su is None or
                          "SAMPLER" in squash(su) or "GRAPHICS" in squash(su)):
        fail("%s: RGT_Scratch must make the scratch with storage usage alone -- with SAMPLER SDL's resting "
             "state for it is the graphics stages', and the copy out after the pass races (#340 P5d)" % rr)


# Each SSAO compute program's variable in gl_ssao.c, and its shader.
SSAO_STAGES = (("ss_prep_prog", "ssao_prepare_comp.glsl"), ("ss_mip_prog", "ssao_mip_comp.glsl"),
               ("ss_eval_prog[q]", "ssao_evaluate_comp.glsl"), ("ss_filter_prog", "ssao_filter_comp.glsl"))


def check_ssao(root):
    """#340 P5e: SSAO under -gpu."""
    rel = "engine/h2shared/gl_ssao.c"
    if not (root / rel).is_file():
        fail("%s: missing -- the #340 P5e pins have nothing to read" % rel)
        return
    code = strip_c_comments((root / rel).read_text(errors="replace"))
    if not re.search(r"^static\s+ssao_params_t\s+ss_params\s*;", code, re.M):
        fail("%s: ss_params must be a file-scope ssao_params_t: the registered mirror outlives the call "
             "(#340 P5e)" % rel)
    inc = root / "engine/shaders/ssao.inc"
    if not inc.is_file() or not re.search(r"\bSSAO_PARAMS_BIND\s+uniform\s+SsaoParams\s*\{",
                                          strip_c_comments(inc.read_text(errors="replace"))):
        fail("engine/shaders/ssao.inc: the block must be `SSAO_PARAMS_BIND uniform SsaoParams` -- the name the "
             "mirror is registered by (#340 P5e)")
    b = body_named(root, rel, "SS_BuildPrograms")
    if b is not None and ('#ifdefUSE_SDL_GPUif(R_GPU())RG_UniformBlockRegister("SsaoParams",&ss_params,'
                          'sizeof(ss_params));else#endif{R_GenBuffers(1,&ss_ubo);') not in squash(b):
        fail("%s: SS_BuildPrograms must register ss_params as SsaoParams under -gpu, in place of ss_ubo "
             "(#340 P5e)" % rel)
    b = body_named(root, rel, "SS_Upload")
    if b is not None and not squash(b).startswith('{#ifdefUSE_SDL_GPUif(R_GPU()){RG_UniformBlockFlushed('
                                                  '"SsaoParams");return;}#endif'):
        fail("%s: SS_Upload must open with `if (R_GPU ()) { RG_UniformBlockFlushed (\"SsaoParams\"); return; }`"
             ": each upload is its own flush, or a dispatch pushes another's settings (#340 P5e)" % rel)
    b = body_named(root, rel, "R_SSAO_CaptureWorld")
    if b is not None:
        sb = squash(b)
        u, d = sb.find("SS_Upload();"), sb.find("R_DispatchCompute(")
        if u < 0 or d < u:
            fail("%s: R_SSAO_CaptureWorld must upload its params before the prepare dispatch (#340 P5e)" % rel)
        if "if(!SS_Active()){if(r_ssao.integer>0&&ss_unsupported)ss_unsupported_scenes++;return;}" not in sb:
            fail("%s: R_SSAO_CaptureWorld must count the scenes the device held SSAO off for "
                 "(decision 12, #340 P5e)" % rel)
    b = body_named(root, rel, "R_SSAO_Apply")
    if b is not None:
        sb = squash(b)
        at = 0
        for step, why in (
                ("R_TexSubImage2D(GL_TEXTURE_2D,ss_mismatch,0,0,0,ss_mismatch_w,ss_mismatch_h,"
                 "GL_RED_INTEGER,GL_UNSIGNED_INT,zeros);", "the tile tags cleared"),
                ("R_BindImageTexture(level,ss_pyramid,q_min(level,ss_levels-1),GL_FALSE,0,"
                 "level==0?GL_READ_WRITE:GL_WRITE_ONLY,GL_RG16F);",
                 "mip 0 bound read-write: the mip pass reads the prepared world depth back"),
                ("R_BindImageTexture(5,ss_mismatch,0,GL_FALSE,0,GL_READ_WRITE,GL_R32UI);",
                 "the tile tags bound read-write: imageAtomicOr"),
                ("R_UseProgram(ss_mip_prog);R_DispatchCompute(", "then the mip dispatch"),
                ("ss_params.settings[2]=0.0f;SS_Upload();", "the first filter's params uploaded"),
                ("R_DispatchCompute((ss_aow+15)/16,(ss_aoh+7)/8,1);", "the first filter"),
                ("ss_params.settings[2]=1.0f;SS_Upload();", "the second filter's"),
                ("R_DispatchCompute((ss_aow+15)/16,(ss_aoh+7)/8,1);", "the second filter"),
                ("SS_Upload();", "the composite's"),
                ("R_DrawArrays(GL_TRIANGLES,0,3);", "the composite")):
            i = sb.find(step, at)
            if i < 0:
                fail("%s: R_SSAO_Apply must make `%s` after the steps before it -- %s (#340 P5e)"
                     % (rel, step, why))
                break
            at = i + len(step)
    b = body_named(root, rel, "R_SSAO_WantsSceneFBO")
    if b is not None:
        sb = squash(b)
        if re.search(r"if\(R_GPU\(\)\)returnfalse;", sb):
            fail("%s: R_SSAO_WantsSceneFBO must not answer no for all of -gpu (#340 P5e)" % rel)
        if not sb.endswith("why=SS_DeviceWhy();if(why&&!ss_said){ss_said=true;Con_Printf(\"r_ssao:thisdevicehas%s,"
                           "SSAOisoff\\n\",why);}returnwhy==NULL;"):
            fail("%s: R_SSAO_WantsSceneFBO must take the device's answer (SS_DeviceWhy), print a failure once and "
                 "answer by it (decision 12, #340 P5e)" % rel)
    b = body_named(root, rel, "SS_DeviceWhy")
    if b is not None and not squash(b).startswith("{if(ss_probed)returnss_unsupported;ss_probed=true;ss_unsupported=NULL;"):
        fail("%s: SS_DeviceWhy must ask the device once and keep the answer in ss_unsupported, which renderer_status "
             "reads whatever r_ssao is (decision 12, #340 P5e)" % rel)
    b = body_named(root, rel, "R_SSAO_Status")
    if b is not None and "elseif(SS_DeviceWhy())state=SS_DeviceWhy();" not in squash(b):
        fail("%s: R_SSAO_Status must ask the device (SS_DeviceWhy), not a reason cached only when r_ssao was on "
             "(decision 12, #340 P5e)" % rel)
    b = body_named(root, rel, "R_SSAO_Shutdown")
    if b is not None and "ss_probed=ss_said=false;" not in squash(b):
        fail("%s: R_SSAO_Shutdown must forget the device's answer: a vid_restart may bring another (#340 P5e)" % rel)
    b = body_named(root, "engine/h2shared/gl_vidsdl.c", "GL_RendererStatus_f")
    if b is not None and not re.search(r"\bR_SSAO_Status\s*\(\s*\)\s*;", b):
        fail("gl_vidsdl.c: renderer_status must print R_SSAO_Status -- the fallback is counted there "
             "(decision 12, #340 P5e)")
    b = body_named(root, rel, "SS_EnsureTargets")
    if b is not None:
        sb = squash(b)
        want = ("#ifdefUSE_SDL_GPUif(R_GPU()){R_BindImageTexture(0,ss_pyramid,0,GL_FALSE,0,GL_READ_WRITE,GL_RG16F);"
                "R_BindImageTexture(1,ss_mismatch,0,GL_FALSE,0,GL_READ_WRITE,GL_R32UI);"
                "R_BindImageTexture(0,0,0,GL_FALSE,0,GL_READ_ONLY,GL_R8);"
                "R_BindImageTexture(1,0,0,GL_FALSE,0,GL_READ_ONLY,GL_R8);}#endif")
        i, d = sb.find(want), sb.find("ss_mismatch=SS_Tex2D(")
        if i < 0 or d < 0 or i < d:
            fail("%s: SS_EnsureTargets must bind the pyramid and the tile tags read-write under -gpu once they "
                 "are made, and unbind them: SDL_GPU fixes usage at creation, and the prepare's write-only bind "
                 "would make the pyramid without SIMULTANEOUS storage, re-made (mip 0 lost) at the mip pass (#340 P5e)"
                 % rel)
    b = body_named(root, rel, "SS_UploadHilbert")
    if b is not None:
        sb = squash(b)
        if ("#ifdefUSE_SDL_GPUif(R_GPU()){staticGLuintwide[64*64];for(x=0;x<64*64;x++)wide[x]=data[x];"
                "ss_hilbert=SS_Tex2D(1,GL_R32UI,64,64,GL_NEAREST);R_TexSubImage2D(GL_TEXTURE_2D,ss_hilbert,0,0,0,"
                "64,64,GL_RED_INTEGER,GL_UNSIGNED_INT,wide);return;}#endif"
                "ss_hilbert=SS_Tex2D(1,GL_R16UI,64,64,GL_NEAREST);") not in sb:
            fail("%s: SS_UploadHilbert must make the table R32UI under -gpu, and R16UI on GL: SDL_GPU refuses "
                 "SAMPLER on an 8- or 16-bit integer format (#340 P5e)" % rel)
    # the compute stages' units: each sampler's TEXBIND2 unit, -gpu alone
    m = re.search(r"#\s*define\s+SSAO_TEX_UNIT\s+(\d+)", code)
    base = int(m.group(1)) if m else None
    b = body_named(root, rel, "SS_BindSamplers")
    if b is not None and base is not None:
        arm = re.search(r"#\s*ifdef\s+USE_SDL_GPU\s*if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*(\{.*?\n\t\})\s*#\s*endif", b, re.S)
        if not arm:
            fail("%s: SS_BindSamplers must name the compute stages' units in an `#ifdef USE_SDL_GPU / if (R_GPU "
                 "())` arm -- GL's TEXBIND2 says them already, and GL's calls stay what they were (#340 P5e)"
                 % rel)
        else:
            sa = squash(arm.group(1))
            outside = squash(b.replace(arm.group(0), ""))
            for prog, sh in SSAO_STAGES:
                src = strip_c_comments((root / "engine/shaders" / sh).read_text(errors="replace"))
                for unit, name in re.findall(r"TEXBIND2\s*\(\s*(\d+)\s*,\s*\d+\s*\)\s*uniform\s+\w+\s+(\w+)\s*;", src):
                    k = int(unit) - base
                    u = "SSAO_TEX_UNIT" + ("+%d" % k if k else "")
                    want = 'loc=R_ProgramSamplerLoc(%s,"%s");R_ProgramSamplerUnit(%s,loc,"%s",%s);' % (
                        prog, name, prog, name, u)
                    if want not in sa:
                        fail("%s: SS_BindSamplers' -gpu arm must make `%s` -- %s's TEXBIND2 unit %s; a sampler "
                             "with no unit reads a placeholder under -gpu (#340 P5e)" % (rel, want, sh, unit))
                    if "R_ProgramSamplerUnit(%s," % prog in outside:
                        fail("%s: SS_BindSamplers names %s's units outside the -gpu arm -- GL's calls change "
                             "(#340 P5e)" % (rel, prog))
    wc = "engine/h2shared/gl_worldcull.c"
    b = body_named(root, wc, "R_HiZ_EnsureResources")
    if b is not None:
        sb = squash(b)
        want = ('#ifdefUSE_SDL_GPUif(R_GPU()){GLintloc;R_UseProgram(hiz_reduce_prog);'
                'loc=R_ProgramSamplerLoc(hiz_reduce_prog,"u_src");R_ProgramSamplerUnit(hiz_reduce_prog,loc,"u_src",0);'
                'R_UseProgram(0);}#endif')
        if want not in sb:
            fail("%s: R_HiZ_EnsureResources must name the Hi-Z samplers' units under -gpu alone -- TEXBIND(0) "
                 "says them to GL, whose calls stay what they were before P5d (#340 P5e)" % wc)


# (function, what it must hold, whitespace dropped, why), #340 P5f.
COMPUTE_WAIT_PINS = (
    ("engine/h2shared/rg_compute.c", "RGC_Bind",
     "for(i=0;i<st->num_rotex;i++){constrgsampler_t*s=&st->rotex[i];",
     "each read-only storage texture is bound"),
    ("engine/h2shared/rg_compute.c", "RGC_Bind",
     "if(!RG_Res_StorageRead(s->unit,(rg_textype_t)s->type,(rg_sampclass_t)s->sclass,false,&rot[s->binding]))"
     "returnfalse;",
     "from the texture its GL unit holds, or the placeholder (a compute read: false)"),
    ("engine/h2shared/rg_compute.c", "RGC_ImageSampled",
     "for(i=0;i<st->num_rotex;i++){if(RG_Res_ImageSampled(im->binding,st->rotex[i].unit,"
     "(rg_textype_t)st->rotex[i].type))returntrue;}",
     "a level read as a read-only storage texture and written is written through a scratch: SDL moves the "
     "whole texture to the read layout when it is bound"),
    ("engine/h2shared/rg_compute.c", "RG_DispatchCompute",
     "for(i=0;i<st->num_rotex;i++)target|=RG_Res_UnitIsTarget(st->rotex[i].unit,(rg_textype_t)st->rotex[i].type);"
     "cmd=RG_Frame_ComputeBegin(target,samples,(Uint32)st->num_samplers,(Uint32)(st->num_images+st->num_rwssbos+st->num_samplers+st->num_rotex+st->num_ssbos));",
     "a read-only storage texture ends the segment that draws into it, and is no sample: SDL's barrier into "
     "its layout has the compute stage in its second scope, so it takes no wait"),
    ("engine/h2shared/rg_resource.c", "RG_Res_StorageRead",
     "SDL_GPUTextureUsageFlagsneed=graphics?SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ"
     ":SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ;",
     "the usage a read needs is its stage's: COMPUTE_STORAGE_READ for a dispatch, GRAPHICS_STORAGE_READ for a "
     "draw (#340 P7c)"),
    ("engine/h2shared/rg_resource.c", "RG_Res_StorageRead",
     "if(t->usage&need)RGT_Realize(t);",
     "only a texture declared with storage-read usage is realized: made here it would be a new object, and "
     "whatever it held lost"),
    ("engine/h2shared/rg_resource.c", "RG_Res_StorageRead",
     "if(graphics&&t->tex&&RG_Frame_TargetHolds(t->tex))RG_NoteUnhandled(",
     "a draw never reads, as a storage texture, the texture it renders into (#340 P7c)"),
    ("engine/h2shared/rg_resource.c", "RG_Res_StorageRead",
     "elseif(t->tex&&(t->tex_usage&need)){t->read_segment=RG_Frame_Segment();",
     "only a texture made with the read's storage usage is bound"),
    ("engine/h2shared/rg_resource.c", "RG_Res_StorageRead",
     '(dispatchdropped)");if(!graphics)returnfalse;}',
     "a texture on the unit that cannot be read drops the dispatch: a placeholder in its place would be read as "
     "the pyramid"),
    ("engine/h2shared/rg_resource.c", "RG_Res_StorageRead",
     "if(!graphics)returnfalse;}if(graphics){",
     "a dispatch is dropped rather than read a placeholder as data; only a draw goes on to one (#340 P7c)"),
    ("engine/h2shared/rg_frame.c", "RGF_EndSegment",
     "if(!RGF_CopyPass()){rgf_dropped+=rgf_numdraws;rgf_numdraws=0;}",
     "draws lost with a failed copy pass are counted: the Hi-Z copy's caller checks RG_DrawsDropped"),
    ("engine/h2shared/rg_resource.c", "RG_Res_StorageRead",
     "if(type==RG_TT_2D&&sclass==RG_SC_FLOAT&&rgt_ph_storage_read){*out=rgt_ph[RG_SC_FLOAT][RG_TT_2D];returntrue;}",
     "anything else reads the 2D float placeholder (the cull's pyramid with Hi-Z off)"),
    ("engine/h2shared/rg_shader.c", "RG_Reflect",
     "elseif(v->b==SPV_ScUniformConstant&&ty->op==SPV_OpTypeImage&&ty->f==1)",
     "a texture with no sampler is SDL_GPU's read-only storage texture"),
    ("engine/h2shared/rg_shader.c", "RG_CheckStage",
     "if(out->num_rotex!=refl->ro_storage_textures)",
     "its count is the reflection row's, which the pipeline is created with"),
    ("engine/h2shared/rg_shader.c", "RG_CheckStage",
     "intslot=(int)out->rotex[i].binding-refl->samplers;",
     "its slot counts from the first binding past the samplers"),
    ("engine/h2shared/rg_shader.c", "RG_ProgramSamplerUnit",
     "for(i=0;i<p->stage[s].num_rotex;i++){if(!strcmp(p->stage[s].rotex[i].name,name)&&"
     "p->stage[s].rotex[i].unit!=(Uint8)unit){p->stage[s].rotex[i].unit=(Uint8)unit;RG_BIND_CHANGED();}}",
     "its GL unit is named the way a sampler's is"),
    ("engine/h2shared/gl_worldcull.c", "WC_HiZCopyDrawEnsure",
     "R_BindImageTexture(0,hiz_pyramid_tex,0,GL_FALSE,0,GL_READ_ONLY,GL_R32F);"
     "R_BindImageTexture(0,hiz_pyramid_tex,0,GL_FALSE,0,GL_WRITE_ONLY,GL_R32F);"
     "R_BindImageTexture(0,0,0,GL_FALSE,0,GL_READ_ONLY,GL_R32F);",
     "the pyramid's read-only storage use, and the reduce's writes, declared before the copy's draw makes "
     "the texture: SDL_GPU fixes usage at creation"),
    ("engine/h2shared/gl_worldcull.c", "WC_HiZCopyDrawEnsure",
     "R_FramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,hiz_pyramid_tex,0);"
     "status=R_CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);R_BindFramebuffer(GL_DRAW_FRAMEBUFFER,prev);",
     "the copy draws into the pyramid's level 0, and the caller's framebuffer is put back"),
    ("engine/h2shared/gl_worldcull.c", "WC_HiZCopyDraw",
     "R_BindFramebuffer(GL_DRAW_FRAMEBUFFER,hiz_copy_fbo);R_SetViewport(0,0,scene_w,scene_h);",
     "the draw covers level 0, the size of the scene"),
    ("engine/h2shared/gl_worldcull.c", "WC_HiZCopyDraw",
     "R_UseProgram(hiz_copy_draw_prog);R_BindTextureSlot(0,scene_depth_tex);R_BindVertexArray(hiz_copy_vao);"
     "R_DrawArrays(GL_TRIANGLES,0,3);",
     "one full-screen triangle sampling the scene depth on unit 0"),
    ("engine/h2shared/gl_worldcull.c", "WC_HiZCopyDraw",
     "R_BindFramebuffer(GL_DRAW_FRAMEBUFFER,prev);R_SetViewport(vp[0],vp[1],vp[2],vp[3]);",
     "the caller's framebuffer and viewport are put back"),
    ("engine/h2shared/gl_worldcull.c", "R_HiZ_EnsureResources",
     "if(R_GPU()&&!WC_HiZCopyDrawEnsure()){",
     "under -gpu the copy's draw is set up with the pyramid, or Hi-Z is off"),
    ("engine/h2shared/gl_worldcull.c", "R_HiZ_EnsureResources",
     "if(!hiz_copy_prog&&!WC_GPU()){hiz_copy_prog=R_Program_Create(RPROG_HIZ_COPY);",
     "GL keeps its compute copy; -gpu never builds it"),
    ("engine/h2shared/rg_frame.c", "RGF_SubmitMidFrame",
     "t0=SDL_GetTicksNS();ok=SDL_WaitForGPUFences(rg_dev,true,&fence,1);rgf_frame_mid_ns+=SDL_GetTicksNS()-t0;",
     "gpu_frametimes reports what the waits inside a frame cost"),
    ("engine/h2shared/rg_frame.c", "RG_Frame_End",
     "if(show&&rg_headless)swap=RGF_HeadlessTarget(&sw,&sh);",
     "-gpuheadless blits the scene into a stand-in, so a timed frame costs what a shown one does"),
    ("engine/h2shared/rg_device.c", "RG_CreateDevice",
     'rg_headless=COM_CheckParm("-gpuheadless")!=0;if(!rg_headless&&!SDL_ClaimWindowForGPUDevice(rg_dev,window))',
     "-gpuheadless is a command-line switch, and it alone skips the claim"),
    ("engine/h2shared/rg_device.c", "RG_Init",
     'Cmd_AddCommand("gpu_frametimes",RG_FrameTimes_f);',
     "gpu_frametimes is a command"),
)


def check_compute_waits(root):
    """#340 P5f: compute reads that need no fence wait, and the dev-only timing."""
    for rel, fn, pin, why in COMPUTE_WAIT_PINS:
        b = body_named(root, rel, fn)
        if b is not None and pin not in squash(b):
            fail("%s: %s must make `%s` -- %s (#340 P5f)" % (rel, fn, pin, why))
    b = body_named(root, "engine/h2shared/rg_resource.c", "RG_Res_StorageRead")
    if b is not None and "RGT_AddStorage" in b:
        fail("engine/h2shared/rg_resource.c: RG_Res_StorageRead must not add storage usage: a texture made "
             "again at a dispatch loses what it held (#340 P5f)")
    b = body_named(root, "engine/h2shared/rg_frame.c", "RGF_ReadbackFenceDone")
    if b is not None and "SDL_ReleaseGPUFence" in b:
        fail("engine/h2shared/rg_frame.c: RGF_ReadbackFenceDone must not release the fence: the frame fences "
             "own it and release it once (RGF_FencesWait), or it is released twice (#340 P5f)")
    b = body_named(root, "engine/h2shared/rg_compute.c", "RG_DispatchCompute")
    if b is not None:
        sb = squash(b)
        i = sb.find("for(i=0;i<st->num_rotex;i++)target|=")
        j = sb.find("cmd=RG_Frame_ComputeBegin(target,samples,(Uint32)st->num_samplers,(Uint32)(st->num_images+st->num_rwssbos+st->num_samplers+st->num_rotex+st->num_ssbos));")
        if i >= 0 and j > i and "samples" in sb[i:j]:
            fail("engine/h2shared/rg_compute.c: RG_DispatchCompute must not count a read-only storage texture "
                 "as a sample -- it would wait for nothing (#340 P5f)")
    # Dev-only: no cvar, no menu entry.
    for rel in ("engine/h2shared/rg_device.c", "engine/h2shared/rg_frame.c"):
        code = strip_c_comments((root / rel).read_text(errors="replace"))
        if re.search(r'cvar_t\s+\w+\s*=\s*\{\s*"gpu_(frametimes|fence_split|headless)', code):
            fail("%s: the P5f instrumentation is dev-only: a command and a command-line switch, no cvar "
                 "(#340 P5f, decision Q10)" % rel)
    # The shaders: the Vulkan arm reads with texelFetch from a texture with no
    # sampler, and GL's arm is the program it was.
    sh = root / "engine/shaders"

    def arms(name):
        src = strip_c_comments((sh / name).read_text(errors="replace")) if (sh / name).is_file() else ""
        m = re.search(r"#ifdef\s+VULKAN\s*\n(.*?)#else\s*\n(.*?)#endif", src.split("#include", 1)[-1], re.S)
        return src, (squash(m.group(1)), squash(m.group(2))) if m else ("", "")

    src, (vk, gl) = arms("hiz_reduce_comp.glsl")
    if not re.search(r"#ifdef\s+VULKAN\s*#extension\s+GL_EXT_samplerless_texture_functions\s*:\s*require\s*#endif"
                     r"\s*#include", src):
        fail("engine/shaders/hiz_reduce_comp.glsl: the Vulkan arm needs GL_EXT_samplerless_texture_functions, "
             "ahead of the #include (#340 P5f)")
    if vk != "TEXBIND(0)uniformtexture2Du_src;" or gl != "TEXBIND(0)uniformsampler2Du_src;":
        fail("engine/shaders/hiz_reduce_comp.glsl: u_src must be a texture2D under VULKAN and GL's sampler2D "
             "otherwise (#340 P5f)")
    src, (vk, gl) = arms("cull_mark_comp.glsl")
    if not re.search(r"#ifdef\s+VULKAN\s*#extension\s+GL_EXT_samplerless_texture_functions\s*:\s*require\s*#endif"
                     r"\s*#include", src):
        fail("engine/shaders/cull_mark_comp.glsl: the Vulkan arm needs GL_EXT_samplerless_texture_functions, "
             "ahead of the #include (#340 P5f)")
    if not vk.startswith("TEXBIND2(1,0)uniformtexture2Du_hiz_pyramid;") or \
            "ivec2size=textureSize(u_hiz_pyramid,mip);" not in vk or \
            "ivec2t=clamp(ivec2(floor(uv*vec2(size))),ivec2(0),size-1);" not in vk or \
            "returntexelFetch(u_hiz_pyramid,t,mip).r;" not in vk:
        fail("engine/shaders/cull_mark_comp.glsl: the Vulkan arm's HIZ_AT must be the nearest texel of the "
             "level, clamped to its edge: GL's GL_NEAREST_MIPMAP_NEAREST, GL_CLAMP_TO_EDGE sample (#340 P5f)")
    if gl != "TEXBIND2(1,0)uniformsampler2Du_hiz_pyramid;#defineHIZ_AT(uv,mip)textureLod(u_hiz_pyramid,uv,float(mip)).r":
        fail("engine/shaders/cull_mark_comp.glsl: GL's arm must be its sampler and HIZ_AT the textureLod it "
             "always made -- GL's program is unchanged (#340 P5f)")
    if squash(src).count("HIZ_AT(cuv+vec2(") != 4 or "textureLod(u_hiz_pyramid" in squash(src).replace(
            "#defineHIZ_AT(uv,mip)textureLod(u_hiz_pyramid", ""):
        fail("engine/shaders/cull_mark_comp.glsl: the four Hi-Z samples must go through HIZ_AT (#340 P5f)")
    frag = sh / "hiz_copy_frag.glsl"
    fs = squash(strip_c_comments(frag.read_text(errors="replace"))) if frag.is_file() else ""
    if "out_depth=vec4(texelFetch(u_scene_depth,ivec2(gl_FragCoord.xy),0).r,0.0,0.0,0.0);" not in fs:
        fail("engine/shaders/hiz_copy_frag.glsl: the copy must write the depth texel under the fragment, as "
             "hiz_copy_comp.glsl stores the one under its invocation (#340 P5f)")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--root", type=Path, default=ROOT)
    a = ap.parse_args(argv)
    root = a.root.resolve()
    eng = root / "engine"
    check_cmake(root)
    check_proc_loads(root)
    nseam = check_seams(root)
    check_internal_header(root)
    check_spirv_build(root)
    check_flake_glslang(root)
    check_blob_source(root)
    check_world_imm(root)
    check_stencil(root)
    check_buffers(root)
    check_storage(root)
    check_standin(root)
    check_translucency(root)
    check_points(root)
    check_fog(root)
    check_mirror(root)
    check_postprocess(root)
    check_render_targets(root)
    check_soft_particles(root)
    check_screen_warp(root)
    check_bloom(root)
    check_compute(root)
    check_compute_backend(root)
    check_light_cluster(root)
    check_world_cull(root)
    check_hiz(root)
    check_ssao(root)
    check_p6a(root)
    check_p6b(root)
    check_p6c(root)
    check_p6d(root)
    check_p6e(root)
    check_p6h(root)
    check_compute_waits(root)
    check_p7a(root)
    check_p7b(root)
    check_large_points(root)
    check_renderer_menu(root)
    check_vid_restart_gpu(root)
    check_p7c(root)
    check_prewarm(root)
    nfiles = 0
    rg_files = []
    for p in sorted(eng.rglob("*")):
        if p.suffix not in (".c", ".h") or not p.is_file():
            continue
        rel = p.relative_to(root)
        if "rust" in rel.parts and "target" in rel.parts:
            continue
        if re.match(r"rg_\w+\.[ch]$", p.name):
            rg_files.append(p)
            continue
        nfiles += 1
        check_c(p, rel)
    if not rg_files:
        fail("no engine/**/rg_*.c or rg_*.h found")
    for p in rg_files:
        code = strip_c_comments(p.read_text())
        if not re.search(r"#\s*ifndef\s+USE_SDL_GPU\s*\n\s*#\s*error\b", code):
            fail("%s: no `#ifndef USE_SDL_GPU / #error` guard" % p.relative_to(root))
    for e in errors:
        print("FAIL: " + e)
    if errors:
        print("test_rg_sources: %d failure(s)" % len(errors))
        return 1
    print("test_rg_sources: OK, %d backend files guarded, %d other engine sources reference it only "
          "under USE_SDL_GPU, CMake builds it into the desktop GL client alone; %d seam functions "
          "making GL calls all armed for SDL_GPU" % (len(rg_files), nfiles, nseam))
    return 0


if __name__ == "__main__":
    sys.exit(main())

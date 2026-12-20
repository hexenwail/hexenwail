import assert from 'node:assert/strict';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';

import { nonBlackPixelRatio } from '../lib/webgl-diagnostics.js';
import { extractEngineWebGLPrograms, expandShaderExpression, readShaderStage } from '../../scripts/webgl-engine-shader-smoke.mjs';

test('black-frame detector distinguishes visible and dark frames', () => {
  // Guard cases: null, undefined, empty, and a buffer shorter than one pixel.
  assert.equal(nonBlackPixelRatio(null), 0);
  assert.equal(nonBlackPixelRatio(undefined), 0);
  assert.equal(nonBlackPixelRatio(new Uint8Array(0)), 0);
  assert.equal(nonBlackPixelRatio(new Uint8Array(3)), 0);

  // Four all-zero pixels.
  assert.equal(nonBlackPixelRatio(new Uint8Array(16)), 0);

  assert.equal(nonBlackPixelRatio(new Uint8Array([
    64, 128, 192, 255,
    64, 128, 192, 255,
  ])), 1);
  assert.equal(nonBlackPixelRatio(new Uint8Array([
    0, 0, 0, 255,
    64, 128, 192, 255,
  ])), 0.5);
});

test('launcher blocks startup on a failed renderer self-test', async () => {
  const app = await readFile(new URL('../app.js', import.meta.url), 'utf8');
  assert.match(app, /runWebGLDiagnostics\(\)/);
  assert.match(app, /!state\.rendererReady/);
  assert.match(app, /\[renderer:error\]/);
});

// Both builds' self-tests need WebGL2, but the software build's checks only the
// palette blit, so its failure must not blame the GL renderer it does not use.
// GitHub #104.
test('a failed self-test names the test the build actually ran', async () => {
  const app = await readFile(new URL('../app.js', import.meta.url), 'utf8');
  assert.match(app, /const RENDERER_TEST_NAME = ENGINE_RENDERER === 'software' \? 'WebGL2 palette presenter' : 'WebGL2 renderer';/);
  assert.match(app, /ENGINE_RENDERER === 'software'\s*\?\s*runPresenterDiagnostics\(\)\s*:\s*runWebGLDiagnostics\(\)/);
  // Both failure messages go through it; neither hard-codes one build's name.
  assert.equal((app.match(/\$\{RENDERER_TEST_NAME\} self-test failed/g) || []).length, 2);
  assert.doesNotMatch(app, /'WebGL2 renderer self-test failed/);
  assert.doesNotMatch(app, /`WebGL2 renderer self-test failed/);
});

test('pixel-quality failures warn, structural failures throw', async () => {
  const diagnostics = await readFile(new URL('../lib/webgl-diagnostics.js', import.meta.url), 'utf8');

  // Structural: nothing can render, so refuse to start.
  assert.match(diagnostics, /throw new Error\('WebGL2 context creation failed'\)/);
  assert.match(diagnostics, /throw new Error\(`\$\{family\} shader compilation failed/);
  assert.match(diagnostics, /throw new Error\(`\$\{family\} shader link failed/);
  assert.match(diagnostics, /throw new Error\(`RGBA8 framebuffer incomplete/);

  // Quality: the engine is probably playable, so do not lock the user out.
  // d2c46f078 threw for all four of these.
  for (const probe of [
    /warnings\.push\(`generated world draw is predominantly black/,
    /warnings\.push\(`generated world draw returned/,
    /warnings\.push\(`gamma post-process returned/,
    /warnings\.push\(`palette post-process returned/,
    /warnings\.push\(`WebGL2 error after self-test/,
  ]) {
    assert.match(diagnostics, probe);
  }
});

test('the launcher proceeds on warnings but CI does not', async () => {
  const [app, smoke] = await Promise.all([
    readFile(new URL('../app.js', import.meta.url), 'utf8'),
    readFile(new URL('./webgl-smoke.html', import.meta.url), 'utf8'),
  ]);

  // The launcher logs warnings and keeps going: rendererReady is only ever
  // cleared in the catch block, never on a non-empty warnings array.
  assert.match(app, /\[renderer:warn\]/);
  assert.doesNotMatch(app, /warnings\.length[\s\S]{0,80}rendererReady = false/);

  // CI runs a pinned software rasterizer, so there a moved pixel is a
  // regression and must fail the gate -- from either renderer's self-test.
  assert.match(smoke, /const warnings = \[\.\.\.report\.warnings, \.\.\.presenter\.warnings\]/);
  assert.match(smoke, /warnings\.length > 0/);
  assert.match(smoke, /dataset\.result = 'fail'/);
});

test('the launcher gates on the renderer its artifact was built with', async () => {
  const [app, assemble, cmake] = await Promise.all([
    readFile(new URL('../app.js', import.meta.url), 'utf8'),
    readFile(new URL('../../scripts/wasm-assemble-artifact.sh', import.meta.url), 'utf8'),
    readFile(new URL('../../engine/CMakeLists.txt', import.meta.url), 'utf8'),
  ]);

  // Build stamp, not sniffing: CMake writes the renderer name, the assembler
  // substitutes it, and the launcher reads the substituted constant.
  assert.match(cmake, /OUTPUT \$\{CMAKE_RUNTIME_OUTPUT_DIRECTORY\}\/hexenwail-renderer\.txt/);
  assert.match(assemble, /__HEXENWAIL_RENDERER__/);
  assert.match(app, /const BUILD_RENDERER_STAMP = '__HEXENWAIL_RENDERER__'/);

  // An unsubstituted placeholder is the development case and must behave
  // exactly as it did before the software renderer existed.
  assert.match(app, /BUILD_RENDERER_STAMP === 'software' \? 'software' : 'webgl2'/);

  // The software artifact never runs the GL renderer's self-test: it has no
  // world or post-process shaders to compile.
  assert.match(app, /ENGINE_RENDERER === 'software'\s*\n\s*\? runPresenterDiagnostics\(\)\s*\n\s*: runWebGLDiagnostics\(\)/);
});

test('the presenter self-test mirrors the engine palette blit', async () => {
  const [diagnostics, presenter, blitFrag] = await Promise.all([
    readFile(new URL('../lib/webgl-diagnostics.js', import.meta.url), 'utf8'),
    readFile(new URL('../../engine/h2shared/web_canvas_gl2.c', import.meta.url), 'utf8'),
    readFile(new URL('../../engine/shaders/glonly/webcanvas_blit_frag.glsl', import.meta.url), 'utf8'),
  ]);

  // The C presenter is the thing being gated, so the probe has to sample the
  // same way it does: an R8UI source expanded through a 256x1 RGBA8 LUT.  Its
  // shaders are engine/shaders/glonly files since #450; the C compiles them
  // through the WEBCANVAS_BLIT_* macros shaders_gen.h makes of them.
  for (const shared of [
    /usampler2D u_indexed/,
    /texelFetch\(u_palette, ivec2\(int\(idx\), 0\), 0\)\.rgb/,
  ]) {
    assert.match(diagnostics, shared);
    assert.match(blitFrag, shared);
  }
  assert.match(presenter, /blit_fragment_source = WEBCANVAS_BLIT_FRAG;/);
  assert.match(presenter, /GL_R8UI/);
  assert.match(diagnostics, /gl\.R8UI/);

  // Structural for the software build: no context, or a blit program that
  // will not build, means nothing reaches the canvas.
  assert.match(diagnostics, /throw new Error\('WebGL2 context creation failed'\)/);
  assert.match(diagnostics, /warnings\.push\(`palette blit returned/);
});

test('framebuffer self-test validates a generated world draw', async () => {
  const diagnostics = await readFile(new URL('../lib/webgl-diagnostics.js', import.meta.url), 'utf8');
  assert.match(diagnostics, /gl\.clearColor\(0, 0, 0, 1\)/);
  assert.match(diagnostics, /gl\.drawArrays\(gl\.TRIANGLES, 0, 6\)/);
  assert.match(diagnostics, /generated world draw returned/);
  assert.match(diagnostics, /gamma post-process returned/);
  assert.match(diagnostics, /palette post-process returned/);
});

test('every engine shader family carries an ES-tier header', async () => {
  const [shader, postprocess, tierEs, tierEsPp] = await Promise.all([
    readFile(new URL('../../engine/h2shared/gl_shader.c', import.meta.url), 'utf8'),
    readFile(new URL('../../engine/h2shared/gl_postprocess.c', import.meta.url), 'utf8'),
    readFile(new URL('../../engine/shaders/glonly/tier_es.glsl', import.meta.url), 'utf8'),
    readFile(new URL('../../engine/shaders/glonly/tier_es_pp.glsl', import.meta.url), 'utf8'),
  ]);

  // The tier is USE_GLES, not __EMSCRIPTEN__: a desktop -DUSE_GLES=ON build
  // reaches the same code paths and is how ES regressions get caught locally.
  // The headers' text is engine/shaders/glonly/tier_*.glsl since #450.  The
  // post-process headers sit in gl_shader.c beside the program table that
  // pairs them with their stages (#340 P1b).
  assert.match(shader, /#ifdef USE_GLES\n#define GLSL_VERT_HEADER\s+TIER_ES\n/);
  assert.match(shader, /#ifdef USE_GLES\n#define PP_VERT_HEADER\s+TIER_ES_PP\n/);
  assert.doesNotMatch(postprocess, /#define PP_VERT_HEADER/);
  assert.match(tierEs, /^#version 300 es\nprecision highp float;\n$/);
  assert.match(tierEsPp, /^#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler3D;\n$/);

  // Every post-process shader goes through the header macros.  Hardcoding
  // "#version 430 core" here is what took the whole chain -- gamma, contrast,
  // FXAA, bloom, render scale -- out on the ES tier in uhexen2-7wdv.  The
  // browser-profile shaders in gl_shader.c are covered by the extraction test
  // below, which compiles what the engine actually emits; no #version literal
  // is left in either file (tools/test_no_version_in_c.py, #450).
  const hardcoded = postprocess.match(/^\s*"#version 430 core\\n"/gm) || [];
  assert.deepEqual(hardcoded, [], 'gl_postprocess.c hardcodes a desktop #version in a shader source');
});

test('post-process palette stays inside the WebGL2 fragment uniform budget', async () => {
  const postprocess = await readFile(new URL('../../engine/h2shared/gl_postprocess.c', import.meta.url), 'utf8');
  // The post-process fragment shader is engine/shaders/spp_frag.glsl since #450.
  const ppFrag = await readFile(new URL('../../engine/shaders/spp_frag.glsl', import.meta.url), 'utf8');

  // A vec3[256] is 256 uniform vectors on its own, over the 224 a WebGL2
  // implementation is only required to offer a fragment shader -- the whole
  // post-process program can fail to link.  The palette LUT carries resolved
  // colour instead.  d2c46f078.
  assert.doesNotMatch(postprocess + ppFrag, /uniform vec3 palette\[/);
  assert.match(ppFrag, /texelFetch\(paletteLUT, idx, 0\)\.rgb/);
  // The ES 3.00 tier has no bitfieldReverse: the file carries the polyfill,
  // selected by the compiler's own GL_ES (#112 item 4, #450).
  assert.match(ppFrag, /#ifdef GL_ES\n(?:[^#]*\n)?uint bitfieldReverse\(uint v\)/);
  // RGBA8, not RGB8: the compute LUT builder writes into this same texture
  // through glBindImageTexture, and rgb8 is not an image-storable format.
  // `feat(renderer): r_softemu_metric and a GPU palette LUT with three colour
  // metrics` (bc3d77b7e at time of writing).
  // The size is a parameter since the palette and colormap LUTs got
  // separate grids (GitHub #80).
  assert.match(postprocess,
    /R_TexImage3D\(GL_TEXTURE_3D, \*?tex, 0, GL_RGBA8,\s+dim, dim, dim,\s+GL_RGBA,/);
});

test('brush-entity instancing stays off on the ES tier', async () => {
  const renderer = await readFile(new URL('../../engine/hexen2/gl_rmain.c', import.meta.url), 'utf8');
  assert.match(renderer, /qboolean R_BrushInst_Available \(void\)\n\{\n#ifdef USE_GLES/);
});

test('headless smoke gate compiles the actual engine WebGL shader sources', async () => {
  const programs = await extractEngineWebGLPrograms();
  const byName = Object.fromEntries(programs.map((program) => [program.name, program]));

  assert.deepEqual(programs.map(({ name }) => name), [
    '2d', 'flat', 'world', 'world_opaque', 'alias', 'particle',
    'sky_layers', 'sky_boxside', 'sky_cubemap', 'corona',
    'postprocess', 'bloom_bright', 'bloom_down', 'bloom_up', 'exposure', 'oit_resolve',
    // jsHexen2 TextEff shine and crack overlays (#815): world and alias
    // programs built with the texture-effect stage, so they reach WebGL too.
    'world_texeff', 'world_opaque_texeff', 'alias_texeff',
    'world_water', 'alias_water',
  ]);
  // The bloom and OIT-resolve stages are engine/shaders files since #450:
  // their bodies must arrive with the ES PP_*_HEADER in front and the block
  // aliases inlined, not as the old C arrays.
  assert.match(byName.bloom_bright.fragment, /^#version 300 es\n/);
  assert.match(byName.bloom_bright.fragment, /uniform BloomParams/);
  assert.match(byName.oit_resolve.fragment, /uniform OitParams/);
  assert.doesNotMatch(byName.oit_resolve.fragment, /sampler2DMS/);
  // Spot-check that include expansion actually happened rather than silently
  // emitting the directive -- these live in bicubic_lm.inc and caustics.inc
  // since the world fragment stages became files (#450 W2), and the ES arm
  // must reach the driver with the WorldFrag block, the bitfieldReverse
  // fallback, and no early-Z.
  assert.match(byName.world.fragment, /vec4 BicubicLightmap/);
  assert.match(byName.world.fragment, /float Caustics/);
  assert.match(byName.world.fragment, /uniform WorldFrag/);
  assert.match(byName.world_opaque.fragment, /uniform WorldFrag/);
  assert.match(byName.world_opaque.fragment, /uint bitfieldReverse/);
  assert.doesNotMatch(byName.world.fragment, /#include/);
  assert.match(byName.postprocess.fragment, /vec4 fxaa/);
  assert.match(byName.postprocess.fragment, /HDR tonemapping/);
  for (const program of programs) {
    assert.match(program.vertex, /^#version 300 es\n/);
    assert.match(program.fragment, /^#version 300 es\n/);
    assert.doesNotMatch(program.vertex, /#version 430/);
    assert.doesNotMatch(program.fragment, /#version 430/);
  }
  for (const name of ['world', 'world_opaque', 'alias']) {
    for (const stage of ['vertex', 'fragment']) {
      assert.doesNotMatch(byName[name][stage], /^#define TEXEFF /m);
      const variant = byName[`${name}_texeff`][stage];
      assert.match(variant, /^#define TEXEFF 1$/m);
      assert.equal(variant.replace(/^#define TEXEFF 1\n/m, ''), byName[name][stage]);
    }
  }
  for (const name of ['world', 'alias']) {
    const water = byName[`${name}_water`];
    assert.equal(water.vertex, byName[name].vertex);
    assert.match(water.fragment, /^#define WATER_REFLECTION 1$/m);
    assert.equal(water.fragment.replace(/^#define WATER_REFLECTION 1\n/m, ''), byName[name].fragment);
  }
});

test('CRLF stages expand nested includes as literal GLSL, not replacement patterns', async (t) => {
  const dir = await mkdtemp(join(tmpdir(), 'webgl-stage-'));
  t.after(() => rm(dir, { recursive: true, force: true }));
  await writeFile(join(dir, 'test_vert.glsl'), '#include "outer.inc"\r\nvoid main() {}\r\n');
  await writeFile(join(dir, 'outer.inc'), '#include "inner.inc"\r\n');
  await writeFile(join(dir, 'inner.inc'), '// $& and $$\r\n');
  assert.equal(await readShaderStage(dir, 'test_vert'), '// $& and $$\nvoid main() {}\n');
});

// uhexen2-rnzi.  The extractor used to carry a hardcoded list of the GLSL
// helper macros it knew about, so adding a helper to gl_shader.c and
// referencing it from a shader turned the PWA/WASM CI job red with "unknown C
// string macro" until someone remembered to add the name here.  It broke twice
// that way -- native and wasm both compile such a macro fine, so nothing local
// catches it.  These four tests pin the discovery that replaced the list, and
// the one case it still deliberately refuses.
test('a new GLSL helper macro resolves without being registered', () => {
  const source = [
    '#define GLSL_BRAND_NEW_FN \\',
    '"vec3 brandnew(vec3 c) { return c; }\\n"',
    '',
  ].join('\n');
  assert.equal(expandShaderExpression('"pre\\n" GLSL_BRAND_NEW_FN "post\\n"', source),
    'pre\nvec3 brandnew(vec3 c) { return c; }\npost\n');
});

test('a discovered macro may itself reference another discovered macro', () => {
  const source = [
    '#define GLSL_INNER "inner\\n"',
    '#define GLSL_OUTER "before\\n" GLSL_INNER "after\\n"',
    '',
  ].join('\n');
  assert.equal(expandShaderExpression('GLSL_OUTER', source), 'before\ninner\nafter\n');
});

test('shader headers reject pointer arithmetic instead of dropping the offset', () => {
  assert.throws(() => expandShaderExpression('GLSL_HEADER + 1', '#define GLSL_HEADER "text"'),
    /unsupported shader header expression at \+ 1/);
});

test('a tier-specific macro is refused with the fix, not a bare "unknown"', () => {
  const source = [
    '#ifdef USE_GLES',
    '#define GLSL_HEADER "es\\n"',
    '#else',
    '#define GLSL_HEADER "desktop\\n"',
    '#endif',
    '',
  ].join('\n');
  // Two arms means the extractor would have to CHOOSE, which is the one thing
  // discovery must not do silently -- picking the desktop spelling would ship
  // a shader the ES tier never compiles.
  assert.throws(() => expandShaderExpression('GLSL_HEADER', source, 'gl_shader.c'),
    /#defined 2 times in gl_shader\.c.*register it in the tier-specific list/s);
});

test('a macro with no #define at all still fails, and names the file', () => {
  assert.throws(() => expandShaderExpression('GLSL_NOT_THERE', '#define GLSL_OTHER "x"\n', 'gl_shader.c'),
    /unknown C string macro GLSL_NOT_THERE: no #define in gl_shader\.c/);
});

test('a self-referential macro reports itself instead of hanging', () => {
  assert.throws(() => expandShaderExpression('GLSL_LOOP', '#define GLSL_LOOP "a" GLSL_LOOP\n'),
    /GLSL_LOOP is defined in terms of itself/);
});

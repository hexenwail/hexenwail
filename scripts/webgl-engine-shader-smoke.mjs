#!/usr/bin/env node
//
// Extract the engine's *actual* GLSL sources for the ES tier and hand them to a
// browser to compile and link.
//
// The point is that this reads engine/h2shared/gl_shader.c's program table
// (rprog_defs, #340 P1b) rather than keeping a parallel copy of the shaders: a hand-maintained copy
// tells you the copy is valid GLSL ES 3.00, which is not the question.  Two
// real regressions motivated it — `bitfieldReverse` (GLSL 4.00, absent from ES
// 3.00) and a `uniform vec3 palette[256]` that overran the 224 fragment uniform
// vectors WebGL2 is only required to offer.  Both compiled fine on the desktop
// and both silently disabled the entire post-process chain in a browser.
//
// The C is parsed, not preprocessed.  Each program is its table row, by id:
// a header expression (string literals and object-like macros, the
// tier-specific ones living in an `#ifdef USE_GLES` block) in front of each
// stage's body. Since #450 all bodies come from engine/shaders/<name>.glsl
// via EmbedShaders.cmake. Never substitute an inline C string for a missing
// stage or silently skip an unsupported token in a header.
//
// Ported from alextnewman/hexenwail d2c46f078, adapted to this tree's macro
// layout (USE_GLES rather than __EMSCRIPTEN__) and, since #340 P1b, to the
// program table.

import { readdir, readFile, writeFile } from 'node:fs/promises';
import { dirname, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const SHADER_SOURCE = resolve(ROOT, 'engine/h2shared/gl_shader.c');
const SHADER_FILE_DIR = resolve(ROOT, 'engine/shaders');
const GLONLY_DIR = resolve(SHADER_FILE_DIR, 'glonly');

// [log name, rprog_id_t, vertex stage, fragment stage]: every program the ES
// tier builds, which is every rprog_defs row outside #ifndef USE_GLES.  The
// stages are restated so a row that changes what it compiles fails here
// rather than silently testing something else.
const PROGRAM_SPECS = [
  ['2d', 'RPROG_2D', 's2d_vert', 's2d_frag'],
  ['flat', 'RPROG_FLAT', 'sflat_vert', 'sflat_frag'],
  ['world', 'RPROG_WORLD', 'sworld_vert', 'sworld_frag'],
  ['world_opaque', 'RPROG_WORLD_OPAQUE', 'sworld_vert', 'sworld_opaque_frag'],
  ['alias', 'RPROG_ALIAS', 'salias_vert', 'salias_frag'],
  ['particle', 'RPROG_PARTICLE', 'spart_vert', 'spart_frag'],
  // Two programs since uhexen2-a5nn.4 split the one that branched on
  // u_alpha_threshold; both must still compile on the ES tier.
  ['sky_layers', 'RPROG_SKY_LAYERS', 'ssky_layers_vert', 'ssky_layers_frag'],
  ['sky_boxside', 'RPROG_SKY_BOXSIDE', 'ssky_side_vert', 'ssky_side_frag'],
  ['sky_cubemap', 'RPROG_SKY_CUBEMAP', 'ssky_cube_vert', 'ssky_cube_frag'],
  // r_coronas' flares (#1304 L6), every tier; flat varyings are ES 3.00.
  ['corona', 'RPROG_CORONA', 'scorona_vert', 'scorona_frag'],
  ['postprocess', 'RPROG_POSTPROCESS', 'spp_vert', 'spp_frag'],
  // The bloom and OIT-resolve stages are engine/shaders files since #450.
  ['bloom_bright', 'RPROG_BLOOM_BRIGHT', 'sbloom_vert', 'sbloom_bright_frag'],
  ['bloom_down', 'RPROG_BLOOM_DOWN', 'sbloom_vert', 'sbloom_down_frag'],
  ['bloom_up', 'RPROG_BLOOM_UP', 'sbloom_vert', 'sbloom_up_frag'],
  // Auto exposure (r_hdr_irisadaptation, #1304 P1) runs wherever r_hdr does.
  ['exposure', 'RPROG_EXPOSURE', 'sbloom_vert', 'sexposure_frag'],
  // Screen-space reflections (r_ssr, #200) run on every GL tier.
  ['ssr', 'RPROG_SSR', 'sbloom_vert', 'sssr_frag'],
  // Crepuscular rays / sun shafts (r_sunshafts, #1304 P2) run on every GL tier.
  ['sunshaft', 'RPROG_SUNSHAFT', 'sbloom_vert', 'ssunshaft_frag'],
  // Wide-FOV cubemap projections (r_projection 1..6, #1304 P4) run on every GL tier.
  ['projection', 'RPROG_PROJECTION', 'sbloom_vert', 'sprojection_frag'],
  // Depth of field (r_dof, #181) runs on every GL tier.
  ['dof', 'RPROG_DOF', 'sbloom_vert', 'sdof_frag'],
  // The single-sample resolve runs on the ES tier whenever OIT does.  Its MSAA
  // twin (soit_resolve_msaa_frag) is desktop-only -- sampler2DMS is ES 3.10 --
  // and deliberately not listed.
  ['oit_resolve', 'RPROG_OIT_RESOLVE', 'soit_resolve_vert', 'soit_resolve_frag'],
  // The jsHexen2 TextEff twins (#809), both tiers: "#define TEXEFF 1" on both stages.
  ['world_texeff', 'RPROG_WORLD_TEXEFF', 'sworld_vert', 'sworld_frag'],
  ['world_opaque_texeff', 'RPROG_WORLD_OPAQUE_TEXEFF', 'sworld_vert', 'sworld_opaque_frag'],
  ['alias_texeff', 'RPROG_ALIAS_TEXEFF', 'salias_vert', 'salias_frag'],
  ['world_water', 'RPROG_WORLD_WATER', 'sworld_vert', 'sworld_frag'],
  ['alias_water', 'RPROG_ALIAS_WATER', 'salias_vert', 'salias_frag'],
];

// Consume the entire expression. A search for just strings and identifiers
// would quietly turn e.g. a pointer offset into a different shader header.
function* tokenize(expression) {
  const token = /\s+|"(?:\\.|[^"\\])*"|\/\*[\s\S]*?\*\/|\/\/[^\n]*|[A-Za-z_]\w*/y;
  while (token.lastIndex < expression.length) {
    const start = token.lastIndex;
    const match = token.exec(expression);
    if (!match) throw new Error(`unsupported shader header expression at ${expression.slice(start, start + 40)}`);
    if (match[0].trim() && !match[0].startsWith('/')) yield match[0];
  }
}

// How many times `name` is #defined in `source`.  One means the macro has a
// single spelling and can be resolved without anyone deciding anything; more
// than one means it has a USE_GLES arm and a desktop arm, and which one this
// extractor wants is a judgement it must not make on its own.
function countDefines(source, name) {
  const matches = source.match(new RegExp(`^\\s*#define\\s+${name}\\b`, 'gm'));
  return matches ? matches.length : 0;
}

// Resolve a macro nobody registered.  uhexen2-rnzi: the registered set used to
// be a hardcoded list, so every new GLSL helper macro broke the PWA/WASM CI
// job with "unknown C string macro" until someone added its name -- and it did
// break twice, GLSL_MATERIAL_FN on 0.8.0-beta.r21 being the second, found
// after the tag because native and wasm builds both compile such a macro
// fine and only this test sees it.  Discovering it here turns that class of
// break into a no-op.  The tier-specific macros stay explicitly registered:
// picking the ES arm over the desktop one is exactly the judgement above, so a
// multiply-defined macro is still an error, just an actionable one.
function resolveMacro(name, macros, ctx) {
  if (macros.has(name)) return macros.get(name);
  if (ctx.resolving.has(name)) throw new Error(`shader macro ${name} is defined in terms of itself`);

  const found = countDefines(ctx.source, name);
  if (found === 0) throw new Error(`unknown C string macro ${name}: no #define in ${ctx.name}`);
  if (found > 1) {
    throw new Error(
      `shader macro ${name} is #defined ${found} times in ${ctx.name}, so it has tier-specific `
      + 'arms; register it in the tier-specific list in extractEngineWebGLPrograms() so the '
      + 'USE_GLES spelling is the one that gets used');
  }

  ctx.resolving.add(name);
  try {
    const value = readDefine(ctx.source, name, macros, ctx);
    macros.set(name, value);
    return value;
  } finally {
    ctx.resolving.delete(name);
  }
}

function evaluateCStringExpression(expression, macros, ctx) {
  let value = '';
  for (const token of tokenize(expression)) {
    if (token.startsWith('"')) {
      value += JSON.parse(token);
    } else {
      value += resolveMacro(token, macros, ctx);
    }
  }
  return value;
}

// Slice the arm that a USE_GLES build takes, out of the conditional that
// defines `name`, so readDefine below picks up the ES spelling of a macro that
// also has a desktop one.
//
// BOTH SPELLINGS OF THE CONDITIONAL, because gl_shader.c uses both and which
// one a given macro got is a matter of what read better where it was written:
//
//   #ifdef USE_GLES  <- ES arm    #ifndef USE_GLES  <- desktop arm
//   #else            <- desktop   #else             <- ES arm
//   #endif                        #endif
//
// This used to understand only the first, which is why it could not resolve
// GLSL_DLIGHT_DECL and friends: it walked past their `#ifndef` looking for an
// `#ifdef` that was not there, ran off the end of the file and reported "no
// #ifdef USE_GLES branch defines ...".  That surfaced as the registration
// error instead, because a caller only reaches here after countDefines has
// already found the macro twice.  uhexen2-waum.
//
// Deliberately naive about nesting -- it takes the first #else/#endif after
// the opener, so a conditional nested inside one of these arms would slice
// wrong.  None of the tier-specific macro blocks in gl_shader.c or
// gl_postprocess.c have one, and a wrong slice fails loudly (the #define is
// not in it) rather than silently picking the desktop text.
function glesBranchDefining(source, name) {
  const define = new RegExp(`^\\s*#define\\s+${name}\\b`, 'm');
  const opener = /^#(ifdef|ifndef)\s+USE_GLES\b/gm;
  for (let match = opener.exec(source); match; match = opener.exec(source)) {
    const start = match.index;
    const elseAt = source.indexOf('\n#else', start);
    const endAt = source.indexOf('\n#endif', start);
    const hasElse = elseAt >= 0 && (endAt < 0 || elseAt < endAt);
    // `#ifdef` puts the ES text first, `#ifndef` puts it in the #else arm --
    // and a bare `#ifndef USE_GLES` with no #else contributes nothing at all
    // to an ES build, which is a real shape here (whole blocks of desktop-only
    // shaders) but never one that defines a macro the ES tier then references.
    const branch = match[1] === 'ifdef'
      ? source.slice(start, hasElse ? elseAt : (endAt < 0 ? source.length : endAt))
      : (hasElse ? source.slice(elseAt, endAt < 0 ? source.length : endAt) : '');
    if (define.test(branch)) return branch;
  }
  throw new Error(`no USE_GLES branch defines ${name}`);
}

// Is a block comment still open at the end of `line`?  `/*` inside a string
// literal does not open one, which is why this walks the line rather than
// running a regex over it.
function blockCommentOpenAfter(line, inComment) {
  let inString = false;
  for (let i = 0; i < line.length; i += 1) {
    if (inComment) {
      if (line[i] === '*' && line[i + 1] === '/') { inComment = false; i += 1; }
      continue;
    }
    if (inString) {
      if (line[i] === '\\') { i += 1; continue; }
      if (line[i] === '"') inString = false;
      continue;
    }
    if (line[i] === '"') { inString = true; continue; }
    if (line[i] === '/' && line[i + 1] === '*') { inComment = true; i += 1; continue; }
    if (line[i] === '/' && line[i + 1] === '/') break;
  }
  return inComment;
}

// `source` is the text to find the #define in -- for a tier-specific macro that
// is one preprocessor arm, not the whole file.  `ctx` is what any macro NESTED
// inside the body resolves against, and that must stay the whole file.
function readDefine(source, name, macros, ctx) {
  const lines = source.split('\n');
  const start = lines.findIndex((line) => new RegExp(`^\\s*#define\\s+${name}\\b`).test(line));
  if (start < 0) throw new Error(`missing shader macro ${name}`);

  const parts = [];
  let inComment = false;
  for (let index = start; index < lines.length; index += 1) {
    let line = lines[index];
    if (index === start) line = line.replace(new RegExp(`^\\s*#define\\s+${name}\\b`), '');
    inComment = blockCommentOpenAfter(line, inComment);
    parts.push(line.replace(/\\\s*$/, ''));
    // A block comment carries the definition across newlines by itself: the C
    // preprocessor replaces the whole comment with a single space in phase 3,
    // so the interior newlines never terminate the directive and the interior
    // lines carry no backslashes.  GLSL_MATERIAL_FN is written that way.
    if (inComment) continue;
    if (!/\\\s*$/.test(line)) break;
  }
  return evaluateCStringExpression(parts.join('\n'), macros, ctx);
}

// Exported for the tests only.  extractEngineWebGLPrograms() reads the real
// engine files at fixed paths, so proving that a NEW helper macro resolves
// without being registered needs a seam that takes synthetic source.
export function expandShaderExpression(expression, source, sourceName = 'test source') {
  return evaluateCStringExpression(expression, new Map(),
    { name: sourceName, source, resolving: new Set() });
}

// Match the build's text reads on CRLF checkouts. In particular, a raw
// carriage return between an include's closing quote and newline would
// make the literal replacement miss and report a nonexistent cycle.
async function readSource(path) {
  return (await readFile(path, 'utf8')).replaceAll('\r\n', '\n');
}

// Resolve #include the way EmbedShaders.cmake resolves it: plain text
// substitution, bounded passes so a cycle fails instead of hanging.  Matching
// its behaviour matters more than doing includes properly -- a difference
// between the two would make this a gate on text that no build ever sees.
// (GLSL has no #include of its own: ARB_shading_language_include is not core
// and does not exist in GLSL ES at all, which is why the expansion is offline.)
export async function readShaderStage(dir, name, includes = new Map()) {
  let body = await readSource(resolve(dir, `${name}.glsl`));
  for (let pass = 0; pass <= 31; pass += 1) {
    const match = /#include "([^"]+)"/.exec(body);
    if (!match) break;
    const file = match[1];
    if (!includes.has(file)) {
      try {
        includes.set(file, await readSource(resolve(dir, file)));
      } catch (error) {
        if (error.code !== 'ENOENT') throw error;
        throw new Error(`shader ${name} includes missing ${file}`);
      }
    }
    // Replacement text is literal in CMake, even if it contains $& or $$.
    body = body.replaceAll(`#include "${file}"\n`, () => includes.get(file));
  }
  if (/#include "/.test(body))
    throw new Error(`shader ${name} has unresolved or cyclic includes`);
  return body;
}

// Read only stages used by the ES tier. Variants share expanded bodies,
// but each row supplies its own header.
async function readFileBackedShaders() {
  const includes = new Map();
  const sources = new Map();
  for (const [, , vertex, fragment] of PROGRAM_SPECS) {
    for (const name of [vertex, fragment]) {
      if (sources.has(name)) continue;
      sources.set(name, await readShaderStage(SHADER_FILE_DIR, name, includes));
    }
  }
  return sources;
}

// engine/shaders/glonly/*.glsl, keyed by the macro EmbedShaders.cmake makes of
// each: the basename in upper case, holding the file verbatim.  The tier
// headers (GLSL_VERT_HEADER, PP_VERT_HEADER, ...) are defined in terms of these
// since no #version is left in C (#450), so they seed the macro table.
async function readGlOnlyMacros() {
  const files = (await readdir(GLONLY_DIR)).filter((f) => f.endsWith('.glsl')).sort();
  const macros = new Map();
  for (const file of files)
    macros.set(file.slice(0, -'.glsl'.length).toUpperCase(),
      await readSource(resolve(GLONLY_DIR, file)));
  return macros;
}

// Which #version header the engine compiles a file-backed stage with.
//
// The .glsl files carry no #version line on purpose -- the GL side passes one
// as a separate glShaderSource chunk because the desktop and ES tiers want
// different ones, and EmbedShaders.cmake prepends its own for the offline
// SPIR-V compile -- so this has to supply the ES one or hand the browser a
// shader with no version at all.
//
// READ OUT OF THE PROGRAM'S ROW, not inferred from the _vert/_frag suffix.
// Every program is a row of gl_shader.c's rprog_defs table, keyed by its id
// (#340 P1b): `[RPROG_X] = { "name", RPROG_LINK_*, { { header, body, "blob" },
// ... } }`, and the header expression in front of each body is exactly what
// R_Program_Create hands glShaderSource first.  Inferring it would be this
// file quietly deciding something it is the engine's business to say -- the
// same judgement resolveMacro() already refuses to make for a tier-specific
// macro.  A row inside `#ifndef USE_GLES` is one the ES tier never builds, so
// listing it here is an error, not a smoke test.
function programRow(ctx, id) {
  const row = new RegExp(
    `\\[${id}\\]\\s*=\\s*\\{\\s*"(\\w+)",\\s*(\\w+),\\s*\\{([^;]*?)\\}\\s*\\}\\s*,`, 'g');
  const found = [...ctx.source.matchAll(row)];
  if (found.length !== 1)
    throw new Error(`${ctx.name} has ${found.length} rprog_defs rows for ${id}; want exactly one`);
  const match = found[0];
  if (desktopOnlyAt(ctx.source, match.index))
    throw new Error(`${id}'s row in ${ctx.name} is inside #ifndef USE_GLES: the ES tier never builds it`);
  const stages = [...match[3].matchAll(/\{\s*([^{}]*?)\s*,\s*(\w+)\s*,\s*"[\w.]+"\s*\}/g)]
    .map((s) => ({ header: s[1].replace(/\/\*[\s\S]*?\*\//g, ' ').trim(), body: s[2] }));
  if (stages.length !== 2)
    throw new Error(`${id}'s row in ${ctx.name} has ${stages.length} stages; a graphics program has two`);
  return { name: match[1], link: match[2], stages };
}

// Is `pos` inside an `#ifndef USE_GLES` arm (and not its #else)?  The tier
// conditionals in gl_shader.c are not nested inside one another, but other
// conditionals sit inside them, so this keeps a real stack.
function desktopOnlyAt(source, pos) {
  const stack = [];
  const directive = /^\s*#\s*(ifndef|ifdef|if|else|elif|endif)\b(.*)$/gm;
  for (let m = directive.exec(source); m && m.index < pos; m = directive.exec(source)) {
    const [, d, rest] = m;
    // A desktop-only arm: `#ifndef USE_GLES`, `#if !defined(USE_GLES)`, or the
    // #else of `#ifdef USE_GLES`.
    const r = rest.trim();
    if (d === 'ifndef' || d === 'ifdef' || d === 'if') {
      stack.push({
        desktop: (d === 'ifndef' && r === 'USE_GLES') || (d === 'if' && /^!\s*defined\s*\(?\s*USE_GLES\s*\)?$/.test(r)),
        esFirst: d === 'ifdef' && r === 'USE_GLES',
      });
    } else if ((d === 'else' || d === 'elif') && stack.length) {
      const top = stack[stack.length - 1];
      top.desktop = d === 'else' && top.esFirst;
      top.esFirst = false;
    } else if (d === 'endif') stack.pop();
  }
  return stack.some((s) => s.desktop);
}

export async function extractEngineWebGLPrograms() {
  const [shaderSource, fileBacked, macros] = await Promise.all([
    readSource(SHADER_SOURCE),
    readFileBackedShaders(),
    readGlOnlyMacros(),
  ]);

  const shaderCtx = { name: 'gl_shader.c', source: shaderSource, resolving: new Set() };

  // THE ONLY MACROS THAT STILL HAVE TO BE NAMED HERE are the tier-specific
  // ones -- those with both a USE_GLES arm and a desktop arm, where this
  // extractor has to say which spelling it wants.  Everything else is found on
  // demand by resolveMacro(), so a new GLSL helper needs no edit to this file.
  // Clustered dynamic lighting (uhexen2-26bm world, uhexen2-waum alias) and
  // GPU lightstyles (#439) are desktop-only -- they need a compute shader and
  // an SSBO, and the ES tier has neither -- so the one macro they still need,
  // the froxel-grid sizes the file-backed alias and world fragment stages take
  // in their header chunks (GLSL_ALIAS_FRAG_HEADER, GLSL_WORLD_FRAG_HEADER,
  // #450), has an empty ES arm and has to be named here.  Every alias and
  // world stage is a file now and keeps its desktop-only half under
  // #ifndef GL_ES, as it keeps its early-Z and its bitfieldReverse fallback.
  // The post-process programs' PP_*_HEADER (TIER_ES_PP on the ES tier) moved
  // into gl_shader.c beside their rows (#340 P1b).
  for (const name of ['GLSL_VERT_HEADER', 'GLSL_FRAG_HEADER', 'GLSL_LIGHTGRID_CONSTS',
    'PP_VERT_HEADER', 'PP_FRAG_HEADER']) {
    macros.set(name, readDefine(glesBranchDefining(shaderSource, name), name, macros, shaderCtx));
  }

  const stage = ({ header, body }) =>
    evaluateCStringExpression(header, macros, shaderCtx) + fileBacked.get(body);

  // The list is every row the ES tier builds, no more and no fewer: a new
  // ES row left off it would never reach a browser.
  const esRows = [...shaderSource.matchAll(/^\s*\[(RPROG_\w+)\]\s*=\s*\{/gm)]
    .filter((m) => !desktopOnlyAt(shaderSource, m.index)).map((m) => m[1]).sort();
  const listed = PROGRAM_SPECS.map(([, id]) => id).sort();
  if (esRows.join() !== listed.join()) {
    throw new Error(`the ES tier builds rows ${esRows.join(', ')} but this smoke test lists `
      + `${listed.join(', ')}; PROGRAM_SPECS must be exactly the rows outside #ifndef USE_GLES`);
  }

  return PROGRAM_SPECS.map(([name, id, vertexName, fragmentName]) => {
    const row = programRow(shaderCtx, id);
    const [vertex, fragment] = row.stages;
    if (row.name !== name || vertex.body !== vertexName || fragment.body !== fragmentName) {
      throw new Error(
        `${id} is "${row.name}" (${vertex.body} + ${fragment.body}) in gl_shader.c, but this smoke `
        + `test lists it as "${name}" (${vertexName} + ${fragmentName})`);
    }
    return { name, vertex: stage(vertex), fragment: stage(fragment) };
  });
}

// Draw through the linked world programs, not a second copy of the maths.
// The same BSP face can be streamed or batched, and its neighbours can share
// the texture without sharing its wet flag. Keep the camera fixed and move
// only the face UVs, including vertically (world XY would stretch on a wall).
function checkSurfaceEffects(gl, program, name) {
  gl.useProgram(program);
  gl.viewport(0, 0, 1, 1);
  gl.disable(gl.DITHER);
  const block = (blockName, index) => {
    const id = gl.getUniformBlockIndex(program, blockName);
    const data = new Float32Array(gl.getActiveUniformBlockParameter(program, id, gl.UNIFORM_BLOCK_DATA_SIZE) / 4);
    const buffer = gl.createBuffer();
    gl.uniformBlockBinding(program, id, index);
    gl.bindBufferBase(gl.UNIFORM_BUFFER, index, buffer);
    gl.bufferData(gl.UNIFORM_BUFFER, data, gl.DYNAMIC_DRAW);
    return data;
  };
  const vert = block('VertParams', 0);
  for (let i = 0; i < 4; ++i) vert[i * 5] = vert[16 + i * 5] = 1;
  gl.bufferSubData(gl.UNIFORM_BUFFER, 0, vert);
  block(name === 'alias' ? 'AliasFrag' : 'WorldFrag', 1);
  const frag = block('FragParams', 2);
  frag[10] = 1; // overbright
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
  gl.vertexAttrib4f(3, 1, 1, 1, 1);
  const image = (unit, size, pixels) => {
    gl.activeTexture(gl.TEXTURE0 + unit);
    gl.bindTexture(gl.TEXTURE_2D, gl.createTexture());
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, size, size, 0, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  };
  for (const [unit, sampler] of ['u_texture0', 'u_texture1', 'u_texture2', 'u_caustictex', 'u_detailtex'].entries())
    gl.uniform1i(gl.getUniformLocation(program, sampler), unit);
  image(1, 1, new Uint8Array(4).fill(255));
  image(2, 1, new Uint8Array(4));
  const pattern = new Uint8Array([64, 96, 160, 192].flatMap(c => [c, c, c, 255]));
  image(3, 2, pattern);
  image(4, 2, pattern);
  const pixel = new Uint8Array(4);
  const expect = (label, s, t, lmS, lmT, red) => {
    gl.vertexAttrib2f(1, s, t);
    gl.vertexAttrib2f(2, lmS, lmT);
    gl.bufferSubData(gl.UNIFORM_BUFFER, 0, frag);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
    if (Math.abs(pixel[0] - red) > 1)
      throw new Error(name + ' ' + label + ': expected red ' + red + ', got ' + pixel[0]);
  };
  for (const size of [64, 256]) {
    image(0, size, new Uint8Array(size * size * 4).fill(100));
    if (name === 'alias') {
      // Opaque absolute-light brushes have no lightmap, so their two
      // mutually exclusive effects share the alias sampler.
      frag[14] = 1 / 3;
      frag.set([2, 1 / 128], 36);
      expect('wet brush', .25, .75, 0, 0, 125);
      frag[14] = 1;
      frag.set([3, 2], 36);
      expect('brush grain', .35, .35, 0, 0, 151);
      continue;
    }
    frag[12] = 1 / 3;
    frag.set([2, 1 / 128, 0, 0], 36);
    expect('wet floor', .25, .25, -.5, .5, 50);
    expect('wet wall', .25, .75, -.5, .5, 125);
    expect('wet metal', 1.75, .75, -.5, -.5, 151);
    expect('dry', .25, .25, .5, .5, 100);
    frag[12] = 0;
    frag.set([0, 0, 1, -2], 36);
    expect('tile grain', .35, .35, .5, .5, 151);
    expect('metal/glass', .35, .35, .5, -.5, 100);
    expect('wet', .35, .35, -.5, .5, 100);
    expect('sky', .35, .35, 0, 0, 100);
    frag[39] = 2;
    expect('native grain', .35, .35, -.5, -.5, size === 64 ? 50 : 151);
  }
  if (name !== 'alias') {
    // The signs carrying the flags must not move a lightmap sample.
    image(1, 2, pattern);
    frag[38] = 0;
    expect('untouched lightmap', .25, .25, -.25, -.25, 25);
  }
}

// A light at z=32 in a 17x17 viewport offset within a larger depth texture.
// Occluding the source should dim even the part of the halo away from it.
function checkCorona(gl, program) {
  const vao = gl.createVertexArray();
  const corners = gl.createBuffer();
  const ubo = gl.createBuffer();
  const depth = gl.createTexture();
  gl.bindVertexArray(vao);
  gl.useProgram(program);
  gl.viewport(4, 7, 17, 17);
  gl.disable(gl.DITHER);
  gl.bindBuffer(gl.ARRAY_BUFFER, corners);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1,-1, -1,1, 1,-1, 1,1]), gl.STATIC_DRAW);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 2, gl.FLOAT, false, 0, 0);
  gl.vertexAttrib3f(0, 0, 0, -32);
  gl.vertexAttrib2f(2, 24, 8);
  gl.vertexAttrib4f(3, 1, .5, 0, 8);
  const id = gl.getUniformBlockIndex(program, 'VertParams');
  const data = new Float32Array(gl.getActiveUniformBlockParameter(program, id, gl.UNIFORM_BLOCK_DATA_SIZE) / 4);
  data[0] = data[5] = 1;
  data[11] = -1; // clip w = -eye z
  gl.uniformBlockBinding(program, id, 0);
  gl.bindBufferBase(gl.UNIFORM_BUFFER, 0, ubo);
  gl.activeTexture(gl.TEXTURE1);
  gl.bindTexture(gl.TEXTURE_2D, depth);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  gl.uniform1i(gl.getUniformLocation(program, 'u_soft_depth'), 1);
  const pixels = new Uint32Array(32 * 32);
  const pixel = new Uint8Array(4);
  for (const reverse of [false, true]) {
    const d = z => Math.round(0xffffffff * (reverse ? 4 / z : 1 - 4 / z));
    for (const [side, expected] of [['none', 160], ['left', 80], ['both', 0], ['off', 160]]) {
      // Only the patch around the source is clear. Its own fixture at
      // z=28 should not occlude the light, but a wall at z=8 must.
      pixels.fill(d(8));
      for (let y = 13; y <= 17; ++y) {
        if (side === 'none' || side === 'left')
          pixels.fill(d(28), 32 * y + (side === 'left' ? 13 : 10), 32 * y + 15);
      }
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.DEPTH_COMPONENT24, 32, 32, 0, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, pixels);
      data.set([8.5,0,0,0, 0,8.5,0,0, 0,0,side === 'off' ? 0 : reverse ? 4 : -4,0,
                12.5,15.5,reverse ? 0 : 1,1], 48);
      gl.bufferData(gl.UNIFORM_BUFFER, data, gl.DYNAMIC_DRAW);
      gl.clear(gl.COLOR_BUFFER_BIT);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      gl.readPixels(12, 15, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
      if (Math.abs(pixel[0] - expected) > 1 || Math.abs(pixel[1] - expected / 2) > 1)
        throw new Error(`corona ${side} reverse=${reverse}: expected red ${expected}, got ${pixel}`);
      gl.readPixels(16, 15, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
      if (Math.abs(pixel[0] - expected * .205) > 1)
        throw new Error(`corona falloff ${side} reverse=${reverse}: got ${pixel}`);
    }
  }
  gl.deleteTexture(depth);
  gl.deleteBuffer(ubo);
  gl.deleteBuffer(corners);
  gl.deleteVertexArray(vao);
  gl.activeTexture(gl.TEXTURE0);
  gl.useProgram(null);
}

// Run the engine programs (not stand-ins) on generated grayscale and
// highlight fixtures. No art or client build is required for this check.
function checkDisplay(gl, name, program) {
  if (name !== 'postprocess' && !name.startsWith('bloom_')) return;
  const ramp = name === 'postprocess';
  const w = ramp ? 256 : 16;
  const h = ramp ? 1 : 16;
  const src = new Uint8Array(w * h * 4);
  const pixels = new Uint8Array(src.length);
  const scene = gl.createTexture();
  const vao = gl.createVertexArray();
  const buffers = [];
  gl.bindVertexArray(vao);
  gl.viewport(0, 0, w, h);
  gl.disable(gl.DITHER);
  gl.useProgram(program);
  gl.bindTexture(gl.TEXTURE_2D, scene);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  function buffer(target, values) {
    const b = gl.createBuffer();
    buffers.push(b);
    gl.bindBuffer(target, b);
    gl.bufferData(target, new Float32Array(values), gl.STATIC_DRAW);
    return b;
  }
  function block(label, binding, values) {
    const b = buffer(gl.UNIFORM_BUFFER, values);
    gl.uniformBlockBinding(program, gl.getUniformBlockIndex(program, label), binding);
    gl.bindBufferBase(gl.UNIFORM_BUFFER, binding, b);
  }
  function draw(values) {
    block(ramp ? 'PpParams' : 'BloomParams', 1, values);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, src);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
  }
  function expect(x, y, value) {
    const got = pixels[4 * (x + w * y)];
    if (Math.abs(got - value) > 1) {
      throw new Error(`${name} (${x},${y}): expected ${value}, got ${got}`);
    }
  }
  if (ramp) {
    gl.uniform1i(gl.getUniformLocation(program, 'paletteLUT'), 1);
    gl.uniform1i(gl.getUniformLocation(program, 'u_bloom'), 2);
    block('PpVert', 0, [2,0,0,0, 0,2,0,0, 0,0,1,0, -1,-1,0,1]);
    buffer(gl.ARRAY_BUFFER, [0,0, 2,0, 0,2]);
    for (const i of [0, 1]) {
      gl.enableVertexAttribArray(i);
      gl.vertexAttribPointer(i, 2, gl.FLOAT, false, 0, 0);
    }
    for (let i = 0; i < w; ++i) src.fill(i, 4 * i, 4 * i + 3);
    for (const [gamma, contrast, gain] of [[1,1,1], [1.25,0.8,1.5], [0.5,1.5,1], [0.8,1.25,0]]) {
      draw([gamma,contrast,0,0, 1,0,0,0, 0,0,0,0, 0,0,0,gain, 0,0,0,0]);
      for (let i = 0; i < w; ++i) {
        const legacy = gamma === 1 ? i : 255 * (i / 255) ** (1 / gamma) + 0.5;
        const value = gain ? Math.floor(legacy * gain * (i ? contrast : 1))
          : Math.round(255 * (contrast * i / 255) ** gamma);
        expect(i, 0, Math.min(255, value));
      }
    }
  } else {
    const center = 4 * (8 * w + 8);
    if (name === 'bloom_bright') {
      src[center] = 128;
      draw([1/w,1/h,3,1, 0,0,1,1]);
      expect(8, 8, 16); // three darkening passes: x^4
      draw([1/w,1/h,0,2, 0,0,0.5,0.5]);
      expect(8, 8, 0); // outside the view
    } else if (name === 'bloom_down') {
      src[center] = 255;
      for (const [n, nearest, edge] of [[4,184,82], [6,115,13], [8,69,8]]) {
        draw([0,0,1,n, 0,0,1,1]);
        expect(8, 8, 255);
        expect(7, 9, nearest);
        expect(8 - n / 2, 8, edge);
        expect(8 + n / 2, 8, 0);
        expect(4, 12, 0);
      }
      src[center] = 128;
      draw([0,0,1,8, 0,0,1,1]);
      expect(8, 8, 145); // screen, not a sum of shifted copies
    } else {
      src[center] = 200;
      draw([0,0,0.24,1, 0,0,1,1]);
      expect(8, 8, 48);
    }
  }
  for (const b of buffers) gl.deleteBuffer(b);
  gl.deleteTexture(scene);
  gl.deleteVertexArray(vao);
  gl.useProgram(null);
}

export function renderEngineShaderSmokePage(programs) {
  const serialized = JSON.stringify(programs).replaceAll('<', '\\u003c');
  return `<!doctype html>
<html lang="en">
<head><meta charset="utf-8"><title>Engine WebGL2 shader smoke test</title></head>
<body data-result="pending"><pre id="result">pending</pre>
<script>
const sources = ${serialized};
${checkSurfaceEffects}
${checkCorona}
const output = document.getElementById('result');
function compile(gl, type, source, family, stage) {
  const shader = gl.createShader(type);
  gl.shaderSource(shader, source);
  gl.compileShader(shader);
  if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
    const message = gl.getShaderInfoLog(shader) || 'unknown compile error';
    gl.deleteShader(shader);
    throw new Error(family + ' ' + stage + ' shader compilation failed: ' + message);
  }
  return shader;
}
${checkDisplay.toString()}
try {
  const canvas = document.createElement('canvas');
  const gl = canvas.getContext('webgl2', { antialias: false });
  if (!gl) throw new Error('WebGL2 context creation failed');
  for (const source of sources) {
    const vertex = compile(gl, gl.VERTEX_SHADER, source.vertex, source.name, 'vertex');
    const fragment = compile(gl, gl.FRAGMENT_SHADER, source.fragment, source.name, 'fragment');
    const program = gl.createProgram();
    gl.attachShader(program, vertex);
    gl.attachShader(program, fragment);
    gl.bindAttribLocation(program, 0, 'a_position');
    gl.bindAttribLocation(program, 1, 'a_texcoord');
    gl.bindAttribLocation(program, 2, 'a_lmcoord');
    gl.bindAttribLocation(program, 3, 'a_color');
    gl.linkProgram(program);
    gl.deleteShader(vertex);
    gl.deleteShader(fragment);
    if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
      const message = gl.getProgramInfoLog(program) || 'unknown link error';
      gl.deleteProgram(program);
      throw new Error(source.name + ' shader link failed: ' + message);
    }
    if (['world', 'world_opaque', 'world_texeff', 'world_opaque_texeff', 'alias'].includes(source.name))
      checkSurfaceEffects(gl, program, source.name);
    if (source.name === 'corona') checkCorona(gl, program);
    checkDisplay(gl, source.name, program);
    gl.deleteProgram(program);
  }
  const error = gl.getError();
  if (error !== gl.NO_ERROR) throw new Error('WebGL2 error after engine shader test: 0x' + error.toString(16));
  document.body.dataset.result = 'pass';
  output.textContent = JSON.stringify({ profile: gl.getParameter(gl.VERSION), shaders: sources.map(({ name }) => name) });
} catch (error) {
  document.body.dataset.result = 'fail';
  output.textContent = error.stack || error.message;
}
</script></body></html>
`;
}

async function main() {
  const output = process.argv[2];
  if (!output) throw new Error('usage: webgl-engine-shader-smoke.mjs <output.html>');
  const programs = await extractEngineWebGLPrograms();
  await writeFile(output, renderEngineShaderSmokePage(programs));
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  main().catch((error) => {
    console.error(error);
    process.exitCode = 1;
  });
}

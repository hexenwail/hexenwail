#!/usr/bin/env python3
"""Each OIT pass draws with its own per-target blend (#587).

The bug: GL_ImmEnd re-asserted WBOIT's pair (accum ONE, ONE; revealage
ZERO, ONE_MINUS_SRC_COLOR) before every draw inside any OIT pass.  In r_oit
2's moment pass target 1 is the moments, cleared to 0, so ZERO, ... kept it
0 for every immediate draw and every draw after one: water, sprites and
particles composited with no moment data, on GL and -gpu alike.

Held:
  - OIT_ApplyPassBlend (gl_postprocess.c) is the only caller of
    R_SetBlendFuncIndexed in the engine, so no draw site can hard-code a
    pass's pair again;
  - its table, read out of the source per mboit_pass:
      0 WBOIT           0: ONE, ONE   1: ZERO, ONE_MINUS_SRC_COLOR
      1 MBOIT moments   0: ONE, ONE   1: ONE, ONE
      2 MBOIT composite 0: ONE, ONE   1: ZERO, ONE (GL draws one buffer;
                        -gpu keeps revealage bound, left unchanged)
    and it does nothing outside a pass;
  - GL_ImmEnd re-asserts through it, before the draw;
  - OIT_BeginTranslucency and OIT_NextPass set mboit_pass before applying it;
  - OIT_BeginTranslucency gates on OIT_Active (), which honours map_checks,
    and OIT_EndTranslucency on oit_in_pass, so map_checks 1 draws no OIT
    pass at all (it used to run one with the plain programs' single output
    blended into two targets) and End never resolves a pass Begin skipped.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
read = lambda p: (ROOT / p).read_text()
errors = []
pp = read("engine/h2shared/gl_postprocess.c")
vbo = read("engine/h2shared/gl_vbo.c")


def body(src, sig):
	m = re.search(sig + r"\s*\{(.*?)\n\}", src, re.S)
	return m.group(1) if m else None


def strip_comments(s):
	return re.sub(r"/\*.*?\*/", "", s, flags=re.S)


# 1. one owner of the indexed blend
callers = []
for path in sorted((ROOT / "engine").rglob("*.c")):
	src = strip_comments(path.read_text(errors="replace"))
	for m in re.finditer(r"\bR_SetBlendFuncIndexed\s*\(", src):
		line = src.count("\n", 0, m.start()) + 1
		rel = path.relative_to(ROOT).as_posix()
		if rel == "engine/h2shared/gl_pipeline.c" and re.match(
				r"void R_SetBlendFuncIndexed \(GLuint", src[m.start() - 5:m.start() + 40]):
			continue
		callers.append((rel, line))
apb = body(pp, r"void OIT_ApplyPassBlend \(void\)")
if apb is None:
	errors.append("gl_postprocess.c has no OIT_ApplyPassBlend")
else:
	start = pp.index("void OIT_ApplyPassBlend (void)")
	lo = strip_comments(pp[:start]).count("\n") + 1
	hi = lo + strip_comments(pp[start:start + len(apb) + 40]).count("\n")
	for rel, line in callers:
		if not (rel == "engine/h2shared/gl_postprocess.c" and lo <= line <= hi):
			errors.append(f"{rel}:{line} calls R_SetBlendFuncIndexed; only OIT_ApplyPassBlend may")

# 2. the table, evaluated per pass
WANT = {
	0: {0: ("GL_ONE", "GL_ONE"), 1: ("GL_ZERO", "GL_ONE_MINUS_SRC_COLOR")},
	1: {0: ("GL_ONE", "GL_ONE"), 1: ("GL_ONE", "GL_ONE")},
	2: {0: ("GL_ONE", "GL_ONE"), 1: ("GL_ZERO", "GL_ONE")},
}
if apb is not None:
	b = strip_comments(apb)
	if not re.match(r"\s*if \(!oit_in_pass\)\s*return;", b):
		errors.append("OIT_ApplyPassBlend must do nothing outside an OIT pass")
	b = re.sub(r"\s*if \(!oit_in_pass\)\s*return;", "", b, count=1)
	call = r"R_SetBlendFuncIndexed \((\d+), (GL_\w+), (GL_\w+)\);"
	# statements: an unconditional call, or `[else ]if (mboit_pass == N) call`
	stmt = re.compile(r"\s*(?:(else\s+)?if \(mboit_pass == (\d)\)\s*)?" + call)
	got = {p: {} for p in WANT}
	pos, chain_taken = 0, {p: False for p in WANT}
	while pos < len(b.rstrip()):
		m = stmt.match(b, pos)
		if not m:
			errors.append(f"OIT_ApplyPassBlend: cannot read {b[pos:].strip()[:60]!r}")
			break
		is_else, cond, tgt, src, dst = m.groups()
		for p in WANT:
			if cond is None:
				take = True
				chain_taken[p] = False
			else:
				if not is_else:
					chain_taken[p] = False
				take = not chain_taken[p] and int(cond) == p
				chain_taken[p] = chain_taken[p] or take
			if take:
				got[p][int(tgt)] = (src, dst)
		pos = m.end()
	for p, want in WANT.items():
		if got[p] != want:
			errors.append(f"OIT_ApplyPassBlend at mboit_pass {p}: {got[p]}, want {want}")

# 3. GL_ImmEnd re-asserts through it, before the draw
ie = body(vbo, r"void GL_ImmEnd \([^)]*\)")
if ie is None:
	errors.append("gl_vbo.c has no GL_ImmEnd")
else:
	ie = strip_comments(ie)
	a = ie.find("OIT_ApplyPassBlend ();")
	d = min([i for i in (ie.find("RG_DrawImm"), ie.find("glDrawElements_fp"), ie.find("glDrawArrays_fp")) if i >= 0],
		default=-1)
	if a < 0:
		errors.append("GL_ImmEnd must re-assert the OIT blend through OIT_ApplyPassBlend ()")
	elif d >= 0 and a > d:
		errors.append("GL_ImmEnd must re-assert the OIT blend before its draw")

# 4. the transitions set the pass first
bt = body(pp, r"void OIT_BeginTranslucency \(void\)")
np_ = body(pp, r"qboolean OIT_NextPass \(void\)")
et = body(pp, r"void OIT_EndTranslucency \(GLuint scene_fbo\)")
act = body(pp, r"qboolean OIT_Active \(void\)")
if None in (bt, np_, et, act):
	errors.append("OIT_BeginTranslucency / OIT_NextPass / OIT_EndTranslucency / OIT_Active missing")
else:
	bt, np_, et, act = map(strip_comments, (bt, np_, et, act))
	for name, b, passes in (("OIT_BeginTranslucency", bt, ("1", "0")), ("OIT_NextPass", np_, ("2",))):
		applies = [m.start() for m in re.finditer(r"OIT_ApplyPassBlend \(\);", b)]
		if len(applies) != len(passes):
			errors.append(f"{name} must apply the pass blend {len(passes)} time(s), found {len(applies)}")
			continue
		for at, p in zip(applies, passes):
			sets = [m.start() for m in re.finditer(r"mboit_pass = (\d);", b[:at])]
			last = re.findall(r"mboit_pass = (\d);", b[:at])
			if not sets or last[-1] != p:
				errors.append(f"{name} must set mboit_pass = {p} before applying its blend")
	g = re.search(r"\n\s*if \(!OIT_Active \(\)\)\s*return;", bt)
	if not g or g.start() > bt.find("oit_in_pass = true;"):
		errors.append("OIT_BeginTranslucency must gate on OIT_Active () (map_checks suppresses OIT)")
	if not re.match(r"\s*GLenum textarget;.*?\n\s*if \(!oit_in_pass\)\s*return;", et, re.S):
		errors.append("OIT_EndTranslucency must gate on oit_in_pass, pairing with Begin")
	if "map_checks.integer" not in act:
		errors.append("OIT_Active must honour map_checks")

if errors:
	sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS OIT passes blend with their own pair; map_checks draws no OIT pass (#587)")

#!/usr/bin/env python3
"""The Display presets' dynamic-light occlusion tiers, and the menu row (GitHub #97, P5).

GL presets give each setting a shadow-map tier:

  preset      r_shadow_resolution  maxlights  filter  updates  casters
  Crunchy     64                   8          0       2        1
  Retro       64                   8          0       2        1
  Authentic   64                   8          0       2        1
  Faithful    128                  16         1       4        1
  Clean       128                  16         1       4        2
  Modern      256                  16         1       8        2
  Ultra       512                  16         1       16       2
  Cinematic   512                  16         1       16       2

and every preset sets r_dlight_occlusion to M_DLOCCLUSION_MAX, the most the
tier renders: 2 (the cube shadow maps) on desktop GL, 1 on the ES tier and the
software renderer, where a 2 renders as 1.  Checked here:

  * the table, preset by preset, exactly once each. Software sets only the
    occlusion level, not the r_shadow_* cvars;
  * every value inside what gl_shadow.c accepts (the resolution clamp, the
    maxlights clamp to SHADOW_MAX_MAPS, casters 1 or 2), and the cvars it
    names registered there;
  * compile the menu's preset code and cycle both ways on desktop and ES.
    Custom overrides should show User; motion blur and depth of field are
    not preset settings.
  * the Misc menu's "DLight Occlusion" row: placed after "Wall Torch DLs", a
    soft-ok row, stepping r_dlight_occlusion through 0..M_DlightOcclusionMax ()
    with wrap, drawn through M_DlightOcclusion (which reads a 2 as 1 where 2
    does not render) as Off / Walls / Shadows.  M_DlightOcclusionMax is what
    renders now: M_DLOCCLUSION_MAX, except 1 on desktop when
    R_LightCluster_ShadesWorld () is false (r_lightclusters 0, or no compute),
    because the cube maps light only the clustered path's receivers and
    gl_shadow.c builds none without it.  -gpu draws the maps since #340 P6b,
    so it has no ceiling of its own any more (P5a-1 to P6a held it at 1, and
    R_Shadow_Prepare returned before the maps).  A capped row's note says why
    Shadows is missing, inside M_ROWNOTE_MAX;
  * the defaults: r_dlight_occlusion 2 on desktop GL, 1 on the ES tier and in
    the software build, and r_shadow_casters 1 (alias casters only where a
    preset or the player asks).
"""
from pathlib import Path
import re
import subprocess
import tempfile
import sys

ROOT = Path(__file__).resolve().parents[1]
errors = []


def read(rel):
    p = ROOT / rel
    if not p.exists():
        errors.append(f"{rel} is missing")
        return ""
    return p.read_text(errors="replace")


def strip(text):
    return re.sub(r"/\*.*?\*/", " ", re.sub(r"//[^\n]*", " ", text), flags=re.S)


def body_of(text, head):
    m = re.search(head, text)
    if not m:
        return None
    i, depth = m.end() - 1, 0
    while i < len(text):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[m.end():i]
        i += 1
    return None


menu_raw = read("engine/hexen2/menu.c")
menu = strip(menu_raw)
shadow = strip(read("engine/h2shared/gl_shadow.c"))
shadow_h = strip(read("engine/h2shared/gl_shadow.h"))
draw = strip(read("engine/h2shared/gl_draw.c"))

NAMES = ["Crunchy", "Retro", "Authentic", "Faithful", "Clean", "Modern", "Ultra", "Cinematic"]
TABLE = {
    1: (64, 8, 0, 2, 1), 2: (64, 8, 0, 2, 1), 3: (64, 8, 0, 2, 1),
    4: (128, 16, 1, 4, 1), 5: (128, 16, 1, 4, 2),
    6: (256, 16, 1, 8, 2), 7: (512, 16, 1, 16, 2),
    8: (512, 16, 1, 16, 2),
}
CVARS = ["r_shadow_resolution", "r_shadow_maxlights", "r_shadow_filter", "r_shadow_updates", "r_shadow_casters"]

# ------------------------------------------------------------------ the tier ceiling
m = re.search(r"#if defined\(GLQUAKE\) && !defined\(USE_GLES\)\s*#define\s+M_DLOCCLUSION_MAX\s+(\d+)\s*"
              r"#else\s*#define\s+M_DLOCCLUSION_MAX\s+(\d+)\s*#endif", menu)
if not m or (m.group(1), m.group(2)) != ("2", "1"):
    errors.append("M_DLOCCLUSION_MAX must be 2 under defined(GLQUAKE) && !defined(USE_GLES), else 1")

# ------------------------------------------------------------------ the table
adj = body_of(menu, r"static void M_Display_AdjustSliders \(int dir\)\s*\{") or ""
case = re.search(r"case DISP_PRESET:\s*\{(.*?)\n\t\tbreak;\n\t\}", adj, re.S)
case = case.group(1) if case else ""
soft_case = case.partition("#else")[0]
if ('Cvar_SetValue ("r_dlight_occlusion", M_DLOCCLUSION_MAX);' not in soft_case
        or "r_shadow_" in soft_case or "PRESET_SHADOWS" in soft_case):
    errors.append("software presets must use wall occlusion without GPU shadow maps")

def exercise_presets(gles):
    """Compile the real picker against an in-memory console, not a Python copy of its logic."""
    start = menu.index("static const char *const display_preset_names")
    step = menu.index("static void M_Display_StepPreset", start)
    code = menu[start:menu.index("\n}", step) + 2]
    harness = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct { const char *name; float value; } cvar_t;
static cvar_t vars[128];
static int count, gl_filter_idx;
static float gl_max_anisotropy = 16;
static const struct { const char *name; } gl_texmodes[] = { FILTERS };
static cvar_t *Cvar_FindVar(const char *name) {
    for (int i = 0; i < count; ++i)
        if (!strcmp(vars[i].name, name)) return &vars[i];
    assert(count < 128);
    vars[count].name = name;
    vars[count].value = -99;
    return &vars[count++];
}
static void Cvar_SetValueQuick(cvar_t *var, float value) { var->value = value; }
static void Cvar_Set(const char *name, const char *value) {
    assert(!strcmp(name, "gl_texturemode"));
    for (int i = 0; i < 6; ++i)
        if (!strcmp(value, gl_texmodes[i].name)) { gl_filter_idx = i; return; }
    assert(0);
}
PICKER
#define CV(name) Cvar_FindVar(name)->value
int main(void) {
    int current = 4;
    const int filters[] = {1, 1, 1, 1, 2, 5, 5, 5};
    M_Display_DefaultPreset();
    assert(M_Display_DetectPreset() == current);
    assert(!strcmp(display_preset_names[current], "Clean"));
    for (int dir = 1; dir >= -1; dir -= 2) {
        for (int n = 0; n < LEVELS; ++n) {
            current = (current + dir + LEVELS) % LEVELS;
            CV("r_motionblur") = dir > 0;
            CV("r_dof") = dir < 0;
            M_Display_StepPreset(dir);
            assert(M_Display_DetectPreset() == current);
            assert(gl_filter_idx == filters[current]);
            assert(CV("r_motionblur") == (dir > 0) && CV("r_dof") == (dir < 0));
            assert(CV("r_water_planar") == (current < 4 ? 0 : current < 6 ? 2 : 3));
            assert(CV("r_lerpmodels") == (current >= 4));
            assert(CV("r_water_refract") == (current >= 5));
            if (current >= 5) {
                float strength = current == 5 ? 0.5f : current == 6 ? 0.75f : 1;
                assert(CV("r_bloom_intensity") == strength);
                assert(CV("r_coronas_intensity") == (current == 7 ? 0.1f : strength));
                assert(CV("gl_glow_intensity") == (current == 5 ? 0.6f : 1));
            }
            assert(CV("r_hdr") == (current >= 6));
            assert(CV("r_hdr_irisadaptation") == (current >= 6));
            assert(CV("r_dlight_occlusion") == M_DLOCCLUSION_MAX);
#ifdef USE_GLES
            assert(CV("r_lightclusters") == -99 && CV("r_rtworld") == -99);
#else
            assert(CV("r_lightclusters") == 1 && CV("r_lightclusters_models") == 1);
            assert(CV("r_rtworld") == (current == 7));
            assert(CV("r_ssao") == (current > 4 ? current - 4 : 0));
            assert(CV("r_rtworld_shadow_updates") == (current == 7 ? 24 : 16));
#endif
            printf("%s %g %g %g %g %g\n", display_preset_names[current],
                   CV("r_shadow_resolution"), CV("r_shadow_maxlights"),
                   CV("r_shadow_filter"), CV("r_shadow_updates"), CV("r_shadow_casters"));
            CV("r_water_planar") = 1;
            assert(M_Display_DetectPreset() == -1);
        }
    }
}
"""
    levels = 7 if gles else 8
    defines = ["-DUSE_GLES", "-DM_DLOCCLUSION_MAX=1"] if gles else ["-DM_DLOCCLUSION_MAX=2"]
    source = harness.replace("FILTERS", ", ".join('{"%s"}' % m for m in modes))
    source = source.replace("PICKER", code)
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "presets"
        subprocess.run(["cc", "-std=c99", *defines, f"-DLEVELS={levels}", "-x", "c", "-", "-o", exe],
                       input=source, text=True, check=True)
        lines = subprocess.check_output([exe], text=True).splitlines()
    for line in lines:
        name, *values = line.split()
        if tuple(map(int, values)) != TABLE[NAMES.index(name) + 1]:
            errors.append(f"{name}: wrong shadow tier {values}")
    if sorted(line.split()[0] for line in lines) != sorted(NAMES[:levels] * 2):
        errors.append(f"incorrect preset cycle on {'ES' if gles else 'desktop'}")

# what gl_shadow.c accepts
for c in CVARS + ["r_shadow_bias", "r_shadow_cache", "r_shadow_debug"]:
    if not re.search(r'cvar_t\s+\w+\s*=\s*\{"%s",' % c, shadow) \
            or not re.search(r"Cvar_RegisterVariable \(&%s\);" % c, shadow):
        errors.append(f"gl_shadow.c must define and register {c}")
if not re.search(r'cvar_t\s+r_shadow_casters = \{"r_shadow_casters", "1", CVAR_ARCHIVE\};', shadow):
    errors.append('r_shadow_casters must register as "1", CVAR_ARCHIVE before preset selection')
smax = re.search(r"#define\s+SHADOW_MAX_MAPS\s+(\d+)", shadow_h)
smax = int(smax.group(1)) if smax else 0
ens = body_of(shadow, r"static qboolean SH_EnsureTexture \(void\)\s*\{") or ""
lo = re.search(r"if \(res < (\d+)\)\s*res = \1;", ens)
hi = re.search(r"if \(res > (\d+)\)\s*res = \1;", ens)
if not lo or not hi:
    errors.append("SH_EnsureTexture no longer clamps r_shadow_resolution; update this test's range check")
for n, vals in TABLE.items():
    res, lights, filt, upd, cas = vals
    if lo and hi and not int(lo.group(1)) <= res <= int(hi.group(1)):
        errors.append(f"{NAMES[n - 1]}: resolution {res} is outside SH_EnsureTexture's clamp")
    if res & (res - 1):
        errors.append(f"{NAMES[n - 1]}: resolution {res} is not a power of two")
    if not 1 <= lights <= smax:
        errors.append(f"{NAMES[n - 1]}: {lights} lights, SHADOW_MAX_MAPS is {smax}")
    if filt not in (0, 1) or cas not in (1, 2) or upd < 1:
        errors.append(f"{NAMES[n - 1]}: filter {filt}, casters {cas}, updates {upd} out of range")
if [vals[4] for vals in TABLE.values()] != [1, 1, 1, 1, 2, 2, 2, 2]:
    errors.append("alias casters start at Clean")

# ------------------------------------------------------------------ detection
modes = re.search(r"glmode_t gl_texmodes\[NUM_GL_FILTERS\] =\s*\{(.*?)\};", draw, re.S)
modes = re.findall(r'\{\s*"(\w+)"', modes.group(1)) if modes else []
if len(modes) != 6:
    errors.append(f"gl_draw.c: gl_texmodes parsed as {modes}")
else:
    exercise_presets(False)
    exercise_presets(True)

# ------------------------------------------------------------------ the row
gfx_enum = re.search(r"enum\s*\{\s*GFX_CENTERPRINTBG = 0,(.*?)GFX_ITEMS", menu, re.S)
members = re.findall(r"(GFX_\w+)", gfx_enum.group(1)) if gfx_enum else []
if "GFX_DLOCCLUSION" not in members or members[members.index("GFX_DLOCCLUSION") - 1] != "GFX_TORCH_DLIGHT":
    errors.append("GFX_DLOCCLUSION must follow GFX_TORCH_DLIGHT in the Misc menu")
if not re.search(r'"DLight Occlusion:",\s*/\* GFX_DLOCCLUSION \*/', menu_raw):
    errors.append('gfx_labels must carry "DLight Occlusion:" for GFX_DLOCCLUSION')
ga = body_of(menu, r"static void M_Graphics_AdjustSliders \(int dir\)\s*\{") or ""
row = re.search(r"case GFX_DLOCCLUSION:\s*\{(.*?)\}\s*case", ga, re.S)
row = row.group(1) if row else ""
for s in ("int v = M_DlightOcclusion () + dir;", "if (v < 0) v = M_DlightOcclusionMax ();",
          "if (v > M_DlightOcclusionMax ()) v = 0;", 'Cvar_SetValue ("r_dlight_occlusion", v);'):
    if s not in row:
        errors.append(f"the GFX_DLOCCLUSION row must step with `{s}`")
fn = body_of(menu, r"static int M_DlightOcclusion \(void\)\s*\{") or ""
if 'Cvar_VariableValue ("r_dlight_occlusion")' not in fn \
        or "int max = M_DlightOcclusionMax ();" not in fn \
        or "return v < 0 ? 0 : v > max ? max : v;" not in fn:
    errors.append("M_DlightOcclusion must read r_dlight_occlusion clamped to 0..M_DlightOcclusionMax ()")
# The ceiling that renders: the cube maps are gl_shadow.c's, which selects
# lights only while the cluster grid is up (R_LightCluster_Available), so on
# desktop the ceiling follows R_LightCluster_ShadesWorld, its frame-stable twin.
# -gpu draws the maps since #340 P6b, so neither the ceiling nor
# R_Shadow_Prepare asks R_GPU () any more: a -gpu player gets the row GL's
# does, and the default r_dlight_occlusion 2 is live there.
cap = re.search(r"static int M_DlightOcclusionMax \(void\)\s*\{\s*"
                r"#if defined\(GLQUAKE\) && !defined\(USE_GLES\)\s*"
                r"if \(!R_LightCluster_ShadesWorld \(\)\)\s*return 1;\s*#endif\s*"
                r"return M_DLOCCLUSION_MAX;\s*\}", menu)
if not cap:
    errors.append("M_DlightOcclusionMax must return 1 on desktop GL when R_LightCluster_ShadesWorld () is "
                  "false, M_DLOCCLUSION_MAX otherwise, with no -gpu ceiling (#340 P6b draws the maps there)")
prep = body_of(shadow, r"\nvoid R_Shadow_Prepare \(void\)\s*\{") or ""
if not prep or re.search(r"if\s*\(\s*(?:R|SH)_GPU\s*\(\s*\)\s*\)\s*return\b",
                         prep.split("r_dlight_occlusion.integer >= 2")[0]):
    errors.append("gl_shadow.c: R_Shadow_Prepare must not return under -gpu before the cube-map test "
                  "(#340 P6b lifted the P5a-1 gate; the menu's row follows it)")
if not re.search(r"r_dlight_occlusion\.integer >= 2 && !sh_failed && R_LightCluster_Available \(\)", shadow):
    errors.append("gl_shadow.c no longer gates the maps on R_LightCluster_Available (); the row's ceiling "
                  "(M_DlightOcclusionMax) must follow whatever it gates on now")
# Ask the preprocessor which headers menu.c includes.  Reading from stdin
# without include paths keeps dependencies direct; -MG lists missing headers.
# The empty -isystem directory is for GCC, which refuses a <header> outright
# when -nostdinc leaves it no directory at all to search (clang lists it).
with tempfile.TemporaryDirectory() as no_headers:
    for build, defines in (
        ("desktop GL", ("GLQUAKE", "GL_DLSYM")),
        ("GLES", ("GLQUAKE", "USE_GLES")),
        ("WebGL2", ("GLQUAKE", "USE_GLES", "__EMSCRIPTEN__")),
        ("software", ("WEBSOFT", "WEBQUAKE", "__EMSCRIPTEN__")),
    ):
        deps = subprocess.check_output(
            ["cc", "-M", "-MG", "-nostdinc", "-isystem", no_headers, "-x", "c", "-DSDLQUAKE",
             *(f"-D{name}" for name in defines), "-"],
            cwd=ROOT, input=menu_raw, text=True)
        expected = "GLQUAKE" in defines
        if ("gl_lightcluster.h" in deps.split()) != expected:
            errors.append(f'menu.c must {"" if expected else "not "}#include "gl_lightcluster.h" on {build}')
# Capped: the note says why -- the cvar when it is off, the GPU when it is on
# (no compute, or the grid failed to build) -- each inside M_ROWNOTE_MAX.
note = re.search(r'static const char \*M_Graphics_Note \(int row\)\s*\{\s*'
                 r'if \(row == GFX_DLOCCLUSION && M_DlightOcclusionMax \(\) < M_DLOCCLUSION_MAX\)\s*\{\s*'
                 r'return Cvar_VariableValue \("r_lightclusters"\) \? "([^"]*)"\s*:\s*"([^"]*)";\s*\}', menu)
rowmax = re.search(r"#define\s+M_ROWNOTE_MAX\s+(\d+)", menu)
if not note or "r_lightclusters 1" not in note.group(2) or "GPU" not in note.group(1) \
        or re.search(r"not on -gpu", menu):
    errors.append("M_Graphics_Note must say, while the row is capped below the tier, that Shadows need "
                  "r_lightclusters 1 (cvar off) or that the GPU cannot draw them (cvar on); the -gpu note is "
                  "gone with the -gpu cap (#340 P6b)")
else:
    for n in note.groups():
        if not rowmax or len(n) > int(rowmax.group(1)):
            errors.append(f"the capped row's note \"{n}\" runs past M_ROWNOTE_MAX")

gd = body_of(menu, r"static void M_Graphics_Draw \(void\)\s*\{") or ""
if not re.search(r'names\[\] = \{ "Off", "Walls", "Shadows" \};.*?names\[M_DlightOcclusion \(\)\]', gd, re.S):
    errors.append("the row must draw Off / Walls / Shadows through M_DlightOcclusion")
skip = body_of(menu_raw, r"static qboolean M_Graphics_IsSkip \(int i\)\s*\{") or ""
okc = re.search(r"soft-ok:(.*?)\*/", skip, re.S)
if not okc or "GFX_DLOCCLUSION" not in okc.group(1):
    errors.append("GFX_DLOCCLUSION is a soft-ok row (r_surf.c, r_light.c, r_main.c read the cvar)")

# ------------------------------------------------------------------ the defaults
rm = read("engine/hexen2/gl_rmain.c")
if not re.search(r'#ifdef USE_GLES\n(?:[^#\n][^\n]*\n)*?cvar_t\s+r_dlight_occlusion = \{"r_dlight_occlusion", "1", CVAR_ARCHIVE\};\n'
                 r'(?:[^#\n][^\n]*\n)*?#else\n(?:[^#\n][^\n]*\n)*?cvar_t\s+r_dlight_occlusion = \{"r_dlight_occlusion", "2", CVAR_ARCHIVE\};\n(?:[^#\n][^\n]*\n)*?#endif', rm):
    errors.append("gl_rmain.c: r_dlight_occlusion defaults to 2 on desktop, 1 under USE_GLES")
if not re.search(r'cvar_t\s+r_dlight_occlusion = \{"r_dlight_occlusion", "1", CVAR_ARCHIVE\};',
                 read("engine/hexen2/r_soft_web.c")):
    errors.append("r_soft_web.c: r_dlight_occlusion defaults to 1")

if errors:
    print("FAIL test_shadow_presets:")
    for e in errors:
        print("  " + e)
    sys.exit(1)
print("ok: desktop and ES presets carry their shadow-map tier and are detected as themselves; the occlusion row "
      "and defaults follow the tier (#97 P5)")

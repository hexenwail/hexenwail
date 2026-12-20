"""Program rows and batch jobs for the model and world stage checks."""
from itertools import product
import re


def job_pattern(name):
    return rf"\{{\s*&gl_shader_{name},\s*RPROG_{name.upper()}\s*\}}"


def desktop_only(code, pos):
    """True inside #ifndef USE_GLES, but not its #else arm."""
    stack = []
    for m in re.finditer(r"^\s*#\s*(ifndef|ifdef|if|else|elif|endif)\b(.*)$", code[:pos], re.M):
        d, rest = m.group(1), m.group(2).strip()
        if d in ("ifndef", "ifdef", "if"):
            stack.append(d == "ifndef" and rest == "USE_GLES")
        elif d in ("else", "elif") and stack:
            stack[-1] = False
        elif d == "endif" and stack:
            stack.pop()
    return any(stack)


def check_builds(code, builds, errors):
    """Check each row and its matching job in the correct batch and GL tier."""
    tables = {
        False: re.search(r"static const shader_job_t gameplay_jobs\[\]\s*=\s*\{([^;]*)\};", code),
        True: re.search(r"void GL_EnsureOITShaders\s*\(void\)\s*\{\s*"
                        r"static const shader_job_t jobs\[\]\s*=\s*\{([^;]*)\};", code),
    }
    for name, (row, job) in builds.items():
        oit = name.endswith("_oit")
        desktop = oit or name.startswith("skeletal") or "_np" in name
        for what, rx in (("row", row), ("job", job)):
            found = list(re.finditer(rx, code))
            if len(found) != 1:
                errors.append(f"{name}: expected one {what} {rx[:70]}..., found {len(found)}")
                continue
            pos = found[0].start()
            if desktop_only(code, pos) != desktop:
                errors.append(f"{name}'s {what} must be {'inside' if desktop else 'outside'} #ifndef USE_GLES")
            table = tables[oit]
            if what == "job" and not (table and table.start(1) <= pos < table.end(1)):
                errors.append(f"{name}: missing job in {'GL_EnsureOITShaders' if oit else 'gameplay_jobs'}")


def model_program_builds(family):
    """Map program name to (table row, batch job) patterns. OIT changes only the fragment stage."""
    builds = {}
    for affine, chrome, oit in product((False, True), repeat=3):
        vertex = ("_np" if affine else "") + ("_texeff" if chrome else "")
        fragment = vertex + ("_oit" if oit else "")
        name = family + fragment
        rid = "RPROG_" + name.upper()
        defines = (" GLSL_NOPERSP" if affine else "") + (" GLSL_TEXEFF" if chrome else "")
        frag_defines = defines + (" GLSL_OIT_TWIN" if oit else "")
        row = (rf'\[{rid}\] = \{{ "{name}", RPROG_LINK_ATTRIBS, \{{\s*'
               rf'\{{ GLSL_VERT_HEADER{defines}, s{family}_vert, "s{family}{vertex}\.vert" \}},\s*'
               rf'\{{ GLSL_ALIAS_FRAG_HEADER{frag_defines}, salias_frag, "salias{fragment}\.frag" \}} \}} \}},')
        builds[name] = (row, job_pattern(name))
    if family == "alias":  # unlit liquids also use salias_vert, never affine
        for suffix, header in (("", ""), ("_oit", " GLSL_OIT_TWIN")):
            name = "alias_water" + suffix
            rid = "RPROG_" + name.upper()
            row = (rf'\[{rid}\] = \{{ "{name}", RPROG_LINK_ATTRIBS, \{{\s*'
                   rf'\{{ GLSL_VERT_HEADER, salias_vert, "salias\.vert" \}},\s*'
                   rf'\{{ GLSL_ALIAS_FRAG_HEADER GLSL_WATER{header}, salias_frag, "s{name}\.frag" \}} \}} \}},')
            builds[name] = (row, job_pattern(name))
    return builds

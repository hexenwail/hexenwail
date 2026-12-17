"""Expected non-instanced model programs for the alias stage checks."""
from itertools import product


def model_program_builds(family):
    """Map program name to (table row, init call) patterns. OIT changes only the fragment stage."""
    builds = {}
    for affine, chrome, oit in product((False, True), repeat=3):
        vertex = ("_np" if affine else "") + ("_texeff" if chrome else "")
        fragment = vertex + ("_oit" if oit else "")
        name = family + fragment
        rid = "RPROG_" + name.upper()
        defines = (" GLSL_NOPERSP" if affine else "") + (" GLSL_TEXEFF" if chrome else "")
        frag_defines = defines + (" GLSL_OIT_TWIN" if oit else "")
        init = "GL_InitOITProgramSplit" if oit else "GL_InitProgramSplit"
        row = (rf'\[{rid}\] = \{{ "{name}", RPROG_LINK_ATTRIBS, \{{\s*'
               rf'\{{ GLSL_VERT_HEADER{defines}, s{family}_vert, "s{family}{vertex}\.vert" \}},\s*'
               rf'\{{ GLSL_ALIAS_FRAG_HEADER{frag_defines}, salias_frag, "salias{fragment}\.frag" \}} \}} \}},')
        builds[name] = (row, rf"{init}\(&gl_shader_{name}, {rid}\);")
    if family == "alias":  # unlit liquids also use salias_vert, never affine
        for suffix, header, init in (("", "", "GL_InitProgramSplit"),
                                     ("_oit", " GLSL_OIT_TWIN", "GL_InitOITProgramSplit")):
            name = "alias_water" + suffix
            rid = "RPROG_" + name.upper()
            row = (rf'\[{rid}\] = \{{ "{name}", RPROG_LINK_ATTRIBS, \{{\s*'
                   rf'\{{ GLSL_VERT_HEADER, salias_vert, "salias\.vert" \}},\s*'
                   rf'\{{ GLSL_ALIAS_FRAG_HEADER GLSL_WATER{header}, salias_frag, "s{name}\.frag" \}} \}} \}},')
            builds[name] = (row, rf"{init}\(&gl_shader_{name}, {rid}\);")
    return builds

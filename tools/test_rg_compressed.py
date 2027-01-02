#!/usr/bin/env python3
"""Gate test for SDL_GPU block-compressed texture support (#77):
- verifies all 36 S3TC / RGTC / BPTC / ASTC GL formats map to their exact
  SDL_GPUTextureFormat in engine/h2shared/rg_resource.c
- verifies RG_SupportsCompressed, RG_TexCompressedImage2D, tightly-packed
  compressed upload transfer info (pixels_per_row = rows_per_layer = 0),
  compressed sub-upload guard, gl_texcreate.c routing, gl_vidsdl.c -gpu
  format probing, and gl_draw.c GL_InternalFormat -gpu bypass
- verifies wiring mutations fail the gate
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
RG_DEVICE = ROOT / "engine/h2shared/rg_device.h"
RG_RESOURCE = ROOT / "engine/h2shared/rg_resource.c"
GL_TEXCREATE = ROOT / "engine/h2shared/gl_texcreate.c"
GL_VIDSDL = ROOT / "engine/h2shared/gl_vidsdl.c"
GL_DRAW = ROOT / "engine/h2shared/gl_draw.c"

ASTC_DIMS = [
    "4x4", "5x4", "5x5", "6x5", "6x6", "8x5", "8x6",
    "8x8", "10x5", "10x6", "10x8", "10x10", "12x10", "12x12",
]

EXPECTED_FORMATS = [
    ("GL_COMPRESSED_RGB_S3TC_DXT1_EXT", "SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM"),
    ("GL_COMPRESSED_RGBA_S3TC_DXT1_EXT", "SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM"),
    ("GL_COMPRESSED_RGBA_S3TC_DXT3_EXT", "SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM"),
    ("GL_COMPRESSED_RGBA_S3TC_DXT5_EXT", "SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM"),
    ("GL_COMPRESSED_RED_RGTC1", "SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM"),
    ("GL_COMPRESSED_RG_RGTC2", "SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM"),
    ("GL_COMPRESSED_RGBA_BPTC_UNORM", "SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM"),
    ("GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM", "SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB"),
]
for dim in ASTC_DIMS:
    EXPECTED_FORMATS.append(
        (f"GL_COMPRESSED_RGBA_ASTC_{dim}_KHR", f"SDL_GPU_TEXTUREFORMAT_ASTC_{dim}_UNORM")
    )
    EXPECTED_FORMATS.append(
        (f"GL_COMPRESSED_SRGB8_ALPHA8_ASTC_{dim}_KHR", f"SDL_GPU_TEXTUREFORMAT_ASTC_{dim}_UNORM_SRGB")
    )


def extract_fn(text: str, sig: str) -> str:
    m = re.search(rf"^{re.escape(sig)}\s*\n?\{{", text, re.M)
    if not m:
        raise AssertionError(f"missing function {sig}")
    pos = m.end()
    depth = 1
    while depth and pos < len(text):
        ch = text[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
        pos += 1
    return text[m.start():pos]


def check_wiring(
    rg_dev: str, rg_res: str, texcreate: str, vidsdl: str, gl_draw: str
) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    req("RG_TexCompressedImage2D (" in rg_dev,
        "rg_device.h must declare RG_TexCompressedImage2D")
    req("RG_SupportsCompressed (GLenum internalformat);" in rg_dev,
        "rg_device.h must declare RG_SupportsCompressed")

    fmt_fn = extract_fn(
        rg_res,
        "static qboolean RGT_CompressedFormat (GLenum glformat, SDL_GPUTextureFormat *fmt)",
    )
    for gl_fmt, sdl_fmt in EXPECTED_FORMATS:
        pat = (
            rf"case\s+{re.escape(gl_fmt)}\s*:"
            rf"(?:\s*case\s+\w+\s*:)*\s*\*fmt\s*=\s*{re.escape(sdl_fmt)}\s*;\s*return\s+true\s*;"
        )
        req(re.search(pat, fmt_fn) is not None,
            f"RGT_CompressedFormat must map {gl_fmt} -> {sdl_fmt}")

    supp_fn = extract_fn(rg_res, "qboolean RG_SupportsCompressed (GLenum internalformat)")
    req("RGT_CompressedFormat (internalformat, &fmt)" in supp_fn,
        "RG_SupportsCompressed must map via RGT_CompressedFormat")
    req("SDL_GPUTextureSupportsFormat (rg_dev, fmt, SDL_GPU_TEXTURETYPE_2D," in supp_fn
        and "SDL_GPU_TEXTUREUSAGE_SAMPLER" in supp_fn,
        "RG_SupportsCompressed must query SDL_GPUTextureSupportsFormat for 2D SAMPLER")

    queue_fn = extract_fn(
        rg_res,
        "static void RGT_QueueUpload (rgtex_t *t, int level, int layer, int x, int y, int z,\n"
        "\t\t\t     int w, int h, int d, GLenum format, GLenum type,\n"
        "\t\t\t     const void *pixels, int row_length)",
    )
    req("u->compressed = false;" in queue_fn,
        "RGT_QueueUpload must initialize u->compressed = false")

    comp_fn = extract_fn(
        rg_res,
        "void RG_TexCompressedImage2D (GLenum target, GLuint tex, GLint level, GLenum internalformat,\n"
        "\t\t\t      GLsizei width, GLsizei height, GLsizei imagesize,\n"
        "\t\t\t      const void *data)",
    )
    req("RGT_CompressedFormat (internalformat, &fmt)" in comp_fn,
        "RG_TexCompressedImage2D must resolve format via RGT_CompressedFormat")
    req("t->bpp = 0;" in comp_fn,
        "RG_TexCompressedImage2D must set t->bpp = 0")
    req("t->usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;" in comp_fn,
        "RG_TexCompressedImage2D must set SAMPLER-only usage")
    req("u->compressed = true;" in comp_fn,
        "RG_TexCompressedImage2D must mark upload u->compressed = true")
    req("RGT_FlushIfRead (t);" in comp_fn,
        "RG_TexCompressedImage2D must flush pending read hazards via RGT_FlushIfRead")

    sub_fn = extract_fn(
        rg_res,
        "void RG_TexSubImage (GLenum target, GLuint tex, GLint level, GLint x, GLint y,\n"
        "\t\t     GLsizei width, GLsizei height, GLint row_length,\n"
        "\t\t     GLenum format, GLenum type, const void *pixels)",
    )
    req("if (t->bpp == 0)" in sub_fn,
        "RG_TexSubImage must guard against compressed textures (t->bpp == 0)")

    issue_fn = extract_fn(
        rg_res,
        "void RG_Res_IssueUploads (SDL_GPUCopyPass *copy, SDL_GPUTransferBuffer *tb)",
    )
    req("src.pixels_per_row = u->compressed ? 0 : u->w;" in issue_fn,
        "RG_Res_IssueUploads must set pixels_per_row = 0 for compressed uploads")
    req("src.rows_per_layer = u->compressed ? 0 : u->h;" in issue_fn,
        "RG_Res_IssueUploads must set rows_per_layer = 0 for compressed uploads")

    tc_fn = extract_fn(
        texcreate,
        "void R_TexCompressedImage2D (GLenum target, GLuint tex, GLint level, GLenum internalformat,\n"
        "\t\t\t     GLsizei width, GLsizei height, GLsizei imagesize,\n"
        "\t\t\t     const void *data)",
    )
    req("RG_TexCompressedImage2D (target, tex, level, internalformat," in tc_fn,
        "R_TexCompressedImage2D must route -gpu calls to RG_TexCompressedImage2D")
    req("RG_NoteUnhandled" not in tc_fn,
        "R_TexCompressedImage2D must not keep the RG_NoteUnhandled stub")

    nullgl_fn = extract_fn(vidsdl, "static void GL_Init_NullGL (void)")
    req("gl_have_s3tc = RG_SupportsCompressed (GL_COMPRESSED_RGBA_S3TC_DXT1_EXT)" in nullgl_fn,
        "GL_Init_NullGL must probe gl_have_s3tc via RG_SupportsCompressed")
    req("gl_have_rgtc = RG_SupportsCompressed (GL_COMPRESSED_RED_RGTC1)" in nullgl_fn,
        "GL_Init_NullGL must probe gl_have_rgtc via RG_SupportsCompressed")
    req("gl_have_bptc = RG_SupportsCompressed (GL_COMPRESSED_RGBA_BPTC_UNORM)" in nullgl_fn,
        "GL_Init_NullGL must probe gl_have_bptc via RG_SupportsCompressed")
    req("gl_have_astc = RG_SupportsCompressed (GL_COMPRESSED_RGBA_ASTC_4x4_KHR)" in nullgl_fn,
        "GL_Init_NullGL must probe gl_have_astc via RG_SupportsCompressed")
    req("Texture compression: unavailable" not in nullgl_fn,
        "GL_Init_NullGL must log probed compression families instead of unavailable")

    intfmt_fn = extract_fn(
        gl_draw,
        "static int GL_InternalFormat (const gltexture_t *glt, int uncompressed)",
    )
    req("#ifdef USE_SDL_GPU" in intfmt_fn and "if (R_GPU ())" in intfmt_fn
        and "return uncompressed;" in intfmt_fn,
        "GL_InternalFormat must bypass online BC7 compression under R_GPU ()")

    return errs


def run_mutants(
    rg_dev: str, rg_res: str, texcreate: str, vidsdl: str, gl_draw: str
) -> None:
    mutants = [
        ("drop RG_SupportsCompressed decl", "rg_dev",
         lambda s: s.replace("qboolean RG_SupportsCompressed (GLenum internalformat);", "")),
        ("drop BC1 RGB mapping", "rg_res",
         lambda s: s.replace("case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:", "")),
        ("drop BC7 sRGB mapping", "rg_res",
         lambda s: s.replace(
             "case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM:\n\t\t*fmt = SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB; return true;",
             "")),
        ("drop ASTC 8x8 UNORM mapping", "rg_res",
         lambda s: s.replace(
             "case GL_COMPRESSED_RGBA_ASTC_8x8_KHR:\n\t\t*fmt = SDL_GPU_TEXTUREFORMAT_ASTC_8x8_UNORM; return true;",
             "")),
        ("drop ASTC 12x12 sRGB mapping", "rg_res",
         lambda s: s.replace(
             "case GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR:\n\t\t*fmt = SDL_GPU_TEXTUREFORMAT_ASTC_12x12_UNORM_SRGB; return true;",
             "")),
        ("drop u->compressed = false init", "rg_res",
         lambda s: s.replace("u->compressed = false;", "")),
        ("drop u->compressed = true mark", "rg_res",
         lambda s: s.replace("u->compressed = true;", "")),
        ("drop compressed pixels_per_row=0", "rg_res",
         lambda s: s.replace("src.pixels_per_row = u->compressed ? 0 : u->w;",
                             "src.pixels_per_row = u->w;")),
        ("drop compressed rows_per_layer=0", "rg_res",
         lambda s: s.replace("src.rows_per_layer = u->compressed ? 0 : u->h;",
                             "src.rows_per_layer = u->h;")),
        ("drop RG_TexSubImage bpp==0 guard", "rg_res",
         lambda s: s.replace("if (t->bpp == 0)", "if (0)")),
        ("restore R_TexCompressedImage2D stub", "texcreate",
         lambda s: s.replace(
             "RG_TexCompressedImage2D (target, tex, level, internalformat,\n\t\t\t\t\t width, height, imagesize, data);",
             'RG_NoteUnhandled ("R_TexCompressedImage2D (no block formats yet)");')),
        ("drop -gpu S3TC probe", "vidsdl",
         lambda s: s.replace(
             "gl_have_s3tc = RG_SupportsCompressed (GL_COMPRESSED_RGBA_S3TC_DXT1_EXT)",
             "gl_have_s3tc = false && RG_SupportsCompressed (GL_COMPRESSED_RGBA_S3TC_DXT1_EXT)")),
        ("drop -gpu BPTC probe", "vidsdl",
         lambda s: s.replace(
             "gl_have_bptc = RG_SupportsCompressed (GL_COMPRESSED_RGBA_BPTC_UNORM)",
             "gl_have_bptc = false && RG_SupportsCompressed (GL_COMPRESSED_RGBA_BPTC_UNORM)")),
        ("drop GL_InternalFormat R_GPU bypass", "gl_draw",
         lambda s: s.replace("if (R_GPU ())", "if (0)")),
    ]
    for name, which, fn in mutants:
        args = {
            "rg_dev": rg_dev,
            "rg_res": rg_res,
            "texcreate": texcreate,
            "vidsdl": vidsdl,
            "gl_draw": gl_draw,
        }
        mutated = fn(args[which])
        assert mutated != args[which], f"mutant {name!r} was a no-op"
        args[which] = mutated
        errs = check_wiring(
            args["rg_dev"], args["rg_res"], args["texcreate"],
            args["vidsdl"], args["gl_draw"],
        )
        if not errs:
            raise AssertionError(f"mutant {name!r} escaped check_wiring")
    print(f"test_rg_compressed: all {len(mutants)} wiring mutants caught")


def main() -> int:
    rg_dev = RG_DEVICE.read_text()
    rg_res = RG_RESOURCE.read_text()
    texcreate = GL_TEXCREATE.read_text()
    vidsdl = GL_VIDSDL.read_text()
    gl_draw = GL_DRAW.read_text()

    errs = check_wiring(rg_dev, rg_res, texcreate, vidsdl, gl_draw)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1

    run_mutants(rg_dev, rg_res, texcreate, vidsdl, gl_draw)
    print(f"test_rg_compressed: OK ({len(EXPECTED_FORMATS)} compressed formats verified)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

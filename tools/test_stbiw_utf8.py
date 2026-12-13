#!/usr/bin/env python3
"""Screenshots open their file through stb_image_write's UTF-8 path on Windows.

Ironwail parity: Unicode paths.  The engine's paths are UTF-8 (quakefs.c
FS_FOpen converts them with CP_UTF8 for _wfopen).  stb_image_write opens with
the ANSI fopen unless STBIW_WINDOWS_UTF8 is defined before its implementation
is compiled, so a PNG/JPG screenshot under a non-ASCII directory failed while
everything FS_FOpen opened worked.  This pins the define, its _WIN32 guard,
its place ahead of the implementation include, and that image.c is the one
translation unit compiling that implementation.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
errors = []

impl_units = []
for p in sorted((ROOT / "engine").rglob("*.c")):
    # engine/tests/ holds standalone harnesses (imgcheck.c writes its own
    # fixture images), never linked into the engine binary this pins.
    if p.relative_to(ROOT).parts[:2] == ("engine", "tests"):
        continue
    if re.search(r"^\s*#\s*define\s+STB_IMAGE_WRITE_IMPLEMENTATION\b", p.read_text(errors="replace"), re.M):
        impl_units.append(p.relative_to(ROOT).as_posix())
if impl_units != ["engine/h2shared/image.c"]:
    errors.append("stb_image_write's implementation must be compiled in engine/h2shared/image.c only, found: %s" % impl_units)

src = (ROOT / "engine/h2shared/image.c").read_text()
inc = src.find('#include "stb_image_write.h"')
guard = re.search(r"#ifdef _WIN32\s*\n\s*#define STBIW_WINDOWS_UTF8\s*\n\s*#endif", src)
if inc < 0:
    errors.append('image.c must include "stb_image_write.h"')
elif not guard:
    errors.append("image.c must define STBIW_WINDOWS_UTF8 under #ifdef _WIN32")
elif guard.start() > inc:
    errors.append("STBIW_WINDOWS_UTF8 must be defined before stb_image_write.h is included")

hdr = (ROOT / "engine/h2shared/stb_image_write.h").read_text()
if "#if defined(_WIN32) && defined(STBIW_WINDOWS_UTF8)" not in hdr or "_wfopen" not in hdr:
    errors.append("vendored stb_image_write.h no longer routes STBIW_WINDOWS_UTF8 to _wfopen; recheck the define")

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS screenshots open UTF-8 paths through _wfopen on Windows")

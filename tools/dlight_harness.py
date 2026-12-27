"""Link the lifted R_MarkLights/R_AddDynamicLights loops to the live mark pool."""
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]

MARK_LAYOUT = '''
#include "r_dlightmark.h"
const dlightmark_layout_t r_dlightmark_layout = DLIGHTMARK_LAYOUT;
'''


def build_policy(work):
    subprocess.run(["cargo", "build", "--offline", "--quiet", "--release",
                    "--manifest-path", "engine/rust/Cargo.toml", "--features", "lightmap_policy",
                    "--target-dir", work], check=True, cwd=ROOT)
    return Path(work) / "release/libengine_rs.a"


def link_policy(src, exe, library):
    return subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-w", "-ffp-contract=off",
                           "-I", ROOT / "engine/h2shared", "-Wl,--gc-sections", "-o", exe,
                           src, library, "-lm"], capture_output=True, text=True)

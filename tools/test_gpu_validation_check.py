#!/usr/bin/env python3
"""tools/gpu-validation-check.sh counts validation warnings against a baseline.

The script fails a -gpu config on any "Validation Error" and, since the
layerCount fix (patches/sdl3-vk-3d-layercount.patch) took the warning count
on lavapipe to 0, also on more "Validation Warning" lines than
GPU_VALIDATION_MAX_WARNINGS (default 0), not counting lines that match the
GPU_VALIDATION_WARN_ALLOW regex.

This runs the real script against a fake engine that prints a canned
validation-layer log, a fake ICD and a fake layer manifest, so no Vulkan, GPU
or game data is needed: only bash, coreutils and grep.  It checks the
summary's counts and the exit status for the default baseline, a raised
baseline, the allowlist, bad knob values and an error line.

  python3 tools/test_gpu_validation_check.py [script]

The optional argument runs another copy of the script (for mutation checks).
"""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "tools" / "gpu-validation-check.sh"

LAYERCOUNT = "WARNING-VkImageSubresourceRange-layerCount-compatibility"
OTHER = "BestPractices-vkCreateDevice-specialuse-extension"


# the layer's stdout format, as lavapipe runs log it: id line, message, objects
def warn(mid):
    return (f"Validation Warning: [ {mid} ] | MessageID = 0x9b0d5645\n"
            "vkCmdPipelineBarrier(): pImageMemoryBarriers[0].subresourceRange.layerCount is 1 ...\n"
            "Objects: 1\n    [0] VkImage 0x950000000095\n")


ERROR = ("Validation Error: [ VUID-vkCmdDraw-None-09600 ] | MessageID = 0x4a5b6c7d\n"
         "vkCmdDraw(): image layout mismatch ...\nObjects: 1\n")
CLEAN = "Playing demo1\nSDL_GPU: Vulkan on llvmpipe\n"
THREE = CLEAN + warn(LAYERCOUNT) + warn(LAYERCOUNT) + warn(OTHER)

fail = []


def run(tmp, log, env=None):
    (tmp / "canned.log").write_text(log)
    e = {k: v for k, v in os.environ.items() if not k.startswith("GPU_VALIDATION_")}
    e.pop("OUT", None)
    e.pop("KEEP", None)
    e.update(VK_ICD_FILENAMES=str(tmp / "lvp_icd.x86_64.json"), VK_LAYER_PATH=str(tmp / "layers"),
             TMPDIR=str(tmp / "out"), FRAMES="1", FAKE_LOG=str(tmp / "canned.log"))
    e.update(env or {})
    p = subprocess.run(["bash", str(SCRIPT), str(tmp / "engine"), str(tmp / "base"),
                        "demo1-fsaa4-bloom", "courtyard-fsaa4-bloom"],
                       env=e, capture_output=True, text=True, timeout=60)
    row = re.search(r"^demo1-fsaa4-bloom +(\S+) +(\S+) +(\S+) +(\S+) +(.*)$", p.stdout, re.M)
    return p.returncode, row.groups() if row else None, p.stdout + p.stderr


def case(tmp, name, log, env, want_rc, want_cols=None, want_text=()):
    rc, cols, out = run(tmp, log, env)
    if rc != want_rc:
        fail.append(f"{name}: exit {rc}, want {want_rc}\n{out}")
        return
    if want_cols is not None and (cols is None or cols[:3] != want_cols):
        fail.append(f"{name}: valerr/valwarn/allowed {cols and cols[:3]}, want {want_cols}\n{out}")
    for t in want_text:
        if t not in out:
            fail.append(f"{name}: output lacks {t!r}\n{out}")


with tempfile.TemporaryDirectory(prefix="gpu-validation-test.") as d:
    tmp = Path(d)
    engine = tmp / "engine"
    engine.write_text('#!/usr/bin/env bash\ncat "$FAKE_LOG"\necho VALIDATION-CHECK-DONE\n')
    engine.chmod(0o755)
    (tmp / "lvp_icd.x86_64.json").write_text("{}\n")
    (tmp / "layers").mkdir()
    (tmp / "layers" / "VkLayer_khronos_validation.json").write_text("{}\n")
    (tmp / "base" / "data1" / "maps").mkdir(parents=True)
    (tmp / "base" / "data1" / "maps" / "demo1.bsp").write_bytes(b"")
    (tmp / "out").mkdir()

    case(tmp, "clean log", CLEAN, {}, 0, ("0", "0", "0"),
         ["0 counted warnings, max 0 a config", "SKIP (no sot/courtyard)"])
    case(tmp, "3 warnings, default baseline 0", THREE, {}, 1, ("0", "3", "0"),
         [f"FAIL: 3 warnings > 0: {LAYERCOUNT} x2 {OTHER} x1"])
    case(tmp, "3 warnings, max 3", THREE, {"GPU_VALIDATION_MAX_WARNINGS": "3"}, 0, ("0", "3", "0"))
    case(tmp, "3 warnings, max 2", THREE, {"GPU_VALIDATION_MAX_WARNINGS": "2"}, 1, ("0", "3", "0"),
         ["FAIL: 3 warnings > 2"])
    case(tmp, "allow layerCount only", THREE, {"GPU_VALIDATION_WARN_ALLOW": LAYERCOUNT}, 1,
         ("0", "1", "2"), ["FAIL: 1 warnings > 0"])
    case(tmp, "allow both ids", THREE, {"GPU_VALIDATION_WARN_ALLOW": f"{LAYERCOUNT}|{OTHER}"}, 0,
         ("0", "0", "3"))
    case(tmp, "allow one, max 1", THREE,
         {"GPU_VALIDATION_WARN_ALLOW": LAYERCOUNT, "GPU_VALIDATION_MAX_WARNINGS": "1"}, 0, ("0", "1", "2"))
    case(tmp, "error still fails under a high baseline", CLEAN + ERROR,
         {"GPU_VALIDATION_MAX_WARNINGS": "99"}, 1, ("1", "0", "0"), ["FAIL: VUID-vkCmdDraw-None-09600 x1"])
    case(tmp, "bad max", CLEAN, {"GPU_VALIDATION_MAX_WARNINGS": "two"}, 2)
    case(tmp, "negative max", CLEAN, {"GPU_VALIDATION_MAX_WARNINGS": "-1"}, 2)
    case(tmp, "bad allow regex", CLEAN, {"GPU_VALIDATION_WARN_ALLOW": "(unclosed"}, 2)
    header = subprocess.run(["bash", str(SCRIPT)], capture_output=True, text=True)
    for knob in ("GPU_VALIDATION_MAX_WARNINGS", "GPU_VALIDATION_WARN_ALLOW"):
        if knob not in header.stdout:
            fail.append(f"usage header does not document {knob}")

if fail:
    print("FAIL:\n  " + "\n  ".join(fail))
    sys.exit(1)
print("ok: gpu-validation-check.sh counts warnings per config, fails above "
      "GPU_VALIDATION_MAX_WARNINGS (default 0) and skips GPU_VALIDATION_WARN_ALLOW matches")

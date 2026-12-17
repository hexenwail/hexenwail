#!/usr/bin/env python3
"""tools/gpu-validation-check.sh counts validation warnings against a baseline.

The script fails a -gpu config on any "Validation Error" and on more
"Validation Warning" lines than
GPU_VALIDATION_MAX_WARNINGS (default 0), not counting lines that match the
GPU_VALIDATION_WARN_ALLOW regex.

This runs the real script against a fake engine that prints a canned
validation-layer log, a fake ICD and a fake layer manifest, so no Vulkan, GPU
or game data is needed: only bash, coreutils and grep.  It checks the
summary's counts and the exit status for the default baseline, a raised
baseline, the allowlist, bad knob values and an error line; and for --synth
(SYNTH_BASEDIR, no generator run) that -testdata is passed and that a synth
config fails on each unhealthy line of the engine's own renderer_status and
gpu_unrouted reports, on a placeholder model, a Host_Error or a missing map;
and that a hardware (nvidia) ICD is refused unless GPU_VALIDATION_HARDWARE=1.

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


# renderer_status and gpu_unrouted as a healthy -gpu run prints them
HEALTHY = """[RENDERER] SDL_GPU frame: scene 640x480, last frame 30 draws (4 from buffers) in 5 segments, 0 draws dropped, 106 frames
[RENDERER] SDL_GPU last frame: 4 indirect draws, 0 dispatches dropped, 0 asynchronous readbacks asked
[RENDERER] postprocess=ready HDR-targets=yes OIT=yes SSBO=yes anisotropy=no lod-bias=yes FBO-test=fail sample-shading=no
[RENDERER] shaders: 2d=ok flat=ok world=ok world_opaque=ok alias=ok particle=ok sky_layers=ok OIT=ok/ok/ok
[RENDERER] texture-create calls naming a texture other than the one bound: 0
gpu_unrouted: 21 calls into 5 of 155 GL entry points
gpu_unrouted: 0 routed calls the SDL_GPU backend did not handle, 0 kinds
"""


def run(tmp, log, env=None, args=("demo1-fsaa4-bloom", "courtyard-fsaa4-bloom"), base=None):
    (tmp / "canned.log").write_text(log)
    e = {k: v for k, v in os.environ.items() if not k.startswith("GPU_VALIDATION_")}
    e.pop("OUT", None)
    e.pop("KEEP", None)
    e.update(VK_ICD_FILENAMES=str(tmp / "lvp_icd.x86_64.json"), VK_LAYER_PATH=str(tmp / "layers"),
             TMPDIR=str(tmp / "out"), FRAMES="1", FAKE_LOG=str(tmp / "canned.log"))
    e.update(env or {})
    p = subprocess.run(["bash", str(SCRIPT), str(tmp / "engine"), base or str(tmp / "base"), *args],
                       env=e, capture_output=True, text=True, timeout=60)
    row = re.search(r"^%s +(\S+) +(\S+) +(\S+) +(\S+) +(.*)$" % re.escape(args[0]), p.stdout, re.M)
    return p.returncode, row.groups() if row else None, p.stdout + p.stderr


def case(tmp, name, log, env, want_rc, want_cols=None, want_text=(), **kw):
    rc, cols, out = run(tmp, log, env, **kw)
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
    # the banner only when -testdata is on the command line, as FS_Init does
    engine.write_text('#!/usr/bin/env bash\n'
                      'printf "%s\\n" "$@" > "$FAKE_LOG.args"\n'
                      'case " $* " in *" -testdata "*) [ -n "${FAKE_NO_BANNER:-}" ] || '
                      'echo "*** TEST DATA MODE: synthetic content, not Hexen II (-testdata) ***";; esac\n'
                      'cat "$FAKE_LOG"\necho VALIDATION-CHECK-DONE\n')
    engine.chmod(0o755)
    (tmp / "lvp_icd.x86_64.json").write_text("{}\n")
    (tmp / "layers").mkdir()
    (tmp / "layers" / "VkLayer_khronos_validation.json").write_text("{}\n")
    (tmp / "base" / "data1" / "maps").mkdir(parents=True)
    (tmp / "base" / "data1" / "maps" / "demo1.bsp").write_bytes(b"")
    (tmp / "out").mkdir()

    case(tmp, "clean log", CLEAN, {}, 0, ("0", "0", "0"),
         ["0 counted warnings, max 0 a config", "SKIP (no sot/courtyard)"])
    for swapchain, expected in (("0", "-gpuheadless"), ("1", "-window")):
        case(tmp, expected, CLEAN, {"GPU_VALIDATION_SWAPCHAIN": swapchain}, 0)
        args = (tmp / "canned.log.args").read_text().splitlines()
        if "-gpu" not in args or set(args) & {"-gpuheadless", "-window"} != {expected}:
            fail.append(f"expected -gpu {expected}, got {args}")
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
    synth = tmp / "synth"
    (synth / "data1" / "maps").mkdir(parents=True)
    (synth / "data1" / "hexenwail-testdata.txt").write_text("HEXENWAIL SYNTHETIC TEST DATA 1\n")
    for m in ("synth1", "synth2"):
        (synth / "data1" / "maps" / (m + ".bsp")).write_bytes(b"")
    SY = {"SYNTH_BASEDIR": str(synth)}
    sk = dict(base="--synth", args=("synth-oit1",))

    def sick(old, new):
        assert old in HEALTHY, old
        return HEALTHY.replace(old, new)

    case(tmp, "synth healthy", CLEAN + HEALTHY, SY, 0, ("0", "0", "0"), **sk)
    case(tmp, "synth session healthy", CLEAN + HEALTHY, SY, 0, ("0", "0", "0"),
         base="--synth", args=("synth-session",))
    case(tmp, "synth without the banner", CLEAN + HEALTHY, dict(SY, FAKE_NO_BANNER="1"), 1,
         want_text=["FAIL: no TEST DATA MODE banner"], **sk)
    for label, old, new, text in [
        ("unhandled calls", "0 routed calls the SDL_GPU", "3 routed calls the SDL_GPU",
         "gpu_unrouted: 3 routed calls"),
        ("no unrouted report", "gpu_unrouted: 0 routed calls the SDL_GPU backend did not handle, 0 kinds\n", "",
         "no gpu_unrouted report"),
        ("postprocess", "postprocess=ready", "postprocess=unavailable", "postprocess not ready"),
        ("shader", "alias=ok", "alias=fail", "a shader failed"),
        ("no shader report", "[RENDERER] shaders:", "[RENDERER] shaderz:", "no shader report"),
        ("draws", "0 draws dropped", "2 draws dropped", "draws dropped"),
        ("dispatches", "0 dispatches dropped", "1 dispatches dropped", "dispatches dropped"),
        ("texture creates", "bound: 0\n", "bound: 4\n", "mismatched texture creates"),
    ]:
        case(tmp, "synth " + label, CLEAN + sick(old, new), SY, 1, want_text=["FAIL: " + text], **sk)
    case(tmp, "synth Host_Error", CLEAN + "Host_Error: Mod_LoadModel: bad\n" + HEALTHY, SY, 1,
         want_text=["FAIL: Host_Error: Mod_LoadModel: bad"], **sk)
    case(tmp, "synth placeholder", CLEAN + 'Warning: model "models/x.mdl" not found, using placeholder\n'
         + HEALTHY, SY, 1, want_text=["using placeholder"], **sk)
    case(tmp, "synth validation error", CLEAN + ERROR + HEALTHY, SY, 1, ("1", "0", "0"), **sk)
    case(tmp, "synth unknown config", CLEAN, SY, 2, base="--synth", args=("synth-nope",))
    case(tmp, "synth basedir without marker", CLEAN, {"SYNTH_BASEDIR": str(tmp / "base")}, 2, **sk)
    (synth / "data1" / "maps" / "synth2.bsp").unlink()
    case(tmp, "synth map missing fails, not skips", CLEAN + HEALTHY, SY, 1,
         want_text=["FAIL (no data1/synth2"], base="--synth", args=("synth-session",))
    # the retail configs never ask for -testdata, so no banner is wanted
    case(tmp, "retail config, no banner wanted", CLEAN, {}, 0, ("0", "0", "0"))

    # a hardware ICD only with GPU_VALIDATION_HARDWARE=1, so CI stays on lavapipe
    nv = tmp / "nvidia_icd.json"
    nv.write_text("{}\n")
    case(tmp, "nvidia ICD refused by default", CLEAN, {"VK_ICD_FILENAMES": str(nv)}, 2,
         want_text=["refusing a hardware ICD", "GPU_VALIDATION_HARDWARE=1 allows it"])
    case(tmp, "nvidia ICD refused with the opt-in at 0", CLEAN,
         {"VK_ICD_FILENAMES": str(nv), "GPU_VALIDATION_HARDWARE": "0"}, 2, want_text=["refusing a hardware ICD"])
    case(tmp, "nvidia ICD accepted with the opt-in", CLEAN,
         {"VK_ICD_FILENAMES": str(nv), "GPU_VALIDATION_HARDWARE": "1"}, 0, ("0", "0", "0"),
         [f"ICD {nv}"])
    case(tmp, "nvidia ICD, opt-in still fails an error", CLEAN + ERROR,
         {"VK_ICD_FILENAMES": str(nv), "GPU_VALIDATION_HARDWARE": "1"}, 1, ("1", "0", "0"))
    case(tmp, "lavapipe ICD unaffected by the opt-in", CLEAN, {"GPU_VALIDATION_HARDWARE": "1"}, 0,
         ("0", "0", "0"), ["lvp_icd.x86_64.json"])
    case(tmp, "bad hardware value", CLEAN, {"VK_ICD_FILENAMES": str(nv), "GPU_VALIDATION_HARDWARE": "yes"}, 2)
    # no VK_ICD_FILENAMES: the opt-in picks the NixOS NVIDIA ICD, which this
    # box may or may not have, so pin the path it names, not the exit status
    NIXOS_NV = "/run/opengl-driver/share/vulkan/icd.d/nvidia_icd.json"
    rc, _, out = run(tmp, CLEAN, {"VK_ICD_FILENAMES": "", "GPU_VALIDATION_HARDWARE": "1"})
    if NIXOS_NV not in out or rc not in (0, 2) or "refusing" in out:
        fail.append(f"opt-in default ICD: exit {rc}, want {NIXOS_NV} named and not refused\n{out}")

    header = subprocess.run(["bash", str(SCRIPT)], capture_output=True, text=True)
    for knob in ("GPU_VALIDATION_MAX_WARNINGS", "GPU_VALIDATION_WARN_ALLOW", "GPU_VALIDATION_HARDWARE",
                 "SYNTH_BASEDIR", "--synth"):
        if knob not in header.stdout:
            fail.append(f"usage header does not document {knob}")

if fail:
    print("FAIL:\n  " + "\n  ".join(fail))
    sys.exit(1)
print("ok: gpu-validation-check.sh counts warnings per config, fails above "
      "GPU_VALIDATION_MAX_WARNINGS (default 0), skips GPU_VALIDATION_WARN_ALLOW matches, "
      "holds --synth configs to the engine's own health reports, and refuses a hardware ICD "
      "without GPU_VALIDATION_HARDWARE=1")

#!/usr/bin/env python3
"""SDL's Vulkan defragmenter stays off while a command buffer is recording.

SDL 3.4's VULKAN_CreateTexture submits a layout-barrier command buffer of
its own, and with no window claimed (-gpu -gpuheadless) every submit runs
VULKAN_INTERNAL_DefragmentMemory.  The engine records its frame into one
command buffer and creates textures lazily (rg_resource.c RGT_Realize), so
the defragmenter moved textures the open frame had already sampled: the
old VkImage was left in TRANSFER_SRC_OPTIMAL on every level and the frame,
submitted after, sampled it (VUID-vkCmdDraw-None-09600, 10-22 a run on
courtyard at -fsaa 4 with bloom).  patches/sdl3-vk-defrag-while-recording.patch
counts recording command buffers and defragments only from the last one.

This pins what keeps that fix in the build: the patch is on both patched
SDLs the flake builds (Linux and .#win64), it still carries every part of
the guard (a counter raised on acquire, lowered on submit and on cancel,
and the defrag condition reading it), and the runtime check that catches a
regression, tools/gpu-validation-check.sh, still runs the config that
found it.
"""
from pathlib import Path
import os
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
PATCH_NAME = "sdl3-vk-defrag-while-recording.patch"
PATCH = ROOT / "patches" / PATCH_NAME
FLAKE = ROOT / "flake.nix"
CHECK = ROOT / "tools" / "gpu-validation-check.sh"

fail = []


def code(text):
    return "\n".join(ln for ln in text.splitlines() if not ln.lstrip().startswith("#"))


flake = code(FLAKE.read_text())
for pkg in ("sdl3Patched", "sdl3PatchedWin64"):
    m = re.search(rf"\b{pkg}\s*=\s*\S+\.sdl3\.overrideAttrs\s*\(old:\s*\{{(.*?)\}}\);", flake, re.S)
    if not m:
        fail.append(f"flake.nix: no {pkg} = <pkgs>.sdl3.overrideAttrs (old: {{ ... }});")
        continue
    if f"./patches/{PATCH_NAME}" not in m.group(1):
        fail.append(f"flake.nix: {pkg} does not apply patches/{PATCH_NAME}")

if not PATCH.is_file():
    fail.append(f"missing patches/{PATCH_NAME}")
else:
    # the post-image: context and added lines, what SDL reads once patched
    lines = PATCH.read_text().split("\n@@ ", 1)[1].splitlines() if "\n@@ " in PATCH.read_text() else []
    added = "\n".join(ln[1:] for ln in lines
                      if ln[:1] in (" ", "+") and not ln.startswith("+++"))
    want = {
        "the renderer's recording counter":
            r"SDL_AtomicInt\s+recordingCommandBufferCount\s*;",
        "the raise when a command buffer is acquired":
            r"SDL_AtomicIncRef\(&renderer->recordingCommandBufferCount\)",
        "the lower on submit, telling whether others still record":
            r"othersRecording\s*=\s*!SDL_AtomicDecRef\(&renderer->recordingCommandBufferCount\)",
        "the defrag condition reading it":
            r"performCleanups\s*&&\s*!othersRecording\s*&&\s*renderer->allocationsToDefragCount\s*>\s*0",
    }
    for what, pat in want.items():
        if not re.search(pat, added):
            fail.append(f"{PATCH_NAME}: lost {what} ({pat})")
    # the lower on cancel: a cancelled buffer recorded nothing that will
    # run, and leaving it counted would stop the defragmenter for good
    if len(re.findall(r"SDL_AtomicDecRef\(&renderer->recordingCommandBufferCount\)", added)) < 2:
        fail.append(f"{PATCH_NAME}: VULKAN_Cancel no longer lowers the recording count")
    hunks = PATCH.read_text().split("\n@@ ")
    if not any("return (SDL_GPUCommandBuffer *)commandBuffer;" in h and "SDL_AtomicIncRef" in h for h in hunks):
        fail.append(f"{PATCH_NAME}: the raise is no longer at the end of VULKAN_AcquireCommandBuffer")
    if not any("vkResetCommandBuffer" in h and "SDL_AtomicDecRef" in h and "Submit" not in h for h in hunks):
        fail.append(f"{PATCH_NAME}: the cancel-side lower is no longer beside VULKAN_Cancel's reset")

if not CHECK.is_file():
    fail.append("missing tools/gpu-validation-check.sh")
else:
    text = CHECK.read_text()
    if not os.access(CHECK, os.X_OK):
        fail.append("tools/gpu-validation-check.sh is not executable")
    for needle in ("courtyard-fsaa4-bloom", "demo1-fsaa4-bloom", 'grep -c "Validation Error"',
                   "VK_LAYER_KHRONOS_validation", "lvp_icd"):
        if needle not in text:
            fail.append(f"tools/gpu-validation-check.sh: lost {needle!r}")

if fail:
    print("FAIL:\n  " + "\n  ".join(fail))
    sys.exit(1)
print(f"ok: {PATCH_NAME} on sdl3Patched and sdl3PatchedWin64, guard intact, "
      "gpu-validation-check.sh runs the configs that found it")

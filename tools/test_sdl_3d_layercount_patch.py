#!/usr/bin/env python3
"""SDL's whole-texture barriers on a 3D image name every depth slice.

SDL 3.4's VULKAN_CreateTexture makes every 3D image 2D_ARRAY_COMPATIBLE and
stores texture->layerCount = 1 for it, and VULKAN_INTERNAL_FullTextureMemoryBarrier
passed that 1 as the barrier's layerCount.  Under VK_KHR_maintenance9 that
names depth slice 0 only, so the validation layer flags every such barrier
(WARNING-VkImageSubresourceRange-layerCount-compatibility: 5 a run on demo1,
14 on the demo session, from the post-process LUTs and the light-cluster
grid).  patches/sdl3-vk-3d-layercount.patch passes VK_REMAINING_ARRAY_LAYERS
for 3D textures, as SDL's own subresource barrier already does.

This pins that fix: the patch is on both patched SDLs the flake builds
(Linux and .#win64), after the defrag patch whose line offsets it was made
against, its hunk is well formed, and it still swaps the bare
texture->layerCount in the whole-texture barrier for the 3D-aware value.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
PATCH_NAME = "sdl3-vk-3d-layercount.patch"
AFTER = "sdl3-vk-defrag-while-recording.patch"
PATCH = ROOT / "patches" / PATCH_NAME
FLAKE = ROOT / "flake.nix"

fail = []


def code(text):
    return "\n".join(ln for ln in text.splitlines() if not ln.lstrip().startswith("#"))


flake = code(FLAKE.read_text())
for pkg in ("sdl3Patched", "sdl3PatchedWin64"):
    m = re.search(rf"\b{pkg}\s*=\s*\S+\.sdl3\.overrideAttrs\s*\(old:\s*\{{(.*?)\}}\);", flake, re.S)
    if not m:
        fail.append(f"flake.nix: no {pkg} = <pkgs>.sdl3.overrideAttrs (old: {{ ... }});")
        continue
    body = m.group(1)
    if f"./patches/{PATCH_NAME}" not in body:
        fail.append(f"flake.nix: {pkg} does not apply patches/{PATCH_NAME}")
    elif f"./patches/{AFTER}" not in body or body.index(f"./patches/{AFTER}") > body.index(f"./patches/{PATCH_NAME}"):
        fail.append(f"flake.nix: {pkg} must apply {PATCH_NAME} after {AFTER} (its line offsets)")

if not PATCH.is_file():
    fail.append(f"missing patches/{PATCH_NAME}")
else:
    text = PATCH.read_text()
    if "--- a/src/gpu/vulkan/SDL_gpu_vulkan.c\n+++ b/src/gpu/vulkan/SDL_gpu_vulkan.c\n" not in text:
        fail.append(f"{PATCH_NAME}: no SDL_gpu_vulkan.c file header")
    hunks = re.split(r"\n(?=@@ )", text)[1:]
    if len(hunks) != 1:
        fail.append(f"{PATCH_NAME}: expected one hunk, found {len(hunks)}")
    for h in hunks:
        lines = h.rstrip("\n").split("\n")
        hm = re.match(r"@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@", lines[0])
        if not hm:
            fail.append(f"{PATCH_NAME}: bad hunk header {lines[0]!r}")
            continue
        old_n, new_n = int(hm.group(1) or 1), int(hm.group(2) or 1)
        body = lines[1:]
        if sum(ln[:1] in (" ", "-") for ln in body) != old_n or sum(ln[:1] in (" ", "+") for ln in body) != new_n:
            fail.append(f"{PATCH_NAME}: hunk line counts do not match its header (patch will not apply)")
        pre = "\n".join(ln[1:] for ln in body if ln[:1] in (" ", "-"))
        post = "\n".join(ln[1:] for ln in body if ln[:1] in (" ", "+"))
        # anchored to the whole-texture barrier's argument list; the
        # subresource barrier passes textureSubresource fields instead
        anchor = r"texture->levelCount,\s*0,\s*{}\s*texture\);\s*\}}"
        if not re.search(anchor.format(r"texture->layerCount,"), pre):
            fail.append(f"{PATCH_NAME}: no longer replaces FullTextureMemoryBarrier's bare texture->layerCount")
        if not re.search(anchor.format(
                r"(?:/\*.*?\*/\s*)?\(texture->type\s*==\s*SDL_GPU_TEXTURETYPE_3D\)\s*\?\s*"
                r"VK_REMAINING_ARRAY_LAYERS\s*:\s*texture->layerCount,"), post, re.S):
            fail.append(f"{PATCH_NAME}: lost the 3D -> VK_REMAINING_ARRAY_LAYERS layerCount")

if fail:
    print("FAIL:\n  " + "\n  ".join(fail))
    sys.exit(1)
print(f"ok: {PATCH_NAME} on sdl3Patched and sdl3PatchedWin64 after {AFTER}, "
      "3D whole-texture barriers use VK_REMAINING_ARRAY_LAYERS")

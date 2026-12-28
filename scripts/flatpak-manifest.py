#!/usr/bin/env python3
"""Emit the CI manifest next to the original, after installing the SDK."""
from hashlib import sha256
import json
from pathlib import Path
import subprocess


MANIFEST = Path(__file__).resolve().parents[1] / "flatpak/io.github.hexenwail.hexenwail.yml"


def sdk_commit(ref, branch):
    return subprocess.check_output(
        ["flatpak", "--system", "info", "--show-commit", f"{ref}//{branch}"],
        text=True,
    ).strip()


def pin_inputs(manifest, directory, commits):
    # v6 hashes only the manifest itself. --show-manifest inlines the locked
    # crate list, but local files are still paths. Don't hash the engine dir:
    # flatpak-builder always rebuilds that final module from the checkout.
    inputs = sha256()
    for commit in commits:
        inputs.update(bytes.fromhex(commit))
    for module in manifest["modules"]:
        for source in module["sources"]:
            if source["type"] in ("file", "patch") and "path" in source:
                inputs.update(sha256((directory / source["path"]).read_bytes()).digest())
        if module["name"] == "rust-deps":
            # A key miss still restores an older cache by architecture.
            # Include the SDK and rust-stable commits in the module checksum
            # too: flatpak-builder normally keys on their branch/names only.
            module["build-options"]["env"]["HEXENWAIL_RUST_INPUTS"] = inputs.hexdigest()
            return
    raise ValueError("missing rust-deps module")


if __name__ == "__main__":
    manifest = json.loads(subprocess.check_output(["flatpak-builder", "--show-manifest", MANIFEST]))
    refs = [manifest["sdk"], *manifest["sdk-extensions"]]
    pin_inputs(manifest, MANIFEST.parent, [sdk_commit(ref, manifest["runtime-version"]) for ref in refs])
    print(json.dumps(manifest, sort_keys=True, indent=2))

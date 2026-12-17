#!/usr/bin/env python3
"""Linux launcher data selection with original and repacked archives (#173, #931).

Runs AppRun and the Flatpak wrapper against a stub tree whose hexenwail echoes its arguments:
  - base archive beside the .AppImage    -> -basedir <that dir>
  - user data in legacy or XDG locations -> no -basedir
  - an add-on without a base archive     -> keep looking for game data
  - neither                              -> a message naming both places and
    --get-demo, exit 1, engine not started
  - an explicit -basedir, -help, -version -> passed straight through
  - --get-demo [DIR]                     -> DIR or the engine's user directory
And the flake's appimage output pins a tagged type2-runtime, not "continuous".

Verified end to end on the real AppImage in a distro-like FHS: retail data
beside it loads the bundled gamecode from inside the image and renders
demo1; the demo data loads Raven's demo progs; ~/.hexen2 data runs; no data
prints the message and exits.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
errors = []

def run(args, beside=None, home_data=None, flatpak=False, *, xdg=None, xdg_data=None, legacy=False):
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        app = t / "AppDir"
        (app / "usr/bin").mkdir(parents=True)
        if flatpak:
            # Stage the sandbox's /app/bin under the same temporary prefix.
            script = (ROOT / "flatpak/hexenwail.sh").read_text()
            (app / "AppRun").write_text(script.replace("/app/bin/", '"$PWD/usr/bin"/'))
        else:
            shutil.copy(ROOT / "appimage/AppRun", app / "AppRun")
        (app / "usr/bin/hexenwail").write_text('#!/bin/sh\necho "ENGINE $*"\n')
        (app / "usr/bin/get_demo.sh").write_text('#!/bin/sh\necho "GETDEMO $*"\n')
        for f in ("AppRun", "usr/bin/hexenwail", "usr/bin/get_demo.sh"):
            os.chmod(app / f, 0o755)
        home = t / "home"
        home.mkdir()
        if legacy:
            (home / ".hexen2").mkdir()
        if home_data:
            (home / ".hexen2/data1").mkdir(parents=True)
            (home / ".hexen2/data1" / home_data).write_bytes(b"P")
        if xdg_data:
            root, archive = xdg_data
            data = t / root / "hexen2/data1"
            data.mkdir(parents=True)
            (data / archive).write_bytes(b"P")
        game = t / "game"
        game.mkdir()
        if beside:
            (game / "data1").mkdir()
            (game / "data1" / beside).write_bytes(b"P")
        # Never open a real Zenity dialog on the developer's desktop.
        for cmd in ("dirname", "readlink", "mkdir"):
            (t / cmd).symlink_to(shutil.which(cmd))
        env = {"PATH": str(t), "HOME": str(home),
               "APPIMAGE": str(game / "H.AppImage")}
        if xdg is not None:
            env["XDG_DATA_HOME"] = xdg.replace("$T", str(t))
        r = subprocess.run([str(app / "AppRun")] + args, cwd=app, env=env, capture_output=True, text=True)
        if not legacy and not home_data and (home / ".hexen2").exists():
            errors.append(f"{args!r} created a legacy directory on a fresh account")
        if args == ["--get-demo"] and r.returncode == 0:
            if not Path(r.stdout.strip().removeprefix("GETDEMO ")).is_dir():
                errors.append(f"download destination missing: {r.stdout!r}")
        return r.returncode, r.stdout.replace(str(t), "$T") + r.stderr.replace(str(t), "$T")

for archive in ("pak0.pak", "000-pak0.pk3"):
    rc, out = run(["+map", "demo1"], beside=archive, home_data="pak0.pak")
    if rc or out.strip() != "ENGINE -basedir $T/game +map demo1":
        errors.append(f"{archive} beside the AppImage must take precedence: {out!r}")
    for flatpak in (False, True):
        rc, out = run(["+map", "demo1"], beside="textures.pk3", home_data=archive, flatpak=flatpak)
        if rc or out.strip() != "ENGINE +map demo1":
            errors.append(f"home {archive} must run without -basedir (flatpak={flatpak}): {out!r}")
    for xdg, root in ((None, "home/.local/share"), ("", "home/.local/share"),
                      ("relative", "home/.local/share"), ("$T/My Data", "My Data")):
        rc, out = run(["+map", "demo1"], xdg=xdg, xdg_data=(root, archive))
        if rc or out.strip() != "ENGINE +map demo1":
            errors.append(f"XDG_DATA_HOME={xdg!r}, {archive}: {out!r}")
for flatpak in (False, True):
    rc, out = run([], beside="zz-loose.pk3", home_data="000-pak1.pk3", flatpak=flatpak)
    if not rc or "ENGINE" in out or "game data" not in out:
        errors.append(f"non-base PK3s must not start the engine (flatpak={flatpak}): {out!r}")
rc, out = run([])
if rc == 0 or "ENGINE" in out or "--get-demo" not in out or "$T/home/.local/share/hexen2/data1/" not in out:
    errors.append(f"no data must explain both places and --get-demo, exit nonzero: rc={rc} {out!r}")
rc, out = run([], xdg="$T/My Data", xdg_data=("My Data", "000-pak0.pk3"), legacy=True)
if not rc or "ENGINE" in out or "$T/home/.hexen2/data1/" not in out:
    errors.append(f"even an empty legacy directory must win over XDG data: {out!r}")
rc, out = run(["-userdir", "/custom save"])
if rc or out.strip() != "ENGINE -userdir /custom save":
    errors.append(f"explicit userdir was ignored: {out!r}")
rc, out = run(["-userdir", "/custom save"], beside="pak0.pak")
if rc or out.strip() != "ENGINE -basedir $T/game -userdir /custom save":
    errors.append(f"explicit userdir must not displace a beside install: {out!r}")
for flag in ("-help", "-version"):
    rc, out = run([flag])
    if f"ENGINE {flag}" not in out:
        errors.append(f"{flag} must pass straight through: {out!r}")
rc, out = run(["-basedir", "/x"], beside="000-pak0.pk3")
if "ENGINE -basedir /x" not in out or "$T/game" in out:
    errors.append(f"an explicit -basedir must win: {out!r}")
for xdg, legacy, dest in ((None, False, "$T/home/.local/share/hexen2"),
                          ("relative", False, "$T/home/.local/share/hexen2"),
                          ("$T/My Data", False, "$T/My Data/hexen2"),
                          ("$T/My Data", True, "$T/home/.hexen2")):
    rc, out = run(["--get-demo"], xdg=xdg, legacy=legacy)
    if rc or out.strip() != f"GETDEMO {dest}":
        errors.append(f"--get-demo must fetch into {dest}: {out!r}")
rc, out = run(["--get-demo", "/d"])
if "GETDEMO /d" not in out:
    errors.append(f"--get-demo DIR must fetch into DIR: {out!r}")

flake = (ROOT / "flake.nix").read_text()
if not re.search(r"type2-runtime/releases/download/\d+/runtime-x86_64", flake) or "download/continuous" in flake:
    errors.append("the AppImage runtime must be pinned to a tagged type2-runtime release")

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS AppImage and Flatpak: PAK/PK3 selection, missing data, pass-through, --get-demo")

#!/usr/bin/env python3
"""Portal of Praevus shares the base game's config.cfg (engine/h2shared/cfgshare.h).

The bug: switching from the base game to the mission pack (the Mods menu, or
`game portals`) ran unbindall and exec'd <userdir>/portals/config.cfg, a stale
file from whenever Portals was last played.  Every bind made in the base game
was gone; with a file written by an older build, Portals came up with no
keyboard movement while the base game played fine.

This drives the real client, headless (SDL offscreen), against a retail
install, each case in a throwaway -userdir, and reads `bind <key>` back out of
qconsole.log:

  1. -portals at startup reads data1's config.cfg, not a stale portals one;
  2. `game portals` at runtime does the same (Host_Game_f's exec path);
  3. a Portals session writes data1's config.cfg and leaves portals' alone;
  4. a portals config.cfg NEWER than data1's still loses: mtimes are not
     trusted (the web launcher restamps every file at each launch);
  5. the base game and a real mod are unchanged: data1 reads data1's, and a
     mod keeps its own config.cfg;
  6. a first-ever launch straight into Portals creates data1/config.cfg;
  7. a mod on top of Portals with no config.cfg of its own starts from data1's,
     not portals' frozen one, and then keeps its own;
  8. a mod's shipped autoexec.cfg cannot undo archived settings (such as a
     chosen display preset) saved in the player's config.cfg.

Needs retail data with the mission pack (data1/pak0+pak1, portals/pak3), which
the free demo does not have, so it is a local check, not a CI one: it SKIPs
(exit 0, says so) when the install is missing.  BASEDIR overrides ~/hexen2,
ENGINE overrides ./result/bin/hexenwail.

Usage: python3 tools/test_portals_shared_config.py
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ENGINE = os.path.abspath(os.environ.get("ENGINE", "result/bin/hexenwail"))
BASEDIR = os.path.abspath(os.path.expanduser(os.environ.get("BASEDIR", "~/hexen2")))

failures = 0


def check(cond, msg):
    global failures
    if cond:
        print(f"  ok   {msg}")
    else:
        print(f"  FAIL {msg}")
        failures += 1


def write(path, text, mtime):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)
    os.utime(path, (mtime, mtime))


def run(userdir, args, basedir=None):
    """Run the client to completion; return qconsole.log's text."""
    env = dict(os.environ)
    env.update(SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy")
    env.pop("LD_LIBRARY_PATH", None)  # breaks nix-built engines on this box
    cmd = [ENGINE, "-basedir", basedir or BASEDIR, "-userdir", userdir, "-condebug",
           "-nosound", "-width", "320", "-height", "240", "-window"] + args
    try:
        p = subprocess.run(cmd, env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=60)
        rc, out = p.returncode, p.stdout
    except subprocess.TimeoutExpired as e:   # never reached `quit`
        rc, out = "timeout", e.stdout or b""
    log = ""
    for root, _, files in os.walk(userdir):
        if "qconsole.log" in files:
            with open(os.path.join(root, "qconsole.log"), errors="replace") as f:
                log += f.read()
    if not log:
        log = out.decode(errors="replace")
    return rc, log


def bound(log, key):
    """Every value `bind <key>` printed, in order."""
    return re.findall(r'^"%s" = "([^"]*)"' % re.escape(key), log, re.M)


def read(path):
    with open(path) as f:
        return f.read()


NOW = time.time()
OLD = NOW - 86400 * 60      # two months ago
OLDER = NOW - 86400 * 120


def case_startup(tmp):
    print("1. -portals at startup reads data1's config.cfg")
    u = os.path.join(tmp, "c1")
    write(f"{u}/data1/config.cfg", 'unbindall\nbind k "echo DATA1"\n', OLD)
    write(f"{u}/portals/config.cfg", 'unbindall\nbind k "echo STALE"\n', OLDER)
    rc, log = run(u, ["-portals", "+bind", "k", "+quit"])
    check(bound(log, "k") == ["echo DATA1"],
          f"k is data1's bind under -portals (got {bound(log, 'k')}, rc={rc})")


def case_runtime(tmp):
    print("2. `game portals` at runtime reads data1's config.cfg")
    u = os.path.join(tmp, "c2")
    write(f"{u}/data1/config.cfg", 'unbindall\nbind k "echo DATA1"\n', OLD)
    write(f"{u}/portals/config.cfg", 'unbindall\nbind k "echo STALE"\n', OLDER)
    # Host_Game_f clears the command buffer and execs the new gamedir's
    # hexen.rc, whose stuffcmds does not replay the command line, so the
    # query runs from portals' autoexec.cfg, exec'd right after config.cfg.
    write(f"{u}/portals/autoexec.cfg", "bind k\nquit\n", OLDER)
    rc, log = run(u, ["+game", "portals"])
    check('"game" changed to "data1;portals"' in log, "the switch happened")
    check(bound(log, "k") == ["echo DATA1"],
          f"k after the switch is data1's bind (got {bound(log, 'k')}, rc={rc})")


def case_write(tmp):
    print("3. a Portals session writes data1's config.cfg")
    u = os.path.join(tmp, "c3")
    write(f"{u}/data1/config.cfg", 'unbindall\nbind k "echo DATA1"\n', OLD)
    stale = 'unbindall\nbind k "echo STALE"\n'
    write(f"{u}/portals/config.cfg", stale, OLDER)
    rc, log = run(u, ["-portals", "+bind", "j", "centerview", "+quit"])
    d1 = read(f"{u}/data1/config.cfg")
    check('bind "j" "centerview"' in d1, "the new bind landed in data1/config.cfg")
    check('bind "k" "echo DATA1"' in d1, "the old data1 bind is kept")
    check(read(f"{u}/portals/config.cfg") == stale, "portals/config.cfg is untouched")
    check(not os.path.exists(f"{u}/data1/config.cfg.tmp"), "no temporary left behind")


def case_newer_portals(tmp):
    print("4. a NEWER portals config.cfg still loses to data1's (mtimes are not trusted)")
    u = os.path.join(tmp, "c4")
    write(f"{u}/data1/config.cfg", 'unbindall\nbind k "echo DATA1"\n', OLDER)
    newer = 'unbindall\nbind k "echo PORTALSNEW"\n'
    write(f"{u}/portals/config.cfg", newer, NOW + 86400)   # even from the future
    rc, log = run(u, ["-portals", "+bind", "k", "+quit"])
    check(bound(log, "k") == ["echo DATA1"],
          f"Portals reads data1's (got {bound(log, 'k')})")
    check(read(f"{u}/portals/config.cfg") == newer, "portals/config.cfg is left on disk untouched")
    check("PORTALSNEW" not in read(f"{u}/data1/config.cfg"), "and never copied into data1's")


def case_unchanged(tmp):
    print("5. the base game and real mods are unchanged")
    u = os.path.join(tmp, "c5")
    write(f"{u}/data1/config.cfg", 'unbindall\nbind k "echo DATA1"\n', OLD)
    write(f"{u}/portals/config.cfg", 'unbindall\nbind k "echo STALE"\n', NOW)
    rc, log = run(u, ["+bind", "k", "+quit"])
    check(bound(log, "k") == ["echo DATA1"],
          f"data1 reads data1's even with a newer portals file (got {bound(log, 'k')})")

    mod = "cfgsharetestmod"
    os.makedirs(f"{u}/{mod}", exist_ok=True)
    write(f"{u}/{mod}/config.cfg", 'unbindall\nbind k "echo MOD"\n', OLD)
    rc, log = run(u, ["-game", mod, "+bind", "j", "sizeup", "+bind", "k", "+quit"])
    check(bound(log, "k") == ["echo MOD"],
          f"a mod reads its own config.cfg (got {bound(log, 'k')})")
    check('bind "j" "sizeup"' in read(f"{u}/{mod}/config.cfg"),
          "and writes its own")
    check("\"j\" \"sizeup\"" not in read(f"{u}/data1/config.cfg"),
          "and leaves data1's alone")


def case_fresh(tmp):
    print("6. a first-ever launch straight into Portals saves to data1")
    u = os.path.join(tmp, "c6")
    os.makedirs(u)
    rc, log = run(u, ["-portals", "+bind", "j", "centerview", "+quit"])
    d1 = f"{u}/data1/config.cfg"
    check(os.path.isfile(d1) and 'bind "j" "centerview"' in read(d1),
          "data1/config.cfg is created with the bind")
    check(not os.path.exists(f"{u}/portals/config.cfg"), "no portals/config.cfg is created")


def case_mod_autoexec_cvars(tmp):
    print("8. a mod's autoexec does not override saved archived settings")
    u = os.path.join(tmp, "c8")
    base = os.path.join(tmp, "base8")
    os.makedirs(base)
    for d in ("data1", "portals"):
        os.symlink(os.path.join(BASEDIR, d), os.path.join(base, d))
    mod = "cfgshareexecmod"
    # A real mod's shipped autoexec.cfg lives in the mod directory under
    # basedir, not the player's userdir, so it is not the player's script.
    write(f"{base}/{mod}/autoexec.cfg",
          'gl_texturemode "GL_NEAREST_MIPMAP_LINEAR"\ngl_glows "1"\n', OLD)
    write(f"{u}/{mod}/config.cfg",
          'gl_texturemode "GL_LINEAR_MIPMAP_LINEAR"\ngl_glows "0"\n', OLD)
    rc, log = run(u, ["-game", mod, "+quit"], base)
    cfg = read(f"{u}/{mod}/config.cfg")
    check('gl_texturemode "GL_LINEAR_MIPMAP_LINEAR"' in cfg,
          f"the saved texture mode survives the mod autoexec (rc={rc})")
    check('gl_glows "0"' in cfg, "the saved glow setting survives the mod autoexec")


def case_mod_on_portals(tmp):
    print("7. a mod on top of Portals with no config.cfg gets data1's, not portals'")
    u = os.path.join(tmp, "c7")
    write(f"{u}/data1/config.cfg", 'unbindall\nbind k "echo DATA1"\n', OLD)
    write(f"{u}/portals/config.cfg", 'unbindall\nbind k "echo STALE"\n', NOW)
    mod = "cfgsharepopmod"
    os.makedirs(f"{u}/{mod}")
    rc, log = run(u, ["-game", mod, "-portals", "+bind", "j", "sizeup", "+bind", "k", "+quit"])
    check("portals/pak3.pak" in log, "portals is on the mod's searchpath")
    check(bound(log, "k") == ["echo DATA1"],
          f"the mod starts from data1's binds (got {bound(log, 'k')})")
    cfg = f"{u}/{mod}/config.cfg"
    check(os.path.isfile(cfg) and 'bind "j" "sizeup"' in read(cfg),
          "and then keeps its own config.cfg")
    check('"j" "sizeup"' not in read(f"{u}/data1/config.cfg"), "leaving data1's alone")


def main():
    if not os.access(ENGINE, os.X_OK):
        print(f"error: no engine at {ENGINE}; nix build .#default -o result", file=sys.stderr)
        return 2
    need = ["data1/pak0.pak", "data1/pak1.pak", "portals/pak3.pak"]
    missing = [n for n in need if not os.path.isfile(os.path.join(BASEDIR, n))]
    if missing:
        print(f"SKIP: {BASEDIR} lacks {', '.join(missing)} (retail data with the "
              "mission pack is required; set BASEDIR)")
        return 0

    tmp = tempfile.mkdtemp(prefix="cfgshare-")
    try:
        for case in (case_startup, case_runtime, case_write, case_newer_portals, case_unchanged,
                     case_fresh, case_mod_autoexec_cvars, case_mod_on_portals):
            case(tmp)
    finally:
        if failures:
            print(f"(userdirs kept for inspection: {tmp})")
        else:
            shutil.rmtree(tmp, ignore_errors=True)

    print("PASS" if not failures else f"FAIL: {failures} check(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

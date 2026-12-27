#!/usr/bin/env python3
"""jsh2colour gives the Hexen II fire lights their orange colour, and prints
its own name in the usage line (sezero/uhexen2#80, by James Le Cuirot).

The standalone jsh2colour entity reader colours a light orange
(255 128 64) by its classname: every light_flame* and light_torch*, plus
light_gem, light_candle and light_lantern.  Any other light starts uncoloured
and gets its colour from the textures near it.  Before #80, the Portals
candles (332 in tibet1-9) and the lanterns (20, in keep2, keep4, tibet2 and
HexenWorld's hwdm2) were lit by texture colour only, although the gamecode
spawns them as flames (gamecode/hc/portals/torch.hc, gamecode/hc/hw/torch.hc).

light_globe stays out on purpose: no retail map has one, and its editor
definition is commented out in the gamecode (QUAK-ED).

The test compiles the production Rust classifier and runs the installed
utility with three different executable names:

  - each classname below must come out orange or uncoloured as listed, in any
    letter case;
  - each fixed name in the orange list must be a light the gamecode spawns;
  - the usage line must begin "Usage: <argv[0]> [" for any argv[0], with the
    second line's options under the first line's.

  test_jsh2colour_orange.py JSH2COLOUR
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLASSIFIER = ROOT / "utils/rust/src/bin/jsh2colour/orange.rs"
GAMECODE = ROOT / "gamecode/hc"

ORANGE = (255, 128, 64)
# classname -> should it be orange?
CASES = {
    "light_candle": True,
    "light_lantern": True,
    "LIGHT_Candle": True,
    "Light_Lantern": True,
    "light_gem": True,
    "light_flame_large_yellow": True,
    "light_flame_small_yellow": True,
    "light_torch_castle": True,
    "light_torch_walltorch": True,
    "light": False,
    "light_globe": False,
    "light_burner": False,
    "light_candles": False,
    "light_lanterns": False,
    "light_cand": False,
}
FIXED = ("light_candle", "light_lantern", "light_gem")


def spawned_lights():
    names = set()
    for hc in GAMECODE.rglob("*.hc"):
        text = hc.read_text(errors="replace")
        names.update(re.findall(r"^\s*void\s*(?:\(\s*\)\s*)?(light_\w+)\s*(?:\(|=)", text, re.M))
    return names


def check_classify(tmp):
    errors = []
    for name in set(FIXED) - spawned_lights():
        errors.append(f"orange list names {name}, which no gamecode spawns")
    source = Path(tmp) / "classifier.rs"
    exe = source.with_suffix("")
    source.write_text('include!(r#"%s"#);\n' % CLASSIFIER + r'''
fn main() {
    for name in std::env::args().skip(1) {
        let [r, g, b] = fire_colour(name.as_bytes()).unwrap_or_default();
        println!("{r} {g} {b}");
    }
}
''')
    subprocess.run(["rustc", "--edition=2021", source, "-o", exe], check=True)
    out = subprocess.run([exe, *CASES], capture_output=True, text=True, check=True).stdout
    for name, line in zip(CASES, out.splitlines(), strict=True):
        rgb = tuple(map(int, line.split()))
        want = ORANGE if CASES[name] else (0, 0, 0)
        if rgb != want:
            errors.append(f"{name} comes out {rgb}, want {want}")
    print(f"classname rule: {len(CASES)} classnames run")
    return errors


def check_usage(exe):
    errors = []
    for argv0 in ("jsh2colour", "./jsh2colour", "/nix/store/x-utils/bin/jsh2colour"):
        out = subprocess.run([argv0], executable=str(exe), capture_output=True, text=True, check=True).stdout
        lines = out[out.find("Usage:"):].splitlines()
        if len(lines) != 2:
            errors.append("usage for %r is %d lines, want 2: %r" % (argv0, len(lines), out))
            continue
        head = "Usage: %s [" % argv0
        if not lines[0].startswith(head):
            errors.append("usage line for argv[0] %r reads %r" % (argv0, lines[0]))
            continue
        if "\t" in lines[1] or lines[1].index("[") != len(head) - 1:
            errors.append("second usage line for %r not under the first line's options: %r"
                          % (argv0, lines[1]))
    print("usage line: 3 argv[0] values run")
    return errors


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("jsh2colour", type=Path)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        errors = check_classify(tmp) + check_usage(args.jsh2colour)
    if errors:
        for e in errors:
            print("FAIL: " + e)
        sys.exit(1)
    print("PASS: light_candle and light_lantern are orange; usage names argv[0]")


if __name__ == "__main__":
    main()

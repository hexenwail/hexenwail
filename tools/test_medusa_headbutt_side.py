#!/usr/bin/env python3
"""The medusa's side headbutt must be traced toward the side she lunges at.

MedusaSelectDir (gamecode/hc/{h2,portals}/medusa.hc) picks a lunge by which side
the enemy is on (dot of v_right and the enemy direction), and stores a yaw
offset in angle_ofs_y.  MedusaAttacks then traces the hit along
makevectors(self.angles + self.angle_ofs).  Raven gave the left lunge the right
lunge's offset (-90), so an enemy on her left was never hit and a wall on her
right made her flinch.  This gate reads each branch's offset and checks, with
Quake's angle convention, that the traced direction points at the enemy that
chose the branch.

The hw and siege copies keep Raven's behaviour on purpose: multiplayer
gamecode must match existing HexenWorld servers.
"""
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FILES = ["gamecode/hc/h2/medusa.hc", "gamecode/hc/portals/medusa.hc"]


def forward(yaw_deg):
    y = math.radians(yaw_deg)
    return (math.cos(y), math.sin(y))


def right(yaw_deg):
    # makevectors: v_right is v_forward turned 90 degrees clockwise from above
    y = math.radians(yaw_deg)
    return (math.sin(y), -math.cos(y))


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1]


def branch_offset(body, cond):
    m = re.search(r"if\s*\(\s*dot\s*" + re.escape(cond) + r"\s*\)\s*\{(.*?)\}", body, re.S)
    if not m:
        return None
    o = re.search(r"self\.angle_ofs_y\s*=\s*(-?\d+)\s*;", m.group(1))
    return int(o.group(1)) if o else None


def main():
    errors = []
    for rel in FILES:
        src = (ROOT / rel).read_text(errors="replace")
        start = src.find("void MedusaSelectDir (float action)")
        if start < 0:
            errors.append(f"{rel}: MedusaSelectDir not found")
            continue
        body = src[start:src.find("\n}\n", start)]
        for cond, side in ((">0.3", "right"), ("<-0.3", "left")):
            ofs = branch_offset(body, cond)
            if ofs is None:
                errors.append(f"{rel}: no angle_ofs_y in the dot{cond} ({side}) branch")
                continue
            for yaw in range(0, 360, 15):
                # an enemy squarely on that side of her
                enemy = right(yaw) if side == "right" else tuple(-c for c in right(yaw))
                d = dot(right(yaw), enemy)
                assert (d > 0.3) if side == "right" else (d < -0.3)
                aim = dot(forward(yaw + ofs), enemy)
                if aim < 0.99:
                    errors.append(f"{rel}: the {side} headbutt (angle_ofs_y {ofs}) traces "
                                  f"away from an enemy on her {side} (facing {yaw}: aim {aim:.2f})")
                    break
    if errors:
        for e in errors:
            print("FAIL:", e)
        sys.exit(1)
    print("PASS medusa's left and right headbutts trace toward the enemy that chose them (h2, portals)")


if __name__ == "__main__":
    main()

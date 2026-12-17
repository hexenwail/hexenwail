#!/usr/bin/env python3
"""Read a reference asset from a game directory's PK3 or PAK archives."""
from pathlib import Path
import struct
import sys
import zipfile


def _pak_entry(pak, want):
    with pak.open("rb") as f:
        head = f.read(12)
        if len(head) != 12 or head[:4] != b"PACK":
            return None
        dirofs, dirlen = struct.unpack("<II", head[4:])
        f.seek(dirofs)
        for _ in range(dirlen // 64):
            entry = f.read(64)
            if len(entry) != 64:
                break
            name, pos, size = struct.unpack("<56sII", entry)
            if name.split(b"\0", 1)[0].decode("latin-1").lower() == want:
                f.seek(pos)
                data = f.read(size)
                if len(data) != size:
                    raise SystemExit(f"short read of {want} in {pak}")
                return data
    return None


def archive_member(game, want):
    """Search last PK3 first, then numbered PAKs, without unpacking a whole game."""
    game = Path(game)
    want = want.lower()
    pk3s = (p for p in game.iterdir() if p.suffix.lower() == ".pk3" and p.is_file())
    for path in sorted(pk3s, key=lambda p: p.name.lower(), reverse=True):
        try:
            with zipfile.ZipFile(path) as zf:
                for entry in reversed(zf.infolist()):
                    if entry.filename.lower() == want:
                        return zf.read(entry)
        except zipfile.BadZipFile as exc:
            print(f"{path}: {exc}", file=sys.stderr)
    for pak in sorted(game.glob("pak[0-9].pak"), reverse=True):
        data = _pak_entry(pak, want)
        if data is not None:
            return data
    return None


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit("usage: gamefile.py GAMEDIR MEMBER OUTFILE")
    _, game, member, out = sys.argv
    data = archive_member(game, member)
    if data is None:
        raise SystemExit(f"{member} not found in archives under {game}")
    Path(out).write_bytes(data)

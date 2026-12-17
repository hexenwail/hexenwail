#!/usr/bin/env python3
"""Import a jsHexen2 1.21.01 save directory into a new Hexenwail slot."""

import argparse
from contextlib import ExitStack
from pathlib import Path
import re

from qcdis import DEF_SAVEGLOBAL, Progs, ProgsError


# jsHexen2's MAX_EDICTS includes world (never serialized); LoadGamestate
# reads each brace block into 32 KiB. Allow room for CRLFs and the prefix.
MAX_EDICTS = 600
MAX_MAP_BYTES = (MAX_EDICTS + 1) * 65536
NAME = re.compile(r'[a-zA-Z0-9_][a-zA-Z0-9_-]{0,53}')  # maps/<name>.bsp in MAX_QPATH
NUMBER = re.compile(r'-?[0-9]+(?:\.[0-9]+)?')


def read_text(path, limit):
    if path.is_symlink() or not path.is_file() or path.stat().st_size > limit:
        raise ValueError(f'{path}: expected a regular file of at most {limit} bytes')
    # Preserve the original 8-bit strings, including embedded newlines in QC
    # strings. Don't use splitlines(): several of its separators are glyphs.
    data = path.read_bytes().replace(b'\r\n', b'\n')
    if not data.endswith(b'\n') or re.search(rb'[\0\r\x1a]', data):
        raise ValueError(f'{path}: truncated or binary save')
    return data.decode('latin-1')


def integer(text, low, high):
    if re.fullmatch(r'-?(?:0|[1-9][0-9]{0,9})', text):
        value = int(text)
        if low <= value <= high:
            return value
    raise ValueError(f'expected integer in {low}..{high}, got {text[:50]!r}')


def number(text):
    if len(text) <= 48 and NUMBER.fullmatch(text):
        value = float(text)
        if abs(value) <= 3.4028234663852886e38:
            return value
    raise ValueError(f'invalid saved float {text[:50]!r}')


def header(lines, skill, name, time):
    if lines[0] != '5' or not re.fullmatch(r'[^\x00-\x20]{1,39}', lines[1]):
        raise ValueError('expected version 5 and a save comment')
    if not NAME.fullmatch(name) or name.lower() == 'clients':
        raise ValueError(f'invalid map name {name[:60]!r}')
    if number(skill) not in range(5) or number(time) < 0:
        raise ValueError('invalid skill or play time')


def read_info(path):
    lines = read_text(path, 4096)[:-1].split('\n')
    if len(lines) != 29:
        raise ValueError('expected jsHexen2 info.dat (29 lines)')
    header(lines, *lines[18:21])
    for value in lines[2:18]:  # 16 spawn parameters
        number(value)
    integer(lines[21], 1, 16)
    for value in lines[22:26]:  # deathmatch, coop, teamplay, randomclass
        if not 0 <= number(value) <= 2147483647:
            raise ValueError('invalid game mode')
    if number(lines[26]) not in range(6):
        raise ValueError('invalid player class')
    # jsHexen2 printed the mission objective masks as signed ints.
    for i in (27, 28):
        lines[i] = str(integer(lines[i], -2147483648, 4294967295) & 0xffffffff)
    return lines


# SV_SaveEffects, not the network protocol. Most effects save just an
# origin. Snow, bone projectiles and chunks don't end with a newline: the
# next Effect: or the globals marker can be on that same line.
EFFECT_FORMATS = {
    1: 'f' * 12 + 'ssf',   # rain (short color/count)
    2: 'f' * 9 + 'sb',     # fountain
    3: 'ffff',             # quake
    40: 'f' * 12, 41: 'f' * 12,
    43: 'ffffffbfffb',     # snow
    44: 'fffbf',           # gravity well
    55: 'fffbfffb',        # chunks
}
for smoke in (4, 20, 21, 22, 23, 26, 27, 35, 37, 42, 46, 59, 60, 62):
    EFFECT_FORMATS[smoke] = 'f' * 8  # includes the mission-pack frame

EFFECT = re.compile(r'Effect: ([0-9]+) ([0-9]+) ([-.0-9]+): ')
ARG = re.compile(r'([-.0-9]{1,64})[ \n]+')
# Legacy %f%d%f joined z, color and lifetime without separators. The only
# 1.21.01 producer (buddha.hc) uses palette 208..223; don't guess a split
# for other gamecode. Both floats were printed with six decimal places.
WELL = re.compile(r'(-?[0-9]+\.[0-9]{6})(20[89]|21[0-9]|22[0-3])((?:0|[1-9][0-9]*)\.[0-9]{6})')


def effects(text, count):
    pos = 0
    previous = -1
    output = [f'Effects: {count}\n']
    for _ in range(count):
        match = EFFECT.match(text, pos)
        if not match:
            raise ValueError('missing effect record')
        index, kind, expires = match.groups()
        previous = integer(index, previous + 1, 255)
        kind = integer(kind, 1, 62)
        number(expires)
        fmt = EFFECT_FORMATS.get(kind, 'fff')
        pos = match.end()
        args = []
        while len(args) < len(fmt):
            match = ARG.match(text, pos)
            if not match:
                raise ValueError(f'incomplete effect {index}')
            token = match[1]
            pos = match.end()
            if kind == 44 and len(args) == 2 and token.count('.') == 2:
                well = WELL.fullmatch(token)
                if not well:
                    raise ValueError('cannot separate gravity well color and lifetime')
                args.extend(well.groups())
            else:
                args.append(token)
        for code, token in zip(fmt, args):
            if code == 'f':
                number(token)
            else:
                integer(token, 0, 255 if code == 'b' else 32767)
        output.append(f"Effect: {index} {kind} {expires}: {' '.join(args)}\n")
    if not text.startswith('-1\n', pos):
        raise ValueError('expected globals immediately after effects (no inventory pages)')
    return ''.join(output), pos


BLOCK = re.compile(r'(-1|[0-9]{1,3})\n\{\n')
PAIR = re.compile(r'"([A-Za-z_][A-Za-z_0-9]{0,62})" "([^"}]{0,511})"\n')


class Gamecode:
    """Resolve save names against the actual destination image, not offsets."""

    def __init__(self, path):
        progs = Progs(path)
        # ED_FindGlobal and ED_FindField use the first match. Do not let a
        # later declaration make a non-save global appear writable.
        self.globals = {}
        for t, _, name in progs.globaldefs:
            self.globals.setdefault(progs.string(name), t)
        self.fields = {}
        for t, _, name in progs.fielddefs:
            self.fields.setdefault(progs.string(name), t)
        self.functions = progs.funcbyname

    def validate(self, key, value, is_global):
        if is_global:
            kind = self.globals.get(key, 0)
            kind = kind & ~DEF_SAVEGLOBAL if kind & DEF_SAVEGLOBAL else None
        else:
            kind = self.fields.get(key)
            # ED_ParseEdict ignores or remaps these instead of setting a field.
            if key.startswith('_') or key in ('angle', 'light') or key.lower() in ('cd', 'midi'):
                kind = None
        if kind is None or (is_global and kind not in (1, 2, 4)):
            what = 'saved global' if is_global else 'field'
            raise ValueError(f'target gamecode has no compatible {what} {key!r}')
        if kind == 1:  # string
            if value.endswith('\\'):
                raise ValueError(f'unterminated escape in {key}')
        elif kind == 2:
            number(value)
        elif kind == 3:
            parts = value.split(' ')
            if len(parts) != 3 or len(value) >= 128:
                raise ValueError(f'invalid vector in {key}')
            for part in parts:
                number(part)
        elif kind == 4:
            integer(value, 0, MAX_EDICTS - 1)
        elif kind == 5 and self.fields.get(value):
            return
        elif kind == 6 and self.functions.get(value):
            return
        else:
            raise ValueError(f'unsupported {key} or missing field/function {value!r}')

    def edicts(self, text, pos, name, clients):
        previous = None
        selected = -1
        while pos < len(text):
            block = BLOCK.match(text, pos)
            if not block:
                raise ValueError('expected numbered brace block')
            # The writer skips FL_ARCHIVE_OVERRIDE entities, but always
            # writes the client slots, even free ones, in numerical order.
            if previous is None:
                ent = integer(block[1], -1, -1)
            elif previous < clients:
                slot = max(previous, 0) + 1
                ent = integer(block[1], slot, slot)
            else:
                ent = integer(block[1], previous + 1, MAX_EDICTS - 1)
            start = block.end() - 2
            pos = block.end()
            fields = {}
            while not text.startswith('}\n', pos):
                pair = PAIR.match(text, pos)
                if not pair:
                    raise ValueError(f'truncated or malformed block {ent}')
                key, value = pair.groups()
                if key in fields:
                    raise ValueError(f'duplicate key {key!r} in block {ent}')
                self.validate(key, value, ent == -1)
                fields[key] = value
                pos = pair.end()
            if pos + 1 - start >= 32767:
                raise ValueError(f'block {ent} too large for native loader')
            pos += 2
            if ent == -1:
                if fields.get('mapname') != name or 'time' not in fields:
                    raise ValueError('missing or mismatched map globals')
            elif ent == 1:
                if fields.get('classname') != 'player' or number(fields.get('playerclass', '0')) not in range(1, 6):
                    raise ValueError('missing player state')
                # clc_inv_select stores the standard artifact number + 1.
                inventory = number(fields.get('inventory', '0'))
                if inventory not in range(16):
                    raise ValueError('invalid selected artifact')
                selected = int(inventory) - 1
            previous = ent
        if previous is None or previous < clients:
            raise ValueError('missing client blocks')
        return selected


def convert_map(path, info, game):
    lines = read_text(path, MAX_MAP_BYTES).split('\n', 70)
    if len(lines) != 71:
        raise ValueError('truncated map header')
    header(lines, *lines[2:5])
    name = lines[3]
    if path.stem.lower() != name.lower():
        raise ValueError('map name does not match filename')
    if name.lower() == info[19].lower():
        if name != info[19] or number(lines[4]) != number(info[20]):
            raise ValueError('active map name or time does not match info.dat')
    if not all(re.fullmatch(r'[0-9a-z]{1,63}', style) for style in lines[5:69]):
        raise ValueError('invalid light style')
    count = re.fullmatch(r'Effects: ([0-9]+)', lines[69])
    if not count:
        raise ValueError('expected Effects: after 64 light styles')
    text = lines[70]
    records, pos = effects(text, integer(count[1], 0, 256))
    selected = game.edicts(text, pos, name, int(info[21]))
    # jsHexen2 stores ordinary artifact counts in player fields, not in
    # protocol 21's extended inventory. Preserve all QC strings verbatim.
    prefix = '\n'.join(lines[:69]) + '\n' + 'm\n' * 192 + records + 'Pages: 0\n'
    return name, selected, prefix + text[pos:]


def import_slot(source, target, progs):
    if source.is_symlink() or not source.is_dir():
        raise ValueError('source must be a save directory, not a link')
    source = source.resolve()
    parent = target.parent.resolve(strict=True)
    if not NAME.fullmatch(target.name) or source == parent or source in parent.parents:
        raise ValueError('choose a new slot name outside the source directory')
    target = parent / target.name
    files = {}
    for path in source.iterdir():
        name = path.name.lower()
        if name != 'info.dat' and not name.endswith('.gip'):
            continue
        if name in files or name == 'clients.gip':
            raise ValueError(f'duplicate or temporary save file: {path.name}')
        files[name] = path
    if 'info.dat' not in files:
        raise ValueError('missing info.dat')
    info = read_info(files.pop('info.dat'))
    if info[19].lower() + '.gip' not in files:
        raise ValueError('missing active map')
    game = Gamecode(progs)
    # mkdir reserves the destination exclusively (even an empty existing
    # slot must survive). Publish info.dat last. Roll back only our files.
    with ExitStack() as rollback:
        target.mkdir(mode=0o700)
        rollback.callback(target.rmdir)

        def write(name, text):
            path = target / name
            with path.open('xb') as output:
                rollback.callback(path.unlink)
                output.write(text.encode('latin-1'))

        for path in files.values():
            try:
                name, selected, data = convert_map(path, info, game)
            except ValueError as error:
                raise ValueError(f'{path.name}: {error}') from error
            if name == info[19]:
                info.append(str(selected))
            write(name + '.gip', data)
        write('info.dat', '\n'.join(info) + '\n')
        rollback.pop_all()
    return len(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--progs', type=Path, required=True,
                        help='trusted progs.dat Hexenwail will use for this hub')
    parser.add_argument('source', type=Path, help='original directory containing info.dat')
    parser.add_argument('target', type=Path, help='new slot inside the Hexenwail user gamedir')
    args = parser.parse_args()
    try:
        maps = import_slot(args.source, args.target, args.progs)
    except (OSError, ValueError, ProgsError) as error:
        parser.exit(1, f'Import failed: {error}\n')
    print(f'Imported {maps} map(s) into {args.target}. Use: load {args.target.name}')


if __name__ == '__main__':
    main()

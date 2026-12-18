# SPDX-License-Identifier: GPL-2.0-or-later
"""Read a Quake PAK: its file table, and a map's entity lump.

Only what the crossover trace needs.  The PAK is the user's own game data;
nothing here is ever run in CI against a real one.
"""
import re
import struct


def pak_files(path):
    """{name: bytes} for every file in a PACK archive."""
    with open(path, 'rb') as f:
        data = f.read()
    if data[:4] != b'PACK':
        raise ValueError('%s is not a PAK file' % path)
    off, length = struct.unpack('<ii', data[4:12])
    files = {}
    for i in range(length // 64):
        name, pos, size = struct.unpack('<56sii', data[off + i * 64:off + i * 64 + 64])
        files[name.split(b'\0')[0].decode('latin-1')] = data[pos:pos + size]
    return files


def parse_entities(text):
    """Entity lump text -> list of {key: value}, in map order."""
    ents = []
    for body in re.findall(r'\{([^{}]*)\}', text):
        ents.append(dict(re.findall(r'"([^"]*)"\s+"([^"]*)"', body)))
    return ents


def unparse_entities(ents):
    out = []
    for e in ents:
        out.append('{\n' + ''.join('"%s" "%s"\n' % kv for kv in e.items()) + '}\n')
    return ''.join(out)


def map_entities(files, mapname):
    bsp = files['maps/%s.bsp' % mapname]
    off, size = struct.unpack('<ii', bsp[4:12])	# lump 0: entities
    return parse_entities(bsp[off:off + size].rstrip(b'\0').decode('latin-1'))


def maps(files):
    """The playable maps: the PAK's .bsp files with a player start.  The
    rest (b_batt0 and friends) are item models."""
    out = []
    for n in sorted(files):
        if n.startswith('maps/') and n.endswith('.bsp'):
            name = n[5:-4]
            if any(e.get('classname') == 'info_player_start' for e in map_entities(files, name)):
                out.append(name)
    return out

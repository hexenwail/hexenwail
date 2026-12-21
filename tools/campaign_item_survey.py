#!/usr/bin/env python3
"""Inventory BSP placements for the reverse crossover design (#1264).

Run on retail data1/pak0.pak data1/pak1.pak, in that order. Excludes the
five retail ravdm maps. Counts map records, before skill/class/spawn filters;
not a playthrough or a count of pickups actually awarded. Spawner rows count
configured entities, not the number of items the gamecode will generate.
"""
import argparse
from collections import Counter
import csv
import struct
import sys

from crouch_survey import collect_maps, parse_entities


def inventory(entities):
    rows = Counter()
    for ent in entities:
        name = ent.get('classname', '')
        if name == 'item_spawner':
            for field, value in ent.items():
                if field.startswith('cnt_'):
                    rows['spawner', name, f'{field}={value}'] += 1
        elif name == 'puzzle_static_piece':
            rows['display', name, ent.get('puzzle_id', '')] += 1
        elif name.lower().startswith(('art_', 'ring_', 'wp_weapon', 'item_', 'puzzle_')):
            rows['placement', name, ent.get('puzzle_id', '')] += 1
        elif ent.get('puzzle_id'):
            rows['puzzle_id', name, ent['puzzle_id']] += 1
        for field, value in ent.items():
            if field.startswith('puzzle_piece_') and value:
                rows['requirement', name, f'{field}={value}'] += 1
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs', nargs='+', help='PAKs in mount order or loose BSPs')
    maps = collect_maps(parser.parse_args().inputs)
    writer = csv.writer(sys.stdout, delimiter='\t', lineterminator='\n')
    writer.writerow(('map', 'kind', 'classname', 'detail', 'records'))
    for name, (_, bsp) in sorted(maps.items()):
        if name in ('ravdm1', 'ravdm2', 'ravdm3', 'ravdm4', 'ravdm5'):
            continue
        offset, size = struct.unpack_from('<ii', bsp, 4)  # entities: lump zero
        entities = parse_entities(bsp[offset:offset + size].decode('latin-1'))
        for key, count in sorted(inventory(entities).items()):
            writer.writerow((name, *key, count))


if __name__ == '__main__':
    main()

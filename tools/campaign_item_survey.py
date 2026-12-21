#!/usr/bin/env python3
"""Inventory BSP placements for the reverse crossover design (#1264).

Run on retail data1/pak0.pak data1/pak1.pak, in that order. Excludes the
five retail ravdm maps. Counts map records before spawn filters by default;
not a playthrough or a count of pickups actually awarded. Spawner rows count
configured entities, not items awarded; targetname identifies the map-local
spawner that must be activated to drop its contents.
Mana placements show the resulting Quake ammo box and its size.
Puzzle pickup rows distinguish pieces available at spawn from pieces hidden
until used, with the latter's map-local targetname when supplied.
Requirement rows for doors and triggers include their authored check: require
all listed pieces or require at least one missing, then keep or consume pieces
on success. These flags do not prove that a gate is reachable or activated.
"""
import argparse
from collections import Counter
import csv
import math
from pathlib import Path
import re
import struct
import sys

from crouch_survey import BSPVERSION, collect_maps, parse_entities


# HexenC doors.hc DOOR_REMOVE_PP/DOOR_NO_PP and triggers.hc
# SPAWNFLAG_REMOVE_PP/SPAWNFLAG_NO_PP occupy different low bits.
GATE_BITS = {'func_door': (64, 128), 'func_door_rotating': (64, 128),
             'trigger_once': (16, 32), 'trigger_multiple': (16, 32)}

# Read the same checkout's routing table rather than maintaining a second
# list of which artifacts are removed and which weapons replace the pieces.
def pickup_routes(header=None):
    if header is None:
        header = Path(__file__).resolve().parents[1] / 'engine/h2shared/qplayer_route.h'
    text = re.sub(r'/\*.*?\*/|//[^\n]*', ' ', header.read_text(), flags=re.S)
    table = re.search(r'\bqp_pickups\s*\[\s*\]\s*=\s*\{(.*?)\}\s*;', text, re.S)
    if not table:
        raise ValueError(f'{header}: missing qp_pickups table')
    body = table[1].strip()
    entry = re.compile(r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*(\w+)\s*\}\s*(?:,\s*|$)')
    routes = {}
    pos = 0
    while pos < len(body):
        row = entry.match(body, pos)
        if not row:
            raise ValueError(f'{header}: unrecognized pickup route: {body[pos:pos + 80]}')
        pos = row.end()
        source, target, flags = row.groups()
        routes.setdefault(source, (target, flags))  # QP_PickupIndex returns the first match.
    return routes


AMMO = {'item_shells': 'shells', 'item_spikes': 'nails', 'item_rockets': 'rockets', 'item_cells': 'cells'}


def numeric_field(ent, field):
    value = ent.get(field) or 0
    try:
        number = float(value)
    except ValueError:
        number = math.nan
    if not math.isfinite(number):
        raise ValueError(f'invalid {field} {value!r} on {ent.get("classname", "unnamed entity")}')
    return number


def spawnflags(ent):
    return int(numeric_field(ent, 'spawnflags'))


PUZZLE_SLOTS = ('puzzle_piece_1', 'puzzle_piece_2', 'puzzle_piece_3', 'puzzle_piece_4')

# Payload fields copied by DropBackpack in gamecode/hc/h2/items.hc.
SPAWNER_CONTENTS = frozenset({
    'cnt_torch', 'cnt_h_boost', 'cnt_sh_boost', 'cnt_mana_boost', 'cnt_teleport',
    'cnt_tome', 'cnt_summon', 'cnt_invisibility', 'cnt_glyph', 'cnt_haste',
    'cnt_blast', 'cnt_polymorph', 'cnt_flight', 'cnt_cubeofforce', 'cnt_invincibility',
    'bluemana', 'greenmana', 'spawn_health',
})


def entity_location(ent):
    return ''.join(f' {key}={ent[key]}' for key in ('origin', 'model') if ent.get(key))


def inventory(entities, routes, excluded_flag=0, puzzle=None):
    rows = Counter()
    # A hidden pickup's incoming target links are map-local. Only collect
    # them for a puzzle lookup, not for the ordinary placement census.
    if puzzle is not None:
        targets = {ent['targetname'] for ent in entities
                   if ent.get('classname') == 'puzzle_piece' and ent.get('puzzle_id') == puzzle
                   and ent.get('targetname') and spawnflags(ent) & 1
                   and not (spawnflags(ent) & excluded_flag)}
        gate_targets = {ent['target'] for ent in entities
                        if ent.get('target') and any(ent.get(slot) == puzzle for slot in PUZZLE_SLOTS)
                        and not (spawnflags(ent) & excluded_flag)}
    for ent in entities:
        if excluded_flag and spawnflags(ent) & excluded_flag:
            continue
        if puzzle is not None and ent.get('targetname') in gate_targets:
            detail = 'targetname=' + ent['targetname'] + entity_location(ent)
            rows['gate_destination', ent.get('classname', ''), detail] += 1
        if puzzle is not None and ent.get('target'):
            # SUB_UseTargets can switch to nexttarget after firing target.
            for field in ('target', 'nexttarget'):
                target = ent.get(field)
                if target not in targets or (field == 'nexttarget' and target == ent['target']):
                    continue
                detail = f'{field}={target}' + entity_location(ent)
                rows['target_link', ent.get('classname', ''), detail] += 1
        if puzzle is not None and ent.get('puzzle_id') != puzzle and not any(
                ent.get(slot) == puzzle for slot in PUZZLE_SLOTS):
            continue
        name = ent.get('classname', '')
        if name == 'item_spawner':
            for field, value in ent.items():
                if field in SPAWNER_CONTENTS:
                    amount = numeric_field(ent, field)
                    if amount <= 0:
                        continue
                    detail = f'{field}={value}'
                    if field.startswith('cnt_') and amount > 3:
                        detail += ' backpack_cap=3'
                elif field in ('armor_amulet', 'armor_bracer', 'armor_breastplate', 'armor_helmet'):
                    if numeric_field(ent, field) != 20:
                        continue
                    detail = f'{field}={value}'
                else:
                    continue
                if ent.get('targetname'):
                    detail += ' targetname=' + ent['targetname']
                rows['spawner', name, detail] += 1
        elif name == 'puzzle_piece':
            detail = ent.get('puzzle_id', '')
            if spawnflags(ent) & 1:  # puzzle_piece: SPAWN
                detail += ' triggered'
                if ent.get('targetname'):
                    detail += ' targetname=' + ent['targetname']
            else:
                detail += ' at-spawn'
            if puzzle is not None and ent.get('origin'):
                detail += ' origin=' + ent['origin']
            if ent.get('netname'):
                detail += ' name=' + ent['netname']
            rows['placement', name, detail] += 1
        elif name in routes:
            target, flags = routes[name]
            if flags == 'QP_SF_KEEP_BIG':
                size = 'large' if spawnflags(ent) & 2 else 'small'
                detail = f'{size} {AMMO.get(target, target)}'
            elif target == 'SUB_Remove':
                detail = 'removed'
            elif target == 'item_health' and flags == '2':
                detail = 'megahealth'
            elif flags != '0':
                detail = f'{target} spawnflags={flags}'
            else:
                detail = target
            rows['placement', name, detail] += 1
        elif name == 'puzzle_static_piece':
            detail = ent.get('puzzle_id', '')
            if puzzle is not None:
                detail += entity_location(ent)
                if ent.get('targetname'):
                    detail += ' targetname=' + ent['targetname']
            rows['display', name, detail] += 1
        elif name.lower().startswith(('art_', 'ring_', 'wp_weapon', 'item_', 'puzzle_')):
            rows['placement', name, 'Hexen II'] += 1
        elif ent.get('puzzle_id'):
            rows['puzzle_id', name, ent['puzzle_id']] += 1
        for field in PUZZLE_SLOTS:
            value = ent.get(field)
            if value:
                detail = f'{field}={value}'
                if name in GATE_BITS:
                    remove, inverse = GATE_BITS[name]
                    flags = spawnflags(ent)
                    check = 'missing-any' if flags & inverse else 'has-all'
                    action = 'consume' if flags & remove else 'keep'
                    detail += f' {check} {action}'
                if puzzle is not None:
                    detail += entity_location(ent)
                    if ent.get('target'):
                        detail += ' target=' + ent['target']
                rows['requirement', name, detail] += 1
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs', nargs='+', help='PAKs in mount order or loose BSPs')
    parser.add_argument('--map', help='limit the survey to a comma-separated list of campaign map names')
    summary = parser.add_mutually_exclusive_group()
    summary.add_argument('--placement-totals', action='store_true',
                         help='report pickup placement counts by original classname across selected maps; exclude displays, gates and spawners')
    summary.add_argument('--outcome-totals', action='store_true',
                         help='count placements by Quake replacement or removal; keep the original classname for unrouted pickups')
    parser.add_argument('--puzzle', metavar='ID',
                        help='trace this exact puzzle ID: pickups, displays, entities that target hidden pickups, '
                             'gates, other pieces those gates require, and entities the gates target')
    parser.add_argument('--skill', type=int, choices=range(4),
                        help='apply the skill exclusion flags (2 and 3 share a flag)')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--single-player', dest='mode_mask', action='store_const', const=0x20000,
                      help='omit entities excluded from solo play; keep all class placements for the Quake player')
    mode.add_argument('--coop', dest='mode_mask', action='store_const', const=0x10000,
                      help='omit campaign entities excluded from cooperative play')
    mode.add_argument('--deathmatch', dest='mode_mask', action='store_const', const=0x8000,
                      help='apply deathmatch spawn flags to campaign maps; dedicated ravdm maps remain excluded')
    args = parser.parse_args()
    if args.puzzle is not None and not args.puzzle.strip():
        parser.error('--puzzle requires a nonempty puzzle ID')
    only = None if args.map is None else {name.strip().lower() for name in args.map.split(',')}
    deathmatch_maps = {'ravdm1', 'ravdm2', 'ravdm3', 'ravdm4', 'ravdm5'}
    if only and ('' in only or only & deathmatch_maps):
        parser.error('--map requires nonempty campaign map names, not deathmatch maps')
    try:
        maps = collect_maps(args.inputs, only)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    if only and (missing := only.difference(maps)):
        parser.error('map not found: ' + ', '.join(sorted(missing)))
    for name in deathmatch_maps:
        maps.pop(name, None)
    if not maps:
        parser.error('no campaign maps found in: ' + ', '.join(args.inputs))
    try:
        routes = pickup_routes()
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    # server.h: SPAWNFLAG_NOT_EASY, NOT_MEDIUM, NOT_HARD.
    excluded_flag = 0 if args.skill is None else (0x1000, 0x2000, 0x4000, 0x4000)[args.skill]
    excluded_flag |= args.mode_mask or 0
    writer = csv.writer(sys.stdout, delimiter='\t', lineterminator='\n')
    totals = Counter() if args.placement_totals or args.outcome_totals else None
    writer.writerow((('outcome' if args.outcome_totals else 'classname'), 'records') if totals is not None else
                    ('map', 'kind', 'classname', 'detail', 'records'))
    for name, (source, bsp) in sorted(maps.items()):
        header_size = 4 + 15 * 8  # version and fifteen lump descriptors
        if len(bsp) < header_size:
            parser.error(f'{source}: {name}: incomplete BSP header')
        version, offset, size = struct.unpack_from('<iii', bsp)  # entities: lump zero
        if version not in (BSPVERSION, int.from_bytes(b'BSP2', 'little')):
            parser.error(f'{source}: {name}: unsupported BSP version {version}')
        if size < 0 or offset < 0 or (size and offset < header_size) or offset + size > len(bsp):
            parser.error(f'{source}: {name}: invalid BSP entity lump')
        try:
            entities = parse_entities(bsp[offset:offset + size].decode('latin-1'))
            rows = inventory(entities, routes, excluded_flag, args.puzzle)
        except ValueError as exc:
            parser.error(f'{source}: {name}: {exc}')
        if totals is not None:
            for (kind, classname, detail), count in rows.items():
                if kind == 'placement':
                    totals[detail if args.outcome_totals and classname in routes else classname] += count
        else:
            for key, count in sorted(rows.items()):
                writer.writerow((name, *key, count))
    if totals is not None:
        writer.writerows(sorted(totals.items()))


if __name__ == '__main__':
    main()

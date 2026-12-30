#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check tracked production Rust against a Git revision, before cfg expansion (#2097)."""
import argparse
from collections import Counter, defaultdict
from pathlib import Path
import re
import runpy
import subprocess
from types import SimpleNamespace

inventory = SimpleNamespace(**runpy.run_path(str(Path(__file__).with_name('rust-unsafe-inventory.py'))))
REVIEWS = Path('scripts/rust-unsafe-reviews.tsv')


def subsystem(path, role):
    # Match the migration slices in #2097. Grouping is for reporting only:
    # no path, including a new module in a legacy subsystem, inherits a budget.
    if role not in ('engine', 'audio'):
        return role
    name = ''
    if path.is_relative_to('engine/rust/src'):
        name = path.relative_to('engine/rust/src').parts[0].removesuffix('.rs')
    if role == 'audio' or name.startswith(('snd_', 'platform_audio', 'cdaudio')):
        return 'audio #2107'
    if name.startswith(('quakefs', 'quakestore', 'fs_', 'case_cache', 'localization', 'lookup_batch', 'wad')):
        return 'filesystem #2108'
    if name.startswith(('sv_phys', 'sv_move', 'world_', 'pmove', 'movement')):
        return 'physics #2109'
    if name.startswith(('sv_', 'server_', 'player_', 'effect_', 'game_rules', 'edict_')):
        return 'server #2110'
    if name.startswith(('cl_', 'client_', 'render_', 'brush_', 'bspx', 'draw_', 'chase', 'lightmap_', 'reflection', 'texteff')):
        return 'client #2111'
    if name.startswith(('net_', 'msg_', 'sizebuf', 'huffman', 'info_')):
        return 'network #2112'
    if name.startswith(('host_', 'pr_')):
        return 'VM #2113'
    return 'runtime #2114'


def tokens(node, unwrap=False):
    """Keep token boundaries and literals, ignoring comments and layout."""
    if node.type in ('line_comment', 'block_comment'):
        return
    if not node.child_count:
        yield node.text
        return
    children = node.children
    if unwrap and node.type == 'unsafe_block':
        # Ignore only the wrapper. Adding a call, dereference or even changing
        # an argument inside it still changes the unsafe function's contents.
        children = next(c for c in children if c.type == 'block').children[1:-1]
    for child in children:
        yield from tokens(child, unwrap)


def scope(node):
    names = []
    parent = node.parent
    while parent:
        if parent.type in ('function_item', 'mod_item', 'impl_item', 'trait_item', 'macro_definition'):
            name = parent.child_by_field_name('name') or parent.child_by_field_name('type')
            names.append(name.text if name else parent.type)
        parent = parent.parent
    return tuple(names)


def surface(path, role, data, compare):
    counts, regions, wrappers = Counter(), Counter(), Counter()
    root = inventory.source_tree(path, role, data)
    unsafe_functions = {}
    for kind, node, test in inventory.unsafe_items(root):
        if test:
            continue
        counts[kind] += 1
        if not compare:
            continue
        # Syntax counts alone miss operations inside existing blocks and
        # implicit operations inside unsafe functions. Compare their bodies
        # conservatively, not line numbers or a fungible subsystem total.
        if kind == 'unsafe_block':
            parent = node.parent
            while parent and parent.type != 'function_item':
                parent = parent.parent
            if parent and parent.id in unsafe_functions:
                wrappers[unsafe_functions[parent.id], tuple(tokens(node, unwrap=True))] += 1
                continue
        region = kind, scope(node), tuple(tokens(node, unwrap=kind == 'unsafe_fn'))
        regions[region] += 1
        if kind == 'unsafe_fn':
            unsafe_functions[node.id] = region
    return counts, regions, wrappers


def reviews(text):
    result = {}
    for n, line in enumerate(text.splitlines(), 1):
        if not line or line.startswith('#'):
            continue
        module, _, reason = line.partition('\t')
        path = Path(module)
        if path in result or not re.fullmatch(r'#[1-9][0-9]*: \S[^\t]*', reason):
            raise ValueError(f'{REVIEWS}:{n}: expected one module<TAB>#issue: invariant per path')
        result[path] = ' '.join(reason.split())
    return result


def git(*args):
    return subprocess.check_output(['git', *args])


def paths(*args):
    return {Path(p) for p in git(*args).decode().split('\0') if p}


def check(base):
    base = git('rev-parse', '--verify', '--end-of-options', base + '^{commit}').decode().strip()
    original = paths('ls-tree', '-r', '-z', '--name-only', base, '--', 'engine/rust', 'utils/rust', REVIEWS)
    previous = reviews(git('show', f'{base}:{REVIEWS}').decode()) if REVIEWS in original else {}
    current = reviews(REVIEWS.read_text())
    changed = paths('diff', '--name-only', '-z', '--no-renames', base, '--', '*.rs')
    tracked = paths('ls-files', '-z', '--', '*.rs')
    before, after = defaultdict(Counter), defaultdict(Counter)
    required = set()
    for path in sorted(tracked | changed):
        role = inventory.role(path)
        if role in ('replay', 'test', 'example'):
            continue
        group = subsystem(path, role)
        data = path.read_bytes() if path in tracked and path.exists() else b''
        new, regions, wrappers = surface(path, role, data, path in changed)
        after[group].update(new)
        if path not in changed:
            before[group].update(new)
            continue
        old_data = git('show', f'{base}:{path}') if path in original else b''
        old, prior, wrapped = surface(path, role, old_data, True)
        before[group].update(old)
        additions = regions - prior
        # Deleting a function retires its wrappers. Removing a wrapper from
        # a surviving function instead makes previously explicit work implicit.
        regression = any(fn in regions for fn, _ in wrapped - wrappers)
        migration = sum(n for (fn, _), n in (wrappers - wrapped).items() if fn in prior)
        if migration:
            print(f'{group}: {path}: lint migration: +{migration} explicit blocks')
        if not additions and not regression:
            continue
        required.add(path)
        kinds = sorted({kind for kind, _, _ in additions})
        if regression:
            kinds.append('changed/removed explicit wrapper')
        status = 'boundary change' if old else 'new boundary'
        print(f'{group}: {path}: {status}: {", ".join(kinds)}')

    print('Baseline -> candidate:', base)
    print('subsystem', *inventory.KINDS, sep='\t')
    for group in sorted(after):
        print(group, *(f'{before[group][k]}->{after[group][k]}' for k in inventory.KINDS), sep='\t')
    fresh = {path for path, reason in current.items() if previous.get(path) != reason}
    for path in sorted(required - fresh):
        print(f'{path}: unsafe outside reviewed surface; add or update {REVIEWS} with #issue: invariant')
    for path in sorted(fresh - required):
        print(f'{path}: unused unsafe review in {REVIEWS}')
    return required == fresh


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', help='base commit (HEAD^1 for a PR merge)')
    raise SystemExit(0 if check(parser.parse_args().base) else 1)

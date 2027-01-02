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
ROOTS = {Path('engine/rust/src/lib.rs'), Path('engine/rust/audio/src/lib.rs')}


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
    if name.startswith(('cl_', 'client_', 'render_', 'brush_', 'bspx', 'draw_', 'chase', 'lightmap_', 'reflection', 'texteff', 'gl_', 'rtlights_', 'mod_', 'md3', 'md5')):
        return 'client #2111'
    if name.startswith(('net_', 'msg_', 'sizebuf', 'huffman', 'info_')):
        return 'network #2112'
    if name.startswith(('host_', 'pr_')):
        return 'VM #2113'
    return 'runtime #2114'


def tokens(node):
    """Keep token boundaries and literals, ignoring comments and layout."""
    if node.type in ('line_comment', 'block_comment'):
        return
    if not node.child_count:
        yield node.text
        return
    for child in node.children:
        yield from tokens(child)


def scope(node):
    names = []
    parent = node.parent
    while parent:
        if parent.type in ('function_item', 'mod_item', 'impl_item', 'trait_item', 'macro_definition'):
            name = parent.child_by_field_name('name') or parent.child_by_field_name('type')
            names.append(name.text if name else parent.type)
        parent = parent.parent
    return tuple(names)


def exports_symbol(node):
    # Inspect identifiers, not feature names or strings in doc attributes.
    if node.type == 'identifier':
        return node.text in (b'no_mangle', b'export_name')
    return any(exports_symbol(c) for c in node.named_children
               if c.type in ('attribute', 'token_tree', 'identifier'))


def missing_contract(node):
    """Check caller-facing unsafe functions, including private C exports."""
    exposed = any(c.type == 'visibility_modifier' for c in node.named_children)
    # Attributes and comments are siblings. Walk backwards so a heading
    # only counts if it has a body before the next section or item.
    body = False
    prev = node.prev_named_sibling
    while prev and prev.type in ('attribute_item', 'line_comment', 'block_comment'):
        if prev.type == 'attribute_item':
            # Include cfg_attr and unsafe(...) before target selection.
            if not exposed:
                exposed = exports_symbol(prev)
        elif prev.child_by_field_name('outer'):
            doc = prev.child_by_field_name('doc')
            if doc:
                for line in reversed(doc.text.splitlines()):
                    line = line.strip().lstrip(b'*').strip()
                    if line == b'# Safety' and body:
                        return False
                    if line:
                        body = not line.startswith(b'#')
        prev = prev.prev_named_sibling
    return exposed


def surface(root, compare, *, path=None):
    missing = []
    counts, regions = Counter(), Counter()
    for kind, node, test in inventory.unsafe_items(root):
        if test:
            continue
        counts[kind] += 1
        if path is not None and kind == 'unsafe_fn' and missing_contract(node):
            name = node.child_by_field_name('name').text.decode()
            missing.append(f'{path}:{node.start_point.row + 1}: unsafe API {name} requires a nonempty /// # Safety section')
        if compare:
            # Include nested blocks in the function's token stream: moving
            # an operation into or out of a wrapper now needs review too.
            regions[kind, scope(node), tuple(tokens(node))] += 1
    return counts, regions, missing


def explicit_operations(root):
    # A comment, nested module or cfg-dependent attribute is not a crate gate.
    return any(node.type == 'inner_attribute_item' and
               b''.join(tokens(node)) == b'#![forbid(unsafe_op_in_unsafe_fn)]'
               for node in root.named_children)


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
    boundaries = set()
    unguarded = ROOTS.copy()
    missing = []
    for path in sorted(tracked | changed):
        role = inventory.role(path)
        if role in ('replay', 'test', 'example'):
            continue
        group = subsystem(path, role)
        data = path.read_bytes() if path in tracked and path.exists() else b''
        root = inventory.source_tree(path, role, data)
        if path in ROOTS and explicit_operations(root):
            unguarded.remove(path)
        new, regions, errors = surface(root, path in changed, path=path)
        missing.extend(errors)
        if new:
            boundaries.add(path)
        after[group].update(new)
        if path not in changed:
            before[group].update(new)
            continue
        old_data = git('show', f'{base}:{path}') if path in original else b''
        old, prior, _ = surface(inventory.source_tree(path, role, old_data), True)
        before[group].update(old)
        additions = regions - prior
        if not additions:
            continue
        required.add(path)
        kinds = sorted({kind for kind, _, _ in additions})
        status = 'boundary change' if old else 'new boundary'
        print(f'{group}: {path}: {status}: {", ".join(kinds)}')

    print('Baseline -> candidate:', base)
    print('subsystem', *inventory.KINDS, sep='\t')
    for group in sorted(after):
        print(group, *(f'{before[group][k]}->{after[group][k]}' for k in inventory.KINDS), sep='\t')
    for error in missing:
        print(error)
    for path in sorted(unguarded):
        print(f'{path}: require crate-level #![forbid(unsafe_op_in_unsafe_fn)]')
    # Cover unchanged modules too. A deleted review must not erase a live
    # boundary, and removing the last unsafe item retires its review.
    required.update(boundaries - previous.keys())
    required.update(boundaries - current.keys())
    stale = current.keys() - boundaries
    for path in sorted(stale):
        print(f'{path}: no production boundary remains; remove its review')
    fresh = {path for path, reason in current.items() if previous.get(path) != reason}
    for path in sorted(required - fresh):
        print(f'{path}: unsafe outside reviewed surface; add or update {REVIEWS} with #issue: invariant')
    for path in sorted(fresh - required):
        print(f'{path}: unused unsafe review in {REVIEWS}')
    return not missing and not unguarded and not stale and required == fresh


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', help='base commit (HEAD^1 for a PR merge)')
    raise SystemExit(0 if check(parser.parse_args().base) else 1)

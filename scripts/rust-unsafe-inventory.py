#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inventory #2097. Run from the repo root via scripts/rust-unsafe-inventory.sh.

sources.csv counts syntax once before cfg expansion, not lines or macro expansions.
operations.csv is rustc's unsafe_op_in_unsafe_fn output for each release profile;
profiles.json records the exact Cargo inputs. Do not sum overlapping profiles.
sites.csv groups the diagnostics by primary source position across all profiles.
"""
import argparse
import csv
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import tomllib
from collections import Counter, defaultdict

from tree_sitter import Language, Parser
import tree_sitter_rust

PARSER = Parser(Language(tree_sitter_rust.language()))
KINDS = ('unsafe_fn', 'unsafe_block', 'foreign_fn', 'foreign_static', 'static_mut',
         'unsafe_impl', 'unsafe_trait', 'unsafe_fn_type', 'foreign_static_mut', 'macro_unsafe')


def role(path):
    if path.name == 'build.rs':
        return 'build'
    if 'tests' in path.parts or path.name == 'tests.rs':
        return 'test'
    if 'examples' in path.parts:
        return 'example'
    if path.is_relative_to('utils/rust/src'):
        return 'utility'
    if path.is_relative_to('engine/rust/audio/src'):
        return 'audio'
    if path.is_relative_to('engine/rust'):
        # Do not silently exempt a new production crate as a replay host.
        relative = path.relative_to('engine/rust')
        if str(relative) in ('host_tick/src/trace.rs', 'hashindex/replay/src/lib.rs',
                             'mathlib/replay/src/lib.rs'):
            return 'replay'
        if relative.parts[1:] == ('src', 'lib.rs') and relative.parts[0] in (
                'cl_demo', 'cl_entities_hw', 'cl_predict_hw', 'crc', 'cvar', 'hashindex',
                'huffman', 'info_str', 'link_ops', 'mathlib', 'msg_io', 'sizebuf',
                'strlcat', 'strlcpy', 'sv_redirect_hw', 'wad'):
            return 'replay'
        return 'engine'
    raise ValueError(f'Classify new Rust source: {path}')


def unsafe_items(node, test_only=False, foreign=False):
    """Yield inventory kind, syntax node and test status before cfg expansion."""
    kind = node.type
    if kind == 'unsafe_block':
        yield 'unsafe_block', node, test_only
    elif kind in ('function_item', 'function_type', 'function_signature_item'):
        if foreign and kind == 'function_signature_item':
            yield 'foreign_fn', node, test_only
        elif any(c.type == 'function_modifiers' and any(m.type == 'unsafe' for m in c.children)
                 for c in node.named_children):
            yield 'unsafe_fn_type' if kind == 'function_type' else 'unsafe_fn', node, test_only
    elif kind == 'static_item':
        mutable = any(c.type == 'mutable_specifier' for c in node.named_children)
        if foreign:
            yield 'foreign_static', node, test_only
            if mutable:
                yield 'foreign_static_mut', node, test_only
        elif mutable:
            yield 'static_mut', node, test_only
    elif kind in ('impl_item', 'trait_item') and any(c.type == 'unsafe' for c in node.children):
        yield 'unsafe_' + kind.removesuffix('_item'), node, test_only
    elif kind == 'token_tree':
        # Macro bodies and arguments are tokens, not declarations until expansion.
        for child in node.children:
            if not child.child_count and child.text == b'unsafe':
                yield 'macro_unsafe', node, test_only
    # Attributes are siblings of the item they annotate. Keep test-only items
    # out of the production rows even when several attributes precede them.
    test = False
    for child in node.named_children:
        if child.type == 'attribute_item':
            test |= b''.join(child.text.split()) in (b'#[cfg(test)]', b'#[test]')
        elif child.type not in ('line_comment', 'block_comment'):
            yield from unsafe_items(child, test_only or test, foreign or kind == 'foreign_mod_item')
            test = False


def source_tree(path, category, data):
    # tree-sitter-rust 0.24 ambiguously parses &raw[index] as a raw borrow
    # and `as c_double <=` as generic arguments. Disambiguate only for parsing.
    tree = PARSER.parse(data)
    if tree.root_node.has_error:
        data = re.sub(rb'&raw(?=\[)', b'&arr', data)
        data = re.sub(rb'\b(\w+ as \w+) <=', rb'(\1) <=', data)
        data = re.sub(rb'\bunsafe\s+extern ("[^"]+")\s*\{', rb'extern \1 {', data)
        tree = PARSER.parse(data)
    if tree.root_node.has_error and category == 'generated':
        # include! accepts bare expressions as well as whole items.
        tree = PARSER.parse(b'const _: _ = ' + data + b';')
    if tree.root_node.has_error:
        bad = tree.root_node
        while not (bad.is_error or bad.is_missing):
            bad = next(c for c in bad.children if c.has_error)
        raise ValueError(f'{path}:{bad.start_point.row + 1}: unparsed Rust: {bad.text[:80]}')
    return tree.root_node


def source_counts(path, category):
    root = source_tree(path, category, path.read_bytes())
    counts = {category: Counter(), 'test': Counter()}
    for kind, _, test in unsafe_items(root):
        counts['test' if test else category][kind] += 1
    return {k: v for k, v in counts.items() if v or k == category}


def ffmpeg_bindings(work):
    # Use the project's bindgen allowlists, not a scan of all libav headers.
    source = Path('engine/CMakeLists.txt').read_text()
    marker = 'COMMAND ${BINDGEN_EXECUTABLE} ${_av_header}'
    start = source.index(marker) + len(marker)
    args = shlex.split(source[start:source.index('-o ${FFMPEG_BINDINGS}', start)])
    path = work / 'ffmpeg.rs'
    subprocess.run(['nix', 'develop', '--impure', '--expr',
                    'let p=import (builtins.getFlake (toString ./.)).inputs.nixpkgs {}; in '
                    'p.mkShell { packages=[p.rust-bindgen p.rustPlatform.bindgenHook p.ffmpeg-headless.dev]; }',
                    '-c', 'bindgen', 'engine/rust/audio/ffmpeg.h', *args, '-o', path], check=True)
    return path


def features(work, platform, renderer):
    # Evaluate the same feature lists as CMake, with explicit probe results.
    # This needs no C cross toolchain, SDK, linker or executable build.
    source = Path('engine/CMakeLists.txt').read_text()
    start = source.index('set(RUST_ENGINE_COMMON_FEATURES')
    end = source.index('# Each port used to have a switch', start)
    script = work / 'features.cmake'
    # Script mode initializes UNIX from the host even with -DUNIX=OFF.
    script.write_text('cmake_minimum_required(VERSION 3.20)\n'
                      f'set(UNIX {platform != "windows"})\nset(WIN32 {platform == "windows"})\n'
                      + source[start:end] + '''
foreach(variant CLIENT H2DED HWSV)
  file(WRITE ${CMAKE_CURRENT_LIST_DIR}/${variant} "${RUST_ENGINE_${variant}_FEATURES}")
endforeach()
''')
    flags = ['USE_SOUND', 'USE_CODEC_MP3', 'USE_CODEC_UMX']
    if platform == 'web':
        flags += ['EMSCRIPTEN', 'TIMIDITY_CODEC_ENABLED']
    else:
        flags += ['USE_HEXENWORLD_CLIENT', 'USE_CODEC_FLAC', 'USE_CODEC_VORBIS',
                  'USE_CODEC_XMP', 'USE_CODEC_OPUS', 'USE_SDL_GPU']
    if platform == 'linux':
        flags += ['USE_ALSA_FOUND', 'FLUIDSYNTH_FOUND']
    if renderer == 'silent':
        flags.remove('USE_SOUND')
    if renderer == 'ffmpeg':
        flags.append('USE_CODEC_FFMPEG')
    subprocess.run(['cmake', '-DXMP_VERSION=4.6',
                    '-DCLIENT_DEFINITIONS=' + ('GL_DLSYM' if platform != 'web' else ''),
                    '-DWEB_RENDERER=' + renderer, *['-D' + flag + '=ON' for flag in flags],
                    '-P', script], check=True)
    variants = ['CLIENT'] if renderer else ['CLIENT', 'H2DED', 'HWSV']
    for variant in variants:
        yield variant.lower(), (work / variant).read_text().split(';')


def check(work, platform, name, selected, writer, generated, sites):
    extra_env = []
    manifest = Path('engine/rust')
    if name == 'utility':
        manifest = Path('utils/rust')
    elif 'audio_runtime' in selected:
        manifest /= 'audio'
        if 'ffmpeg' in selected:
            bindings = ffmpeg_bindings(work)
            generated[bindings.name] = source_counts(bindings, 'generated')['generated']
            extra_env.append(f'HW_FFMPEG_BINDINGS={bindings}')
        codecs = tomllib.loads((manifest / 'Cargo.toml').read_text())['features']
        selected = [f if f in codecs else 'engine-rs/' + f for f in selected]
    prefix = []
    target = {'windows': 'x86_64-pc-windows-gnu', 'web': 'wasm32-unknown-emscripten',
              'linux': 'x86_64-unknown-linux-gnu'}[platform]
    if platform == 'windows':
        prefix = ['nix', 'shell', '--impure', '--expr',
                  'let p=import (builtins.getFlake (toString ./.)).inputs.nixpkgs '
                  '{crossSystem.config="x86_64-w64-mingw32";}; in p.buildPackages.rustc', '-c']
    elif platform == 'web':
        prefix = ['nix', 'develop', '.#wasm', '-c']
    cmd = [*prefix, 'env', *extra_env, 'RUSTFLAGS=--force-warn=unsafe-op-in-unsafe-fn',
           'cargo', 'check', '--offline', '--locked', '--release', '--target', target,
           '--message-format=json', '--target-dir', work / 'cargo', '--manifest-path', manifest / 'Cargo.toml',
           '--no-default-features', '--features', ','.join(selected)]
    if manifest.name == 'audio' and os.getenv('HEXENWAIL_AUDIO_CONFIG'):
        cmd.extend(['--config', os.environ['HEXENWAIL_AUDIO_CONFIG']])
    profile = platform + '-' + name
    total = 0
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True) as proc:
        for line in proc.stdout:
            if not line.startswith('{'):
                continue  # dev shell banner
            event = json.loads(line)
            if event['reason'] == 'build-script-executed' and 'engine-rs' in event['package_id']:
                for path in Path(event['out_dir']).glob('*.rs'):
                    generated[path.name] = source_counts(path, 'generated')['generated']
            if event['reason'] != 'compiler-message':
                continue
            msg = event['message']
            if msg['level'] == 'error':
                print(msg['rendered'])
            # rustc reports this lint as a downgraded E0133 on edition 2021.
            if (msg['code'] or {}).get('code') not in ('E0133', 'unsafe_op_in_unsafe_fn'):
                continue
            root = Path(event['target']['src_path']).parent
            if not root.is_relative_to(Path.cwd()):
                continue
            span = next(s for s in msg['spans'] if s['is_primary'])
            crate = Path(event['manifest_path']).parent
            path = (crate / span['file_name']).resolve()
            path = Path('generated') / path.name if path.is_relative_to(work) else path.relative_to(Path.cwd())
            site = (path, span['line_start'], span['column_start'])
            sites[site].add(profile)
            writer.writerow([profile, *site, msg['message']])
            total += 1
        if proc.wait():
            raise SystemExit(f'{profile} failed; discard incomplete inventory')
    print(profile, total, flush=True)
    return profile, dict(target=target, manifest=str(manifest), features=selected, implicit=total)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--sources-only', action='store_true', help='skip Cargo and generated sources')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    paths = subprocess.check_output(['git', 'ls-files', '-z', '*.rs']).decode().split('\0')[:-1]
    totals = defaultdict(Counter)
    with (args.output / 'sources.csv').open('w', newline='') as output:
        rows = csv.writer(output)
        rows.writerow(['role', 'module', *KINDS])

        def record(category, path, counts):
            rows.writerow([category, path, *(counts[k] for k in KINDS)])
            totals[category].update(counts)

        for path in map(Path, paths):
            for category, counts in source_counts(path, role(path)).items():
                record(category, path, counts)
        if not args.sources_only:
            profiles = {}
            generated = {}
            sites = defaultdict(set)
            with tempfile.TemporaryDirectory() as tmp, (args.output / 'operations.csv').open('w', newline='') as ops:
                writer = csv.writer(ops)
                writer.writerow(['profile', 'path', 'line', 'column', 'diagnostic'])
                for platform, renderer in [('linux', ''), ('linux', 'silent'), ('linux', 'ffmpeg'),
                                           ('windows', ''), ('web', 'webgl2'), ('web', 'software')]:
                    builds = list(features(Path(tmp), platform, renderer))
                    if not renderer:
                        builds.append(('utility', []))
                    for name, selected in builds:
                        key, info = check(Path(tmp), platform, renderer or name, selected, writer, generated, sites)
                        profiles[key] = info
            for name, counts in sorted(generated.items()):
                record('generated', name, counts)
            (args.output / 'profiles.json').write_text(json.dumps(profiles, indent=2) + '\n')
            with (args.output / 'sites.csv').open('w', newline='') as output_sites:
                writer = csv.writer(output_sites)
                writer.writerow(['path', 'line', 'column', 'profiles'])
                for site, names in sorted(sites.items()):
                    writer.writerow([*site, ' '.join(sorted(names))])
            print(len(sites), 'distinct implicit source positions')
    print(len(paths), 'tracked Rust files')
    print('role', *KINDS)
    for category, counts in sorted(totals.items()):
        print(category, *(counts[k] for k in KINDS))


if __name__ == '__main__':
    main()

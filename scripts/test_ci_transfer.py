# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline examples of Actions' timestamped job logs."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import runpy
from types import SimpleNamespace
import unittest


transfer = SimpleNamespace(**runpy.run_path(str(Path(__file__).with_name('ci-transfer.py'))))


def step(name, *lines, result='success'):
    return [f'##[start-action display=Test;id=__self.{name}]', *lines,
            f'##[end-action id=__self.{name};outcome={result};conclusion={result};duration_ms=3578]']


def render(labels, *lines):
    log = (f'2026-12-28T20:51:{i:02}.1234567Z {text}' for i, text in enumerate(lines))
    out = StringIO()
    with redirect_stdout(out):
        transfer.table(labels, transfer.parse(log, labels))
    return out.getvalue()


class Transfers(unittest.TestCase):
    def test_sdk_hit_does_not_imply_port_hit(self):
        text = render(transfer.WASM,
                      *step('cache-emsdk', 'Cache hit for: emsdk-Linux',
                            'Cache Size: ~544 MB (570250757 B)', 'Cache restored from key: <img>'),
                      *step('sdl3', "  echo 'SDL3 port: hit'", 'SDL3 port: miss'),
                      *step('webgl2'), *step('software', result='failure'))
        self.assertIn('|hit|570,250,757|1.000|3.578|', text)
        self.assertIn('|miss + build|—|—|3.578|', text)
        self.assertIn('|failure|—|—|3.578|', text)
        self.assertNotIn('<img>', text)

    def test_explicit_miss_not_missing_or_incomplete(self):
        text = render(transfer.WASM, *step('cache-emsdk', 'Cache not found for input keys: emsdk'))
        self.assertIn('|miss|0|—|3.578|', text)
        self.assertIn('|Software build|missing|—|—|missing|', text)
        text = render(transfer.WASM, *step('cache-emsdk', 'Cache hit for: emsdk'))
        self.assertIn('|missing|missing|missing|3.578|', text)
        text = render(transfer.WASM, *step('cache-emsdk', 'Cache restored from key: emsdk'))
        self.assertIn('|hit|missing|missing|3.578|', text)

    def test_flatpak_prefix_hit_does_not_imply_module_or_cargo_reuse(self):
        text = render(transfer.FLATPAK,
                      *step('restore', 'Cache hit for restore-key: runtime',
                            'Cache Size: ~946 MB (992125450 B)', 'Cache restored from key: runtime'),
                      *step('install', 'Runtime cache discarded'),
                      '##[group]Run flatpak/flatpak-github-actions/flatpak-builder@v6',
                      'Cache hit for restore-key: builder', 'Cache Size: ~97 MB (101233141 B)',
                      'Restored cache with key: builder', 'Cache hit for fluidsynth, skipping build',
                      'Building module rust-deps in /tmp', '   Compiling symphonia v0.5.5',
                      'Committing stage build-rust-deps to cache',
                      'Building module hexenwail in /tmp', '   Compiling engine-audio v0.1.0',
                      'Committing stage build-hexenwail to cache', 'Cache Size: ~98 MB (102760448 B)',
                      'Cache hit for rust-deps, skipping build')
        self.assertIn('|discarded|992,125,450|1.000|3.578|', text)
        self.assertIn('|hit|101,233,141|1.000|3.000|', text)
        self.assertIn('|FluidSynth|hit|—|—|—|', text)
        self.assertIn('|Rust dependencies|miss + built|—|—|2.000|', text)
        self.assertIn('|Engine module|miss + built; registry crates reused|', text)
        self.assertNotIn('102,760,448', text)

    def test_cargo_rebuild_despite_module_hit(self):
        text = render(transfer.FLATPAK,
                      '##[group]Run flatpak/flatpak-github-actions/flatpak-builder@v6',
                      'No cache was found', 'Cache hit for rust-deps, skipping build',
                      'Building module hexenwail in /tmp', '   Compiling riff v2.0.0',
                      '   Compiling engine-audio v0.1.0', 'Committing stage build-hexenwail to cache')
        self.assertIn('|miss|0|—|1.000|', text)
        self.assertIn('|Rust dependencies|hit|', text)
        self.assertIn('audio deps rebuilt', text)


if __name__ == '__main__':
    unittest.main()

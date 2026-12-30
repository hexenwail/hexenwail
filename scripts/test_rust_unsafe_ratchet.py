#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the unsafe ratchet on isolated Git baselines and candidate sources."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

RATCHET = Path(__file__).resolve().with_name('rust-unsafe-ratchet.py')
REVIEWS = 'scripts/rust-unsafe-reviews.tsv'
MODULE = 'engine/rust/src/cl_test.rs'
IMPLICIT = 'unsafe fn load(p: *const u8) -> u8 { *p }'
EXPLICIT = '''unsafe fn load(p: *const u8) -> u8 {
    // SAFETY: the caller guarantees a readable byte.
    unsafe { *p }
}'''


class RatchetTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
        self.env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull,
                        GIT_AUTHOR_NAME='Test', GIT_AUTHOR_EMAIL='test@example.org',
                        GIT_COMMITTER_NAME='Test', GIT_COMMITTER_EMAIL='test@example.org')
        self.git('init', '-q')
        self.put(REVIEWS, '')

    def git(self, *args):
        return subprocess.check_output(['git', *args], cwd=self.root, env=self.env, text=True).strip()

    def put(self, path, text):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)
        self.git('update-index', '--add', path)

    def baseline(self, source):
        self.put(MODULE, source)
        self.base = self.git('commit-tree', self.git('write-tree'), '-m', 'fixture')

    def check(self, expected):
        result = subprocess.run([sys.executable, RATCHET, self.base], cwd=self.root, env=self.env,
                                text=True, capture_output=True)
        self.assertEqual(result.returncode, 0 if expected else 1, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def test_lint_migration_is_not_an_operation_allowance(self):
        self.baseline(IMPLICIT)
        self.put(MODULE, EXPLICIT)
        self.assertIn('lint migration: +1', self.check(True))
        self.put(MODULE, EXPLICIT.replace('*p', '*p.add(1)'))
        self.assertIn('boundary change: unsafe_fn', self.check(False))
        self.put(MODULE, IMPLICIT.replace('*p', '*p.add(1)'))
        self.assertIn('boundary change: unsafe_fn', self.check(False))
        self.put(MODULE, EXPLICIT + '\nunsafe fn extra() {}')
        mixed = self.check(False)
        self.assertIn('lint migration: +1', mixed)
        self.assertIn('boundary change: unsafe_fn', mixed)

    def test_explicit_regression_is_not_a_deletion(self):
        self.baseline(EXPLICIT)
        self.put(MODULE, IMPLICIT)
        self.assertIn('removed explicit wrapper', self.check(False))
        (self.root / MODULE).unlink()
        self.check(True)

    def test_review_is_fresh_and_module_specific(self):
        old = f'{MODULE}\t#2111: caller owns the pointer\n'
        self.put(REVIEWS, old)
        self.baseline('fn run() { unsafe { call(); } }')
        self.put(MODULE, 'fn run() { unsafe { call(); call(); } }')
        self.assertIn('boundary change: unsafe_block', self.check(False))
        self.put(REVIEWS, old.replace('caller owns', 'caller   owns'))
        self.assertIn('outside reviewed surface', self.check(False))
        self.put(REVIEWS, old.replace(MODULE, 'engine/rust/src/cl_other.rs'))
        self.assertIn('unused unsafe review', self.check(False))
        self.put(REVIEWS, f'{MODULE}\t#2111: both calls borrow the live engine buffer\n')
        self.check(True)

    def test_no_budget_transfer_even_within_subsystem(self):
        self.baseline(IMPLICIT)
        self.put(MODULE, '')
        self.put('engine/rust/src/cl_other.rs', '#[cfg(windows)]\n' + IMPLICIT)
        report = self.check(False)
        self.assertIn('client #2111: engine/rust/src/cl_other.rs: new boundary', report)
        self.assertIn('client #2111\t1->1', report)

    def test_new_crate_does_not_inherit_a_replay_exemption(self):
        self.baseline('')
        self.put('engine/rust/new_engine/src/lib.rs', IMPLICIT)
        self.assertIn('new_engine/src/lib.rs: new boundary', self.check(False))

    def test_test_scopes_replays_and_strings_do_not_mask_target_code(self):
        self.baseline('')
        self.put('engine/rust/mathlib/replay/src/lib.rs', IMPLICIT)
        tests = '''#[cfg(test)] mod checks { unsafe fn helper() {} }
#[test] fn t() { unsafe { run(); } }
const LABEL: &str = "unsafe fn not_rust() {}";
'''
        self.put(MODULE, tests)
        self.check(True)
        self.put(MODULE, tests + '''#[cfg(target_arch="wasm32")]
extern "C" { fn call(); static mut BUFFER: u8; }
static mut ENGINE: u8 = 0;
unsafe impl Sync for Engine {}
macro_rules! invoke { () => { unsafe { call() } }; }
''')
        report = self.check(False)
        for kind in ('foreign_fn', 'foreign_static_mut', 'static_mut', 'unsafe_impl', 'macro_unsafe'):
            self.assertIn(kind, report.splitlines()[0].split(': ')[-1].split(', '))

    def test_malformed_review_and_unparsed_rust_fail_closed(self):
        self.baseline('')
        self.put(MODULE, IMPLICIT)
        self.put(REVIEWS, f'{MODULE}\t#2111:    \n')
        self.assertIn('expected one module', self.check(False))
        self.put(REVIEWS, '')
        self.put(MODULE, 'unsafe fn broken(')
        self.assertIn('unparsed Rust', self.check(False))


if __name__ == '__main__':
    unittest.main()

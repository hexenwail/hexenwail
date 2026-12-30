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
        for root in ('engine/rust/src/lib.rs', 'engine/rust/audio/src/lib.rs'):
            self.put(root, '#![forbid(unsafe_op_in_unsafe_fn)]')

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

    def test_crate_gate_cannot_be_lowered_or_nested(self):
        self.baseline('')
        for root in ('engine/rust/src/lib.rs', 'engine/rust/audio/src/lib.rs'):
            self.put(root, '#![deny(unsafe_op_in_unsafe_fn)]')
            self.assertIn(root + ': require crate-level', self.check(False))
            self.put(root, 'mod inner { #![forbid(unsafe_op_in_unsafe_fn)] }')
            self.assertIn(root + ': require crate-level', self.check(False))
            self.put(root, '#![forbid( unsafe_op_in_unsafe_fn )]')
        self.check(True)

    def test_contract_removal_and_empty_sections_fail_without_token_changes(self):
        api = 'pub(crate) ' + EXPLICIT
        self.put(REVIEWS, f'{MODULE}\t#2111: pointer readable for one byte\n')
        self.baseline('/// # Safety\n/// The caller supplies a readable byte.\n' + api)
        self.check(True)
        for prefix in ('', '// # Safety\n// Not rustdoc.\n',
                       '/// # Safety\n/// # Examples\n/// Example.\n',
                       '/// # Safety\n/// Valid byte.\nfn other() {}\n'):
            with self.subTest(prefix=prefix):
                self.put(MODULE, prefix + api)
                self.assertIn('unsafe API load requires', self.check(False))

    def test_private_target_exports_need_contracts_even_with_review(self):
        self.baseline('')
        self.put(REVIEWS, f'{MODULE}\t#2111: caller supplies a readable byte\n')
        for attr in ('#[no_mangle]', '#[export_name = "read_byte"]',
                     '#[cfg_attr(windows, unsafe(no_mangle))]'):
            with self.subTest(attr=attr):
                source = '#[cfg(windows)]\n' + attr + '\n' + EXPLICIT
                self.put(MODULE, source)
                self.assertIn('unsafe API load requires', self.check(False))
                self.put(MODULE, '/// # Safety\n/// Supply a readable byte.\n' + source)
                self.check(True)

    def test_private_helpers_and_test_exports_are_not_production_apis(self):
        self.put(REVIEWS, f'{MODULE}\t#2111: pointer readable for one byte\n')
        self.baseline('#[cfg(feature = "no_mangle")]\n' + EXPLICIT +
                      '\n#[cfg(test)] #[no_mangle] pub unsafe fn test_only() {}')
        self.check(True)

    def test_unchanged_boundary_cannot_lose_review(self):
        self.put(REVIEWS, f'{MODULE}\t#2111: pointer readable for one byte\n')
        self.baseline(EXPLICIT)
        self.put(REVIEWS, '')
        self.assertIn('outside reviewed surface', self.check(False))

    def test_last_boundary_retires_review(self):
        self.put(REVIEWS, f'{MODULE}\t#2111: pointer readable for one byte\n')
        self.baseline(EXPLICIT)
        self.put(MODULE, 'fn safe() {}')
        self.assertIn('remove its review', self.check(False))
        self.put(REVIEWS, '')
        self.check(True)

    def test_wrappers_are_part_of_the_reviewed_boundary(self):
        self.baseline(IMPLICIT)
        self.put(MODULE, EXPLICIT)
        self.assertIn('boundary change: unsafe_block, unsafe_fn', self.check(False))
        self.put(REVIEWS, f'{MODULE}\t#2111: pointer readable for one byte\n')
        self.check(True)

    def test_explicit_regression_is_not_a_deletion(self):
        self.baseline(EXPLICIT)
        self.put(MODULE, IMPLICIT)
        self.assertIn('boundary change: unsafe_fn', self.check(False))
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

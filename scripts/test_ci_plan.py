#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise ci-plan.py against temporary Git merge trees, without network access."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


PLANNER = Path(__file__).resolve().with_name('ci-plan.py')


class PlanTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(('GIT_', 'GITHUB_'))}
        self.env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull,
                        GIT_AUTHOR_NAME='Test', GIT_AUTHOR_EMAIL='test@example.org',
                        GIT_COMMITTER_NAME='Test', GIT_COMMITTER_EMAIL='test@example.org')
        self.git('init', '-q')
        self.blob = self.git('hash-object', '-w', '--stdin', data='same content\n')
        self.base = self.snapshot(['engine.c'])
        self.head = self.snapshot(['README.md'])

    def git(self, *args, data=''):
        return subprocess.check_output(['git', *args], cwd=self.root, env=self.env,
                                       input=data, text=True).strip()

    def snapshot(self, paths, *parents, mode='100644'):
        self.git('read-tree', '--empty')
        for path in paths:
            self.git('update-index', '--add', '--cacheinfo', f'{mode},{self.blob},{path}')
        return self.git('commit-tree', self.git('write-tree'), '-m', 'fixture',
                        *(arg for parent in parents for arg in ('-p', parent)))

    def merge(self, *paths):
        sha = self.snapshot(paths, self.base, self.head)
        self.git('update-ref', '--no-deref', 'HEAD', sha)
        return sha

    def check_plan(self, sha, expected, checkout=None, **overrides):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / 'output'
            summary = Path(tmp) / 'summary'
            env = dict(self.env, GITHUB_EVENT_NAME='pull_request', GITHUB_BASE_REF='master',
                       GITHUB_REF='refs/pull/1/merge', GITHUB_SHA=sha,
                       GITHUB_OUTPUT=str(output), GITHUB_STEP_SUMMARY=str(summary))
            env.update(overrides)
            subprocess.check_output([sys.executable, PLANNER], cwd=checkout or self.root, env=env)
            self.assertEqual(output.read_text(), f'run_heavy={expected}\n')
            report = summary.read_text()
            self.assertIn('report only', report)
            self.assertEqual('Would skip' in report, expected == 'false')

    def test_shallow_merge_ignores_base_only_code(self):
        sha = self.merge('engine.c', 'README.md', 'docs/INDEX.md')
        for depth, expected in [(2, 'false'), (1, 'true')]:
            clone = self.root / f'clone-{depth}'
            self.git('clone', '-q', '--no-checkout', f'--depth={depth}', self.root.as_uri(), str(clone))
            self.check_plan(sha, expected, clone)

    def test_rename_into_prose_still_removes_code(self):
        self.check_plan(self.merge('README.md'), 'true')

    def test_mixed_or_unreviewed_inputs(self):
        for path in ('docs/release-notes/1.md', 'docs/SDL_GPU_PLAN.md', 'USAGE.md',
                     'docs/security/libsndfile-audit-2026-11.md', 'docs/new.md',
                     '.github/workflows/ci.yml', 'flake.lock', 'engine/shaders/test.glsl',
                     'docs/INDEX.md\nREADME.md'):
            with self.subTest(path=path):
                self.check_plan(self.merge('engine.c', 'README.md', path), 'true')

    def test_file_type_change_is_not_prose(self):
        self.base = self.snapshot(['README.md'], mode='120000')
        self.check_plan(self.merge('README.md'), 'true')

    def test_empty_and_mismatched_merge(self):
        self.check_plan(self.merge('engine.c'), 'true')
        self.merge('engine.c', 'README.md')
        self.check_plan(self.head, 'true')

    def test_only_pr_merge_can_skip(self):
        sha = self.merge('engine.c', 'README.md')
        for env in ({'GITHUB_EVENT_NAME': 'push'}, {'GITHUB_EVENT_NAME': 'release'},
                    {'GITHUB_BASE_REF': 'release'}, {'GITHUB_REF': 'refs/heads/master'},
                    {'GITHUB_REF': 'refs/tags/1'}):
            with self.subTest(env=env):
                self.check_plan(sha, 'true', **env)


if __name__ == '__main__':
    unittest.main()

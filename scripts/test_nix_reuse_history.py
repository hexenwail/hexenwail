# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline tests for the report consumed by the nix-reuse job."""
from contextlib import redirect_stdout
from io import BytesIO, StringIO
import json
from pathlib import Path
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from zipfile import ZIP_DEFLATED, ZipFile


history = SimpleNamespace(**runpy.run_path(str(Path(__file__).with_name('nix-reuse-history.py'))))


def sample(index=1, event='push', attempt=1):
    sha = f'{index:040x}'
    run = dict(id=index, event=event, head_sha=sha, run_attempt=attempt, status='in_progress')
    return history.Sample(run, revision=sha, parent=f'{index-1:040x}',
                          links={'cross': f'https://github.com/example/job/{index}'})


def render(*samples):
    out = StringIO()
    with redirect_stdout(out):
        history.report(samples)
    return out.getvalue()


def record(name, *rows, job='cross', status=0):
    return json.dumps(dict(job=job, revision=f'{1:040x}', targets=[name], status=status,
                           rows=rows, seconds=1, download=1024)).encode() + b'\n'


class CombinedReport(unittest.TestCase):
    def test_missing_gh_keeps_both_advisories_in_order_on_rerun(self):
        with TemporaryDirectory() as directory:
            env = dict(PATH=directory, GITHUB_REPOSITORY='example/project',
                       GITHUB_RUN_ID='123', GITHUB_RUN_ATTEMPT='2')
            text = subprocess.check_output(
                [sys.executable, '-I', history.__file__, directory, '--with-transfers'],
                env=env, text=True)
        self.assertLess(text.index('Nix reuse history unavailable'),
                        text.index('Cache transfer · attempt 2 (rerun)'))
        self.assertIn('Missing job telemetry', text)


class WarmWindow(unittest.TestCase):
    def test_only_complete_warm_first_attempts_and_strict_p90(self):
        runs = [sample(i) for i in range(15)]
        for s, seconds in zip(runs, [1]*5 + [100]*5 + [120]*3 + [180, 400]):
            s.run.update(head_branch='master', status='completed', conclusion='success',
                         created_at='2026-01-01T00:00:00Z',
                         updated_at=f'2026-01-01T00:{seconds//60:02}:{seconds%60:02}Z')
            s.modern = True
            s.commands = {key: history.Command(0, 1, [], 'C', key)
                          for key in [*history.TARGETS, *history.TOOLS]}
        runs[0].run['run_attempt'] = 2
        runs[1].run['conclusion'] = 'cancelled'
        runs[2].commands.clear()
        runs[3].commands['cross/utils'].result = 'B'
        runs[4].run['conclusion'] = 'failure'
        with redirect_stdout(StringIO()) as out:
            history.warm_report(runs[:-1])
        self.assertIn('9/10 warm runs; insufficient data', out.getvalue())
        with redirect_stdout(StringIO()) as out:
            history.warm_report(runs)
        self.assertIn('Median 110s; nearest-rank p90 180s; MISS', out.getvalue())


class Artifacts(unittest.TestCase):
    def test_legacy_target_not_dependency_and_explicit_marker(self):
        s = sample()
        local = dict(kind='local', drv='/nix/store/local.drv', path='/nix/store/local')
        hit = dict(kind='substitute', path='/nix/store/hit', cache='hexenwail.cachix.org')
        built = dict(kind='build', start=1, seconds=2, drv='/nix/store/out.drv', path='/nix/store/out')
        s.load('cross', record('.#utils', hit, local)
               + record('.#win64', dict(hit, kind='failed substitution'), built)
               + record('.#release', local, dict(hit, drv='/nix/store/hit.drv', target=True)))
        other = dict(hit, drv='/nix/store/mesa.drv', cache='cache.nixos.org', target=True)
        ref = 'git+file:///repo?rev=' + 'a' * 40 + '&shallow=1#nixos'
        s.load('gpu-validation', record('.#mesa-ci', other, job='gpu-validation')
               + record(ref, local, job='gpu-validation'))
        self.assertEqual({k: c.result for k, c in s.commands.items()}, {
            'cross/utils': 'L', 'cross/win64': 'B', 'cross/release': 'C',
            'gpu-validation/mesa-ci': 'O', 'gpu-validation/reference': 'L'})
        self.assertIn('gpu-validation/validation-layers', s.coverage())
        self.assertIn('|5|1/1/2/1|', render(s))

    def test_legacy_group_matched_by_drv_and_charged_once(self):
        s = sample(event='pull_request')
        built = dict(kind='build', drv='/nix/store/client.drv', path='/nix/store/client', start=2, seconds=1)
        hit = dict(kind='substitute', drv='/nix/store/utils.drv', path='/nix/store/utils',
                   cache='hexenwail.cachix.org')
        group = json.loads(record('.#nixos', hit, built, job='gpu-validation'))
        group['targets'].append('.#utils')
        s.load('gpu-validation', json.dumps(group).encode() + b'\n'
               + record('.#nixos', dict(built, kind='local'), job='gpu-validation')
               + record('.#utils', dict(hit, kind='local'), job='gpu-validation'))
        self.assertEqual(s.commands['gpu-validation/nixos'].result, 'B')
        self.assertEqual(s.commands['gpu-validation/utils'].result, 'C')
        self.assertIn('|2|1/0/0/1|3,072|3.000|', render(s))

    def test_missing_failed_and_skipped_are_not_hits(self):
        s = sample()
        s.load('cross', record('.#linux-fhs', status=1))
        self.assertIn('missing telemetry', render(s))
        self.assertIn('failed', render(s))
        self.assertNotIn('|0/0/0/0|', render(s))
        skipped = sample(event='pull_request')
        skipped.skipped = True
        self.assertIn('jobs skipped', render(skipped))
        self.assertNotIn('missing telemetry', render(skipped))

    def test_reject_ambiguous_wrong_revision_and_untrusted_labels(self):
        local = dict(kind='local', drv='/nix/store/local.drv', path='/nix/store/local')
        data = record('.#win64', local)
        for payload in (data + data, record('.#win64', local, local), record('.#win64'),
                        record('.#win64', local, job='build'), record('.#win64|<img>', local)):
            with self.assertRaises(ValueError):
                sample().load('cross', payload)
        with self.assertRaises(ValueError):
            sample(2).load('cross', data)
        s = sample()
        s.load('cross', record('.#utils', dict(local, kind='substitute', cache='x|<img>')))
        self.assertNotIn('<img>', render(s))

    def test_no_extraction_or_oversized_zip_member(self):
        for name, size in (('../nix-build.jsonl', 8), ('nix-build.jsonl', history.LIMIT + 1)):
            buf = BytesIO()
            with ZipFile(buf, 'w', ZIP_DEFLATED) as archive:
                archive.writestr(name, b'x' * size)
            with self.assertRaises(ValueError):
                history.read_archive(buf.getvalue(), 'build')


class Regression(unittest.TestCase):
    def setUp(self):
        self.runs = [sample(n) for n in range(5, 0, -1)]
        for s in self.runs:
            s.commands = {key: history.Command(0, 1, [], 'C', key) for key in history.TARGETS}
            s.commands['cross/linux-fhs'].download = 100 * history.MIB

    @staticmethod
    def regress(s):
        for key in ('cross/linux-fhs', 'gpu-validation/nixos', 'build/h2ded'):
            s.commands[key].result = 'B'
        fhs = s.commands['cross/linux-fhs']
        fhs.download = 125 * history.MIB
        fhs.builds = [(2, 'same.drv', 10), (3, 'same.drv', 20)]
        s.commands['gpu-validation/nixos'].builds = [(1, 'same.drv', 45)]

    def test_sustained_vs_spike_and_actionable_links(self):
        self.regress(self.runs[0])
        self.assertIn('No sustained change', render(*self.runs))
        self.regress(self.runs[1])
        text = render(*self.runs)
        self.assertIn('Overall: Cachix drop', text)
        self.assertIn('cross/linux-fhs: download growth** 100.0 → [125.0](https://github.com/example/job/5)', text)
        self.assertIn('Overall: duplicate work** 0.0 → [10.0]', text)
        self.assertIn('[B=]', text)
        self.runs[1].commands['cross/linux-fhs'].download -= 1
        self.assertNotIn('download growth', render(*self.runs))

    def test_missing_attempt_or_gap_breaks_baseline(self):
        for s in self.runs[:2]:
            self.regress(s)
        self.runs[2].parent = 'unrelated'
        self.assertIn('Insufficient data', render(*self.runs))
        self.runs[2].parent = self.runs[3].revision
        del self.runs[2].commands['build/hwsv']
        self.assertIn('Insufficient data', render(*self.runs))
        self.assertNotIn('Overall: duplicate work', render(*self.runs))

    def test_reruns_and_prs_do_not_train_or_trigger_master_alerts(self):
        rerun = sample(5, attempt=2)
        pr = sample(6, event='pull_request')
        for s in (rerun, pr):
            s.commands = {key: history.Command(0, 1, [], 'B', key) for key in history.TARGETS}
            self.regress(s)
        text = render(rerun, pr, *self.runs)
        self.assertIn('No sustained change', text)
        self.assertIn('rerun 2', text)
        self.assertIn('|cross/linux-fhs|5/0/0/0|', text)
        self.assertIn('|cross/linux-fhs|0/0/0/1|', text)


if __name__ == '__main__':
    unittest.main()

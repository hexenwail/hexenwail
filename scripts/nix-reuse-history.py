#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Report recent CI package reuse. Pass the merged artifact directory in CI.

Uses gh with actions:read and contents:read. Historical archives (including PR
artifacts) are untrusted: never extract files, run commands from records, or
copy their text into the summary. Only master first attempts feed alerts.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from datetime import datetime
from io import BytesIO
import json
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
from zipfile import BadZipFile, ZIP_DEFLATED, ZIP_STORED, ZipFile
import zlib


REPO = os.environ.get('GITHUB_REPOSITORY', 'hexenwail/hexenwail')
URL = f'https://github.com/{REPO}'
JOBS = {'build': 'build', 'cross': 'Windows, tools and gamecode',
        'gpu-validation': 'SDL_GPU validation (lavapipe, synthetic data)'}
CORE = {
    'build': ('h2ded', 'hwsv'),
    'cross': ('utils', 'win64', 'h2ded-win64', 'utils-win64', 'gamecode', 'linux-fhs',
              'appimage', 'jshexen2-hcc', 'gamecode-jshexen2', 'release'),
    'gpu-validation': ('nixos', 'gles', 'reference'),
}
TOOLS = {'gpu-validation/mesa-ci', 'gpu-validation/validation-layers'}
OPTIONAL = {'gpu-validation/utils', 'build/nixos', 'build/gles'}
TARGETS = [f'{job}/{name}' for job, names in CORE.items() for name in names]
LIMIT = 256 * 1024  # per job; typical JSONL is < 10 KiB
MIB = 2**20
WINDOW = 5


def api(path):
    return subprocess.check_output(['gh', 'api', f'repos/{REPO}/{path}'], timeout=20)


def get(path):
    return json.loads(api(path))


def archive_data(artifact, job):
    if artifact['expired'] or artifact['size_in_bytes'] > LIMIT:
        raise ValueError
    return read_archive(api(f"actions/artifacts/{artifact['id']}/zip"), job)


def read_archive(data, job):
    with ZipFile(BytesIO(data)) as archive:
        member, = archive.infolist()
        if (member.filename != f'nix-{job}.jsonl' or member.file_size > LIMIT
                or member.compress_type not in (ZIP_DEFLATED, ZIP_STORED) or member.flag_bits & 1):
            raise ValueError
        return archive.read(member)


@dataclass
class Work:
    download: int
    seconds: float
    builds: list


@dataclass
class Command(Work):
    result: str
    drv: str


def number(value):
    if type(value) not in (int, float) or not 0 <= value <= 2**50:
        raise ValueError
    return value


def derivation(value):
    if not value.startswith('/nix/store/') or not value.endswith('.drv'):
        raise ValueError
    return value


def outputs(record):
    # Before target=true, resolve() alone attached BOTH the drv and out path.
    # A dependency copy, even a Cachix hit, is not a named-target hit.
    rows = record['rows']
    if any('target' in r for r in rows):
        return [r for r in rows if r.get('target') is True]
    return [r for r in rows if 'drv' in r and 'path' in r]


def outcome(target):
    if not target['path'].startswith('/nix/store/'):
        raise ValueError
    result = {'build': 'B', 'local': 'L', 'substitute': 'O'}[target['kind']]
    if result == 'O':
        if not isinstance(target['cache'], str) or not target['cache']:
            raise ValueError
        if target['cache'] == 'hexenwail.cachix.org':
            result = 'C'
    return result


def costs(record):
    builds = [(number(r['start']), derivation(r['drv']), number(r['seconds']))
              for r in record['rows'] if r['kind'] == 'build']
    return number(record['download']), number(record['seconds']), builds


@dataclass
class Sample:
    run: dict
    commands: dict = field(default_factory=dict)
    links: dict = field(default_factory=dict)
    problems: list = field(default_factory=list)
    inputs: str = '—'
    parent: str = ''
    revision: str = ''
    skipped: bool = False
    modern: bool = False
    grouped: dict = field(default_factory=dict)

    @property
    def master(self):
        return self.run['event'] == 'push'

    @property
    def first(self):
        return self.run['run_attempt'] == 1

    @property
    def url(self):
        return f"{URL}/actions/runs/{self.run['id']}/attempts/{self.run['run_attempt']}"

    @property
    def label(self):
        event = 'master' if self.master else 'PR'
        suffix = '' if self.first else f" rerun {self.run['run_attempt']}"
        return f"[{event} {self.run['head_sha'][:8]}{suffix}]({self.url})"

    def link(self, target, text):
        return f"[{text}]({self.links.get(target.split('/')[0], self.url)})"

    def load(self, job, data):
        if len(data) > LIMIT:
            raise ValueError
        commands = {}
        batch = None
        revision = self.revision
        for line in data.splitlines():
            r = json.loads(line)
            revision = revision or r['revision']
            if (r['job'] != job or r['revision'] != revision
                    or not re.fullmatch('[0-9a-f]{40}', revision)):
                raise ValueError
            if 'upload' in r:
                continue
            if len(r['targets']) > 1:
                if batch or commands or r['status'] != 0:
                    raise ValueError
                batch = r
                continue
            name, = r['targets']
            if re.fullmatch(r'git\+file://[^?]+\?rev=[0-9a-f]{40}&shallow=1#nixos', name):
                name = 'reference'
            elif name.startswith('.#'):
                name = name[2:]
            else:
                raise ValueError
            key = f'{job}/{name}'
            if key in commands or not (key in TARGETS or key in TOOLS or key in OPTIONAL):
                raise ValueError
            if r['status'] != 0:
                self.problems.append(self.link(key, key) + ' failed')
                continue
            target, = outputs(r)
            commands[key] = Command(*costs(r), outcome(target), derivation(target['drv']))
            self.modern |= any(row.get('target') is True for row in r['rows'])
        if batch:
            # Early GPU jobs built clients and tools together, then queried
            # each local output. Match by drv (not activity order); never split
            # the shared transfer or count those local queries as fresh hits.
            resolved = {derivation(row['drv']): outcome(row) for row in outputs(batch)}
            if len(resolved) != len(batch['targets']):
                raise ValueError
            for name in batch['targets']:
                cmd = commands[f"{job}/{name.removeprefix('.#')}"]
                if cmd.result != 'L':
                    raise ValueError
                cmd.result = resolved.pop(cmd.drv)
            self.grouped[job] = Work(*costs(batch))
        self.revision = revision
        self.commands.update(commands)

    def missing(self):
        return (set(TARGETS) | (TOOLS if self.modern else set())) - self.commands.keys()

    def coverage(self):
        if self.skipped:
            return 'jobs skipped'
        missing = self.missing()
        if not self.commands:
            return 'missing telemetry'
        if missing:
            return 'missing ' + ', '.join(self.link(k, k) for k in sorted(missing))
        if self.grouped:
            return 'complete (grouped, totals only for shared costs)'
        return 'complete' if self.modern else 'complete (legacy)'


def changed_inputs(sample):
    # PR artifacts refer to the tested merge, not the branch tip listed by
    # Actions. Only use that diff if GitHub confirms the corresponding head.
    commit = get(f'commits/{sample.revision}')
    parents = [p['sha'] for p in commit['parents']]
    if not sample.master and (len(parents) != 2 or parents[1] != sample.run['head_sha']):
        sample.problems.append('merge diff unavailable')
        return
    sample.parent = parents[0]
    categories = [('pins', r'(.*/)?(flake.lock|Cargo.lock|rust-toolchain.toml)$'),
                  ('Nix', r'nix/|.*\.nix$'), ('CI', r'\.github/|scripts/nix-'),
                  ('Rust', r'engine/rust/'), ('shaders', r'engine/shaders/'),
                  ('engine', r'engine/|common/'), ('gamecode', r'gamecode/'),
                  ('tools', r'tools/|utils/'), ('docs', r'docs/|.*\.md$')]
    groups = {next((label for label, pattern in categories if re.match(pattern, f['filename'])), 'other')
              for f in commit['files']}
    if len(commit['files']) >= 300:
        groups.add('possibly truncated')
    sample.inputs = f"[{', '.join(sorted(groups)) or 'empty'}]({URL}/commit/{sample.revision})"


def collect(run, directory=None):
    sample = Sample(run)
    if directory is not None:
        sample.revision = os.environ['GITHUB_SHA']
    elif sample.master:
        sample.revision = run['head_sha']
    root = f"actions/runs/{run['id']}"
    try:
        jobs = get(f"{root}/attempts/{run['run_attempt']}/jobs?per_page=100")['jobs']
        by_name = {j['name']: j for j in jobs}
        if not sample.master and all(by_name.get(name, {}).get('conclusion') == 'skipped'
                                     for name in JOBS.values()):
            sample.skipped = True
            return sample
        sample.links = {job: f"{URL}/{root}/job/{by_name[name]['id']}"
                        for job, name in JOBS.items() if name in by_name}
    except subprocess.SubprocessError:
        sample.problems.append('job links unavailable')
    if directory is None:
        try:
            artifacts = {a['name']: a for a in get(f'{root}/artifacts?per_page=100')['artifacts']}
        except subprocess.SubprocessError:
            sample.problems.append('artifact list unavailable')
            return sample
    for job in JOBS:
        try:
            if directory is not None:
                path = directory / f'nix-{job}.jsonl'
                if not path.is_file() or path.is_symlink():
                    continue
                with path.open('rb') as stream:
                    data = stream.read(LIMIT + 1)
            else:
                artifact = artifacts.get(f"nix-reuse-{run['run_attempt']}-{job}")
                if not artifact:
                    continue
                data = archive_data(artifact, job)
            sample.load(job, data)
        except (OSError, subprocess.SubprocessError, BadZipFile, zlib.error, RecursionError,
                ValueError, TypeError, KeyError, AttributeError, NotImplementedError):
            sample.problems.append(sample.link(job, job) + ' invalid or unavailable')
    if sample.commands:
        try:
            changed_inputs(sample)
        except subprocess.SubprocessError:
            sample.problems.append('commit diff unavailable')
    return sample


def collect_first(run):
    return collect(get(f"actions/runs/{run['id']}/attempts/1"))


def recent(directory, workers):
    # The two completed-run lists and the live run are independent. Keep
    # discovery and collection in the same pool to bound concurrent gh calls.
    current = None
    if directory is not None:
        current = workers.submit(get, f"actions/runs/{os.environ['GITHUB_RUN_ID']}")
    pages = {}
    for event in ('push', 'pull_request'):
        query = f'event={event}&status=completed&per_page=15'
        if event == 'push':
            query += '&branch=master'
        pages[event] = workers.submit(get, f'actions/workflows/ci.yml/runs?{query}')

    samples = []
    if current is not None:
        current = current.result()
    for event, page in pages.items():
        runs = page.result()['workflow_runs']
        if current and current['event'] == event:
            runs.insert(0, current)
        seen = set()
        for run in runs:
            if run['head_sha'] in seen:
                continue
            seen.add(run['head_sha'])
            # Never silently replace a cold first attempt with a warm rerun.
            if run['run_attempt'] > 1:
                samples.append(workers.submit(collect_first, run))
            samples.append(workers.submit(collect, run, directory if run is current else None))
            if len(seen) == WINDOW:
                break
    return [sample.result() for sample in samples]


def compare(directory, with_transfers):
    with ThreadPoolExecutor(max_workers=8) as workers:
        if with_transfers:
            # Reserve one reader for the independent log report. Only the
            # parent writes Markdown, in order, even if history fails.
            command = [sys.executable, '-I', Path(__file__).with_name('ci-transfer.py')]
            transfer = workers.submit(subprocess.run, command, stdout=subprocess.PIPE, text=True)
        try:
            report(recent(directory, workers))
        except (FileNotFoundError, subprocess.SubprocessError):
            print('### Nix reuse history unavailable\n\nCheck gh access to CI runs (actions:read, contents:read).')
        finally:
            if with_transfers:
                result = transfer.result()
                print(result.stdout, end='')
                result.check_returncode()


def duplicates(commands):
    # Match nix-ci.py: first build per job per drv, charge later jobs only.
    seen = {}
    repeated = Counter()
    for _, drv, seconds, key in sorted((*build, key) for key, cmd in commands.items() for build in cmd.builds):
        jobs = seen.setdefault(drv, set())
        job = key.split('/')[0]
        if jobs and job not in jobs:
            repeated[key] += seconds
        jobs.add(job)
    return repeated


def regressions(masters):
    if (len(masters) < WINDOW or any(s.problems or s.missing() or s.grouped for s in masters)
            or any(a.parent != b.revision for a, b in zip(masters, masters[1:]))):
        return ['Insufficient data: need five complete consecutive master first attempts.']
    common = sorted(set.intersection(*(set(s.commands) for s in masters)))
    project = [key for key in common if key not in TOOLS]
    repeated = [duplicates({k: s.commands[k] for k in common}) for s in masters]
    alerts = []

    def check(key, metric, values, worse, unit):
        base = median(values[2:])
        if all(worse(v, base) for v in values[:2]):
            details = ', '.join(s.link(key, f'{v:.1f}') for s, v in zip(masters[:2], values))
            alerts.append(f'**{key or "Overall"}: {metric}** {base:.1f} → {details} {unit}')

    for key in ['', *common]:
        targets = [key] if key else common
        if key not in TOOLS:
            measured = [key] if key else project
            hits = [100 * sum(s.commands[k].result == 'C' for k in measured) / len(measured)
                    for s in masters]
            check(key, 'Cachix drop', hits, lambda x, b: round(b - x, 6) >= 20, '%')
        downloads = [sum(s.commands[k].download for k in targets) / MIB for s in masters]
        check(key, 'download growth', downloads, lambda x, b: x >= 1.25 * b and x - b >= 25, 'MiB')
        seconds = [sum(cost[k] for k in targets) for cost in repeated]
        check(key, 'duplicate work', seconds, lambda x, b: x - b >= 10, 's')
        if not key:
            baseline = (f'Prior three medians: {median(hits[2:]):.1f}% Cachix, '
                        f'{median(downloads[2:]):.1f} MiB, {median(seconds[2:]):.1f} repeated s.')
    return [baseline] + (alerts or ['No sustained change above threshold.'])


def report(samples):
    masters = [s for s in samples if s.master and s.first]
    print('### Nix reuse across commits (advisory)\n')
    print('Newest first. Latest five distinct heads per event; reruns shown separately. '
          'Two newest master first attempts vs median of prior three, overall and by common target: '
          'project Cachix share down ≥20 points, downloads up ≥25% and ≥25 MiB, '
          'or repeated builds up ≥10 s on **both**. PRs never set the baseline.\n')
    for message in regressions(masters):
        print('- ' + message)
    print('\n|CI attempt|Changed inputs|Coverage|Targets|C/O/L/B|Downloaded bytes|Σ command s|Repeated build s|Workflow s|')
    print('|---|---|---|---:|---:|---:|---:|---:|---:|')
    for sample in samples:
        run = sample.run
        wall = 'running'
        if run['status'] == 'completed':
            elapsed = datetime.fromisoformat(run['updated_at']) - datetime.fromisoformat(run['run_started_at'])
            wall = int(elapsed.total_seconds())
        coverage = '; '.join([sample.coverage(), *sample.problems])
        commands = sample.commands
        work = commands | sample.grouped if sample.grouped else commands
        counts = Counter(c.result for c in commands.values())
        totals = '/'.join(str(counts[k]) for k in 'COLB')
        numbers = '—|—|—|—' if not commands else (
            f'{totals}|{sum(c.download for c in work.values()):,}|{sum(c.seconds for c in work.values()):.3f}|'
            f'{sum(duplicates(work).values()):.2f}')
        print(f'|{sample.label}|{sample.inputs}|{coverage}|{len(commands)}|{numbers}|{wall}|')
    print('\nBytes include dependencies and metadata. Times cover successful commands only; '
          'repeated derivation-seconds across jobs can overlap. Workflow time is start to last update. '
          'Legacy runs did not measure validation tools.\n')
    print('C = hexenwail Cachix, O = other substitute, L = local, B = build. '
          'Builds vs the first parent’s measured target: **Δ** changed drv, **=** identical, **?** unknown. '
          'Changed input groups describe the commit, not necessarily the cause. Cells link to jobs.\n')
    parents = {s.revision: s.commands for s in masters}
    for master in (True, False):
        group = [s for s in samples if s.master == master and s.commands]
        if not group:
            continue
        print('|Job/target|First attempts C/O/L/B|' + '|'.join(s.label for s in group) + '|')
        print('|---|---:|' + '---:|' * len(group))
        for key in TARGETS + sorted(TOOLS | OPTIONAL):
            if not any(key in s.commands for s in group):
                continue
            counts = Counter()
            cells = []
            for s in group:
                cmd = s.commands.get(key)
                if not cmd:
                    cells.append('—')
                    continue
                text = cmd.result
                if s.first:
                    counts[text] += 1
                if text == 'B':
                    prior = parents.get(s.parent, {}).get(key)
                    text += '?' if not prior else '=' if prior.drv == cmd.drv else 'Δ'
                cells.append(s.link(key, text))
            totals = '/'.join(str(counts[k]) for k in 'COLB')
            print(f'|{key}|{totals}|' + '|'.join(cells) + '|')
        print()


def warm_report(samples):
    """First ten complete warm runs, in chronological order, not the fastest ten."""
    times = []
    for s in samples:
        r = s.run
        if not s.master or not s.first or r['head_branch'] != 'master':
            reason = 'not a master first attempt'
        elif r['status'] != 'completed' or r['conclusion'] != 'success':
            reason = r['conclusion'] or r['status']
        elif s.problems or s.missing() or not s.modern:
            reason = 'incomplete telemetry'
        elif any(cmd.result == 'B' for key, cmd in s.commands.items() if key not in TOOLS):
            reason = 'project build'
        else:
            seconds = (datetime.fromisoformat(r['updated_at']) -
                       datetime.fromisoformat(r['created_at'])).total_seconds()
            times.append(seconds)
            reason = f'{seconds:g}s'
        print(f'- {s.label}: {reason}')
        if len(times) == 10:
            p90 = sorted(times)[8]
            print(f'\nMedian {median(times):g}s; nearest-rank p90 {p90:g}s; '
                  f'{"PASS" if p90 < 180 else "MISS"} (target <180s).')
            return
    print(f'\n{len(times)}/10 warm runs; insufficient data.')


def warm_window(first, last):
    runs = []
    page = 1
    while True:
        batch = get('actions/workflows/ci.yml/runs?branch=master&event=push'
                    f'&per_page=100&page={page}')['workflow_runs']
        runs.extend(r for r in batch if first <= r['id'] <= last)
        if not batch or batch[-1]['id'] <= first:
            break
        page += 1
    for run in reversed(runs):
        if run['run_attempt'] > 1:
            run = get(f"actions/runs/{run['id']}/attempts/1")
        yield collect(run) if run['conclusion'] == 'success' else Sample(run)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', nargs='?', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--with-transfers', action='store_true',
                      help='also report WebAssembly and Flatpak transfers for the current CI attempt')
    mode.add_argument('--warm-window', nargs=2, type=int, metavar=('FIRST_RUN_ID', 'LAST_RUN_ID'),
                      help='audit ten warm master first attempts in an inclusive CI run range')
    args = parser.parse_args()
    if args.warm_window:
        warm_report(warm_window(*args.warm_window))
        raise SystemExit
    compare(args.directory, args.with_transfers)

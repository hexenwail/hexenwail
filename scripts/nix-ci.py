#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure named CI package builds; report one runner or merged nix-*.jsonl artifacts.

RUNNER_TEMP=/tmp/run GITHUB_JOB=native python3 scripts/nix-ci.py build .#nixos --no-link
python3 scripts/nix-ci.py report /tmp/run

Only the requested package builds are timed, not setup, dev shells or smoke tests.
Nix --json identifies requested outputs (including already-valid paths). The
internal-json activity stream also sees dependencies, including parallel builds.
"""
import argparse
from collections import defaultdict
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlsplit


# nix/util/logging.hh: activity and result tags are separate namespaces.
COPY_PATH, FILE_TRANSFER, BUILD = 100, 101, 105
BUILD_LOG, PROGRESS, POST_BUILD_LOG = 101, 105, 107
PROJECT = re.compile(r'/nix/store/[^-]+-(hexenwail|jshexen2-hcc|sdl3-shadercross|drmingw-runtime|mesa|vulkan-validation-layers)-')


def save(record):
    job = os.environ['GITHUB_JOB']
    with (Path(os.environ['RUNNER_TEMP']) / f'nix-{job}.jsonl').open('a') as f:
        print(json.dumps(dict(job=job, revision=os.environ.get('GITHUB_SHA'), **record)), file=f)


class Activities:
    def __init__(self):
        self.active = {}
        self.rows = []
        self.download = self.nar = 0

    def event(self, event, now):
        action = event['action']
        key = event.get('id')
        kind = event.get('type')
        fields = event.get('fields', [])
        if action == 'msg':
            print(event['msg'], file=sys.stderr)
        elif action == 'start':
            if event['level'] <= 3 and event['text']:
                print(event['text'], file=sys.stderr)
            if kind in (BUILD, COPY_PATH, FILE_TRANSFER):
                self.active[key] = dict(kind=kind, fields=fields, start=now, done=0)
        elif action == 'result':
            if kind in (BUILD_LOG, POST_BUILD_LOG):
                print(fields[0], file=sys.stderr)
            elif kind == PROGRESS and key in self.active:
                # Progress is cumulative, not a stream of increments.
                self.active[key]['done'] = fields[0]
        elif action == 'stop' and key in self.active:
            activity = self.active.pop(key)
            kind, fields = activity['kind'], activity['fields']
            if kind == FILE_TRANSFER:
                self.download += activity['done']
                return
            if kind == COPY_PATH:
                self.nar += activity['done']
            if PROJECT.match(fields[0]):
                row = dict(start=activity['start'], seconds=round(now - activity['start'], 3))
                if kind == BUILD:
                    row.update(kind='build', drv=fields[0])
                else:
                    row.update(kind='substitute', path=fields[0], nar=activity['done'],
                               cache=urlsplit(fields[1]).hostname or 'store')
                self.rows.append(row)

    def resolve(self, outputs):
        # If substitution failed and Nix fell back, the build wins. Do not
        # infer reuse from a missing output or from a failed command.
        builds = {r['drv']: r for r in self.rows if r['kind'] == 'build'}
        copies = {r['path']: r for r in self.rows if r['kind'] == 'substitute'}
        for output in outputs:
            drv = output['drvPath']
            path = output['outputs']['out']
            row = builds.get(drv) or copies.get(path)
            if drv in builds and path in copies:
                copies[path]['kind'] = 'failed substitution'
            if not row:
                row = dict(kind='local', seconds=0)
                self.rows.append(row)
            row.update(drv=drv, path=path, target=True)


def build(args):
    cmd = ['nix', 'build', '--json', '--log-format', 'internal-json', '--print-build-logs']
    if args.no_link:
        cmd.append('--no-link')
    if args.out_link:
        cmd.extend(['-o', args.out_link])
    activities = Activities()
    start = time.time()
    # Drain logs as emitted (for timings and diagnostics); reserve stdout for
    # path substitutions like `utils=$(... --print-out-paths)`.
    with tempfile.TemporaryFile() as result:
        with subprocess.Popen(cmd + args.targets, stdout=result, stderr=subprocess.PIPE,
                              text=True, errors='replace') as proc:
            for line in proc.stderr:
                if line.startswith('@nix '):
                    activities.event(json.loads(line[5:]), time.time())
                else:
                    sys.stderr.write(line)
        seconds = round(time.time() - start, 3)
        if not proc.returncode:
            result.seek(0)
            outputs = json.load(result)
            activities.resolve(outputs)
            if args.print_out_paths:
                for output in outputs:
                    print(output['outputs']['out'])
    save(dict(start=start, seconds=seconds, targets=args.targets, status=proc.returncode,
              download=activities.download, nar=activities.nar, rows=activities.rows))
    return proc.returncode


def push():
    # Only the post-build hook supplies paths, not a store scan or a flake
    # enumeration. This includes build-only inputs such as Rust archives.
    queue = Path(os.environ['RUNNER_TEMP']) / 'cachix-built'
    paths = queue.read_text().split()
    measured = queue.with_name(f"nix-{os.environ['GITHUB_JOB']}.jsonl")
    if measured.exists():
        # An ignored/failed hook must not turn into a misleading "all cached".
        built = {row['path'] for line in measured.read_text().splitlines()
                 for row in json.loads(line)['rows'] if row['kind'] == 'build' and 'path' in row}
        if built.difference(paths):
            sys.exit('Nix post-build hook missed locally built outputs')
    if not paths:
        print('Cachix: no new builds to upload.')
        return
    start = time.time()
    proc = subprocess.run(['timeout', '90s', 'cachix', 'push', 'hexenwail'],
                          input='\n'.join(paths), stderr=subprocess.PIPE, text=True)
    end = time.time()
    sys.stderr.write(proc.stderr)
    if proc.returncode:
        return proc.returncode
    # Noninteractive cachix prints one Pushing line per missing path. Count
    # the uncompressed NAR once even when the client retried an upload.
    sent = sorted(set(re.findall(r'Pushing (/nix/store/\S+)', proc.stderr)))
    nar = 0
    if sent:
        info = subprocess.check_output(['nix', 'path-info', '--json', *sent])
        nar = sum(p['narSize'] for p in json.loads(info).values())
    save(dict(upload=end, seconds=round(end - start, 3), paths=sent, nar=nar))


def utc(seconds):
    return datetime.fromtimestamp(seconds, timezone.utc).strftime('%H:%M:%S')


def report(directory):
    records = [json.loads(line) for path in sorted(directory.glob('nix-*.jsonl'))
               for line in path.read_text().splitlines()]
    if not records:
        return
    print('### Nix package reuse\n')
    builds = defaultdict(dict)
    print('|Job|UTC|Named targets|Command s|Downloaded MiB|Copied NAR MiB|')
    print('|---|---|---|---:|---:|---:|')
    for r in records:
        if 'upload' in r:
            continue
        targets = ', '.join(t[2:] if t.startswith('.#') else t.split('#')[-1] + ' (reference)'
                            for t in r['targets'])
        if r['status']:
            targets += ' (failed)'
        print(f"|{r['job']}|{utc(r['start'])}|{targets}|{r['seconds']:.2f}|"
              f"{r['download']/2**20:.2f}|{r['nar']/2**20:.2f}|")
    print('\nDownloads include metadata and dependencies. NAR sizes are uncompressed.\n')
    for r in records:
        if 'upload' in r:
            print(f"- {r['job']}: Cachix push completed by {utc(r['upload'])} UTC "
                  f"({r['seconds']:.2f} s; {len(r['paths'])} uploads, {r['nar']/2**20:.2f} MiB NAR).")
    print('\n|Job|UTC|Project derivation or output|Result|Activity s|')
    print('|---|---|---|---|---:|')
    for r in records:
        for row in r.get('rows', []):
            path = Path(row.get('drv') or row['path']).name
            kind = row['kind']
            if kind == 'build' and not r['status']:
                builds[path].setdefault(r['job'], row)
            if 'cache' in row:
                kind += ' ' + row['cache']
            if r['status']:
                kind += ' (attempt)'
            print(f"|{r['job']}|{utc(row.get('start', r['start']))}|`{path}`|{kind}|{row['seconds']:.2f}|")
    print('\n**Duplicate builds** (same derivation across successful commands):\n')
    extra = 0
    for drv, jobs in builds.items():
        if len(jobs) > 1:
            ordered = sorted(jobs, key=lambda j: jobs[j]['start'])
            cost = sum(jobs[j]['seconds'] for j in ordered[1:])
            print(f"- `{drv}`: {', '.join(ordered)}; {cost:.2f} repeated build s.")
            extra += cost
    print(f'\n{extra:.2f} repeated derivation-seconds after the first start per path; '
          'not wall time saved. Parallel activities overlap; local reuse has no build activity.')


def named_target(value):
    name = value.rpartition('#')[2]
    if '#' not in value or not re.fullmatch(r'[\w-]+', name) or name == 'demodata':
        raise argparse.ArgumentTypeError('expected a named, distributable CI target')
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    compile_cmd = commands.add_parser('build')
    compile_cmd.add_argument('targets', nargs='+', type=named_target)
    links = compile_cmd.add_mutually_exclusive_group()
    links.add_argument('--no-link', action='store_true')
    links.add_argument('-o', '--out-link')
    compile_cmd.add_argument('--print-out-paths', action='store_true')
    commands.add_parser('push')
    commands.add_parser('report').add_argument('directory', type=Path)
    args = parser.parse_args()
    if args.command == 'build':
        return build(args)
    if args.command == 'push':
        return push()
    report(args.directory)


if __name__ == '__main__':
    sys.exit(main())

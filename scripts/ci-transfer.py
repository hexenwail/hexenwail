#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Summarize finished CI (or Pages) jobs in the current Actions attempt."""
import argparse
from dataclasses import dataclass
from datetime import datetime
import json
import os
import re
import subprocess
import tempfile


WASM = {
    'cache-emsdk': 'SDK + ports archive', 'install-emsdk': 'SDK install/activate',
    'install-rust': 'Rust toolchain + target', 'sdl3': 'SDL3 port (inside SDK)',
    'webgl2': 'WebGL2 build + size check', 'software': 'Software build',
}
FLATPAK = {
    'restore': 'Runtime + SDK archive', 'apt': 'Builder install',
    'install': 'Runtime + SDK install/update', 'builder': 'Builder dependency archive',
    'fluidsynth': 'FluidSynth', 'opusfile': 'opusfile', 'libxmp': 'libxmp',
    'timgm6mb-soundfont': 'SoundFont', 'rust-deps': 'Rust dependencies',
    'hexenwail': 'Engine module',
}
ARCHIVES = {'cache-emsdk', 'restore', 'builder'}
JOBS = {'PWA / WebAssembly': WASM, 'flatpak': FLATPAK}


@dataclass
class Phase:
    result: str = 'missing'
    seconds: float | None = None
    size: int | None = None
    download: float | None = None


def elapsed(start, end):
    if start and end:
        return (datetime.fromisoformat(end) - datetime.fromisoformat(start)).total_seconds()


def parse(lines, labels):
    """Use runner step ids, not shell source echoed in log headers or cache keys."""
    phases = {key: Phase() for key in labels}
    step = module = started = downloading = None
    audio = 'audio dep reuse missing'
    for line in lines:
        stamp, _, text = line.rstrip().partition(' ')
        if not stamp.endswith('Z'):
            continue
        if match := re.fullmatch(r'##\[start-action .*;id=__self\.([\w-]+)\]', text):
            step = match[1]
            downloading = None
        elif match := re.fullmatch(r'##\[end-action id=__self\.([\w-]+);outcome=(\w+);'
                                   r'conclusion=\w+;duration_ms=(\d+)\]', text):
            if step == match[1] and step in phases:
                phase = phases[step]
                if match[2] != 'success' or step not in ARCHIVES | {'sdl3'}:
                    phase.result = match[2]
                if match[2] != 'skipped':
                    phase.seconds = int(match[3]) / 1000
            step = None
        elif text.startswith('##[group]Run flatpak/flatpak-github-actions/flatpak-builder@'):
            step, started, downloading = 'builder', stamp, None
        elif step in ARCHIVES and step in phases:
            # End the builder restore before the first build command. In
            # particular, don't mistake a later upload for a download.
            phase = phases[step]
            if text.startswith(('Cache hit for:', 'Cache hit for restore-key:')):
                downloading = stamp
            elif match := re.fullmatch(r'Cache Size: .* \((\d+) B\)', text):
                phase.size = int(match[1])
                phase.download = elapsed(downloading, stamp)
            elif text.startswith(('Cache restored from key:', 'Restored cache with key:')):
                phase.result = 'hit'
            elif text.startswith(('Cache not found for input keys:', 'No cache was found')):
                if downloading or phase.size is not None:
                    phase.result = 'restore failed'
                else:
                    phase.result, phase.size = 'miss', 0
            if step == 'builder' and (phase.result != 'missing' or text == 'Building the flatpak...'):
                phase.seconds = elapsed(started, stamp)
                step = None
        elif step == 'install' and text == 'Runtime cache discarded':
            phases['restore'].result = 'discarded'
        elif step == 'sdl3' and text in ('SDL3 port: hit', 'SDL3 port: miss'):
            phases['sdl3'].result = 'hit' if text.endswith('hit') else 'miss + build'
        elif labels is FLATPAK:
            # The archive may match only a prefix. flatpak-builder decides
            # independently which modules are actually reusable.
            if match := re.fullmatch(r'Cache hit for ([\w-]+), skipping build', text):
                if match[1] in phases:
                    phases[match[1]].result = 'hit'
            elif match := re.match(r'Building module ([\w-]+) in ', text):
                module, started = match[1], stamp
            elif module and text == f'Committing stage build-{module} to cache':
                if module in phases:
                    phase = phases[module]
                    phase.seconds = elapsed(started, stamp)
                    phase.result = 'miss + built'
                    if module == 'hexenwail':
                        phase.result += f'; {audio}'
                        # Subsequent verification builds are not the package.
                        break
                module = None
            elif module == 'hexenwail':
                if match := re.match(r'\s*Compiling ([\w-]+) v\d', text):
                    if match[1] not in ('engine-rs', 'engine-audio'):
                        audio = 'audio deps rebuilt'
                    elif match[1] == 'engine-audio' and audio != 'audio deps rebuilt':
                        audio = 'registry crates reused'
    return phases


def seconds(value):
    return 'missing' if value is None else f'{value:.3f}'


def table(labels, phases):
    print('|Phase|Result|Cache bytes in|Download s|Phase s|')
    print('|---|---|---:|---:|---:|')
    for key, label in labels.items():
        phase = phases[key]
        size = download = '—'
        if key in ARCHIVES:
            size = 'missing' if phase.size is None else f'{phase.size:,}'
            if phase.size != 0:
                download = seconds(phase.download)
        duration = seconds(phase.seconds)
        if phase.result == 'skipped' or (phase.result == 'hit' and key not in ARCHIVES | {'sdl3'}):
            duration = '—'
        print(f'|{label}|{phase.result}|{size}|{download}|{duration}|')


def report(run, attempt, pages=False):
    repo = os.environ['GITHUB_REPOSITORY']
    api = ['gh', 'api']
    print(f'### Cache transfer · attempt {attempt}' + (' (rerun)' if attempt > 1 else ''))
    print('\nCompressed Actions cache downloads only, not installed size, uploads or upstream fetches. '
          'Download spans cache hit to archive size; restore includes extraction. '
          'Other times are build or setup spans, not additive workflow time. — = not applicable.\n')
    try:
        data = subprocess.check_output(api + [f'repos/{repo}/actions/runs/{run}/attempts/{attempt}/jobs?per_page=100'],
                                       timeout=20)
        jobs = {j['name']: j for j in json.loads(data)['jobs']}
        # New gh rejects ANSI in build logs even when stdout isn't a terminal.
        if b'--allow-escape-sequences' in subprocess.check_output(api + ['--help'], timeout=5):
            api.append('--allow-escape-sequences')
    except (OSError, subprocess.SubprocessError, ValueError):
        print('Missing job telemetry. Check Actions read access.')
        return

    for name, labels in ({'build': WASM} if pages else JOBS).items():
        title = 'Pages / WebAssembly' if pages else name
        job = jobs.get(name)
        if not job or job['status'] != 'completed':
            print(f'#### {title}: missing this attempt\n')
            continue
        job_id = job['id']
        url = f'https://github.com/{repo}/actions/runs/{run}/job/{job_id}'
        status = job['conclusion']
        print(f'#### [{title}]({url}): {status}\n')
        if status == 'skipped':
            if labels is WASM and os.environ.get('GITHUB_EVENT_NAME') == 'push':
                print('See the Pages PWA run for the master WebAssembly build.\n')
            continue
        try:
            # Never print raw logs or PR-controlled cache keys into Markdown.
            with tempfile.TemporaryFile(mode='w+', encoding='utf-8', errors='replace') as log:
                subprocess.run(api + [f'repos/{repo}/actions/jobs/{job_id}/logs'],
                               check=True, stdout=log, timeout=30)
                log.seek(0)
                table(labels, parse(log, labels))
        except (OSError, subprocess.SubprocessError, ValueError):
            print('Missing or unreadable job log.')
        print()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pages', action='store_true', help='report the Pages build instead of CI')
    report(int(os.environ['GITHUB_RUN_ID']), int(os.environ['GITHUB_RUN_ATTEMPT']), parser.parse_args().pages)

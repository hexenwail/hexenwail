#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Report proposed CI job selection from a depth-2 checkout of the PR merge."""
import os
import re
import subprocess


# Reviewed prose only, not a *.md or docs/** rule. Tests read USAGE.md,
# docs/SDL_GPU_PLAN.md and docs/particles; security and release jobs also
# consume files under docs/. New paths need review before joining this set.
PROSE = {
    b'CONTRIBUTING.md', b'README.md', b'SECURITY.md',
    b'docs/BACKLOG.md', b'docs/BUNDLED_GAMECODE.md', b'docs/COMPILE',
    b'docs/DEMO_CONFIG.md', b'docs/ENGINE_DETECTION.md', b'docs/GAMECODE.md',
    b'docs/HW_GAMECODE_AUDIT.md', b'docs/INDEX.md', b'docs/MODDING_TICKRATE.md',
    b'docs/MODELPIMP.md', b'docs/MODS_CORPUS.md', b'docs/PWA.md',
    b'docs/README', b'docs/README.music', b'docs/UNIFIED_BINARY.md',
    b'docs/WEBGL_RENDERER.md', b'docs/design/realtime-lighting.md',
    b'docs/rust-harness-retirement.md', b'docs/web/ARCHITECTURE.md',
    b'docs/web/SOFTWARE_RENDERER.md',
}
HEAVY = '`build`, `cross`, `gpu-validation`, `flatpak`, `pwa`'


def plan():
    if (os.getenv('GITHUB_EVENT_NAME') != 'pull_request'
            or os.getenv('GITHUB_BASE_REF') != 'master'
            or not re.fullmatch(r'refs/pull/[0-9]+/merge', os.getenv('GITHUB_REF', ''))):
        return True, 'Not a pull request merge into master.'

    try:
        merge = subprocess.check_output(['git', 'rev-list', '--parents', '-1', 'HEAD'], text=True).split()
        if len(merge) != 3 or merge[0] != os.getenv('GITHUB_SHA'):
            return True, 'Expected merge commit or parents unavailable.'
        # Compare what CI builds to the base, not the two parents to each
        # other: the latter also sees unrelated changes made on master.
        # Expose both ends of moves, including code renamed into docs.
        diff = subprocess.check_output([
            'git', 'diff', '--raw', '-z', '--no-renames', '--ignore-submodules=none',
            merge[1], merge[0], '--',
        ])
    except (OSError, subprocess.CalledProcessError):
        return True, 'Could not inspect the local merge diff.'

    if not diff:
        return True, 'Empty merge diff.'
    # --raw -z gives alternating metadata and literal filename fields. Only
    # ordinary non-executable files qualify, never symlinks or gitlinks.
    fields = diff.split(b'\0')
    count = len(fields) // 2
    for i in range(0, len(fields) - 1, 2):
        if (fields[i + 1] not in PROSE or not fields[i].startswith((
                b':100644 100644 ', b':000000 100644 ', b':100644 000000 '))):
            return True, f'{count} changed paths; not exclusively reviewed prose.'
    return False, f'{count} changed paths; reviewed prose only.'


def main():
    run_heavy, reason = plan()
    action = 'Keep normal event conditions for' if run_heavy else 'Would skip'
    summary = (f'### CI job selection (report only)\n\n{reason}\n\n'
               f'{action} {HEAVY}.\n\n'
               'Unchanged: `lint`, `compatibility`, `windows-sdl`.')
    print(summary)
    if output := os.getenv('GITHUB_OUTPUT'):
        with open(output, 'a') as f:
            print(f'run_heavy={str(run_heavy).lower()}', file=f)
    if step_summary := os.getenv('GITHUB_STEP_SUMMARY'):
        with open(step_summary, 'a') as f:
            print(summary, file=f)


if __name__ == '__main__':
    main()

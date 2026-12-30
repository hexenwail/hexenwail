#!/usr/bin/env python3
"""Linux user maintenance. Preview unless explicitly invoked with --apply."""
import argparse
import fcntl
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

DAY = 86400
GIB = 1024 ** 3


def git(path, *args):
    return subprocess.check_output(['git', '--no-optional-locks', '-C', path, *args])


def stale(path, days):
    cutoff = time.time() - days * DAY
    if path.lstat().st_mtime >= cutoff:
        return False
    with os.scandir(path) as entries:
        for entry in entries:
            if entry.is_dir(follow_symlinks=False):
                if not stale(Path(entry.path), days):
                    return False
            elif entry.stat(follow_symlinks=False).st_mtime >= cutoff:
                return False
    return True


def busy(path):
    prefix = os.fsencode(path) + b'/'
    for proc in Path('/proc').glob('[0-9]*'):
        try:
            if proc.name == str(os.getpid()) or proc.stat().st_uid != os.getuid():
                continue
            if prefix in (proc / 'cmdline').read_bytes().replace(b'\0', b'/'):
                return True
            for link in [proc / 'cwd', *(proc / 'fd').iterdir()]:
                try:
                    target = os.readlink(link)
                except FileNotFoundError:
                    continue
                if (os.fsencode(target) + b'/').startswith(prefix):
                    return True
            if prefix in (proc / 'environ').read_bytes().replace(b'\0', b'/'):
                return True
        except (FileNotFoundError, ProcessLookupError, PermissionError):
            # Processes can exit or restrict /proc access (e.g. keyrings).
            continue
    return False


def collect(root, apply):
    trees = root / '.worktrees'
    if trees.is_symlink():
        raise SystemExit('Refusing symlinked .worktrees')
    scratch = Path(os.environ.get('TMPDIR') or '/tmp').resolve()
    jobs = [p for p in scratch.glob(f'hexenwail-{os.getuid()}.????????')
            if not p.is_symlink() and p.is_dir() and p.stat().st_uid == os.getuid()
            and (p / '.lease').is_file()]
    paths = jobs + ([trees] if trees.exists() else [])
    if paths:
        usage = subprocess.check_output(['du', '-scB1', '--', *paths])
        size = int(usage.splitlines()[-1].split()[0])
        if size >= 5 * GIB:
            print(f'<4>WARNING: Hexenwail worktrees and scratch use {size / GIB:.1f} GiB', file=sys.stderr)
    for job in jobs:
        try:
            with (job / '.lease').open('rb') as lease:
                fcntl.flock(lease, fcntl.LOCK_EX | fcntl.LOCK_NB)
                if stale(job, 1) and not busy(job):
                    print('scratch:', job)
                    if apply:
                        shutil.rmtree(job)
        except (BlockingIOError, FileNotFoundError):
            continue

    records = git(root, 'worktree', 'list', '--porcelain', '-z').split(b'\0\0')
    for record in records:
        fields = dict(line.partition(b' ')[::2] for line in record.split(b'\0'))
        if b'locked' in fields or not fields.get(b'branch', b'').startswith(b'refs/heads/worktree-'):
            continue
        path = Path(os.fsdecode(fields[b'worktree']))
        if path.parent != trees or path.is_symlink() or not path.is_dir():
            continue
        if subprocess.run(['git', '-C', root, 'merge-base', '--is-ancestor',
                           fields[b'HEAD'], 'refs/remotes/origin/master']).returncode:
            continue
        meta = Path(os.fsdecode(git(path, 'rev-parse', '--absolute-git-dir').rstrip()))
        if not stale(meta, 2) or not stale(path, 2) or busy(path):
            continue
        if git(path, 'status', '--porcelain', '--ignored', '--untracked-files=normal'):
            continue
        if git(path, 'rev-parse', 'HEAD').strip() != fields[b'HEAD']:
            continue
        print('worktree:', path)
        if apply:
            git(root, 'worktree', 'remove', str(path))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--apply', action='store_true')
    args = parser.parse_args()
    main = git('.', 'worktree', 'list', '--porcelain', '-z').split(b'\0')[0]
    collect(Path(os.fsdecode(main.removeprefix(b'worktree '))), args.apply)

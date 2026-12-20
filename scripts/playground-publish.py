"""Publish a rolling, data-only playground branch, not a history of binaries."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


REF = 'refs/heads/playground'
LIMIT = 3


def git(*args, data=None):
    return subprocess.check_output(['git', *args], input=data, text=True).strip()


def snapshot(path, pr, sha, run):
    if not (0 < pr < 10**9 and run > 0 and re.fullmatch('[0-9a-f]{40}', sha)):
        raise ValueError('Invalid PR, run or commit')
    size = path.stat().st_size
    if not 12 < size <= 32 * 1024**2:
        raise ValueError('Invalid preview size')
    with path.open('rb') as stream:
        js_size = int.from_bytes(stream.read(4), 'little')
        stream.seek(4 + js_size)
        if not js_size or stream.read(8) != b'\0asm\x01\0\0\0':
            raise ValueError('Expected JS and a WebAssembly module')
        stream.seek(0)
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    current = dict(pr=pr, sha=sha, run=run, bytes=size, sha256=digest)
    builds = [current]
    blobs = {digest: git('hash-object', '-w', '--no-filters', str(path))}

    # Read only our manifest and named blobs. Never check out the data
    # branch. Refuse to clobber an unrelated branch or race another push.
    old = git('ls-remote', '--heads', 'origin', REF).split('\t')[0]
    if old:
        git('fetch', '--depth=1', '--no-tags', 'origin', REF)
        previous = json.loads(git('show', f'{old}:builds.json'))
        for build in previous:
            if len(builds) == LIMIT:
                break
            if build['pr'] == pr:
                continue
            key = build['sha256']
            if not re.fullmatch('[0-9a-f]{64}', key):
                raise ValueError('Invalid previous playground manifest')
            blobs[key] = git('rev-parse', f'{old}:{key}.hwp')
            builds.append(build)

    manifest = git('hash-object', '-w', '--stdin', data=json.dumps(builds) + '\n')
    entries = [f'100644 blob {manifest}\tbuilds.json\n']
    entries.extend(f'100644 blob {oid}\t{key}.hwp\n' for key, oid in blobs.items())
    tree = git('mktree', data=''.join(entries))
    commit = git('-c', 'user.name=github-actions[bot]', '-c',
                 'user.email=41898282+github-actions[bot]@users.noreply.github.com',
                 'commit-tree', tree, '-m', f'Playground PR #{pr} at {sha}')
    git('push', f'--force-with-lease={REF}:{old}', 'origin', f'{commit}:{REF}')
    return digest


if __name__ == '__main__':
    pr, sha = int(os.environ['PR']), os.environ['HEAD_SHA']
    digest = snapshot(Path(sys.argv[1]), pr, sha, int(os.environ['GITHUB_RUN_ID']))
    with open(os.environ['GITHUB_STEP_SUMMARY'], 'a') as summary:
        print(f'PR #{pr} · head `{sha}` · SHA-256 `{digest}`\n\n'
              '[Play this build](https://hexenwail.github.io/development/#playground) '
              'once GitHub refreshes its cache. Match the PR and commit before playing. '
              'Only the three most recently previewed PRs are kept.', file=summary)

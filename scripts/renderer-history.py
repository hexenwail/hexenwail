"""Build public renderer history from master CI. Usage: renderer-history.py OUT

OUT is a dedicated directory, optionally seeded with the published history.json.
Only new image blobs and the updated index are written. No engine checkout needed.
"""
import argparse
import hashlib
import io
import json
import math
from pathlib import Path
import re
import subprocess
import zipfile
import zlib


REPO = 'hexenwail/hexenwail'
SCENES = ('synth1-room', 'synth2-spawn')
METRICS = ('fps', 'frame_ms', 'texture_mib_estimate', 'particle_ssbo_kib', 'live_textures')
LIMITS = ('channel_tolerance', 'frame_ms_pct', 'texture_mib_estimate_pct', 'particle_ssbo_kib_pct')
KEEP = 100


def api(path):
    return subprocess.check_output(['gh', 'api', f'repos/{REPO}/{path}'])


def candidates():
    # The repository artifact list includes PRs (even PRs from branches named
    # master). Filter before fetching metadata, then verify the actual CI run.
    latest = {}
    for page in range(1, 11):
        artifacts = json.loads(api('actions/artifacts?name=renderer-comparison'
                                   f'&per_page=100&page={page}'))['artifacts']
        for artifact in artifacts:
            origin = artifact['workflow_run']
            if (artifact['name'] != 'renderer-comparison' or artifact['expired'] or not origin
                    or origin['head_branch'] != 'master'
                    or origin['head_repository_id'] != origin['repository_id']):
                continue
            # Artifact IDs don't follow creation order. Prefer the latest
            # upload when CI was rerun, including across page boundaries.
            previous = latest.get(origin['id'])
            if not previous or artifact['created_at'] > previous['created_at']:
                latest[origin['id']] = artifact
        if len(artifacts) < 100 or len(latest) > KEEP:
            break
    return sorted(latest.values(), key=lambda a: a['created_at'], reverse=True)[:KEEP]


def master_run(origin):
    run = json.loads(api(f"actions/runs/{origin['id']}"))
    # Include failures: the comparison itself can have detected a regression.
    if (run['event'] == 'push' and run['head_branch'] == 'master'
            and run['path'] == '.github/workflows/ci.yml' and run['status'] == 'completed'
            and run['repository']['full_name'] == REPO and run['head_repository']
            and run['head_repository']['full_name'] == REPO and run['id'] == origin['id']
            and run['head_sha'] == origin['head_sha'] and re.fullmatch('[0-9a-f]{40}', run['head_sha'])):
        return run
    return None


def numbers(data, fields):
    result = {key: data[key] for key in fields}
    if not all(type(n) in (int, float) and math.isfinite(n) and n >= 0 for n in result.values()):
        raise ValueError('Invalid measurement')
    return result


def member(archive, name, limit):
    # Never extract the archive, use its paths on disk or publish its Markdown.
    info = archive.getinfo(name)
    if (info.file_size > limit or info.flag_bits & 1
            or info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)):
        raise ValueError('Unexpected archive member')
    return archive.read(info)


def comparison(archive, run, parent):
    report = json.loads(member(archive, 'comparison.json', 32768))
    if (report['benchmark'] != SCENES[0] or report['reference']['sha'] != parent
            or report['current']['sha'] != run['head_sha']):
        raise ValueError('Comparison does not match the CI commit pair')
    row = {'run': run['id'], 'date': run['created_at'], 'views': {},
           'thresholds': numbers(report['thresholds'], LIMITS)}
    for side in ('reference', 'current'):
        row[side] = numbers(report[side], METRICS)
        row[side]['sha'] = report[side]['sha']
    images = {}
    for scene in SCENES:
        view = report['views'][scene]
        score = view['psnr_db']
        if (type(view['passed']) is not bool or type(view['identical']) is not bool
                or view['identical'] != (score is None)):
            raise ValueError('Invalid view result')
        result = numbers(view, ('off_pixels',) if score is None else ('off_pixels', 'psnr_db'))
        result['passed'] = view['passed']
        row['views'][scene] = result
        for side in ('reference', 'current', 'diff'):
            png = member(archive, f'{scene}-{side}.png', 1024 * 1024)
            # Fixed 640x480, 8-bit RGB frames and grayscale difference maps.
            header = b'\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x02\x80\0\0\x01\xe0\x08'
            color = b'\0' if side == 'diff' else b'\x02'
            if not png.startswith(header + color + b'\0\0\0') or not png.endswith(b'IEND\xaeB`\x82'):
                raise ValueError('Invalid frame')
            digest = hashlib.sha256(png).hexdigest()
            images[digest] = png
            result[side] = digest
    return row, images


def collect(out):
    index = out / 'history.json'
    history = {r['run']: r for r in json.loads(index.read_text())} if index.exists() else {}
    updated = False
    for artifact in candidates():
        origin = artifact['workflow_run']
        previous = history.get(origin['id'])
        if previous and previous['artifact'] == artifact['id']:
            continue
        run = master_run(origin)
        if not run:
            continue
        if artifact['size_in_bytes'] > 8 * 1024 * 1024:
            raise ValueError('Oversized comparison artifact')
        archive = api(f"actions/artifacts/{artifact['id']}/zip")
        if 'sha256:' + hashlib.sha256(archive).hexdigest() != artifact['digest']:
            raise ValueError('Comparison artifact digest mismatch')
        parent = json.loads(api(f"git/commits/{run['head_sha']}"))['parents'][0]['sha']
        try:
            with zipfile.ZipFile(io.BytesIO(archive)) as bundle:
                row, images = comparison(bundle, run, parent)
        except (ValueError, KeyError, TypeError, OverflowError, RecursionError,
                zipfile.BadZipFile, zlib.error) as exc:
            # Failed captures can upload incomplete artifacts. Don't lose other runs.
            print(f"::warning::Skipping malformed comparison in run {run['id']} ({type(exc).__name__})")
            continue
        row['artifact'] = artifact['id']
        history[run['id']] = row
        directory = out / 'images'
        directory.mkdir(parents=True, exist_ok=True)
        for digest, png in images.items():
            path = directory / f'{digest}.png'
            if not path.exists():
                path.write_bytes(png)
        updated = True
        print(f"Collected renderer comparison for {run['head_sha']}")
    if updated:
        rows = sorted(history.values(), key=lambda r: (r['date'], r['run']), reverse=True)
        index.write_text(json.dumps(rows[:KEEP], allow_nan=False, separators=(',', ':')) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    collect(parser.parse_args().out)

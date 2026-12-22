#!/usr/bin/env python3
"""Compare desktop GL commits on one driver with one synthetic install.

  python3 tools/renderer_compare.py [--hardware] REF_SHA REF_ENGINE SHA ENGINE SYNTH_BASE OUT

Use gl-synth-smoke.sh's synth-base or generate it with mk-synth-testgame.py.
Default: llvmpipe (MESA defaults to the flake's Mesa). --hardware uses the host
EGL driver instead; set __EGL_VENDOR_LIBRARY_FILENAMES to select a vendor.
Linux VRAM snapshots use DRM fdinfo or nvidia-smi for the engine PID only.
OUT must be new; keep its top-level PNGs,
comparison.json and summary.md, not work/ (logs, caches and userdirs).
Visual threshold failures exit 1. Performance changes are advisory: compare
within a run, not absolute rates from different hosted runners.
"""
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from functools import partial
from pathlib import Path

import gl_gles_compare as gl


VIEWS = {view[0]: view for view in gl.VIEWS}
BENCH = 'synth1-room'
SCENES = (BENCH, 'synth2-spawn')
SAMPLES = 3
# Discard a full 360-degree sweep for shader/driver warmup. As in gpu-perf.sh,
# let host frames run between turns so per-frame work does not accumulate.
COMMANDS = ('vid_vsync 0', 'host_maxfps 0', gl.W10, 'imagelist __totals__',
            'timerefresh') + (gl.W10, 'timerefresh') * SAMPLES
LIMITS = {'min_psnr_db': gl.MIN_PSNR, 'channel_tolerance': gl.OFF_BY,
          'max_off_pixels': gl.MAX_OFF_PIXELS, 'frame_ms_pct': 20,
          'texture_mib_estimate_pct': 10, 'particle_ssbo_kib_pct': 10, 'driver_vram_bytes_pct': 10}


def drm_vram(records):
    # Kernel drm-usage-stats: duplicated descriptors share a client ID
    # within the device. Old amdgpu's drm-memory-vram aliases resident.
    clients = {}
    for text in records:
        client = re.search(r'^drm-client-id:\s*(\d+)', text, re.M)
        if not client:
            continue
        pci = re.search(r'^drm-pdev:\s*(\S+)', text, re.M)
        key = (pci[1] if pci else None, client[1])
        if key in clients:
            continue
        regions = re.findall(r'^drm-resident-(?:vram|local)\d*:\s*(\d+)[ \t]*(KiB|MiB)?$', text, re.M)
        if not regions:
            regions = re.findall(r'^drm-memory-vram:\s*(\d+)[ \t]*(KiB|MiB)?$', text, re.M)
        if regions:
            clients[key] = sum(int(n) * {'': 1, 'KiB': 1024, 'MiB': 1024**2}[unit]
                               for n, unit in regions)
    return sum(clients.values()) if clients else None


def fdinfo(pid):
    for path in Path(f'/proc/{pid}/fdinfo').glob('*'):
        try:
            yield path.read_text(errors='replace')
        except (FileNotFoundError, PermissionError):
            continue  # Closed in flight or inaccessible to this user.


def driver_memory(pid):
    resident = drm_vram(fdinfo(pid))
    if resident is not None:
        return resident, 'DRM resident VRAM'
    # --query-compute-apps excludes graphics clients. Never use device-wide
    # free/used counters: other jobs on the same GPU would skew the result.
    if shutil.which('nvidia-smi'):
        try:
            query = subprocess.run(['nvidia-smi', '-q', '-x'], capture_output=True, timeout=2)
        except subprocess.TimeoutExpired:
            return None, 'unavailable'
        if query.returncode == 0:
            sizes = []
            for gpu in ET.fromstring(query.stdout).findall('gpu'):
                value = gpu.findtext(f"processes/process_info[pid='{pid}']/used_memory", '')
                match = re.fullmatch(r'(\d+) MiB', value)
                if match:
                    sizes.append(int(match[1]))
            if sizes:
                return sum(sizes) * 1024**2, 'NVIDIA process memory'
    return None, 'unavailable'


def profile(result, args, env, log, userdir):
    # Measure after the timed frames, while the map is still loaded. Launch
    # directly so the queried PID belongs to the engine, not GNU timeout.
    ready = userdir / 'data1/vram-ready.cfg'
    deadline = time.monotonic() + 120
    with subprocess.Popen(args, env=env, stdout=log, stderr=subprocess.STDOUT) as process:
        try:
            while process.poll() is None and time.monotonic() < deadline:
                if ready.exists():
                    result['driver_vram_bytes'], result['memory_source'] = driver_memory(process.pid)
                    break
                time.sleep(0.05)
            return process.wait(timeout=max(0, deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            process.kill()
            return process.wait()


def measurements(text):
    turns = [float(v) for v in re.findall(r'seconds \(([0-9.]+) fps\)', text)]
    textures = re.search(r'of (\d+) textures listed; (\d+) texels,', text)
    particles = re.search(r'GPU particles: (?:SSBO ready \()?[0-9,]+ slots, ([0-9.]+) (KB|MiB)', text)
    if len(turns) != SAMPLES + 1 or min(turns) <= 0 or not textures or not particles:
        sys.exit('Missing or invalid timerefresh, imagelist or GPU particle data; see work/ logs')
    fps = statistics.median(turns[1:])
    return {'warmup_fps': turns[0], 'samples_fps': turns[1:], 'fps': fps,
            'frame_ms': 1000 / fps, 'live_textures': int(textures[1]),
            'texture_mib_estimate': int(textures[2]) * 4 / (1024 * 1024),
            'particle_ssbo_kib': round(float(particles[1]) * (1024 if particles[2] == 'MiB' else 1))}


def capture(side, sha, engine, base, out, mesa):
    result = {'sha': sha, 'driver_vram_bytes': None, 'memory_source': 'unavailable'}
    hardware = mesa is None
    commands = COMMANDS
    if hardware:
        commands += ('host_maxfps 10', 'writeconfig vram-ready.cfg', gl.W10)
    for name in SCENES:
        image, log = gl.render(Path(engine).resolve(), base, out / 'work' / side, VIEWS[name], mesa,
                               engine_args=('-fsaa', '0', '-developer'),
                               after_capture=commands if name == BENCH else (),
                               profile=partial(profile, result) if hardware and name == BENCH else None)
        if image is None:
            sys.exit(f'{side} {name}: {log}')
        image.rename(out / f'{name}-{side}.png')
        # CI compares against the parent commit, which may predate the summary.
        renderer = re.search(r'^(?:Renderer|GL_RENDERER):\s*(.+)$', log, re.M)
        if (not renderer or not re.search(r'^(?:Video: 640x480,|Video Mode Set : 640x480x)', log, re.M)
                or not re.search(r'^World (?:geometry|VBO):', log, re.M)
                or re.search(r'Host_Error|Sys_Error|GL error', log)):
            sys.exit(f'{side} {name}: expected a clean 640x480 GL map load; see work/ logs')
        if hardware and re.search(r'llvmpipe|softpipe|swrast|swiftshader', renderer[1], re.I):
            sys.exit(f'--hardware requested but got {renderer[1]}')
        if not hardware and 'llvmpipe' not in renderer[1]:
            sys.exit(f'Expected llvmpipe but got {renderer[1]}')
        if name == BENCH:
            result.update(measurements(log))
            result['renderer'] = renderer[1]
            result['gl_version'] = gl.gl_version(log)
    return result


def compare(reference, current, out):
    if (reference['renderer'], reference['gl_version']) != (current['renderer'], current['gl_version']):
        sys.exit('Renderer or GL version differs between commits; results are not comparable')
    report = {'reference': reference, 'current': current, 'thresholds': LIMITS,
              'benchmark': BENCH, 'views': {}, 'delta_pct': {}, 'warnings': []}
    lines = ['## Renderer comparison', '',
             f"Reference `{reference['sha']}` → current `{current['sha']}`", '',
             f"Desktop GL, `{current['renderer']}`, 640×480, MSAA off, fixed 1/72 s simulation.", '',
             '| View | PSNR | Pixels off | Result |', '|---|---:|---:|---|']
    failed = False
    for name in SCENES:
        db, off = gl.psnr(out / f'{name}-reference.png', out / f'{name}-current.png',
                          out / f'{name}-diff.png')
        ok = db >= gl.MIN_PSNR and off <= gl.MAX_OFF_PIXELS
        failed |= not ok
        identical = math.isinf(db)
        report['views'][name] = {'psnr_db': None if identical else db, 'identical': identical,
                                 'off_pixels': off, 'passed': ok}
        score = 'identical' if identical else f'{db:.2f} dB'
        lines.append(f"| {name} | {score} | {off} | {'PASS' if ok else 'FAIL'} |")
    lines += ['', f'Requires ≥{gl.MIN_PSNR:g} dB and ≤{gl.MAX_OFF_PIXELS} pixels with any channel '
              f'off by >{gl.OFF_BY}. See `renderer-comparison` for both frames and 8× peak-channel diffs.', '',
              f'### {BENCH} · median of {SAMPLES} × 128-frame timerefresh sweeps after one warmup', '',
              '| Metric | Reference | Current | Change |', '|---|---:|---:|---:|']
    for key, label in (('fps', 'FPS'), ('frame_ms', 'ms/frame'),
                       ('live_textures', 'Live textures'),
                       ('texture_mib_estimate', 'Texture estimate (MiB)'),
                       ('particle_ssbo_kib', 'Particle buffer (KiB)'),
                       ('driver_vram_bytes', 'Driver VRAM (MiB)')):
        a, b = reference[key], current[key]
        if key == 'driver_vram_bytes':
            a = None if a is None else a / 1024**2
            b = None if b is None else b / 1024**2
        change = (b - a) * 100 / a if a and b is not None else None
        report['delta_pct'][key] = change
        values = ['unavailable' if v is None else f'{v:.3f}' if isinstance(v, float) else str(v)
                  for v in (a, b)]
        delta = '—' if change is None else f'{change:+.1f}%'
        lines.append(f'| {label} | {values[0]} | {values[1]} | {delta} |')
        limit = LIMITS.get(key + '_pct')
        if limit is not None and change is not None and change > limit:
            warning = f'{label} rose {change:.1f}% (advisory threshold {limit}%)'
            report['warnings'].append(warning)
            print('::warning::' + warning)
    lines += ['', 'Timing is advisory on shared runners. Driver memory after the sweeps '
              f"(reference/current): {reference['memory_source']} / {current['memory_source']}. "
              'The particle SSBO is an engine allocation; `imagelist` estimates live texture size '
              'at four bytes per texel including estimated mipmaps. Neither measures total GPU memory.', '']
    lines += [f'- {warning}' for warning in report['warnings']]
    summary = '\n'.join(lines) + '\n'
    (out / 'comparison.json').write_text(json.dumps(report, indent=2, allow_nan=False) + '\n')
    (out / 'summary.md').write_text(summary)
    print(summary)
    if os.getenv('GITHUB_STEP_SUMMARY'):
        with open(os.environ['GITHUB_STEP_SUMMARY'], 'a') as stream:
            stream.write(summary)
    return int(failed)


def main():
    hardware = sys.argv[1:2] == ['--hardware']
    args = sys.argv[2:] if hardware else sys.argv[1:]
    if len(args) != 6:
        sys.exit(__doc__)
    ref_sha, ref_engine, sha, engine, base, out = args
    base, out = Path(base).resolve(), Path(out).resolve()
    if not (base / 'data1/hexenwail-testdata.txt').is_file():
        sys.exit('Expected a mk-synth-testgame.py install')
    out.mkdir(parents=True)
    mesa = None
    if not hardware:
        mesa = Path(os.environ['MESA']) if os.getenv('MESA') else gl.nix_out(['--inputs-from', '.', 'nixpkgs#mesa'])
        os.environ.update(GALLIUM_DRIVER='llvmpipe', LP_NUM_THREADS='2')
    reference = capture('reference', ref_sha, ref_engine, base, out, mesa)
    current = capture('current', sha, engine, base, out, mesa)
    return compare(reference, current, out)


if __name__ == '__main__':
    sys.exit(main())

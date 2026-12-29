#!/usr/bin/env python3
"""Linux/NVIDIA renderer regression runs (#2021). From the repository:

  nix build .#default -o before                 # repeat on candidate as after
  nix develop -c python3 tools/gpu-replay.py out before after

Supply fresh output, unstripped Nix bundles, ~/hexen2/{data1,portals,sot}
with sot/t9.dem. Requires cc, nm, nvidia-smi, Pillow (shots), perf (counters).
Use --suite demo, stream, scenes, shots or counters for individual lanes.
Use --suite profile --timers DIR separately with tools/gpu-time/build.sh
output. --dram-metric accepts a system-wide perf metric (e.g. nps1_die_to_dram
on supported AMD systems); these bytes include competing processes.
All timings are milliseconds. Raw logs, timestamps and discarded observations
are retained. Review flagged runs, don't silently average them into results.
Startup is process launch to timed interval; first/repeat use fresh userdirs
but don't flush system caches. Run on an otherwise idle, single-GPU host.
"""
import argparse
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import time


DEMO = 'c0174a1dda8b7bf75027223dab20a6859a567dbf4fa057c526cd9a2dbafc6351'
MAPS = {'village1': 'data1', 'keep1': 'portals', 'courtyard': 'sot', 'keep_demo': 'sot'}
# A code is GPU culling / requested MSAA / Hi-Z. 0x exposes sampleable depth.
CONTROLS = ('141', '041', '140', '101', '100')


def symbols(bundle):
    exe = bundle / 'libexec/hexenwail/bin/hexenwail'
    table = subprocess.check_output(['nm', '-S', exe], text=True)
    names = {'VID_HasMouseOrInputFocus': 'FOCUS', 'host_framecount': 'FRAME',
             'Sys_PaceFrame': 'PACE', 'mainloop_oldtime': 'OLDTIME', 'pp_samples': 'SAMPLES'}
    result = {}
    for line in table.splitlines():
        fields = line.split()
        if len(fields) == 4 and fields[3] in names:
            key = 'HW_' + names[fields[3]]
            result[key], result[key + '_SIZE'] = fields[:2]
    if len(result) != 2 * len(names):
        raise ValueError(f'{exe}: missing host probe symbols, need unstripped Nix .#default')
    return result


def pressure():
    return int(Path('/proc/pressure/cpu').read_text().splitlines()[0].split('total=')[1])


def gpu():
    row = subprocess.check_output(['nvidia-smi', '--id=0', '--format=csv,noheader,nounits',
                                   '--query-gpu=name,utilization.gpu,memory.used,memory.total'], text=True)
    name, load, used, total = row.strip().split(', ')
    return dict(device=name, busy=int(load), used_mib=int(used), total_mib=int(total))


def summarize(d):
    times = sorted(d)
    n = len(times)
    return dict(fps=1000*n/sum(times), median_fps=1000/statistics.median(times),
                p95=times[math.ceil(n*.95)-1], p99=times[math.ceil(n*.99)-1],
                worst=max(times), worst_frame=d.index(max(times))+1)


MIRRORS = {'demo1': '-312 -2128 284 0 0 0', 'demo1f': '-860 -1990 30 10 40 0',
           'demo1p': '200 0 -470 80 0 0'}


def config(suite, scene):
    if scene == 't9':
        n = 27993 if suite == 'demo' else 4000
        text = 'r_gpucull;vid_fsaa;gl_hiz_cull;timedemo t9.dem\n'
        if n == 4000:
            text += ('wait;'*10 + '\n') * 400 + 'wait;renderer_status;disconnect;quit\n'
        return text, n
    position = MIRRORS.get(scene)
    move = f'setpos {position};wait;wait;' if position else ''
    text = (f'map {scene}\n' + 'wait\n'*60 +
            'con_notifytime 0;god;notarget;noclip;viewsize 120;crosshair 0;showpause 0;'
            'r_skyspeed_back 0;r_skyspeed_front 0;r_flatlightstyles 1;r_particles 0;'
            'r_drawparticles 0;r_drawviewmodel 0;r_mirroralpha 0.5;r_wateralpha 0.5;'
            f'r_oit 1;{move}pause\n' + 'wait\n'*10 + 'viewpos;renderer_status\n')
    if suite == 'scenes':
        return text + ('wait;'*10 + '\n')*100 + 'quit\n', 1000
    for setting in ('r_gpucull 1', 'r_gpucull 0', 'r_gpucull 1;gamma 0.9',
                    'r_showtris 1', 'r_showtris 0;r_oit 0;r_wateralpha 1'):
        text += setting + '\n' + 'wait\n'*6 + 'worldcull_verify;wait;wait;screenshot png;wait\n'
    if scene == 'village1':
        for pos in ('200 -784 30 0 90', '-520 -1200 60 0 0', '200 -784 30 0 90'):
            text += f'pause;setpos {pos} 0;wait;worldcull_verify;wait;pause;wait;screenshot png;wait\n'
    return text + 'quit\n', 0


def captures(out, log, scene):
    shots = sorted(out.rglob('*.png'), key=lambda p: p.stat().st_mtime_ns)
    checks = re.findall(r'worldcull_verify: .*?buckets (.*)', log)
    mip = re.findall(r'levels, (\d+) texels off', log)
    if (len(shots) != (8 if scene == 'village1' else 5) or not checks or
            any(re.findall(r'\d+', line) != ['0']*4 for line in checks) or any(map(int, mip))):
        raise ValueError(f'{out}: missing capture or failed worldcull verification')
    return dict(shots=[str(p) for p in shots], commands=len(checks), pyramids=len(mip))


def trial(args, bundle, offsets, out, suite, scene, api, code):
    game = 'mirror' if scene in MIRRORS else MAPS.get(scene, 'sot')
    basedir = args.out/'mirror-data' if game == 'mirror' else args.basedir
    user = out / 'user' / game
    user.mkdir(parents=True)
    text, n = config(suite, scene)
    (user / 'autoexec.cfg').write_text('// no menu\n')
    (user / 't9end.cfg').write_text('quit\n')
    (user / 'replay.cfg').write_text(text)
    cmd = [bundle / 'bin/hexenwail', '-basedir', basedir, '-userdir', user.parent,
           '-window', '-width', '1280', '-height', '720', '-nosound', '-fsaa', code[1]]
    if game in ('sot', 'mirror'):
        cmd += ['-game', game]
    elif game == 'portals':
        cmd += ['-portals']
    env = dict(os.environ, **offsets, HW_STAMPS=str(out/'frames'), SDL_VIDEODRIVER='offscreen',
               SDL_AUDIODRIVER='dummy', EGL_PLATFORM='device', __GL_SYNC_TO_VBLANK='0',
               LD_PRELOAD=str(args.out/'probe.so'))
    for key in ('LD_LIBRARY_PATH', 'HW_CAPTURE', 'HW_GL'):
        env.pop(key, None)
    if api == 'vk':
        cmd += ['-gpu', '-gpuheadless']
    else:
        env['HW_GL'] = '1'
    if suite == 'shots':
        env['HW_CAPTURE'] = '1'
    if suite == 'profile':
        env['HW_GPU_TIME'] = str(out/'gpu.csv')
        if api == 'gl':
            env['LD_PRELOAD'] += ':' + str(args.timers/'gl-time.so')
            cmd += ['+r_speeds', '2']
        else:
            env['SDL_VULKAN_LIBRARY'] = str(args.timers/'vk-time.so')
    if scene != 't9':
        cmd += ['+host_framerate', '0.013888889']
    cmd += ['+host_maxfps', '0', '+vid_vsync', '0', '+r_gpucull', code[0],
            '+gl_hiz_cull', code[2], '+r_texture_streaming', str(int(suite == 'stream')),
            '+wait', '+wait', '+exec', 'replay.cfg']
    if suite == 'counters':
        cmd = ['perf', 'stat', '-x,', '-o', out/'perf.csv', '-e',
               'cycles:u,instructions:u,cache-references:u,cache-misses:u,branches:u,branch-misses:u', '--'] + cmd
        if args.dram_metric:
            cmd = ['perf', 'stat', '-a', '-M', args.dram_metric, '-o', out/'dram.txt', '--'] + cmd
    # NVIDIA's utilization window can include the preceding run for up to
    # one second. Keep the GPU lock across this unmeasured settling interval.
    if suite != 'shots':
        time.sleep(1)
    before = gpu()
    psi = pressure()
    start = time.monotonic_ns()
    with (out/'log').open('w') as log:
        subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=420, check=True)
    elapsed = (time.monotonic_ns()-start)/1e9
    cpu = (pressure()-psi)/1e4/elapsed
    after = gpu()
    log = (out/'log').read_text(errors='replace')
    marker = 'vulkan on ' + before['device'] + ', present headless' if api == 'vk' else 'Renderer: ' + before['device']
    if marker not in log or (scene == 't9' and 'Playing demo from t9.dem' not in log):
        raise ValueError(f'{out}: wrong renderer or missing demo')
    if scene != 't9' and not re.search(r'player paused the game', log, re.I):
        raise ValueError(f'{out}: map did not reach paused gameplay')
    if suite == 'profile' and ('gpu-time: trace write failed' in log or
                               not re.search(r'gpu-time: measured [1-9]\d* passes', log)):
        raise ValueError(f'{out}: no usable GPU timestamps; see log for device support')
    with (out/'frames').open() as f:
        samples, ticks = map(int, next(f).split())
        ns = list(map(int, f))
    if samples < 0 or bool(ticks) != (suite == 'shots'):
        raise ValueError(f'{out}: missing samples or wrong pacer')
    reject = []
    if cpu > 5:
        reject.append('CPU PSI >5%')
    if before['busy'] > 20:
        reject.append('prelaunch GPU >20%')
    if before['used_mib'] > .95*before['total_mib']:
        reject.append('prelaunch VRAM >95%')
    row = dict(bundle=str(bundle), path=str(out), suite=suite, scene=scene, api=api, control=code,
               samples=samples, cpu_psi=cpu, before=before, after=after, rejected=reject)
    if suite == 'shots':
        row.update(captures(out, log, scene))
    else:
        # t9 has two intervals before its first timed frame; scene runs use the settled tail.
        data = ns[2:] if scene == 't9' else ns[-n-1:]
        d = [(b-a)*1e-6 for a, b in zip(data, data[1:])]
        if len(d) != n or min(d) <= 0 or (scene == 't9' and not re.search(fr'^{n} frames .*fps', log, re.M)):
            raise ValueError(f'{out}: invalid frame count or interval')
        row.update(full=summarize(d), startup_ms=(data[0]-start)*1e-6)
        if scene == 't9':
            opening = row['full'] if n == 4000 else summarize(d[:4000])
            row.update(opening=opening, busy=summarize(d[1000:2000]), frame970=d[969])
            row['busy']['worst_frame'] += 1000
    (out/'result.json').write_text(json.dumps(row, indent=2))
    print(out.name, samples, reject, row.get('full', {}).get('fps'), flush=True)
    return row


def compare(a, b):
    result = {'reference': a['path'], 'candidate': b['path']}
    if 'shots' in a:
        from PIL import Image, ImageChops
        def peak(x, y):
            with Image.open(x) as left, Image.open(y) as right:
                if left.size != right.size:
                    raise ValueError('capture size changed')
                return max(v for _, v in ImageChops.difference(left.convert('RGB'), right.convert('RGB')).getextrema())
        result['peak_delta'] = [peak(x, y) for x, y in zip(a['shots'], b['shots'])]
        result['changed'] = any(result['peak_delta'])
    elif a['rejected'] or b['rejected'] or a['samples'] != b['samples']:
        result['excluded'] = True
    else:
        for section in ('full', 'opening', 'busy'):
            if section in a:
                result[section + '_pct'] = {k: 100*(b[section][k]/a[section][k]-1)
                                           for k in ('fps', 'median_fps', 'p95', 'p99')}
        result['startup_ms_delta'] = b['startup_ms'] - a['startup_ms']
        if 'frame970' in a:
            result['frame970_ms_delta'] = b['frame970'] - a['frame970']
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('out', type=Path)
    parser.add_argument('bundles', nargs='+', type=Path)
    parser.add_argument('--basedir', type=Path, default=Path.home()/'hexen2')
    parser.add_argument('--suite', choices=('all', 'demo', 'stream', 'scenes', 'shots', 'counters', 'profile'), default='all')
    parser.add_argument('--timers', type=Path)
    parser.add_argument('--dram-metric')
    parser.add_argument('--controls', nargs='+', choices=CONTROLS, default=CONTROLS)
    parser.add_argument('--lock', type=Path, default=Path('/tmp/hexenwail-replay.lock'))
    args = parser.parse_args()
    if args.suite == 'profile':
        if not args.timers:
            parser.error('--suite profile needs --timers')
        args.timers = args.timers.resolve()
    args.out = args.out.resolve()
    args.basedir = args.basedir.resolve()
    bundles = [p.resolve() for p in args.bundles]
    offsets = [symbols(p) for p in bundles]
    if args.suite not in ('shots', 'scenes'):
        demo = args.basedir/'sot/t9.dem'
        with demo.open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() != DEMO:
                parser.error('expected SoT keep_demo t9.dem')
    args.out.mkdir(parents=True)
    subprocess.run(['cc', '-shared', '-fPIC', '-O2', Path(__file__).with_suffix('.c'), '-ldl',
                    '-o', args.out/'probe.so'], check=True)
    suites = ('demo', 'stream', 'scenes', 'shots', 'counters') if args.suite == 'all' else (args.suite,)
    with args.lock.open('a') as lock, (args.out/'comparison.jsonl').open('w') as report:
        for suite in suites:
            if suite == 'shots':
                # Private copy only: never modify the user's retail directory.
                root = args.out/'mirror-data'
                root.mkdir()
                (root/'data1').symlink_to(args.basedir/'data1')
                subprocess.run(['python3', Path(__file__).with_name('mk-mirror-testgame.py'), root], check=True)
            controls = {'demo': args.controls, 'scenes': ('141', '140'), 'shots': ('101',)}.get(suite, ('141',))
            scenes = (*MAPS, *MIRRORS) if suite == 'shots' else MAPS if suite == 'scenes' else ('t9',)
            for scene in scenes:
                for code in controls:
                    for r in range(1 if suite == 'shots' else 2):
                        for api in (('vk', 'gl') if r else ('gl', 'vk')):
                            rows = {}
                            for i in (reversed(range(len(bundles))) if r else range(len(bundles))):
                                out = args.out/f'{suite}-{scene}-{code}-{api}-{r}-{i}'
                                fcntl.flock(lock, fcntl.LOCK_EX)
                                rows[i] = trial(args, bundles[i], offsets[i], out, suite, scene, api, code)
                                fcntl.flock(lock, fcntl.LOCK_UN)
                            for i in range(1, len(bundles)):
                                print(json.dumps(compare(rows[0], rows[i])), file=report, flush=True)


if __name__ == '__main__':
    main()

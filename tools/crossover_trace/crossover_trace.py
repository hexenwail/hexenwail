#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Crossover parity harness, stage 1: movers (GitHub #1195, #1193).

Runs a Quake map under Quake's own progs (quake-pure) and under the
crossover modes, sets every mover off the same way in each, and diffs what
each brush entity did against pure Quake.  See README.md.

    crossover_trace.py run   --map e1m1 --mode cross  -> one trace file
    crossover_trace.py diff  REF TEST                  -> one comparison
    crossover_trace.py sweep                           -> every map, every mode

Needs a Quake PAK (yours: it is never in the repository) and an engine
binary.  Nothing here runs in CI; tools/test_crossover_trace.py pins the
data-free parts.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import enttrace  # noqa: E402
import qdata  # noqa: E402

HERE = Path(__file__).resolve().parent
MODES = {
    'pure': ['-quakeprogs'],
    'cross': ['-quakecross', '-noportals'],
    'maps': [],
}
MOVERS = ('func_door', 'func_door_secret', 'func_plat', 'func_button', 'func_train')
Q_DOOR_KEYS = 8 | 16	# Quake's GOLD_KEY, SILVER_KEY
FPS = 72


def fire_plan(ents):
    """[(entity, how)]: what sets each mover off the way the map would.

    A mover something else in the map aims at is left to that: a button
    fires its doors, a trigger is no mover, so those targets get "use".
    An untargeted door opens through the field LinkDoors spawns ("trigger"),
    a key door through its use (the key is not what is being compared), a
    shootable door through its th_die ("die"); a secret door through its
    use (Quake and Hexen II both route damage there); a button through its
    touch, and a shootable one is touched (which must do nothing) and then
    killed; a plat through its inside trigger.  Trains with no targetname
    start by themselves."""
    targeters = {}
    for e in ents:
        for k in ('target', 'killtarget'):
            if e.get(k):
                targeters.setdefault(e[k], []).append(e.get('classname', ''))
    plan = []
    for e in ents:
        cls = e.get('classname')
        model = e.get('model', '')
        if cls not in MOVERS or not model.startswith('*'):
            continue
        tn = e.get('targetname')
        if tn:
            if not any(c in MOVERS for c in targeters.get(tn, ())):
                plan.append((model, 'use'))
            continue
        flags = int(float(e.get('spawnflags', '0') or 0))
        shot = float(e.get('health', '0') or 0) > 0
        if cls == 'func_door':
            plan.append((model, 'die' if shot else 'use' if flags & Q_DOOR_KEYS else 'trigger'))
        elif cls == 'func_door_secret':
            plan.append((model, 'use'))
        elif cls == 'func_button':
            plan.append((model, 'touch'))
            if shot:
                plan.append((model, 'die'))
        elif cls == 'func_plat':
            plan.append((model, 'trigger'))
    return plan


def script(plan, seconds, trace_name):
    """The cfg a run execs.  The player is put out of the world first, so
    nothing but the plan sets a mover off."""
    w = ['alias w9 "wait;wait;wait;wait;wait;wait;wait;wait;wait"',
         'alias w72 "w9;w9;w9;w9;w9;w9;w9;w9"',
         'host_maxfps %d' % FPS, 'god', 'notarget', 'noclip',
         'setpos 0 0 16000', 'w72',
         'sv_enttrace %s' % trace_name, 'w72']
    w += ['sv_entfire %s %s' % p for p in plan]
    w += ['w72'] * seconds
    w += ['sv_enttrace ""', 'quit']
    return '\n'.join(w) + '\n'


def run(args, mapname, mode, out):
    files = qdata.pak_files(args.pak)
    ents = [e for e in qdata.map_entities(files, mapname)
            if not e.get('classname', '').startswith('monster_')]
    user = Path(tempfile.mkdtemp(prefix='xtrace-', dir=args.tmp))
    try:
        game = user / 'data1'
        (game / 'maps').mkdir(parents=True)
        # Stage 1 has no monsters: they open doors and ride plats at random.
        (game / 'maps' / ('%s.ent' % mapname)).write_text(qdata.unparse_entities(ents),
                                                           encoding='latin-1')
        if args.progs:
            shutil.copy(args.progs, game / 'progs.dat')
        (game / 'xtrace.cfg').write_text(script(fire_plan(ents), args.seconds, 'trace.txt'))
        cmd = [args.engine, '-basedir', args.basedir, '-userdir', str(user), '-window',
               '-width', '320', '-height', '240', '-quakemaps', args.pak, *MODES[mode],
               '+developer', '1', '+deathmatch', '0', '+coop', '0', '+skill', str(args.skill),
               '+playerclass', '1', '+map', mapname, '+exec', 'xtrace.cfg']
        env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
        env.pop('LD_LIBRARY_PATH', None)
        subprocess.run(cmd, cwd=user, env=env, stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=args.seconds * 4 + 120)
        trace = user / 'trace.txt'
        if not trace.exists() or not trace.stat().st_size:
            log = user / 'qconsole.log'
            tail = log.read_text(errors='replace')[-2000:] if log.exists() else ''
            raise RuntimeError('%s %s: no trace written\n%s' % (mode, mapname, tail))
        shutil.copy(trace, out)
    finally:
        if not args.keep:
            shutil.rmtree(user, ignore_errors=True)
    return out


def compare(ref_path, test_path, mode, rules, fields):
    ref = enttrace.parse(Path(ref_path).read_text())
    test = enttrace.parse(Path(test_path).read_text())
    rows = enttrace.diff(ref, test, fields=fields)
    for d in rows:
        rule = enttrace.allowed(rules, mode, ref.map or '', d)
        d['allowed'] = rule['reason'] if rule else None
    return ref.map, rows


def report(results, fmt):
    if fmt == 'json':
        return json.dumps(results, indent=1) + '\n'
    out = []
    for r in results:
        bad = [d for d in r['rows'] if not d['allowed']]
        ok = len(r['rows']) - len(bad)
        out.append('== %s %s: %d difference(s)%s\n' % (
            r['mode'], r['map'], len(bad), ', %d allowlisted' % ok if ok else ''))
        if bad:
            out.append(enttrace.table(bad))
    return ''.join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    for name in ('run', 'sweep'):
        p = sub.add_parser(name)
        p.add_argument('--engine', required=True, help='hexenwail binary')
        p.add_argument('--pak', required=True, help="Quake's id1/pak0.pak")
        p.add_argument('--basedir', required=True, help='Hexen II data directory')
        p.add_argument('--progs', help='Hexen II progs.dat to run (default: what the basedir has)')
        p.add_argument('--skill', type=int, default=1)
        p.add_argument('--seconds', type=int, default=30, help='how long to trace after the stimulus')
        p.add_argument('--tmp', default=None, help='where run directories go')
        p.add_argument('--keep', action='store_true', help='keep the run directories')
    p = sub.choices['run']
    p.add_argument('--map', required=True)
    p.add_argument('--mode', required=True, choices=sorted(MODES))
    p.add_argument('-o', '--out', required=True)
    p = sub.choices['sweep']
    p.add_argument('--maps', default=None, help='comma list (default: every map in the PAK)')
    p.add_argument('--modes', default='cross,maps')
    p.add_argument('--outdir', required=True, help='traces and report go here')
    for p in (sub.add_parser('diff'), sub.choices['sweep']):
        p.add_argument('--allowlist', default=str(HERE / 'allowlist.tsv'))
        p.add_argument('--fields', default=','.join(enttrace.DEFAULT_FIELDS))
        p.add_argument('--format', choices=('text', 'json'), default='text')
    p = sub.choices['diff']
    p.add_argument('ref', help='quake-pure trace')
    p.add_argument('test', help='crossover trace')
    p.add_argument('--mode', default='cross', choices=('cross', 'maps'))
    args = ap.parse_args()

    if args.cmd == 'run':
        run(args, args.map, args.mode, args.out)
        return 0
    rules = enttrace.parse_allowlist(Path(args.allowlist).read_text())
    fields = tuple(args.fields.split(','))
    results = []
    if args.cmd == 'diff':
        mapname, rows = compare(args.ref, args.test, args.mode, rules, fields)
        results.append({'map': mapname, 'mode': args.mode, 'rows': rows})
    else:
        outdir = Path(args.outdir)
        outdir.mkdir(parents=True, exist_ok=True)
        maps = args.maps.split(',') if args.maps else qdata.maps(qdata.pak_files(args.pak))
        for m in maps:
            ref = run(args, m, 'pure', outdir / ('%s-pure.trace' % m))
            for mode in args.modes.split(','):
                test = run(args, m, mode, outdir / ('%s-%s.trace' % (m, mode)))
                _, rows = compare(ref, test, mode, rules, fields)
                results.append({'map': m, 'mode': mode, 'rows': rows})
                print('%s %s: %d' % (m, mode, sum(1 for d in rows if not d['allowed'])),
                      file=sys.stderr)
        (outdir / 'report.json').write_text(report(results, 'json'))
    sys.stdout.write(report(results, args.format))
    return 1 if any(not d['allowed'] for r in results for d in r['rows']) else 0


if __name__ == '__main__':
    sys.exit(main())

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Crossover parity harness, stages 1 and 2: movers, triggers and items
(GitHub #1195).

Runs a Quake map under Quake's own progs (quake-pure) and under the
crossover modes, sets every mover off and picks up every item the same way
in each, and diffs what each map entity did against pure Quake.  See
README.md.

    crossover_trace.py run   --map e1m1 --mode cross  -> one trace file
    crossover_trace.py diff  REF TEST                  -> one comparison
    crossover_trace.py sweep                           -> every map, mode and skill

Needs a Quake PAK (yours: it is never in the repository) and an engine
binary.  Nothing here runs in CI; tools/test_crossover_trace.py pins the
data-free parts.
"""
import argparse
import concurrent.futures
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
ITEM_GAP = 36		# frames between two pickups: half a second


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


def item_plan(ents):
    """[(entity, "touch")] for every item and weapon, keyed by its place in
    the entity lump ("@i"): the player picks each up in turn."""
    return [('@%d' % i, 'touch') for i, e in enumerate(ents)
            if e.get('classname', '').startswith(('item_', 'weapon_'))]


MESSAGE_TRIGGERS = ('trigger_once', 'trigger_multiple', 'trigger_secret', 'trigger_onlyregistered')


def message_plan(ents):
    """([(door, "touch")], [(trigger, "touch")]) for what prints when the
    player touches it: a door with a message or a key (which names the
    key the player lacks), and a trigger with a message.  A door says it
    only until it opens, so the doors go before the movers.  Teleporters,
    level changes and hurt or push triggers would move or harm the
    player, so they are left to the chains that fire them."""
    doors, triggers = [], []
    for e in ents:
        cls, model = e.get('classname', ''), e.get('model', '')
        if not model.startswith('*'):
            continue
        flags = int(float(e.get('spawnflags', '0') or 0))
        if cls in MESSAGE_TRIGGERS and e.get('message'):
            triggers.append((model, 'touch'))
        elif cls == 'func_door' and (e.get('message') or flags & Q_DOOR_KEYS):
            doors.append((model, 'touch'))
    return doors, triggers


def script(plan, items, seconds, doors=(), triggers=()):
    """The cfg a run execs, after the map has loaded with sv_enttrace on.
    The player is put out of the world first, so nothing but the plan sets
    a mover off.  Every mover goes at once; then the items are touched one
    at a time, ITEM_GAP frames apart, so each pickup's effect on the
    inventory is its own.  The player is emptied (sv_entempty) before
    each, as a pickup only gives what the player lacks.  What prints is
    touched the same way, so a key door finds no key: the doors before
    the movers, the triggers last."""
    w = ['alias w9 "wait;wait;wait;wait;wait;wait;wait;wait;wait"',
         'alias w36 "w9;w9;w9;w9"',
         'alias w72 "w36;w36"',
         'host_maxfps %d' % FPS, 'w72', 'god', 'notarget', 'noclip',
         'setpos 0 0 16000', 'w72']
    for p in doors:
        w += ['sv_entempty', 'wait', 'sv_entfire %s %s' % p, 'w36']
    w += ['sv_entfire %s %s' % p for p in plan]
    for p in items:
        # Empty first, so no pickup is refused for being full; a frame
        # later, so the inventory before the touch already says so.
        w += ['w36', 'sv_entempty', 'wait', 'sv_entfire %s %s' % p]
    for p in triggers:
        w += ['w36', 'sv_entempty', 'wait', 'sv_entfire %s %s' % p]
    left = max(seconds * 2 - len(items) - len(triggers), 6)	# in half seconds
    w += ['w36'] * left
    w += ['sv_enttrace ""', 'quit']
    return '\n'.join(w) + '\n'


# Stage 3: every monster takes these, from the world, all of them each
# round, half a second apart.  The small hits sort the monsters by health
# (a soldier falls to the second, a knight to the third, a zombie, which
# Quake kills only with 60 at once, to none); the large ones finish the
# rest, so each map's kills are all its monsters.
DAMAGE_ROUNDS = (25, 25, 25, 25, 100, 100, 100, 100, 100, 100)
# Then 100 a second for long enough to outlast a monster that cannot be
# hurt for a while: Hexen II's werepanther, below 100 health, may roar
# for about five seconds with takedamage off, healing (mezzo_roar).
FINISH_ROUNDS = 12


def release_plan(ents):
    """[(trigger, "touch")] for each trigger that sets off a targeted
    trigger_teleport, directly or through a trigger_relay: what lets a
    monster out of its closet when the player walks by."""
    by_name = {}
    for e in ents:
        if e.get('targetname'):
            by_name.setdefault(e['targetname'], []).append(e)

    def releases(target, depth=0):
        for e in by_name.get(target, ()):
            cls = e.get('classname', '')
            if cls == 'trigger_teleport':
                return True
            if cls == 'trigger_relay' and depth < 3 and releases(e.get('target'), depth + 1):
                return True
        return False

    return [(e['model'], 'touch') for e in ents
            if e.get('classname') in ('trigger_once', 'trigger_multiple')
            and e.get('model', '').startswith('*') and releases(e.get('target'))]


def secret_plan(ents):
    """[(trigger, "touch")] for every trigger_secret the message plan
    leaves out: its "You found a secret area!" is the code's, not the
    map's, so it has no message key there.  Stage 3 counts what is found."""
    told = set(message_plan(ents)[1])
    return [(e['model'], 'touch') for e in ents
            if e.get('classname') == 'trigger_secret' and e.get('model', '').startswith('*')
            and (e['model'], 'touch') not in told]


BOLTS = 3	# Chthon takes one at skill 0, three above


def lightning_plan(ents):
    """The bolts that kill Chthon, once he is awake: each time, both
    electrodes down (the doors whose target is "lightning", which is how
    Quake's lightning_fire finds them), then what fires the
    event_lightning, as the stage 1 plan would.  Through the button, so
    the bolt runs inside the gamecode's own call, where the crossover
    modes' fixture hook sees it."""
    names = {e.get('targetname') for e in ents if e.get('classname') == 'event_lightning'}
    names.discard(None)
    doors = [e['model'] for e in ents
             if e.get('classname') == 'func_door' and e.get('target') == 'lightning' and e.get('model')]
    plan = dict(fire_plan(ents))
    fire = [(e['model'], plan.get(e['model'], 'touch' if e.get('classname') == 'func_button' else 'use'))
            for e in ents if e.get('target') in names and e.get('model', '').startswith('*')]
    if not names or not doors or not fire:
        return []
    out = []
    for _ in range(BOLTS):
        out += ['sv_entfire %s use' % d for d in doors] + ['w72', 'w72']
        out += ['sv_entfire %s %s' % f for f in fire] + ['w72', 'w72', 'w72']
    return out


def monster_script(ents, seconds):
    """Stage 3's cfg: stage 1 and 2's plan with the monsters in, then the
    closets let out, the secrets found, Chthon's bolts, and the damage
    rounds."""
    w = script(fire_plan(ents), item_plan(ents), 0, *message_plan(ents)).splitlines()
    w = w[:w.index('sv_enttrace ""')]
    while w and w[-1] == 'w36':
        w.pop()
    w += ['sv_entfire %s %s' % p for p in release_plan(ents)] + ['w72', 'w72']
    for p in secret_plan(ents):
        w += ['sv_entempty', 'wait', 'sv_entfire %s %s' % p, 'w36']
    w += lightning_plan(ents)
    monsters = ['@%d' % i for i, e in enumerate(ents) if e.get('classname', '').startswith('monster_')]
    for amount in DAMAGE_ROUNDS:
        w += ['sv_entfire %s damage %d' % (m, amount) for m in monsters] + ['w36']
    for _ in range(FINISH_ROUNDS):
        w += ['sv_entfire %s damage 100' % m for m in monsters] + ['w72']
    w += ['w72'] * max(seconds // 10, 3) + ['sv_enttrace ""', 'quit']
    return '\n'.join(w) + '\n'


def run(args, mapname, mode, out, skill=None):
    skill = args.skill if skill is None else skill
    if getattr(args, 'reuse', False) and Path(out).exists() and Path(out).stat().st_size:
        return out
    files = qdata.pak_files(args.pak)
    monsters = getattr(args, 'monsters', False)
    ents = [e for e in qdata.map_entities(files, mapname)
            if monsters or not e.get('classname', '').startswith('monster_')]
    user = Path(tempfile.mkdtemp(prefix='xtrace-', dir=args.tmp))
    try:
        game = user / 'data1'
        (game / 'maps').mkdir(parents=True)
        # Stage 1 has no monsters: they open doors and ride plats at random.
        (game / 'maps' / ('%s.ent' % mapname)).write_text(qdata.unparse_entities(ents),
                                                           encoding='latin-1')
        if args.progs:
            shutil.copy(args.progs, game / 'progs.dat')
        (game / 'xtrace.cfg').write_text(
            monster_script(ents, args.seconds) if monsters else
            script(fire_plan(ents), item_plan(ents), args.seconds, *message_plan(ents)))
        # sv_enttrace before the map, so point entities get their keys as
        # they spawn.
        cmd = [args.engine, '-basedir', args.basedir, '-userdir', str(user), '-window',
               '-width', '320', '-height', '240', '-quakemaps', args.pak, *MODES[mode],
               '+developer', '1', '+deathmatch', '0', '+coop', '0', '+skill', str(skill),
               '+playerclass', '1', '+sv_enttrace', 'trace.txt',
               '+map', mapname, '+exec', 'xtrace.cfg']
        env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
        env.pop('LD_LIBRARY_PATH', None)
        subprocess.run(cmd, cwd=user, env=env, stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=args.seconds * 4 + 300)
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


def compare(ref_path, test_path, mode, rules, fields, monsters=False):
    ref = enttrace.parse(Path(ref_path).read_text())
    test = enttrace.parse(Path(test_path).read_text())
    rows = enttrace.diff_aggregates(ref, test) if monsters else enttrace.diff(ref, test, fields=fields)
    for d in rows:
        rule = enttrace.allowed(rules, mode, ref.map or '', d)
        d['allowed'] = rule['reason'] if rule else None
    return ref.map, rows


def pickup_table(traces):
    """{mode: Trace} for one map and skill -> rows of what each pickup is
    and gives in every mode, for reading against the mapping tables."""
    gives = {mode: enttrace.pickups(tr) for mode, tr in traces.items()}
    keys = sorted(set().union(*gives.values()), key=enttrace._keyorder)
    rows = []
    for key in keys:
        row = [key]
        for mode, tr in traces.items():
            cls = tr.ents.get(key, {}).get('classname', '') or '-'
            row += [cls, gives[mode].get(key, (0, ''))[1] or 'nothing']
        rows.append(row)
    return rows


AGG_COLUMNS = ('class', 'health', 'hits', 'killed', 'damage', 'dealt')


def aggregate_table(traces):
    """{mode: Trace} for one map and skill -> rows of each monster's
    aggregates in every mode, then the map's counts: stage 3's
    pickups.tsv, for reading the stand-ins against the #1175 table."""
    items = enttrace.item_keys(traces['pure']) if 'pure' in traces else None
    aggs = {mode: enttrace.aggregates(tr, items) for mode, tr in traces.items()}
    keys = sorted(set().union(*aggs.values()) - {'map'}, key=enttrace._keyorder)
    rows = []
    for key in keys:
        row = [key]
        for mode in traces:
            a = aggs[mode].get(key)
            row += [a['classname'] or '-'] + [enttrace._agg_text(a[c]) for c in AGG_COLUMNS[1:]] \
                if a else ['-'] * len(AGG_COLUMNS)
        rows.append(row)
    row = ['map']
    for mode in traces:
        m = aggs[mode]['map']
        row += ['(map)', '%g monsters' % m['monsters'], '%g secrets' % m['secrets'],
                '%g kills' % m['kills'], '%g found' % m['found'], '%g items' % m['items']]
    rows.append(row)
    return rows


def report(results, fmt):
    if fmt == 'json':
        return json.dumps(results, indent=1) + '\n'
    out = []
    for r in results:
        bad = [d for d in r['rows'] if not d['allowed']]
        ok = len(r['rows']) - len(bad)
        out.append('== %s%s %s: %d difference(s)%s\n' % (
            'skill %d ' % r['skill'] if 'skill' in r else '', r['mode'], r['map'], len(bad),
            ', %d allowlisted' % ok if ok else ''))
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
        p.add_argument('--skill', type=int, default=1, help='run: the skill')
        p.add_argument('--seconds', type=int, default=30, help='how long to trace after the stimulus')
        p.add_argument('--tmp', default=None, help='where run directories go')
        p.add_argument('--keep', action='store_true', help='keep the run directories')
        p.add_argument('--monsters', action='store_true',
                       help='stage 3: the map with its monsters, damage rounds, aggregates')
    p = sub.choices['run']
    p.add_argument('--map', required=True)
    p.add_argument('--mode', required=True, choices=sorted(MODES))
    p.add_argument('-o', '--out', required=True)
    p = sub.choices['sweep']
    p.add_argument('--maps', default=None, help='comma list (default: every map in the PAK)')
    p.add_argument('--modes', default='cross,maps')
    p.add_argument('--skills', default='0,2', help='comma list of skills to sweep')
    p.add_argument('--jobs', type=int, default=1,
                   help='maps run at once (each runs one engine at a time; 2 at most on a shared GPU)')
    p.add_argument('--outdir', required=True, help='traces and report go here')
    p.add_argument('--reuse', action='store_true',
                   help='diff the traces already in outdir instead of running them again')
    for p in (sub.add_parser('diff'), sub.choices['sweep']):
        p.add_argument('--allowlist', default=str(HERE / 'allowlist.tsv'))
        p.add_argument('--fields', default=','.join(enttrace.DEFAULT_FIELDS))
        p.add_argument('--format', choices=('text', 'json'), default='text')
    p = sub.choices['diff']
    p.add_argument('ref', help='quake-pure trace')
    p.add_argument('test', help='crossover trace')
    p.add_argument('--mode', default='cross', choices=('cross', 'maps'))
    p.add_argument('--monsters', action='store_true', help="stage 3: compare the runs' aggregates")
    args = ap.parse_args()

    if args.cmd == 'run':
        run(args, args.map, args.mode, args.out)
        return 0
    rules = enttrace.parse_allowlist(Path(args.allowlist).read_text())
    fields = tuple(args.fields.split(','))
    results = []
    if args.cmd == 'diff':
        mapname, rows = compare(args.ref, args.test, args.mode, rules, fields, args.monsters)
        results.append({'map': mapname, 'mode': args.mode, 'rows': rows})
    else:
        outdir = Path(args.outdir)
        outdir.mkdir(parents=True, exist_ok=True)
        maps = args.maps.split(',') if args.maps else qdata.maps(qdata.pak_files(args.pak))
        modes = args.modes.split(',')
        jobs = [(int(k), m) for k in args.skills.split(',') for m in maps]

        def one(job):
            skill, m = job
            base = outdir / ('skill%d' % skill)
            base.mkdir(exist_ok=True)
            ext = 'monsters' if args.monsters else 'trace'
            paths = {'pure': run(args, m, 'pure', base / ('%s-pure.%s' % (m, ext)), skill)}
            out = []
            for mode in modes:
                paths[mode] = run(args, m, mode, base / ('%s-%s.%s' % (m, mode, ext)), skill)
                _, rows = compare(paths['pure'], paths[mode], mode, rules, fields, args.monsters)
                out.append({'map': m, 'mode': mode, 'skill': skill, 'rows': rows})
                print('skill %d %s %s: %d' % (skill, m, mode, sum(1 for d in rows if not d['allowed'])),
                      file=sys.stderr)
            traces = {k: enttrace.parse(Path(p).read_text()) for k, p in paths.items()}
            table = aggregate_table if args.monsters else pickup_table
            picks = [[skill, m] + r for r in table(traces)]
            return out, picks

        picks = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
            for out, p in pool.map(one, jobs):
                results += out
                picks += p
        stem = 'monsters' if args.monsters else 'report'
        (outdir / ('%s.json' % stem)).write_text(report(results, 'json'))
        cols = AGG_COLUMNS if args.monsters else ('class', 'gives')
        head = ['skill', 'map', 'entity'] + ['%s %s' % (mode, c) for mode in ['pure'] + modes for c in cols]
        (outdir / ('%s.tsv' % ('aggregates' if args.monsters else 'pickups'))).write_text('\t'.join(head) + '\n' +
                                            ''.join('\t'.join(map(str, r)) + '\n' for r in picks))
    sys.stdout.write(report(results, args.format))
    return 1 if any(not d['allowed'] for r in results for d in r['rows']) else 0


if __name__ == '__main__':
    sys.exit(main())

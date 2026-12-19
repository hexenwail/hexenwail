# SPDX-License-Identifier: GPL-2.0-or-later
"""Read sv_enttrace files and diff two of them (GitHub #1195).

The engine writes the trace (engine/h2shared/pr_edict.c, SV_EntTrace and
SV_EntFire_f).  One line per record, tab separated:

    # enttrace 2                       header
    M  <map>  <progs crc>  <quake mode>  a map started
    T  <sv.time>                       a server frame ran
    F  <sv.time>  <entity>  <how>      sv_entfire set an entity off
    E  <key>  <classname>  <targetname>  <origin>  <angles>  <velocity>
       <solid>  <movetype>  <model>  <absmin>  <absmax>
                                       a map entity changed this frame
    R  <key>                           a map entity went away
    U  <key>  <other>                  the entity's use ran; other set it off
    C  <key>  <text>                   the entity centerprinted text to the
                                       player, line breaks as \\n
    S  <key>  <channel>  <sample>  <by>
                                       the entity started a sound (as sent)
                                       "sound" compares when and on which
                                       channel, "sample" which file; <by>
                                       is self, whose code played it.  A
                                       sound a map entity plays on the
                                       player is that entity's "psound"
                                       and "psample" (a message's beep)
    P  <field>=<value> ...             the player's inventory changed (and
                                       serverflags, where Quake's runes go)
    H  <key>  <health>                 a map monster's health, when it changes
    G  <monsters>  <killed>  <secrets>  <found>
                                       the map's counts, when they change
    D  <target>  <attacker>  <amount>  the gamecode's T_Damage was called:
                                       what was asked, not what was taken
    K  <target>  <attacker>            the gamecode's Killed was called

Keys name an entity by the map, so they are the same under every progs:
"*n" is the brush entity with model *n, "@i" the i-th entity of the
entity lump.  In U and S, "player" is the player, "world" the world and
"#n" an entity the gamecode spawned at run time (edict n), which has no
name in the map and is not compared.

E, R and P lines belong to the frame of the T line before them.  An E
holds until the entity's next E or R.  U and S lines are events: they
happen at the time of the T line before them.
"""
import bisect
import fnmatch
import math
import re

STATE_FIELDS = ('present', 'origin', 'foot', 'angles', 'solid', 'velocity', 'movetype', 'model')
EVENT_FIELDS = ('used', 'sound', 'sample', 'psound', 'psample', 'print', 'gives')
# Stage 3, the monsters: aggregates, not frames (see aggregates()).
MONSTER_FIELDS = ('spawned', 'size', 'health', 'killed', 'hits', 'damage', 'teleported', 'dealt')
MAP_FIELDS = ('monsters', 'kills', 'secrets', 'found', 'items', 'taken', 'dealt_total')
FIELDS = STATE_FIELDS + EVENT_FIELDS + MONSTER_FIELDS + MAP_FIELDS
DEFAULT_FIELDS = ('present', 'origin', 'foot', 'angles', 'solid', 'used', 'sound', 'sample',
                  'psound', 'psample', 'print',
                  'gives')
# A point entity's origin and angles are each game's own business (an item
# sits on its feet in one and above them in the other, and spins in one):
# where it stands is "foot", the middle of the bottom of its box.
BRUSH_ONLY = ('origin', 'angles', 'velocity')
EVENT_TOL = 0.1		# seconds an event may land early or late
PICKUP_WINDOW = 0.45	# seconds after a touch that count as its pickup


class Trace:
    def __init__(self):
        self.map = None
        self.crc = None
        self.mode = None
        self.frames = []	# server times
        self.fires = []		# (time, entity, how)
        self.ents = {}		# key -> {'classname', 'targetname', 'times', 'states'}
        self.used = {}		# key -> [(time, other)]
        self.sounds = {}	# key -> [(time, channel, sample)]
        self.psounds = {}	# key -> [(time, channel, sample)] it played on the player
        self.prints = {}	# key -> [(time, text)]
        self.inv_times = []	# player inventory: times and full states
        self.inv_states = []
        self.health = {}	# key -> [(time, health, line)]
        self.counts = []	# [(time, (monsters, killed, secrets, found))]
        self.damage = []	# [(time, target, attacker, amount, line)]
        self.kills = []		# [(time, target, attacker, line)]
        self.rounds = set()	# lines of the D records sv_entfire damage wrote

    @property
    def start(self):
        """The time the runs are lined up on: the first stimulus."""
        if self.fires:
            return self.fires[0][0]
        return self.frames[0] if self.frames else 0.0

    def state_at(self, key, t):
        """The entity's state at server time t; None if absent."""
        ent = self.ents.get(key)
        if not ent:
            return None
        i = bisect.bisect_right(ent['times'], t + 1e-6) - 1
        return ent['states'][i] if i >= 0 else None

    def inventory_at(self, t):
        i = bisect.bisect_right(self.inv_times, t + 1e-6) - 1
        return self.inv_states[i] if i >= 0 else {}


def _vec(s):
    return tuple(float(x) for x in s.split())


def _text(s):
    """A centerprint as both games mean it: Hexen II breaks lines with '@'
    (the engine already wrote it as \\n), and neither game shows the
    spaces at the ends of a line."""
    return '\\n'.join(' '.join(part.split()) for part in s.split('\\n')).strip('\\n ')


def _other(name):
    return '#' if name.startswith('#') else name


def parse(text):
    """One trace file -> Trace.  Only the first map in the file is read."""
    tr = Trace()
    now = None
    inv = {}
    for n, line in enumerate(text.splitlines(), 1):
        if not line or line.startswith('#'):
            continue
        f = line.split('\t')
        kind = f[0]
        try:
            if kind == 'M':
                if tr.map is not None:
                    break
                tr.map, tr.crc, tr.mode = f[1], int(f[2]), int(f[3])
                continue
            if kind == 'T':
                now = float(f[1])
                tr.frames.append(now)
                continue
            if kind == 'F':
                tr.fires.append((float(f[1]), f[2], f[3]))
                if f[3] == 'damage':
                    tr.rounds.add(n + 1)	# SV_EntFire_f writes its D next
                continue
            if now is None:
                raise ValueError('%s before any T line' % kind)
            if kind in ('E', 'R'):
                key = f[1]
                ent = tr.ents.setdefault(key, {'classname': '', 'targetname': '',
                                               'times': [], 'states': []})
                if kind == 'E':
                    if len(f) != 12:
                        raise ValueError('E line has %d fields, not 12' % len(f))
                    # the spawn's names: a picked-up Quake rune blanks its classname
                    ent['classname'] = ent['classname'] or f[2]
                    ent['targetname'] = ent['targetname'] or f[3]
                    lo, hi = _vec(f[10]), _vec(f[11])
                    state = {'origin': _vec(f[4]), 'angles': _vec(f[5]), 'velocity': _vec(f[6]),
                             'solid': int(f[7]), 'movetype': int(f[8]), 'model': f[9],
                             'foot': ((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, lo[2]),
                             'size': tuple(h - l for h, l in zip(hi, lo))}
                else:
                    state = None
                if ent['times'] and ent['times'][-1] == now:
                    ent['states'][-1] = state
                else:
                    ent['times'].append(now)
                    ent['states'].append(state)
            elif kind == 'U':
                tr.used.setdefault(f[1], []).append((now, _other(f[2])))
            elif kind == 'C':
                tr.prints.setdefault(f[1], []).append((now, _text(f[2] if len(f) > 2 else '')))
            elif kind == 'S':
                tr.sounds.setdefault(f[1], []).append((now, int(f[2]), f[3]))
                by = f[4] if len(f) > 4 else ''
                if f[1] == 'player' and by[:1] in ('*', '@'):
                    tr.psounds.setdefault(by, []).append((now, int(f[2]), f[3]))
            elif kind == 'H':
                tr.health.setdefault(f[1], []).append((now, float(f[2]), n))
            elif kind == 'G':
                tr.counts.append((now, tuple(float(x) for x in f[1:5])))
            elif kind == 'K':
                tr.kills.append((now, f[1], f[2], n))
            elif kind == 'D':
                tr.damage.append((now, f[1], f[2], float(f[3]), n))
            elif kind == 'P':
                for kv in f[1:]:
                    k, v = kv.split('=', 1)
                    inv[k] = float(v)
                if tr.inv_times and tr.inv_times[-1] == now:
                    tr.inv_states[-1] = dict(inv)
                else:
                    tr.inv_times.append(now)
                    tr.inv_states.append(dict(inv))
            else:
                raise ValueError('unknown record %r' % kind)
        except (IndexError, ValueError) as err:
            raise ValueError('line %d: %s' % (n, err)) from None
    return tr


def present(state):
    """In the world: alive, and seen or solid.  A Quake func_episodegate on
    a fresh game stays alive with no model and no solid; that is absent."""
    return state is not None and bool(state['model'] or state['solid'])


def _angle_delta(a, b):
    d = (a - b) % 360.0
    return min(d, 360.0 - d)


def field_delta(field, a, b):
    """0 when equal; a distance for vectors; 1 for any other mismatch."""
    if field == 'present':
        return 0.0 if present(a) == present(b) else 1.0
    if not present(a) or not present(b):
        return 0.0	# 'present' reports it
    if field == 'foot' and not (a['solid'] and b['solid']):
        return 0.0	# no box in the world to stand on
    va, vb = a[field], b[field]
    if field in ('origin', 'velocity', 'foot'):
        return math.dist(va, vb)
    if field == 'angles':
        return math.sqrt(sum(_angle_delta(x, y) ** 2 for x, y in zip(va, vb)))
    return 0.0 if va == vb else 1.0


def _compare(ref, test, key, field, shifts, tol, slack, cuts):
    """(first, frames, maxdev) for one field with test's clock shifted by
    any of shifts.

    Both states only change at the times in cuts, so each stretch of ref
    frames away from them is checked once and counted whole."""
    frames, tframes = ref.frames, test.frames
    lo = bisect.bisect_left(frames, tframes[0] - min(shifts) - 1e-6)
    hi = bisect.bisect_right(frames, tframes[-1] - max(shifts) + 1e-6)
    near = set()
    for c in cuts:
        i = bisect.bisect_left(frames, c - 1e-6)
        near.update(range(i - slack - 1, i + slack + 2))
    limit = tol if field in ('origin', 'angles', 'velocity', 'foot') else 0.0
    first, count, maxdev = None, 0, 0.0
    i = lo
    while i < hi:
        j = i + 1
        if i not in near:
            while j < hi and j not in near:
                j += 1
        t = frames[i]
        a = ref.state_at(key, t)
        cands = []
        for shift in shifts:
            k = bisect.bisect_left(tframes, t + shift - 1e-6)
            cands += tframes[max(0, k - slack):k + slack + 1]
        k = bisect.bisect_left(tframes, t + shifts[0] - 1e-6)
        dev = min((field_delta(field, a, test.state_at(key, u)) for u in cands), default=math.inf)
        if dev > limit:
            count += j - i
            maxdev = max(maxdev, dev)
            if first is None:
                b = test.state_at(key, tframes[min(k, len(tframes) - 1)])
                first = (t - ref.start, _show(field, a), _show(field, b))
        i = j
    return first, count, maxdev


def _events(ref_list, test_list, shifts, start, part=None, window=None):
    """First mismatch between two event lists: (time, ref, test, count).
    An event matches at any of shifts.  part picks what of each event
    after its time is compared; window (lo, hi), in ref's time, is when
    both runs were tracing: an event outside it may have no counterpart
    only because the other run had stopped, or not yet started."""
    def pick(lst, sh):
        out = []
        for e in lst or []:
            t = e[0] - sh
            if window and not window[0] + EVENT_TOL <= t <= window[1] - EVENT_TOL:
                continue
            out.append((e[0],) + (e[1:] if part is None else tuple(e[i] for i in part)))
        return out
    ref_list = pick(ref_list, 0.0)
    test_list = pick(test_list, shifts[0])
    bad = 0
    first = None
    for i in range(max(len(ref_list), len(test_list))):
        a = ref_list[i] if i < len(ref_list) else None
        b = test_list[i] if i < len(test_list) else None
        same = (a is not None and b is not None and a[1:] == b[1:] and
                any(abs((b[0] - sh) - a[0]) <= EVENT_TOL + 1e-6 for sh in shifts))
        if same:
            continue
        bad += 1
        if first is None:
            t = (a or (b[0] - shifts[0],))[0]
            first = (t - start, _event_text(a), _event_text(b))
    return first, bad


def _event_text(e):
    return 'none' if e is None else ' '.join(str(x) for x in e[1:])


BITFIELDS = ('items', 'rings', 'serverflags')


def pickups(tr):
    """{entity: (time, gives)} for every entity sv_entfire touched: what
    the player's inventory gained in the next PICKUP_WINDOW.  Only gains,
    each at its peak: a pickup gives, and what falls meanwhile is something
    else (Quake's megahealth rotting by one a second).  Bitfields give
    their new bits."""
    out = {}
    for t, key, how in tr.fires:
        if how != 'touch':
            continue
        before = tr.inventory_at(t)
        # the most of each field in the window: a gain that starts to fall
        # in it still counts whole
        i = bisect.bisect_right(tr.inv_times, t + 1e-6)
        j = bisect.bisect_right(tr.inv_times, t + PICKUP_WINDOW + 1e-6)
        after = dict(before)
        for state in tr.inv_states[i:j]:
            for k, v in state.items():
                if k in BITFIELDS:
                    after[k] = float(int(after.get(k, 0.0)) | int(v))
                else:
                    after[k] = max(after.get(k, v), v)
        gave = []
        for k in sorted(set(before) | set(after)):
            a, b = before.get(k, 0.0), after.get(k, 0.0)
            if k in BITFIELDS:
                new = int(b) & ~int(a)
                if new:
                    gave.append('%s|%d' % (k, new))
            elif k != 'weapon' and b > a:
                gave.append('%s+%g' % (k, b - a))
        out[key] = (t, ' '.join(gave))
    return out


def diff(ref, test, fields=DEFAULT_FIELDS, tol=1.0, slack=1):
    """Every (entity, field) where test strays from ref.

    An entity runs on one of these clocks: its own sv_entfire (an item
    picked up in turn), the sv_entfire of whatever uses it (the door a
    key's pickup opens), the first sv_entfire (a door a button opens) or
    the map's (a train that starts itself at load).  The runs load in
    different times and the cfg waits frames, not server ticks, so the
    clocks drift apart between runs; each entity is compared on the one
    that fits it best.

    Returns dicts: key, classname (pure Quake's), field, time (seconds
    after the stimulus), ref, test (the values then), frames (how many
    frames or events differ), maxdev (the largest distance seen) and clock
    ("own", "via <entity>", "stimulus", "map", or "mixed": every one of
    those that applies, each move on whichever fits)."""
    out = []
    if not ref.frames or not test.frames:
        return out
    stimulus = [('stimulus', test.start - ref.start), ('map', 0.0)]
    ref_fired = {k: t for t, k, _ in reversed(ref.fires)}
    test_fired = {k: t for t, k, _ in reversed(test.fires)}
    state_fields = [f for f in fields if f in STATE_FIELDS]
    ref_gives, test_gives = pickups(ref), pickups(test)
    keys = set(ref.ents) | set(test.ents) | set(ref.used) | set(test.used)
    keys |= set(ref.sounds) | set(test.sounds) | set(ref_gives) | set(test_gives)
    keys |= set(ref.prints) | set(test.prints) | set(ref.psounds) | set(test.psounds)
    keys = {k for k in keys if k[:1] in ('*', '@')}
    for key in sorted(keys, key=_keyorder):
        cls = (ref.ents.get(key) or test.ents.get(key) or {}).get('classname', '')
        point = key.startswith('@')
        mine = [f for f in state_fields if not (point and f in BRUSH_ONLY) and
                not (not point and f == 'foot')]
        best = None
        clocks = list(stimulus)
        if key in ref_fired and key in test_fired:
            # set off on its own (an item picked up in turn): its own clock,
            # one for each time the plan sets it off (a door touched for its
            # message, then used), matched in order
            own = [tt - rt for (rt, rk, _), (tt, tk, _) in
                   zip([f for f in ref.fires if f[1] == key], [f for f in test.fires if f[1] == key])]
            for sh in reversed(own):
                if all(abs(sh - c) > 1e-6 for _, c in clocks):
                    clocks.insert(0, ('own', sh))
        sources = _users(ref, key) or _partners(ref, key)
        for other in sources:
            if other in ref_fired and other in test_fired:
                # set off, through a chain of uses, by something set off on
                # its own (the doors a key's pickup opens): that one's clock
                clocks.append(('via ' + other, test_fired[other] - ref_fired[other]))
        clocks += _use_clocks(ref, test, key, [sh for _, sh in clocks])
        if len(clocks) > 2:
            # set off more than one way (a door a button opens and a
            # pickup's trigger closes): each move on its own setter's clock
            clocks.append(('mixed', tuple(sh for _, sh in clocks)))
        for clock, shift in clocks:
            shifts = shift if isinstance(shift, tuple) else (shift,)
            cuts = list(ref.ents.get(key, {}).get('times', ()))
            cuts += [u - sh for u in test.ents.get(key, {}).get('times', ()) for sh in shifts]
            res = [(f, _compare(ref, test, key, f, shifts, tol, slack, cuts)) for f in mine]
            for f, lists, part in (('used', (ref.used, test.used), None),
                                    ('sound', (ref.sounds, test.sounds), (1,)),
                                    ('sample', (ref.sounds, test.sounds), (2,)),
                                    ('psound', (ref.psounds, test.psounds), (1,)),
                                    ('psample', (ref.psounds, test.psounds), (2,)),
                                    ('print', (ref.prints, test.prints), None)):
                if f in fields:
                    window = (max(ref.frames[0], test.frames[0] - min(shifts)),
                              min(ref.frames[-1], test.frames[-1] - max(shifts)))
                    first, bad = _events(lists[0].get(key), lists[1].get(key), shifts, ref.start,
                                         part, window)
                    res.append((f, (first, bad, 0.0)))
            total = sum(r[1] for _, r in res)
            if best is None or total < best[0]:
                best = (total, clock, res)
            if not total:
                break
        rows = best[2]
        if 'gives' in fields and (key in ref_gives or key in test_gives):
            a = ref_gives.get(key, (None, ''))
            b = test_gives.get(key, (None, ''))
            if bool(a[1]) != bool(b[1]):
                rows = rows + [('gives', (((a[0] or b[0]) - ref.start, a[1] or 'nothing',
                                           b[1] or 'nothing'), 1, 0.0))]
        for field, (first, count, maxdev) in rows:
            if first:
                out.append({'key': key, 'classname': cls, 'field': field,
                            'time': round(first[0], 4), 'ref': first[1], 'test': first[2],
                            'frames': count, 'maxdev': round(maxdev, 2), 'clock': best[1]})
    return out


def _users(tr, key, depth=4):
    """Every map entity whose use chain reaches key, nearest first."""
    seen, out, level = {key}, [], [key]
    for _ in range(depth):
        nxt = []
        for k in level:
            for o in sorted({o for _, o in tr.used.get(k, ())}):
                if o not in seen and o[:1] in ('*', '@'):
                    seen.add(o)
                    nxt.append(o)
        out += nxt
        level = nxt
    return out


def _partners(tr, key, ticks=3):
    """For an entity nothing uses: what was used just as it began each
    move, and whatever set that off.  A Quake door linked to another
    moves when its master's use runs, with no use of its own."""
    uses = sorted((t, k) for k, lst in tr.used.items() for t, _ in lst if k != key)
    times = [t for t, _ in uses]
    out = []
    for c in tr.ents.get(key, {}).get('times', ())[1:]:
        lo = bisect.bisect_left(times, c - ticks / 72.0 - 1e-6)
        hi = bisect.bisect_right(times, c + 1e-6)
        for _, k in uses[lo:hi]:
            for o in [k] + _users(tr, k):
                if o not in out and o != key:
                    out.append(o)
    return out


def _use_clocks(ref, test, key, shifts):
    """For an entity used by one the gamecode spawned (a trigger's
    delay), which has no clock: each use's own, matched in order, where it
    is within EVENT_TOL of a clock it already has.  A delay rounds to the
    tick differently from run to run; a later use than that is still a
    'used' difference."""
    out = []
    for (rt, ru), (tt, tu) in zip(ref.used.get(key, ()), test.used.get(key, ())):
        if not (ru.startswith('#') and tu.startswith('#')):
            continue
        sh = tt - rt
        if any(abs(sh - s) <= EVENT_TOL for s in shifts) and \
           all(abs(sh - c) > 1e-6 for _, c in out) and all(abs(sh - s) > 1e-6 for s in shifts):
            out.append(('use', sh))
    return out


def _keyorder(key):
    return ({'*': 0, '@': 1}.get(key[:1], 2), int(key[1:]) if key[1:].isdigit() else 0, key)


def _show(field, state):
    if state is None:
        return 'absent'
    if field == 'present':
        return 'present' if present(state) else 'absent'
    v = state[field]
    if isinstance(v, tuple):
        return ' '.join('%g' % x for x in v)
    return str(v) if v != '' else '-'


# ---------------------------------------------------------------- stage 3

TELEPORT = 100.0	# a move this long between two records is a teleport


def item_keys(tr):
    """The map's items and weapons, by this trace's classnames: pure
    Quake's, since a crossover mode's are the Hexen II items they became."""
    return {k for k, e in tr.ents.items() if e['classname'].startswith(('item_', 'weapon_'))}


def aggregates(tr, items=None):
    """Stage 3: {key: {field: value}} for each map monster, and the map's
    totals under the key "map".  The run hits every monster with the same
    damage rounds (crossover_trace.DAMAGE_ROUNDS), so what each takes and
    when it falls are the script's, unless the AI got there first: a
    monster woken by a trigger attacks the player (god mode, so to no
    effect), a grenade catches its neighbour, a train crushes one that
    walked a few units further than last time.
      spawned     there once the map has loaded
      size        its box, absmax - absmin, as it spawned
      health      its health as it spawned
      killed      Killed was called on it, or its health went to 0 or
                  below (Quake's Chthon dies without Killed); after that
                  nothing is counted, since a Hexen II corpse or head
                  has health again
      ai          anything but the damage rounds hurt it before it fell:
                  a monster, a crushing mover, the slime it stands in
      hits        the damage rounds it took to fall (0: never fell)
      damage      the health it lost, each drop counted down to 0 only:
                  past that is overkill, and Quake's Killed() sets a dead
                  monster's health to -99 where Hexen II's does not
      teleported  it moved more than TELEPORT units at once while alive or
                  in the frame it died (a closet), not after
      dealt       the damage it asked T_Damage to do to the player (a
                  telefrag is the teleporter's in Quake, the monster's in
                  Hexen II, and monsters hurting monsters is "ai")
    Map: monsters, kills and secrets, found (the counts the gamecode keeps,
    at the end), items (of the entities `items` names, by default this
    trace's item_keys(), how many are gone by the end), taken
    and dealt_total (damage and dealt summed over the monsters)."""
    out = {}
    first = tr.frames[0] if tr.frames else 0.0
    hits = {}
    for t, key, how in tr.fires:
        if how == 'damage':
            hits.setdefault(key, []).append(t)
    keys = set(tr.health) | {k for k, e in tr.ents.items() if e['classname'].startswith('monster_')}
    for key in keys:
        ent = tr.ents.get(key, {'classname': '', 'times': [], 'states': []})
        hs = tr.health.get(key, [])
        a = {'classname': ent['classname']}
        st = ent['states'][0] if ent['states'] else None
        a['spawned'] = bool(st) and ent['times'][0] <= first + 1e-6
        a['size'] = None
        if ent['states']:
            for s0 in ent['states']:
                if s0:
                    a['size'] = s0['size']
                    break
        a['health'] = hs[0][1] if hs else None
        # by line, not time: sv_entfire's D and K come after the H lines
        # of the frame they are timed with
        # alive first: Quake's Chthon has health 0 until boss_awake
        up = next((i for i, (_, h, _) in enumerate(hs) if h > 0), len(hs))
        deaths = [(n, t) for t, h, n in hs[up:] if h <= 0][:1] + \
                 [(n, t) for t, tgt, _, n in tr.kills if tgt == key][:1]
        dead = min(deaths) if deaths else None
        a['killed'] = dead is not None
        a['ai'] = any(tgt == key and n not in tr.rounds and (dead is None or n < dead[0])
                      for _, tgt, att, _, n in tr.damage)
        a['hits'] = sum(1 for t in hits.get(key, ()) if dead is not None and t <= dead[1] + 1e-6)
        alive = [h for _, h, n in hs[up:] if dead is None or n < dead[0]]
        a['damage'] = sum(max(0.0, p - max(h, 0.0)) for p, h in zip(alive, alive[1:]))
        if dead is not None and alive:
            a['damage'] += max(alive[-1], 0.0)	# the killing blow, down to 0
        # alive, and the frame it died in (a closet that opens as the
        # damage rounds kill what is in it), not after: a corpse rides
        # a teleporter, a gib flies
        last = None
        if dead is not None:
            i = bisect.bisect_right(tr.frames, dead[1] + 1e-6)
            last = tr.frames[i] if i < len(tr.frames) else dead[1]
        moved = [s1['origin'] for t, s1 in zip(ent['times'], ent['states'])
                 if s1 and (last is None or t <= last + 1e-6)]
        a['teleported'] = any(math.dist(p, q) > TELEPORT for p, q in zip(moved, moved[1:]))
        a['dealt'] = sum(amt for _, tgt, att, amt, _ in tr.damage if att == key and tgt == 'player')
        out[key] = a
    counts = tr.counts[-1][1] if tr.counts else (0, 0, 0, 0)
    end = tr.frames[-1] if tr.frames else 0.0
    items = sum(1 for k in (item_keys(tr) if items is None else items)
                if not present(tr.state_at(k, end)))
    out['map'] = {'classname': '(map)', 'monsters': counts[0], 'kills': counts[1],
                  'secrets': counts[2], 'found': counts[3], 'items': items,
                  'taken': sum(a['damage'] for a in out.values() if 'damage' in a),
                  'dealt_total': sum(a['dealt'] for a in out.values() if 'dealt' in a)}
    return out


def _agg_text(v):
    if v is None:
        return 'none'
    if isinstance(v, bool):
        return 'yes' if v else 'no'
    if isinstance(v, tuple):
        return ' '.join('%g' % x for x in v)
    return '%g' % v


# What the AI decides, so compared loosely: within LOOSE_ABS points, or
# LOOSE_REL of the larger.  A monster that never attacks where Quake's
# does, or deals ten times the damage, still shows.
LOOSE = ('dealt', 'taken', 'dealt_total')
LOOSE_ABS = 30.0
LOOSE_REL = 0.5


def _agg_same(a, b, loose=False):
    if loose and a is not None and b is not None:
        return abs(a - b) <= max(LOOSE_ABS, LOOSE_REL * max(abs(a), abs(b)))
    if isinstance(a, tuple) and isinstance(b, tuple):
        return max(abs(x - y) for x, y in zip(a, b)) <= 0.5
    if isinstance(a, (int, float)) and isinstance(b, (int, float)) and \
            not isinstance(a, bool) and not isinstance(b, bool):
        return abs(a - b) <= 0.5
    return a == b


def diff_aggregates(ref, test):
    """Stage 3's rows, shaped as diff()'s: every monster and map total
    where test's aggregate is not pure Quake's.  The class is pure
    Quake's; a monster only one run has is a "spawned" row alone.  The
    fields in LOOSE are the AI's, compared loosely; so are a monster's
    hits and damage once anything but the damage rounds hurt it in
    either run ("ai"): then hits are not compared, and damage is loose."""
    keys = item_keys(ref)
    ra, ta = aggregates(ref, keys), aggregates(test, keys)
    out = []
    for key in sorted(set(ra) | set(ta), key=_keyorder):
        a, b = ra.get(key), ta.get(key)
        cls = (a or b)['classname'] if key != 'map' else '(map)'
        if a is None or b is None or a.get('spawned') != b.get('spawned'):
            fields = ['spawned']
            a = a or {'spawned': False}
            b = b or {'spawned': False}
        else:
            fields = MAP_FIELDS if key == 'map' else MONSTER_FIELDS[1:]
        ai = a.get('ai') or b.get('ai')
        for field in fields:
            if field == 'hits' and ai:
                continue
            if not _agg_same(a.get(field), b.get(field), field in LOOSE or (field == 'damage' and ai)):
                out.append({'key': key, 'classname': cls, 'field': field, 'time': 0.0,
                            'ref': _agg_text(a.get(field)), 'test': _agg_text(b.get(field)),
                            'frames': 1, 'maxdev': 0.0, 'clock': 'aggregate'})
    return out


# ---------------------------------------------------------------- allowlist

def parse_allowlist(text):
    """Tab-separated: mode  map  entity  field  reason.  map and field are
    fnmatch patterns; entity is `*n` or `@i` (one entity of the map) or a
    classname pattern (pure Quake's classname); the reason says why the
    difference is deliberate and which issue or maintainer decision it
    comes from, and may not be empty."""
    rules = []
    for n, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        cols = line.split('\t')
        if len(cols) != 5:
            raise ValueError('allowlist line %d: %d columns, need 5 tab-separated' % (n, len(cols)))
        mode, mapname, key, field, reason = (c.strip() for c in cols)
        if not reason:
            raise ValueError('allowlist line %d: no reason given' % n)
        if mode not in ('cross', 'maps', '*'):
            raise ValueError('allowlist line %d: mode %r is not cross, maps or *' % (n, mode))
        if not any(fnmatch.fnmatchcase(f, field) for f in FIELDS):
            raise ValueError('allowlist line %d: field %r matches no field' % (n, field))
        rules.append({'mode': mode, 'map': mapname, 'key': key, 'field': field,
                      'reason': reason, 'line': n})
    return rules


def _entity_match(pattern, d):
    """`*n` and `@i` are that entity exactly (so *1 is not *21); anything
    else is a classname pattern, and `*` alone matches every entity."""
    if re.fullmatch(r'[*@]\d+', pattern):
        return d['key'] == pattern
    return fnmatch.fnmatchcase(d.get('classname', ''), pattern)


def allowed(rules, mode, mapname, d):
    for r in rules:
        if (fnmatch.fnmatchcase(mode, r['mode']) and fnmatch.fnmatchcase(mapname, r['map']) and
                _entity_match(r['key'], d) and fnmatch.fnmatchcase(d['field'], r['field'])):
            return r
    return None


def table(rows):
    """Rows of a diff as a plain text table, grouped by classname."""
    if not rows:
        return 'no differences\n'
    head = ('class', 'entity', 'field', 't', 'quake', 'this mode', 'frames', 'max')
    lines = [head]
    for d in sorted(rows, key=lambda d: (d['classname'], _keyorder(d['key']), d['field'])):
        lines.append((d['classname'], d['key'], d['field'], '%.2f' % d['time'], d['ref'],
                      d['test'], str(d['frames']), '%g' % d['maxdev']))
    widths = [max(len(r[i]) for r in lines) for i in range(len(head))]
    return ''.join('  '.join(c.ljust(w) for c, w in zip(r, widths)).rstrip() + '\n' for r in lines)

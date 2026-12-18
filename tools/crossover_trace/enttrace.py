# SPDX-License-Identifier: GPL-2.0-or-later
"""Read sv_enttrace files and diff two of them (GitHub #1195).

The engine writes the trace (engine/h2shared/pr_edict.c, SV_EntTrace and
SV_EntFire_f).  One line per record, tab separated:

    # enttrace 1                       header
    M  <map>  <progs crc>  <quake mode>  a map started
    T  <sv.time>                       a server frame ran
    F  <sv.time>  <entity>  <how>      sv_entfire set an entity off
    E  *<n>  <classname>  <targetname>  <ox oy oz>  <ax ay az>  <vx vy vz>  <solid>  <movetype>
                                       brush entity *n changed this frame
    R  *<n>                            brush entity *n went away

An E line holds until the entity's next E or R line.  Entities are keyed by
their brush model, "*n", which names the same entity under every progs;
edict numbers do not.

The diff lines two runs up on their first F line (the stimulus), so a few
frames' difference in load time does not matter, and compares each field
frame by frame.  Hexen II and Quake think on the same 72 Hz server tick but
can land a move one tick apart, so a field only differs if no frame within
`slack` ticks of the other run's matches it.
"""
import bisect
import fnmatch
import math
import re

FIELDS = ('present', 'origin', 'angles', 'solid', 'velocity', 'movetype')
DEFAULT_FIELDS = ('present', 'origin', 'angles', 'solid')


class Trace:
    def __init__(self):
        self.map = None
        self.crc = None
        self.mode = None
        self.frames = []	# server times
        self.fires = []		# (time, entity, how)
        self.ents = {}		# key -> {'classname', 'targetname', 'times', 'states'}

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


def _vec(s):
    return tuple(float(x) for x in s.split())


def parse(text):
    """One trace file -> Trace.  Only the first map in the file is read."""
    tr = Trace()
    now = None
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
            elif kind == 'T':
                now = float(f[1])
                tr.frames.append(now)
            elif kind == 'F':
                tr.fires.append((float(f[1]), f[2], f[3]))
            elif kind in ('E', 'R'):
                if now is None:
                    raise ValueError('%s before any T line' % kind)
                key = f[1]
                ent = tr.ents.setdefault(key, {'classname': '', 'targetname': '',
                                               'times': [], 'states': []})
                if kind == 'E':
                    if len(f) != 9:
                        raise ValueError('E line has %d fields, not 9' % len(f))
                    ent['classname'], ent['targetname'] = f[2], f[3]
                    state = {'present': True, 'origin': _vec(f[4]), 'angles': _vec(f[5]),
                             'velocity': _vec(f[6]), 'solid': int(f[7]), 'movetype': int(f[8])}
                else:
                    state = None
                if ent['times'] and ent['times'][-1] == now:
                    ent['states'][-1] = state
                else:
                    ent['times'].append(now)
                    ent['states'].append(state)
            else:
                raise ValueError('unknown record %r' % kind)
        except (IndexError, ValueError) as err:
            raise ValueError('line %d: %s' % (n, err)) from None
    return tr


def _angle_delta(a, b):
    d = (a - b) % 360.0
    return min(d, 360.0 - d)


def field_delta(field, a, b):
    """0 when equal; a distance for vectors; 1 for any other mismatch."""
    if a is None or b is None:
        if field == 'present':
            return 0.0 if (a is None) == (b is None) else 1.0
        return 0.0	# 'present' reports it
    va, vb = a[field], b[field]
    if field in ('origin', 'velocity'):
        return math.dist(va, vb)
    if field == 'angles':
        return math.sqrt(sum(_angle_delta(x, y) ** 2 for x, y in zip(va, vb)))
    return 0.0 if va == vb else 1.0


def _compare(ref, test, key, field, shift, tol, slack):
    """(first, frames, maxdev) for one field with test's clock shifted."""
    tframes = test.frames
    first = None
    count = 0
    maxdev = 0.0
    for t in ref.frames:
        if t + shift < tframes[0] - 1e-6:
            continue	# before the other run's trace began
        if t + shift > tframes[-1]:
            break
        a = ref.state_at(key, t)
        j = bisect.bisect_left(tframes, t + shift - 1e-6)
        cands = tframes[max(0, j - slack):j + slack + 1]
        devs = [field_delta(field, a, test.state_at(key, u)) for u in cands]
        dev = min(devs) if devs else math.inf
        if dev <= (tol if field in ('origin', 'angles', 'velocity') else 0.0):
            continue
        count += 1
        maxdev = max(maxdev, dev)
        if first is None:
            b = test.state_at(key, tframes[min(j, len(tframes) - 1)])
            first = (t - ref.start, _show(field, a), _show(field, b))
    return first, count, maxdev


def diff(ref, test, fields=DEFAULT_FIELDS, tol=1.0, slack=1):
    """Every (entity, field) where test strays from ref.

    An entity runs on one of two clocks: the stimulus (a door a button
    opens) or the map's (a train that starts itself at load).  The runs
    load in different times, so the two clocks differ between them; each
    entity is compared on the one that fits it better.

    Returns dicts: key, classname, field, time (seconds after the stimulus),
    ref, test (the values then), frames (how many frames differ), maxdev
    (the largest distance seen) and clock ("stimulus" or "map")."""
    out = []
    if not ref.frames or not test.frames:
        return out
    clocks = [('stimulus', test.start - ref.start), ('map', 0.0)]
    for key in sorted(set(ref.ents) | set(test.ents), key=_keyorder):
        cls = (ref.ents.get(key) or test.ents.get(key))['classname']
        best = None
        for clock, shift in clocks:
            res = [(field, _compare(ref, test, key, field, shift, tol, slack)) for field in fields]
            total = sum(r[1] for _, r in res)
            if best is None or total < best[0]:
                best = (total, clock, res)
            if not total:
                break
        for field, (first, count, maxdev) in best[2]:
            if first:
                out.append({'key': key, 'classname': cls, 'field': field,
                            'time': round(first[0], 4), 'ref': first[1], 'test': first[2],
                            'frames': count, 'maxdev': round(maxdev, 2), 'clock': best[1]})
    return out


def _keyorder(key):
    return (0, int(key[1:])) if key[1:].isdigit() else (1, key)


def _show(field, state):
    if state is None:
        return 'absent'
    if field == 'present':
        return 'present'
    v = state[field]
    if isinstance(v, tuple):
        return ' '.join('%g' % x for x in v)
    return str(v)


# ---------------------------------------------------------------- allowlist

def parse_allowlist(text):
    """Tab-separated: mode  map  entity  field  reason.  map and field are
    fnmatch patterns; entity is `*n` (one brush entity) or a classname
    pattern; the reason says why the difference is deliberate and which
    issue or maintainer decision it comes from, and may not be empty."""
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
    """`*n` is that brush entity exactly (so *1 is not *21); anything else
    is a classname pattern, and `*` alone matches every entity."""
    if re.fullmatch(r'\*\d+', pattern):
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

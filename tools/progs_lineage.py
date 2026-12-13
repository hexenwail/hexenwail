#!/usr/bin/env python3
"""
progs_lineage.py -- where each difference between a reference progs.dat and
ours came from (#167).

  progs_lineage.py <reference> <reference-source> <upstream> <ours> [--json FILE]

progs_audit.py says which functions differ between a reference build (say
Raven's HexenWorld 0.15 hwprogs.dat) and ours.  This says why, by checking
each differing function against two more builds:

  reference-source  the reference's own source release, compiled (Raven's
                    hw-src-release, which is not byte-for-byte the 0.15
                    binary)
  upstream          uHexen2's tree for the same progs, compiled

and putting it in the first class it fits:

  raven-source  ours matches the reference's source release: Raven changed
                it after the binary shipped
  upstream      ours matches uHexen2: an upstream fix we carry
  hexenwail     ours matches neither: a change of this fork's own, to be
                accounted for in gamecode/README

Each function is compared as progs_audit.normalized() reads it: qcdis
--pseudo text with jump targets relative to the function's start and
temporaries' offsets blanked, so two compilers' allocation choices do not
count as a difference.  A function present on one side only is "added" or
"removed" and classed the same way.

Exit status: 0 when nothing is in the hexenwail class, 1 when something is
(each needs a reason in gamecode/README), 2 on a usage error.

The compiled baselines come from hcc, as .#gamecode builds hw and siege
(with hcc-hw; h2 and portals are built by jsHexen2-hcc since #796):
  hcc -src <tree> -os -oi -on
docs/HW_GAMECODE_AUDIT.md has the full recipe, the provenance of the
reference files, and the result for hw/ and siege/.
"""
import argparse
import collections
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import progs_audit  # noqa: E402
import qcdis  # noqa: E402

CLASSES = ('raven-source', 'upstream', 'hexenwail')


def classify(paths):
    progs = {k: qcdis.Progs(v) for k, v in paths.items()}
    tables = {k: progs_audit.table(p) for k, p in progs.items()}
    cache = {}

    def body(k, name):
        t = tables[k].get(name)
        if t is None:
            return None
        if t['first'] < 0:
            return ('builtin', t['first'])
        if (k, name) not in cache:
            cache[(k, name)] = tuple(progs_audit.normalized(progs[k], name, t['first']))
        return cache[(k, name)]

    out = collections.defaultdict(list)
    for name in sorted(set(tables['ref']) | set(tables['ours'])):
        o, r = body('ours', name), body('ref', name)
        if o == r:
            continue
        if o == body('src', name):
            cls = 'raven-source'
        elif o == body('up', name):
            cls = 'upstream'
        else:
            cls = 'hexenwail'
        kind = 'removed' if o is None else 'added' if r is None else 'changed'
        where = (tables['ours'].get(name) or tables['ref'].get(name))['file']
        out[cls].append({'name': name, 'kind': kind, 'file': where})
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('reference')
    ap.add_argument('reference_source')
    ap.add_argument('upstream')
    ap.add_argument('ours')
    ap.add_argument('--json', help='write the classification here')
    a = ap.parse_args(argv)
    out = classify({'ref': a.reference, 'src': a.reference_source,
                    'up': a.upstream, 'ours': a.ours})
    for cls in CLASSES:
        kinds = collections.Counter(x['kind'] for x in out[cls])
        print('%-13s %4d  %s' % (cls, len(out[cls]),
                                 ', '.join('%s %d' % kv for kv in sorted(kinds.items()))))
    for x in out['hexenwail']:
        print('  hexenwail: %-32s %-8s %s' % (x['name'], x['kind'], x['file']))
    if a.json:
        with open(a.json, 'w') as f:
            json.dump({c: out[c] for c in CLASSES}, f, indent=1)
    return 1 if out['hexenwail'] else 0


if __name__ == '__main__':
    sys.exit(main())

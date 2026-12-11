#!/usr/bin/env python3
"""
Compare two progs.dat files function by function: a reference build (Raven's
shipped bytecode) against ours.  The method GitHub #167 sets out for the hw
and siege trees, and the one the h2/portals audit used.

  tier 1  the function table: names, parameter counts, builtin numbers.
  tier 2  each shared function's `qcdis.py --pseudo` text, which collapses
          temporaries, with jump targets made relative to the function and
          unnamed temporaries' offsets blanked, so neither a different
          allocation nor code inserted elsewhere in the file shows up as a
          difference.

Usage:
  progs_audit.py <reference.dat> <ours.dat> [--out DIR]

Prints a summary; with --out, also writes DIR/summary.txt and one unified
diff per differing function under DIR/diffs/.  Exit status 0 when every
shared function is identical and neither side has a function the other
lacks, 1 when anything differs, 2 on a refused input.

It refuses a reference that carries a HexenwailGamecode_* stamp function:
that file is one of our own builds, not Raven's, and comparing against it
proves nothing.  A test install's hw/hwprogs.dat once looked like Raven's
and was an August 2026 Hexenwail build (#167).  --allow-own-build overrides
that, for comparing two of our own builds on purpose.

Stock python3, no dependencies beyond tools/qcdis.py beside it.
"""
import argparse
import difflib
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qcdis  # noqa: E402

STAMP = 'HexenwailGamecode_'

JUMP = re.compile(r'(-> |goto )(\d+)')
TEMP = re.compile(r'\b([gt])\d+\b')


def normalized(p, name, first):
    """--pseudo text with the two things one inserted statement anywhere in
    the file shifts taken out: absolute jump targets become offsets from the
    function's first statement, and unnamed temporaries' global offsets
    (g52682, t901) become g#/t#.  Without this a one-line change elsewhere
    makes hundreds of functions "differ"."""
    out = []
    for line in qcdis.pseudo(p, name, maxst=100000).splitlines()[1:]:
        line = JUMP.sub(lambda m: '%s@%d' % (m.group(1), int(m.group(2)) - first), line)
        out.append(TEMP.sub(lambda m: m.group(1) + '#', line))
    return out


def table(p):
    t = {}
    for f in p.functions:
        first, _parm_start, locals_, _profile, s_name, s_file, numparms = f
        name = p.string(s_name)
        if name:
            t.setdefault(name, dict(first=first, locals=locals_,
                                    numparms=numparms, file=p.string(s_file)))
    return t


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('reference')
    ap.add_argument('ours')
    ap.add_argument('--out')
    ap.add_argument('--allow-own-build', action='store_true')
    a = ap.parse_args(argv)

    try:
        ref, our = qcdis.Progs(a.reference), qcdis.Progs(a.ours)
    except (OSError, qcdis.ProgsError) as e:
        print('progs_audit: %s' % e, file=sys.stderr)
        return 2
    tr, to = table(ref), table(our)

    stamps = sorted(n for n in tr if n.startswith(STAMP))
    if stamps and not a.allow_own_build:
        print('progs_audit: %s is one of our own builds (%s), not a reference; '
              'pass --allow-own-build to compare it anyway'
              % (a.reference, ', '.join(stamps)), file=sys.stderr)
        return 2

    # Our stamp function is ours by design: leave it out of the comparison.
    only_r = sorted(n for n in set(tr) - set(to) if not n.startswith(STAMP))
    only_o = sorted(n for n in set(to) - set(tr) if not n.startswith(STAMP))
    shared = sorted(set(tr) & set(to))

    sig = []
    for n in shared:
        x, y = tr[n], to[n]
        if (x['first'] < 0) != (y['first'] < 0) or \
                (x['first'] < 0 and x['first'] != y['first']):
            sig.append((n, 'builtin', x['first'], y['first']))
        elif x['numparms'] != y['numparms']:
            sig.append((n, 'numparms', x['numparms'], y['numparms']))

    same, differ, diffs = 0, [], {}
    for n in shared:
        if tr[n]['first'] < 0 or to[n]['first'] < 0:
            continue
        pr = normalized(ref, n, tr[n]['first'])
        po = normalized(our, n, to[n]['first'])
        if pr == po:
            same += 1
        else:
            differ.append(n)
            diffs[n] = '\n'.join(difflib.unified_diff(
                pr, po, 'reference/' + n, 'ours/' + n, lineterm='', n=2)) + '\n'

    lines = [
        'reference %s: %d functions, crc %d' % (a.reference, len(tr), ref.crc),
        'ours      %s: %d functions, crc %d' % (a.ours, len(to), our.crc),
        'shared %d; only in the reference %d; only in ours %d'
        % (len(shared), len(only_r), len(only_o)),
        'signature differences %d' % len(sig),
        'code functions compared %d: identical %d, differing %d'
        % (same + len(differ), same, len(differ)),
    ]
    if only_r:
        lines.append('only in the reference: ' + ' '.join(only_r))
    if only_o:
        lines.append('only in ours: ' + ' '.join(only_o))
    for s in sig:
        lines.append('signature: %s %s reference=%s ours=%s' % s)
    for n in differ:
        lines.append('differs: %-40s %s' % (n, to[n]['file']))
    text = '\n'.join(lines) + '\n'
    sys.stdout.write(text)

    if a.out:
        os.makedirs(os.path.join(a.out, 'diffs'), exist_ok=True)
        with open(os.path.join(a.out, 'summary.txt'), 'w') as f:
            f.write(text)
        for n, d in diffs.items():
            with open(os.path.join(a.out, 'diffs', n + '.diff'), 'w') as f:
                f.write(d)
    return 1 if (only_r or only_o or sig or differ) else 0


if __name__ == '__main__':
    sys.exit(main())

#!/usr/bin/env python3
"""Exercise the offline save importer with synthetic v5 hubs and v6 gamecode."""

from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest

from import_jshexen2 import import_slot


def image():
    # Minimal QuakeC image: save globals, typed fields and a named think
    # function. Include a non-save global; ED_ParseGlobals can write to it
    # but it must never be accepted from a save.
    strings = bytearray(b'\0')

    def string(name):
        pos = len(strings)
        strings.extend(name.encode('ascii') + b'\0')
        return pos

    def defs(items):
        return b''.join(struct.pack('<HHi', kind, i * 3, string(key))
                        for i, (key, kind) in enumerate(items))

    globals_ = defs([('mapname', 0x8001), ('time', 0x8002), ('self', 0x8004), ('constant', 2)])
    fields = defs([('classname', 1), ('health', 2), ('playerclass', 2), ('origin', 3),
                   ('inventory', 2), ('cnt_tome', 2), ('puzzle_inv1', 1), ('think', 6),
                   ('owner', 4), ('netname', 1), ('targetfield', 5)])
    functions = bytes(36) + struct.pack('<7i8B', 0, 0, 0, 0, string('Think'), 0, 0, *bytes(8))
    fd = 60 + len(globals_)
    fn = fd + len(fields)
    st = fn + len(functions)
    header = struct.pack('<15i', 6, 0, 60, 0, 60, len(globals_) // 8, fd, len(fields) // 8,
                         fn, 2, st, len(strings), st + len(strings), 12, 33)
    return header + globals_ + fields + functions + strings + bytes(48)


INFO = b'5\nHub\n' + b'0.000000\n' * 16 + b'2\nkeep2\n40.125\n1\n0\n0\n0\n0\n2\n-1\n-2147483648\n'
STYLES = b'2abc\n' + b'm\n' * 62 + b'a\n'
EDICTS = (b'-1\n{\n"mapname" "keep2"\n"time" "40.125"\n"self" "4"\n}\n'
          b'1\n{\n"classname" "player"\n"health" "97"\n"playerclass" "2"\n'
          b'"inventory" "6.000000"\n"cnt_tome" "4"\n"puzzle_inv1" "amulet"\n'
          b'"netname" "\xc1\nPlayer"\n"origin" "1 2 -3.5"\n}\n'
          b'2\n{\n}\n4\n{\n"think" "Think"\n"owner" "1"\n"targetfield" "health"\n}\n')
PREFIX = b'5\nHub\n2.000000\nkeep2\n40.125\n' + STYLES
MAP = PREFIX + b'Effects: 0\n' + EDICTS
OLD_MAP = MAP.replace(b'keep2', b'keep1').replace(b'40.125', b'9.75').replace(b'6.000000', b'1.000000')


class HubImport(unittest.TestCase):
    def setUp(self):
        self.tmp = TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.src = root / 'old'
        self.src.mkdir()
        self.dst = root / 'imported'
        self.progs = root / 'progs.dat'
        self.progs.write_bytes(image())
        self.info = self.src / 'info.dat'
        self.info.write_bytes(INFO)
        self.active = self.src / 'keep2.gip'
        self.active.write_bytes(MAP)
        self.inactive = self.src / 'KEEP1.GIP'
        self.inactive.write_bytes(OLD_MAP.replace(b'\n', b'\r\n'))

    def snapshot(self):
        return {p.name: p.read_bytes() for p in self.src.iterdir()}

    def refused(self):
        before = self.snapshot()
        with self.assertRaises(ValueError):
            import_slot(self.src, self.dst, self.progs)
        self.assertFalse(self.dst.exists())
        self.assertEqual(self.snapshot(), before)

    def test_hub(self):
        before = self.snapshot()
        import_slot(self.src, self.dst, self.progs)
        self.assertEqual(before, self.snapshot())
        self.assertEqual((self.dst / 'info.dat').read_bytes(),
                         INFO.split(b'-1\n')[0] + b'4294967295\n2147483648\n5\n')
        for name, source in [('keep1', OLD_MAP), ('keep2', MAP)]:
            header, edicts = source.split(b'Effects: 0\n')
            self.assertEqual((self.dst / (name + '.gip')).read_bytes(),
                             header + b'm\n' * 192 + b'Effects: 0\nPages: 0\n' + edicts)

    def test_adjacent_effects_and_final_unterminated_chunk(self):
        snow = b'Effect: 0 43 0: 0 1 2 3 4 5 1 0 0 -100 50'
        bone = b'Effect: 5 41 50: 1 2 3 4 5 6 7 8 9 10 11 12'
        smoke = b'Effect: 7 4 42: 0 1 2 3 4 5 0.05 3'
        well = b'Effect: 10 44 0: 1 2 -3.00000021140.500000'
        chunk = b'Effect: 255 55 43: 1 2 3 18 4 5 6 10'
        self.active.write_bytes(PREFIX + b'Effects: 5\n' + snow + b' ' + bone + b' ' + smoke
                                + b'\n' + well + b'\n' + chunk + b' ' + EDICTS)
        import_slot(self.src, self.dst, self.progs)
        expected = b'\n'.join([snow, bone, smoke, b'Effect: 10 44 0: 1 2 -3.000000 211 40.500000',
                              chunk, b'Pages: 0', EDICTS])
        self.assertTrue((self.dst / 'keep2.gip').read_bytes().endswith(expected))

    def test_reject_bad_effects(self):
        for effect in [b'Effect: 0 4 0: 1 2 3 4 5 6 7', b'Effect: 1 63 0: 1 2 3',
                       b'Effect: 256 3 0: 1 2 3 4', b'Effect: 0 5 0: inf 1 2',
                       b'Effect: 0 44 0: 1 2 10.00000052.500000',
                       b'Effect: 2 55 0: 1 2 3 256 1 2 3 5', b'Effect: 0 3 0: 1 2 3 4 5']:
            with self.subTest(effect=effect):
                self.active.write_bytes(PREFIX + b'Effects: 1\n' + effect + b'\n' + EDICTS)
                self.refused()

    def test_reject_malformed_or_incompatible_inactive_map(self):
        for old, new in [(b'5\nHub', b'6\nHub'), (STYLES, STYLES + b'm\n' * 192),
                         (STYLES, STYLES[5:]), (b'-1\n', b'Pages: 0\n-1\n'),
                         (b'"mapname"', b'"bogus"'), (b'"self" "4"', b'"constant" "1"'),
                         (b'"owner"', b'"newfield"'), (b'"Think"', b'"LostThink"'),
                         (b'"targetfield" "health"', b'"targetfield" "unknown"'),
                         (b'"1 2 -3.5"', b'"1 2"'), (b'"97"', b'"nan"'),
                         (b'"owner" "1"', b'"owner" "600"'), (b'4\n{', b'2\n{'),
                         (b'4\n{', b'600\n{'), (b'"amulet"', b'"a}b"'),
                         (b'"cnt_tome"', b'"inventory"'), (b'keep1', b'../x')]:
            with self.subTest(old=old, new=new):
                self.inactive.write_bytes(OLD_MAP.replace(old, new))
                self.refused()
        for truncated in [OLD_MAP[:100], OLD_MAP.split(b'1\n{\n"classname"')[0],
                          OLD_MAP[:-2], OLD_MAP[:-1], OLD_MAP + b'5\n']:
            self.inactive.write_bytes(truncated)
            self.refused()

    def test_highest_skill_and_empty_inventory(self):
        self.info.write_bytes(INFO.replace(b'2\nkeep2', b'4\nkeep2'))
        self.active.write_bytes(MAP.replace(b'2.000000\nkeep2', b'4.000000\nkeep2')
                               .replace(b'"inventory" "6.000000"\n', b''))
        import_slot(self.src, self.dst, self.progs)
        metadata = (self.dst / 'info.dat').read_bytes().splitlines()
        self.assertEqual((metadata[18], metadata[-1]), (b'4', b'-1'))

    def test_reject_bad_metadata(self):
        for info in [INFO[:-1], INFO.rsplit(b'\n', 2)[0] + b'\n', INFO + b'0\n',
                     INFO.replace(b'keep2', b'../bad'), INFO.replace(b'keep2', b'missing'),
                     INFO.replace(b'40.125', b'39'), INFO.replace(b'0.000000', b'bad'),
                     INFO.replace(b'2\nkeep2', b'5\nkeep2'), INFO.replace(b'keep2', b'KEEP2'),
                     INFO.replace(b'-2147483648', b'4294967296')]:
            self.info.write_bytes(info)
            self.refused()

    def test_no_clobber_and_no_links(self):
        self.dst.mkdir()
        for existing in (self.dst, self.src):
            with self.assertRaises(FileExistsError):
                import_slot(self.src, existing, self.progs)
        self.assertFalse(list(self.dst.iterdir()))
        original = b'existing slot'
        (self.dst / 'info.dat').write_bytes(original)
        with self.assertRaises(FileExistsError):
            import_slot(self.src, self.dst, self.progs)
        self.assertEqual((self.dst / 'info.dat').read_bytes(), original)
        link = self.src.parent / 'link'
        link.symlink_to(self.src, target_is_directory=True)
        with self.assertRaises(ValueError):
            import_slot(self.src, link / 'inside', self.progs)
        self.assertFalse((self.src / 'inside').exists())
        self.dst = self.src.parent / 'another'
        self.active.rename(self.src.parent / 'real.gip')
        self.active.symlink_to(self.src.parent / 'real.gip')
        self.refused()


if __name__ == '__main__':
    unittest.main()

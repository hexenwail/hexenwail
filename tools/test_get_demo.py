#!/usr/bin/env python3
"""Demo install preflight must protect PAK and pak2pk3 installs (#949)."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'


class DemoPreflight(unittest.TestCase):
    def test_base_archives(self):
        # Without curl, wget or tar.exe a missed guard cannot start a download.
        pwsh = shutil.which('pwsh')
        self.assertIsNotNone(pwsh, 'pwsh is required for the Windows installer test')
        for command in ([SCRIPTS / 'get_demo.sh'],
                        [pwsh, '-NoProfile', '-File', SCRIPTS / 'get_demo.ps1']):
            for base in ('pak0.pak', '000-pak0.pk3'):
                with self.subTest(script=command[-1].name, base=base), tempfile.TemporaryDirectory() as tmp:
                    dest = Path(tmp) / 'Game [1]'
                    data = dest / 'data1'
                    data.mkdir(parents=True)
                    files = {base: b'original', 'config.cfg': b'settings', 'textures.pk3': b'addon'}
                    for name, content in files.items():
                        (data / name).write_bytes(content)
                    result = subprocess.run([*command, dest], env=dict(os.environ, PATH=tmp),
                                            text=True, capture_output=True, timeout=15)
                    self.assertEqual(result.returncode, 1, result)
                    self.assertIn(str(data / base), result.stdout + result.stderr)
                    self.assertEqual(list(dest.iterdir()), [data])
                    self.assertEqual({p.name: p.read_bytes() for p in data.iterdir()}, files)


if __name__ == '__main__':
    unittest.main()

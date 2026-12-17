#!/usr/bin/env python3
"""The web cvar gate checks shared fragments (#943) and default exceptions (#912)."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from test_soft_cvar_defaults import compare_shared, registered


class WebCvarExceptions(unittest.TestCase):
    def setUp(self):
        self.soft = {'r_renderer': [('software', True, 'soft.c')],
                     'r_waterwarp': [('1.0', True, 'soft.c')]}
        self.gl = {'r_renderer': [('gles', True, 'gl.c')],
                   'r_waterwarp': [('0', True, 'gl.c')]}

    def problems(self):
        errors = []
        compare_shared(self.soft, self.gl, errors)
        return '\n'.join(errors)

    def test_only_expected_pairs_pass(self):
        self.assertEqual(self.problems(), '')
        for name, wrong in [('r_waterwarp', '2'), ('r_renderer', 'opengl')]:
            for build in (self.soft, self.gl):
                original, archived, path = build[name][0]
                with self.subTest(name=name, path=path):
                    build[name] = [(wrong, archived, path)]
                    self.assertRegex(self.problems(), name + '.*default.*' + wrong)
                    build[name] = [(original, False, path)]
                    self.assertRegex(self.problems(), name + '.*not archived')
                build[name] = [(original, archived, path)]

    def test_convergence_does_not_hide_archive_mismatch(self):
        self.soft['r_waterwarp'] = [('0', False, 'soft.c')]
        problems = self.problems()
        self.assertRegex(problems, 'r_waterwarp.*not archived')
        self.assertRegex(problems, 'EXCEPTIONS.*r_waterwarp')

    def test_lost_registration_retires_no_exception_silently(self):
        del self.gl['r_renderer']
        self.assertRegex(self.problems(), 'EXCEPTIONS.*r_renderer')

    def test_drift_in_shared_fragments(self):
        with TemporaryDirectory() as tmp:
            engine = Path(tmp)
            parts = engine / 'parts'
            parts.mkdir()
            # An unrelated static with the same identifier sorts first.
            (engine / 'other.c').write_text('static cvar_t fov = {"other", "1", 0};')
            (engine / 'screen.c').write_text('''
                #ifdef H2W
                #include "missing.inc"
                #else
                #include "parts/controls.inc"
                #endif
                Cvar_RegisterVariable (&fov);
            ''')
            (parts / 'controls.inc').write_text('''
                #include "zoom.inc"
                #ifdef WEBSOFT
                static cvar_t shot = {"cl_screenshotname", "shots", 0};
                #else
                static cvar_t shot = {"cl_screenshotname", "shots", CVAR_ARCHIVE};
                #endif
                Cvar_RegisterVariable (&shot);
            ''')
            (parts / 'zoom.inc').write_text('''
                // #include "missing.inc"
                #if defined(GLQUAKE)
                static cvar_t fov = {"zoom_fov", "40", CVAR_ARCHIVE};
                #else
                static cvar_t fov = {"zoom_fov", "30", CVAR_ARCHIVE};
                #endif
            ''')
            errors = []
            for build, regs in [('software', self.soft), ('webgl2', self.gl)]:
                regs.update(registered(engine, engine.glob('*.c'), build, set(), errors))
            self.assertEqual(errors, [])
            problems = self.problems()
            self.assertRegex(problems, 'zoom_fov.*screen.c.*default "30", GL "40"')
            self.assertRegex(problems, 'cl_screenshotname.*not archived, GL archived')

    def test_missing_and_recursive_fragments_fail(self):
        with TemporaryDirectory() as tmp:
            engine = Path(tmp)
            source = engine / 'screen.c'
            source.write_text('#include "a.inc"')
            (engine / 'a.inc').write_text('#include "missing.inc"\n#include "b.inc"')
            (engine / 'b.inc').write_text('#include "./a.inc"')
            errors = []
            registered(engine, [source], 'software', set(), errors)
            self.assertRegex('\n'.join(errors), 'a.inc.*missing.inc')
            self.assertRegex('\n'.join(errors), 'cycle.*a.inc.*b.inc.*a.inc')


if __name__ == '__main__':
    unittest.main()

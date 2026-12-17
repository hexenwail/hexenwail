#!/usr/bin/env python3
"""The web builds may disagree on two defaults, not on persistence (#912)."""
import unittest

from test_soft_cvar_defaults import compare_shared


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


if __name__ == '__main__':
    unittest.main()

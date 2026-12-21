#!/usr/bin/env python3
"""Check reverse-crossover survey results without retail game data (#1264)."""
import csv
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_crouch_survey import Builder


class CampaignSurveyTest(unittest.TestCase):
    def test_effective_map_and_puzzle_roles(self):
        # A later BSP replaces the whole earlier map. The same puzzle ID can
        # name a real pickup, its triggered display, and a consuming gate.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            def map_file(dirname, name, entities):
                path = root / dirname / (name + '.bsp')
                path.parent.mkdir(exist_ok=True)
                path.write_bytes(Builder().write([], entities))
                return path

            old = '{ "classname" "item_health" }'
            current = '''
            { "classname" "puzzle_static_piece" "puzzle_id" "lens" }
            { "classname" "puzzle_piece" "puzzle_id" "lens" "spawnflags" "32771.0" "targetname" "t18" }
            { "classname" "puzzle_piece" "puzzle_id" "lens" "spawnflags" "" }
            { "classname" "trigger_once" "puzzle_piece_2" "lens" "puzzle_piece_5" "unused" "spawnflags" "1.6e1" }
            { "classname" "func_door" "puzzle_piece_1" "lens" "spawnflags" "16" }
            { "classname" "art_HealthBoost" "spawnflags" "2" }
            { "classname" "art_SuperHBoost" }
            { "classname" "item_mana_blue" "spawnflags" "1" }
            { "classname" "item_mana_blue" "spawnflags" "3" }
            '''
            paths = [map_file('base', 'hall', old), map_file('patch', 'hall', current),
                     map_file('patch', 'ravdm1', old)]
            output = subprocess.check_output([sys.executable, Path(__file__).with_name('campaign_item_survey.py'),
                                              *paths], text=True)
        rows = list(csv.DictReader(output.splitlines(), delimiter='\t'))
        self.assertCountEqual([(r['map'], r['kind'], r['detail'], r['records']) for r in rows], [
            ('hall', 'display', 'lens', '1'),
            ('hall', 'placement', 'lens triggered targetname=t18', '1'),
            ('hall', 'placement', 'lens at-spawn', '1'),
            ('hall', 'requirement', 'puzzle_piece_2=lens has-all consume', '1'),
            ('hall', 'requirement', 'puzzle_piece_1=lens has-all keep', '1'),
            ('hall', 'placement', 'item_health', '1'),
            ('hall', 'placement', 'megahealth', '1'),
            ('hall', 'placement', 'small shells', '1'),
            ('hall', 'placement', 'large shells', '1'),
        ])


if __name__ == '__main__':
    unittest.main()

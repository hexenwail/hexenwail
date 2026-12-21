#!/usr/bin/env python3
"""Check reverse-crossover survey results without retail game data (#1264)."""
import csv
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from campaign_item_survey import inventory, pickup_routes
from test_crouch_survey import Builder


class CampaignSurveyTest(unittest.TestCase):
    def test_placement_totals_count_pickups_not_gate_or_display_records(self):
        with tempfile.TemporaryDirectory() as tmp:
            paths = []
            for name, entities in (
                    ('hub', '{ classname puzzle_piece puzzle_id key }\n' * 2
                     + '{ classname puzzle_static_piece puzzle_id key }'),
                    ('keep', '{ classname puzzle_piece puzzle_id other }\n'
                     '{ classname puzzle_piece puzzle_id coop spawnflags 131072 }\n'
                     '{ classname trigger_once puzzle_piece_1 key }\n'
                     '{ classname item_spawner cnt_tome 1 }\n'
                     '{ classname item_mana_blue }')):
                path = Path(tmp) / (name + '.bsp')
                path.write_bytes(Builder().write([], entities))
                paths.append(path)
            output = subprocess.check_output([
                sys.executable, Path(__file__).with_name('campaign_item_survey.py'),
                *paths, '--placement-totals', '--single-player',
            ], text=True)
        rows = csv.DictReader(output.splitlines(), delimiter='\t')
        self.assertCountEqual([(r['classname'], int(r['records'])) for r in rows],
                              [('puzzle_piece', 3), ('item_mana_blue', 1)])

    def test_outcome_totals_merge_replacements_but_preserve_ammo_sizes(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'hall.bsp'
            path.write_bytes(Builder().write([], '''
                { classname item_health }
                { classname art_HealthBoost }
                { classname art_SuperHBoost }
                { classname art_torch }
                { classname art_teleport }
                { classname item_mana_blue }
                { classname item_mana_blue spawnflags 2 }
                { classname puzzle_piece puzzle_id key }
                { classname puzzle_static_piece puzzle_id key }
            '''))
            output = subprocess.check_output([
                sys.executable, Path(__file__).with_name('campaign_item_survey.py'),
                path, '--outcome-totals',
            ], text=True)
        rows = csv.DictReader(output.splitlines(), delimiter='\t')
        self.assertCountEqual([(r['outcome'], int(r['records'])) for r in rows],
                              [('item_health', 2), ('megahealth', 1), ('removed', 2),
                               ('small shells', 1), ('large shells', 1), ('puzzle_piece', 1)])

    def test_ammo_box_size_survives_new_routing_targets(self):
        entities = [{'classname': 'blue', 'spawnflags': '1'}, {'classname': 'green', 'spawnflags': '3'}]
        routes = {'blue': ('item_cells', 'QP_SF_KEEP_BIG'), 'green': ('mod_ammo', 'QP_SF_KEEP_BIG')}
        self.assertEqual(inventory(entities, routes), {
            ('placement', 'blue', 'small cells'): 1,
            ('placement', 'green', 'large mod_ammo'): 1,
        })

    def test_first_matching_pickup_controls_the_report(self):
        with tempfile.TemporaryDirectory() as tmp:
            header = Path(tmp) / 'routes.h'
            header.write_text('''static const qp_pickup_t qp_pickups[] = {
                /* An inactive rule: {"flask", "SUB_Remove", 0}, */
                {"flask",
                 "item_health", 2},
                {"flask", "SUB_Remove", 0},
            };''')
            self.assertEqual(pickup_routes(header)['flask'], ('item_health', '2'))

    def test_invalid_numeric_fields_name_map_and_entity(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'flags.bsp'
            for classname, field, value in (
                    ('item_mana_blue', 'spawnflags', 'bad'), ('item_mana_blue', 'spawnflags', 'NaN'),
                    ('item_mana_blue', 'spawnflags', '1e999'), ('item_spawner', 'cnt_tome', 'inf'),
                    ('item_spawner', 'armor_helmet', 'NaN'), ('item_spawner', 'greenmana', 'bad')):
                with self.subTest(field=field, value=value):
                    path.write_bytes(Builder().write([], f'{{ classname {classname} {field} {value} }}'))
                    result = subprocess.run([
                        sys.executable, Path(__file__).with_name('campaign_item_survey.py'), path,
                    ], capture_output=True, text=True)
                    self.assertEqual(result.returncode, 2)
                    self.assertIn(str(path), result.stderr)
                    self.assertIn(f'invalid {field} {value!r} on {classname}', result.stderr)
                    self.assertNotIn('Traceback', result.stderr)

    def test_entity_directory_requires_a_known_bsp_format(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'format.bsp'
            data = bytearray(Builder().write([], '{ classname item_health }'))
            cmd = [sys.executable, Path(__file__).with_name('campaign_item_survey.py'), path]
            # BSP2 retains the entity directory layout; an unrelated version
            # must not gain a plausible pickup count from those same bytes.
            data[:4] = b'BSP2'
            path.write_bytes(data)
            self.assertIn('item_health', subprocess.check_output(cmd, text=True))
            struct.pack_into('<i', data, 0, 30)
            path.write_bytes(data)
            result = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertIn('unsupported BSP version 30', result.stderr)
            self.assertNotIn('item_health', result.stdout)

    def test_missing_or_truncated_pak_reports_input_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'campaign.pak'
            overlapping = struct.pack('<4sii', b'PACK', 4, 64) + bytes(56)
            for contents in (None, b'PACK', struct.pack('<4sii', b'PACK', 12, 64), overlapping):
                with self.subTest(contents=contents):
                    if contents is not None:
                        path.write_bytes(contents)
                    result = subprocess.run([
                        sys.executable, Path(__file__).with_name('campaign_item_survey.py'), path,
                    ], capture_output=True, text=True)
                    self.assertEqual(result.returncode, 2)
                    self.assertIn(str(path), result.stderr)
                    if contents == overlapping:
                        self.assertIn('invalid PAK directory', result.stderr)
                    self.assertNotIn('Traceback', result.stderr)
                    self.assertEqual(result.stdout, '')

    def test_no_campaign_maps_is_not_an_empty_campaign_map(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / 'empty.pak'
            archive.write_bytes(struct.pack('<4sii', b'PACK', 12, 0))
            dm = root / 'ravdm1.bsp'
            dm.write_bytes(Builder().write([], '{ classname worldspawn }'))
            cmd = [sys.executable, Path(__file__).with_name('campaign_item_survey.py')]
            result = subprocess.run(cmd + [archive, dm], capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertIn('no campaign maps', result.stderr)
            self.assertEqual(result.stdout, '')
            hall = root / 'hall.bsp'
            dm.rename(hall)
            output = subprocess.check_output(cmd + [archive, hall], text=True)
            self.assertEqual(output.splitlines(), ['map\tkind\tclassname\tdetail\trecords'])

    def test_invalid_map_does_not_emit_partial_pickup_counts(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'broken.bsp'
            valid = '{ "classname" "item_health" }\n'
            for tail in ('classname item_health', '{ "classname" }', '{ "classname" "item_health"'):
                with self.subTest(tail=tail):
                    path.write_bytes(Builder().write([], valid + tail))
                    result = subprocess.run([
                        sys.executable, Path(__file__).with_name('campaign_item_survey.py'), path,
                    ], capture_output=True, text=True)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(str(path), result.stderr)
                    self.assertNotIn('item_health', result.stdout)

    def test_selected_archive_map_uses_last_mounted_version(self):
        with tempfile.TemporaryDirectory() as tmp:
            paths = []
            for index, maps in enumerate(([('hall', 'old'), ('yard', 'other')], [('HALL', 'new')])):
                path = Path(tmp) / f'pak{index}.pak'
                paths.append(path)
                data = bytearray(12)
                directory = bytearray()
                for name, piece in maps:
                    bsp = Builder().write([], f'{{ "classname" "puzzle_piece" "puzzle_id" "{piece}" }}')
                    directory.extend(struct.pack('<56sii', f'maps/{name}.bsp'.encode(), len(data), len(bsp)))
                    data.extend(bsp)
                struct.pack_into('<4sii', data, 0, b'PACK', len(data), len(directory))
                path.write_bytes(data + directory)
            cmd = [sys.executable, Path(__file__).with_name('campaign_item_survey.py'), *paths, '--map']
            rows = csv.DictReader(subprocess.check_output(cmd + ['Hall'], text=True).splitlines(), delimiter='\t')
            self.assertEqual([(r['map'], r['detail']) for r in rows], [('hall', 'new at-spawn')])
            missing = subprocess.run(cmd + ['hall,absent'], capture_output=True, text=True)
            self.assertNotEqual(missing.returncode, 0)
            self.assertIn('absent', missing.stderr)
            self.assertEqual(missing.stdout, '')

    def test_mode_and_skill_filters_preserve_class_placements(self):
        # Distinct puzzle IDs catch swapped exclusion flags even when the
        # number of surviving pickups happens to be the same.
        flags = {'class': 0xF00, 'not_easy': 0x1000, 'not_medium': 0x2000,
                 'not_hard': 0x4000, 'not_coop': 0x10000, 'not_solo': 0x20000,
                 'not_dm': 0x8000, 'no_mode': 0x38000}
        entities = '\n'.join(
            f'{{ "classname" "puzzle_piece" "puzzle_id" "{piece}" "spawnflags" "{mask}" }}'
            for piece, mask in flags.items())
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'hall.bsp'
            path.write_bytes(Builder().write([], entities))
            for skill, omitted in enumerate(('not_easy', 'not_medium', 'not_hard', 'not_hard')):
                for mode, excluded in (('--single-player', 'not_solo'), ('--coop', 'not_coop'),
                                       ('--deathmatch', 'not_dm')):
                    with self.subTest(skill=skill, mode=mode):
                        output = subprocess.check_output([
                            sys.executable, Path(__file__).with_name('campaign_item_survey.py'),
                            path, mode, '--skill', str(skill),
                        ], text=True)
                        rows = csv.DictReader(output.splitlines(), delimiter='\t')
                        self.assertCountEqual([r['detail'].split()[0] for r in rows],
                                              flags.keys() - {omitted, excluded, 'no_mode'})

    def test_puzzle_links_stay_in_their_map_and_game_mode(self):
        with tempfile.TemporaryDirectory() as tmp:
            keep = Path(tmp) / 'keep.bsp'
            hub = Path(tmp) / 'hub.bsp'
            keep.write_bytes(Builder().write([], '''
                { "classname" "obj_corpse2" "target" "t58" "origin" "-32 16 8" }
                { "classname" "obj_corpse2" "target" "t58" "origin" "32 16 8" }
                { "classname" "trigger_multiple" "target" "first" "nexttarget" "t58" }
                { "classname" "trigger_once" "nexttarget" "t58" }
                { "classname" "trigger_multiple" "target" "t58" "spawnflags" "131072" }
                { "classname" "puzzle_piece" "puzzle_id" "key" "targetname" "t58" "spawnflags" "1" "origin" "-16 24 32" }
                { "classname" "puzzle_piece" "puzzle_id" "key" "targetname" "t58" "spawnflags" "1" "origin" "16 24 32" }
                { "classname" "puzzle_static_piece" "puzzle_id" "key" "origin" "12 0 0" "targetname" "socket1" }
                { "classname" "puzzle_static_piece" "puzzle_id" "key" "origin" "24 0 0" "targetname" "socket2" }
            '''))
            hub.write_bytes(Builder().write([], '''
                { "classname" "trigger_multiple" "target" "t58" }
                { "classname" "puzzle_piece" "puzzle_id" "key2" "targetname" "t58" "spawnflags" "1" }
                { "classname" "trigger_once" "model" "*12" "target" "open" "puzzle_piece_1" "lens" "puzzle_piece_2" "key" }
                { "classname" "trigger_once" "origin" "0 8 16" "target" "open" "puzzle_piece_2" "key" }
                { "classname" "trigger_once" "origin" "0 8 48" "target" "open" "puzzle_piece_2" "key" }
                { "classname" "func_door" "model" "*13" "targetname" "open" }
                { "classname" "func_door" "model" "*14" "targetname" "open" }
                { "classname" "trigger_relay" "origin" "1 2 3" "targetname" "open" }
                { "classname" "trigger_relay" "origin" "4 5 6" "targetname" "open" }
                { "classname" "func_door" "model" "*15" "targetname" "open" "spawnflags" "131072" }
            '''))
            output = subprocess.check_output([
                sys.executable, Path(__file__).with_name('campaign_item_survey.py'),
                keep, hub, '--single-player', '--puzzle', 'key',
            ], text=True)
        rows = csv.DictReader(output.splitlines(), delimiter='\t')
        self.assertCountEqual([(r['map'], r['kind'], r['classname'], r['detail']) for r in rows], [
            ('keep', 'display', 'puzzle_static_piece', 'key origin=12 0 0 targetname=socket1'),
            ('keep', 'display', 'puzzle_static_piece', 'key origin=24 0 0 targetname=socket2'),
            ('keep', 'target_link', 'obj_corpse2', 'target=t58 origin=-32 16 8'),
            ('keep', 'target_link', 'obj_corpse2', 'target=t58 origin=32 16 8'),
            ('keep', 'target_link', 'trigger_multiple', 'nexttarget=t58'),
            ('keep', 'placement', 'puzzle_piece', 'key triggered targetname=t58 origin=-16 24 32'),
            ('keep', 'placement', 'puzzle_piece', 'key triggered targetname=t58 origin=16 24 32'),
            ('hub', 'requirement', 'trigger_once', 'puzzle_piece_1=lens has-all keep model=*12 target=open'),
            ('hub', 'requirement', 'trigger_once', 'puzzle_piece_2=key has-all keep model=*12 target=open'),
            ('hub', 'requirement', 'trigger_once', 'puzzle_piece_2=key has-all keep origin=0 8 16 target=open'),
            ('hub', 'requirement', 'trigger_once', 'puzzle_piece_2=key has-all keep origin=0 8 48 target=open'),
            ('hub', 'gate_destination', 'func_door', 'targetname=open model=*13'),
            ('hub', 'gate_destination', 'func_door', 'targetname=open model=*14'),
            ('hub', 'gate_destination', 'trigger_relay', 'targetname=open origin=1 2 3'),
            ('hub', 'gate_destination', 'trigger_relay', 'targetname=open origin=4 5 6'),
        ])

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
            // Disabled placement: { "classname" "wp_weapon2" }
            /* Disabled across lines:
               { "classname" "wp_weapon3" } */
            { "classname" "puzzle_static_piece" "puzzle_id" "lens" }
            { "classname" "puzzle_piece" "puzzle_id" "lens" "netname" "Lens of Seeing" "spawnflags" "32771.0" "targetname" "t18" }
            { "classname" "puzzle_piece" "puzzle_id" "lens" "spawnflags" "" }
            { "classname  " "trigger_once" "puzzle_piece_2 " "lens" "puzzle_piece_5" "unused" "spawnflags" "1.6e1" }
            { "classname" "func_door" "puzzle_piece_1" "lens" "spawnflags" "16" }
            { classname item_spawner bluemana 10 greenmana 5 spawn_health 1 cnt_tome 2 cnt_tmoe 9 targetname cache }
            { classname item_spawner cnt_torch 3 cnt_blast 7 targetname armory }
            { classname item_spawner cnt_tome 0 bluemana 0.0 greenmana 0e2 spawn_health "" targetname empty }
            { classname item_spawner armor_amulet 20 armor_bracer 20.0 armor_breastplate 2e1 armor_helmet 19 }
            { classname item_spawner armor_helmet 20 armor_amulet 21 }
            { "classname" "art_HealthBoost" "spawnflags" "2" }
            { "classname" "art_SuperHBoost" }
            { classname item_mana_blue "spawnflags" 1 }
            { "classname" item_mana_blue spawnflags "3" }
            '''
            current += '\0{ "classname" "wp_weapon2" }'
            paths = [map_file('base', 'hall', old), map_file('patch', 'hall', current),
                     map_file('patch', 'ravdm1', old)]
            output = subprocess.check_output([sys.executable, Path(__file__).with_name('campaign_item_survey.py'),
                                              *paths], text=True)
        rows = list(csv.DictReader(output.splitlines(), delimiter='\t'))
        self.assertCountEqual([(r['map'], r['kind'], r['detail'], r['records']) for r in rows], [
            ('hall', 'display', 'lens', '1'),
            ('hall', 'spawner', 'bluemana=10 targetname=cache', '1'),
            ('hall', 'spawner', 'greenmana=5 targetname=cache', '1'),
            ('hall', 'spawner', 'spawn_health=1 targetname=cache', '1'),
            ('hall', 'spawner', 'cnt_tome=2 targetname=cache', '1'),
            ('hall', 'spawner', 'cnt_torch=3 targetname=armory', '1'),
            ('hall', 'spawner', 'cnt_blast=7 backpack_cap=3 targetname=armory', '1'),
            ('hall', 'spawner', 'armor_amulet=20', '1'),
            ('hall', 'spawner', 'armor_bracer=20.0', '1'),
            ('hall', 'spawner', 'armor_breastplate=2e1', '1'),
            ('hall', 'spawner', 'armor_helmet=20', '1'),
            ('hall', 'placement', 'lens triggered targetname=t18 name=Lens of Seeing', '1'),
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

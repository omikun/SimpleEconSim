"""Native import boundaries independent of the real-world export producer."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from native_snapshot import read_snapshot, write_snapshot
from world_config import GAMEPLAY_FLAGS_VERSION, resolve_gameplay_flags

ROOT = Path(__file__).resolve().parents[1]


def fixture():
    objects = [
        dict(id=0, type='builtins.dict', items=[['tiles', {'ref': 1}],
             ['nations', {'ref': 11}],
             ['python_rng', {'tuple': [3, {'tuple': [0, 1, 2]}, None]}],
             ['numpy_rng', {'tuple': ['MT19937', {'ref': 8}, 0, 0, 0.0]}]]),
        dict(id=1, type='builtins.list', items=[{'ref': 2}, {'ref': 3}]),
        dict(id=2, type='Region', fields={'name': 'Region A', '_institutions': {'ref': 4}, 'agents': {'ref': 6}}),
        dict(id=3, type='Region', fields={'name': 'Region B', '_institutions': {'ref': 4}, 'agents': {'ref': 7}}),
        dict(id=4, type='InstitutionBundle', fields={'bank': {'ref': 5}}),
        dict(id=5, type='Bank', fields={'capital': 123.5, 'unicode_name': '银行',
             'large_integer': 1 << 100, 'self': {'ref': 5}, 'empty': []}),
        dict(id=6, type='builtins.list', items=[{'ref': 9}]),
        dict(id=7, type='builtins.list', items=[]),
        dict(id=8, type='numpy.ndarray', dtype='uint32', shape=[3], values=[0, 1, 2]),
        dict(id=9, type='Agent', fields={
             'id': 4001, 'cash': 22, 'alive': True, 'parent': None, 'output': None,
             'consumption_multiplier': 1.0, 'calorie_need_kcal': 2000.0, 'birth_round': 0,
             'hungry_steps': 0, 'primary_livelihood': None, 'employer': None,
             'inventory': {'ref': 10}, 'cost_basis': {'ref': 12},
             'inventory_export': {'ref': 12}, 'inventory_foreign': {'ref': 12}}),
        dict(id=10, type='FoodInventory', items=[0, 1.125, -0.0]),
        dict(id=11, type='builtins.list', items=[]),
        dict(id=12, type='builtins.list', items=[0, 0, 0]),
    ]
    return dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
                seed=1, turn=0, profile='core', flags=resolve_gameplay_flags(profile='core').as_dict(),
                goods=[dict(name='none', value=0), dict(name='food', value=1), dict(name='cloth', value=2)],
                state=dict(graph=dict(root={'ref': 0}, objects=objects), normalization={}))


class NativeWorldImportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.build = Path(cls.directory.name)
        subprocess.run([sys.executable, str(ROOT / 'native/build.py'), '--output', str(cls.build)], check=True)
        cls.executable = cls.build / 'coc-native'

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def run_import(self, value):
        source, target = self.build / 'input.coc', self.build / 'output.coc'
        write_snapshot(source, value)
        result = subprocess.run([str(self.executable), 'roundtrip', str(source), str(target)],
                                capture_output=True, text=True)
        return result, source, target

    def test_shared_bank_cycles_rng_unicode_and_large_integers(self):
        value = fixture()
        result, source, target = self.run_import(value)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(read_snapshot(target), value)
        self.assertEqual(source.read_bytes(), target.read_bytes())
        summary = json.loads(result.stdout)
        self.assertEqual(summary['banks'], 1)
        self.assertEqual(summary['shared_bank_regions'], 1)
        self.assertEqual(summary['actors'], 1)
        index = json.loads(Path(str(target) + '.index.json').read_text())
        self.assertEqual(index['regions'][0]['bank_object'], index['regions'][1]['bank_object'])
        self.assertEqual(index['actors'], [dict(id=4001, region=0, cash=22, alive=True,
                                               employer=None, inventory=[0, 1.125, 0])])

    def test_forward_employer_reference_materializes_dense_row(self):
        value = fixture()
        objects = value['state']['graph']['objects']
        employer_id = len(objects)
        objects[9]['fields']['employer'] = {'ref': employer_id}
        objects.append(dict(id=employer_id, type='Agent', fields={
            'id': 7000, 'cash': 100.5, 'alive': True, 'parent': None, 'output': None,
            'consumption_multiplier': 1.0, 'calorie_need_kcal': 2000.0, 'birth_round': 0,
            'hungry_steps': 0, 'primary_livelihood': None, 'employer': None,
            'inventory': {'ref': 10}, 'cost_basis': {'ref': 12},
            'inventory_export': {'ref': 12}, 'inventory_foreign': {'ref': 12},
            'employees': {'ref': 6}}))
        objects[7]['items'] = [{'ref': employer_id}]
        result, _, target = self.run_import(value)
        self.assertEqual(result.returncode, 0, result.stderr)
        index = json.loads(Path(str(target) + '.index.json').read_text())
        self.assertEqual(index['actors'][0]['employer'], 7000)
        self.assertEqual(index['actors'][1]['region'], 1)
        self.assertEqual(read_snapshot(target), value)

    def test_enabled_feature_is_rejected(self):
        value = fixture()
        value['flags']['production'] = True
        result, _, _ = self.run_import(value)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('profile', result.stderr)

    def test_local_market_profile_enables_only_local_market(self):
        value = fixture()
        value['profile'] = 'isolate:local_market'
        value['flags']['local_market'] = True
        result, source, target = self.run_import(value)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(source.read_bytes(), target.read_bytes())
        blocked = subprocess.run([str(self.executable), 'core-preview', str(source),
                                  str(self.build / 'market-preview.coc'), '1'],
                                 capture_output=True, text=True)
        self.assertNotEqual(blocked.returncode, 0)
        self.assertIn('import-only', blocked.stderr)
        value['flags']['production'] = True
        result, _, _ = self.run_import(value)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('profile', result.stderr)

    def test_unknown_config_schema_is_rejected(self):
        for key in ('schema_version', 'gameplay_flags_version'):
            value = fixture()
            value[key] += 1
            result, _, _ = self.run_import(value)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('Unsupported', result.stderr)

    def test_dangling_reference_is_rejected(self):
        value = fixture()
        value['state']['graph']['objects'][5]['fields']['self'] = {'ref': 100000}
        result, _, _ = self.run_import(value)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Dangling', result.stderr)

    def test_duplicate_actor_identity_is_rejected(self):
        value = fixture()
        value['state']['graph']['objects'][7]['items'] = [{'ref': 9}]
        result, _, _ = self.run_import(value)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('belongs to regions', result.stderr)

    def test_hot_column_rejects_lossy_integer(self):
        value = fixture()
        value['state']['graph']['objects'][9]['fields']['cash'] = (1 << 54) + 1
        result, _, _ = self.run_import(value)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('exact double', result.stderr)

    def test_truncated_oversized_and_trailing_data_is_rejected(self):
        source, target = self.build / 'bad.coc', self.build / 'bad-out.coc'
        write_snapshot(source, fixture())
        good = source.read_bytes()
        for bad in (good[:50], good + b'x', good[:12] + b's' + struct.pack('<I', 0xffffffff)):
            source.write_bytes(bad)
            result = subprocess.run([str(self.executable), 'roundtrip', str(source), str(target)],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)


if __name__ == '__main__':
    unittest.main()

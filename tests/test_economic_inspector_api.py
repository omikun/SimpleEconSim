import json
from pathlib import Path
import tempfile
import unittest
from client.web.economic_inspector import read_recording


class EconomicInspectorAPITests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name);(self.root/'100-active/companies').mkdir(parents=True)
        (self.root/'manifest.json').write_text(json.dumps({'runs':[{'id':'100-active'}]}))
        (self.root/'100-active/overview.json').write_text('{"turns":[1,2]}')
        (self.root/'100-active/companies/12.json').write_text('{"id":12}')
        (self.root/'100-active/society').mkdir()
        (self.root/'100-active/society/1.json').write_text('{"turn":1,"people":[]}')
        (self.root/'100-active/lineages').mkdir()
        (self.root/'100-active/lineages/12.json').write_text('{"root":12}')

    def test_only_indexed_recordings_and_numeric_company_ids_are_read(self):
        self.assertEqual(read_recording('/api/economic-inspector/runs/100-active',self.root)['turns'],[1,2])
        self.assertEqual(read_recording('/api/economic-inspector/runs/100-active/companies/12',self.root)['id'],12)
        self.assertEqual(read_recording('/api/economic-inspector/runs/100-active/society/1',self.root)['turn'],1)
        self.assertEqual(read_recording('/api/economic-inspector/runs/100-active/lineages/12',self.root)['root'],12)
        for suffix in ('runs/../manifest','runs/100-active/companies/../../manifest','runs/100-active/companies/12.json','runs/100-active/other/12'):
            with self.subTest(suffix=suffix), self.assertRaises(ValueError):
                read_recording('/api/economic-inspector/'+suffix,self.root)

    def test_missing_recording_and_missing_company_are_explicit(self):
        for suffix in ('runs/not-listed','runs/100-active/companies/13'):
            with self.subTest(suffix=suffix),self.assertRaises(FileNotFoundError):
                read_recording('/api/economic-inspector/'+suffix,self.root)

    def test_unrecorded_install_has_a_valid_empty_index(self):
        self.assertEqual(read_recording('/api/economic-inspector/index',self.root/'missing')['runs'],[])

    def test_symlink_cannot_escape_the_recording_directory(self):
        (self.root/'outside.json').write_text('{"private":true}')
        outside=Path(self.tmp.name).parent/'not-an-inspector-recording.json'
        # The target need not exist: resolution itself must reject the escape.
        target=self.root/'100-active/companies/99.json';target.symlink_to(outside)
        with self.assertRaises(ValueError):read_recording('/api/economic-inspector/runs/100-active/companies/99',self.root)

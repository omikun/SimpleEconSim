import json
from pathlib import Path
import tempfile
import unittest

from client.web.inspector_lineages import export_lineages, lineage_roots


class InspectorLineageTests(unittest.TestCase):
    def test_deceased_ancestors_remain_roots_and_cycles_fail(self):
        self.assertEqual(lineage_roots([dict(id=1, parent=None), dict(id=2, parent=1),
                                       dict(id=3, parent=2)]), {1: 1, 2: 1, 3: 1})
        with self.assertRaises(ValueError):
            lineage_roots([dict(id=1, parent=2), dict(id=2, parent=1)])

    def test_history_sums_people_once_keeps_currency_and_source_succession(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)/'4243-active'; (directory/'society').mkdir(parents=True)
            overview = dict(ancestry=[dict(id=1, parent=None, name='Founder'),
                                     dict(id=2, parent=1, name='Heir')])
            person = dict(id=2, accounts={'USD': dict(net=20, liquid=8, debt=3),
                                         'JPY': dict(net=7, liquid=7, debt=0)},
                          income={'USD': dict(earned=5)})
            event = dict(kind='estate_company_inherited', inputs=dict(decedent_id=1, new_owner_id=2))
            for turn in (0, 1):
                (directory/'society'/f'{turn}.json').write_text(json.dumps(dict(
                    turn=turn, people=[person] if turn else [], estates=[event] if turn else [],
                    holders=[dict(id=2, name='Heir', sector='agents', accounts=person['accounts'],
                                  evidence=['not repeated'], nutrition={'deficit': 0})])))
            export_lineages(directory, overview)
            history = json.loads((directory/'lineages/1.json').read_text())
            self.assertEqual(history['members'], [1, 2])
            self.assertEqual(history['turns'][0]['accounts'], {})
            self.assertEqual(history['turns'][1]['accounts']['USD']['net'], 20)
            self.assertEqual(history['turns'][1]['accounts']['JPY']['net'], 7)
            self.assertEqual(history['turns'][1]['accounts']['USD']['earned'], 5)
            self.assertEqual(len(history['estates']), 1)
            self.assertEqual(history['estates'][0]['recorded_turn'], 1)
            self.assertIn('EconomicInspectorData.lineages', (directory/'lineages/1.js').read_text())
            compact = json.loads((directory/'society/1.json').read_text())
            self.assertEqual(compact['holders'][0]['accounts'], person['accounts'])
            self.assertNotIn('evidence', compact['holders'][0])
            self.assertEqual(compact['people'], [person])


if __name__ == '__main__':
    unittest.main()

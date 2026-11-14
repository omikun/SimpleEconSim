import json
from pathlib import Path
import tempfile
import unittest
from client.web.inspector_verification import compare_object_streams


def treaty(ident):
    return dict(id=1,type='diplomacy.Treaty',fields=dict(treaty_id=ident,nation_a='A',nation_b='B',
        treaty_type='trade_pact',signed_turn=25,status='active',tariff_discount=.5))


class InspectorVerificationTests(unittest.TestCase):
    def pair(self,a,b):
        tmp=tempfile.TemporaryDirectory();self.addCleanup(tmp.cleanup)
        paths=[Path(tmp.name)/name for name in ('a.jsonl','b.jsonl')]
        for path,rows in zip(paths,(a,b)):path.write_text(''.join(json.dumps(r)+'\n' for r in rows))
        return paths

    def test_only_declared_opaque_treaty_identity_and_its_references_change(self):
        a=[treaty('tr_pact_A_B_abcdef'),dict(id=2,cash=123.45,message='Signed tr_pact_A_B_abcdef')]
        b=[treaty('tr_pact_A_B_123456'),dict(id=2,cash=123.45,message='Signed tr_pact_A_B_123456')]
        result=compare_object_streams(*self.pair(a,b))
        self.assertTrue(result['equal']);self.assertEqual(result['normalized_treaty_identities'],1)

    def test_cash_tariff_status_and_references_are_never_ignored(self):
        for field,value in [('cash',123.46),('ref',9)]:
            with self.subTest(field=field):
                a=[treaty('tr_x_A_B_abcdef'),dict(id=2,cash=123.45,ref=8)]
                b=[treaty('tr_x_A_B_123456'),dict(id=2,cash=123.45,ref=8)];b[1][field]=value
                with self.assertRaises(ValueError):compare_object_streams(*self.pair(a,b))
        for field,value in [('tariff_discount',.4),('status','broken'),('signed_turn',26)]:
            with self.subTest(field=field):
                a=[treaty('tr_x_A_B_abcdef')];b=[treaty('tr_x_A_B_123456')];b[0]['fields'][field]=value
                with self.assertRaises(ValueError):compare_object_streams(*self.pair(a,b))

    def test_missing_objects_and_ambiguous_treaties_fail(self):
        with self.assertRaises(ValueError):compare_object_streams(*self.pair([treaty('a')],[]))
        with self.assertRaises(ValueError):compare_object_streams(*self.pair([treaty('a'),treaty('b')],[treaty('c')]))

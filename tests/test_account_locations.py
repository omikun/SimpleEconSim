"""Exact identity and phase lifetimes for native bank roster lookups."""
import gc
import unittest
import weakref
from types import SimpleNamespace
from unittest.mock import patch

from account_locations import region_for_account
from native_acceleration import kernels
from read_observations import physical_scope, read_scope


class Holder:
    pass


@unittest.skipUnless(kernels(), 'Optional C++ kernels are not built')
class AccountLocationTests(unittest.TestCase):
    def test_first_identity_match_without_equality_or_actor_id_access(self):
        class Actor:
            @property
            def id(self):
                raise AssertionError('Identity lookup must not inspect actor fields')
            def __eq__(self, other):
                raise AssertionError('Identity lookup must not call equality')
        actor, other = Actor(), Actor()
        first = SimpleNamespace(agents=[actor, other])
        second = SimpleNamespace(agents=[actor])
        bank = SimpleNamespace(_attached_regions=[first, second])
        for lookup in (lambda: region_for_account(bank, actor),
                       lambda: kernels().account_locations(bank._attached_regions).find(actor)):
            self.assertIs(lookup(), first)
        self.assertIsNone(region_for_account(bank, Actor()))

    def test_index_is_reused_only_before_roster_mutation(self):
        from econsim_trade_money import Bank
        actor = Holder()
        first, second = SimpleNamespace(agents=[actor]), SimpleNamespace(agents=[])
        bank = Bank()
        bank._attached_regions = [first, second]
        with physical_scope():
            for _ in range(20):
                self.assertIs(bank._region_for_account(actor), first)
            with read_scope():
                self.assertIs(bank._region_for_account(actor), first)
        first.agents.remove(actor)
        second.agents.append(actor)
        self.assertIs(bank._region_for_account(actor), second)
        with physical_scope():
            self.assertIs(bank._region_for_account(actor), second)
        bank._attached_regions.reverse()
        first.agents.append(actor)
        self.assertIs(bank._region_for_account(actor), second)

    def test_snapshot_owns_references_and_cycles_are_collected(self):
        actor, region = Holder(), Holder()
        region.agents = [actor]
        index = kernels().account_locations([region])
        actor_ref, region_ref = weakref.ref(actor), weakref.ref(region)
        region.agents.clear()
        del actor
        self.assertIs(index.find(actor_ref()), region)
        region.index = index
        del region, index
        gc.collect()
        self.assertIsNone(actor_ref())
        self.assertIsNone(region_ref())

    def test_dynamic_or_exotic_rosters_keep_original_access_and_errors(self):
        actor = Holder()
        class Dynamic:
            @property
            def agents(self):
                return [actor]
        bank = SimpleNamespace(_attached_regions=[Dynamic()])
        self.assertIsNone(kernels().account_locations(bank._attached_regions))
        self.assertIs(region_for_account(bank, actor), bank._attached_regions[0])
        class Broken:
            @property
            def agents(self):
                raise ValueError('broken roster')
        bank._attached_regions = [SimpleNamespace(agents=[actor]), Broken()]
        self.assertIs(region_for_account(bank, actor), bank._attached_regions[0])
        with self.assertRaisesRegex(ValueError, 'broken roster'):
            region_for_account(bank, Holder())
        bank._attached_regions = (r for r in [SimpleNamespace(agents=[actor])])
        self.assertIsNotNone(region_for_account(bank, actor))

    def test_python_fallback_and_missing_rosters(self):
        actor = Holder()
        region = SimpleNamespace(agents=[actor])
        bank = SimpleNamespace(_attached_regions=[SimpleNamespace(), region])
        with patch('account_locations.kernels', return_value=None):
            self.assertIs(region_for_account(bank, actor), region)
            self.assertIsNone(region_for_account(SimpleNamespace(), actor))
        self.assertIsNone(kernels().account_locations([]).find(actor))


if __name__ == '__main__':
    unittest.main()

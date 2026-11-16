"""Full live-world checkpoints, branch identity, retries and damaged-save gates."""
import hashlib
import json
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import numpy as np
from sim_server.sim_server import SimServer
from sim_server.protocol import CommandMessage, CommandType
from simulation_checkpoint import save, restore, recover
from trace_audit import audit
from trace_codec import CorruptTrace
from simulation_semantics import normalized_metrics,canonical_state,state_digest,graph_differences
import random_cache


class SimulationCheckpointTests(unittest.TestCase):
    def test_live_state_rng_shared_accounts_and_retry_continue_on_new_branch(self):
        self._assert_continuation(None)

    def test_authored_server_scenarios_continue_with_full_economic_graph(self):
        for scenario in ('labor_frontier_rivalry', 'supply_rivalry'):
            with self.subTest(scenario=scenario):
                self._assert_continuation(scenario)

    def _assert_continuation(self, scenario):
        with tempfile.TemporaryDirectory() as directory:
            seed={'labor_frontier_rivalry':612,'supply_rivalry':812}.get(scenario,4242)
            server=SimServer(seed=seed,terrain_seed=seed,nation_seed=seed,
                             scenario_id=scenario,topology='hex' if scenario else 'voronoi')
            nation=server.nations[0]
            command=CommandMessage(CommandType.SOVEREIGN_BOND,
                {'action':'lobby_upgrade','nation':nation.name},command_id='saved-command')
            response=server.execute_command(command)
            server.step()
            manifest=save(server,directory)
            original_path=server.run_trace.path
            original_prefix=original_path.read_bytes()
            server.step()
            expected=normalized_metrics(server)
            expected_full=canonical_state(server.tiles,server.nations,extra={
                'turn':server.turn,'currencies':server.currencies,'pair_orders':server.pair_orders,
                'history':server._nation_history,'scenario':getattr(server,'scenario_state',{})})
            expected_full_digest=state_digest(expected_full)
            rng=random.getstate();numpy_rng=np.random.get_state()
            expected_digest=hashlib.sha256(json.dumps(sorted(expected.items()),sort_keys=True).encode()).hexdigest()
            script = """import hashlib,json,sys
from simulation_checkpoint import restore
from simulation_semantics import normalized_metrics,canonical_state,state_digest
server=restore(sys.argv[1],sys.argv[2])
server.step()
metrics=json.dumps(sorted(normalized_metrics(server).items()),sort_keys=True)
open(sys.argv[3],'w').write(metrics)
print('SEMANTIC_DIGEST='+hashlib.sha256(metrics.encode()).hexdigest())
full=canonical_state(server.tiles,server.nations,extra={
 'turn':server.turn,'currencies':server.currencies,'pair_orders':server.pair_orders,
 'history':server._nation_history,'scenario':getattr(server,'scenario_state',{})})
import gzip
with gzip.open(sys.argv[3]+'.full.json.gz','wt') as file:json.dump(full['graph'],file,separators=(',',':'))
print('FULL_STATE_DIGEST='+state_digest(full))
"""
            runner=Path(directory)/'continue_checkpoint.py';runner.write_text(script)
            completed=subprocess.run([sys.executable,str(runner),str(manifest),str(Path(directory)/'fresh-process'),str(Path(directory)/'metrics.json')],
                                     check=True,text=True,capture_output=True,
                                     env=dict(os.environ,PYTHONPATH=str(Path(__file__).resolve().parents[1])))
            fresh={tuple(k):v for k,v in json.loads((Path(directory)/'metrics.json').read_text())}
            expected_json={tuple(k):v for k,v in json.loads(json.dumps(sorted(expected.items()),sort_keys=True))}
            fresh_diff={key:(expected_json.get(key),fresh.get(key)) for key in expected_json.keys()|fresh.keys()
                        if expected_json.get(key)!=fresh.get(key)}
            self.assertFalse(fresh_diff,str(list(fresh_diff.items())[:20]))
            self.assertIn('SEMANTIC_DIGEST='+expected_digest,completed.stdout)
            if 'FULL_STATE_DIGEST='+expected_full_digest not in completed.stdout:
                import gzip
                with gzip.open(Path(directory)/'metrics.json.full.json.gz','rt') as file:actual_full=json.load(file)
                self.fail(str(graph_differences(expected_full['graph'],actual_full)))
            cache=(list(random_cache.rand._buf),random_cache.rand._idx)
            restored=restore(manifest,Path(directory)/'branches')
            self.assertEqual(1,restored.turn)
            self.assertNotEqual(original_path,restored.run_trace.path)
            count=restored.run_trace.count
            self.assertEqual(response,restored.execute_command(command))
            self.assertEqual(count,restored.run_trace.count)
            restored.step()
            observed=normalized_metrics(restored)
            actual_full=canonical_state(restored.tiles,restored.nations,extra={
                'turn':restored.turn,'currencies':restored.currencies,'pair_orders':restored.pair_orders,
                'history':restored._nation_history,'scenario':getattr(restored,'scenario_state',{})})
            self.assertEqual(expected_full_digest,state_digest(actual_full),
                             str(graph_differences(expected_full['graph'],actual_full['graph'])))
            differences={key:(expected.get(key),observed.get(key)) for key in expected.keys()|observed.keys()
                         if expected.get(key)!=observed.get(key)}
            self.assertFalse(differences,str(list(differences.items())[:12]))
            self.assertEqual(rng,random.getstate())
            self.assertEqual(numpy_rng[0],np.random.get_state()[0])
            np.testing.assert_array_equal(numpy_rng[1],np.random.get_state()[1])
            self.assertEqual(numpy_rng[2:],np.random.get_state()[2:])
            self.assertEqual(cache,(random_cache.rand._buf,random_cache.rand._idx))
            self.assertEqual(original_prefix,original_path.read_bytes()[:len(original_prefix)])
            result=audit(restored.run_trace.path)
            self.assertTrue(result['structural_and_supported_formula_checks_pass'],result['issues'])
            # Physical account identities are preserved while address keys are
            # rebuilt for the restored objects; shared banks remain shared.
            for key,info in restored.run_trace.bank_book.banks.items():
                self.assertEqual(id(info['bank']),key)
            self.assertEqual(len(server.run_trace.treasury_book.accounts),len(restored.run_trace.treasury_book.accounts))

    def test_pending_cargo_loan_and_technology_causes_survive_restore(self):
        from agent import Agent, initialize_agent
        from goods import Goods
        from transporter import Route
        from innovation import get_innovation_system
        from innovation_trace import record_technology
        with tempfile.TemporaryDirectory() as directory:
            server=SimServer(seed=4242,terrain_seed=4242,nation_seed=4242)
            source=next(tile for tile in server.tiles if tile.bank is not None)
            destination=next(tile for tile in server.tiles if tile is not source)
            trader=Agent(0)
            initialize_agent(trader,Goods.food,0,0,20)
            trader.is_trader=True
            source.agents.append(trader)
            source.trader_agents.append(trader)
            route=Route('checkpoint-cargo',source,destination,base_delay=1)
            source.routes[destination.name]=route
            trader.inventory_export[Goods.food.value]=4
            route.post(trader,Goods.food,4)
            departure=server.run_trace.query(kind='route_shipment_departure')['events'][-1]
            source.bank.Borrow(0,trader,10,trace_region=source)
            loan=trader.loans[-1]
            nation=server.nations[0]
            get_innovation_system().get_discovered_techs(nation.name).add('checkpoint-tech')
            technology=record_technology(nation,'checkpoint-tech',0,'checkpoint_fixture')
            manifest=save(server,directory)
            route.deliver_pending();route.advance();loan.pay(2)
            expected=(trader.inventory_foreign[Goods.food.value],loan.principle_paid,source.bank.total_liabilities)
            restored=restore(manifest,Path(directory)/'branches')
            restored_source=next(tile for tile in restored.tiles if tile.name==source.name)
            restored_route=restored_source.routes[destination.name]
            restored_trader=restored_route.pending[0][0]
            restored_loan=restored_trader.loans[-1]
            self.assertIs(restored_loan,restored_source.bank.loans[-1])
            self.assertIs(restored_source.bank,restored_loan.bank)
            restored_route.deliver_pending();restored_route.advance();restored_loan.pay(2)
            self.assertEqual(expected,(restored_trader.inventory_foreign[Goods.food.value],
                                      restored_loan.principle_paid,restored_source.bank.total_liabilities))
            arrival=restored.run_trace.query(kind='route_shipment_arrival')['events'][-1]
            self.assertIn(departure['event_id'],arrival['cause_event_ids'])
            self.assertEqual(technology,restored.run_trace.technology_event_id(nation.name,'checkpoint-tech'))
            self.assertTrue(get_innovation_system().has_tech(nation.name,'checkpoint-tech'))
            self.assertTrue(audit(restored.run_trace.path)['structural_and_supported_formula_checks_pass'])

    def test_manifest_publication_failure_and_torn_tail_recovery_preserve_source(self):
        with tempfile.TemporaryDirectory() as directory:
            server=SimServer(seed=4242,terrain_seed=4242,nation_seed=4242)
            manifest=save(server,directory)
            source=server.run_trace.path
            saved=json.loads(manifest.read_text())
            wrong_native=Path(directory)/'wrong-native.checkpoint.json'
            wrong_native.write_text(json.dumps({**saved, 'native_read_source': 'outdated'}))
            with self.assertRaisesRegex(ValueError, 'native reads'):
                restore(wrong_native, Path(directory)/'wrong-native')
            wrong_native.unlink()
            wrong_kernel=Path(directory)/'wrong-kernel.checkpoint.json'
            wrong_kernel.write_text(json.dumps({**saved, 'native_kernel_source': 'outdated'}))
            with self.assertRaisesRegex(ValueError, 'native kernels'):
                restore(wrong_kernel, Path(directory)/'wrong-kernel')
            wrong_kernel.unlink()
            wrong_count=Path(directory)/'wrong-count.checkpoint.json'
            wrong_count.write_text(json.dumps({**saved,'trace_event_records':saved['trace_event_records']+1}))
            with self.assertRaisesRegex(CorruptTrace,'digest/count'):
                restore(wrong_count,Path(directory)/'wrong-count')
            wrong_count.unlink()
            server.run_trace.emit(server.tiles[0]._collective_trace_clock,kind='uncommitted_test')
            # Model a process crash after the uncommitted tail reached disk.
            server.run_trace._compact_writer.publish()
            damaged=source.read_bytes()[:-1]
            source.write_bytes(damaged)
            recovered,report=recover(manifest,source,Path(directory)/'recovery')
            self.assertEqual(0,recovered.turn)
            self.assertTrue(report['torn_tail'])
            self.assertEqual(damaged,source.read_bytes())
            self.assertGreater(report['discarded_tail_bytes'],0)
            # An interior checksum error cannot be presented as tail recovery.
            corrupt=bytearray(damaged);corrupt[40]^=1;source.write_bytes(corrupt)
            with self.assertRaises(CorruptTrace):recover(manifest,source,Path(directory)/'corrupt')
            state=Path(directory)/saved['state_file']
            state.write_bytes(state.read_bytes()+b'x')
            with self.assertRaisesRegex(ValueError,'state digest'):restore(manifest,Path(directory)/'badstate')
            active=SimServer(seed=4242,terrain_seed=4242,nation_seed=4242)
            committed=set(Path(directory).glob('*.checkpoint.json'))
            import simulation_checkpoint
            publish=simulation_checkpoint._publish
            def fail_manifest(path,data):
                if path.name.endswith('.checkpoint.json'):raise OSError('injected publication failure')
                return publish(path,data)
            with patch('simulation_checkpoint._publish',side_effect=fail_manifest):
                with self.assertRaisesRegex(OSError,'publication failure'):save(active,directory)
            self.assertEqual(committed,set(Path(directory).glob('*.checkpoint.json')))
            with patch.object(active.run_trace._compact_writer,'append',side_effect=OSError('injected trace failure')):
                with self.assertRaisesRegex(OSError,'trace failure'):save(active,directory)
            self.assertEqual(committed,set(Path(directory).glob('*.checkpoint.json')))


if __name__=='__main__':unittest.main()

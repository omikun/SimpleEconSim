"""Export a real turn-zero core world for the standalone native loader."""
import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seed', type=int, default=4243)
    parser.add_argument('--topology', choices=('voronoi', 'hex'), default='voronoi')
    parser.add_argument('--profile', choices=('core', 'isolate:local_market', 'market_trade',
                                              'isolate:production', 'isolate:household_lifecycle',
                                              'isolate:taxation', 'isolate:food_spoilage',
                                              'isolate:foraging', 'population_health',
                                              'population_health_trade',
                                              'isolate:chain_immigration',
                                              'population_benefits', 'population_immigration',
                                              'population_migration_immigration',
                                              'isolate:wilderness', 'isolate:migration',
                                              'native_preview', 'native_all'), default='core')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    from sim_server.sim_server import SimServer
    from simulation_semantics import canonical_state
    from world_config import GAMEPLAY_FLAGS_VERSION, resolve_gameplay_flags
    from native_snapshot import execution_state, write_snapshot
    from goods import Goods
    server = SimServer(seed=args.seed, terrain_seed=args.seed, nation_seed=args.seed,
                       topology=args.topology, gameplay_profile=args.profile,
                       gameplay_flags=resolve_gameplay_flags(profile=args.profile),
                       trace_enabled=False)
    extra = {
        'turn': server.turn, 'currencies': server.currencies,
        'pair_orders': server.pair_orders,
        'nation_history': server._nation_history}
    if args.profile in ('isolate:household_lifecycle', 'population_health', 'population_health_trade', 'isolate:chain_immigration', 'population_benefits',
                        'population_immigration', 'population_migration_immigration',
                        'isolate:wilderness', 'native_preview', 'native_all'):
        from agent import Agent, _agentid_counter
        counter = _agentid_counter[0]
        template = Agent(0)
        _agentid_counter[0] = counter
        template.id = 0
        extra['native_agent_template'] = template
        extra['native_agent_id_counter'] = counter
    state = canonical_state(server.tiles, server.nations, extra=extra)
    envelope = dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
                    seed=args.seed, turn=server.turn, profile=args.profile,
                    flags=server.gameplay_flags.as_dict(),
                    native_execution=execution_state(server.tiles),
                    goods=[dict(name=good.name, value=good.value) for good in Goods],
                    state=state)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    write_snapshot(args.output, envelope)
    print(json.dumps(dict(path=str(args.output), bytes=args.output.stat().st_size,
                         objects=len(state['graph']['objects']),
                         normalization=state['normalization']), indent=2))


if __name__ == '__main__':
    main()

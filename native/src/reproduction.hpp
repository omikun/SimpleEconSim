#pragma once
#include "bank_settlement.hpp"
#include "core_histories.hpp"
#include "ordering.hpp"
#include "trace_writer.hpp"
#include "nutrition.hpp"
#include "random.hpp"
#include "wealth.hpp"

namespace coc {
class Reproduction {
public:
    Reproduction(World& world, Random& random, RandomCache& cache, Nutrition& nutrition, Funds& funds,
                 BankSettlement& banks, Wealth& wealth);
    Row attempt(Row region, Row parent, Row parent_row, uint64_t turn,
                double cost_of_living, size_t next_agents_count, CoreHistories& histories);
    size_t spawn_immigrants(Row region, uint64_t turn, ActorOrder& order, RecordWriter& evidence);
    Row create_displaced_resident(Row region, Row nation, uint64_t turn, ActorOrder& order);
    Row create_frontier_institution_agent(Row region, Row bank_object, Row nation,
                                          uint64_t turn, bool government,
                                          ActorOrder& order);
    Row clone_agent_template(uint64_t& out_id);
private:
    World& world;
    Random& random;
    RandomCache& cache;
    Nutrition& nutrition;
    Funds& funds;
    BankSettlement& banks;
    Wealth& wealth;
    Row food;
    Row template_agent;
    Row id_counter;
    uint64_t next_id;
    Row good_value(Row good) const;
    Row enum_value(std::string_view name) const;
    void seed_traits(Row child, Row parent);
    Row create_child(Row region, Row parent, Row parent_row, uint64_t turn,
                     double cost_of_living, double wealth_value);
};
}

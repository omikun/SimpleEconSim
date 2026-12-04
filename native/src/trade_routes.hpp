#pragma once
#include "world.hpp"
#include "trace_writer.hpp"
#include "random.hpp"
#include <unordered_map>

namespace coc {
class ActorOrder;
class MarketResults;
class Funds;
class InstitutionFood;
double route_edge_friction(const World& world, Row source, Row destination, Row route);
// Native counterpart of Route.advance/deliver_pending and
// post_exports_to_route. All persistent state stays in the imported graph.
class TradeRoutes {
public:
    TradeRoutes(World& world, Funds& funds, InstitutionFood& institutions, const ActorOrder& order);
    void open_turn();
    void transmit_disease(Random& random);
    void repoint_traders(Row region);
    void resolve_parked(uint64_t turn);
    void settle_away_trader_food(uint64_t turn, RecordWriter& evidence);
    void prearrange_harvest_offtake(Row region, uint64_t turn);
    void post_exports(Row region, uint64_t turn, MarketResults* results = nullptr);
    void reclaim_actor_cargo(Row actor);
private:
    struct AcquisitionBatch {
        std::vector<Row> links;
        int64_t known_quantity = 0;
        double weighted_cost = 0;
    };
    struct AwayFoodSale {
        Row source, destination, trader, seller, currency, good;
        uint64_t turn;
        double quantity, unit_price;
        bool wallet_payment;
        double trader_cash_before, trader_wallet_before, seller_cash_before;
        double trader_food_before, seller_food_before;
    };
    World& world;
    Funds& funds;
    InstitutionFood& institutions;
    const ActorOrder& actor_order;
    std::vector<Row> goods;
    std::unordered_map<Row, Row> shipment_goods;
    std::vector<Row> routes;
    std::unordered_map<Row, Row> region_by_object;
    std::unordered_map<std::string, Row> region_by_name;
    std::unordered_map<uint64_t, Row> route_by_pair;
    Row good_named(std::string_view name) const;
    Row shipment_good(Row good);
    Row good_object(Row region, std::string_view name) const;
    double edge_friction(Row source, Row destination, Row route) const;
    Row recipe_named(Row region, std::string_view name) const;
    int64_t funded_input_demand(Row region, std::string_view good, uint32_t commodity, double price) const;
    Row indexed_route(Row region, Row destination) const;
    Row route_to(Row region, Row destination) const;
    int max_trade_hops_for(Row region_index) const;
    Row shortest_next_hop(Row from_index, Row to_index, int max_hops) const;
    double currency_fx_rate(Row source, Row destination) const;
    void collect_routes();
    void advance(Row route);
    void load_pending(Row route);
    void arrive(Row route, Row shipment);
    void post_parked(Row route, Row trader, Row good, int64_t quantity, uint64_t turn);
    void record_departure(Row route, Row shipment, uint64_t turn, Row unit_cost = missing);
    void record_arrival(Row source, Row trader, Row lot);
    Row record_away_food_sale(const AwayFoodSale& sale, double trader_wallet_after,
                              double trader_food_after, double seller_food_after);
    AcquisitionBatch take_acquisitions(Row trader, std::string_view good, int64_t quantity);
    double home_value(Row trader, Row region, Row good) const;
    void set_list(Row object, std::string_view key, const std::vector<Row>& rows);
};
}

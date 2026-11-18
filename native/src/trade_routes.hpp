#pragma once
#include "world.hpp"
#include <unordered_map>

namespace coc {
// Native counterpart of Route.advance/deliver_pending and
// post_exports_to_route. All persistent state stays in the imported graph.
class TradeRoutes {
public:
    explicit TradeRoutes(World& world);
    void open_turn();
    void post_exports(uint64_t turn);
private:
    World& world;
    std::vector<Row> goods;
    std::unordered_map<Row, Row> actor_rows;
    std::vector<Row> routes;
    Row good_named(std::string_view name) const;
    Row recipe_named(Row region, std::string_view name) const;
    Row route_to(Row region, Row destination) const;
    void collect_routes();
    void advance(Row route);
    void load_pending(Row route);
    void arrive(Row route, Row shipment);
    void set_list(Row object, std::string_view key, const std::vector<Row>& rows);
};
}

#pragma once
#include "consumption.hpp"
#include "market_goods_orders.hpp"
#include <string>
#include <unordered_map>

namespace coc {
// Cold recipe lookup happens once per region; actor stocks remain in columns.
class WorldGoodsOrders {
public:
    WorldGoodsOrders(const World& world, Row region);
    const std::vector<std::string>& market_goods() const { return ordered_goods; }
    GoodsOrderInputs inputs(const World& world, const Consumption& consumption, Row actor,
                            std::string_view good, double price, double food_price,
                            double remaining_cash, double desired) const;
private:
    Row region;
    std::unordered_map<std::string, Row> recipes;
    std::unordered_map<std::string, uint32_t> goods;
    std::vector<std::string> ordered_goods;
};
}

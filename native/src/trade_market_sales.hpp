#pragma once
#include "world.hpp"
#include <string>
#include <unordered_map>

namespace coc {
class CoreHistories;
class TradeMarketSales {
public:
    explicit TradeMarketSales(const World& world);
    void record(Row destination, std::string_view source, uint32_t good,
                int64_t quantity, double value);
    void seal(World& world, CoreHistories& histories);
private:
    struct Sale { Row destination; std::string source; uint32_t good; int64_t quantity; double value; };
    std::vector<Sale> sales;
    std::unordered_map<std::string, Row> region_by_name;
    std::unordered_map<Row, Row> region_index;
};
}

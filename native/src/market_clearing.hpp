#pragma once
#include "world.hpp"
#include <functional>

namespace coc {
struct MarketSellOrder {
    Row actor; uint64_t actor_id; int64_t quantity; double limit;
    bool imported = false, export_stock = false;
    Row import_lot = missing;
    bool import_parked = false;
};
struct MarketBuyOrder { Row actor; uint64_t actor_id; int64_t quantity; double limit, available_cash; };
struct MarketFill {
    Row buyer, seller; uint64_t buyer_id, seller_id; int64_t quantity; double unit_price;
    bool imported = false, export_stock = false;
    Row import_lot = missing;
    bool import_parked = false;
};
struct MarketClearResult { std::vector<MarketFill> fills; int64_t units = 0; double paid = 0; };

// Local-order core of Python's clear_discriminatory: asks sort low first,
// bids sort high first with public actor ID as the tie break, and fills pay
// the midpoint of the accepted limits.
MarketClearResult clear_discriminatory(std::vector<MarketSellOrder> sells,
                                       std::vector<MarketBuyOrder> buys,
                                       int64_t total_bids);
// Query spendable funds and settle each fill before considering the next one.
// A seller may also be a later buyer, so their receipts must be visible.
MarketClearResult clear_local_live(std::vector<MarketSellOrder> sells,
                                  std::vector<MarketBuyOrder> buys,
                                  int64_t total_bids,
                                  const std::function<double(Row)>& spendable,
                                  const std::function<void(const MarketFill&)>& settle);
}

#include "market_clearing.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace coc {
MarketClearResult clear_discriminatory(std::vector<MarketSellOrder> sells,
                                       std::vector<MarketBuyOrder> buys,
                                       int64_t total_bids) {
    if (total_bids < 0) throw std::runtime_error("Negative market bid total");
    for (const auto& order : sells)
        if (order.quantity < 0 || !std::isfinite(order.limit)) throw std::runtime_error("Invalid market ask");
    for (const auto& order : buys)
        if (order.quantity < 0 || !std::isfinite(order.limit) || !std::isfinite(order.available_cash) || order.available_cash < 0)
            throw std::runtime_error("Invalid market bid");
    std::stable_sort(sells.begin(), sells.end(), [](const auto& a, const auto& b) { return a.limit < b.limit; });
    std::stable_sort(buys.begin(), buys.end(), [](const auto& a, const auto& b) {
        return a.limit != b.limit ? a.limit > b.limit : a.actor_id < b.actor_id;
    });
    MarketClearResult result;
    size_t bi = 0;
    for (const auto& sell : sells) {
        int64_t remaining = sell.quantity;
        while (remaining > 0 && result.units < total_bids && bi < buys.size()) {
            auto& buy = buys[bi];
            if (buy.quantity <= 0 || buy.actor == sell.actor) { ++bi; continue; }
            if (buy.limit + 1e-9 < sell.limit) { bi = buys.size(); break; }
            const double price = (sell.limit + buy.limit) / 2.0;
            const int64_t affordable = price > 0 ? static_cast<int64_t>(buy.available_cash / price) : buy.quantity;
            const int64_t quantity = std::min({remaining, buy.quantity, std::max<int64_t>(0, affordable), total_bids - result.units});
            if (quantity <= 0) { ++bi; continue; }
            result.fills.push_back({buy.actor, sell.actor, buy.actor_id, sell.actor_id, quantity, price});
            result.units += quantity;
            result.paid += quantity * price;
            remaining -= quantity;
            buy.quantity -= quantity;
            buy.available_cash -= quantity * price;
        }
        if (result.units >= total_bids) break;
    }
    return result;
}
}

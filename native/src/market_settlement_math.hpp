#pragma once
#include "market_clearing.hpp"
#include <cmath>
#include <stdexcept>

namespace coc {
namespace detail {
inline double new_basis(double buyer_cash, double seller_cash, double buyer_stock,
                 double seller_stock, double basis, const MarketFill& fill) {
    if (fill.quantity <= 0 || !std::isfinite(fill.unit_price) || fill.unit_price < 0)
        throw std::runtime_error("Invalid local market settlement");
    double amount = fill.quantity * fill.unit_price;
    if (!std::isfinite(amount) || !std::isfinite(seller_stock) || !std::isfinite(buyer_stock) ||
        !std::isfinite(basis) || !std::isfinite(buyer_cash) || !std::isfinite(seller_cash) ||
        seller_stock < fill.quantity || buyer_cash < amount)
        throw std::runtime_error("Insufficient or invalid local market balance (seller_stock="
            + std::to_string(seller_stock) + " qty=" + std::to_string(fill.quantity)
            + " buyer_cash=" + std::to_string(buyer_cash) + " amount=" + std::to_string(amount) + ")");
    double total = buyer_stock + fill.quantity;
    if (total <= 0 || !std::isfinite(total)) throw std::runtime_error("Invalid buyer inventory");
    double result = (buyer_stock * basis + amount) / total;
    if (!std::isfinite(result) || !std::isfinite(seller_cash + amount))
        throw std::runtime_error("Local market settlement overflow");
    return result;
}
}
}

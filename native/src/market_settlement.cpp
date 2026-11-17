#include "market_settlement.hpp"
#include <cmath>
#include <stdexcept>

namespace coc {
void settle_local_fill(MarketInventory& inventory, const MarketFill& fill) {
    const auto size = inventory.cash.size();
    if (inventory.stock.size() != size || inventory.cost_basis.size() != size ||
        fill.buyer >= size || fill.seller >= size || fill.buyer == fill.seller ||
        fill.quantity <= 0 || !std::isfinite(fill.unit_price) || fill.unit_price < 0)
        throw std::runtime_error("Invalid local market settlement");
    const double amount = fill.quantity * fill.unit_price;
    const double seller_stock = inventory.stock[fill.seller];
    const double buyer_stock = inventory.stock[fill.buyer];
    const double basis = inventory.cost_basis[fill.buyer];
    if (!std::isfinite(amount) || !std::isfinite(seller_stock) || !std::isfinite(buyer_stock) ||
        !std::isfinite(basis) || !std::isfinite(inventory.cash[fill.buyer]) ||
        !std::isfinite(inventory.cash[fill.seller]) || seller_stock < fill.quantity ||
        inventory.cash[fill.buyer] < amount)
        throw std::runtime_error("Insufficient or invalid local market balance");
    const double total = buyer_stock + fill.quantity;
    if (total <= 0 || !std::isfinite(total)) throw std::runtime_error("Invalid buyer inventory");
    const double next_basis = (buyer_stock * basis + amount) / total;
    if (!std::isfinite(next_basis) || !std::isfinite(inventory.cash[fill.seller] + amount))
        throw std::runtime_error("Local market settlement overflow");
    inventory.cash[fill.buyer] -= amount;
    inventory.cash[fill.seller] += amount;
    inventory.stock[fill.seller] -= fill.quantity;
    inventory.stock[fill.buyer] = total;
    inventory.cost_basis[fill.buyer] = next_basis;
}
}

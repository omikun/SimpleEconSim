#include "market_settlement.hpp"
#include "market_settlement_math.hpp"
#include <cmath>
#include <stdexcept>

namespace coc {

void settle_local_fill(MarketInventory& inventory, const MarketFill& fill) {
    const auto size = inventory.cash.size();
    if (inventory.stock.size() != size || inventory.cost_basis.size() != size ||
        fill.buyer >= size || fill.seller >= size || fill.buyer == fill.seller)
        throw std::runtime_error("Invalid local market settlement");
    const double amount = fill.quantity * fill.unit_price;
    const double seller_stock = inventory.stock[fill.seller];
    const double buyer_stock = inventory.stock[fill.buyer];
    const double basis = inventory.cost_basis[fill.buyer];
    const double total = buyer_stock + fill.quantity;
    const double next_basis = detail::new_basis(inventory.cash[fill.buyer], inventory.cash[fill.seller],
                                        buyer_stock, seller_stock, basis, fill);
    inventory.cash[fill.buyer] -= amount;
    inventory.cash[fill.seller] += amount;
    inventory.stock[fill.seller] -= fill.quantity;
    inventory.stock[fill.buyer] = total;
    inventory.cost_basis[fill.buyer] = next_basis;
}
}

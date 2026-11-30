#include "market_settlement.hpp"
#include "bank_settlement.hpp"
#include "market_journal.hpp"
#include "market_settlement_math.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace coc {
namespace {
std::string currency_name(const World& world, Row object) {
    Row value = world.attribute(object, "home_currency");
    return value == missing || world.source.is_null(value) ? std::string{} :
        std::string(world.source.string(value));
}
double attribute_number(const World& world, Row object, std::string_view name) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? 0 : world.source.numeric(value);
}
double repatriate_rate(const World& world, Row source, Row destination) {
    Row desks = world.attribute(source, "forex_desks");
    Row name = world.field(destination, "name");
    Row desk = desks == missing || world.source.is_null(desks) ? missing :
        world.dictionary_find(desks, world.source.string(name));
    if (desk == missing) return 1;
    double mid = attribute_number(world, desk, "mid");
    double spread = attribute_number(world, desk, "spread");
    return mid > 0 ? mid * (1 - spread / 2) : 1;
}
}

WorldMarketSettlement::WorldMarketSettlement(World& state, uint32_t commodity, bool food, bool is_consumption,
                                               Row active_market_region, TradeMarketSales* market_trade_sales,
                                               BankSettlement* accounts)
    : world(state), good(commodity), is_food(food), consumption(is_consumption),
      market_region(active_market_region), trade_sales(market_trade_sales), bank_accounts(accounts) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row entry = world.source.child(goods, i);
        if (world.source.integer(world.source.field(entry, "value")) != good) continue;
        good_name = world.source.field(entry, "name");
        transport = world.source.string(good_name) == "transport";
        break;
    }
    const size_t actors = world.actors.ids.size();
    parked.resize(actors);
    changed.resize(actors); changed_parked.resize(actors);
    bound.resize(actors); touched_flags.resize(actors);
}
void WorldMarketSettlement::bind_actor(Row actor) {
    if (bound[actor]) return;
    if (good >= world.actors.inventory_offsets[actor + 1] - world.actors.inventory_offsets[actor])
        throw std::runtime_error("Market commodity outside actor inventory");
    if (market_region != missing)
        parked[actor] = world.parked_inventory(actor, market_region, good);
    bound[actor] = true;
}
void WorldMarketSettlement::touch(Row actor) {
    if (!touched_flags[actor]) {
        touched_flags[actor] = true;
        touched.push_back(actor);
    }
}
double WorldMarketSettlement::settle(const MarketFill& fill, std::optional<uint64_t> turn, double food_for_home) {
    if (fill.buyer >= world.actors.ids.size() || fill.seller >= world.actors.ids.size() || fill.buyer == fill.seller ||
        world.actors.ids[fill.buyer] != fill.buyer_id || world.actors.ids[fill.seller] != fill.seller_id ||
        (!fill.imported && world.actors.regions[fill.buyer] != world.actors.regions[fill.seller]))
        throw std::runtime_error("Invalid local market actor identity");
    bind_actor(fill.buyer);
    bind_actor(fill.seller);
    bool buyer_trader = world.flag(world.actors.objects[fill.buyer], "is_trader");
    bool seller_trader = world.flag(world.actors.objects[fill.seller], "is_trader");
    bool buyer_export = buyer_trader && !consumption && !transport;
    bool seller_export = !fill.imported && (fill.export_stock || (seller_trader && !is_food && !consumption && !transport));
    auto buyer_cell = world.actors.inventory_offsets[fill.buyer] + good;
    auto seller_cell = world.actors.inventory_offsets[fill.seller] + good;
    double& buyer_stock = world.actors.inventory[buyer_cell];
    double& seller_stock = fill.imported ?
        (fill.import_parked ? parked[fill.seller] : world.actors.inventory_foreign[seller_cell]) :
        seller_export ? world.actors.inventory_export[seller_cell] : world.actors.inventory[seller_cell];
    double& buyer_cash = world.actors.cash[fill.buyer];
    double& seller_cash = world.actors.cash[fill.seller];
    double& buyer_basis = world.actors.cost_basis[buyer_cell];
    double next_basis = detail::new_basis(buyer_cash, seller_cash, buyer_stock, seller_stock, buyer_basis, fill);
    double local_quantity = fill.quantity;
    if (buyer_export)
        local_quantity = is_food ? std::clamp(food_for_home, 0.0, double(fill.quantity)) : 0;
    double export_quantity = fill.quantity - local_quantity;
    if (buyer_export && is_food) {
        next_basis = buyer_basis;
        if (export_quantity > 0)
            next_basis = ((buyer_stock + local_quantity) * next_basis + export_quantity * fill.unit_price) /
                (buyer_stock + fill.quantity);
    }
    double amount = fill.quantity * fill.unit_price;
    world.change_actor_cash(fill.buyer, -amount);
    bool foreign_import = fill.imported && market_region != missing;
    Row seller_object = world.actors.objects[fill.seller];
    Row market_tile = foreign_import ? world.regions.objects[market_region] : missing;
    std::string seller_currency = foreign_import ? currency_name(world, seller_object) : "";
    std::string market_currency = foreign_import ? currency_name(world, market_tile) : "";
    bool cross_currency = foreign_import && !seller_currency.empty() && !market_currency.empty() &&
        seller_currency != market_currency;
    double seller_proceeds = amount;
    SalePayment payment;
    if (cross_currency) {
        const Row market_currency_row = world.regions.home_currency_rows[market_region];
        const double before = market_currency_row == missing
            ? world.wallet_balance(seller_object, market_currency)
            : world.wallet_balance_column(seller_object, market_currency_row);
        double statutory = 0, drawback = 0;
        Row institutions = world.attribute(market_tile, "_institutions");
        Row government = world.attribute(institutions, "gov");
        if (government != missing && !world.source.is_null(government) &&
            world.flag(government, "import_tariff_enabled")) {
            statutory = std::max(0.0, attribute_number(world, government, "import_tariff_rate"));
            if (world.flag(government, "import_drawback_enabled"))
                drawback = std::clamp(attribute_number(world, government, "import_drawback_rate"), 0.0, 1.0);
        }
        payment.tariff = amount * std::min(1.0, statutory);
        payment.rebate = payment.tariff * drawback;
        double proceeds = amount - payment.tariff + payment.rebate;
        double after = before + proceeds;
        if (market_currency_row == missing) world.set_wallet_balance(seller_object, market_currency, after);
        else world.set_wallet_balance_column(seller_object, market_currency_row, after);
        payment.wallet = after - before;
        double public_receipt = payment.tariff - payment.rebate;
        if (public_receipt > 0 && government != missing && !world.source.is_null(government)) {
            Row public_agent = world.resolve(world.field(government, "agent"));
            if (bank_accounts) {
                Row bank = world.regions.banks[market_region];
                double cash_before = bank_accounts->liquid_cash(world, bank, public_agent);
                bank_accounts->change_cash(world, bank, public_agent, public_receipt);
                double cash_after = bank_accounts->liquid_cash(world, bank, public_agent);
                payment.government = cash_after - cash_before;
            } else {
                Row actor = world.actor_row(public_agent);
                if (actor != missing) {
                    double cash_before = world.actors.cash[actor];
                    world.change_actor_cash(actor, public_receipt);
                    payment.government = world.actors.cash[actor] - cash_before;
                }
            }
        }
        seller_proceeds = proceeds / std::max(.05, repatriate_rate(
            world, world.regions.objects[world.actors.regions[fill.seller]], market_tile));
    } else {
        double cash_before = seller_cash;
        world.change_actor_cash(fill.seller, amount);
        payment.cash = world.actors.cash[fill.seller] - cash_before;
        if (foreign_import && seller_trader) {
            Row cell = world.attribute(seller_object, "_trader_revenue");
            const double prev = (cell == missing || world.source.is_null(cell)) ? 0.0 : world.source.numeric(cell);
            if (cell == missing)
                world.set_attribute(seller_object, "_trader_revenue", world.source.add_number(prev + amount));
            else
                world.source.set_number(cell, prev + amount);
        }
    }
    if (fill.imported && trade_sales != nullptr && market_region != missing) {
        Row source_name = world.attribute(seller_object, "home_region");
        if ((source_name == missing || world.source.is_null(source_name)) && fill.import_lot != missing)
            source_name = world.dictionary_find(fill.import_lot, "source_region");
        if (source_name != missing && !world.source.is_null(source_name))
            trade_sales->record(world.regions.objects[market_region], world.source.string(source_name),
                                good, fill.quantity, amount);
    }
    buyer_stock += local_quantity;
    if (export_quantity > 0) {
        world.actors.inventory_export[buyer_cell] += export_quantity;
        world.mark_actor_trade_inventory_dirty(fill.buyer, good, true, true);
    }
    seller_stock -= fill.quantity;
    if (fill.imported && !fill.import_parked)
        world.mark_actor_trade_inventory_dirty(fill.seller, good, false);
    else if (!fill.imported && seller_export)
        world.mark_actor_trade_inventory_dirty(fill.seller, good, true, true);
    Row acquisitions = missing;
    if (fill.imported) {
        Row links = fill.import_lot == missing ? missing : world.dictionary_find(fill.import_lot, "source_acquisitions");
        acquisitions = world.new_list(take_acquisition_rows(world, links, fill.quantity));
    } else if (seller_export) {
        Row links = world.attribute(seller_object, "trade_acquisition_lots");
        take_acquisition_rows(world, links, fill.quantity, good_name);
    }
    if (fill.imported && fill.import_lot != missing) {
        Row quantity = world.dictionary_find(fill.import_lot, "quantity");
        if (quantity != missing) {
            double left = std::max(0.0, world.source.numeric(quantity) - fill.quantity);
            if (world.source.nodes[quantity].tag == 'i')
                world.source.set_integer(quantity, static_cast<int64_t>(left));
            else world.source.set_number(quantity, left);
        }
    }
    buyer_basis = next_basis;
    changed[fill.buyer] = true;
    if (!fill.imported && !seller_export) changed[fill.seller] = true;
    if (fill.imported) {
        if (fill.import_parked) changed_parked[fill.seller] = true;
    }
    if (is_food && !buyer_export) {
        world.actors.food_purchased[fill.buyer] += fill.quantity;
        world.actors.food_purchased_dirty[fill.buyer] = 1;
    }
    touch(fill.buyer);
    touch(fill.seller);
    if (turn) {
        if (consumption && journal_purpose == missing) {
            journal_purpose = world.source.add_collection('o', {});
            world.source.put(journal_purpose, "enum", world.source.add_text("market_order_purpose.OrderPurpose"));
            world.source.put(journal_purpose, "name", world.source.add_text("CONSUMPTION"));
        }
        uint64_t sale_id = record_market_sale(world, *turn, fill, good_name, journal_purpose, payment, acquisitions);
        if (export_quantity >= 1)
            record_export_purchase(world, fill, good_name, sale_id, static_cast<int64_t>(export_quantity));
    }
    return fill.imported ? seller_proceeds : payment.cash;
}
void WorldMarketSettlement::save() {
    std::sort(touched.begin(), touched.end());
    for (Row actor : touched) if (changed[actor]) {
        const Row cell = world.actors.inventory_offsets[actor] + good;
        world.set_actor_inventory_graph_number(actor, good, world.actors.inventory[cell]);
        world.set_actor_cost_basis_graph_number(actor, good, world.actors.cost_basis[cell]);
    }
    for (Row actor : touched) if (changed_parked[actor])
        world.set_parked_inventory(world.actors.objects[actor], world.regions.objects[market_region], good, parked[actor]);
}
}

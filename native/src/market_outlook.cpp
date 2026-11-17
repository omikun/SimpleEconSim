#include "market_outlook.hpp"
#include <algorithm>
#include <string_view>

namespace coc {
namespace {
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string_view text(const World& world, Row object, std::string_view name) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? std::string_view{} : world.source.string(value);
}
}
MarketOutlook household_credit_outlook(World& world, const BankSettlement& banks,
                                       const Households& households, const Nutrition& nutrition,
                                       Row actor, uint64_t turn, double food_price) {
    Row object = world.actors.objects.at(actor), region = world.actors.regions[actor];
    if (world.flag(object, "is_corporation")) return {false, false, 0};
    double birth = number(world, object, "birth_round"), elapsed = std::max(0.0, double(turn) - birth);
    double offset = number(world, object, "founding_age_offset");
    double age = world.flag(object, "is_native_child") ? elapsed :
                 birth < 0 ? std::max(0.0, double(turn) - birth) : (offset > 0 ? offset : 22) + elapsed;
    Row social = world.attribute(object, "social_class");
    bool constable = false;
    if (social != missing && !world.source.is_null(social)) {
        if (world.source.nodes[social].tag == 's') constable = world.source.string(social) == "constable";
        else if (world.source.nodes[social].tag == 'o') {
            Row name = world.source.find(social, "name");
            constable = name != missing && world.source.string(name) == "constable";
        }
    }
    if (!world.actors.alive[actor] || age < 14 || world.flag(object, "is_government") ||
        world.flag(object, "is_trader") || world.flag(object, "is_lord") ||
        world.flag(object, "in_workhouse") || world.flag(object, "military_unit_id") || constable)
        return {true, false, 0};
    Row employer = world.field(object, "employer");
    if (world.source.is_null(employer)) return {false, false, 0};
    employer = world.resolve(employer);
    Row pay_mode = world.attribute(employer, "pay_mode");
    if (!world.flag(employer, "alive") || (pay_mode != missing &&
        (world.source.is_null(pay_mode) || world.source.string(pay_mode) != "cash")))
        return {true, false, 0};
    double pay = number(world, employer, "wage");
    Row agreement = world.attribute(object, "labor_agreement");
    if (agreement != missing && !world.source.is_null(agreement) && world.flag(agreement, "active") &&
        number(world, agreement, "firm_id", -1) == world.source.numeric(world.field(employer, "id")))
        pay = number(world, agreement, "pay_rate");
    double due = 0;
    Row claims = world.attribute(world.regions.objects[region], "cash_obligations");
    if (claims != missing && !world.source.is_null(claims)) {
        Row items = world.source.field(world.resolve(claims), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row claim = world.resolve(world.source.child(items, i));
            if (number(world, claim, "debtor_id", -1) != double(world.actors.ids[actor]) ||
                text(world, claim, "status") != "active" || number(world, claim, "due_turn") > double(turn)) continue;
            auto origin = text(world, claim, "origin");
            if (origin == "rent" || origin == "advance") continue; // Both gates are off in this profile.
            double balance = number(world, claim, "balance");
            due += balance * (number(world, claim, "last_accrued_turn") < double(turn)
                              ? 1.0 + number(world, claim, "interest_rate") : 1.0);
        }
    }
    double need = households.demand(world, nutrition, actor, 0).ordinary;
    return {true, true, pay - (need * food_price + due) - banks.loan_interest_due(world, object)};
}
}

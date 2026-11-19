#include "mortality.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
namespace {
double number(World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string_view good_name(World& world, Row value) {
    value = world.resolve(value);
    if (world.source.nodes[value].tag == 's') return world.source.string(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}
bool last_of_profession(World& world, Row region, Row actor_row, std::string_view output) {
    if (world.flag(world.actors.objects[actor_row], "is_trader")
            || output == "gov") return false;
    for (Row row = world.regions.actor_offsets[region]; row < world.regions.actor_offsets[region + 1]; ++row) {
        if (row == actor_row || !world.actors.alive[row]) continue;
        Row person = world.actors.objects[row];
        if (world.flag(person, "is_trader")) continue;
        if (good_name(world, world.field(person, "output")) == output) return false;
    }
    return true;
}
}

Mortality::Mortality(World& state, RandomCache& random_cache, Nutrition& nutrition_state,
                     BankSettlement& settlement, Wealth& values)
    : world(state), random(random_cache), nutrition(nutrition_state), banks(settlement), wealth(values) {}

bool Mortality::attempt(Row region, Row actor_row, uint64_t turn,
                        double cost_of_living, size_t current_population,
                        double carrying_capacity, bool* died_of_starvation) {
    if (died_of_starvation) *died_of_starvation = false;
    if (!world.actors.alive[actor_row]) return false;
    Row object = world.actors.objects[actor_row];
    world.set_attribute(object, "died_of_starvation", world.source.add_boolean(false));

    const double deficit = std::max(0.0, nutrition.deficit(actor_row));
    const double baseline = std::max(1.0, nutrition.baseline_need(actor_row));
    const double reserve = std::max(0.0, nutrition.reserve(actor_row));
    const double hazard = std::min(.8, (1.0 - std::exp(-.7 * deficit / baseline))
                                           * std::exp(-reserve / 5000.0));
    const double starvation_draw = hazard > 0 ? random.uniform() : 1.0;
    const bool starved = hazard > 0 && starvation_draw < hazard;
    bool died = starved;

    if (!starved) {
        static constexpr double age_risk[] = {.0002, .0003, .0007, .0013, .0025,
                                               .006, .013, .027, .06, .13};
        const double age = std::max(0.0, double(turn) - number(world, object, "birth_round"));
        const size_t band = std::min<size_t>(size_t(age / 15.0), std::size(age_risk) - 1);
        double probability = age_risk[band];
        Row institution = world.field(world.regions.objects[region], "_institutions");
        Row government = world.field(institution, "gov");
        if (!world.source.is_null(government))
            probability *= std::max(0.0, number(world, world.resolve(government), "mortality_multiplier", 1.0));

        const double wealth_value = wealth.value(world, banks, actor_row);
        if (age < 105 && probability > 0 && wealth_value > cost_of_living) {
            const double age_weight = std::max(0.0, 1.0 - std::pow(age / 105.0, 6.0));
            double wealth_factor = std::clamp(std::pow(cost_of_living / std::max(.01, wealth_value), 2.0), .01, 1.0);
            Row parent_wealth = world.attribute(object, "_birth_parent_wealth");
            const double protection_until = number(world, object, "_birth_protection_until");
            if (parent_wealth != missing && !world.source.is_null(parent_wealth)
                    && double(turn) < protection_until) {
                const double inherited_factor = std::clamp(
                    std::pow(cost_of_living / std::max(.01, world.source.numeric(parent_wealth)), 2.0), .01, 1.0);
                const double fade = std::clamp((protection_until - double(turn)) / 25.0, 0.0, 1.0);
                wealth_factor = wealth_factor * (1.0 - fade) + inherited_factor * fade;
            }
            probability *= 1.0 - (1.0 - wealth_factor) * age_weight;
        }
        const double threshold = carrying_capacity * .85;
        if (current_population > threshold) {
            const double overage = current_population - threshold;
            probability *= 1.0 + (overage / (carrying_capacity * .15)) * 4.0;
        }
        const double attrition = std::max(0.0, number(world, object, "health_attrition"));
        if (attrition > 0) probability *= 1.0 + std::min(3.0, attrition * 1.5);

        Row output = world.field(object, "output");
        if (last_of_profession(world, region, actor_row, good_name(world, output))) return false;
        died = random.uniform() <= probability;
    }

    if (!died) return false;
    world.actors.alive[actor_row] = false;
    world.actor_table_dirty = true;
    world.set_attribute(object, "alive", world.source.add_boolean(false));
    if (starved) {
        world.set_attribute(object, "died_of_starvation", world.source.add_boolean(true));
        if (died_of_starvation) *died_of_starvation = true;
    }
    return true;
}
}

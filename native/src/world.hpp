#pragma once
#include "gameplay_schema.hpp"
#include "index_types.hpp"
#include "snapshot.hpp"
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace coc {
struct Actors {
    struct ParkedCargo {
        Row region = missing;
        std::vector<double> goods;
    };
    std::vector<uint64_t> ids;
    std::vector<Row> objects;
    std::vector<Row> regions;
    std::vector<Row> destination_regions;
    std::vector<uint8_t> destination_region_dirty;
    std::vector<Row> parent_slots, parent_objects, grandparent_objects;
    std::vector<Row> trade_good_ids, trade_good_values;
    std::vector<uint8_t> trade_good_present, trade_good_dirty;
    std::vector<Row> employers;
    std::vector<Row> outputs;
    // Reverse runtime index in employer-ordered contiguous ranges.
    std::vector<Row> employee_offsets{0}, employee_rows;
    std::vector<uint64_t> employee_order;
    uint64_t next_employee_order = 0;
    bool employee_index_dirty = true;
    std::vector<double> cash;
    std::vector<uint8_t> cash_floating;
    std::vector<double> consumption_multiplier;
    std::vector<Row> consumption_multiplier_cells;
    std::vector<uint8_t> consumption_multiplier_dirty;
    std::vector<double> calorie_need_kcal;
    std::vector<Row> calorie_need_cells;
    std::vector<uint8_t> calorie_need_dirty;
    std::vector<double> work_fatigue;
    std::vector<Row> work_fatigue_cells;
    std::vector<uint8_t> work_fatigue_dirty;
    std::vector<double> birth_round, founding_age_offset;
    std::vector<Row> origin_nation_rows;
    std::vector<uint8_t> homesteader;
    std::vector<double> military_xp;
    std::vector<double> wage, shift_hours;
    std::vector<uint8_t> wage_present;
    std::vector<uint8_t> company_store_enabled, pay_mode;
    std::vector<double> health_attrition, engineering_work_share, subsistence_travel_work;
    std::vector<uint64_t> engineering_work_turn, subsistence_arrival_turn;
    std::vector<double> remaining_cash;
    std::vector<Row> remaining_cash_cells;
    std::vector<uint8_t> remaining_cash_present, remaining_cash_dirty;
    std::vector<uint8_t> social_classes, social_class_dirty;
    std::vector<double> hungry_steps;
    std::vector<Row> hungry_steps_cells;
    std::vector<uint8_t> hungry_steps_dirty;
    std::vector<double> retained_earnings;
    std::vector<uint8_t> retained_earnings_dirty;
    std::vector<double> food_purchased;
    std::vector<uint8_t> food_purchased_dirty;
    std::vector<double> food_levied_this_turn, food_levy_cap_this_turn, food_aid_received_this_turn;
    std::vector<double> emergency_food_units;
    std::vector<Row> food_levied_cells, food_levy_cap_cells, food_aid_received_cells;
    std::vector<uint8_t> food_levy_cap_present, food_levied_floating, food_aid_received_floating;
    std::vector<uint8_t> food_turn_state_dirty;
    std::vector<uint8_t> alive;
    std::vector<uint8_t> military;
    std::vector<uint8_t> company_owned;
    std::vector<Row> company_owner_slots;
    std::vector<uint8_t> has_primary_livelihood, primary_livelihood_dirty;
    std::vector<uint8_t> business_closed, in_workhouse;
    std::vector<uint8_t> work_withheld;
    // Role and lifecycle flags are authoritative here between import/export.
    // Bits: corporation, government, trader, lord, native child.
    std::vector<uint8_t> role_flags;
    std::vector<uint8_t> actor_state_dirty;
    std::vector<uint32_t> inventory_offsets{0};
    std::vector<double> inventory, cost_basis, inventory_export, inventory_foreign, inventory_transit;
    std::vector<double> inventory_graph_values;
    std::vector<uint8_t> inventory_graph_floating, inventory_graph_dirty;
    std::vector<double> cost_basis_graph_values;
    std::vector<uint8_t> cost_basis_graph_dirty;
    std::vector<uint8_t> inventory_export_floating, inventory_foreign_floating;
    std::vector<uint8_t> inventory_export_dirty, inventory_foreign_dirty;
    // Row-major actor-by-currency matrix. wallet_stride grows geometrically
    // when a new currency appears, avoiding one allocation per actor.
    std::vector<double> wallet_balances;
    size_t wallet_stride = 0;
    std::vector<std::string> wallet_currencies;
    std::unordered_map<std::string, Row> wallet_currency_rows;
    std::vector<Row> wallet_order_columns, wallet_dirty_columns;
    std::vector<size_t> wallet_order_counts, wallet_dirty_counts;
    std::vector<std::vector<ParkedCargo>> parked_cargo;

    void ensure_wallet_capacity(size_t actor_count, size_t currency_count) {
        if (currency_count > wallet_stride) {
            size_t new_stride = wallet_stride ? wallet_stride : 4;
            while (new_stride < currency_count) new_stride *= 2;
            const size_t old_rows = wallet_stride ? wallet_balances.size() / wallet_stride : 0;
            std::vector<double> expanded(actor_count * new_stride, 0);
            std::vector<Row> expanded_order(actor_count * new_stride, missing);
            std::vector<Row> expanded_dirty(actor_count * new_stride, missing);
            for (size_t actor = 0; actor < old_rows && actor < actor_count; ++actor)
                for (size_t currency = 0; currency < wallet_stride; ++currency) {
                    expanded[actor * new_stride + currency] = wallet_balances[actor * wallet_stride + currency];
                    expanded_order[actor * new_stride + currency] = wallet_order_columns[actor * wallet_stride + currency];
                    expanded_dirty[actor * new_stride + currency] = wallet_dirty_columns[actor * wallet_stride + currency];
                }
            wallet_balances.swap(expanded);
            wallet_order_columns.swap(expanded_order);
            wallet_dirty_columns.swap(expanded_dirty);
            wallet_stride = new_stride;
        } else if (wallet_balances.size() < actor_count * wallet_stride) {
            wallet_balances.resize(actor_count * wallet_stride, 0);
            wallet_order_columns.resize(actor_count * wallet_stride, missing);
            wallet_dirty_columns.resize(actor_count * wallet_stride, missing);
        }
    }

    size_t wallet_cell(size_t actor, size_t currency) const {
        return actor * wallet_stride + currency;
    }
};
enum ActorSocialClass : uint8_t {
    LordClass, LandlordClass, IndustrialistClass, ArtisanClass, WorkerClass,
    SerfClass, TenantClass, DispossessedClass, UnsetSocialClass, ConstableClass,
    OtherSocialClass
};
enum ActorPayMode : uint8_t { PayModeMissing, PayModeNull, PayModeCash, PayModeScrip, PayModeOther };
enum class RegionOpeningValue : uint8_t { CostOfLiving, FoodPrice, AllGoodsPrice };
inline constexpr std::array<std::string_view, 8> actor_social_class_names = {
    "lord", "landlord", "industrialist", "petty_bourgeois", "proletarian",
    "serf", "tenant", "dispossessed"
};
enum ActorRole : uint8_t {
    CorporationRole = 1 << 0,
    GovernmentRole = 1 << 1,
    TraderRole = 1 << 2,
    LordRole = 1 << 3,
    NativeChildRole = 1 << 4
};
struct Regions {
    struct SeasonalWorkOrder {
        Row object = missing;
        std::string farm_id;
        uint64_t turn = 0, payer_id = 0;
        double pay_rate = 0, quantity = 0, delivered = 0;
        bool completed = false;
    };
    std::vector<Row> objects;
    size_t recipe_stride = 0;
    std::vector<Row> recipe_rows, recipe_key_rows;
    std::vector<Row> seasonal_work_orders;
    std::vector<std::vector<SeasonalWorkOrder>> seasonal_work_order_records;
    std::vector<std::unordered_set<uint64_t>> pollution_revolt_ids;
    std::vector<std::string> names;
    std::vector<Row> home_currency_rows;
    std::vector<Row> banks;
    std::vector<uint8_t> wilderness;
    std::vector<uint8_t> ocean;
    std::vector<double> elevation, wilderness_population;
    std::vector<double> workday_cap, soil_fertility, pollution_water;
    std::vector<double> food_terrain, crop_yield_per_area, scenario_food_yield_modifier;
    std::vector<uint64_t> scenario_food_yield_modifier_until, crop_input_turn;
    std::vector<uint8_t> scenario_food_yield_modifier_until_present;
    std::vector<double> crop_input_factor;
    std::vector<double> agricultural_area;
    std::vector<double> max_agents;
    std::vector<uint8_t> max_agents_present;
    std::vector<uint64_t> seasonal_phase_offset;
    std::vector<uint8_t> food_economy_v2, food_opening_balanced, food_economy_version_dirty;
    std::vector<Row> food_economy_version_cells;
    std::vector<double> cost_of_living, food_price, all_goods_price;
    std::vector<Row> cost_of_living_cells, food_price_cells, all_goods_price_cells;
    std::vector<uint8_t> opening_price_dirty;
    // Roster positions index this list; values are stable actor slots.
    std::vector<Row> actor_roster;
    std::vector<uint32_t> actor_offsets{0};
    std::vector<uint32_t> neighbor_offsets{0};
    std::vector<Row> neighbor_regions;
    // Import-time turn grouping, flattened in nation/province/tile order.
    std::vector<uint32_t> turn_group_offsets{0};
    std::vector<Row> turn_group_regions;
    std::vector<uint8_t> turn_group_is_provincial;
    std::vector<Row> nation_rows, province_rows;
};
struct NationRecords {
    std::vector<Row> objects, province_rows;
    std::vector<std::string> names, currencies;
    std::vector<uint32_t> province_offsets{0};
};
struct ProvinceRecords {
    std::vector<Row> objects, nation_rows, tile_regions;
    std::vector<std::string> names;
    std::vector<uint32_t> tile_offsets{0};
};
struct FarmRecords {
    std::vector<Row> objects, keys, regions, operators, employers, crops, work_histories;
    std::vector<std::string> ids, key_names, plot_ids;
    std::vector<uint64_t> operator_ids, employer_ids, created_turns;
    std::vector<double> area, food_milli, storage_capacity, loss_remainder, harvest_total;
    std::vector<uint64_t> crop_epochs, crop_last_turns, crop_growth_counts;
    std::vector<double> crop_planted_area, crop_seed_used, crop_sow_work, crop_tend_work;
    std::vector<double> crop_harvest_work, crop_growth_sum, crop_harvested, crop_potential;
    std::vector<uint8_t> crop_present, crop_epoch_present, crop_last_turn_present;
    std::vector<uint8_t> crop_potential_present, crop_closed;
    std::vector<uint8_t> crop_new;
    std::vector<std::vector<uint8_t>> crop_dirty_order;
    std::vector<uint8_t> new_records;
    std::vector<std::vector<std::pair<std::string, double>>> work_history_values;
    std::vector<uint8_t> work_history_dirty, planting_plan_dirty;
    std::vector<uint64_t> planting_plan_turns;
    std::vector<double> planting_plan_area, planting_plan_need, planting_plan_stock;
    std::vector<uint8_t> employer_present, employer_is_null;
    std::vector<uint8_t> operator_dirty, employer_dirty, area_dirty, food_dirty;
    std::vector<uint8_t> storage_dirty, harvest_total_dirty, loss_remainder_dirty;
    std::vector<std::vector<Row>> region_rows;
    std::vector<Row> rows_by_object, rows_by_crop_object;
};

class World {
public:
    explicit World(Snapshot snapshot);
    Snapshot source;
    GameplayFlags gameplay_flags;
    bool has_flag(GameplayFlag flag) const { return gameplay_flags.has(flag); }
    bool local_market_enabled = false;
    bool regional_trade_enabled = false;
    bool forex_enabled = false;
    bool production_enabled = false;
    bool household_lifecycle_enabled = false;
    bool disease_enabled = false;
    bool trade_epidemic_spread_enabled = false;
    bool birth_benefits_enabled = false;
    bool chain_immigration_enabled = false;
    bool migration_enabled = false;
    bool frontier_claims_enabled = false;
    bool household_food_enabled = false;
    bool wilderness_enabled = false;
    bool taxation_enabled = false;
    bool food_spoilage_enabled = false;
    bool foraging_enabled = false;
    bool actor_roster_dirty = false;
    bool migrated_birth_benefit_flag = false;
    uint64_t turn = 0;
    Actors actors;
    Regions regions;
    NationRecords nations;
    ProvinceRecords provinces;
    FarmRecords farms;
    std::vector<Row> bank_objects;
    size_t shared_bank_regions = 0;
    Row resolve(Row value) const;
    Row field(Row object, std::string_view name) const;
    Row dictionary(Row object, std::string_view key) const;
    Row graph_root() const;
    Row object_of_type(std::string_view type) const;
    Row government_for_actor(Row actor) const;
    void register_citizen(Row government, uint64_t actor_id);
    Row actor_object(uint64_t id) const;
    Row actor_row(Row object) const;
    NodeRow actor_node(ActorRow actor) const { return NodeRow(actors.objects.at(actor.raw())); }
    RegionRow actor_region(ActorRow actor) const { return RegionRow(actors.regions.at(actor.raw())); }
    NodeRow region_node(RegionRow region) const { return NodeRow(regions.objects.at(region.raw())); }
    BankRow region_bank(RegionRow region) const { return BankRow(regions.banks.at(region.raw())); }
    RowRange region_actor_range(RegionRow region) const {
        return {regions.actor_offsets.at(region.raw()), regions.actor_offsets.at(region.raw() + 1)};
    }
    Row farm_row(Row object) const;
    Row crop_farm_row(Row object) const;
    void index_region_farms(Row region);
    void register_farm(Row region, Row key, Row object);
    Row append_farm_record(Row region, Row key, std::string key_name, Row object, bool is_new);
    void sync_farm_field(Row farm, std::string_view key, Row value);
    void sync_crop_field(Row crop, std::string_view key, Row value);
    Row create_farm_record(Row region, std::string id, std::string plot, uint64_t operator_id,
                           double area, uint64_t created_turn, double storage_capacity);
    void set_farm_operator(Row farm, uint64_t actor_id);
    void set_farm_employer(Row farm, bool is_null, uint64_t actor_id = UINT64_MAX);
    void set_farm_number(Row farm, std::string_view key, double value);
    void set_farm_food(Row farm, double value);
    void record_farm_work(Row farm, uint64_t turn, double supplied);
    void set_farm_planting_plan(Row farm, uint64_t turn, double area, double need, double stock);
    void flush_farm_records();
    void flush_seasonal_work_orders(Row region);
    void start_crop(Row farm, uint64_t epoch, double planted_area, double seed_used);
    void set_crop_number(Row farm, std::string_view key, double value);
    void set_crop_integer(Row farm, std::string_view key, uint64_t value);
    void set_crop_closed(Row farm, bool value);
    void flush_crop_records();
    Row employer_slot(Row actor_object) const;
    bool has_actor_role(Row actor, ActorRole role) const;
    bool actor_work_withheld(Row actor) const;
    size_t employee_count(Row actor) const;
    Row employee_at(Row actor, size_t index) const;
    void rebuild_employee_index();
    void flush_actor_flags_to_graph();
    void flush_actor_calorie_needs_to_graph();
    void flush_actor_work_fatigue_to_graph();
    void flush_actor_remaining_cash_to_graph();
    void flush_actor_social_classes_to_graph();
    void flush_actor_primary_livelihood_to_graph();
    void flush_actor_destinations_to_graph();
    void flush_actor_trade_goods_to_graph();
    void flush_actor_hunger_to_graph();
    void reset_actor_food_levies();
    void flush_actor_food_turn_state_to_graph();
    void flush_actor_retained_earnings_to_graph();
    void reset_actor_food_purchased();
    void flush_actor_food_purchased_to_graph();
    void flush_wallets_to_graph();
    void flush_actor_trade_inventory_to_graph();
    void mark_actor_trade_inventory_dirty(Row actor, uint32_t good, bool exported, bool floating = false);
    double actor_inventory_graph_value(Row actor, uint32_t good) const;
    bool actor_inventory_graph_is_floating(Row actor, uint32_t good) const;
    void set_actor_inventory_graph_number(Row actor, uint32_t good, double value);
    void set_actor_inventory_graph_integer(Row actor, uint32_t good, int64_t value);
    void flush_actor_inventory_to_graph();
    void set_actor_cost_basis_graph_number(Row actor, uint32_t good, double value);
    void flush_actor_cost_basis_to_graph();
    void flush_actor_graph_columns();
    Row region_row(Row object) const;
    Row region_recipe(Row region, Row good) const;
    Row region_recipe_key(Row region, Row good) const;
    std::string_view region_name(Row region) const { return regions.names.at(region); }
    std::string_view region_name_of(Row object) const;
    Row commodity_id(std::string_view name) const;
    std::string_view commodity_name(Row id) const;
    Row commodity_value(Row id) const { return commodity_values.at(id); }
    Row actor_output(Row actor) const { return actors.outputs.at(actor); }
    std::string_view actor_output_name(Row actor) const { return commodity_name(actor_output(actor)); }
    Row actor_output_for_object(Row object) const {
        Row actor = actor_row(object);
        return actor == missing ? missing : actors.outputs.at(actor);
    }
    std::string_view actor_output_name_for_object(Row object) const {
        return commodity_name(actor_output_for_object(object));
    }
    double actor_wage(Row actor, double fallback = 0) const {
        return actors.wage_present.at(actor) ? actors.wage.at(actor) : fallback;
    }
    double actor_shift_hours(Row actor) const { return actors.shift_hours.at(actor); }
    bool actor_stores_food(Row actor) const {
        return actors.company_store_enabled.at(actor) || actors.pay_mode.at(actor) == PayModeScrip;
    }
    bool actor_pay_mode_allows_cash(Row actor) const {
        const auto mode = actors.pay_mode.at(actor);
        return mode == PayModeMissing || mode == PayModeCash;
    }
    double actor_remaining_cash(Row actor, double fallback) const {
        return actors.remaining_cash_present.at(actor) ? actors.remaining_cash.at(actor) : fallback;
    }
    double wallet_balance(Row actor, std::string_view currency) const;
    double wallet_balance_column(Row actor_object, Row currency_column) const;
    size_t wallet_order_size(Row actor) const;
    Row wallet_order_at(Row actor, size_t index) const;
    Row wallet_currency_row(std::string_view currency);
    void set_wallet_balance(Row actor, std::string_view currency, double amount);
    void set_wallet_balance_column(Row actor_object, Row currency_column, double amount);
    void change_transit_inventory(Row actor, uint32_t good, double amount);
    double parked_inventory(Row actor, Row region, uint32_t good) const;
    bool has_parked_inventory(Row actor, Row region) const;
    void set_parked_inventory(Row actor, Row region, uint32_t good, double amount);
    void erase_parked_region(Row actor, Row region);
    void clear_parked_inventory(Row actor);
    Row new_list(const std::vector<Row>& values);
    Row new_set(const std::vector<Row>& values);
    Row new_dictionary();
    Row new_dictionary(const std::vector<std::pair<Row, Row>>& entries);
    Row reference(Row object);
    Row new_instance(std::string_view type, Row fields);
    Row clone_instance(Row object);
    Row dictionary_find(Row object, std::string_view key) const;
    void dictionary_put(Row object, std::string_view key, Row value);
    void dictionary_erase(Row object, std::string_view key);
    Row attribute(Row object, std::string_view name) const;
    bool flag(Row object, std::string_view name) const;
    void set_attribute(Row object, std::string_view name, Row value);
    void set_actor_cash(Row actor, double value, bool floating = true);
    void change_actor_cash(Row actor, double amount);
    double region_opening_value(Row region, RegionOpeningValue field) const;
    double region_cpi(Row region) const;
    void set_region_opening_value(Row region, RegionOpeningValue field, double value);
    void flush_region_opening_values_to_graph();
    void set_region_food_economy_version(Row region, bool initialized);
    void flush_region_food_economy_version_to_graph();
    Row register_actor_runtime(Row region, Row actor);
    void finalize_actor_appends(const std::vector<Row>& actors);
    void rebuild_index();
private:
    std::vector<Row> objects;
    std::vector<Row> actor_rows_by_object;
    std::vector<Row> region_rows_by_object;
    std::unordered_map<uint64_t, Row> actor_objects_by_id;
    std::unordered_map<uint64_t, Row> government_by_citizen;
    std::unordered_map<std::string, Row> commodity_ids;
    std::vector<std::string> commodity_names;
    std::vector<Row> commodity_values;
    std::unordered_map<std::string, Row> region_rows_by_name;
    mutable Row random_cache_object = missing;
    mutable bool random_cache_lookup_done = false;
    void validate();
    void index();
    Row append_actor_columns(Row region, Row person);
    Row clone_mutable(Row value, size_t depth = 0);
    Row register_object(Row object);
};
}

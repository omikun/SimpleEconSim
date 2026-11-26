#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>

namespace coc {

// Zero-overhead strongly-typed 32-bit slot index to prevent accidentally
// mixing actor, region, bank, farm, commodity, currency, and snapshot node rows.
template<class Tag>
struct StrongRow {
    uint32_t value = UINT32_MAX;

    constexpr StrongRow() = default;
    constexpr explicit StrongRow(uint32_t raw) : value(raw) {}

    constexpr uint32_t raw() const { return value; }
    constexpr bool valid() const { return value != UINT32_MAX; }
    constexpr explicit operator bool() const { return valid(); }

    constexpr bool operator==(StrongRow other) const { return value == other.value; }
    constexpr bool operator!=(StrongRow other) const { return value != other.value; }
    constexpr bool operator<(StrongRow other) const { return value < other.value; }
    constexpr bool operator<=(StrongRow other) const { return value <= other.value; }
    constexpr bool operator>(StrongRow other) const { return value > other.value; }
    constexpr bool operator>=(StrongRow other) const { return value >= other.value; }

    static constexpr StrongRow invalid() { return StrongRow(UINT32_MAX); }
};

struct ActorRowTag {};
struct RegionRowTag {};
struct BankRowTag {};
struct FarmRowTag {};
struct NodeRowTag {};
struct GoodRowTag {};
struct CurrencyRowTag {};

using ActorRow = StrongRow<ActorRowTag>;
using RegionRow = StrongRow<RegionRowTag>;
using BankRow = StrongRow<BankRowTag>;
using FarmRow = StrongRow<FarmRowTag>;
using NodeRow = StrongRow<NodeRowTag>;
using GoodRow = StrongRow<GoodRowTag>;
using CurrencyRow = StrongRow<CurrencyRowTag>;

static_assert(sizeof(ActorRow) == sizeof(uint32_t));
static_assert(sizeof(RegionRow) == sizeof(uint32_t));
static_assert(sizeof(BankRow) == sizeof(uint32_t));

struct RowRange {
    uint32_t begin = 0;
    uint32_t end = 0;
    constexpr uint32_t size() const { return end - begin; }
    constexpr bool empty() const { return begin == end; }
};

} // namespace coc

namespace std {
template<class Tag>
struct hash<coc::StrongRow<Tag>> {
    size_t operator()(coc::StrongRow<Tag> row) const noexcept {
        return std::hash<uint32_t>{}(row.raw());
    }
};
}

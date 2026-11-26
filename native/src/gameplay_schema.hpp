#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace coc {
#define COC_CONSTANT(python_name, name, value) inline constexpr unsigned name = value;
#define COC_FLAG(name)
#include "../../core/gameplay_schema.inc"
#undef COC_FLAG
#undef COC_CONSTANT

enum class GameplayFlag : uint8_t {
#define COC_CONSTANT(python_name, name, value)
#define COC_FLAG(name) name,
#include "../../core/gameplay_schema.inc"
#undef COC_FLAG
#undef COC_CONSTANT
    count
};

inline constexpr std::array gameplay_names{
#define COC_CONSTANT(python_name, name, value)
#define COC_FLAG(name) std::string_view{#name},
#include "../../core/gameplay_schema.inc"
#undef COC_FLAG
#undef COC_CONSTANT
};

static_assert(static_cast<size_t>(GameplayFlag::count) == gameplay_names.size(),
              "GameplayFlag enum count mismatch");
static_assert(gameplay_names.size() <= 64, "GameplayFlags bitmask supports at most 64 flags");

constexpr uint64_t flag_bit(GameplayFlag flag) {
    return uint64_t{1} << static_cast<uint8_t>(flag);
}

struct GameplayFlags {
    uint64_t bits = 0;
    constexpr bool has(GameplayFlag flag) const { return (bits & flag_bit(flag)) != 0; }
    constexpr void set(GameplayFlag flag, bool value = true) {
        if (value) bits |= flag_bit(flag);
        else bits &= ~flag_bit(flag);
    }
    constexpr bool operator==(GameplayFlags other) const { return bits == other.bits; }
    constexpr bool operator!=(GameplayFlags other) const { return bits != other.bits; }
};

template <typename... Flags>
constexpr GameplayFlags make_gameplay_flags(Flags... flags) {
    return GameplayFlags{(uint64_t{0} | ... | flag_bit(flags))};
}
}

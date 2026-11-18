#pragma once
#include <array>
#include <string_view>

namespace coc {
#define COC_CONSTANT(python_name, name, value) inline constexpr unsigned name = value;
#define COC_FLAG(name)
#include "../../core/gameplay_schema.inc"
#undef COC_FLAG
#undef COC_CONSTANT

inline constexpr std::array gameplay_names{
#define COC_CONSTANT(python_name, name, value)
#define COC_FLAG(name) std::string_view{#name},
#include "../../core/gameplay_schema.inc"
#undef COC_FLAG
#undef COC_CONSTANT
};
}

#pragma once
#include "world.hpp"
#include <array>

namespace coc {
// CPython Random's MT19937 state and draw order, including getrandbits rejection.
class Random {
public:
    explicit Random(World& world);
    uint32_t word();
    double uniform();
    double gaussian();
    uint32_t below(uint32_t limit);
    uint64_t state_signature() const;
    void save(World& world) const;
    uint64_t words_used = 0;
private:
    std::array<uint32_t, 624> state;
    uint32_t index;
    Row serialized_rng_tuple;
    Row serialized_state;
    mutable Row serialized_gaussian;
    double gaussian_next = 0;
    bool has_gaussian_next = false;
    void twist();
};
class RandomCache {
public:
    RandomCache(World& world, Random& random);
    void reset();
    double uniform();
    size_t cursor_index() const { return cursor; }
    void save(World& world) const;
private:
    Random& random;
    Row object, serialized_buffer;
    std::vector<double> buffer;
    size_t cursor;
    bool refilled = false;
};
}

#include "random.hpp"
#include <cmath>
#include <stdexcept>

namespace coc {
Random::Random(World& world) {
    auto root = world.graph_root();
    auto tuple = world.source.field(world.dictionary(root, "python_rng"), "tuple");
    serialized_rng_tuple = tuple;
    if (world.source.integer(world.source.child(tuple, 0)) != 3)
        throw std::runtime_error("Unsupported CPython RNG state version");
    serialized_state = world.source.field(world.source.child(tuple, 1), "tuple");
    if (world.source.nodes[serialized_state].count != 625)
        throw std::runtime_error("Invalid MT19937 state length");
    for (size_t i = 0; i < state.size(); ++i) {
        auto value = world.source.integer(world.source.child(serialized_state, i));
        if (value > UINT32_MAX) throw std::runtime_error("Invalid MT19937 word");
        state[i] = value;
    }
    auto cursor = world.source.integer(world.source.child(serialized_state, 624));
    if (cursor > 624) throw std::runtime_error("Invalid MT19937 cursor");
    index = cursor;
    serialized_gaussian = world.source.child(tuple, 2);
    if (!world.source.is_null(serialized_gaussian)) {
        gaussian_next = world.source.numeric(serialized_gaussian);
        has_gaussian_next = true;
    }
}
void Random::twist() {
    for (size_t i = 0; i < state.size(); ++i) {
        uint32_t value = (state[i] & 0x80000000U) | (state[(i + 1) % 624] & 0x7fffffffU);
        state[i] = state[(i + 397) % 624] ^ (value >> 1) ^ ((value & 1) ? 0x9908b0dfU : 0);
    }
    index = 0;
}
uint32_t Random::word() {
    if (index >= 624) twist();
    uint32_t value = state[index++];
    value ^= value >> 11;
    value ^= (value << 7) & 0x9d2c5680U;
    value ^= (value << 15) & 0xefc60000U;
    value ^= value >> 18;
    ++words_used;
    return value;
}
double Random::uniform() {
    uint32_t high = word() >> 5;
    uint32_t low = word() >> 6;
    return (high * 67108864.0 + low) / 9007199254740992.0;
}
double Random::gaussian() {
    if (has_gaussian_next) {
        has_gaussian_next = false;
        return gaussian_next;
    }
    constexpr double two_pi = 6.283185307179586476925286766559;
    const double angle = uniform() * two_pi;
    const double radius = std::sqrt(-2.0 * std::log(1.0 - uniform()));
    const double first = std::cos(angle) * radius;
    gaussian_next = std::sin(angle) * radius;
    has_gaussian_next = true;
    return first;
}
uint32_t Random::below(uint32_t limit) {
    if (!limit) throw std::runtime_error("Empty random selection");
    unsigned bits = 0;
    for (uint32_t value = limit; value; value >>= 1) ++bits;
    uint32_t result;
    do { result = word() >> (32 - bits); } while (result >= limit);
    return result;
}
uint64_t Random::state_signature() const {
    uint64_t hash = 14695981039346656037ULL;
    auto mix = [&](uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            hash ^= uint8_t(value >> shift);
            hash *= 1099511628211ULL;
        }
    };
    for (uint32_t value : state) mix(value);
    mix(index);
    return hash;
}
void Random::save(World& world) const {
    for (size_t i = 0; i < state.size(); ++i)
        world.source.set_integer(world.source.child(serialized_state, i), state[i]);
    world.source.set_integer(world.source.child(serialized_state, 624), index);
    if (has_gaussian_next) {
        if (world.source.is_null(serialized_gaussian))
            serialized_gaussian = world.source.add_number(gaussian_next);
        else
            world.source.set_number(serialized_gaussian, gaussian_next);
    } else if (!world.source.is_null(serialized_gaussian)) {
        serialized_gaussian = world.source.add_null();
    }
    world.source.edges[world.source.nodes[serialized_rng_tuple].start + 2] = serialized_gaussian;
}
RandomCache::RandomCache(World& world, Random& generator) : random(generator) {
    object = world.object_of_type("random_cache.RandomCache");
    auto capacity = world.source.integer(world.field(object, "_capacity"));
    if (!capacity || capacity > 1000000) throw std::runtime_error("Invalid random cache capacity");
    auto index = world.source.integer(world.field(object, "_idx"));
    if (index > capacity) throw std::runtime_error("Invalid random cache cursor");
    cursor = index;
    serialized_buffer = world.source.field(world.resolve(world.field(object, "_buf")), "items");
    if (world.source.nodes[serialized_buffer].count != capacity) throw std::runtime_error("Random cache size mismatch");
    buffer.reserve(capacity);
    for (size_t i = 0; i < capacity; ++i) {
        auto value = world.source.numeric(world.source.child(serialized_buffer, i));
        if (value < 0 || value >= 1) throw std::runtime_error("Invalid cached random value");
        buffer.push_back(value);
    }
}
void RandomCache::reset() {
    if (cursor >= buffer.size()) {
        for (double& value : buffer) value = random.uniform();
        cursor = 0;
        refilled = true;
    }
}
double RandomCache::uniform() {
    reset();
    return buffer[cursor++];
}
void RandomCache::save(World& world) const {
    world.source.set_integer(world.field(object, "_idx"), cursor);
    if (refilled) {
        for (size_t i = 0; i < buffer.size(); ++i)
            world.source.set_number(world.source.child(serialized_buffer, i), buffer[i]);
    }
}

}

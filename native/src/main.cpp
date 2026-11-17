#include "world.hpp"
#include "phase_runner.hpp"
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        if (argc < 4) throw std::runtime_error("Usage: coc-native roundtrip|opening|rng|meals|nonfood|civilian-consumption|bank-interest INPUT OUTPUT [ITERATIONS]");
        std::string mode = argv[1];
        uint32_t iterations = 0;
        if (mode == "roundtrip") {
            if (argc != 4) throw std::runtime_error("Roundtrip takes exactly two paths");
        } else {
            if (argc != 5) throw std::runtime_error("Phase requires an iteration count");
            std::string count = argv[4];
            auto parsed = std::from_chars(count.data(), count.data() + count.size(), iterations);
            if (parsed.ec != std::errc() || parsed.ptr != count.data() + count.size()
                    || !iterations || iterations == UINT32_MAX)
                throw std::runtime_error("Invalid iteration count");
        }
        if (std::string(argv[2]) == argv[3])
            throw std::runtime_error("Input and output paths must differ");
        auto start = std::chrono::steady_clock::now();
        std::ifstream input(argv[2], std::ios::binary);
        if (!input) throw std::runtime_error("Cannot open input");
        coc::World world(coc::Snapshot::load(input));
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        coc::PhaseResult phase;
        if (mode != "roundtrip") phase = coc::run_phase(world, mode, iterations, std::string(argv[3]) + ".records.jsonl");
        std::ofstream output(argv[3], std::ios::binary);
        if (!output) throw std::runtime_error("Cannot open output");
        world.source.save(output);
        output.close();
        if (!output) throw std::runtime_error("Cannot close output");
        std::ofstream index(std::string(argv[3]) + ".index.json");
        if (!index) throw std::runtime_error("Cannot open column index output");
        index << std::setprecision(17) << "{\"regions\":[";
        for (size_t region = 0; region < world.regions.objects.size(); ++region) {
            if (region) index << ',';
            auto bank = world.regions.banks[region];
            index << "{\"object\":" << world.source.integer(world.source.field(world.regions.objects[region], "id"))
                  << ",\"bank_object\":";
            if (bank == coc::missing) index << "null";
            else index << world.source.integer(world.source.field(world.bank_objects[bank], "id"));
            index << '}';
        }
        index << "],\"actors\":[";
        for (size_t actor = 0; actor < world.actors.ids.size(); ++actor) {
            if (actor) index << ',';
            index << "{\"id\":" << world.actors.ids[actor]
                  << ",\"region\":" << world.actors.regions[actor]
                  << ",\"cash\":" << world.actors.cash[actor]
                  << ",\"alive\":" << (world.actors.alive[actor] ? "true" : "false")
                  << ",\"employer\":";
            if (world.actors.employers[actor] == coc::missing) index << "null";
            else index << world.actors.ids[world.actors.employers[actor]];
            index << ",\"inventory\":[";
            auto begin = world.actors.inventory_offsets[actor];
            auto end = world.actors.inventory_offsets[actor + 1];
            for (auto cell = begin; cell < end; ++cell) {
                if (cell != begin) index << ',';
                index << world.actors.inventory[cell];
            }
            index << "]}";
        }
        index << "]}\n";
        index.close();
        if (!index) throw std::runtime_error("Column index write failed");
        std::cout << "{\"regions\":" << world.regions.objects.size()
                  << ",\"actors\":" << world.actors.ids.size()
                  << ",\"banks\":" << world.bank_objects.size()
                  << ",\"shared_bank_regions\":" << world.shared_bank_regions
                  << ",\"load_seconds\":" << seconds
                  << ",\"phase_seconds\":" << phase.seconds
                  << ",\"phase_iterations\":" << phase.iterations
                  << ",\"phase_records\":" << phase.records
                  << ",\"random_words\":" << phase.random_words << "}\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

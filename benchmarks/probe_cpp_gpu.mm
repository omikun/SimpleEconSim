// Isolated integer eligibility/quantity probe; never used to settle game state.
// clang++ -O3 -std=c++17 -fno-fast-math -fobjc-arc -framework Metal
//   -framework Foundation benchmarks/probe_cpp_gpu.mm -o tmp/cpp-gpu-probe
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>

using Clock = std::chrono::steady_clock;
static double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

int main() { @autoreleasepool {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) { std::cerr << "No Metal compute device available\n"; return 2; }
    NSString *source = @R"(
        #include <metal_stdlib>
        using namespace metal;
        kernel void quantities(device const long* need [[buffer(0)]],
                               device const long* stock [[buffer(1)]],
                               device const long* budget [[buffer(2)]],
                               device const long* price [[buffer(3)]],
                               device const uint* flags [[buffer(4)]],
                               device long* output [[buffer(5)]],
                               uint i [[thread_position_in_grid]]) {
            long active = ((flags[i] & 3u) == 1u) && price[i] > 0;
            long missing = max(0L, need[i] - stock[i]);
            output[i] = active * min(missing, max(0L, budget[i]) / max(1L, price[i]));
        }
    )";
    NSError *error = nil;
    MTLCompileOptions *options = [MTLCompileOptions new];
    options.fastMathEnabled = NO;
    id<MTLLibrary> library = [device newLibraryWithSource:source options:options error:&error];
    id<MTLComputePipelineState> pipeline = library ? [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"quantities"] error:&error] : nil;
    if (!pipeline) { std::cerr << error.localizedDescription.UTF8String << '\n'; return 3; }
    id<MTLCommandQueue> queue = [device newCommandQueue];
    std::cout << "{\"device\":\"" << device.name.UTF8String << "\",\"batches\":[";
    bool first = true;
    for (size_t count : {size_t(2048), size_t(16384), size_t(262144), size_t(1048576)}) {
        id<MTLBuffer> buffers[6];
        for (int c = 0; c < 6; ++c)
            buffers[c] = [device newBufferWithLength:count * (c == 4 ? sizeof(uint32_t) : sizeof(int64_t)) options:MTLResourceStorageModeShared];
        auto *need = static_cast<int64_t *>(buffers[0].contents);
        auto *stock = static_cast<int64_t *>(buffers[1].contents);
        auto *budget = static_cast<int64_t *>(buffers[2].contents);
        auto *price = static_cast<int64_t *>(buffers[3].contents);
        auto *flags = static_cast<uint32_t *>(buffers[4].contents);
        auto *output = static_cast<int64_t *>(buffers[5].contents);
        for (size_t i = 0; i < count; ++i) {
            need[i] = (i * 67) % 10000; stock[i] = (i * 79) % 10000;
            budget[i] = (i * 83) % 20000; price[i] = i % 13;
            flags[i] = static_cast<uint32_t>((i * 97) % 16);
        }
        auto dispatch = [&] {
            id<MTLCommandBuffer> command = [queue commandBuffer];
            id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
            [encoder setComputePipelineState:pipeline];
            for (int c = 0; c < 6; ++c) [encoder setBuffer:buffers[c] offset:0 atIndex:c];
            NSUInteger width = std::min(NSUInteger(count), pipeline.maxTotalThreadsPerThreadgroup);
            [encoder dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(width, 1, 1)];
            [encoder endEncoding]; [command commit]; [command waitUntilCompleted];
            return command.status == MTLCommandBufferStatusCompleted;
        };
        if (!dispatch()) return 4;
        for (size_t i = 0; i < count; ++i) {
            int64_t expected = 0;
            if ((flags[i] & 3u) == 1u && price[i] > 0)
                expected = std::min(std::max(int64_t(0), need[i] - stock[i]), std::max(int64_t(0), budget[i]) / price[i]);
            if (output[i] != expected) return 5;
        }
        const int repeats = 40;
        auto start = Clock::now();
        for (int run = 0; run < repeats; ++run) {
            for (size_t i = 0; i < count; ++i) {
                if ((flags[i] & 3u) == 1u && price[i] > 0)
                    output[i] = std::min(std::max(int64_t(0), need[i] - stock[i]), std::max(int64_t(0), budget[i]) / price[i]);
                else output[i] = 0;
            }
            asm volatile("" ::: "memory");
        }
        double branch = seconds(start) / repeats;
        start = Clock::now();
        for (int run = 0; run < repeats; ++run) {
            for (size_t i = 0; i < count; ++i) {
                int64_t active = ((flags[i] & 3u) == 1u) && price[i] > 0;
                output[i] = active * std::min(std::max(int64_t(0), need[i] - stock[i]), std::max(int64_t(0), budget[i]) / std::max(int64_t(1), price[i]));
            }
            asm volatile("" ::: "memory");
        }
        double predicated = seconds(start) / repeats;
        start = Clock::now();
        for (int run = 0; run < repeats; ++run) if (!dispatch()) return 6;
        double gpu = seconds(start) / repeats;
        if (!first) std::cout << ',';
        first = false;
        std::cout << "{\"rows\":" << count << ",\"cpu_branch_seconds\":" << branch
                  << ",\"cpu_predicated_seconds\":" << predicated << ",\"gpu_seconds\":" << gpu << '}';
    }
    std::cout << "],\"note\":\"Integer probe only. GPU time includes dispatch/wait; buffers preallocated/shared. No game data packing or Python handoff.\"}\n";
    return 0;
} }

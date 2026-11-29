// Multi-threaded stress tests, meant to run under ThreadSanitizer:
//
//   cmake -S . -B build-tsan -DVSIM_SANITIZER=thread && cmake --build build-tsan
//   VSIM_STRESS_SECONDS=600 ./build-tsan/stress_tests     # the 10-minute run
//
// TSan watches every memory access; any two threads touching the same data
// without synchronisation is reported as a data race and fails the run.
#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "can_bus.h"
#include "ring_buffer.h"
#include "simulation.h"

using namespace vsim;
using namespace std::chrono_literals;

namespace {

std::chrono::milliseconds stressDuration() {
    const char* env = std::getenv("VSIM_STRESS_SECONDS");
    const double seconds = env != nullptr ? std::atof(env) : 5.0;
    return std::chrono::milliseconds(static_cast<long long>((seconds > 0 ? seconds : 5.0) * 1000));
}

}  // namespace

TEST(StressTest, RingBufferManyProducersManyConsumers) {
    // 4 producers, 2 consumers, a 16-slot buffer: constant contention and
    // constant overflow. Afterwards every item must be accounted for, and
    // each consumer must see each producer's items in increasing order.
    constexpr int kProducers = 4;
    constexpr int kConsumers = 2;
    struct Item {
        int producer;
        std::uint64_t sequence;
    };
    RingBuffer<Item> buffer(16);
    std::atomic<bool> producing{true};
    std::array<std::uint64_t, kProducers> produced{};
    std::array<std::uint64_t, kConsumers> consumed{};
    std::array<bool, kConsumers> inOrder{};

    std::vector<std::thread> consumers;
    for (int c = 0; c < kConsumers; ++c) {
        consumers.emplace_back([&, c] {
            std::array<std::int64_t, kProducers> last;
            last.fill(-1);
            bool ordered = true;
            std::uint64_t count = 0;
            for (;;) {
                const auto item = buffer.pop(5ms);
                if (!item) {
                    if (buffer.closed()) break;
                    continue;
                }
                ordered = ordered && static_cast<std::int64_t>(item->sequence) > last[item->producer];
                last[item->producer] = static_cast<std::int64_t>(item->sequence);
                ++count;
            }
            consumed[c] = count;
            inOrder[c] = ordered;
        });
    }
    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&, p] {
            std::uint64_t sequence = 0;
            while (producing) {
                buffer.push(Item{p, sequence++});
            }
            produced[p] = sequence;
        });
    }

    std::this_thread::sleep_for(stressDuration() / 2);
    producing = false;
    for (auto& t : producers) t.join();
    buffer.close();
    for (auto& t : consumers) t.join();

    std::uint64_t totalProduced = 0;
    for (auto n : produced) totalProduced += n;
    std::uint64_t totalConsumed = 0;
    for (auto n : consumed) totalConsumed += n;
    EXPECT_GT(totalProduced, 0u);
    EXPECT_EQ(totalConsumed + buffer.dropped(), totalProduced);
    for (bool ordered : inOrder) EXPECT_TRUE(ordered);
    std::printf("ring buffer: produced %llu, consumed %llu, dropped %llu\n",
                static_cast<unsigned long long>(totalProduced), static_cast<unsigned long long>(totalConsumed),
                static_cast<unsigned long long>(buffer.dropped()));
}

TEST(StressTest, FullPipelineUnderOverload) {
    // The real pipeline with unthrottled sensors and a tiny buffer, plus a
    // telemetry handler running every 5 ms - every thread busy at once.
    RingBufferBus bus(8);
    SimulationConfig config;
    config.unthrottled = true;
    config.processor.telemetryPeriod = 5ms;
    Simulation sim(bus, config);
    std::atomic<std::uint64_t> snapshots{0};
    sim.processor().setTelemetryHandler([&](const TelemetrySnapshot&) { ++snapshots; });

    sim.start();
    const auto deadline = std::chrono::steady_clock::now() + stressDuration() / 2;
    std::uint64_t lastSent = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(50ms);
        const std::uint64_t sent = sim.framesSent();  // read while the sensors write
        EXPECT_GE(sent, lastSent);
        lastSent = sent;
    }
    sim.stop();

    const SimulationReport r = sim.report();
    EXPECT_EQ(r.processor.received + r.busDropped, r.framesSent);  // every frame accounted for
    EXPECT_EQ(r.processor.badChecksum, 0u);                        // no torn / corrupted frames
    EXPECT_EQ(r.processor.wrongLength, 0u);
    EXPECT_EQ(r.processor.unknownId, 0u);
    EXPECT_GT(snapshots.load(), 0u);
    std::printf("pipeline: %.1f s, sent %llu, processed %llu, dropped %llu, %.0f frames/s\n", r.seconds,
                static_cast<unsigned long long>(r.framesSent), static_cast<unsigned long long>(r.processor.received),
                static_cast<unsigned long long>(r.busDropped), r.throughput());
}

TEST(StressTest, RepeatedStartStop) {
    // Shutdown races hide in the first and last milliseconds of a run.
    for (int i = 0; i < 50; ++i) {
        RingBufferBus bus(4);
        SimulationConfig config;
        config.unthrottled = i % 2 == 0;
        config.rateScale = 100;
        Simulation sim(bus, config);
        sim.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 5));
        sim.stop();
        const SimulationReport r = sim.report();
        ASSERT_EQ(r.processor.received + r.busDropped, r.framesSent) << "iteration " << i;
    }
}

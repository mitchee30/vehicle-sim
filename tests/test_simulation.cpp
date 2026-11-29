// End-to-end tests: real threads, real bus, the whole pipeline.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include "can_bus.h"
#include "simulation.h"

using namespace vsim;
using namespace std::chrono_literals;

TEST(SimulationTest, EveryFrameArrivesIntactAtModerateLoad) {
    RingBufferBus bus(1024);
    SimulationConfig config;
    config.rateScale = 50;  // 500 + 500 + 50 frames/s
    Simulation sim(bus, config);
    sim.start();
    std::this_thread::sleep_for(1s);
    sim.stop();

    const SimulationReport r = sim.report();
    EXPECT_GT(r.framesSent, 300u);  // ~1050 expected; slow CI machines send fewer
    EXPECT_EQ(r.processor.received, r.framesSent);  // nothing lost...
    EXPECT_EQ(r.processor.decoded, r.framesSent);   // ...nothing corrupted
    EXPECT_EQ(r.processor.lostFrames, 0u);
    EXPECT_EQ(r.busDropped, 0u);
    EXPECT_EQ(r.latency.count(), r.processor.decoded);
    EXPECT_GT(r.throughput(), 0.0);
    for (const SensorReport& sensor : r.sensors) {
        EXPECT_GT(sensor.sent, 0u) << signalName(sensor.type);
        EXPECT_EQ(sensor.sendFailures, 0u);
    }
}

TEST(SimulationTest, SustainedViolationRaisesEveryAlert) {
    RingBufferBus bus(1024);
    SimulationConfig config;
    config.rateScale = 20;
    config.noise = false;
    config.source = [](SignalType type, double) {
        switch (type) {
            case SignalType::VehicleSpeed: return 230.0;
            case SignalType::EngineRpm:    return 7000.0;
            case SignalType::BatteryTemp:  return 70.0;
        }
        return 0.0;
    };
    Simulation sim(bus, config);
    std::mutex mutex;  // the handler runs on the processor thread, the checks on this one
    std::vector<AlertEvent> alerts;
    sim.processor().setAlertHandler([&](const AlertEvent& e) {
        std::lock_guard<std::mutex> lock(mutex);
        alerts.push_back(e);
    });
    sim.start();
    std::this_thread::sleep_for(500ms);
    sim.stop();

    ASSERT_EQ(alerts.size(), 3u);  // one per signal, raised once (no chattering)
    bool raised[kSignalTypeCount] = {};
    for (const AlertEvent& e : alerts) {
        EXPECT_EQ(e.transition, AlertTransition::Raised);
        raised[indexOf(e.type)] = true;
    }
    EXPECT_TRUE(raised[0] && raised[1] && raised[2]);
}

TEST(SimulationTest, OverloadDropsOldestButAccountsForEveryFrame) {
    // Unthrottled sensors, 8-slot buffer: the processor cannot keep up, so
    // frames are dropped - but each one is either processed or counted.
    RingBufferBus bus(8);
    SimulationConfig config;
    config.unthrottled = true;
    Simulation sim(bus, config);
    sim.start();
    std::this_thread::sleep_for(300ms);
    sim.stop();

    const SimulationReport r = sim.report();
    EXPECT_GT(r.busDropped, 0u);
    EXPECT_EQ(r.processor.received + r.busDropped, r.framesSent);
    EXPECT_EQ(r.processor.badChecksum, 0u);
    EXPECT_GT(r.processor.lostFrames, 0u);  // the receiver noticed the gaps by itself
    EXPECT_LE(bus.highWater(), 8u);
}

TEST(SimulationTest, TelemetryFlowsWhileRunning) {
    RingBufferBus bus(256);
    SimulationConfig config;
    config.rateScale = 10;
    config.processor.telemetryPeriod = 20ms;
    Simulation sim(bus, config);
    std::atomic<int> snapshots{0};
    std::atomic<bool> sawSpeed{false};
    sim.processor().setTelemetryHandler([&](const TelemetrySnapshot& s) {
        ++snapshots;
        if (s.signals[indexOf(SignalType::VehicleSpeed)].seen) sawSpeed = true;
    });
    sim.start();
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while ((snapshots.load() < 5 || !sawSpeed.load()) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    sim.stop();
    EXPECT_GE(snapshots.load(), 5);
    EXPECT_TRUE(sawSpeed.load());
}

TEST(SimulationTest, StopIsQuickEvenWithSlowSensors) {
    RingBufferBus bus(64);
    Simulation sim(bus, SimulationConfig{});  // battery sensor sleeps 1 s between samples
    sim.start();
    std::this_thread::sleep_for(50ms);
    const auto start = std::chrono::steady_clock::now();
    sim.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 500ms);
    EXPECT_FALSE(sim.running());
}

TEST(SimulationTest, StopIsIdempotentAndDestructorStops) {
    RingBufferBus bus(64);
    {
        Simulation sim(bus, SimulationConfig{});
        sim.start();
        sim.start();  // second start is ignored
        sim.stop();
        sim.stop();  // second stop is harmless
    }
    RingBufferBus other(64);
    {
        Simulation sim(other, SimulationConfig{});
        sim.start();
    }  // destructor joins the threads: no std::terminate
    SUCCEED();
}

TEST(SimulationTest, RejectsInvalidRateScale) {
    RingBufferBus bus(8);
    SimulationConfig config;
    config.rateScale = 0;
    EXPECT_THROW(Simulation(bus, config), std::invalid_argument);
}

TEST(SimulationTest, ReportFormatting) {
    SimulationReport r;
    r.seconds = 2.0;
    r.framesSent = 100;
    r.processor.received = 100;
    r.processor.decoded = 100;
    r.latency.record(50);
    const std::string text = formatReport(r, "ring-buffer");
    EXPECT_NE(text.find("Throughput: 50 frames/s"), std::string::npos);
    EXPECT_NE(text.find("RESULT bus=ring-buffer seconds=2.00 sent=100 decoded=100"), std::string::npos);
    EXPECT_NE(text.find("p99_us=50"), std::string::npos);
}

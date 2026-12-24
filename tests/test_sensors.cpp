#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

#include "alert.h"
#include "can_bus.h"
#include "sensors.h"

using namespace vsim;
using namespace std::chrono_literals;

TEST(DrivingScenarioTest, KeyPointsOfTheDrive) {
    EXPECT_DOUBLE_EQ(DrivingScenario::speedKmh(0), 0.0);
    EXPECT_DOUBLE_EQ(DrivingScenario::speedKmh(10), 100.0);
    EXPECT_DOUBLE_EQ(DrivingScenario::speedKmh(33), 215.0);
    EXPECT_DOUBLE_EQ(DrivingScenario::speedKmh(50), 60.0);
    EXPECT_NEAR(DrivingScenario::speedKmh(59.999), 0.0, 0.01);
    EXPECT_DOUBLE_EQ(DrivingScenario::engineRpm(0), 800.0);  // idle when stopped
    EXPECT_DOUBLE_EQ(DrivingScenario::batteryTempC(0), 35.0);
    EXPECT_DOUBLE_EQ(DrivingScenario::batteryTempC(36), 63.0);
}

TEST(DrivingScenarioTest, RepeatsEverySixtySeconds) {
    for (double t : {0.0, 7.3, 25.0, 33.3, 47.9}) {
        for (SignalType type : kAllSignalTypes) {
            EXPECT_NEAR(DrivingScenario::value(type, t), DrivingScenario::value(type, t + 60), 1e-9);
            EXPECT_NEAR(DrivingScenario::value(type, t), DrivingScenario::value(type, t + 600), 1e-9);
        }
    }
}

TEST(DrivingScenarioTest, TriggersAndClearsEveryAlert) {
    for (SignalType type : kAllSignalTypes) {
        double highest = -1e9;
        double lowest = 1e9;
        for (double t = 0; t < 60; t += 0.01) {
            highest = std::max(highest, DrivingScenario::value(type, t));
            lowest = std::min(lowest, DrivingScenario::value(type, t));
        }
        const AlertRule& rule = alertRuleFor(type);
        EXPECT_GT(highest, rule.raiseAbove + 1.0) << signalName(type);
        EXPECT_LT(lowest, rule.clearBelow) << signalName(type);
    }
}

TEST(DrivingScenarioTest, ValuesStayPhysical) {
    for (double t = 0; t < 60; t += 0.05) {
        EXPECT_GE(DrivingScenario::speedKmh(t), 0.0);
        EXPECT_GE(DrivingScenario::engineRpm(t), 800.0);
        EXPECT_LT(DrivingScenario::engineRpm(t), 8000.0);
    }
}

TEST(SensorTest, SendsFramesAtTheConfiguredRate) {
    RingBufferBus bus(1024);
    StopSignal stop;
    SensorStats stats;
    SensorConfig config{SignalType::VehicleSpeed, 200.0, 0.0};  // 200 Hz, no noise
    ValueSource constant = [](SignalType, double) { return 123.0; };

    const auto started = std::chrono::steady_clock::now();
    std::thread sensor(runSensor, std::cref(config), std::cref(constant), std::ref(bus), std::ref(stop),
                       std::ref(stats), SensorOptions{});
    std::this_thread::sleep_for(500ms);
    const auto ranFor = std::chrono::steady_clock::now() - started;
    stop.requestStop();
    sensor.join();

    // 200 Hz is one period every 5 ms, so 0.5 s is about 100 periods. A busy
    // machine may wake the sensor late and skip samples, but every period is
    // either sent or counted as missed, because the schedule is on absolute
    // deadlines. sleep_for can also oversleep on a busy CI runner, so the upper
    // bound uses the time that actually passed instead of the 500 ms asked for.
    const auto ranForMs = std::chrono::duration_cast<std::chrono::milliseconds>(ranFor).count();
    const std::uint64_t periods = stats.sent.load() + stats.missedDeadlines.load();
    EXPECT_GE(periods, 80u);
    EXPECT_LE(periods, static_cast<std::uint64_t>(ranForMs) / 5 + 3) << "ran for " << ranForMs << " ms";
    EXPECT_GE(stats.sent.load(), 20u);
    EXPECT_EQ(stats.sendFailures.load(), 0u);

    // Frames are valid, carry the value, and the counter increases by one each time.
    std::uint8_t expected = 0;
    while (const auto frame = bus.receive(0ms)) {
        const DecodeResult result = decodeFrame(*frame);
        ASSERT_EQ(result.error, DecodeError::None);
        EXPECT_NEAR(result.frame->signal.value, 123.0, 0.01);
        EXPECT_EQ(result.frame->counter, expected);
        ++expected;
    }
}

TEST(SensorTest, SlowSensorStopsImmediately) {
    // A 0.2 Hz sensor sleeps 5 s between samples; stop must not wait that long.
    RingBufferBus bus(16);
    StopSignal stop;
    SensorStats stats;
    SensorConfig config{SignalType::BatteryTemp, 0.2, 0.0};
    ValueSource source = &DrivingScenario::value;

    std::thread sensor(runSensor, std::cref(config), std::cref(source), std::ref(bus), std::ref(stop),
                       std::ref(stats), SensorOptions{});
    std::this_thread::sleep_for(50ms);
    const auto start = std::chrono::steady_clock::now();
    stop.requestStop();
    sensor.join();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 500ms);
    EXPECT_EQ(stats.sent.load(), 1u);  // sampled once at start
}

TEST(SensorTest, NoiseIsReproducibleWithTheSameSeed) {
    auto sample = [](std::uint32_t seed) {
        RingBufferBus bus(4096);  // large enough that nothing is dropped
        StopSignal stop;
        SensorStats stats;
        SensorConfig config{SignalType::EngineRpm, 1000.0, 50.0};
        ValueSource constant = [](SignalType, double) { return 3000.0; };
        SensorOptions options;
        options.seed = seed;
        std::thread sensor([&] { runSensor(config, constant, bus, stop, stats, options); });
        while (stats.sent.load() < 20) std::this_thread::sleep_for(1ms);
        stop.requestStop();
        sensor.join();
        std::vector<double> values;
        while (const auto frame = bus.receive(0ms)) {
            values.push_back(decodeFrame(*frame).frame->signal.value);
            if (values.size() == 10) break;
        }
        return values;
    };
    const auto a = sample(7);
    const auto b = sample(7);
    const auto c = sample(8);
    ASSERT_EQ(a.size(), 10u);
    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);
    // Noise really is there: not all values identical.
    EXPECT_NE(*std::min_element(a.begin(), a.end()), *std::max_element(a.begin(), a.end()));
}

TEST(SensorTest, CountsSendFailuresWhenTheBusIsClosed) {
    RingBufferBus bus(16);
    bus.close();
    StopSignal stop;
    SensorStats stats;
    SensorConfig config{SignalType::VehicleSpeed, 1000.0, 0.0};
    ValueSource source = &DrivingScenario::value;
    std::thread sensor(runSensor, std::cref(config), std::cref(source), std::ref(bus), std::ref(stop),
                       std::ref(stats), SensorOptions{});
    std::this_thread::sleep_for(50ms);
    stop.requestStop();
    sensor.join();
    EXPECT_GT(stats.sent.load(), 0u);
    EXPECT_EQ(stats.sendFailures.load(), stats.sent.load());
}

TEST(StopSignalTest, WaitReturnsEarlyOnStop) {
    StopSignal stop;
    std::thread stopper([&] {
        std::this_thread::sleep_for(20ms);
        stop.requestStop();
    });
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(stop.waitUntil(start + 10s));
    stopper.join();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
    EXPECT_TRUE(stop.stopRequested());
}

TEST(StopSignalTest, WaitTimesOutWithoutStop) {
    StopSignal stop;
    EXPECT_FALSE(stop.waitUntil(std::chrono::steady_clock::now() + 10ms));
    EXPECT_FALSE(stop.stopRequested());
}

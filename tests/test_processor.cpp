#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

#include "can_bus.h"
#include "processor.h"

using namespace vsim;

namespace {

ProcessorConfig testConfig() {
    ProcessorConfig config;
    config.filterWindows = {1, 1, 1};  // no smoothing: easier to reason about
    config.startUs = 0;
    return config;
}

CanFrame frameFor(SignalType type, double value, std::uint8_t counter, std::int64_t sentUs = 0) {
    return encodeSignal({type, value, sentUs}, counter);
}

}  // namespace

TEST(ProcessorTest, ValidFrameUpdatesTheSignalState) {
    Processor processor(testConfig());
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 88.5, 0), 1000);

    EXPECT_EQ(processor.stats().received, 1u);
    EXPECT_EQ(processor.stats().decoded, 1u);
    const TelemetrySnapshot s = processor.snapshot(1000);
    const SignalState& speed = s.signals[indexOf(SignalType::VehicleSpeed)];
    EXPECT_TRUE(speed.seen);
    EXPECT_NEAR(speed.raw, 88.5, 0.005);
    EXPECT_NEAR(speed.filtered, 88.5, 0.005);
    EXPECT_FALSE(speed.alert);
    EXPECT_FALSE(speed.stale);
    EXPECT_FALSE(s.signals[indexOf(SignalType::EngineRpm)].seen);
    EXPECT_TRUE(s.signals[indexOf(SignalType::EngineRpm)].stale);  // never received
}

TEST(ProcessorTest, CorruptedFramesNeverReachTheAlertLogic) {
    Processor processor(testConfig());
    int alerts = 0;
    processor.setAlertHandler([&](const AlertEvent&) { ++alerts; });

    CanFrame bad = frameFor(SignalType::VehicleSpeed, 250.0, 0);  // would be an overspeed...
    bad.data[0] ^= 0xFF;                                          // ...but is corrupted
    processor.processFrame(bad, 0);

    CanFrame unknown = frameFor(SignalType::VehicleSpeed, 10.0, 0);
    unknown.id = 0x300;
    processor.processFrame(unknown, 0);

    CanFrame truncated = frameFor(SignalType::VehicleSpeed, 10.0, 0);
    truncated.dlc = 2;
    processor.processFrame(truncated, 0);

    EXPECT_EQ(alerts, 0);
    EXPECT_EQ(processor.stats().received, 3u);
    EXPECT_EQ(processor.stats().decoded, 0u);
    EXPECT_EQ(processor.stats().badChecksum, 1u);
    EXPECT_EQ(processor.stats().unknownId, 1u);
    EXPECT_EQ(processor.stats().wrongLength, 1u);
    EXPECT_FALSE(processor.snapshot(0).signals[indexOf(SignalType::VehicleSpeed)].seen);
}

TEST(ProcessorTest, CounterGapsCountLostFrames) {
    Processor processor(testConfig());
    processor.processFrame(frameFor(SignalType::EngineRpm, 1000, 10), 0);
    processor.processFrame(frameFor(SignalType::EngineRpm, 1000, 11), 0);  // in sequence
    EXPECT_EQ(processor.stats().lostFrames, 0u);
    processor.processFrame(frameFor(SignalType::EngineRpm, 1000, 15), 0);  // 12, 13, 14 missing
    EXPECT_EQ(processor.stats().lostFrames, 3u);
}

TEST(ProcessorTest, CounterWrapAroundIsNotALoss) {
    Processor processor(testConfig());
    processor.processFrame(frameFor(SignalType::BatteryTemp, 30, 254), 0);
    processor.processFrame(frameFor(SignalType::BatteryTemp, 30, 255), 0);
    processor.processFrame(frameFor(SignalType::BatteryTemp, 30, 0), 0);  // 255 + 1 wraps to 0
    EXPECT_EQ(processor.stats().lostFrames, 0u);
    processor.processFrame(frameFor(SignalType::BatteryTemp, 30, 3), 0);  // 1, 2 missing
    EXPECT_EQ(processor.stats().lostFrames, 2u);
}

TEST(ProcessorTest, CountersAreTrackedPerSignal) {
    Processor processor(testConfig());
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 10, 0), 0);
    processor.processFrame(frameFor(SignalType::EngineRpm, 900, 100), 0);  // different sensor
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 10, 1), 0);
    processor.processFrame(frameFor(SignalType::EngineRpm, 900, 101), 0);
    EXPECT_EQ(processor.stats().lostFrames, 0u);
}

TEST(ProcessorTest, DuplicateFrameIsIgnored) {
    Processor processor(testConfig());
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 10, 5), 0);
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 99, 5), 0);
    EXPECT_EQ(processor.stats().duplicateFrames, 1u);
    EXPECT_EQ(processor.stats().lostFrames, 0u);
    EXPECT_NEAR(processor.snapshot(0).signals[0].raw, 10.0, 0.01);
}

TEST(ProcessorTest, LatencyIsMeasuredFromTheSensorTimestamp) {
    Processor processor(testConfig());
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 10, 0, 5'000), 5'250);
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 10, 1, 6'000), 6'100);
    EXPECT_EQ(processor.latency().count(), 2u);
    EXPECT_EQ(processor.latency().max(), 250u);
    EXPECT_EQ(processor.latency().min(), 100u);
}

TEST(ProcessorTest, LatencyIsCorrectAcrossTheTimestampWrap) {
    Processor processor(testConfig());
    const std::int64_t sent = (std::int64_t{1} << 32) - 50;  // 50 us before the 32-bit wrap
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 10, 0, sent), sent + 120);
    EXPECT_EQ(processor.latency().max(), 120u);
}

TEST(ProcessorTest, AlertUsesTheFilteredValue) {
    ProcessorConfig config = testConfig();
    config.filterWindows = {4, 4, 4};
    Processor processor(config);
    std::vector<AlertEvent> events;
    processor.setAlertHandler([&](const AlertEvent& e) { events.push_back(e); });

    // One noisy spike above 200 km/h among normal readings: the average
    // (190 + 190 + 190 + 230) / 4 = 200 is not above the limit.
    std::uint8_t counter = 0;
    for (double v : {190.0, 190.0, 190.0, 230.0}) {
        processor.processFrame(frameFor(SignalType::VehicleSpeed, v, counter++), 0);
    }
    EXPECT_TRUE(events.empty());

    // A sustained overspeed raises it.
    for (int i = 0; i < 4; ++i) processor.processFrame(frameFor(SignalType::VehicleSpeed, 215.0, counter++), 1'000'000);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].transition, AlertTransition::Raised);
    EXPECT_EQ(events[0].type, SignalType::VehicleSpeed);
    EXPECT_EQ(events[0].timestampUs, 1'000'000);
    EXPECT_TRUE(processor.snapshot(1'000'000).signals[0].alert);
    EXPECT_EQ(processor.stats().alertsRaised, 1u);

    for (int i = 0; i < 4; ++i) processor.processFrame(frameFor(SignalType::VehicleSpeed, 100.0, counter++), 2'000'000);
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[1].transition, AlertTransition::Cleared);
    EXPECT_EQ(processor.stats().alertsCleared, 1u);
    EXPECT_FALSE(processor.snapshot(2'000'000).signals[0].alert);
}

TEST(ProcessorTest, AlertTimesAreRelativeToStart) {
    ProcessorConfig config = testConfig();
    config.startUs = 10'000'000;
    Processor processor(config);
    std::vector<AlertEvent> events;
    processor.setAlertHandler([&](const AlertEvent& e) { events.push_back(e); });
    processor.processFrame(frameFor(SignalType::BatteryTemp, 70.0, 0), 12'500'000);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].timestampUs, 2'500'000);
    EXPECT_EQ(processor.snapshot(13'000'000).uptimeUs, 3'000'000);
}

TEST(ProcessorTest, SignalBecomesStaleWithoutFrames) {
    ProcessorConfig config = testConfig();
    config.staleAfterUs = {100'000, 100'000, 100'000};
    Processor processor(config);
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 50, 0), 1'000'000);
    EXPECT_FALSE(processor.snapshot(1'050'000).signals[0].stale);
    EXPECT_FALSE(processor.snapshot(1'100'000).signals[0].stale);
    EXPECT_TRUE(processor.snapshot(1'100'001).signals[0].stale);
}

TEST(ProcessorTest, SnapshotKeepsOnlyTheMostRecentAlerts) {
    Processor processor(testConfig());
    std::uint8_t counter = 0;
    for (int i = 0; i < 6; ++i) {  // 6 raise + 6 clear events
        processor.processFrame(frameFor(SignalType::BatteryTemp, 70.0, counter++), i * 10);
        processor.processFrame(frameFor(SignalType::BatteryTemp, 30.0, counter++), i * 10 + 5);
    }
    const TelemetrySnapshot s = processor.snapshot(100);
    ASSERT_EQ(s.recentAlerts.size(), kMaxRecentAlerts);
    EXPECT_EQ(s.recentAlerts.back().timestampUs, 55);  // newest last
    EXPECT_EQ(s.recentAlerts.back().transition, AlertTransition::Cleared);
}

TEST(ProcessorTest, SignalHandlerSeesEveryValidFrame) {
    ProcessorConfig config = testConfig();
    config.filterWindows = {2, 2, 2};
    Processor processor(config);
    std::vector<double> filtered;
    processor.setSignalHandler([&](const VehicleSignal&, double f, std::int64_t) { filtered.push_back(f); });
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 10, 0), 0);
    processor.processFrame(frameFor(SignalType::VehicleSpeed, 20, 1), 0);
    ASSERT_EQ(filtered.size(), 2u);
    EXPECT_NEAR(filtered[1], 15.0, 0.01);
}

TEST(ProcessorTest, RunDrainsTheBusAfterClose) {
    RingBufferBus bus(64);
    for (std::uint8_t i = 0; i < 20; ++i) bus.send(frameFor(SignalType::VehicleSpeed, 50, i));
    bus.close();  // closed before run() even starts: the 20 frames must still be processed

    Processor processor(testConfig());
    int snapshots = 0;
    processor.setTelemetryHandler([&](const TelemetrySnapshot&) { ++snapshots; });
    processor.run(bus);
    EXPECT_EQ(processor.stats().decoded, 20u);
    EXPECT_GE(snapshots, 1);  // final snapshot on exit
}

TEST(ProcessorTest, RunPublishesTelemetryPeriodically) {
    RingBufferBus bus(64);
    ProcessorConfig config = testConfig();
    config.telemetryPeriod = std::chrono::milliseconds(20);
    Processor processor(config);
    std::atomic<int> snapshots{0};  // written by the processor thread, read here
    processor.setTelemetryHandler([&](const TelemetrySnapshot&) { ++snapshots; });

    // No frames at all: the processor must keep reporting (e.g. "stale")
    // even when the bus is silent. Wait for 3 snapshots rather than
    // sleeping a fixed time - CI machines (macOS especially) oversleep.
    std::thread consumer([&] { processor.run(bus); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (snapshots.load() < 3 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    bus.close();
    consumer.join();
    EXPECT_GE(snapshots.load(), 3);
}

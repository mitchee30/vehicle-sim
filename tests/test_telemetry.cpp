#include <gtest/gtest.h>

#include "dashboard.h"
#include "telemetry.h"

using namespace vsim;

namespace {

TelemetrySnapshot sampleSnapshot() {
    TelemetrySnapshot s;
    s.uptimeUs = 29'100'000;
    s.signals[0] = {true, 201.34, 200.87, true, false};
    s.signals[1] = {true, 6400.25, 6390.5, false, false};
    s.signals[2] = {false, 0.0, 0.0, false, true};
    s.stats.received = 250;
    s.stats.decoded = 248;
    s.stats.badChecksum = 2;
    s.stats.lostFrames = 3;
    s.stats.alertsRaised = 1;
    s.busDropped = 4;
    s.latencyP50Us = 41;
    s.latencyP99Us = 97;
    s.latencyMaxUs = 310;
    s.recentAlerts.push_back({SignalType::VehicleSpeed, AlertTransition::Raised, 201.3, 29'000'000});
    return s;
}

}  // namespace

TEST(TelemetryTest, RoundTrip) {
    const TelemetrySnapshot original = sampleSnapshot();
    const auto parsed = parseTelemetry(encodeTelemetry(original));
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->uptimeUs, original.uptimeUs);
    for (std::size_t i = 0; i < kSignalTypeCount; ++i) {
        EXPECT_EQ(parsed->signals[i].seen, original.signals[i].seen);
        EXPECT_NEAR(parsed->signals[i].raw, original.signals[i].raw, 0.005);
        EXPECT_NEAR(parsed->signals[i].filtered, original.signals[i].filtered, 0.005);
        EXPECT_EQ(parsed->signals[i].alert, original.signals[i].alert);
        EXPECT_EQ(parsed->signals[i].stale, original.signals[i].stale);
    }
    EXPECT_EQ(parsed->stats.received, 250u);
    EXPECT_EQ(parsed->stats.decoded, 248u);
    EXPECT_EQ(parsed->stats.badChecksum, 2u);
    EXPECT_EQ(parsed->stats.lostFrames, 3u);
    EXPECT_EQ(parsed->stats.alertsRaised, 1u);
    EXPECT_EQ(parsed->busDropped, 4u);
    EXPECT_EQ(parsed->latencyP99Us, 97u);
    ASSERT_EQ(parsed->recentAlerts.size(), 1u);
    EXPECT_EQ(parsed->recentAlerts[0].type, SignalType::VehicleSpeed);
    EXPECT_EQ(parsed->recentAlerts[0].transition, AlertTransition::Raised);
    EXPECT_EQ(parsed->recentAlerts[0].timestampUs, 29'000'000);
}

TEST(TelemetryTest, IsHumanReadable) {
    const std::string text = encodeTelemetry(sampleSnapshot());
    EXPECT_EQ(text.rfind("VSIM1 uptime_us=29100000\n", 0), 0u);
    EXPECT_NE(text.find("SIG vehicle_speed seen=1 raw=201.34 filtered=200.87 alert=1 stale=0\n"), std::string::npos);
    EXPECT_NE(text.find("ALERT 29000000 vehicle_speed RAISED 201.30\n"), std::string::npos);
    EXPECT_LT(text.size(), 1400u);  // fits in one Ethernet frame: never fragmented
}

TEST(TelemetryTest, RejectsGarbage) {
    EXPECT_FALSE(parseTelemetry(""));
    EXPECT_FALSE(parseTelemetry("hello world"));
    EXPECT_FALSE(parseTelemetry("VSIM2 uptime_us=1\n"));  // unknown version
    EXPECT_FALSE(parseTelemetry("VSIM1 uptime_us=abc\n"));
    EXPECT_FALSE(parseTelemetry("VSIM1 uptime_us=1\n"));  // no STAT line

    std::string text = encodeTelemetry(sampleSnapshot());
    std::string badSignal = text;
    badSignal.replace(badSignal.find("alert=1"), 7, "alert=7");
    EXPECT_FALSE(parseTelemetry(badSignal));

    std::string badName = text;
    badName.replace(badName.find("SIG engine_rpm"), 14, "SIG fuel_level");
    EXPECT_FALSE(parseTelemetry(badName));
}

TEST(TelemetryTest, IgnoresUnknownRecordKinds) {
    std::string text = encodeTelemetry(sampleSnapshot());
    text += "GPS lat=43.47 lon=-80.54\n";  // a future version might add this
    EXPECT_TRUE(parseTelemetry(text));
}

TEST(DashboardTest, GaugeBar) {
    EXPECT_EQ(gaugeBar(0.0, 4), "[....]");
    EXPECT_EQ(gaugeBar(0.5, 4), "[##..]");
    EXPECT_EQ(gaugeBar(1.0, 4), "[####]");
    EXPECT_EQ(gaugeBar(7.0, 4), "[####]");   // clamped
    EXPECT_EQ(gaugeBar(-1.0, 4), "[....]");  // clamped
}

TEST(DashboardTest, ShowsValuesAlertsAndStats) {
    DashboardOptions options;
    options.color = false;
    const std::string screen = renderDashboard(sampleSnapshot(), options);
    EXPECT_NE(screen.find("VEHICLE SIM DASHBOARD"), std::string::npos);
    EXPECT_NE(screen.find("200.9 km/h"), std::string::npos);  // filtered value, 1 decimal
    EXPECT_NE(screen.find("ALERT: overspeed"), std::string::npos);
    EXPECT_EQ(screen.find("ALERT: engine over-rev"), std::string::npos);  // rpm alert not active
    EXPECT_NE(screen.find("(no data)"), std::string::npos);                // battery never seen
    EXPECT_NE(screen.find("lost 3"), std::string::npos);
    EXPECT_NE(screen.find("p99 0.10 ms"), std::string::npos);
    EXPECT_NE(screen.find("RAISED"), std::string::npos);
    EXPECT_EQ(screen.find('\x1b'), std::string::npos);  // no color codes when color is off
}

TEST(DashboardTest, ColorAndDisconnectedWarning) {
    DashboardOptions options;
    options.color = true;
    options.connected = false;
    const std::string screen = renderDashboard(sampleSnapshot(), options);
    EXPECT_NE(screen.find("\x1b[31m"), std::string::npos);  // red for the active alert
    EXPECT_NE(screen.find("no telemetry received"), std::string::npos);
}

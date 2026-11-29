#include <gtest/gtest.h>

#include "alert.h"

using namespace vsim;

// ---- Single-reading limit checks: strictly above the limit is a violation ----

TEST(BatteryOverheatTest, AboveLimitIsOverheat) { EXPECT_TRUE(isBatteryOverheat(65.0)); }
TEST(BatteryOverheatTest, BelowLimitIsNormal) { EXPECT_FALSE(isBatteryOverheat(40.0)); }
TEST(BatteryOverheatTest, ExactlyAtLimitIsNormal) { EXPECT_FALSE(isBatteryOverheat(60.0)); }
TEST(BatteryOverheatTest, JustAboveLimitIsOverheat) { EXPECT_TRUE(isBatteryOverheat(60.01)); }

TEST(OverspeedTest, AboveLimitIsOverspeed) { EXPECT_TRUE(isOverSpeeding(210.0)); }
TEST(OverspeedTest, BelowLimitIsNormal) { EXPECT_FALSE(isOverSpeeding(120.0)); }
TEST(OverspeedTest, ExactlyAtLimitIsNormal) { EXPECT_FALSE(isOverSpeeding(200.0)); }
TEST(OverspeedTest, JustAboveLimitIsOverspeed) { EXPECT_TRUE(isOverSpeeding(200.01)); }

TEST(OverRevTest, AboveLimitIsOverRev) { EXPECT_TRUE(isOverRevving(7000.0)); }
TEST(OverRevTest, BelowLimitIsNormal) { EXPECT_FALSE(isOverRevving(3000.0)); }
TEST(OverRevTest, ExactlyAtLimitIsNormal) { EXPECT_FALSE(isOverRevving(6500.0)); }
TEST(OverRevTest, JustAboveLimitIsOverRev) { EXPECT_TRUE(isOverRevving(6500.25)); }

TEST(ExceedsLimitTest, EachSignalUsesItsOwnLimit) {
    EXPECT_TRUE(exceedsLimit({SignalType::BatteryTemp, 70.0, 0}));
    EXPECT_FALSE(exceedsLimit({SignalType::VehicleSpeed, 70.0, 0}));  // 70 km/h is fine
    EXPECT_TRUE(exceedsLimit({SignalType::VehicleSpeed, 220.0, 0}));
    EXPECT_FALSE(exceedsLimit({SignalType::EngineRpm, 220.0, 0}));
    EXPECT_TRUE(exceedsLimit({SignalType::EngineRpm, 6600.0, 0}));
}

TEST(AlertRuleTest, ClearThresholdIsBelowRaiseThreshold) {
    for (SignalType type : kAllSignalTypes) {
        const AlertRule& rule = alertRuleFor(type);
        EXPECT_EQ(rule.type, type);
        EXPECT_LT(rule.clearBelow, rule.raiseAbove) << signalName(type);
    }
    EXPECT_DOUBLE_EQ(alertRuleFor(SignalType::VehicleSpeed).raiseAbove, kSpeedLimitKmh);
    EXPECT_DOUBLE_EQ(alertRuleFor(SignalType::EngineRpm).raiseAbove, kRpmLimit);
    EXPECT_DOUBLE_EQ(alertRuleFor(SignalType::BatteryTemp).raiseAbove, kBatteryOverheatC);
}

// ---- AlertMonitor: hysteresis ----

TEST(AlertMonitorTest, NoEventWhileNormal) {
    AlertMonitor monitor;
    EXPECT_FALSE(monitor.update(SignalType::BatteryTemp, 40.0, 0));
    EXPECT_FALSE(monitor.update(SignalType::BatteryTemp, 60.0, 1));  // exactly at the limit
    EXPECT_FALSE(monitor.isActive(SignalType::BatteryTemp));
}

TEST(AlertMonitorTest, RaisesOnceWhenLimitIsCrossed) {
    AlertMonitor monitor;
    const auto raised = monitor.update(SignalType::BatteryTemp, 61.0, 1000);
    ASSERT_TRUE(raised);
    EXPECT_EQ(raised->transition, AlertTransition::Raised);
    EXPECT_EQ(raised->type, SignalType::BatteryTemp);
    EXPECT_DOUBLE_EQ(raised->value, 61.0);
    EXPECT_EQ(raised->timestampUs, 1000);
    EXPECT_TRUE(monitor.isActive(SignalType::BatteryTemp));

    // Staying above the limit does not repeat the event.
    EXPECT_FALSE(monitor.update(SignalType::BatteryTemp, 65.0, 2000));
}

TEST(AlertMonitorTest, StaysActiveInsideTheHysteresisBand) {
    AlertMonitor monitor;
    ASSERT_TRUE(monitor.update(SignalType::BatteryTemp, 61.0, 0));
    // Battery clears below 58 C: 59 and exactly 58 are still in the band.
    EXPECT_FALSE(monitor.update(SignalType::BatteryTemp, 59.0, 1));
    EXPECT_FALSE(monitor.update(SignalType::BatteryTemp, 58.0, 2));
    EXPECT_TRUE(monitor.isActive(SignalType::BatteryTemp));

    const auto cleared = monitor.update(SignalType::BatteryTemp, 57.9, 3);
    ASSERT_TRUE(cleared);
    EXPECT_EQ(cleared->transition, AlertTransition::Cleared);
    EXPECT_FALSE(monitor.isActive(SignalType::BatteryTemp));
}

TEST(AlertMonitorTest, NoisyValueAtTheLimitDoesNotChatter) {
    // A value jumping around the limit: 59.8, 60.2, 59.9, 60.1, ...
    AlertMonitor monitor;
    int events = 0;
    for (int i = 0; i < 100; ++i) {
        const double value = 60.0 + (i % 2 == 0 ? -0.2 : 0.2);
        if (monitor.update(SignalType::BatteryTemp, value, i)) {
            ++events;
        }
    }
    EXPECT_EQ(events, 1);  // raised once, never cleared: it never got below 58
}

TEST(AlertMonitorTest, SignalsAreIndependent) {
    AlertMonitor monitor;
    ASSERT_TRUE(monitor.update(SignalType::VehicleSpeed, 210.0, 0));
    EXPECT_TRUE(monitor.isActive(SignalType::VehicleSpeed));
    EXPECT_FALSE(monitor.isActive(SignalType::EngineRpm));
    EXPECT_FALSE(monitor.isActive(SignalType::BatteryTemp));
    EXPECT_FALSE(monitor.update(SignalType::EngineRpm, 3000.0, 1));
    EXPECT_TRUE(monitor.isActive(SignalType::VehicleSpeed));
}

TEST(AlertMonitorTest, CanRaiseAgainAfterClearing) {
    AlertMonitor monitor;
    ASSERT_TRUE(monitor.update(SignalType::VehicleSpeed, 201.0, 0));
    ASSERT_TRUE(monitor.update(SignalType::VehicleSpeed, 150.0, 1));
    const auto again = monitor.update(SignalType::VehicleSpeed, 205.0, 2);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->transition, AlertTransition::Raised);
}

TEST(AlertMonitorTest, DescribeTransition) {
    EXPECT_STREQ(describe(AlertTransition::Raised), "RAISED");
    EXPECT_STREQ(describe(AlertTransition::Cleared), "CLEARED");
}

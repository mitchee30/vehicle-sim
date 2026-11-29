#include "alert.h"

namespace vsim {

bool isOverSpeeding(double speedKmh) { return speedKmh > kSpeedLimitKmh; }

bool isOverRevving(double rpm) { return rpm > kRpmLimit; }

bool isBatteryOverheat(double tempC) { return tempC > kBatteryOverheatC; }

bool exceedsLimit(const VehicleSignal& signal) {
    switch (signal.type) {
        case SignalType::VehicleSpeed: return isOverSpeeding(signal.value);
        case SignalType::EngineRpm:    return isOverRevving(signal.value);
        case SignalType::BatteryTemp:  return isBatteryOverheat(signal.value);
    }
    return false;
}

const AlertRule& alertRuleFor(SignalType type) {
    static const AlertRule kRules[kSignalTypeCount] = {
        {SignalType::VehicleSpeed, kSpeedLimitKmh, kSpeedLimitKmh - 5.0, "overspeed"},
        {SignalType::EngineRpm, kRpmLimit, kRpmLimit - 200.0, "engine over-rev"},
        {SignalType::BatteryTemp, kBatteryOverheatC, kBatteryOverheatC - 2.0, "battery overheat"},
    };
    return kRules[indexOf(type)];
}

const char* describe(AlertTransition transition) {
    return transition == AlertTransition::Raised ? "RAISED" : "CLEARED";
}

std::optional<AlertEvent> AlertMonitor::update(SignalType type, double value, std::int64_t timestampUs) {
    const AlertRule& rule = alertRuleFor(type);
    bool& active = active_[indexOf(type)];

    if (!active && value > rule.raiseAbove) {
        active = true;
        return AlertEvent{type, AlertTransition::Raised, value, timestampUs};
    }
    if (active && value < rule.clearBelow) {
        active = false;
        return AlertEvent{type, AlertTransition::Cleared, value, timestampUs};
    }
    return std::nullopt;  // no change (including: between clearBelow and raiseAbove)
}

}  // namespace vsim

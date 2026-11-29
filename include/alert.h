#pragma once
#include <array>
#include <cstdint>
#include <optional>

#include "vehicle_signal.h"

namespace vsim {

// Limits. A value strictly above the limit is a violation; exactly at the
// limit is still fine.
constexpr double kSpeedLimitKmh = 200.0;
constexpr double kRpmLimit = 6500.0;
constexpr double kBatteryOverheatC = 60.0;

bool isOverSpeeding(double speedKmh);
bool isOverRevving(double rpm);
bool isBatteryOverheat(double tempC);

// True if this single reading is above its signal's limit.
bool exceedsLimit(const VehicleSignal& signal);

// An alert rule with hysteresis: the alert turns ON when the value goes above
// `raiseAbove`, and turns OFF only when it falls below `clearBelow` - a
// slightly lower value.
//
// Without the gap, a value hovering right at the limit (noise!) would switch
// the alert on and off many times a second ("chattering"); with it, the value
// has to drop clearly back into the normal range before the alert clears.
// Thermostats and car warning lights work the same way.
struct AlertRule {
    SignalType type;
    double raiseAbove;
    double clearBelow;
    const char* description;
};

const AlertRule& alertRuleFor(SignalType type);

enum class AlertTransition { Raised, Cleared };

struct AlertEvent {
    SignalType type = SignalType::VehicleSpeed;
    AlertTransition transition = AlertTransition::Raised;
    double value = 0.0;
    std::int64_t timestampUs = 0;
};

const char* describe(AlertTransition transition);  // "RAISED" / "CLEARED"

// Remembers which alerts are currently on and reports only the changes.
class AlertMonitor {
public:
    // Feeds one (filtered) value. Returns an event only when the alert for
    // this signal switches on or off.
    std::optional<AlertEvent> update(SignalType type, double value, std::int64_t timestampUs);

    bool isActive(SignalType type) const { return active_[indexOf(type)]; }

private:
    std::array<bool, kSignalTypeCount> active_{};
};

}  // namespace vsim

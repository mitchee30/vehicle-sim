#include "vehicle_signal.h"

namespace vsim {

const char* signalName(SignalType type) {
    switch (type) {
        case SignalType::VehicleSpeed: return "vehicle_speed";
        case SignalType::EngineRpm:    return "engine_rpm";
        case SignalType::BatteryTemp:  return "battery_temp";
    }
    return "unknown";
}

const char* signalUnit(SignalType type) {
    switch (type) {
        case SignalType::VehicleSpeed: return "km/h";
        case SignalType::EngineRpm:    return "rpm";
        case SignalType::BatteryTemp:  return "C";
    }
    return "";
}

std::optional<SignalType> signalTypeFromName(const std::string& name) {
    for (SignalType type : kAllSignalTypes) {
        if (name == signalName(type)) {
            return type;
        }
    }
    return std::nullopt;
}

}  // namespace vsim

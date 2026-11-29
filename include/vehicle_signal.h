#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace vsim {

// The signals the simulated car produces.
enum class SignalType : std::uint8_t {
    VehicleSpeed = 0,  // km/h, 10 Hz
    EngineRpm = 1,     // rpm, 10 Hz
    BatteryTemp = 2,   // degrees Celsius, 1 Hz
};

constexpr std::size_t kSignalTypeCount = 3;
constexpr std::array<SignalType, kSignalTypeCount> kAllSignalTypes = {
    SignalType::VehicleSpeed, SignalType::EngineRpm, SignalType::BatteryTemp};

// Position of a signal type in per-signal arrays.
constexpr std::size_t indexOf(SignalType type) { return static_cast<std::size_t>(type); }

// One reading from one sensor, e.g. battery temperature = 65.0 at t = 1'200'000 us.
struct VehicleSignal {
    SignalType type = SignalType::VehicleSpeed;
    double value = 0.0;
    std::int64_t timestampUs = 0;  // when the sensor sampled it (steady clock, microseconds)
};

const char* signalName(SignalType type);  // "vehicle_speed", "engine_rpm", "battery_temp"
const char* signalUnit(SignalType type);  // "km/h", "rpm", "C"
std::optional<SignalType> signalTypeFromName(const std::string& name);

// Monotonic time in microseconds. steady_clock never jumps (unlike wall-clock
// time, which NTP can move), so differences between two readings are always
// meaningful - which is what latency measurements need.
inline std::int64_t nowMicros() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace vsim

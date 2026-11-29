#pragma once
#include <atomic>
#include <cstdint>
#include <functional>

#include "can_bus.h"
#include "stop_signal.h"
#include "vehicle_signal.h"

namespace vsim {

// The "true" physical value of a signal `seconds` after the start. Sensors
// add noise on top. Tests pass their own function (for example a constant).
using ValueSource = std::function<double(SignalType type, double seconds)>;

// A repeating 60-second drive that triggers every alert at least once:
//
//    0-10 s  accelerate 0 -> 100 km/h         36-46 s  brake 215 -> 60 km/h
//   10-20 s  cruise ~100 km/h                 46-52 s  cruise 60 km/h
//   20-30 s  accelerate 100 -> 215 km/h       52-60 s  brake to a stop
//   30-36 s  hold 215 km/h (overspeed, and the engine passes 6500 rpm)
//
// RPM follows from the speed and a 5-speed gearbox; the battery heats up
// under load (above 60 C around 30-40 s) and cools down afterwards.
class DrivingScenario {
public:
    static constexpr double kLoopSeconds = 60.0;

    static double speedKmh(double seconds);
    static double engineRpm(double seconds);
    static double batteryTempC(double seconds);
    static double value(SignalType type, double seconds);
};

struct SensorConfig {
    SignalType type = SignalType::VehicleSpeed;
    double rateHz = 10.0;
    double noiseStdDev = 0.0;  // Gaussian noise added to every reading
};

// Default sensor set: speed 10 Hz, rpm 10 Hz, battery temperature 1 Hz.
SensorConfig defaultSensorConfig(SignalType type);

// Counters a sensor thread updates while it runs (atomics: read by main at
// the same time).
struct SensorStats {
    std::atomic<std::uint64_t> sent{0};
    std::atomic<std::uint64_t> sendFailures{0};  // bus full / closed / write failed
    std::atomic<std::uint64_t> missedDeadlines{0};  // woke up more than one period late
};

struct SensorOptions {
    bool unthrottled = false;  // benchmark: send as fast as possible, no sleeping
    std::uint32_t seed = 1;    // noise generator seed (same seed -> same noise)
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

// Body of one sensor thread: sample, encode into a CAN frame, send, sleep
// until the next period - until `stop` is requested.
//
// Timing uses absolute deadlines (sleep_until(start + n * period)) instead
// of sleep_for(period): sleep_for would add each iteration's own run time,
// so a "10 Hz" sensor would slowly drift to 9.9 Hz. If the thread wakes up a
// whole period late (machine overloaded), it skips the missed samples
// rather than sending a burst to catch up, and counts the miss.
void runSensor(const SensorConfig& config, const ValueSource& source, CanBus& bus, StopSignal& stop,
               SensorStats& stats, const SensorOptions& options);

}  // namespace vsim

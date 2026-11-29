#include "sensors.h"

#include <cmath>
#include <random>

namespace vsim {

namespace {

// Straight line from (t0, v0) to (t1, v1), evaluated at t.
double ramp(double t, double t0, double t1, double v0, double v1) {
    return v0 + (v1 - v0) * (t - t0) / (t1 - t0);
}

double loopTime(double seconds) {
    const double t = std::fmod(seconds, DrivingScenario::kLoopSeconds);
    return t < 0 ? t + DrivingScenario::kLoopSeconds : t;
}

constexpr double kPi = 3.14159265358979323846;

}  // namespace

double DrivingScenario::speedKmh(double seconds) {
    const double t = loopTime(seconds);
    if (t < 10) return ramp(t, 0, 10, 0, 100);
    if (t < 20) return 100 + 3 * std::sin(2 * kPi * (t - 10) / 10);  // gentle speed wobble
    if (t < 30) return ramp(t, 20, 30, 100, 215);
    if (t < 36) return 215;
    if (t < 46) return ramp(t, 36, 46, 215, 60);
    if (t < 52) return 60;
    return ramp(t, 52, 60, 60, 0);
}

double DrivingScenario::engineRpm(double seconds) {
    // rpm = idle + speed * (rpm per km/h of the current gear)
    constexpr double kIdleRpm = 800;
    const double speed = speedKmh(seconds);
    double rpmPerKmh;
    if (speed < 20) rpmPerKmh = 110;       // 1st gear
    else if (speed < 45) rpmPerKmh = 65;   // 2nd
    else if (speed < 75) rpmPerKmh = 45;   // 3rd
    else if (speed < 110) rpmPerKmh = 34;  // 4th
    else rpmPerKmh = 27;                   // 5th: 215 km/h -> 6605 rpm, past the 6500 limit
    return kIdleRpm + speed * rpmPerKmh;
}

double DrivingScenario::batteryTempC(double seconds) {
    const double t = loopTime(seconds);
    if (t < 20) return ramp(t, 0, 20, 35, 42);
    if (t < 36) return ramp(t, 20, 36, 42, 63);  // hard acceleration heats the pack
    if (t < 52) return ramp(t, 36, 52, 63, 48);
    return ramp(t, 52, 60, 48, 35);
}

double DrivingScenario::value(SignalType type, double seconds) {
    switch (type) {
        case SignalType::VehicleSpeed: return speedKmh(seconds);
        case SignalType::EngineRpm:    return engineRpm(seconds);
        case SignalType::BatteryTemp:  return batteryTempC(seconds);
    }
    return 0.0;
}

SensorConfig defaultSensorConfig(SignalType type) {
    switch (type) {
        case SignalType::VehicleSpeed: return {type, 10.0, 0.8};
        case SignalType::EngineRpm:    return {type, 10.0, 40.0};
        case SignalType::BatteryTemp:  return {type, 1.0, 0.3};
    }
    return {type, 1.0, 0.0};
}

void runSensor(const SensorConfig& config, const ValueSource& source, CanBus& bus, StopSignal& stop,
               SensorStats& stats, const SensorOptions& options) {
    using namespace std::chrono;

    // Each sensor gets its own random generator (no sharing between threads,
    // so no lock needed), seeded differently per signal type.
    std::mt19937 rng(options.seed * 2654435761u + static_cast<std::uint32_t>(indexOf(config.type)) + 1u);
    std::normal_distribution<double> noise(0.0, config.noiseStdDev > 0 ? config.noiseStdDev : 1.0);

    const auto period = duration_cast<steady_clock::duration>(duration<double>(1.0 / config.rateHz));
    auto deadline = steady_clock::now();
    std::uint8_t counter = 0;  // wraps 255 -> 0 by itself (unsigned arithmetic)

    while (!stop.stopRequested()) {
        const double seconds = duration<double>(steady_clock::now() - options.start).count();
        double value = source(config.type, seconds);
        if (config.noiseStdDev > 0) {
            value += noise(rng);
        }

        const VehicleSignal signal{config.type, value, nowMicros()};
        if (!bus.send(encodeSignal(signal, counter))) {
            stats.sendFailures.fetch_add(1, std::memory_order_relaxed);
        }
        // The counter counts samples, not successful sends: a frame that is
        // lost anywhere shows up as a gap at the receiver.
        ++counter;
        stats.sent.fetch_add(1, std::memory_order_relaxed);

        if (options.unthrottled) {
            continue;
        }

        deadline += period;
        const auto now = steady_clock::now();
        if (now - deadline > period) {
            const auto behind = (now - deadline) / period;  // whole periods missed
            stats.missedDeadlines.fetch_add(static_cast<std::uint64_t>(behind), std::memory_order_relaxed);
            deadline += behind * period;  // skip them, stay on the original time grid
        }
        if (stop.waitUntil(deadline)) {
            break;
        }
    }
}

}  // namespace vsim

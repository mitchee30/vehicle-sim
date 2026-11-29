#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "can_bus.h"
#include "processor.h"
#include "sensors.h"
#include "stop_signal.h"

namespace vsim {

struct SimulationConfig {
    // Multiplies every sensor rate (1 = speed 10 Hz, rpm 10 Hz, battery 1 Hz).
    double rateScale = 1.0;
    // Benchmark: sensors send as fast as they can instead of at fixed rates.
    bool unthrottled = false;
    bool noise = true;
    std::uint32_t seed = 1;
    ValueSource source = &DrivingScenario::value;
    // Filter windows and telemetry period. The stale timeouts and the start
    // time are filled in by Simulation to match the sensor rates.
    ProcessorConfig processor;
};

struct SensorReport {
    SignalType type = SignalType::VehicleSpeed;
    double rateHz = 0.0;
    bool unthrottled = false;
    std::uint64_t sent = 0;
    std::uint64_t sendFailures = 0;
    std::uint64_t missedDeadlines = 0;
};

struct SimulationReport {
    double seconds = 0.0;
    std::array<SensorReport, kSignalTypeCount> sensors{};
    std::uint64_t framesSent = 0;
    std::uint64_t busDropped = 0;
    ProcessorStats processor;
    LatencyHistogram latency;

    // Valid frames fully processed per second.
    double throughput() const { return seconds > 0 ? static_cast<double>(processor.decoded) / seconds : 0.0; }
};

// Owns and wires the threads:
//
//   3 sensor threads --send()--> CanBus --receive()--> 1 processor thread
//
// Shutdown order matters and is handled by stop():
//   1. tell the sensors to stop and join them (no more send() calls),
//   2. close the bus (wakes the processor if it is waiting),
//   3. join the processor (it first drains frames still queued).
class Simulation {
public:
    Simulation(CanBus& bus, SimulationConfig config);
    ~Simulation();  // stops the threads if still running
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;

    // Attach handlers here before start(). They run on the processor thread.
    Processor& processor() { return processor_; }

    void start();
    void stop();
    bool running() const { return running_; }

    // Frames sent so far (safe to call while running).
    std::uint64_t framesSent() const;

    // Full statistics. Call after stop().
    SimulationReport report() const;

private:
    CanBus& bus_;
    SimulationConfig config_;
    Processor processor_;
    StopSignal stop_;
    std::array<SensorConfig, kSignalTypeCount> sensorConfigs_{};
    std::array<SensorStats, kSignalTypeCount> sensorStats_{};
    std::vector<std::thread> sensorThreads_;
    std::thread processorThread_;
    std::chrono::steady_clock::time_point startTime_{};
    std::chrono::steady_clock::time_point stopTime_{};
    bool running_ = false;
};

// Human-readable end-of-run summary, ending with one machine-readable line:
//   RESULT bus=ring-buffer seconds=5.00 sent=... decoded=... throughput_fps=... p50_us=... p99_us=... ...
std::string formatReport(const SimulationReport& report, const std::string& busName);

}  // namespace vsim

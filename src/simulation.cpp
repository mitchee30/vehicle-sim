#include "simulation.h"

#include <cmath>
#include <cstdio>
#include <sstream>
#include <stdexcept>

namespace vsim {

namespace {

SensorConfig scaledSensor(SignalType type, const SimulationConfig& config) {
    SensorConfig sensor = defaultSensorConfig(type);
    sensor.rateHz *= config.rateScale;
    if (!config.noise) {
        sensor.noiseStdDev = 0.0;
    }
    return sensor;
}

// Stale timeout: three and a half sensor periods (at least 20 ms).
SimulationConfig withDerivedSettings(SimulationConfig config) {
    if (!(config.rateScale > 0) || !std::isfinite(config.rateScale)) {
        throw std::invalid_argument("rateScale must be a positive number");
    }
    for (SignalType type : kAllSignalTypes) {
        const double periodUs = 1e6 / scaledSensor(type, config).rateHz;
        config.processor.staleAfterUs[indexOf(type)] = std::max<std::int64_t>(20'000, std::llround(3.5 * periodUs));
    }
    return config;
}

}  // namespace

Simulation::Simulation(CanBus& bus, SimulationConfig config)
    : bus_(bus), config_(withDerivedSettings(std::move(config))), processor_(config_.processor) {
    for (SignalType type : kAllSignalTypes) {
        sensorConfigs_[indexOf(type)] = scaledSensor(type, config_);
    }
}

Simulation::~Simulation() { stop(); }

void Simulation::start() {
    if (running_) {
        return;
    }
    running_ = true;
    startTime_ = std::chrono::steady_clock::now();
    processor_.setStartUs(nowMicros());

    // Consumer first, so it is already waiting when the first frame arrives.
    processorThread_ = std::thread([this] { processor_.run(bus_); });

    SensorOptions options;
    options.unthrottled = config_.unthrottled;
    options.seed = config_.seed;
    options.start = startTime_;
    for (std::size_t i = 0; i < kSignalTypeCount; ++i) {
        // Each thread gets references to its own config and stats entry:
        // nothing is shared between sensor threads except the bus.
        sensorThreads_.emplace_back(runSensor, std::cref(sensorConfigs_[i]), std::cref(config_.source),
                                    std::ref(bus_), std::ref(stop_), std::ref(sensorStats_[i]), options);
    }
}

void Simulation::stop() {
    if (!running_) {
        return;
    }
    stop_.requestStop();
    for (std::thread& sensor : sensorThreads_) {
        sensor.join();
    }
    sensorThreads_.clear();
    bus_.close();
    processorThread_.join();
    stopTime_ = std::chrono::steady_clock::now();
    running_ = false;
}

std::uint64_t Simulation::framesSent() const {
    std::uint64_t total = 0;
    for (const SensorStats& stats : sensorStats_) {
        total += stats.sent.load();
    }
    return total;
}

SimulationReport Simulation::report() const {
    SimulationReport report;
    report.seconds = std::chrono::duration<double>(stopTime_ - startTime_).count();
    for (std::size_t i = 0; i < kSignalTypeCount; ++i) {
        SensorReport& sensor = report.sensors[i];
        sensor.type = sensorConfigs_[i].type;
        sensor.rateHz = sensorConfigs_[i].rateHz;
        sensor.unthrottled = config_.unthrottled;
        sensor.sent = sensorStats_[i].sent.load();
        sensor.sendFailures = sensorStats_[i].sendFailures.load();
        sensor.missedDeadlines = sensorStats_[i].missedDeadlines.load();
        report.framesSent += sensor.sent;
    }
    report.busDropped = bus_.dropped();
    report.processor = processor_.stats();
    report.latency = processor_.latency();
    return report;
}

std::string formatReport(const SimulationReport& r, const std::string& busName) {
    std::ostringstream out;
    char line[256];
    std::snprintf(line, sizeof line, "\n=== Summary: %.2f s on %s ===\n", r.seconds, busName.c_str());
    out << line;
    out << "Sensors:\n";
    for (const SensorReport& sensor : r.sensors) {
        char rate[32];
        if (sensor.unthrottled) {
            std::snprintf(rate, sizeof rate, "%12s", "unthrottled");
        } else {
            std::snprintf(rate, sizeof rate, "%9.1f Hz", sensor.rateHz);
        }
        std::snprintf(line, sizeof line, "  %-14s %s  sent %10llu  send failures %llu  missed deadlines %llu\n",
                      signalName(sensor.type), rate, static_cast<unsigned long long>(sensor.sent),
                      static_cast<unsigned long long>(sensor.sendFailures),
                      static_cast<unsigned long long>(sensor.missedDeadlines));
        out << line;
    }
    const ProcessorStats& p = r.processor;
    std::snprintf(line, sizeof line,
                  "Processor: received %llu, valid %llu, crc errors %llu, counter gaps %llu, bus dropped %llu\n",
                  static_cast<unsigned long long>(p.received), static_cast<unsigned long long>(p.decoded),
                  static_cast<unsigned long long>(p.badChecksum), static_cast<unsigned long long>(p.lostFrames),
                  static_cast<unsigned long long>(r.busDropped));
    out << line;
    std::snprintf(line, sizeof line, "Alerts: %llu raised, %llu cleared\n",
                  static_cast<unsigned long long>(p.alertsRaised), static_cast<unsigned long long>(p.alertsCleared));
    out << line;
    std::snprintf(line, sizeof line, "Throughput: %.0f frames/s end-to-end\n", r.throughput());
    out << line;
    const LatencyHistogram& l = r.latency;
    std::snprintf(line, sizeof line,
                  "Latency sensor -> alert check: p50 %.3f ms, p99 %.3f ms, p99.9 %.3f ms, max %.3f ms (%llu samples)\n",
                  static_cast<double>(l.percentile(50)) / 1000.0, static_cast<double>(l.percentile(99)) / 1000.0,
                  static_cast<double>(l.percentile(99.9)) / 1000.0, static_cast<double>(l.max()) / 1000.0,
                  static_cast<unsigned long long>(l.count()));
    out << line;
    std::snprintf(line, sizeof line,
                  "RESULT bus=%s seconds=%.2f sent=%llu decoded=%llu lost=%llu crc=%llu dropped=%llu "
                  "throughput_fps=%.0f p50_us=%llu p99_us=%llu max_us=%llu\n",
                  busName.c_str(), r.seconds, static_cast<unsigned long long>(r.framesSent),
                  static_cast<unsigned long long>(p.decoded), static_cast<unsigned long long>(p.lostFrames),
                  static_cast<unsigned long long>(p.badChecksum), static_cast<unsigned long long>(r.busDropped),
                  r.throughput(), static_cast<unsigned long long>(l.percentile(50)),
                  static_cast<unsigned long long>(l.percentile(99)), static_cast<unsigned long long>(l.max()));
    out << line;
    return out.str();
}

}  // namespace vsim

#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>

#include "alert.h"
#include "can_bus.h"
#include "filter.h"
#include "latency_histogram.h"
#include "telemetry.h"

namespace vsim {

struct ProcessorConfig {
    // Moving-average window per signal (speed, rpm, battery temperature).
    // Battery temperature arrives at 1 Hz, so a short window keeps its lag low.
    std::array<std::size_t, kSignalTypeCount> filterWindows{5, 5, 3};

    // A signal is "stale" if no valid frame arrived for this long - about
    // three missed periods at the default rates.
    std::array<std::int64_t, kSignalTypeCount> staleAfterUs{350'000, 350'000, 3'500'000};

    // How often run() hands a TelemetrySnapshot to the telemetry handler.
    std::chrono::milliseconds telemetryPeriod{100};

    // Reference point for uptime and alert times (default: construction).
    std::int64_t startUs = nowMicros();
};

// The receiving ECU: takes frames off the bus and, for each one,
//   1. decodes and validates it (CAN id, length, CRC),
//   2. checks the rolling counter for lost frames,
//   3. measures latency (sender timestamp -> now),
//   4. smooths the value (moving average),
//   5. checks the alert rule (with hysteresis) and reports changes.
//
// processFrame() is plain single-threaded logic, so tests can feed it
// frames directly; run() is the thread body that pulls them from a bus.
class Processor {
public:
    using AlertHandler = std::function<void(const AlertEvent&)>;
    using TelemetryHandler = std::function<void(const TelemetrySnapshot&)>;
    // Called for every valid frame: decoded reading and its filtered value.
    using SignalHandler = std::function<void(const VehicleSignal& raw, double filtered, std::int64_t uptimeUs)>;

    explicit Processor(ProcessorConfig config = {});

    void setAlertHandler(AlertHandler handler) { onAlert_ = std::move(handler); }
    void setTelemetryHandler(TelemetryHandler handler) { onTelemetry_ = std::move(handler); }
    void setSignalHandler(SignalHandler handler) { onSignal_ = std::move(handler); }

    // `nowUs` is the receive time on the nowMicros() clock.
    void processFrame(const CanFrame& frame, std::int64_t nowUs);

    // Processes frames until the bus is closed and every queued frame has
    // been handled.
    void run(CanBus& bus);

    TelemetrySnapshot snapshot(std::int64_t nowUs, std::uint64_t busDropped = 0) const;

    // Moves the reference point for uptime and alert times (call before run()).
    void setStartUs(std::int64_t startUs) { config_.startUs = startUs; }

    const ProcessorStats& stats() const { return stats_; }
    const LatencyHistogram& latency() const { return latency_; }
    const ProcessorConfig& config() const { return config_; }

private:
    struct Channel {
        explicit Channel(std::size_t filterWindow) : filter(filterWindow) {}
        MovingAverageFilter filter;
        SignalState state;
        std::int64_t lastUpdateUs = 0;
        bool haveCounter = false;
        std::uint8_t lastCounter = 0;
    };

    ProcessorConfig config_;
    std::array<Channel, kSignalTypeCount> channels_;
    AlertMonitor alerts_;
    ProcessorStats stats_;
    LatencyHistogram latency_;
    std::deque<AlertEvent> recentAlerts_;

    AlertHandler onAlert_;
    TelemetryHandler onTelemetry_;
    SignalHandler onSignal_;
};

}  // namespace vsim

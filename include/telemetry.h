#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "alert.h"
#include "vehicle_signal.h"

namespace vsim {

// Latest known state of one signal, as the processor sees it.
struct SignalState {
    bool seen = false;      // at least one valid frame received
    double raw = 0.0;       // last decoded value
    double filtered = 0.0;  // moving average
    bool alert = false;     // alert currently active
    bool stale = false;     // no frame within the expected time (sensor or bus failure?)
};

struct ProcessorStats {
    std::uint64_t received = 0;      // frames taken off the bus
    std::uint64_t decoded = 0;       // valid frames
    std::uint64_t badChecksum = 0;
    std::uint64_t wrongLength = 0;
    std::uint64_t unknownId = 0;
    std::uint64_t lostFrames = 0;    // gaps in the rolling counters
    std::uint64_t duplicateFrames = 0;
    std::uint64_t alertsRaised = 0;
    std::uint64_t alertsCleared = 0;
};

// Everything the dashboard shows. The processor sends one of these every
// 100 ms. Because each datagram carries the whole current state (not just
// "what changed"), a lost UDP packet costs nothing: the next one fixes it.
struct TelemetrySnapshot {
    std::int64_t uptimeUs = 0;  // microseconds since the processor started
    std::array<SignalState, kSignalTypeCount> signals{};
    ProcessorStats stats;
    std::uint64_t busDropped = 0;
    std::uint64_t latencyP50Us = 0;
    std::uint64_t latencyP99Us = 0;
    std::uint64_t latencyMaxUs = 0;
    std::vector<AlertEvent> recentAlerts;  // newest last, at most kMaxRecentAlerts
};

constexpr std::size_t kMaxRecentAlerts = 5;

// Text format, one record per line - easy to read with `nc -ul 9000`:
//
//   VSIM1 uptime_us=12345678
//   SIG vehicle_speed seen=1 raw=101.23 filtered=100.87 alert=0 stale=0
//   ...
//   STAT received=250 decoded=250 crc=0 length=0 unknown=0 lost=0 dup=0 raised=1 cleared=0 dropped=0
//   LAT p50=41 p99=97 max=310
//   ALERT 29100000 vehicle_speed RAISED 201.30
std::string encodeTelemetry(const TelemetrySnapshot& snapshot);
std::optional<TelemetrySnapshot> parseTelemetry(const std::string& text);

}  // namespace vsim

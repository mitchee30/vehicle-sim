#include "dashboard.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace vsim {

namespace {

const char* kReset = "\x1b[0m";
const char* kBold = "\x1b[1m";
const char* kDim = "\x1b[2m";
const char* kRed = "\x1b[31m";
const char* kGreen = "\x1b[32m";
const char* kYellow = "\x1b[33m";

struct GaugeSpec {
    const char* label;
    double fullScale;
    const char* format;
};

GaugeSpec gaugeFor(SignalType type) {
    switch (type) {
        case SignalType::VehicleSpeed: return {"Speed  ", 250.0, "%7.1f"};
        case SignalType::EngineRpm:    return {"RPM    ", 8000.0, "%7.0f"};
        case SignalType::BatteryTemp:  return {"Battery", 80.0, "%7.1f"};
    }
    return {"?", 1.0, "%7.1f"};
}

std::string seconds(std::int64_t micros) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f s", static_cast<double>(micros) / 1e6);
    return text;
}

std::string millis(std::uint64_t micros) {
    char text[32];
    std::snprintf(text, sizeof text, "%.2f ms", static_cast<double>(micros) / 1000.0);
    return text;
}

}  // namespace

std::string gaugeBar(double fraction, int width) {
    if (std::isnan(fraction)) fraction = 0.0;
    fraction = std::clamp(fraction, 0.0, 1.0);
    const int filled = static_cast<int>(std::lround(fraction * width));
    return "[" + std::string(static_cast<std::size_t>(filled), '#') +
           std::string(static_cast<std::size_t>(width - filled), '.') + "]";
}

std::string renderDashboard(const TelemetrySnapshot& s, const DashboardOptions& options) {
    auto paint = [&](const char* code, const std::string& text) {
        return options.color ? std::string(code) + text + kReset : text;
    };

    std::ostringstream out;
    out << paint(kBold, " VEHICLE SIM DASHBOARD") << "    uptime " << seconds(s.uptimeUs);
    if (!options.source.empty()) out << "    " << options.source;
    out << '\n';
    if (!options.connected) {
        out << paint(kYellow, " ! no telemetry received - is vehicle_sim running?") << '\n';
    }
    out << " " << std::string(70, '-') << '\n';

    for (SignalType type : kAllSignalTypes) {
        const SignalState& state = s.signals[indexOf(type)];
        const GaugeSpec gauge = gaugeFor(type);
        const AlertRule& rule = alertRuleFor(type);

        char value[32];
        std::snprintf(value, sizeof value, gauge.format, state.filtered);
        const char* color = kGreen;
        if (state.alert) color = kRed;
        else if (state.filtered > 0.9 * rule.raiseAbove) color = kYellow;  // approaching the limit

        out << " " << gauge.label << ' ' << value << ' ' << signalUnit(type);
        out << std::string(5 - std::string(signalUnit(type)).size(), ' ');
        out << paint(color, gaugeBar(state.filtered / gauge.fullScale, 30));
        char limit[32];
        std::snprintf(limit, sizeof limit, "  limit %4.0f", rule.raiseAbove);
        out << limit;
        if (!state.seen) out << "  " << paint(kDim, "(no data)");
        else if (state.stale) out << "  " << paint(kYellow, "STALE");
        if (state.alert) out << "  " << paint(kRed, std::string("ALERT: ") + rule.description);
        out << '\n';
    }

    const ProcessorStats& st = s.stats;
    out << " " << std::string(70, '-') << '\n';
    out << " frames " << st.decoded << "/" << st.received << " valid"
        << "   lost " << st.lostFrames << "   crc errors " << st.badChecksum << "   bus dropped " << s.busDropped
        << '\n';
    out << " latency (sensor -> alert check)   p50 " << millis(s.latencyP50Us) << "   p99 "
        << millis(s.latencyP99Us) << "   max " << millis(s.latencyMaxUs) << '\n';

    out << '\n' << " Recent alerts:\n";
    if (s.recentAlerts.empty()) {
        out << "   " << paint(kDim, "(none)") << '\n';
    }
    for (auto it = s.recentAlerts.rbegin(); it != s.recentAlerts.rend(); ++it) {  // newest first
        const bool raised = it->transition == AlertTransition::Raised;
        char line[128];
        std::snprintf(line, sizeof line, "   %8s  %-8s %-17s %.1f %s", seconds(it->timestampUs).c_str(),
                      describe(it->transition), alertRuleFor(it->type).description, it->value,
                      signalUnit(it->type));
        out << (raised ? paint(kRed, line) : paint(kGreen, line)) << '\n';
    }
    return out.str();
}

}  // namespace vsim

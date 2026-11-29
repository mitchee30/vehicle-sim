#include "telemetry.h"

#include <cstdio>
#include <map>
#include <sstream>

namespace vsim {

namespace {

// Splits "key=value" tokens into a map. Returns false on a malformed token.
bool readKeyValues(std::istringstream& in, std::map<std::string, std::string>& out) {
    std::string token;
    while (in >> token) {
        const auto eq = token.find('=');
        if (eq == std::string::npos || eq == 0) {
            return false;
        }
        out[token.substr(0, eq)] = token.substr(eq + 1);
    }
    return true;
}

template <typename T>
bool parseNumber(const std::map<std::string, std::string>& values, const std::string& key, T& out) {
    const auto it = values.find(key);
    if (it == values.end()) {
        return false;
    }
    std::istringstream in(it->second);
    in >> out;
    return !in.fail() && in.eof();
}

bool parseFlag(const std::map<std::string, std::string>& values, const std::string& key, bool& out) {
    int number = 0;
    if (!parseNumber(values, key, number) || (number != 0 && number != 1)) {
        return false;
    }
    out = number == 1;
    return true;
}

}  // namespace

std::string encodeTelemetry(const TelemetrySnapshot& s) {
    std::ostringstream out;
    out << "VSIM1 uptime_us=" << s.uptimeUs << '\n';
    char number[64];
    for (SignalType type : kAllSignalTypes) {
        const SignalState& state = s.signals[indexOf(type)];
        out << "SIG " << signalName(type) << " seen=" << (state.seen ? 1 : 0);
        std::snprintf(number, sizeof number, "%.2f", state.raw);
        out << " raw=" << number;
        std::snprintf(number, sizeof number, "%.2f", state.filtered);
        out << " filtered=" << number << " alert=" << (state.alert ? 1 : 0) << " stale=" << (state.stale ? 1 : 0)
            << '\n';
    }
    const ProcessorStats& st = s.stats;
    out << "STAT received=" << st.received << " decoded=" << st.decoded << " crc=" << st.badChecksum
        << " length=" << st.wrongLength << " unknown=" << st.unknownId << " lost=" << st.lostFrames
        << " dup=" << st.duplicateFrames << " raised=" << st.alertsRaised << " cleared=" << st.alertsCleared
        << " dropped=" << s.busDropped << '\n';
    out << "LAT p50=" << s.latencyP50Us << " p99=" << s.latencyP99Us << " max=" << s.latencyMaxUs << '\n';
    for (const AlertEvent& alert : s.recentAlerts) {
        std::snprintf(number, sizeof number, "%.2f", alert.value);
        out << "ALERT " << alert.timestampUs << ' ' << signalName(alert.type) << ' ' << describe(alert.transition)
            << ' ' << number << '\n';
    }
    return out.str();
}

std::optional<TelemetrySnapshot> parseTelemetry(const std::string& text) {
    TelemetrySnapshot s;
    std::istringstream lines(text);
    std::string line;

    if (!std::getline(lines, line)) {
        return std::nullopt;
    }
    {
        std::istringstream in(line);
        std::string magic;
        in >> magic;
        std::map<std::string, std::string> values;
        if (magic != "VSIM1" || !readKeyValues(in, values) || !parseNumber(values, "uptime_us", s.uptimeUs)) {
            return std::nullopt;  // not our protocol (or a newer version we do not understand)
        }
    }

    bool sawStats = false;
    while (std::getline(lines, line)) {
        if (line.empty()) {
            continue;
        }
        std::istringstream in(line);
        std::string kind;
        in >> kind;
        if (kind == "SIG") {
            std::string name;
            in >> name;
            const auto type = signalTypeFromName(name);
            std::map<std::string, std::string> v;
            if (!type || !readKeyValues(in, v)) {
                return std::nullopt;
            }
            SignalState& state = s.signals[indexOf(*type)];
            if (!parseFlag(v, "seen", state.seen) || !parseNumber(v, "raw", state.raw) ||
                !parseNumber(v, "filtered", state.filtered) || !parseFlag(v, "alert", state.alert) ||
                !parseFlag(v, "stale", state.stale)) {
                return std::nullopt;
            }
        } else if (kind == "STAT") {
            std::map<std::string, std::string> v;
            ProcessorStats& st = s.stats;
            if (!readKeyValues(in, v) || !parseNumber(v, "received", st.received) ||
                !parseNumber(v, "decoded", st.decoded) || !parseNumber(v, "crc", st.badChecksum) ||
                !parseNumber(v, "length", st.wrongLength) || !parseNumber(v, "unknown", st.unknownId) ||
                !parseNumber(v, "lost", st.lostFrames) || !parseNumber(v, "dup", st.duplicateFrames) ||
                !parseNumber(v, "raised", st.alertsRaised) || !parseNumber(v, "cleared", st.alertsCleared) ||
                !parseNumber(v, "dropped", s.busDropped)) {
                return std::nullopt;
            }
            sawStats = true;
        } else if (kind == "LAT") {
            std::map<std::string, std::string> v;
            if (!readKeyValues(in, v) || !parseNumber(v, "p50", s.latencyP50Us) ||
                !parseNumber(v, "p99", s.latencyP99Us) || !parseNumber(v, "max", s.latencyMaxUs)) {
                return std::nullopt;
            }
        } else if (kind == "ALERT") {
            AlertEvent alert;
            std::string name;
            std::string transition;
            in >> alert.timestampUs >> name >> transition >> alert.value;
            const auto type = signalTypeFromName(name);
            if (in.fail() || !type || (transition != "RAISED" && transition != "CLEARED")) {
                return std::nullopt;
            }
            alert.type = *type;
            alert.transition = transition == "RAISED" ? AlertTransition::Raised : AlertTransition::Cleared;
            if (s.recentAlerts.size() < kMaxRecentAlerts) {
                s.recentAlerts.push_back(alert);
            }
        }
        // Unknown record kinds are skipped: an older dashboard keeps working
        // when a newer simulator adds a field.
    }
    if (!sawStats) {
        return std::nullopt;
    }
    return s;
}

}  // namespace vsim

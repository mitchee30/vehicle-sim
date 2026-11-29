#include "options.h"

#include <cmath>
#include <limits>
#include <sstream>

namespace vsim {

namespace {

template <typename T>
bool parseValue(const std::string& text, T& out) {
    std::istringstream in(text);
    T value{};
    in >> value;
    if (in.fail() || !in.eof()) {
        return false;
    }
    out = value;
    return true;
}

bool parseUnsigned(const std::string& text, unsigned long long max, unsigned long long& out) {
    if (text.empty() || text[0] == '-' || text[0] == '+') {
        return false;
    }
    unsigned long long value = 0;
    if (!parseValue(text, value) || value > max) {
        return false;
    }
    out = value;
    return true;
}

}  // namespace

CliParseResult parseCli(const std::vector<std::string>& args) {
    CliParseResult result;
    CliOptions& o = result.options;
    bool durationGiven = false;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        // Every option except the flags takes the next argument as its value.
        auto value = [&](std::string& out) {
            if (i + 1 >= args.size()) {
                result.error = arg + " needs a value";
                return false;
            }
            out = args[++i];
            return true;
        };
        std::string v;

        if (arg == "-h" || arg == "--help") {
            o.help = true;
        } else if (arg == "--benchmark") {
            o.benchmark = true;
        } else if (arg == "--no-udp") {
            o.udp = false;
        } else if (arg == "--quiet" || arg == "-q") {
            o.quiet = true;
        } else if (arg == "--duration") {
            if (!value(v)) return result;
            if (!parseValue(v, o.durationSeconds) || !(o.durationSeconds >= 0) || !std::isfinite(o.durationSeconds)) {
                result.error = "--duration must be a number of seconds >= 0";
                return result;
            }
            durationGiven = true;
        } else if (arg == "--bus") {
            if (!value(v)) return result;
            if (v != "ring" && v != "vcan") {
                result.error = "--bus must be 'ring' or 'vcan'";
                return result;
            }
            o.bus = v;
        } else if (arg == "--can-if") {
            if (!value(o.canInterface)) return result;
            o.bus = "vcan";
        } else if (arg == "--udp-host") {
            if (!value(o.udpHost)) return result;
        } else if (arg == "--udp-port") {
            if (!value(v)) return result;
            unsigned long long port = 0;
            if (!parseUnsigned(v, 65535, port) || port == 0) {
                result.error = "--udp-port must be 1-65535";
                return result;
            }
            o.udpPort = static_cast<std::uint16_t>(port);
        } else if (arg == "--rate-scale") {
            if (!value(v)) return result;
            if (!parseValue(v, o.rateScale) || !(o.rateScale > 0) || o.rateScale > 100000) {
                result.error = "--rate-scale must be > 0 and <= 100000";
                return result;
            }
        } else if (arg == "--log") {
            if (!value(o.logPath)) return result;
        } else if (arg == "--seed") {
            if (!value(v)) return result;
            unsigned long long seed = 0;
            if (!parseUnsigned(v, std::numeric_limits<std::uint32_t>::max(), seed)) {
                result.error = "--seed must be a non-negative integer";
                return result;
            }
            o.seed = static_cast<std::uint32_t>(seed);
        } else if (arg == "--buffer") {
            if (!value(v)) return result;
            unsigned long long capacity = 0;
            if (!parseUnsigned(v, 1u << 24, capacity) || capacity == 0) {
                result.error = "--buffer must be 1-16777216";
                return result;
            }
            o.bufferCapacity = static_cast<std::size_t>(capacity);
        } else {
            result.error = "unknown option: " + arg;
            return result;
        }
    }

    if (o.benchmark) {
        if (!o.logPath.empty()) {
            result.error = "--benchmark and --log cannot be combined (logging would be the bottleneck)";
            return result;
        }
        o.udp = false;
        o.quiet = true;
        if (!durationGiven) o.durationSeconds = 5.0;
    }
    return result;
}

std::string usage(const std::string& program) {
    return "Usage: " + program + " [options]\n"
           "\n"
           "Simulates a car's sensor -> CAN bus -> processor -> dashboard pipeline.\n"
           "\n"
           "  --duration SEC     stop after SEC seconds (default: run until Ctrl-C)\n"
           "  --bus ring|vcan    transport: in-process ring buffer (default) or Linux SocketCAN\n"
           "  --can-if NAME      CAN interface for --bus vcan (default vcan0; implies --bus vcan)\n"
           "  --buffer N         ring buffer capacity in frames (default 256)\n"
           "  --rate-scale X     multiply all sensor rates by X (default 1: 10/10/1 Hz)\n"
           "  --udp-host IP      dashboard address (default 127.0.0.1)\n"
           "  --udp-port PORT    dashboard UDP port (default 9000)\n"
           "  --no-udp           do not send telemetry\n"
           "  --log FILE         write every processed signal to FILE as CSV\n"
           "  --seed N           sensor noise seed (default 1)\n"
           "  --quiet, -q        no alert or status output while running\n"
           "  --benchmark        sensors send as fast as possible; prints throughput and\n"
           "                     latency (implies --no-udp --quiet, default --duration 5)\n"
           "  --help, -h         show this help\n"
           "\n"
           "Exit status: 0 ok, 1 runtime error (e.g. CAN interface missing), 2 bad usage.\n";
}

}  // namespace vsim

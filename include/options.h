#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace vsim {

struct CliOptions {
    double durationSeconds = 0.0;  // 0: run until Ctrl-C
    std::string bus = "ring";      // "ring" or "vcan"
    std::string canInterface = "vcan0";
    bool udp = true;
    std::string udpHost = "127.0.0.1";
    std::uint16_t udpPort = 9000;
    double rateScale = 1.0;
    bool benchmark = false;
    std::string logPath;  // CSV of every processed signal; empty = no log
    bool quiet = false;
    std::uint32_t seed = 1;
    std::size_t bufferCapacity = 256;
    bool help = false;
};

struct CliParseResult {
    CliOptions options;
    std::string error;  // empty on success
};

CliParseResult parseCli(const std::vector<std::string>& args);  // args without the program name
std::string usage(const std::string& program);

}  // namespace vsim

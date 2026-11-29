// vehicle_dashboard: receives telemetry from vehicle_sim over UDP and draws
// it in the terminal.
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "dashboard.h"
#include "telemetry.h"
#include "udp.h"

namespace {

volatile std::sig_atomic_t gStopRequested = 0;
void onStopSignal(int) { gStopRequested = 1; }

const char* kUsage =
    "Usage: vehicle_dashboard [--port PORT] [--host IP] [--color|--no-color] [--once]\n"
    "\n"
    "  --port PORT   UDP port to listen on (default 9000)\n"
    "  --host IP     address to bind (default 127.0.0.1; 0.0.0.0 for all interfaces)\n"
    "  --color       force ANSI colors (default: only when writing to a terminal)\n"
    "  --no-color    plain text\n"
    "  --once        print the first snapshot received and exit\n";

// Ends every line with "clear to end of line", so redrawing over the old
// screen (instead of clearing it first) does not flicker.
std::string forTerminal(const std::string& screen) {
    std::string out;
    out.reserve(screen.size() + 256);
    for (char c : screen) {
        if (c == '\n') out += "\x1b[K";
        out += c;
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    int port = 9000;
    std::string host = "127.0.0.1";
    bool color = isatty(STDOUT_FILENO) != 0;
    bool once = false;

    const std::vector<std::string> args(argv + 1, argv + argc);
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--port" && i + 1 < args.size()) {
            std::istringstream in(args[++i]);
            if (!(in >> port) || port < 1 || port > 65535) {
                std::cerr << "vehicle_dashboard: --port must be 1-65535\n";
                return 2;
            }
        } else if (args[i] == "--host" && i + 1 < args.size()) {
            host = args[++i];
        } else if (args[i] == "--no-color") {
            color = false;
        } else if (args[i] == "--color") {
            color = true;
        } else if (args[i] == "--once") {
            once = true;
        } else if (args[i] == "--help" || args[i] == "-h") {
            std::cout << kUsage;
            return 0;
        } else {
            std::cerr << "vehicle_dashboard: unknown option " << args[i] << '\n' << kUsage;
            return 2;
        }
    }

    try {
        vsim::UdpReceiver receiver(static_cast<std::uint16_t>(port), host);
        std::signal(SIGINT, onStopSignal);
        std::signal(SIGTERM, onStopSignal);

        const bool terminal = isatty(STDOUT_FILENO) != 0 && !once;
        if (terminal) std::cout << "\x1b[?25l\x1b[2J";  // hide cursor, clear screen once

        vsim::DashboardOptions view;
        view.color = color;
        view.source = "udp://" + host + ":" + std::to_string(receiver.port());

        vsim::TelemetrySnapshot latest;
        bool haveData = false;
        auto lastPacket = std::chrono::steady_clock::now();
        std::uint64_t badPackets = 0;

        while (gStopRequested == 0) {
            if (const auto datagram = receiver.receive(std::chrono::milliseconds(250))) {
                if (const auto snapshot = vsim::parseTelemetry(*datagram)) {
                    latest = *snapshot;
                    haveData = true;
                    lastPacket = std::chrono::steady_clock::now();
                } else {
                    ++badPackets;
                }
            }
            view.connected = haveData && std::chrono::steady_clock::now() - lastPacket < std::chrono::seconds(1);

            std::string screen = haveData ? vsim::renderDashboard(latest, view)
                                          : " Waiting for telemetry on " + view.source + " ...\n";
            if (badPackets > 0) screen += " (ignored " + std::to_string(badPackets) + " malformed packets)\n";

            if (terminal) {
                std::cout << "\x1b[H" << forTerminal(screen) << "\x1b[J" << std::flush;  // home, draw, clear rest
            } else if (once && haveData) {
                std::cout << screen << std::flush;
            }
            if (once && haveData) break;
        }
        if (terminal) std::cout << "\x1b[?25h\n";  // show the cursor again
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "vehicle_dashboard: " << error.what() << '\n';
        return 1;
    }
}

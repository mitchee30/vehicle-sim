// vehicle_sim: sensors -> CAN bus -> processor -> UDP telemetry.
#include <chrono>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "can_bus.h"
#include "options.h"
#include "simulation.h"
#include "telemetry.h"
#include "udp.h"
#ifdef VSIM_HAVE_SOCKETCAN
#include "socketcan_bus.h"
#endif

namespace {

// Set by the signal handler, read by the main loop. A signal handler may
// only do async-signal-safe things - writing a volatile sig_atomic_t is
// one of them (locking a mutex or printing is not).
volatile std::sig_atomic_t gStopRequested = 0;

void onStopSignal(int) { gStopRequested = 1; }

std::string formatSeconds(double seconds) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", seconds);
    return text;
}

void installSignalHandlers() {
    struct sigaction action {};
    action.sa_handler = onStopSignal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
}

std::unique_ptr<vsim::CanBus> makeBus(const vsim::CliOptions& options) {
    if (options.bus == "ring") {
        return std::make_unique<vsim::RingBufferBus>(options.bufferCapacity);
    }
#ifdef VSIM_HAVE_SOCKETCAN
    if (!vsim::SocketCanBus::interfaceExists(options.canInterface)) {
        throw std::runtime_error("CAN interface '" + options.canInterface +
                                 "' not found. Create it with:\n"
                                 "  sudo modprobe vcan && sudo ip link add dev " + options.canInterface +
                                 " type vcan && sudo ip link set up " + options.canInterface);
    }
    return std::make_unique<vsim::SocketCanBus>(options.canInterface);
#else
    throw std::runtime_error("--bus vcan needs Linux SocketCAN; this build only supports --bus ring");
#endif
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    const vsim::CliParseResult parsed = vsim::parseCli(args);
    if (!parsed.error.empty()) {
        std::cerr << "vehicle_sim: " << parsed.error << "\nTry 'vehicle_sim --help'.\n";
        return 2;
    }
    const vsim::CliOptions& options = parsed.options;
    if (options.help) {
        std::cout << vsim::usage("vehicle_sim");
        return 0;
    }

    try {
        std::unique_ptr<vsim::CanBus> bus = makeBus(options);

        vsim::SimulationConfig config;
        config.rateScale = options.rateScale;
        config.unthrottled = options.benchmark;
        config.seed = options.seed;
        vsim::Simulation simulation(*bus, config);
        vsim::Processor& processor = simulation.processor();

        std::unique_ptr<vsim::UdpSender> udp;
        if (options.udp) {
            udp = std::make_unique<vsim::UdpSender>(options.udpHost, options.udpPort);
        }

        std::ofstream log;
        if (!options.logPath.empty()) {
            log.open(options.logPath);
            if (!log) {
                throw std::runtime_error("cannot open log file " + options.logPath);
            }
            log << "time_s,signal,raw,filtered\n";
            processor.setSignalHandler([&log](const vsim::VehicleSignal& raw, double filtered, std::int64_t uptimeUs) {
                char row[128];
                std::snprintf(row, sizeof row, "%.6f,%s,%.2f,%.3f\n", static_cast<double>(uptimeUs) / 1e6,
                              vsim::signalName(raw.type), raw.value, filtered);
                log << row;
            });
        }

        // All handlers run on the processor thread, which is the only thread
        // printing while the simulation runs - so no lock around stdout.
        if (!options.quiet) {
            processor.setAlertHandler([](const vsim::AlertEvent& event) {
                const vsim::AlertRule& rule = vsim::alertRuleFor(event.type);
                std::printf("[%7.1f s] %-7s %-17s %s = %.1f %s\n", static_cast<double>(event.timestampUs) / 1e6,
                            vsim::describe(event.transition), rule.description, vsim::signalName(event.type),
                            event.value, vsim::signalUnit(event.type));
                std::fflush(stdout);
            });
        }
        processor.setTelemetryHandler(
            [&udp, quiet = options.quiet, lastStatusUs = std::int64_t{0}](const vsim::TelemetrySnapshot& s) mutable {
                if (udp) {
                    udp->send(vsim::encodeTelemetry(s));  // ignore failures: nobody may be listening yet
                }
                if (!quiet && s.uptimeUs - lastStatusUs >= 5'000'000) {
                    lastStatusUs = s.uptimeUs;
                    const auto& sig = s.signals;
                    std::printf("[%7.1f s] speed %6.1f km/h | rpm %5.0f | battery %5.1f C | frames %llu, lost %llu, "
                                "p99 %.2f ms\n",
                                static_cast<double>(s.uptimeUs) / 1e6, sig[0].filtered, sig[1].filtered,
                                sig[2].filtered, static_cast<unsigned long long>(s.stats.decoded),
                                static_cast<unsigned long long>(s.stats.lostFrames),
                                static_cast<double>(s.latencyP99Us) / 1000.0);
                    std::fflush(stdout);
                }
            });

        installSignalHandlers();
        if (!options.quiet || options.benchmark) {
            std::printf("vehicle_sim: bus=%s%s%s, rate x%g%s, %s\n", bus->name(),
                        options.bus == "vcan" ? " on " : "", options.bus == "vcan" ? options.canInterface.c_str() : "",
                        options.rateScale, options.benchmark ? " (benchmark: unthrottled sensors)" : "",
                        options.durationSeconds > 0 ? (formatSeconds(options.durationSeconds) + " s").c_str()
                                                    : "Ctrl-C to stop");
            if (udp) {
                std::printf("telemetry -> udp://%s:%u (run ./vehicle_dashboard in another terminal)\n",
                            options.udpHost.c_str(), static_cast<unsigned>(options.udpPort));
            }
            std::fflush(stdout);
        }

        simulation.start();
        const auto started = std::chrono::steady_clock::now();
        while (gStopRequested == 0) {
            if (options.durationSeconds > 0 &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() >=
                    options.durationSeconds) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        simulation.stop();

        std::cout << vsim::formatReport(simulation.report(), bus->name());
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "vehicle_sim: " << error.what() << '\n';
        return 1;
    }
}

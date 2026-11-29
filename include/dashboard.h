#pragma once
#include <string>

#include "telemetry.h"

namespace vsim {

struct DashboardOptions {
    bool color = true;      // ANSI colors (off when output is not a terminal)
    bool connected = true;  // false: no telemetry for a while
    std::string source;     // shown in the header, e.g. "udp://127.0.0.1:9000"
};

// Renders one full screen of the terminal dashboard (no cursor movement;
// the caller clears the screen). Pure function, so it is unit-testable.
std::string renderDashboard(const TelemetrySnapshot& snapshot, const DashboardOptions& options);

// "[##########..........]" style gauge: `width` cells, `fraction` in [0, 1].
std::string gaugeBar(double fraction, int width);

}  // namespace vsim

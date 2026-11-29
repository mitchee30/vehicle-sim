# Vehicle Signal Simulator — Design

## 1. Goal

Simulate the in-vehicle data path of a modern car: sensors produce readings, the readings travel over a CAN bus, a receiving ECU validates, filters and checks them against alert rules, and a dashboard displays the result live. The project exercises multithreading, inter-thread communication, Linux networking (SocketCAN, UDP), embedded-style data encoding and test-driven C++17.

## 2. Architecture

```
  sensor threads           bus                  processor thread             separate process
 +---------------+                          +------------------------+
 | speed   10 Hz |--+    +-------------+    | 1. decode, check CRC   |  UDP, 10 Hz  +-------------------+
 | rpm     10 Hz |--+--->| ring buffer |--->| 2. counter gap check   |------------->| vehicle_dashboard |
 | battery  1 Hz |--+    |  or vcan0   |    | 3. measure latency     |              +-------------------+
 +---------------+       +-------------+    | 4. moving average      |
           CAN frames (8 bytes)             | 5. alerts + hysteresis |---> stdout, CSV log
                                            +------------------------+
```

| Module | Files | Responsibility |
| --- | --- | --- |
| Signals | `vehicle_signal.h` | Signal types, names, units, monotonic clock |
| CAN codec | `can_frame.h` | Encode a reading into an 8-byte CAN frame; decode and validate (CRC-8, length, id) |
| Ring buffer | `ring_buffer.h` | Bounded, thread-safe, drop-oldest FIFO |
| Bus | `can_bus.h`, `socketcan_bus.h` | Transport interface; in-process ring buffer or Linux SocketCAN |
| Sensors | `sensors.h` | Driving scenario, Gaussian noise, fixed-rate sensor threads |
| Filter | `filter.h` | O(1) moving average |
| Alerts | `alert.h` | Limits and hysteresis state machine |
| Processor | `processor.h` | The receiving ECU: the five steps above, statistics, telemetry |
| Latency | `latency_histogram.h` | Constant-memory percentile tracking |
| Telemetry | `telemetry.h`, `udp.h`, `dashboard.h` | Text snapshot protocol over UDP, terminal rendering |
| Wiring | `simulation.h`, `options.h`, `main.cpp`, `dashboard_main.cpp` | Thread lifecycle, CLI, the two programs |

## 3. CAN frame format

Each signal has its own 11-bit identifier. All frames have 8 data bytes; multi-byte fields are little-endian.

| Byte | Content |
| --- | --- |
| 0–1 | Value as a scaled 16-bit integer: speed unsigned 0.01 km/h/bit, rpm unsigned 0.25 rpm/bit, battery signed 0.1 °C/bit. Out-of-range values saturate. |
| 2 | Rolling counter, +1 per sample, wraps 255 → 0 |
| 3 | CRC-8/SAE-J1850 (poly 0x1D, init 0xFF, xor-out 0xFF) over the id and bytes 0–2, 4–7 |
| 4–7 | Sender timestamp, µs, low 32 bits of the monotonic clock |

| Signal | CAN id | Rate |
| --- | --- | --- |
| vehicle_speed | 0x100 | 10 Hz |
| engine_rpm | 0x101 | 10 Hz |
| battery_temp | 0x102 | 1 Hz |

The counter + CRC pair mirrors the AUTOSAR E2E protection used for safety-relevant signals: the CRC catches corruption, the counter catches lost, repeated or stale frames. The 8-bit counter detects up to 255 consecutive losses; longer gaps alias (reported as fewer losses), which is why bus-level drop counters are kept as well.

## 4. Thread model

- **Producers:** one thread per sensor. Timing uses absolute deadlines (`deadline += period; wait_until(deadline)`), so the rate does not drift with the loop's own run time. A thread that wakes more than one period late skips the missed samples and counts them.
- **Consumer:** one processor thread. It blocks on the bus with a 20 ms timeout so telemetry (including "stale" flags) keeps flowing when the bus is silent.
- **Synchronisation:** the ring buffer holds one `std::mutex`; a `std::condition_variable` wakes the consumer, so it never busy-waits. Statistics written by sensor threads and read by `main` are `std::atomic`. Everything else is owned by exactly one thread — the processor's state is only touched by the processor thread, and every handler (alerts, telemetry, logging) runs there, so stdout needs no lock.
- **Full buffer policy:** drop the oldest frame. A sensor must never block, and a fresh reading is worth more than a stale one. Drops are counted, never silent.
- **Stopping:** `StopSignal` combines an atomic flag (cheap check in tight loops) with a condition variable (so a 1 Hz sensor wakes immediately instead of finishing a 1 s sleep). `SIGINT`/`SIGTERM` only set a `volatile sig_atomic_t`; `main` notices and calls `Simulation::stop()`.
- **Shutdown order:** stop and join the sensors → close the bus → the processor drains what is still queued and exits → join it. Closing before the sensors are joined would turn their last frames into send failures; joining the processor before closing would deadlock.

## 5. Alert rules

Alerts are evaluated on the filtered value, so one noisy sample cannot raise them. Each rule has a raise and a lower clear threshold (hysteresis), so a value hovering at the limit does not toggle the alert.

| Signal | Raise when filtered value > | Clear when < | Filter window |
| --- | --- | --- | --- |
| vehicle_speed | 200 km/h | 195 km/h | 5 samples (0.5 s) |
| engine_rpm | 6500 rpm | 6300 rpm | 5 samples (0.5 s) |
| battery_temp | 60 °C | 58 °C | 3 samples (3 s) |

A signal with no valid frame for 3.5 periods is marked **stale** (sensor or bus failure).

## 6. Telemetry

Every 100 ms the processor sends one UDP datagram with the complete current state (values, alert flags, counters, latency percentiles, last 5 alerts) in a line-based text format. Sending state rather than events makes packet loss harmless — the next datagram replaces a lost one — and the text format can be inspected with `nc -ul 9000`. Unknown record types are ignored, so old dashboards keep working with newer simulators.

## 7. Measuring latency

Each frame carries its sampling time; the processor records `now − sample time` after the alert check. Values go into a log-linear histogram (exact below 128 µs, ≤1.6 % bucket width above) so a 10-minute run at hundreds of thousands of frames per second needs a fixed 30 KB rather than gigabytes of samples. 32-bit timestamp wrap-around (every ~71 min) is handled by unsigned subtraction.

## 8. Testing

- **Unit tests** (GoogleTest) for every module: CRC check value and every single-bit flip, golden frame bytes, saturation, ring buffer order/overflow/close/wake-up, filter maths and long-run precision, every alert boundary and hysteresis, histogram bucket edges, telemetry round trip and malformed input, CLI parsing.
- **Pipeline tests** with real threads: no loss at moderate load; under overload every frame is either processed or counted as dropped (`received + dropped == sent`); alerts raise exactly once; stop is fast even with a 1 Hz sensor.
- **SocketCAN tests** on `vcan0` (skipped when the interface is missing; a dedicated CI job creates it).
- **Stress tests** (`stress_tests`, duration from `VSIM_STRESS_SECONDS`): 4 producers × 2 consumers on a 16-slot buffer, the full pipeline under overload, and 50 start/stop cycles — run under ThreadSanitizer, including a 10-minute run.
- **CI:** GCC, Clang and Apple Clang with `-Werror`, ThreadSanitizer, AddressSanitizer + UBSan, and SocketCAN on `vcan0`.

## 9. Milestones

| Week | Deliverable | Status |
| --- | --- | --- |
| 1 | CMake skeleton, first unit test, this document | done |
| 2 | Sensor simulator threads | done |
| 3 | Ring buffer + producer/consumer; vcan transport | done |
| 4 | Filtering and alert logic with full test coverage | done |
| 5 | UDP dashboard, GitHub Actions, README with demo | done |

## 10. Possible extensions

- Batch pops (take all queued frames under one lock) to raise peak throughput.
- A lock-free single-producer/single-consumer queue per sensor, compared against the mutex version.
- DBC file parsing instead of hard-coded signal definitions; CAN FD (64-byte frames).
- Replay of a recorded `candump` log as the sensor source.

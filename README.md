# Vehicle Signal Simulator

[![CI](https://github.com/mitchee30/vechicle-sim/actions/workflows/ci.yml/badge.svg)](https://github.com/mitchee30/vechicle-sim/actions/workflows/ci.yml)

A C++17 simulation of a car's signal path: sensor threads encode readings into CAN frames, the frames travel over a thread-safe ring buffer or a Linux virtual CAN bus (`vcan0`), a processor validates, filters and checks them against alert rules, and a separate terminal dashboard shows the live state over UDP.

![Dashboard during the overspeed phase](docs/dashboard.png)

```mermaid
flowchart LR
    S1["speed sensor<br/>10 Hz"] --> BUS
    S2["rpm sensor<br/>10 Hz"] --> BUS
    S3["battery sensor<br/>1 Hz"] --> BUS
    BUS["CAN bus<br/>ring buffer or vcan0"] --> P["processor<br/>CRC · counter · latency<br/>moving average · alerts"]
    P -- "UDP snapshot, 10 Hz" --> D["vehicle_dashboard"]
    P --> L["stdout alerts<br/>CSV log"]
```

## Highlights

- **CAN frames like a real ECU** — 11-bit ids, scaled 16-bit values, rolling counter and CRC-8/SAE-J1850 (the AUTOSAR E2E idea), sender timestamp for latency.
- **Two interchangeable transports** behind one interface — an in-process drop-oldest ring buffer (`std::mutex` + `std::condition_variable`) and Linux SocketCAN with kernel acceptance filters and overflow counting.
- **Real-time habits** — fixed-rate scheduling on absolute deadlines (no drift), sensors never block, overload drops the oldest frame and every drop is counted, immediate shutdown via a condition-variable stop signal.
- **Signal processing** — O(1) moving average, alert hysteresis (no chattering at the limit), stale-signal detection.
- **Measured, not guessed** — per-frame sensor-to-alert latency in a constant-memory histogram (p50/p99/max), throughput benchmark mode.
- **Tested** — 121 GoogleTest cases plus CLI tests, every alert boundary, a 10-minute ThreadSanitizer stress run, ASan/UBSan, CI on GCC, Clang and macOS plus a job that runs on a real `vcan0`.

## Build

Requires CMake 3.14+ and a C++17 compiler (GCC, Clang or Apple Clang). Linux or macOS; SocketCAN is Linux-only.

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build        # 125 tests; the 4 SocketCAN tests skip without vcan0
```

## Run

Terminal 1 — the dashboard:

```bash
./build/vehicle_dashboard
```

Terminal 2 — the simulator (one 60-second drive loop triggers every alert):

```bash
./build/vehicle_sim
```

```
[   29.0 s] RAISED  overspeed         vehicle_speed = 201.1 km/h
[   29.9 s] RAISED  engine over-rev   engine_rpm = 6538.1 rpm
[   35.0 s] RAISED  battery overheat  battery_temp = 60.5 C
[   36.9 s] CLEARED engine over-rev   engine_rpm = 6296.1 rpm
[   37.5 s] CLEARED overspeed         vehicle_speed = 194.8 km/h
[   43.0 s] CLEARED battery overheat  battery_temp = 57.4 C
```

Press Ctrl-C to stop; a summary with throughput and latency percentiles is printed.

### On a virtual CAN bus (Linux)

```bash
sudo modprobe vcan
sudo ip link add dev vcan0 type vcan
sudo ip link set up vcan0

./build/vehicle_sim --bus vcan        # in one terminal
candump vcan0                         # in another (sudo apt install can-utils)
```

Frames look like this (`2F 27` = 0x272F = 10031 → 100.31 km/h, counter 5, CRC 0x9D, timestamp 0x01406F40 µs):

```
  vcan0  100   [8]  2F 27 05 9D 40 6F 40 01
  vcan0  101   [8]  CA 41 05 19 C9 6F 40 01
  vcan0  102   [8]  A1 01 00 15 52 70 40 01
```

### Benchmark

```bash
./build/vehicle_sim --benchmark                                   # unthrottled sensors, 5 s
./build/vehicle_sim --duration 30 --rate-scale 1000 --no-udp -q   # 21k frames/s fixed rate
```

## Performance

Release build, ring-buffer bus, on a 2-vCPU Intel Xeon 2.1 GHz Linux VM:

| Run | Command | Processed | Lost | p50 latency | p99 latency |
| --- | --- | --- | --- | --- | --- |
| Nominal rates (10 / 10 / 1 Hz), 60 s | `vehicle_sim --duration 60` | 21 frames/s | 0 | 0.03 ms | 0.44 ms |
| 1000× rates, 20 s | `vehicle_sim --duration 20 --rate-scale 1000` | 20.9k frames/s | 0 | 0.013 ms | 0.08 ms |
| Benchmark: unthrottled sensors, 5 s | `vehicle_sim --benchmark` | ~320k frames/s | oldest dropped by design | 0.19 ms | 0.32 ms |

Latency is sensor sampling → alert decision, measured per frame. At nominal rates p99 is higher than at 1000× because an idle machine takes longer to wake a sleeping thread. In the benchmark the sensors produce ~1.8M frames/s and the 256-slot buffer stays full; with drop-oldest every arrival pushes the queue forward, so a frame reaches the front after about 256 ÷ 1.8M ≈ 0.15 ms or is dropped. Under overload, data gets dropped instead of getting old — the point of the policy.

A 10-minute run of the stress tests under ThreadSanitizer (≈390 million ring-buffer operations, 137 million pipeline frames) reported no data races — see [docs/tsan-stress-600s.log](docs/tsan-stress-600s.log).

Numbers are machine-dependent; run the commands above to measure yours. Under overload the ring buffer drops the oldest frames by design, and the run summary accounts for every frame (`received + dropped == sent`).

## CAN frame layout

| Byte | Content |
| --- | --- |
| 0–1 | value, little-endian 16-bit: speed 0.01 km/h/bit, rpm 0.25 rpm/bit, battery temp signed 0.1 °C/bit |
| 2 | rolling counter (+1 per sample, wraps at 255) — gaps reveal lost frames |
| 3 | CRC-8/SAE-J1850 over the id and bytes 0–2, 4–7 — catches corruption |
| 4–7 | sender timestamp in µs (low 32 bits) — end-to-end latency |

| Signal | CAN id | Rate | Alert raised above | Cleared below |
| --- | --- | --- | --- | --- |
| vehicle_speed | 0x100 | 10 Hz | 200 km/h | 195 km/h |
| engine_rpm | 0x101 | 10 Hz | 6500 rpm | 6300 rpm |
| battery_temp | 0x102 | 1 Hz | 60 °C | 58 °C |

See [DESIGN.md](DESIGN.md) for the thread model, shutdown order and the reasoning behind each choice.

## Testing

```bash
ctest --test-dir build -L unit       # unit + pipeline tests
ctest --test-dir build -L stress     # multi-threaded stress (VSIM_STRESS_SECONDS, default 5)

# ThreadSanitizer, 10-minute stress run
cmake -S . -B build-tsan -DVSIM_SANITIZER=thread && cmake --build build-tsan -j
VSIM_STRESS_SECONDS=600 ./build-tsan/stress_tests

# AddressSanitizer + UndefinedBehaviorSanitizer
cmake -S . -B build-asan -DVSIM_SANITIZER=address && cmake --build build-asan -j && ctest --test-dir build-asan
```

## Options

```
vehicle_sim [--duration SEC] [--bus ring|vcan] [--can-if NAME] [--buffer N]
            [--rate-scale X] [--udp-host IP] [--udp-port PORT] [--no-udp]
            [--log FILE] [--seed N] [--quiet] [--benchmark]
vehicle_dashboard [--port PORT] [--host IP] [--color|--no-color] [--once]
```

`vehicle_sim --help` explains each one. Exit status: 0 ok, 1 runtime error, 2 bad usage.

## Layout

```
include/   headers, one per module (can_frame.h, ring_buffer.h, processor.h, ...)
src/       implementations, main.cpp (vehicle_sim), dashboard_main.cpp (vehicle_dashboard)
tests/     GoogleTest unit, pipeline, SocketCAN and stress tests
docs/      dashboard screenshot
```

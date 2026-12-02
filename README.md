# vehicle-sim

[![CI](https://github.com/mitchee30/vehicle-sim/actions/workflows/ci.yml/badge.svg)](https://github.com/mitchee30/vehicle-sim/actions/workflows/ci.yml)

A small C++17 simulation of how sensor data moves around a car. Three sensor threads (speed, RPM, battery temperature) pack their readings into CAN frames and send them over a bus. A processor thread checks each frame, smooths the values and raises alerts. A separate terminal dashboard shows the live state over UDP.

I wrote it to practice multithreading in C++ and to get some hands-on time with CAN and SocketCAN.

![dashboard](docs/dashboard.png)

## Build

Needs CMake 3.14+ and a C++17 compiler. Builds on Linux and macOS; the SocketCAN part is Linux only.

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build
```

## Run

Start the dashboard in one terminal and the simulator in another:

```bash
./build/vehicle_dashboard
./build/vehicle_sim
```

The simulator repeats a 60 second drive: speed up to 100 km/h, cruise, push to 215, brake, stop. Around 29 s the overspeed and over-rev alerts go off, around 35 s the battery gets too hot, and they all clear once the car slows down. Ctrl+C stops it and prints a summary (frames sent/received, lost frames, latency).

`./build/vehicle_sim --help` lists the other options (rate scaling, CSV log, benchmark mode).

### On a virtual CAN bus (Linux)

```bash
sudo modprobe vcan
sudo ip link add dev vcan0 type vcan
sudo ip link set up vcan0

./build/vehicle_sim --bus vcan
candump vcan0          # in another terminal, from can-utils
```

## How it works

- Each sensor is its own thread and runs on a fixed schedule. It sleeps until an absolute deadline instead of `sleep_for`, so the rate doesn't drift. Some random noise is added to each reading.
- A reading becomes an 8-byte CAN frame: the value scaled to a 16-bit integer, a rolling counter, a CRC-8 and the time it was sampled (layout below).
- The bus is either an in-process ring buffer (mutex + condition variable, drops the oldest frame when it's full) or a SocketCAN interface like vcan0. Both implement the same `CanBus` interface, so the rest of the code doesn't care which one it is.
- The processor checks the CRC, uses the counter to spot lost frames, works out latency from the timestamp, runs a moving average, and then checks the alert limits. Alerts have two thresholds (e.g. on above 200 km/h, off below 195) so they don't flicker when a value sits near the limit.
- Every 100 ms the processor sends the current state to the dashboard over UDP as a few lines of text.

[DESIGN.md](DESIGN.md) has more on the threading and the reasons behind these choices.

### Frame layout

| Bytes | Content |
|---|---|
| 0-1 | value, little-endian. Speed 0.01 km/h per bit, RPM 0.25 per bit, battery temp 0.1 °C per bit (signed) |
| 2 | rolling counter, +1 per frame |
| 3 | CRC-8 (SAE J1850) over the ID and the other 7 bytes |
| 4-7 | timestamp in µs (low 32 bits) |

IDs: 0x100 speed (10 Hz), 0x101 RPM (10 Hz), 0x102 battery temp (1 Hz).

## Tests

- GoogleTest unit tests for each part: CRC, frame encoding, ring buffer, filter, alert edge cases, processor, telemetry parsing, command-line options.
- Pipeline tests with the real threads. One of them overloads the bus and checks that every frame was either processed or counted as dropped.
- SocketCAN tests, which only run when vcan0 exists. CI creates it.
- Stress tests to run under ThreadSanitizer:

  ```bash
  cmake -S . -B build-tsan -DVSIM_SANITIZER=thread
  cmake --build build-tsan -j
  VSIM_STRESS_SECONDS=600 ./build-tsan/stress_tests
  ```

  A 10 minute run reported no data races; the log is in `docs/`.

CI builds with GCC, Clang and Apple Clang, and also runs the TSan, ASan/UBSan and vcan tests.

## Some numbers

Release build on a 2-core Linux VM. Latency is from the moment a sensor takes a sample to the moment the processor finishes the alert check.

| Run | Frames/s | Lost | p99 latency |
|---|---|---|---|
| `vehicle_sim --duration 60` (normal rates) | 21 | 0 | 0.44 ms |
| `vehicle_sim --rate-scale 1000` | ~21k | 0 | 0.08 ms |
| `vehicle_sim --benchmark` (sensors unthrottled) | ~320k | oldest dropped on purpose | 0.32 ms |

## Things I'd like to add

- Pop frames from the buffer in batches to cut down on lock contention
- Read the signal definitions from a DBC file instead of hard-coding them
- CAN FD frames

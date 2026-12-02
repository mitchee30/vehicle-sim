# Design notes

Notes on how vehicle-sim is put together and why. The README covers how to build and run it.

## Threads

```
speed sensor ─┐
rpm sensor ───┼──> bus (ring buffer or vcan0) ──> processor ──> UDP ──> vehicle_dashboard
battery ──────┘                                       └──> stdout alerts, CSV log
```

- 3 sensor threads produce frames, 1 processor thread consumes them.
- Each piece of data has one owner. The processor's state is only touched by the processor thread, and every callback (alerts, telemetry, logging) runs on that thread, so printing doesn't need a lock. Across threads there's only the ring buffer (mutex) and the sensors' counters (atomics).

## Sensor timing

A sensor sleeps until `deadline`, then does `deadline += period`. With `sleep_for(period)` instead, each loop's own run time gets added on top and a 10 Hz sensor slowly turns into 9.9 Hz. If a thread wakes up more than one period late (machine too busy), it skips the samples it missed and counts them, rather than sending a burst to catch up.

Sensors sleep on a condition variable (`StopSignal`) instead of a plain sleep, so stopping is instant. Otherwise the 1 Hz battery sensor could take up to a second to notice.

## CAN frames

A classic CAN frame has 8 data bytes. A `double` would fill the whole frame, so values are scaled to 16-bit integers the way real ECUs do it (a DBC file normally defines the scale). Out-of-range values clamp to the min/max instead of wrapping around.

- The CRC catches corrupted frames. It also covers the CAN ID, so a frame with the right data under the wrong ID is rejected too.
- The counter catches lost or repeated frames. It's a `uint8_t`, so 255 + 1 wraps to 0 and the subtraction still works. It can't tell 256 lost frames from none, which is one reason the bus keeps its own drop count.

This counter + CRC pair is the same idea as AUTOSAR E2E protection.

## Ring buffer

Fixed size, allocated once, used as a circle (`head` and `count`), so push and pop are O(1). The first version used a `std::vector` with `erase(begin())`, which is O(n) per pop and grows without limit.

When it's full, the oldest frame is dropped:
- blocking would make the sensor miss its sample time
- dropping the new frame would leave only old data in the queue
- for a car the newest reading matters most

Every drop is counted. `pop()` waits on a condition variable with a predicate, so it doesn't spin and handles spurious wakeups. `close()` wakes the consumer for shutdown.

## SocketCAN

Linux exposes CAN interfaces as sockets: `write()` sends a frame, `read()` receives one. The sending and receiving sides use two separate sockets, because a raw CAN socket doesn't get its own frames back (like two ECUs on the same bus). The receive socket has a kernel filter for IDs 0x100-0x102 and turns on `SO_RXQ_OVFL`, so the kernel reports how many frames it dropped.

## Processor

For every frame:
1. decode and check ID, length and CRC
2. check the counter for gaps
3. latency = now - sample timestamp
4. moving average (keeps a running sum, recomputed exactly once per window to get rid of rounding error)
5. alert check with hysteresis

Alerts use the filtered value, so one noisy sample can't trigger them. Limits:

| Signal | On above | Off below |
|---|---|---|
| speed | 200 km/h | 195 km/h |
| RPM | 6500 | 6300 |
| battery temp | 60 °C | 58 °C |

A signal with no valid frame for 3.5 periods is marked stale.

## Latency

Uses `steady_clock`, which never jumps, so differences are always meaningful. Only the low 32 bits go in the frame; unsigned subtraction handles the wrap (every ~71 minutes). Results go into a histogram instead of a list: exact below 128 µs, buckets at most ~1.6% wide above that. It takes a fixed 30 KB no matter how long the run is, which matters for the 10 minute stress test.

## Telemetry

Every 100 ms the processor sends the full current state over UDP. Since each packet has everything, losing one doesn't matter, the next one replaces it. With TCP the simulator could end up waiting on a stuck dashboard. The format is plain text so `nc -ul 9000` shows it.

## Shutdown

Ctrl+C only sets a `volatile sig_atomic_t` flag (that's about all a signal handler can safely do). The main thread sees it and then:
1. stops the sensors and joins them
2. closes the bus, which wakes the processor
3. the processor handles what's left in the queue, then exits and gets joined

Closing the bus before the sensors stop would make their last sends fail. Joining the processor before closing the bus would hang forever.

## Testing

- Unit tests for each module, including every alert boundary
- Pipeline tests with real threads; under overload `received + dropped == sent` has to hold
- SocketCAN tests when vcan0 exists (CI creates it)
- Stress tests under ThreadSanitizer: 4 producers and 2 consumers on a 16-slot buffer, the full pipeline overloaded, and 50 start/stop cycles. A 10 minute run was clean.

## Limitations

- One processor thread, and one lock for every push and pop
- Signal definitions are hard-coded
- No CAN FD
- The performance numbers in the README come from one cloud VM

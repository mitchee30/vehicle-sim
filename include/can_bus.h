#pragma once
#include <chrono>
#include <cstdint>
#include <optional>

#include "can_frame.h"
#include "ring_buffer.h"

namespace vsim {

// Where sensors put CAN frames and the processor takes them from.
//
// Sensors and processor only know this interface, so the same code runs on
// an in-process ring buffer (fast, works everywhere, used by the tests) or
// on a real Linux CAN interface such as vcan0 (SocketCanBus) - swapping the
// transport changes one line in main.
class CanBus {
public:
    virtual ~CanBus() = default;

    // Called by sensor threads, possibly at the same time. Never blocks.
    // Returns false if this frame was not accepted (bus closed, transmit
    // queue full). Frames dropped to make room are counted in dropped().
    virtual bool send(const CanFrame& frame) = 0;

    // Called by the processor thread. Waits up to `timeout` for a frame.
    // Returns nullopt on timeout, or once the bus is closed and empty.
    virtual std::optional<CanFrame> receive(std::chrono::milliseconds timeout) = 0;

    // No more frames will be sent; wakes a waiting receive(). Frames already
    // queued can still be received.
    virtual void close() = 0;
    virtual bool closed() const = 0;

    // Frames the transport lost (buffer overflow, kernel queue full, ...).
    virtual std::uint64_t dropped() const = 0;

    virtual const char* name() const = 0;
};

// In-process bus: a bounded drop-oldest ring buffer between threads.
class RingBufferBus : public CanBus {
public:
    explicit RingBufferBus(std::size_t capacity) : buffer_(capacity) {}

    bool send(const CanFrame& frame) override { return buffer_.push(frame) != PushResult::Closed; }
    std::optional<CanFrame> receive(std::chrono::milliseconds timeout) override { return buffer_.pop(timeout); }
    void close() override { buffer_.close(); }
    bool closed() const override { return buffer_.closed(); }
    std::uint64_t dropped() const override { return buffer_.dropped(); }
    const char* name() const override { return "ring-buffer"; }

    std::size_t capacity() const { return buffer_.capacity(); }
    std::size_t highWater() const { return buffer_.highWater(); }

private:
    RingBuffer<CanFrame> buffer_;
};

}  // namespace vsim

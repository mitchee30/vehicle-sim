#pragma once
// Linux SocketCAN transport. Only built on Linux (see CMakeLists.txt).
#include <atomic>
#include <memory>
#include <string>

#include "can_bus.h"

namespace vsim {

// Sends and receives CAN frames on a Linux CAN interface, e.g. the virtual
// interface vcan0:
//
//   sudo modprobe vcan
//   sudo ip link add dev vcan0 type vcan
//   sudo ip link set up vcan0
//   candump vcan0            # watch the traffic from another terminal
//
// SocketCAN makes a CAN interface look like a network socket: a frame is
// sent with write() and received with read(), and the kernel driver does the
// rest. On a real car the same code would talk to a CAN controller (can0)
// instead of the virtual one.
//
// Two sockets are used: a raw CAN socket does not receive the frames it sent
// itself, so the transmit socket and the receive socket must be different -
// exactly like two separate ECUs on one bus.
class SocketCanBus : public CanBus {
public:
    // Throws std::runtime_error if the interface does not exist or is down.
    explicit SocketCanBus(const std::string& interfaceName);
    ~SocketCanBus() override;

    SocketCanBus(const SocketCanBus&) = delete;
    SocketCanBus& operator=(const SocketCanBus&) = delete;

    bool send(const CanFrame& frame) override;
    std::optional<CanFrame> receive(std::chrono::milliseconds timeout) override;
    void close() override { closed_ = true; }
    bool closed() const override { return closed_; }
    std::uint64_t dropped() const override;
    const char* name() const override { return "socketcan"; }

    // True if a CAN interface with this name exists on this machine.
    static bool interfaceExists(const std::string& interfaceName);

private:
    int txSocket_ = -1;
    int rxSocket_ = -1;
    std::atomic<bool> closed_{false};
    std::atomic<std::uint64_t> sendFailures_{0};
    std::atomic<std::uint64_t> kernelDrops_{0};  // reported by the kernel (SO_RXQ_OVFL)
};

}  // namespace vsim

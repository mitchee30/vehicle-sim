#include "socketcan_bus.h"

#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace vsim {

namespace {

std::runtime_error socketError(const std::string& what) {
    return std::runtime_error(what + ": " + std::strerror(errno));
}

int openBoundSocket(const std::string& interfaceName) {
    const int fd = ::socket(PF_CAN, SOCK_RAW | SOCK_CLOEXEC, CAN_RAW);
    if (fd < 0) {
        throw socketError("socket(PF_CAN)");
    }
    const unsigned int index = ::if_nametoindex(interfaceName.c_str());
    if (index == 0) {
        ::close(fd);
        throw socketError("CAN interface '" + interfaceName + "'");
    }
    sockaddr_can address{};
    address.can_family = AF_CAN;
    address.can_ifindex = static_cast<int>(index);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) < 0) {
        ::close(fd);
        throw socketError("bind to " + interfaceName);
    }
    return fd;
}

}  // namespace

bool SocketCanBus::interfaceExists(const std::string& interfaceName) {
    return ::if_nametoindex(interfaceName.c_str()) != 0;
}

SocketCanBus::SocketCanBus(const std::string& interfaceName) {
    txSocket_ = openBoundSocket(interfaceName);
    try {
        rxSocket_ = openBoundSocket(interfaceName);
    } catch (...) {
        ::close(txSocket_);
        throw;
    }

    // Hardware-style acceptance filter: the kernel only hands us our three
    // IDs, so other traffic on the bus never wakes the processor.
    const can_filter filters[] = {
        {kCanIdVehicleSpeed, CAN_SFF_MASK},
        {kCanIdEngineRpm, CAN_SFF_MASK},
        {kCanIdBatteryTemp, CAN_SFF_MASK},
    };
    ::setsockopt(rxSocket_, SOL_CAN_RAW, CAN_RAW_FILTER, filters, sizeof filters);

    // Ask the kernel to report how many frames it had to drop because our
    // receive queue was full - the SocketCAN equivalent of RingBuffer::dropped().
    const int enable = 1;
    ::setsockopt(rxSocket_, SOL_SOCKET, SO_RXQ_OVFL, &enable, sizeof enable);
}

SocketCanBus::~SocketCanBus() {
    if (txSocket_ >= 0) ::close(txSocket_);
    if (rxSocket_ >= 0) ::close(rxSocket_);
}

bool SocketCanBus::send(const CanFrame& frame) {
    if (closed_) {
        return false;
    }
    can_frame raw{};
    raw.can_id = frame.id & CAN_SFF_MASK;  // standard 11-bit identifier
    raw.can_dlc = frame.dlc;
    std::memcpy(raw.data, frame.data.data(), frame.data.size());

    // One write() is one whole frame, so several sensor threads can share
    // the socket without a lock. If the interface's transmit queue is full
    // the kernel answers ENOBUFS; like the ring buffer, we drop rather than
    // block the sensor.
    const ssize_t written = ::write(txSocket_, &raw, sizeof raw);
    if (written != static_cast<ssize_t>(sizeof raw)) {
        ++sendFailures_;
        return false;
    }
    return true;
}

std::optional<CanFrame> SocketCanBus::receive(std::chrono::milliseconds timeout) {
    // After close(), only drain: wait at most a few milliseconds, long
    // enough for frames the kernel is still looping back to land.
    pollfd waitFor{rxSocket_, POLLIN, 0};
    const int waitMs = closed_ ? 10 : static_cast<int>(timeout.count());
    const int ready = ::poll(&waitFor, 1, waitMs);
    if (ready <= 0) {
        return std::nullopt;  // timeout, or interrupted by a signal
    }

    can_frame raw{};
    iovec io{&raw, sizeof raw};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(std::uint32_t))];
    msghdr message{};
    message.msg_iov = &io;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;

    const ssize_t received = ::recvmsg(rxSocket_, &message, 0);
    if (received != static_cast<ssize_t>(sizeof raw)) {
        return std::nullopt;
    }
    for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr; header = CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SO_RXQ_OVFL) {
            std::uint32_t totalDropped = 0;
            std::memcpy(&totalDropped, CMSG_DATA(header), sizeof totalDropped);
            kernelDrops_ = totalDropped;  // the kernel reports a running total
        }
    }

    CanFrame frame;
    frame.id = raw.can_id & CAN_SFF_MASK;
    frame.dlc = raw.can_dlc;
    std::memcpy(frame.data.data(), raw.data, frame.data.size());
    return frame;
}

std::uint64_t SocketCanBus::dropped() const { return sendFailures_ + kernelDrops_; }

}  // namespace vsim

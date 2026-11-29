#pragma once
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace vsim {

// Fire-and-forget UDP sender. UDP fits live telemetry: no connection to set
// up, the simulator never waits for the dashboard, and a lost packet is
// simply replaced by the next one 100 ms later. (TCP would retransmit stale
// data and could block the sender if the dashboard stalls.)
class UdpSender {
public:
    // Throws std::runtime_error if the address is invalid.
    UdpSender(const std::string& host, std::uint16_t port);
    ~UdpSender();
    UdpSender(const UdpSender&) = delete;
    UdpSender& operator=(const UdpSender&) = delete;

    // Returns false if the datagram could not be sent (e.g. nobody is
    // listening yet). Never blocks.
    bool send(const std::string& payload);

private:
    int fd_ = -1;
};

class UdpReceiver {
public:
    // Binds to host:port. Port 0 picks a free port (see port()).
    explicit UdpReceiver(std::uint16_t port, const std::string& host = "127.0.0.1");
    ~UdpReceiver();
    UdpReceiver(const UdpReceiver&) = delete;
    UdpReceiver& operator=(const UdpReceiver&) = delete;

    std::optional<std::string> receive(std::chrono::milliseconds timeout);
    std::uint16_t port() const { return port_; }

private:
    int fd_ = -1;
    std::uint16_t port_ = 0;
};

}  // namespace vsim

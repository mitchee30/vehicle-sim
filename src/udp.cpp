#include "udp.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace vsim {

namespace {

sockaddr_in makeAddress(const std::string& host, std::uint16_t port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);  // network byte order (big-endian)
    const std::string ip = host == "localhost" ? "127.0.0.1" : host;
    if (::inet_pton(AF_INET, ip.c_str(), &address.sin_addr) != 1) {
        throw std::runtime_error("invalid IPv4 address: " + host);
    }
    return address;
}

int openUdpSocket() {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        throw std::runtime_error(std::string("socket(UDP): ") + std::strerror(errno));
    }
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}

}  // namespace

UdpSender::UdpSender(const std::string& host, std::uint16_t port) {
    const sockaddr_in address = makeAddress(host, port);
    fd_ = openUdpSocket();
    ::fcntl(fd_, F_SETFL, ::fcntl(fd_, F_GETFL) | O_NONBLOCK);
    // connect() on UDP sends nothing; it just fixes the destination for send().
    if (::connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0) {
        const std::string error = std::strerror(errno);
        ::close(fd_);
        throw std::runtime_error("UDP connect to " + host + ": " + error);
    }
}

UdpSender::~UdpSender() {
    if (fd_ >= 0) ::close(fd_);
}

bool UdpSender::send(const std::string& payload) {
    return ::send(fd_, payload.data(), payload.size(), 0) == static_cast<ssize_t>(payload.size());
}

UdpReceiver::UdpReceiver(std::uint16_t port, const std::string& host) {
    const sockaddr_in address = makeAddress(host, port);
    fd_ = openUdpSocket();
    const int reuse = 1;
    ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
    if (::bind(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0) {
        const std::string error = std::strerror(errno);
        ::close(fd_);
        throw std::runtime_error("UDP bind to " + host + ":" + std::to_string(port) + ": " + error);
    }
    sockaddr_in bound{};
    socklen_t length = sizeof bound;
    ::getsockname(fd_, reinterpret_cast<sockaddr*>(&bound), &length);
    port_ = ntohs(bound.sin_port);
}

UdpReceiver::~UdpReceiver() {
    if (fd_ >= 0) ::close(fd_);
}

std::optional<std::string> UdpReceiver::receive(std::chrono::milliseconds timeout) {
    pollfd waitFor{fd_, POLLIN, 0};
    if (::poll(&waitFor, 1, static_cast<int>(timeout.count())) <= 0) {
        return std::nullopt;
    }
    char buffer[65536];  // the largest possible UDP payload
    const ssize_t received = ::recv(fd_, buffer, sizeof buffer, 0);
    if (received < 0) {
        return std::nullopt;
    }
    return std::string(buffer, static_cast<std::size_t>(received));
}

}  // namespace vsim

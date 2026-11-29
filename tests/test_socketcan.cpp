// SocketCAN tests. They need a vcan0 interface and are skipped without it:
//   sudo modprobe vcan && sudo ip link add dev vcan0 type vcan && sudo ip link set up vcan0
#include <gtest/gtest.h>

#include <linux/can.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <thread>

#include "simulation.h"
#include "socketcan_bus.h"

using namespace vsim;
using namespace std::chrono_literals;

namespace {

const char* kInterface = "vcan0";

#define REQUIRE_VCAN()                                                                      \
    if (!SocketCanBus::interfaceExists(kInterface)) {                                       \
        GTEST_SKIP() << kInterface << " not available (sudo modprobe vcan; ip link add ...)"; \
    }

// Sends a raw frame from a separate socket, like a foreign ECU on the bus.
void sendRaw(std::uint32_t id, const std::uint8_t* data, std::uint8_t length) {
    const int fd = ::socket(PF_CAN, SOCK_RAW, CAN_RAW);
    ASSERT_GE(fd, 0);
    sockaddr_can address{};
    address.can_family = AF_CAN;
    address.can_ifindex = static_cast<int>(::if_nametoindex(kInterface));
    ASSERT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address), 0);
    can_frame frame{};
    frame.can_id = id;
    frame.can_dlc = length;
    std::memcpy(frame.data, data, length);
    ASSERT_EQ(::write(fd, &frame, sizeof frame), static_cast<ssize_t>(sizeof frame));
    ::close(fd);
}

}  // namespace

TEST(SocketCanTest, MissingInterfaceThrows) {
    EXPECT_FALSE(SocketCanBus::interfaceExists("nosuchcan9"));
    EXPECT_THROW(SocketCanBus("nosuchcan9"), std::runtime_error);
}

TEST(SocketCanTest, FrameRoundTrip) {
    REQUIRE_VCAN();
    SocketCanBus bus(kInterface);
    const CanFrame sent = encodeSignal({SignalType::EngineRpm, 4321.0, 777}, 3);
    ASSERT_TRUE(bus.send(sent));
    const auto received = bus.receive(1s);
    ASSERT_TRUE(received);
    EXPECT_EQ(received->id, sent.id);
    EXPECT_EQ(received->dlc, sent.dlc);
    EXPECT_EQ(received->data, sent.data);
    const DecodeResult decoded = decodeFrame(*received);
    ASSERT_EQ(decoded.error, DecodeError::None);
    EXPECT_NEAR(decoded.frame->signal.value, 4321.0, 0.25);
}

TEST(SocketCanTest, FilterIgnoresForeignIds) {
    REQUIRE_VCAN();
    SocketCanBus bus(kInterface);
    const std::uint8_t payload[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    sendRaw(0x200, payload, 8);  // not one of ours: the kernel filter drops it
    const CanFrame ours = encodeSignal({SignalType::VehicleSpeed, 50.0, 0}, 0);
    ASSERT_TRUE(bus.send(ours));
    const auto received = bus.receive(1s);
    ASSERT_TRUE(received);
    EXPECT_EQ(received->id, 0x100u);  // the 0x200 frame never arrived
}

TEST(SocketCanTest, ReceiveTimesOutAndCloseStopsWaiting) {
    REQUIRE_VCAN();
    SocketCanBus bus(kInterface);
    EXPECT_FALSE(bus.receive(20ms));
    bus.close();
    EXPECT_TRUE(bus.closed());
    EXPECT_FALSE(bus.send(encodeSignal({SignalType::VehicleSpeed, 1.0, 0}, 0)));
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(bus.receive(5s));  // closed: does not wait
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
}

TEST(SocketCanTest, FullPipelineOverVcan) {
    REQUIRE_VCAN();
    SocketCanBus bus(kInterface);
    SimulationConfig config;
    config.rateScale = 50;
    Simulation sim(bus, config);
    sim.start();
    std::this_thread::sleep_for(1s);
    sim.stop();
    const SimulationReport r = sim.report();
    EXPECT_GT(r.processor.decoded, 600u);
    EXPECT_EQ(r.processor.badChecksum, 0u);
    EXPECT_EQ(r.processor.unknownId, 0u);
    EXPECT_EQ(r.processor.decoded + r.busDropped, r.framesSent);
}

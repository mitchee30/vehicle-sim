#include <gtest/gtest.h>

#include <chrono>

#include "processor.h"
#include "telemetry.h"
#include "udp.h"

using namespace vsim;
using namespace std::chrono_literals;

TEST(UdpTest, DatagramArrivesOnLoopback) {
    UdpReceiver receiver(0);  // port 0: the OS picks a free port
    ASSERT_GT(receiver.port(), 0);
    UdpSender sender("127.0.0.1", receiver.port());
    ASSERT_TRUE(sender.send("hello"));
    EXPECT_EQ(receiver.receive(1s), "hello");
}

TEST(UdpTest, ReceiveTimesOut) {
    UdpReceiver receiver(0);
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(receiver.receive(30ms));
    EXPECT_GE(std::chrono::steady_clock::now() - start, 25ms);
}

TEST(UdpTest, LocalhostNameIsAccepted) {
    UdpReceiver receiver(0, "localhost");
    UdpSender sender("localhost", receiver.port());
    EXPECT_TRUE(sender.send("x"));
    EXPECT_EQ(receiver.receive(1s), "x");
}

TEST(UdpTest, InvalidAddressThrows) {
    EXPECT_THROW(UdpSender("999.1.1.1", 9000), std::runtime_error);
    EXPECT_THROW(UdpReceiver(0, "not-an-ip"), std::runtime_error);
}

TEST(UdpTest, TelemetryEndToEnd) {
    // Processor -> encode -> UDP -> decode, exactly what vehicle_sim and
    // vehicle_dashboard do.
    ProcessorConfig config;
    config.startUs = 0;
    Processor processor(config);
    processor.processFrame(encodeSignal({SignalType::BatteryTemp, 61.5, 0}, 0), 100);

    UdpReceiver receiver(0);
    UdpSender sender("127.0.0.1", receiver.port());
    ASSERT_TRUE(sender.send(encodeTelemetry(processor.snapshot(200))));
    const auto datagram = receiver.receive(1s);
    ASSERT_TRUE(datagram);
    const auto snapshot = parseTelemetry(*datagram);
    ASSERT_TRUE(snapshot);
    EXPECT_TRUE(snapshot->signals[indexOf(SignalType::BatteryTemp)].alert);
    EXPECT_NEAR(snapshot->signals[indexOf(SignalType::BatteryTemp)].raw, 61.5, 0.01);
}

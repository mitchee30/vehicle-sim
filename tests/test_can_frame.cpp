#include <gtest/gtest.h>

#include <cstring>
#include <limits>

#include "can_frame.h"

using namespace vsim;

TEST(Crc8Test, MatchesTheStandardCheckValue) {
    // Every CRC standard publishes the CRC of "123456789". For CRC-8/SAE-J1850 it is 0x4B.
    const char* text = "123456789";
    EXPECT_EQ(crc8J1850(reinterpret_cast<const std::uint8_t*>(text), std::strlen(text)), 0x4B);
}

TEST(Crc8Test, EmptyInput) {
    EXPECT_EQ(crc8J1850(nullptr, 0), 0x00);  // 0xFF init, nothing processed, 0xFF xor-out
}

TEST(Crc8Test, DetectsEverySingleBitFlip) {
    std::uint8_t data[9] = {0x10, 0x01, 0x34, 0x12, 0x07, 0xAA, 0xBB, 0xCC, 0xDD};
    const std::uint8_t good = crc8J1850(data, sizeof data);
    for (std::size_t byte = 0; byte < sizeof data; ++byte) {
        for (int bit = 0; bit < 8; ++bit) {
            data[byte] = static_cast<std::uint8_t>(data[byte] ^ (1u << bit));
            EXPECT_NE(crc8J1850(data, sizeof data), good) << "byte " << byte << " bit " << bit;
            data[byte] = static_cast<std::uint8_t>(data[byte] ^ (1u << bit));
        }
    }
}

TEST(CanIdTest, EachSignalHasItsOwnId) {
    EXPECT_EQ(canIdFor(SignalType::VehicleSpeed), 0x100u);
    EXPECT_EQ(canIdFor(SignalType::EngineRpm), 0x101u);
    EXPECT_EQ(canIdFor(SignalType::BatteryTemp), 0x102u);
    for (SignalType type : kAllSignalTypes) {
        EXPECT_EQ(signalTypeForCanId(canIdFor(type)), type);
        EXPECT_LE(canIdFor(type), 0x7FFu);  // fits in 11 bits
    }
    EXPECT_FALSE(signalTypeForCanId(0x200));
}

TEST(CanFrameTest, GoldenFrameLayout) {
    // 123.45 km/h -> raw 12345 = 0x3039, little-endian: 0x39 0x30
    const CanFrame frame = encodeSignal({SignalType::VehicleSpeed, 123.45, 0x12345678}, 7);
    EXPECT_EQ(frame.id, 0x100u);
    EXPECT_EQ(frame.dlc, 8);
    EXPECT_EQ(frame.data[0], 0x39);
    EXPECT_EQ(frame.data[1], 0x30);
    EXPECT_EQ(frame.data[2], 7);  // counter
    EXPECT_EQ(frame.data[4], 0x78);  // timestamp, little-endian
    EXPECT_EQ(frame.data[5], 0x56);
    EXPECT_EQ(frame.data[6], 0x34);
    EXPECT_EQ(frame.data[7], 0x12);
    const std::uint8_t covered[] = {0x00, 0x01, 0x39, 0x30, 7, 0x78, 0x56, 0x34, 0x12};
    EXPECT_EQ(frame.data[3], crc8J1850(covered, sizeof covered));
}

TEST(CanFrameTest, RoundTripEverySignal) {
    struct Case {
        SignalType type;
        double value;
        double resolution;
    };
    const Case cases[] = {
        {SignalType::VehicleSpeed, 0.0, 0.01},    {SignalType::VehicleSpeed, 87.66, 0.01},
        {SignalType::VehicleSpeed, 215.0, 0.01},  {SignalType::EngineRpm, 800.0, 0.25},
        {SignalType::EngineRpm, 6537.4, 0.25},    {SignalType::BatteryTemp, 60.5, 0.1},
        {SignalType::BatteryTemp, -25.3, 0.1},  // below freezing: signed encoding
        {SignalType::BatteryTemp, 0.0, 0.1},
    };
    for (const Case& c : cases) {
        const DecodeResult result = decodeFrame(encodeSignal({c.type, c.value, 1'000'000}, 42));
        ASSERT_EQ(result.error, DecodeError::None) << signalName(c.type) << " " << c.value;
        EXPECT_EQ(result.frame->signal.type, c.type);
        EXPECT_NEAR(result.frame->signal.value, c.value, c.resolution / 2 + 1e-9);
        EXPECT_EQ(result.frame->counter, 42);
        EXPECT_EQ(result.frame->timestampUs32, 1'000'000u);
    }
}

TEST(CanFrameTest, OutOfRangeValuesSaturate) {
    auto roundTrip = [](SignalType type, double value) {
        return decodeFrame(encodeSignal({type, value, 0}, 0)).frame->signal.value;
    };
    EXPECT_DOUBLE_EQ(roundTrip(SignalType::VehicleSpeed, -5.0), 0.0);     // unsigned: no negatives
    EXPECT_NEAR(roundTrip(SignalType::VehicleSpeed, 1e6), 655.35, 1e-9);  // max raw 65535
    EXPECT_NEAR(roundTrip(SignalType::BatteryTemp, -1e6), -3276.8, 1e-9);
    EXPECT_NEAR(roundTrip(SignalType::BatteryTemp, 1e6), 3276.7, 1e-9);
    EXPECT_DOUBLE_EQ(roundTrip(SignalType::EngineRpm, std::numeric_limits<double>::quiet_NaN()), 0.0);
}

TEST(CanFrameTest, CorruptedFrameIsRejected) {
    const CanFrame good = encodeSignal({SignalType::EngineRpm, 3000.0, 555}, 9);
    for (std::size_t byte = 0; byte < 8; ++byte) {
        CanFrame bad = good;
        bad.data[byte] ^= 0x01;
        EXPECT_EQ(decodeFrame(bad).error, DecodeError::BadChecksum) << "byte " << byte;
        EXPECT_FALSE(decodeFrame(bad).frame);
    }
}

TEST(CanFrameTest, CrcCoversTheId) {
    // The same payload under another valid id must not be accepted: a frame
    // routed to the wrong signal would otherwise look fine.
    CanFrame frame = encodeSignal({SignalType::VehicleSpeed, 50.0, 0}, 0);
    frame.id = kCanIdEngineRpm;
    EXPECT_EQ(decodeFrame(frame).error, DecodeError::BadChecksum);
}

TEST(CanFrameTest, UnknownIdAndWrongLengthAreRejected) {
    CanFrame frame = encodeSignal({SignalType::VehicleSpeed, 50.0, 0}, 0);
    CanFrame unknown = frame;
    unknown.id = 0x7FF;
    EXPECT_EQ(decodeFrame(unknown).error, DecodeError::UnknownId);

    CanFrame shortFrame = frame;
    shortFrame.dlc = 4;
    EXPECT_EQ(decodeFrame(shortFrame).error, DecodeError::WrongLength);
}

TEST(CanFrameTest, TimestampKeepsLow32Bits) {
    const std::int64_t timestamp = (std::int64_t{5} << 32) + 1234;
    const DecodeResult result = decodeFrame(encodeSignal({SignalType::BatteryTemp, 30.0, timestamp}, 0));
    EXPECT_EQ(result.frame->timestampUs32, 1234u);
}

TEST(CanFrameTest, ElapsedTimeSurvivesTimestampWrap) {
    EXPECT_EQ(elapsedUs32(100, 350), 250u);
    EXPECT_EQ(elapsedUs32(0xFFFFFF00u, 0x00000010u), 0x110u);  // wrapped past 2^32
    EXPECT_EQ(elapsedUs32(7, 7), 0u);
}

TEST(CanFrameTest, DescribeErrors) {
    EXPECT_STREQ(describe(DecodeError::None), "ok");
    EXPECT_STREQ(describe(DecodeError::BadChecksum), "bad checksum");
    EXPECT_STREQ(describe(DecodeError::UnknownId), "unknown CAN id");
    EXPECT_STREQ(describe(DecodeError::WrongLength), "wrong length");
}

TEST(SignalNameTest, NamesRoundTrip) {
    for (SignalType type : kAllSignalTypes) {
        EXPECT_EQ(signalTypeFromName(signalName(type)), type);
        EXPECT_STRNE(signalUnit(type), "");
    }
    EXPECT_FALSE(signalTypeFromName("fuel_level"));
}

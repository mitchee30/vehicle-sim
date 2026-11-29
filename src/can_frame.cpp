#include "can_frame.h"

#include <cmath>
#include <limits>

namespace vsim {

std::uint32_t canIdFor(SignalType type) {
    switch (type) {
        case SignalType::VehicleSpeed: return kCanIdVehicleSpeed;
        case SignalType::EngineRpm:    return kCanIdEngineRpm;
        case SignalType::BatteryTemp:  return kCanIdBatteryTemp;
    }
    return 0;
}

std::optional<SignalType> signalTypeForCanId(std::uint32_t id) {
    switch (id) {
        case kCanIdVehicleSpeed: return SignalType::VehicleSpeed;
        case kCanIdEngineRpm:    return SignalType::EngineRpm;
        case kCanIdBatteryTemp:  return SignalType::BatteryTemp;
        default:                 return std::nullopt;
    }
}

SignalEncoding encodingFor(SignalType type) {
    switch (type) {
        case SignalType::VehicleSpeed: return {0.01, false};
        case SignalType::EngineRpm:    return {0.25, false};
        case SignalType::BatteryTemp:  return {0.1, true};
    }
    return {1.0, false};
}

std::uint8_t crc8J1850(const std::uint8_t* data, std::size_t length) {
    std::uint8_t crc = 0xFF;
    for (std::size_t i = 0; i < length; ++i) {
        crc = static_cast<std::uint8_t>(crc ^ data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            // Shift left; if the bit falling off was 1, "subtract" (XOR) the polynomial.
            crc = (crc & 0x80) != 0 ? static_cast<std::uint8_t>((crc << 1) ^ 0x1D)
                                    : static_cast<std::uint8_t>(crc << 1);
        }
    }
    return static_cast<std::uint8_t>(crc ^ 0xFF);
}

namespace {

// Physical value -> 16-bit raw value, rounded to the nearest step and
// clamped to the representable range (a sensor reading past the range
// saturates instead of wrapping around to a nonsense value).
std::uint16_t toRaw(double value, SignalEncoding encoding) {
    const double lowest = encoding.isSigned ? std::numeric_limits<std::int16_t>::min() : 0.0;
    const double highest = encoding.isSigned ? std::numeric_limits<std::int16_t>::max()
                                             : std::numeric_limits<std::uint16_t>::max();
    double scaled = std::isnan(value) ? 0.0 : std::round(value / encoding.factor);
    if (scaled < lowest) scaled = lowest;
    if (scaled > highest) scaled = highest;
    if (encoding.isSigned) {
        // Two's complement: the int16 bit pattern stored in a uint16.
        return static_cast<std::uint16_t>(static_cast<std::int16_t>(scaled));
    }
    return static_cast<std::uint16_t>(scaled);
}

double fromRaw(std::uint16_t raw, SignalEncoding encoding) {
    const double integer = encoding.isSigned ? static_cast<double>(static_cast<std::int16_t>(raw))
                                             : static_cast<double>(raw);
    return integer * encoding.factor;
}

// The bytes the CRC protects: the CAN id plus every data byte except the CRC itself.
std::uint8_t frameCrc(const CanFrame& frame) {
    const std::uint8_t bytes[] = {
        static_cast<std::uint8_t>(frame.id & 0xFF), static_cast<std::uint8_t>((frame.id >> 8) & 0xFF),
        frame.data[0], frame.data[1], frame.data[2],
        frame.data[4], frame.data[5], frame.data[6], frame.data[7],
    };
    return crc8J1850(bytes, sizeof bytes);
}

}  // namespace

CanFrame encodeSignal(const VehicleSignal& signal, std::uint8_t counter) {
    CanFrame frame;
    frame.id = canIdFor(signal.type);
    frame.dlc = kFrameLength;

    const std::uint16_t raw = toRaw(signal.value, encodingFor(signal.type));
    frame.data[0] = static_cast<std::uint8_t>(raw & 0xFF);         // low byte first (little-endian)
    frame.data[1] = static_cast<std::uint8_t>((raw >> 8) & 0xFF);
    frame.data[2] = counter;

    const auto ts = static_cast<std::uint32_t>(signal.timestampUs);  // keep the low 32 bits
    frame.data[4] = static_cast<std::uint8_t>(ts & 0xFF);
    frame.data[5] = static_cast<std::uint8_t>((ts >> 8) & 0xFF);
    frame.data[6] = static_cast<std::uint8_t>((ts >> 16) & 0xFF);
    frame.data[7] = static_cast<std::uint8_t>((ts >> 24) & 0xFF);

    frame.data[3] = frameCrc(frame);  // last: covers everything above
    return frame;
}

DecodeResult decodeFrame(const CanFrame& frame) {
    DecodeResult result;
    const std::optional<SignalType> type = signalTypeForCanId(frame.id);
    if (!type) {
        result.error = DecodeError::UnknownId;
        return result;
    }
    if (frame.dlc != kFrameLength) {
        result.error = DecodeError::WrongLength;
        return result;
    }
    if (frame.data[3] != frameCrc(frame)) {
        result.error = DecodeError::BadChecksum;
        return result;
    }

    const auto raw = static_cast<std::uint16_t>(frame.data[0] | (frame.data[1] << 8));
    const std::uint32_t ts = static_cast<std::uint32_t>(frame.data[4]) |
                             (static_cast<std::uint32_t>(frame.data[5]) << 8) |
                             (static_cast<std::uint32_t>(frame.data[6]) << 16) |
                             (static_cast<std::uint32_t>(frame.data[7]) << 24);

    DecodedFrame decoded;
    decoded.signal.type = *type;
    decoded.signal.value = fromRaw(raw, encodingFor(*type));
    decoded.signal.timestampUs = ts;
    decoded.counter = frame.data[2];
    decoded.timestampUs32 = ts;
    result.frame = decoded;
    return result;
}

const char* describe(DecodeError error) {
    switch (error) {
        case DecodeError::None:        return "ok";
        case DecodeError::WrongLength: return "wrong length";
        case DecodeError::UnknownId:   return "unknown CAN id";
        case DecodeError::BadChecksum: return "bad checksum";
    }
    return "?";
}

}  // namespace vsim

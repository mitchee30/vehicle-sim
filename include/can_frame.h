#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "vehicle_signal.h"

namespace vsim {

// A classic CAN data frame: an 11-bit identifier and up to 8 data bytes.
struct CanFrame {
    std::uint32_t id = 0;
    std::uint8_t dlc = 0;  // data length code: how many of the 8 bytes are used
    std::array<std::uint8_t, 8> data{};
};

// One CAN identifier per signal. On a real bus the identifier is also the
// priority: when two nodes transmit at once, the lower ID wins arbitration.
constexpr std::uint32_t kCanIdVehicleSpeed = 0x100;
constexpr std::uint32_t kCanIdEngineRpm = 0x101;
constexpr std::uint32_t kCanIdBatteryTemp = 0x102;

std::uint32_t canIdFor(SignalType type);
std::optional<SignalType> signalTypeForCanId(std::uint32_t id);

// How a physical value is stored as a 16-bit integer ("raw = value / factor"),
// the same idea as a signal definition in a DBC file:
//
//   vehicle_speed  unsigned, 0.01 km/h per bit  ->  0 .. 655.35 km/h
//   engine_rpm     unsigned, 0.25 rpm per bit   ->  0 .. 16383.75 rpm
//   battery_temp   signed,   0.1 C per bit      ->  -3276.8 .. 3276.7 C
struct SignalEncoding {
    double factor;
    bool isSigned;
};
SignalEncoding encodingFor(SignalType type);

// Frame layout (multi-byte fields little-endian, "Intel" byte order):
//
//   byte 0-1  value as a scaled integer (see above)
//   byte 2    rolling counter: +1 for every frame a sensor sends, wraps at
//             255. A gap tells the receiver frames were lost.
//   byte 3    CRC-8 (SAE J1850) over the CAN id and bytes 0-2 and 4-7. A
//             mismatch tells the receiver the frame was corrupted.
//   byte 4-7  sender timestamp, microseconds (low 32 bits, wraps every
//             ~71 minutes); used to measure end-to-end latency.
//
// The counter + CRC pair is the same protection AUTOSAR "E2E" profiles add
// to safety-relevant CAN signals.
constexpr std::uint8_t kFrameLength = 8;

CanFrame encodeSignal(const VehicleSignal& signal, std::uint8_t counter);

enum class DecodeError { None, WrongLength, UnknownId, BadChecksum };
const char* describe(DecodeError error);

struct DecodedFrame {
    VehicleSignal signal;          // timestampUs holds the low 32 bits only
    std::uint8_t counter = 0;
    std::uint32_t timestampUs32 = 0;
};

struct DecodeResult {
    std::optional<DecodedFrame> frame;  // set when error == None
    DecodeError error = DecodeError::None;
};

DecodeResult decodeFrame(const CanFrame& frame);

// CRC-8/SAE-J1850: polynomial 0x1D, initial value 0xFF, final XOR 0xFF.
// (Check value: the CRC of the ASCII bytes "123456789" is 0x4B.)
std::uint8_t crc8J1850(const std::uint8_t* data, std::size_t length);

// Microseconds from `from` to `to` for 32-bit timestamps that wrap around.
// Unsigned subtraction is modulo 2^32, so this stays correct across the wrap
// (as long as the real difference is under ~71 minutes).
constexpr std::uint32_t elapsedUs32(std::uint32_t from, std::uint32_t to) { return to - from; }

}  // namespace vsim

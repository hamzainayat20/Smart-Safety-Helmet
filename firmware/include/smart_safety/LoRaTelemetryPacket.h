#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace smart_safety {

// Compact, fixed-size Board A -> Board B telemetry. This packet carries one
// complete 2-second model-input window; it is not a fall decision. The cloud
// XGBoost model remains responsible for classifying the nine features.
//
// Multi-byte integers are encoded big-endian. Missing optional measurements
// use their all-ones sentinel and MUST also have their validity flag cleared.
inline constexpr std::size_t kLoRaTelemetryPacketBytes = 80;
inline constexpr std::uint8_t kLoRaTelemetryProtocolVersion = 1;
inline constexpr std::uint8_t kLoRaTelemetryPacketType = 1;
inline constexpr std::uint16_t kLoRaMissingUnsigned16 = 0xFFFFu;
inline constexpr std::int16_t kLoRaMissingSigned16 =
    static_cast<std::int16_t>(-32768);
inline constexpr std::int32_t kLoRaMissingSigned32 =
    static_cast<std::int32_t>(0x80000000u);

enum LoRaTelemetryFlag : std::uint16_t {
  kLoRaTimeValid = 1u << 0,
  kLoRaGpsValid = 1u << 1,
  kLoRaTemperatureValid = 1u << 2,
  kLoRaHumidityValid = 1u << 3,
  kLoRaMq7RawValid = 1u << 4,
  kLoRaMq135RawValid = 1u << 5,
  kLoRaMq7CalibratedValueValid = 1u << 6,
  kLoRaMq135CalibratedValueValid = 1u << 7,
  kLoRaFallFeaturesValid = 1u << 8,
  kLoRaBatteryValid = 1u << 9,
  kLoRaRetransmission = 1u << 10,
  kLoRaGasWarmingUp = 1u << 11,  // MQ heaters still settling after boot
};

enum class LoRaPacketReason : std::uint8_t {
  kScheduledTelemetry = 0,
  kLocalFallBackup = 1,
  kGasOrHeatBackup = 2,
  kRetry = 3,
};

// Feature scale and order are part of protocol version 1:
//   acc_mean, acc_std, acc_min, acc_max: g * 1000
//   gyro_mean, gyro_std, gyro_max:       deg/s * 10
//   jerk_mean, jerk_max:                 g/s * 10
struct LoRaTelemetryPacket {
  std::uint16_t flags{0};
  std::uint16_t helmetNumber{0};
  std::uint32_t sessionId{0};
  std::uint32_t sequence{0};
  // UTC seconds when kLoRaTimeValid is set. Without it, seconds since the
  // helmet booted: only good for ordering and age within one session.
  std::uint32_t deviceTimestampSeconds{0};
  std::uint8_t localFallStatus{0};
  std::uint16_t sensorFaultBitmap{0};
  std::uint8_t gpsSatellites{0};
  std::uint16_t gpsFixAgeSeconds{kLoRaMissingUnsigned16};
  std::int32_t latitudeE7{kLoRaMissingSigned32};
  std::int32_t longitudeE7{kLoRaMissingSigned32};
  std::int16_t temperatureCentiC{kLoRaMissingSigned16};
  std::uint16_t humidityCentiPct{kLoRaMissingUnsigned16};
  std::uint16_t mq7Raw{kLoRaMissingUnsigned16};
  std::uint16_t mq135Raw{kLoRaMissingUnsigned16};
  // Gas-specific calibrated estimates, scaled by 10. A validity flag and the
  // selected calibration curve are required before either value may be used.
  std::uint16_t mq7CalibratedTenths{kLoRaMissingUnsigned16};
  std::uint16_t mq135CalibratedTenths{kLoRaMissingUnsigned16};
  std::array<std::uint16_t, 9> fallFeaturesScaled{};
  std::uint16_t batteryMillivolts{kLoRaMissingUnsigned16};
  std::uint8_t samplingRateHz{50};
  std::uint8_t windowSamples{100};
  std::uint8_t windowStrideSamples{25};
  LoRaPacketReason reason{LoRaPacketReason::kScheduledTelemetry};
  // Reserved for the first 8 bytes of HMAC-SHA256. Encoding does not calculate
  // or verify it; authentication is deliberately handled by the secure link
  // layer in a later integration step.
  std::array<std::uint8_t, 8> authenticationTag{};
};

using LoRaTelemetryBytes =
    std::array<std::uint8_t, kLoRaTelemetryPacketBytes>;

LoRaTelemetryBytes encodeLoRaTelemetryPacket(
    const LoRaTelemetryPacket& packet);

// Validates magic, protocol/type, reserved flag bits, and CRC-16. It does not
// authenticate authenticationTag.
std::optional<LoRaTelemetryPacket> decodeLoRaTelemetryPacket(
    const std::uint8_t* bytes, std::size_t size);

std::uint16_t loRaTelemetryCrc16(const std::uint8_t* bytes,
                                std::size_t size);

}  // namespace smart_safety

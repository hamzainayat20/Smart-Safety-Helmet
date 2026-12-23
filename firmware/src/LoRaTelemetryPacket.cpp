#include "smart_safety/LoRaTelemetryPacket.h"

#include <algorithm>

namespace smart_safety {
namespace {

constexpr std::uint8_t kMagic0 = 'S';
constexpr std::uint8_t kMagic1 = 'H';
constexpr std::size_t kCrcOffset = 70;
constexpr std::size_t kAuthenticationTagOffset = 72;
constexpr std::uint16_t kKnownFlags =
    kLoRaTimeValid | kLoRaGpsValid | kLoRaTemperatureValid |
    kLoRaHumidityValid | kLoRaMq7RawValid | kLoRaMq135RawValid |
    kLoRaMq7CalibratedValueValid | kLoRaMq135CalibratedValueValid |
    kLoRaFallFeaturesValid | kLoRaBatteryValid | kLoRaRetransmission |
    kLoRaGasWarmingUp;

void putU16(LoRaTelemetryBytes& out, std::size_t offset,
            std::uint16_t value) {
  out[offset] = static_cast<std::uint8_t>(value >> 8);
  out[offset + 1] = static_cast<std::uint8_t>(value);
}

void putU32(LoRaTelemetryBytes& out, std::size_t offset,
            std::uint32_t value) {
  out[offset] = static_cast<std::uint8_t>(value >> 24);
  out[offset + 1] = static_cast<std::uint8_t>(value >> 16);
  out[offset + 2] = static_cast<std::uint8_t>(value >> 8);
  out[offset + 3] = static_cast<std::uint8_t>(value);
}

std::uint16_t getU16(const std::uint8_t* in, std::size_t offset) {
  return static_cast<std::uint16_t>(
      (static_cast<std::uint16_t>(in[offset]) << 8) | in[offset + 1]);
}

std::uint32_t getU32(const std::uint8_t* in, std::size_t offset) {
  return (static_cast<std::uint32_t>(in[offset]) << 24) |
         (static_cast<std::uint32_t>(in[offset + 1]) << 16) |
         (static_cast<std::uint32_t>(in[offset + 2]) << 8) |
         static_cast<std::uint32_t>(in[offset + 3]);
}

}  // namespace

std::uint16_t loRaTelemetryCrc16(const std::uint8_t* bytes,
                                std::size_t size) {
  std::uint16_t crc = 0xFFFFu;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= static_cast<std::uint16_t>(bytes[i]) << 8;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x8000u) != 0
                ? static_cast<std::uint16_t>((crc << 1) ^ 0x1021u)
                : static_cast<std::uint16_t>(crc << 1);
    }
  }
  return crc;
}

LoRaTelemetryBytes encodeLoRaTelemetryPacket(
    const LoRaTelemetryPacket& packet) {
  LoRaTelemetryBytes out{};
  out[0] = kMagic0;
  out[1] = kMagic1;
  out[2] = kLoRaTelemetryProtocolVersion;
  out[3] = kLoRaTelemetryPacketType;
  putU16(out, 4, packet.flags & kKnownFlags);
  putU16(out, 6, packet.helmetNumber);
  putU32(out, 8, packet.sessionId);
  putU32(out, 12, packet.sequence);
  putU32(out, 16, packet.deviceTimestampSeconds);
  out[20] = packet.localFallStatus;
  putU16(out, 21, packet.sensorFaultBitmap);
  out[23] = packet.gpsSatellites;
  putU16(out, 24, packet.gpsFixAgeSeconds);
  putU32(out, 26, static_cast<std::uint32_t>(packet.latitudeE7));
  putU32(out, 30, static_cast<std::uint32_t>(packet.longitudeE7));
  putU16(out, 34, static_cast<std::uint16_t>(packet.temperatureCentiC));
  putU16(out, 36, packet.humidityCentiPct);
  putU16(out, 38, packet.mq7Raw);
  putU16(out, 40, packet.mq135Raw);
  putU16(out, 42, packet.mq7CalibratedTenths);
  putU16(out, 44, packet.mq135CalibratedTenths);
  for (std::size_t i = 0; i < packet.fallFeaturesScaled.size(); ++i) {
    putU16(out, 46 + i * 2, packet.fallFeaturesScaled[i]);
  }
  putU16(out, 64, packet.batteryMillivolts);
  out[66] = packet.samplingRateHz;
  out[67] = packet.windowSamples;
  out[68] = packet.windowStrideSamples;
  out[69] = static_cast<std::uint8_t>(packet.reason);
  putU16(out, kCrcOffset, loRaTelemetryCrc16(out.data(), kCrcOffset));
  std::copy(packet.authenticationTag.begin(), packet.authenticationTag.end(),
            out.begin() + kAuthenticationTagOffset);
  return out;
}

std::optional<LoRaTelemetryPacket> decodeLoRaTelemetryPacket(
    const std::uint8_t* bytes, std::size_t size) {
  if (bytes == nullptr || size != kLoRaTelemetryPacketBytes ||
      bytes[0] != kMagic0 || bytes[1] != kMagic1 ||
      bytes[2] != kLoRaTelemetryProtocolVersion ||
      bytes[3] != kLoRaTelemetryPacketType ||
      getU16(bytes, kCrcOffset) != loRaTelemetryCrc16(bytes, kCrcOffset)) {
    return std::nullopt;
  }

  LoRaTelemetryPacket packet;
  packet.flags = getU16(bytes, 4);
  if ((packet.flags & static_cast<std::uint16_t>(~kKnownFlags)) != 0) {
    return std::nullopt;
  }
  packet.helmetNumber = getU16(bytes, 6);
  packet.sessionId = getU32(bytes, 8);
  packet.sequence = getU32(bytes, 12);
  packet.deviceTimestampSeconds = getU32(bytes, 16);
  packet.localFallStatus = bytes[20];
  packet.sensorFaultBitmap = getU16(bytes, 21);
  packet.gpsSatellites = bytes[23];
  packet.gpsFixAgeSeconds = getU16(bytes, 24);
  packet.latitudeE7 = static_cast<std::int32_t>(getU32(bytes, 26));
  packet.longitudeE7 = static_cast<std::int32_t>(getU32(bytes, 30));
  packet.temperatureCentiC = static_cast<std::int16_t>(getU16(bytes, 34));
  packet.humidityCentiPct = getU16(bytes, 36);
  packet.mq7Raw = getU16(bytes, 38);
  packet.mq135Raw = getU16(bytes, 40);
  packet.mq7CalibratedTenths = getU16(bytes, 42);
  packet.mq135CalibratedTenths = getU16(bytes, 44);
  for (std::size_t i = 0; i < packet.fallFeaturesScaled.size(); ++i) {
    packet.fallFeaturesScaled[i] = getU16(bytes, 46 + i * 2);
  }
  packet.batteryMillivolts = getU16(bytes, 64);
  packet.samplingRateHz = bytes[66];
  packet.windowSamples = bytes[67];
  packet.windowStrideSamples = bytes[68];
  packet.reason = static_cast<LoRaPacketReason>(bytes[69]);
  std::copy(bytes + kAuthenticationTagOffset,
            bytes + kLoRaTelemetryPacketBytes,
            packet.authenticationTag.begin());
  return packet;
}

}  // namespace smart_safety

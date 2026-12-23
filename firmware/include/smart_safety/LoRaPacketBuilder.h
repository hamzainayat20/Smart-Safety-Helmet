#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "smart_safety/LoRaTelemetryPacket.h"
#include "smart_safety/SensorTypes.h"

namespace smart_safety {

struct LoRaGpsReading {
  bool hasFix{false};  // a valid and fresh position; otherwise nothing is sent
  double latitude{0};
  double longitude{0};
  std::uint32_t fixAgeMs{0};
  std::uint8_t satellites{0};
};

struct LoRaPacketTime {
  std::uint32_t uptimeMs{0};
  std::optional<std::uint64_t> utcMs;  // only when the clock is synchronized
};

// Builds a packet from real measurements only; anything absent stays absent.
// The caller assigns helmet, session and sequence.
LoRaTelemetryPacket buildLoRaTelemetryPacket(const SensorSnapshot& snapshot,
                                             const LoRaGpsReading& gps,
                                             const LoRaPacketTime& time);

// Possible-fall evidence, kept longest in the offline queue. This only sets
// storage priority: the fall decision stays with the cloud model.
bool isPossibleFall(const LoRaTelemetryPacket& packet);

// "helmet001" -> 1. Absent when the ID does not end in a number 1-65535.
std::optional<std::uint16_t> helmetNumberFromId(const std::string& helmetId);

}  // namespace smart_safety

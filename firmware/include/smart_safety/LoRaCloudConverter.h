#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "smart_safety/LoRaTelemetryPacket.h"
#include "smart_safety/SensorTypes.h"

namespace smart_safety {

// Rebuilds the measurements carried by a packet. deviceTimestampMs is the UTC
// time of the packet. The packet does not carry the exact end of the fall
// window (at most about 2 s earlier), so the packet time stands in for it.
SensorSnapshot snapshotFromLoRaPacket(const LoRaTelemetryPacket& packet,
                                      std::uint64_t deviceTimestampMs);

// Deterministic, so a packet delivered twice gets the same cloud event.
std::string loRaEventId(const std::string& helmetId,
                        const LoRaTelemetryPacket& packet);

// Schema 2.0 ingestion JSON marked transport=lora.
std::optional<std::string> loRaPacketToIngestionJson(
    const LoRaTelemetryPacket& packet, const std::string& helmetId,
    std::uint64_t deviceTimestampMs);

// Same formula as the DHT library that the helmet uses over Wi-Fi.
double heatIndexC(double temperatureC, double humidityPct);

}  // namespace smart_safety

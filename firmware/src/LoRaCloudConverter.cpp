#include "smart_safety/LoRaCloudConverter.h"

#include <cmath>
#include <cstdio>

#include "smart_safety/FirmwareConfig.h"
#include "smart_safety/TelemetryBuilder.h"

namespace smart_safety {

double heatIndexC(double temperatureC, double humidityPct) {
  const double t = temperatureC * 1.8 + 32.0;
  const double h = humidityPct;
  double hi = 0.5 * (t + 61.0 + (t - 68.0) * 1.2 + h * 0.094);
  if (hi > 79.0) {
    hi = -42.379 + 2.04901523 * t + 10.14333127 * h - 0.22475541 * t * h -
         0.00683783 * t * t - 0.05481717 * h * h + 0.00122874 * t * t * h +
         0.00085282 * t * h * h - 0.00000199 * t * t * h * h;
    if (h < 13.0 && t >= 80.0 && t <= 112.0) {
      hi -= (13.0 - h) * 0.25 * std::sqrt((17.0 - std::fabs(t - 95.0)) / 17.0);
    } else if (h > 85.0 && t >= 80.0 && t <= 87.0) {
      hi += (h - 85.0) * 0.1 * ((87.0 - t) * 0.2);
    }
  }
  return (hi - 32.0) * 0.55555;  // the DHT library's constant
}

SensorSnapshot snapshotFromLoRaPacket(const LoRaTelemetryPacket& packet,
                                      std::uint64_t deviceTimestampMs) {
  const auto has = [&](std::uint16_t flag) {
    return (packet.flags & flag) != 0;
  };
  SensorSnapshot snapshot;
  snapshot.viaLoRa = true;
  snapshot.gasWarmingUp = has(kLoRaGasWarmingUp);
  snapshot.fallStatus = static_cast<FallStatus>(packet.localFallStatus);
  if (has(kLoRaTemperatureValid) && has(kLoRaHumidityValid)) {
    snapshot.temperatureC = packet.temperatureCentiC / 100.0;
    snapshot.humidityPct = packet.humidityCentiPct / 100.0;
    snapshot.heatIndexC =
        heatIndexC(*snapshot.temperatureC, *snapshot.humidityPct);
  }
  if (has(kLoRaMq7RawValid)) snapshot.mq7Raw = packet.mq7Raw;
  if (has(kLoRaMq135RawValid)) snapshot.mq135Raw = packet.mq135Raw;
  if (has(kLoRaFallFeaturesValid)) {
    const auto& f = packet.fallFeaturesScaled;
    snapshot.fallWindow = FallWindowEvidence{
        FallFeatures{f[0] / 1000.0, f[1] / 1000.0, f[2] / 1000.0,
                     f[3] / 1000.0, f[4] / 10.0, f[5] / 10.0, f[6] / 10.0,
                     f[7] / 10.0, f[8] / 10.0},
        deviceTimestampMs};
  }
  if (has(kLoRaGpsValid)) {
    const std::uint64_t ageMs = packet.gpsFixAgeSeconds * std::uint64_t{1000};
    snapshot.location = GpsPosition{
        packet.latitudeE7 / 1.0e7, packet.longitudeE7 / 1.0e7,
        deviceTimestampMs > ageMs ? deviceTimestampMs - ageMs : 0};
  }
  // A complete window proves the MPU works; otherwise trust the helmet's flag.
  snapshot.mpuFailedOnHelmet =
      !has(kLoRaFallFeaturesValid) &&
      (packet.sensorFaultBitmap &
       (1u << static_cast<unsigned>(SensorFault::kMpuReadFailed))) != 0;
  return snapshot;
}

std::string loRaEventId(const std::string& helmetId,
                        const LoRaTelemetryPacket& packet) {
  char suffix[32]{};
  std::snprintf(suffix, sizeof(suffix), "_lora_%08lx_%lu",
                static_cast<unsigned long>(packet.sessionId),
                static_cast<unsigned long>(packet.sequence));
  return helmetId + suffix;
}

std::optional<std::string> loRaPacketToIngestionJson(
    const LoRaTelemetryPacket& packet, const std::string& helmetId,
    std::uint64_t deviceTimestampMs) {
  const TelemetryMetadata metadata{loRaEventId(helmetId, packet), helmetId,
                                   deviceTimestampMs, true,
                                   config::kFirmwareVersion};
  return TelemetryBuilder()
      .buildIngestion(metadata,
                      snapshotFromLoRaPacket(packet, deviceTimestampMs))
      .json;
}

}  // namespace smart_safety

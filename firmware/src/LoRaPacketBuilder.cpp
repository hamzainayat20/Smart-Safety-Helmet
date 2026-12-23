#include "smart_safety/LoRaPacketBuilder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "smart_safety/FallDetectionEngine.h"

namespace smart_safety {
namespace {

std::optional<std::uint16_t> scaleUnsigned16(double value, double scale) {
  if (!std::isfinite(value) || value < 0) return std::nullopt;
  const double scaled = std::round(value * scale);
  if (scaled >= kLoRaMissingUnsigned16) return std::nullopt;
  return static_cast<std::uint16_t>(scaled);
}

bool encodeFallFeatures(const FallFeatures& features,
                        std::array<std::uint16_t, 9>& output) {
  const std::array<std::optional<std::uint16_t>, 9> scaled = {
      scaleUnsigned16(features.accMean, 1000.0),
      scaleUnsigned16(features.accStd, 1000.0),
      scaleUnsigned16(features.accMin, 1000.0),
      scaleUnsigned16(features.accMax, 1000.0),
      scaleUnsigned16(features.gyroMean, 10.0),
      scaleUnsigned16(features.gyroStd, 10.0),
      scaleUnsigned16(features.gyroMax, 10.0),
      scaleUnsigned16(features.jerkMean, 10.0),
      scaleUnsigned16(features.jerkMax, 10.0),
  };
  for (const auto& value : scaled) {
    if (!value.has_value()) return false;
  }
  for (std::size_t i = 0; i < scaled.size(); ++i) output[i] = *scaled[i];
  return true;
}

constexpr std::uint16_t faultBit(SensorFault fault) {
  return static_cast<std::uint16_t>(1u << static_cast<unsigned>(fault));
}

// Bit n is SensorFault value n.
std::uint16_t faultBitmap(const SensorSnapshot& snapshot, bool gpsHasFix,
                          bool fallFeaturesValid) {
  std::uint16_t bitmap = 0;
  for (const auto& name : deriveSensorFaults(snapshot)) {
    for (unsigned bit = 0;
         bit <= static_cast<unsigned>(SensorFault::kBatteryUnavailable);
         ++bit) {
      if (name == sensorFaultName(static_cast<SensorFault>(bit))) {
        bitmap |= static_cast<std::uint16_t>(1u << bit);
      }
    }
  }
  if (gpsHasFix) {
    bitmap &= static_cast<std::uint16_t>(
        ~faultBit(SensorFault::kGpsUnavailable));
  }
  // deriveSensorFaults() also wants a UTC window time; the features are real.
  if (fallFeaturesValid) {
    bitmap &= static_cast<std::uint16_t>(
        ~faultBit(SensorFault::kFallWindowUnavailable));
  }
  return bitmap;
}

}  // namespace

LoRaTelemetryPacket buildLoRaTelemetryPacket(const SensorSnapshot& snapshot,
                                             const LoRaGpsReading& gps,
                                             const LoRaPacketTime& time) {
  LoRaTelemetryPacket packet;
  if (time.utcMs.has_value()) {
    packet.deviceTimestampSeconds =
        static_cast<std::uint32_t>(*time.utcMs / 1000u);
    packet.flags |= kLoRaTimeValid;
  } else {
    packet.deviceTimestampSeconds = time.uptimeMs / 1000u;
  }
  if (snapshot.gasWarmingUp) packet.flags |= kLoRaGasWarmingUp;
  packet.localFallStatus = static_cast<std::uint8_t>(snapshot.fallStatus);

  if (snapshot.temperatureC.has_value()) {
    const double scaled = std::round(*snapshot.temperatureC * 100.0);
    if (scaled > std::numeric_limits<std::int16_t>::min() &&
        scaled <= std::numeric_limits<std::int16_t>::max()) {
      packet.temperatureCentiC = static_cast<std::int16_t>(scaled);
      packet.flags |= kLoRaTemperatureValid;
    }
  }
  if (snapshot.humidityPct.has_value()) {
    const auto scaled = scaleUnsigned16(*snapshot.humidityPct, 100.0);
    if (scaled.has_value()) {
      packet.humidityCentiPct = *scaled;
      packet.flags |= kLoRaHumidityValid;
    }
  }
  if (snapshot.mq7Raw.has_value()) {
    packet.mq7Raw = static_cast<std::uint16_t>(*snapshot.mq7Raw);
    packet.flags |= kLoRaMq7RawValid;
  }
  if (snapshot.mq135Raw.has_value()) {
    packet.mq135Raw = static_cast<std::uint16_t>(*snapshot.mq135Raw);
    packet.flags |= kLoRaMq135RawValid;
  }
  // Calibrated gas fields stay unset until real calibration values exist.

  if (snapshot.fallWindow.has_value() &&
      encodeFallFeatures(snapshot.fallWindow->features,
                         packet.fallFeaturesScaled)) {
    packet.flags |= kLoRaFallFeaturesValid;
  }

  packet.gpsSatellites = gps.satellites;
  if (gps.hasFix) {
    packet.latitudeE7 =
        static_cast<std::int32_t>(std::llround(gps.latitude * 1.0e7));
    packet.longitudeE7 =
        static_cast<std::int32_t>(std::llround(gps.longitude * 1.0e7));
    packet.gpsFixAgeSeconds = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(gps.fixAgeMs / 1000u,
                                kLoRaMissingUnsigned16 - 1u));
    packet.flags |= kLoRaGpsValid;
  }
  packet.sensorFaultBitmap =
      faultBitmap(snapshot, gps.hasFix,
                  (packet.flags & kLoRaFallFeaturesValid) != 0);
  return packet;
}

bool isPossibleFall(const LoRaTelemetryPacket& packet) {
  const auto status = static_cast<FallStatus>(packet.localFallStatus);
  if (status == FallStatus::kImpactDetected ||
      status == FallStatus::kStillnessCandidate ||
      status == FallStatus::kConfirmed || status == FallStatus::kCooldown) {
    return true;
  }
  constexpr std::size_t kAccMaxIndex = 3;
  return (packet.flags & kLoRaFallFeaturesValid) != 0 &&
         packet.fallFeaturesScaled[kAccMaxIndex] >=
             FallDetectionConfig{}.impactThresholdG * 1000.0;
}

std::optional<std::uint16_t> helmetNumberFromId(const std::string& helmetId) {
  std::size_t start = helmetId.size();
  while (start > 0 && helmetId[start - 1] >= '0' && helmetId[start - 1] <= '9') {
    --start;
  }
  std::uint32_t number = 0;
  for (std::size_t i = start; i < helmetId.size(); ++i) {
    number = number * 10u + static_cast<std::uint32_t>(helmetId[i] - '0');
    if (number > 0xFFFFu) return std::nullopt;
  }
  if (number == 0) return std::nullopt;
  return static_cast<std::uint16_t>(number);
}

}  // namespace smart_safety

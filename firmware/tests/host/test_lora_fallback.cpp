#include <cstdlib>
#include <iostream>

#include "smart_safety/LoRaPacketBuilder.h"
#include "smart_safety/TransportSelector.h"

using namespace smart_safety;

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

bool hasFault(const LoRaTelemetryPacket& packet, SensorFault fault) {
  return (packet.sensorFaultBitmap & (1u << static_cast<unsigned>(fault))) != 0;
}

void testSelector() {
  TransportSelector selector(15000, 30000);
  std::uint32_t now = 0xFFFFF000u;  // spans the millis() wrap
  selector.begin(now);
  require(!selector.update(false, now + 14999), "switched to LoRa too early");
  require(selector.update(false, now + 15000), "did not switch to LoRa");
  require(selector.mode() == TransportMode::kLoRa, "mode is not LoRa");
  now += 15000;
  require(!selector.update(true, now + 100), "returned at once");
  require(!selector.update(true, now + 29999), "returned too early");
  require(!selector.update(false, now + 30000), "relapse switched mode");
  require(!selector.update(true, now + 59999), "recovery did not restart");
  require(selector.update(true, now + 60000), "did not return to Wi-Fi");
  require(selector.mode() == TransportMode::kWifi, "mode is not Wi-Fi");

  // Wi-Fi flickering every 5 s must never reach LoRa.
  now += 60000;
  for (int i = 0; i < 1000; ++i) {
    now += 1000;
    require(!selector.update((i / 5) % 2 == 0, now), "flicker switched");
  }
}

void testBuilder() {
  // Nothing measured: nothing claimed.
  const auto empty = buildLoRaTelemetryPacket({}, {}, {12345, std::nullopt});
  require(empty.flags == kLoRaGasWarmingUp, "absent data was marked valid");
  require(empty.deviceTimestampSeconds == 12, "uptime seconds");
  require(empty.latitudeE7 == kLoRaMissingSigned32, "invented latitude");
  require(hasFault(empty, SensorFault::kMpuReadFailed) &&
              hasFault(empty, SensorFault::kDhtReadFailed) &&
              hasFault(empty, SensorFault::kMq7ReadFailed) &&
              hasFault(empty, SensorFault::kMq135ReadFailed) &&
              hasFault(empty, SensorFault::kFallWindowUnavailable) &&
              hasFault(empty, SensorFault::kGpsUnavailable),
          "absent sensors were not reported");

  SensorSnapshot snapshot;
  snapshot.gasWarmingUp = false;
  snapshot.temperatureC = 22.6;
  snapshot.humidityPct = 63.5;
  snapshot.mq7Raw = 1604;
  snapshot.mq135Raw = 142;
  snapshot.motion = MotionSample{};
  FallFeatures features{1.09, 0.002, 1.083, 1.096, 0.1, 0.06, 0.3, 0.1, 0.4};
  snapshot.fallWindow = FallWindowEvidence{features, std::nullopt};
  const LoRaGpsReading gps{true, 31.5204, -74.3587, 3000, 7};
  const auto full = buildLoRaTelemetryPacket(
      snapshot, gps, {5, std::uint64_t{1798024831862}});
  require(full.flags == (kLoRaTimeValid | kLoRaTemperatureValid |
                         kLoRaHumidityValid | kLoRaMq7RawValid |
                         kLoRaMq135RawValid | kLoRaFallFeaturesValid |
                         kLoRaGpsValid),
          "flags (calibrated gas must stay unset)");
  require(full.deviceTimestampSeconds == 1798024831u, "UTC seconds");
  require(full.temperatureCentiC == 2260 && full.humidityCentiPct == 6350 &&
              full.mq7Raw == 1604 && full.mq135Raw == 142,
          "environment values");
  const std::array<std::uint16_t, 9> expected{1090, 2, 1083, 1096, 1,
                                              1,    3, 1,    4};
  require(full.fallFeaturesScaled == expected, "feature order or scale");
  require(full.latitudeE7 == 315204000 && full.longitudeE7 == -743587000 &&
              full.gpsFixAgeSeconds == 3 && full.gpsSatellites == 7,
          "GPS values");
  require(!hasFault(full, SensorFault::kGpsUnavailable) &&
              !hasFault(full, SensorFault::kFallWindowUnavailable) &&
              !hasFault(full, SensorFault::kMpuReadFailed) &&
              hasFault(full, SensorFault::kMq7Uncalibrated),
          "faults of a healthy helmet");

  require(!isPossibleFall(full), "resting helmet marked as a possible fall");
  snapshot.fallWindow->features.accMax = 2.0;
  require(isPossibleFall(buildLoRaTelemetryPacket(snapshot, {}, {})),
          "impact window not prioritised");
  snapshot.fallWindow.reset();
  snapshot.fallStatus = FallStatus::kConfirmed;
  require(isPossibleFall(buildLoRaTelemetryPacket(snapshot, {}, {})),
          "local fall not prioritised");
}

void testHelmetNumber() {
  require(helmetNumberFromId("helmet001") == std::uint16_t{1}, "helmet001");
  require(helmetNumberFromId("helmet_12") == std::uint16_t{12}, "helmet_12");
  require(!helmetNumberFromId("UNPROVISIONED_HELMET"), "placeholder");
  require(!helmetNumberFromId("helmet000"), "zero");
  require(!helmetNumberFromId("h65536") && !helmetNumberFromId("h99999999999"),
          "too large");
  require(!helmetNumberFromId(""), "empty");
}

}  // namespace

int main() {
  testSelector();
  testBuilder();
  testHelmetNumber();
  std::cout << "LoRa fallback tests passed\n";
  return 0;
}

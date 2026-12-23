#include <cstdlib>
#include <iostream>

#include "smart_safety/LoRaTelemetryPacket.h"

using namespace smart_safety;

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

}  // namespace

int main() {
  static_assert(kLoRaTelemetryPacketBytes == 80,
                "protocol v1 must remain exactly 80 bytes");

  LoRaTelemetryPacket source;
  source.flags = kLoRaTimeValid | kLoRaGpsValid | kLoRaTemperatureValid |
                 kLoRaHumidityValid | kLoRaMq7RawValid |
                 kLoRaMq135RawValid | kLoRaFallFeaturesValid;
  source.helmetNumber = 1;
  source.sessionId = 0x10203040u;
  source.sequence = 42;
  source.deviceTimestampSeconds = 1798000000u;
  source.localFallStatus = 2;
  source.sensorFaultBitmap = 0x0123u;
  source.gpsSatellites = 7;
  source.gpsFixAgeSeconds = 3;
  source.latitudeE7 = 315201234;
  source.longitudeE7 = 743581234;
  source.temperatureCentiC = 2480;
  source.humidityCentiPct = 5790;
  source.mq7Raw = 1450;
  source.mq135Raw = 247;
  source.fallFeaturesScaled = {1102, 3, 1095, 1109, 1, 0, 13, 2, 5};
  source.authenticationTag = {1, 2, 3, 4, 5, 6, 7, 8};

  auto bytes = encodeLoRaTelemetryPacket(source);
  require(bytes.size() == 80, "encoded size changed");
  const auto decoded = decodeLoRaTelemetryPacket(bytes.data(), bytes.size());
  require(decoded.has_value(), "valid packet did not decode");
  require(decoded->helmetNumber == source.helmetNumber &&
              decoded->sessionId == source.sessionId &&
              decoded->sequence == source.sequence &&
              decoded->latitudeE7 == source.latitudeE7 &&
              decoded->longitudeE7 == source.longitudeE7 &&
              decoded->fallFeaturesScaled == source.fallFeaturesScaled &&
              decoded->authenticationTag == source.authenticationTag,
          "round-trip changed packet fields");

  bytes[46] ^= 0x01u;
  require(!decodeLoRaTelemetryPacket(bytes.data(), bytes.size()).has_value(),
          "CRC did not reject corrupted model feature");
  require(!decodeLoRaTelemetryPacket(bytes.data(), bytes.size() - 1).has_value(),
          "incorrect packet length was accepted");

  std::cout << "LoRa telemetry packet tests passed\n";
  return 0;
}

#include <cstdlib>
#include <iostream>

#include "smart_safety/GpsStatus.h"

using namespace smart_safety;

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

// The parts of the TinyGPSPlus interface that are used.
struct FakeGps {
  struct {
    bool valid{false};
    std::uint32_t ageMs{0}, count{0};
    bool isValid() const { return valid; }
    std::uint32_t age() const { return ageMs; }
    std::uint32_t value() const { return count; }
  } satellites;
  struct {
    bool valid{false};
    std::uint32_t ageMs{0};
    double latitude{0}, longitude{0};
    bool isValid() const { return valid; }
    std::uint32_t age() const { return ageMs; }
    double lat() const { return latitude; }
    double lng() const { return longitude; }
  } location;
};

}  // namespace

int main() {
  FakeGps gps;
  require(!readGpsPosition(gps, 10000).hasFix, "no position at startup");
  gps.location.valid = true;
  require(!readGpsPosition(gps, 10000).hasFix, "0,0 is never a position");
  gps.location.latitude = -33.8568;
  gps.location.longitude = -70.6483;
  gps.location.ageMs = 1200;
  gps.satellites.valid = true;
  gps.satellites.count = 6;
  auto reading = readGpsPosition(gps, 10000);
  require(reading.hasFix && reading.latitude == -33.8568 &&
              reading.longitude == -70.6483 && reading.fixAgeMs == 1200 &&
              reading.satellites == 6,
          "a fresh position is passed on with its sign and age");
  const auto packet = buildLoRaTelemetryPacket({}, reading, {1000, std::nullopt});
  require(packet.latitudeE7 == -338568000 && packet.longitudeE7 == -706483000 &&
              (packet.flags & kLoRaGpsValid) != 0,
          "packet position");
  gps.location.ageMs = 10001;
  gps.satellites.ageMs = 10001;
  reading = readGpsPosition(gps, 10000);
  require(!reading.hasFix && reading.satellites == 0, "old values are not sent");
  const auto lost = buildLoRaTelemetryPacket({}, reading, {1000, std::nullopt});
  require((lost.flags & kLoRaGpsValid) == 0 &&
              lost.latitudeE7 == kLoRaMissingSigned32 &&
              lost.longitudeE7 == kLoRaMissingSigned32,
          "a lost position leaves the sentinel");
  gps.location.ageMs = 100;
  require(readGpsPosition(gps, 10000).hasFix, "recovers by itself");

  GpsStatusMonitor monitor;
  const std::uint32_t start = 0xFFFFF000u;  // also crosses the millis() wrap
  monitor.begin(start);
  require(!monitor.update(0, false, start + 100) &&
              monitor.state() == GpsState::kSearching,
          "startup is searching");
  require(monitor.update(0, false, start + 5000) &&
              monitor.state() == GpsState::kNoData,
          "a silent module is reported");
  require(monitor.update(3, false, start + 6000) &&
              monitor.state() == GpsState::kSearching,
          "sentences without a position mean searching");
  require(monitor.update(4, true, start + 7000) &&
              monitor.state() == GpsState::kFix,
          "position found");
  require(!monitor.update(5, true, start + 8000), "no repeated change");
  require(monitor.update(6, false, start + 9000) &&
              monitor.state() == GpsState::kLost,
          "position lost");
  require(monitor.update(7, true, start + 10000) &&
              monitor.state() == GpsState::kFix,
          "position found again");
  require(monitor.update(7, false, start + 16000) &&
              monitor.state() == GpsState::kNoData,
          "unplugged after a fix");
  require(monitor.update(8, false, start + 17000) &&
              monitor.state() == GpsState::kLost,
          "searching again after reconnecting");
  std::cout << "GPS status tests passed\n";
  return 0;
}

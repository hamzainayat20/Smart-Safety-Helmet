#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "smart_safety/LoRaPacketBuilder.h"

namespace smart_safety {

// Reads the current position from a TinyGPSPlus parser, which accepts only
// sentences with a correct checksum and converts them to signed decimal
// degrees. A position older than maximumAgeMs is not current and is not sent;
// after a loss it becomes available again with the next valid sentence.
template <typename Gps>
LoRaGpsReading readGpsPosition(Gps& gps, std::uint32_t maximumAgeMs) {
  LoRaGpsReading reading;
  if (gps.satellites.isValid() && gps.satellites.age() <= maximumAgeMs) {
    reading.satellites = static_cast<std::uint8_t>(
        std::min<std::uint32_t>(gps.satellites.value(), 255));
  }
  if (!gps.location.isValid()) return reading;
  const std::uint32_t ageMs = gps.location.age();
  const double latitude = gps.location.lat();
  const double longitude = gps.location.lng();
  // 0,0 is what an empty receiver reports, never a real work site.
  if (ageMs > maximumAgeMs || std::fabs(latitude) > 90.0 ||
      std::fabs(longitude) > 180.0 || (latitude == 0.0 && longitude == 0.0)) {
    return reading;
  }
  reading.hasFix = true;
  reading.latitude = latitude;
  reading.longitude = longitude;
  reading.fixAgeMs = ageMs;
  return reading;
}

enum class GpsState : std::uint8_t {
  kSearching,  // working, no position since boot
  kNoData,     // no valid sentence from the module: wiring or power
  kFix,        // a current position
  kLost,       // had a position, searching again
};

class GpsStatusMonitor {
 public:
  explicit GpsStatusMonitor(std::uint32_t noDataAfterMs = 5000)
      : noDataAfterMs_(noDataAfterMs) {}

  void begin(std::uint32_t nowMs) { lastSentenceMs_ = nowMs; }

  // validSentences is the parser's running count. Returns true when the state
  // has changed.
  bool update(std::uint32_t validSentences, bool hasFix, std::uint32_t nowMs) {
    if (validSentences != validSentences_) {
      validSentences_ = validSentences;
      lastSentenceMs_ = nowMs;
    }
    hadFix_ = hadFix_ || hasFix;
    const bool receiving =
        static_cast<std::uint32_t>(nowMs - lastSentenceMs_) < noDataAfterMs_;
    const auto next = !receiving ? GpsState::kNoData
                      : hasFix   ? GpsState::kFix
                      : hadFix_  ? GpsState::kLost
                                 : GpsState::kSearching;
    const bool changed = next != state_;
    state_ = next;
    return changed;
  }

  GpsState state() const { return state_; }

 private:
  std::uint32_t noDataAfterMs_;
  std::uint32_t validSentences_{0};
  std::uint32_t lastSentenceMs_{0};
  bool hadFix_{false};
  GpsState state_{GpsState::kSearching};
};

}  // namespace smart_safety

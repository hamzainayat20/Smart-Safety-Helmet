#pragma once

#include <cstdint>

namespace smart_safety {

enum class TransportMode { kWifi, kLoRa };

// Chooses the helmet's transport. Wi-Fi is preferred; LoRa takes over only
// after a continuous outage and hands back only after continuous recovery, so
// a flickering network cannot make the helmet switch rapidly.
class TransportSelector {
 public:
  TransportSelector(std::uint32_t failoverAfterMs, std::uint32_t recoverAfterMs)
      : failoverAfterMs_(failoverAfterMs), recoverAfterMs_(recoverAfterMs) {}

  void begin(std::uint32_t nowMs) {
    mode_ = TransportMode::kWifi;
    disagreeingSinceMs_ = nowMs;
  }

  // Returns true when the mode changed.
  bool update(bool networkUp, std::uint32_t nowMs) {
    const bool agrees = networkUp == (mode_ == TransportMode::kWifi);
    if (agrees) {
      disagreeingSinceMs_ = nowMs;
      return false;
    }
    const std::uint32_t needed =
        mode_ == TransportMode::kWifi ? failoverAfterMs_ : recoverAfterMs_;
    if (static_cast<std::uint32_t>(nowMs - disagreeingSinceMs_) < needed) {
      return false;
    }
    mode_ = mode_ == TransportMode::kWifi ? TransportMode::kLoRa
                                          : TransportMode::kWifi;
    disagreeingSinceMs_ = nowMs;
    return true;
  }

  TransportMode mode() const { return mode_; }

 private:
  std::uint32_t failoverAfterMs_;
  std::uint32_t recoverAfterMs_;
  std::uint32_t disagreeingSinceMs_{0};
  TransportMode mode_{TransportMode::kWifi};
};

}  // namespace smart_safety

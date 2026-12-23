#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace smart_safety {

enum class LoRaPacketNovelty {
  kNewSession,  // first packet from this helmet or after a helmet restart
  kNew,
  kLate,       // not seen before, but newer packets already arrived
  kDuplicate,  // already seen: acknowledge again, never process again
  kTooOld,     // older than the window, so it cannot be proven a duplicate
};

// Board B's memory of which packets it has already handled, per helmet. It
// remembers the last 1024 sequence numbers of each helmet's current session.
// (longer than Board A's offline queue). It is held in RAM only: after a Board B restart the first packet counts as
// new, so the cloud must also de-duplicate on helmet + session + sequence.
class LoRaDuplicateFilter {
 public:
  static constexpr std::size_t kMaxHelmets = 8;
  static constexpr std::uint32_t kWindow = 1024;

  LoRaPacketNovelty classify(std::uint16_t helmetNumber,
                             std::uint32_t sessionId, std::uint32_t sequence);
  // Sequence numbers skipped so far and not (yet) received late.
  std::uint32_t missing() const { return missing_; }

 private:
  struct Entry {
    std::bitset<kWindow> seen;  // bit n = (highest - n) was received
    std::uint32_t sessionId{0};
    std::uint32_t highest{0};
    std::uint32_t first{0};    // where Board B started counting gaps
    std::uint32_t lastUse{0};  // 0 = free
    std::uint16_t helmetNumber{0};
  };
  std::array<Entry, kMaxHelmets> entries_{};
  std::uint32_t useCounter_{0};
  std::uint32_t missing_{0};
};

}  // namespace smart_safety

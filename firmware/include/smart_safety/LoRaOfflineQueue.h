#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "smart_safety/LoRaTelemetryPacket.h"

namespace smart_safety {

// Board A's RAM store of packets that Board B has not acknowledged. Contents
// are lost on reset or power loss; nothing is written to flash.
//
// When full, the oldest ordinary packet is dropped first. An important packet
// (possible fall) is dropped only if every stored packet is important, and
// never to make room for an ordinary one. Every drop is reported to the caller.
class LoRaOfflineQueue {
 public:
  static constexpr std::size_t kCapacity = 300;  // 10 minutes at 2 s

  struct Drop {
    std::uint32_t sequence{0};
    bool important{false};
  };

  // Stores the packet and returns what was dropped, if anything. The dropped
  // packet can be the new one itself.
  std::optional<Drop> push(const LoRaTelemetryPacket& packet, bool important);
  // Next to send: oldest important packet first, then oldest ordinary one.
  const LoRaTelemetryPacket* next() const;
  bool remove(std::uint32_t sequence);

  std::size_t size() const { return count_; }
  bool empty() const { return count_ == 0; }

 private:
  struct Entry {
    LoRaTelemetryPacket packet{};
    bool important{false};
  };
  void eraseAt(std::size_t index);

  std::array<Entry, kCapacity> entries_{};  // oldest first
  std::size_t count_{0};
};

}  // namespace smart_safety

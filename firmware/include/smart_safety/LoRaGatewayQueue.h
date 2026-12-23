#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "smart_safety/LoRaTelemetryPacket.h"

namespace smart_safety {

struct LoRaGatewayItem {
  LoRaTelemetryPacket packet{};
  std::uint64_t timestampMs{0};  // UTC
  bool possibleFall{false};
};

// Board B's RAM store between LoRa and the slower cloud upload.
//
// Ordinary packets are thinned to one per 5 s of helmet time, keeping the
// packet with the strongest motion window (largest acc_max) so that a fall is
// never the one left out. Possible falls skip thinning and are uploaded first;
// then the newest reading, so the app stays current while a backlog drains.
class LoRaGatewayQueue {
 public:
  static constexpr std::size_t kCapacity = 200;  // over 16 minutes
  static constexpr std::uint32_t kGroupMs = 5000;

  // False when full of data at least as important: the caller must then not
  // acknowledge the packet, so that the helmet keeps it.
  bool canAccept(bool possibleFall) const;
  void add(const LoRaGatewayItem& item, std::uint32_t nowMs);
  // Moves groups that have waited kGroupMs into the upload queue.
  void flush(std::uint32_t nowMs);

  const LoRaGatewayItem* next() const;
  void removeNext();

  std::size_t size() const { return count_; }
  std::uint32_t thinned() const { return thinned_; }

 private:
  struct Group {
    LoRaGatewayItem best{};
    std::uint32_t openedMs{0};
    bool open{false};
  };
  std::size_t nextIndex() const;
  void push(const LoRaGatewayItem& item);
  void close(Group& group);

  // Two groups: one for live packets and one for a helmet backlog.
  std::array<Group, 2> groups_{};
  std::array<LoRaGatewayItem, kCapacity> items_{};
  std::size_t count_{0};
  std::uint32_t thinned_{0};
};

}  // namespace smart_safety

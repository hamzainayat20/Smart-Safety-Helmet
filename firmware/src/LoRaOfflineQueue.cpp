#include "smart_safety/LoRaOfflineQueue.h"

#include <algorithm>

namespace smart_safety {

std::optional<LoRaOfflineQueue::Drop> LoRaOfflineQueue::push(
    const LoRaTelemetryPacket& packet, bool important) {
  std::optional<Drop> dropped;
  if (count_ == kCapacity) {
    std::size_t victim = 0;
    while (victim < count_ && entries_[victim].important) ++victim;
    if (victim == count_) {
      if (!important) return Drop{packet.sequence, false};
      victim = 0;
    }
    dropped = Drop{entries_[victim].packet.sequence,
                   entries_[victim].important};
    eraseAt(victim);
  }
  entries_[count_].packet = packet;
  entries_[count_].important = important;
  ++count_;
  return dropped;
}

const LoRaTelemetryPacket* LoRaOfflineQueue::next() const {
  if (count_ == 0) return nullptr;
  for (std::size_t i = 0; i < count_; ++i) {
    if (entries_[i].important) return &entries_[i].packet;
  }
  return &entries_[0].packet;
}

bool LoRaOfflineQueue::remove(std::uint32_t sequence) {
  for (std::size_t i = 0; i < count_; ++i) {
    if (entries_[i].packet.sequence == sequence) {
      eraseAt(i);
      return true;
    }
  }
  return false;
}

void LoRaOfflineQueue::eraseAt(std::size_t index) {
  std::move(entries_.begin() + static_cast<std::ptrdiff_t>(index) + 1,
            entries_.begin() + static_cast<std::ptrdiff_t>(count_),
            entries_.begin() + static_cast<std::ptrdiff_t>(index));
  --count_;
}

}  // namespace smart_safety

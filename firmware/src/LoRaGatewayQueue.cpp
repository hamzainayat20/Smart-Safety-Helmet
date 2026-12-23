#include "smart_safety/LoRaGatewayQueue.h"

#include <algorithm>

namespace smart_safety {
namespace {

// Motion strength of a packet; a missing window is weaker than any real one.
int strength(const LoRaTelemetryPacket& packet) {
  constexpr std::size_t kAccMaxIndex = 3;
  return (packet.flags & kLoRaFallFeaturesValid) != 0
             ? packet.fallFeaturesScaled[kAccMaxIndex]
             : -1;
}

}  // namespace

bool LoRaGatewayQueue::canAccept(bool possibleFall) const {
  // Room is kept for the two open groups.
  if (count_ + groups_.size() < kCapacity) return true;
  if (!possibleFall) return false;
  return std::any_of(items_.begin(),
                     items_.begin() + static_cast<std::ptrdiff_t>(count_),
                     [](const LoRaGatewayItem& i) { return !i.possibleFall; });
}

void LoRaGatewayQueue::add(const LoRaGatewayItem& item, std::uint32_t nowMs) {
  if (item.possibleFall) {
    push(item);
    return;
  }
  Group* target = nullptr;
  for (auto& group : groups_) {
    if (group.open &&
        group.best.timestampMs / kGroupMs == item.timestampMs / kGroupMs) {
      ++thinned_;
      if (strength(item.packet) > strength(group.best.packet)) {
        group.best = item;
      }
      return;
    }
    if (!group.open && target == nullptr) target = &group;
  }
  if (target == nullptr) {
    // Both are open for other periods: the one with older data is finished.
    target = groups_[0].best.timestampMs <= groups_[1].best.timestampMs
                 ? &groups_[0]
                 : &groups_[1];
    close(*target);
  }
  target->best = item;
  target->openedMs = nowMs;
  target->open = true;
}

void LoRaGatewayQueue::flush(std::uint32_t nowMs) {
  for (auto& group : groups_) {
    if (group.open &&
        static_cast<std::uint32_t>(nowMs - group.openedMs) >= kGroupMs) {
      close(group);
    }
  }
}

void LoRaGatewayQueue::close(Group& group) {
  push(group.best);
  group.open = false;
}

void LoRaGatewayQueue::push(const LoRaGatewayItem& item) {
  if (count_ == kCapacity) {
    // canAccept() prevents this for ordinary data; a possible fall replaces
    // the oldest ordinary reading.
    std::size_t victim = kCapacity;
    for (std::size_t i = 0; i < count_; ++i) {
      if (!items_[i].possibleFall &&
          (victim == kCapacity ||
           items_[i].timestampMs < items_[victim].timestampMs)) {
        victim = i;
      }
    }
    if (victim == kCapacity) return;
    items_[victim] = item;
    ++thinned_;
    return;
  }
  items_[count_++] = item;
}

std::size_t LoRaGatewayQueue::nextIndex() const {
  std::size_t best = 0;
  for (std::size_t i = 1; i < count_; ++i) {
    const auto& a = items_[i];
    const auto& b = items_[best];
    if (a.possibleFall != b.possibleFall) {
      if (a.possibleFall) best = i;
    } else if (a.possibleFall ? a.timestampMs < b.timestampMs
                              : a.timestampMs > b.timestampMs) {
      best = i;
    }
  }
  return best;
}

const LoRaGatewayItem* LoRaGatewayQueue::next() const {
  return count_ == 0 ? nullptr : &items_[nextIndex()];
}

void LoRaGatewayQueue::removeNext() {
  if (count_ == 0) return;
  items_[nextIndex()] = items_[count_ - 1];
  --count_;
}

}  // namespace smart_safety

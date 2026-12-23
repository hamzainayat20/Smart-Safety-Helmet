#include <cstdlib>
#include <iostream>
#include <memory>

#include "smart_safety/LoRaOfflineQueue.h"

using namespace smart_safety;

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

LoRaTelemetryPacket packetWith(std::uint32_t sequence) {
  LoRaTelemetryPacket packet;
  packet.sequence = sequence;
  packet.mq7Raw = static_cast<std::uint16_t>(sequence + 1000);
  return packet;
}

}  // namespace

int main() {
  constexpr auto kCap = static_cast<std::uint32_t>(LoRaOfflineQueue::kCapacity);
  auto queue = std::make_unique<LoRaOfflineQueue>();
  require(queue->next() == nullptr && !queue->remove(1), "empty queue");

  for (std::uint32_t s = 1; s <= 5; ++s) {
    require(!queue->push(packetWith(s), s == 4).has_value(), "early drop");
  }
  require(queue->next()->sequence == 4, "important packet is sent first");
  require(queue->remove(4) && queue->next()->sequence == 1, "then oldest");
  require(queue->remove(3) && !queue->remove(3), "remove from the middle");
  require(queue->next()->mq7Raw == 1001, "contents were preserved");
  for (const std::uint32_t s : {1u, 2u, 5u}) {
    require(queue->next()->sequence == s && queue->remove(s), "drain order");
  }
  require(queue->empty(), "drained");

  // Full: the oldest ordinary packet goes, the possible falls stay.
  for (std::uint32_t s = 1; s <= kCap; ++s) {
    (void)queue->push(packetWith(s), s <= 2);
  }
  auto drop = queue->push(packetWith(kCap + 1), false);
  require(drop && drop->sequence == 3 && !drop->important, "oldest ordinary");
  require(queue->size() == kCap && queue->next()->sequence == 1, "falls kept");

  // Entirely important: ordinary data is refused, a newer fall replaces the
  // oldest fall, and both are reported.
  queue = std::make_unique<LoRaOfflineQueue>();
  for (std::uint32_t s = 1; s <= kCap; ++s) (void)queue->push(packetWith(s), true);
  drop = queue->push(packetWith(900), false);
  require(drop && drop->sequence == 900 && !drop->important, "ordinary refused");
  drop = queue->push(packetWith(901), true);
  require(drop && drop->sequence == 1 && drop->important, "oldest fall dropped");
  require(queue->size() == kCap && queue->next()->sequence == 2, "still full");
  for (std::uint32_t s = 2; s <= kCap; ++s) require(queue->remove(s), "drain");
  require(queue->remove(901) && queue->empty(), "newest fall kept");

  std::cout << "LoRa offline queue tests passed\n";
  return 0;
}

#include <cstdlib>
#include <iostream>

#include "smart_safety/LoRaDuplicateFilter.h"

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
  using N = LoRaPacketNovelty;
  LoRaDuplicateFilter filter;
  require(filter.classify(1, 0xAAu, 1) == N::kNewSession, "first packet");
  require(filter.classify(1, 0xAAu, 1) == N::kDuplicate, "retry of first");
  require(filter.classify(1, 0xAAu, 2) == N::kNew, "next sequence");
  require(filter.classify(1, 0xAAu, 2) == N::kDuplicate, "second attempt");
  require(filter.classify(1, 0xAAu, 2) == N::kDuplicate, "third attempt");
  require(filter.missing() == 0, "nothing was skipped");

  require(filter.classify(1, 0xAAu, 6) == N::kNew, "gap is still new");
  require(filter.missing() == 3, "3, 4 and 5 are missing");
  require(filter.classify(1, 0xAAu, 4) == N::kLate, "late packet is new");
  require(filter.classify(1, 0xAAu, 4) == N::kDuplicate, "late duplicate");
  require(filter.missing() == 2, "late packet no longer missing");
  require(filter.classify(1, 0xAAu, 1) == N::kDuplicate, "old duplicate");

  require(filter.classify(1, 0xBBu, 1) == N::kNewSession, "helmet restart");
  require(filter.classify(1, 0xBBu, 1) == N::kDuplicate, "restart retry");

  require(filter.classify(2, 0xBBu, 1) == N::kNewSession, "second helmet");
  require(filter.classify(1, 0xBBu, 2) == N::kNew, "helmets are separate");

  // Window edges: 1023 behind is remembered, 1024 behind is not provable.
  require(filter.classify(1, 0xBBu, 1025) == N::kNew, "jump of 1023");
  require(filter.classify(1, 0xBBu, 2) == N::kDuplicate, "1023 behind");
  require(filter.classify(1, 0xBBu, 1) == N::kTooOld, "1024 behind");
  require(filter.classify(1, 0xBBu, 5000) == N::kNew, "jump past window");
  require(filter.classify(1, 0xBBu, 5000) == N::kDuplicate, "after jump");
  require(filter.classify(1, 0xBBu, 4999) == N::kLate, "bits were cleared");

  // Board B restarts during an outage: a live packet comes first, then Board
  // A's older queued packets. They are late, not "found missing".
  LoRaDuplicateFilter restarted;
  require(restarted.classify(1, 5, 100) == N::kNewSession, "after restart");
  for (std::uint32_t s = 40; s < 100; ++s) {
    require(restarted.classify(1, 5, s) == N::kLate, "queued packet");
    require(restarted.classify(1, 5, s) == N::kDuplicate, "queued twice");
  }
  require(restarted.classify(1, 5, 103) == N::kNew, "gap after restart");
  require(restarted.missing() == 2, "only the real gap counts");
  require(restarted.classify(1, 5, 39) == N::kLate, "before start");
  require(restarted.missing() == 2, "unchanged by older data");

  // A ninth helmet evicts only the least recently heard one.
  LoRaDuplicateFilter many;
  for (std::uint16_t helmet = 1; helmet <= 8; ++helmet) {
    (void)many.classify(helmet, 7, 1);
  }
  (void)many.classify(1, 7, 2);
  require(many.classify(9, 7, 1) == N::kNewSession, "ninth helmet");
  require(many.classify(1, 7, 2) == N::kDuplicate, "recent helmet kept");
  require(many.classify(3, 7, 1) == N::kDuplicate, "other helmet kept");
  require(many.classify(2, 7, 1) == N::kNewSession, "oldest was evicted");

  std::cout << "LoRa duplicate filter tests passed\n";
  return 0;
}

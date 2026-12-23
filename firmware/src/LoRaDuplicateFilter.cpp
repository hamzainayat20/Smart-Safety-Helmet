#include "smart_safety/LoRaDuplicateFilter.h"

namespace smart_safety {

LoRaPacketNovelty LoRaDuplicateFilter::classify(std::uint16_t helmetNumber,
                                                std::uint32_t sessionId,
                                                std::uint32_t sequence) {
  Entry* entry = nullptr;
  Entry* oldest = &entries_[0];
  for (auto& candidate : entries_) {
    if (candidate.lastUse != 0 && candidate.helmetNumber == helmetNumber) {
      entry = &candidate;
      break;
    }
    if (candidate.lastUse < oldest->lastUse) oldest = &candidate;
  }
  const bool known = entry != nullptr;
  if (!known) entry = oldest;
  entry->lastUse = ++useCounter_;

  if (!known || entry->sessionId != sessionId) {
    entry->helmetNumber = helmetNumber;
    entry->sessionId = sessionId;
    entry->highest = sequence;
    entry->first = sequence;
    entry->seen.reset();
    entry->seen.set(0);
    return LoRaPacketNovelty::kNewSession;
  }

  if (sequence > entry->highest) {
    const std::uint32_t ahead = sequence - entry->highest;
    entry->seen <<= ahead < kWindow ? ahead : kWindow;
    entry->seen.set(0);
    entry->highest = sequence;
    missing_ += ahead - 1;
    return LoRaPacketNovelty::kNew;
  }

  const std::uint32_t behind = entry->highest - sequence;
  if (behind >= kWindow) return LoRaPacketNovelty::kTooOld;
  if (entry->seen.test(behind)) return LoRaPacketNovelty::kDuplicate;
  entry->seen.set(behind);
  if (sequence > entry->first && missing_ > 0) --missing_;
  return LoRaPacketNovelty::kLate;
}

}  // namespace smart_safety

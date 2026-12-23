#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace smart_safety {

// Compact Board B -> Board A acknowledgement of one telemetry packet.
// Big-endian layout (16 bytes):
//   0-1 magic "SH" | 2 protocol version | 3 packet type (2 = ACK)
//   4-5 helmet number | 6-9 session ID | 10-13 sequence | 14-15 CRC-16
// The CRC detects corruption only. ACKs are not authenticated yet.
inline constexpr std::size_t kLoRaAckPacketBytes = 16;
inline constexpr std::uint8_t kLoRaAckPacketType = 2;

struct LoRaAckPacket {
  std::uint16_t helmetNumber{0};
  std::uint32_t sessionId{0};
  std::uint32_t sequence{0};
};

using LoRaAckBytes = std::array<std::uint8_t, kLoRaAckPacketBytes>;

LoRaAckBytes encodeLoRaAckPacket(const LoRaAckPacket& ack);
std::optional<LoRaAckPacket> decodeLoRaAckPacket(const std::uint8_t* bytes,
                                                 std::size_t size);

enum class LoRaDeliveryEvent {
  kNone,
  kAckTimeout,  // no ACK in time; a retry is now scheduled
  kRetryDue,    // retransmit now, then call retransmitted()
  kGaveUp,      // every attempt went unacknowledged; tracking has ended
};

// Non-blocking delivery state for the one packet Board A is sending. Only an
// ACK with the same helmet, session and sequence completes it. An unanswered
// packet is retried a fixed number of times with fixed delays, then given up.
class LoRaDeliveryTracker {
 public:
  static constexpr std::uint32_t kAckTimeoutMs = 200;
  static constexpr std::array<std::uint32_t, 2> kRetryDelaysMs{{150, 300}};
  static constexpr unsigned kMaxAttempts = 1 + kRetryDelaysMs.size();

  // Call when the first transmission has finished. maxAttempts is limited to
  // kMaxAttempts; 1 means no retry.
  void begin(const LoRaAckPacket& expected, std::uint32_t nowMs,
             unsigned maxAttempts = kMaxAttempts);
  // Call when a retransmission requested by kRetryDue has finished.
  void retransmitted(std::uint32_t nowMs);
  // True only for the matching ACK, which also ends tracking. A late ACK is
  // still accepted while a retry is being scheduled.
  bool accept(const LoRaAckPacket& ack);
  LoRaDeliveryEvent poll(std::uint32_t nowMs);
  void cancel() { state_ = State::kIdle; }

  bool active() const { return state_ != State::kIdle; }
  unsigned attempts() const { return attempts_; }
  unsigned maxAttempts() const { return maxAttempts_; }
  const LoRaAckPacket& expected() const { return expected_; }
  // Time since the last transmission finished or the last timeout.
  std::uint32_t elapsedMs(std::uint32_t nowMs) const {
    return nowMs - stateSinceMs_;
  }

 private:
  enum class State { kIdle, kAwaitingAck, kRetryDelay };
  LoRaAckPacket expected_{};
  std::uint32_t stateSinceMs_{0};
  unsigned attempts_{0};
  unsigned maxAttempts_{kMaxAttempts};
  State state_{State::kIdle};
};

}  // namespace smart_safety

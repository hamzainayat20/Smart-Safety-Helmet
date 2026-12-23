#include "smart_safety/LoRaAckPacket.h"

#include "smart_safety/LoRaTelemetryPacket.h"

namespace smart_safety {
namespace {

constexpr std::uint8_t kMagic0 = 'S';
constexpr std::uint8_t kMagic1 = 'H';
constexpr std::size_t kCrcOffset = 14;

void putBigEndian(LoRaAckBytes& out, std::size_t offset, std::uint32_t value,
                  std::size_t width) {
  for (std::size_t i = 0; i < width; ++i) {
    out[offset + i] =
        static_cast<std::uint8_t>(value >> (8 * (width - 1 - i)));
  }
}

std::uint32_t getBigEndian(const std::uint8_t* in, std::size_t offset,
                           std::size_t width) {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < width; ++i) value = (value << 8) | in[offset + i];
  return value;
}

}  // namespace

LoRaAckBytes encodeLoRaAckPacket(const LoRaAckPacket& ack) {
  LoRaAckBytes out{};
  out[0] = kMagic0;
  out[1] = kMagic1;
  out[2] = kLoRaTelemetryProtocolVersion;
  out[3] = kLoRaAckPacketType;
  putBigEndian(out, 4, ack.helmetNumber, 2);
  putBigEndian(out, 6, ack.sessionId, 4);
  putBigEndian(out, 10, ack.sequence, 4);
  putBigEndian(out, kCrcOffset, loRaTelemetryCrc16(out.data(), kCrcOffset), 2);
  return out;
}

std::optional<LoRaAckPacket> decodeLoRaAckPacket(const std::uint8_t* bytes,
                                                 std::size_t size) {
  if (bytes == nullptr || size != kLoRaAckPacketBytes ||
      bytes[0] != kMagic0 || bytes[1] != kMagic1 ||
      bytes[2] != kLoRaTelemetryProtocolVersion ||
      bytes[3] != kLoRaAckPacketType ||
      getBigEndian(bytes, kCrcOffset, 2) !=
          loRaTelemetryCrc16(bytes, kCrcOffset)) {
    return std::nullopt;
  }
  LoRaAckPacket ack;
  ack.helmetNumber = static_cast<std::uint16_t>(getBigEndian(bytes, 4, 2));
  ack.sessionId = getBigEndian(bytes, 6, 4);
  ack.sequence = getBigEndian(bytes, 10, 4);
  return ack;
}

void LoRaDeliveryTracker::begin(const LoRaAckPacket& expected,
                                std::uint32_t nowMs, unsigned maxAttempts) {
  expected_ = expected;
  attempts_ = 1;
  maxAttempts_ = maxAttempts < kMaxAttempts ? maxAttempts : kMaxAttempts;
  stateSinceMs_ = nowMs;
  state_ = State::kAwaitingAck;
}

void LoRaDeliveryTracker::retransmitted(std::uint32_t nowMs) {
  if (state_ != State::kRetryDelay) return;
  ++attempts_;
  stateSinceMs_ = nowMs;
  state_ = State::kAwaitingAck;
}

bool LoRaDeliveryTracker::accept(const LoRaAckPacket& ack) {
  if (!active() || ack.helmetNumber != expected_.helmetNumber ||
      ack.sessionId != expected_.sessionId ||
      ack.sequence != expected_.sequence) {
    return false;
  }
  state_ = State::kIdle;
  return true;
}

LoRaDeliveryEvent LoRaDeliveryTracker::poll(std::uint32_t nowMs) {
  switch (state_) {
    case State::kIdle:
      return LoRaDeliveryEvent::kNone;
    case State::kAwaitingAck:
      if (elapsedMs(nowMs) < kAckTimeoutMs) return LoRaDeliveryEvent::kNone;
      if (attempts_ >= maxAttempts_) {
        state_ = State::kIdle;
        return LoRaDeliveryEvent::kGaveUp;
      }
      stateSinceMs_ = nowMs;
      state_ = State::kRetryDelay;
      return LoRaDeliveryEvent::kAckTimeout;
    case State::kRetryDelay:
      return elapsedMs(nowMs) >= kRetryDelaysMs[attempts_ - 1]
                 ? LoRaDeliveryEvent::kRetryDue
                 : LoRaDeliveryEvent::kNone;
  }
  return LoRaDeliveryEvent::kNone;
}

}  // namespace smart_safety

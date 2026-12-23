#include "smart_safety/LoRaAuthentication.h"

#include <algorithm>
#include <cstring>

namespace smart_safety {
namespace {

constexpr char kKeyLabel[] = "smart-safety-lora-v1";
constexpr std::size_t kTagOffset = kLoRaTelemetryPacketBytes - kLoRaTagBytes;

}  // namespace

std::optional<LoRaKey> deriveLoRaKey(HmacSha256Fn hmac,
                                     const std::uint8_t* helmetSecret,
                                     std::size_t secretSize) {
  LoRaKey key{};
  if (hmac == nullptr || helmetSecret == nullptr || secretSize < 32 ||
      !hmac(helmetSecret, secretSize,
            reinterpret_cast<const std::uint8_t*>(kKeyLabel),
            sizeof(kKeyLabel) - 1, key.data())) {
    return std::nullopt;
  }
  return key;
}

bool LoRaAuthenticator::tag(const std::uint8_t* message, std::size_t size,
                            std::uint8_t output[kLoRaTagBytes]) const {
  // The packet type is part of the message, so a telemetry tag can never be
  // reused for an ACK or the other way round.
  std::uint8_t full[32]{};
  if (hmac_ == nullptr ||
      !hmac_(key_.data(), key_.size(), message, size, full)) {
    return false;
  }
  std::copy_n(full, kLoRaTagBytes, output);
  return true;
}

bool LoRaAuthenticator::matches(const std::uint8_t* message, std::size_t size,
                                const std::uint8_t* received) const {
  std::uint8_t expected[kLoRaTagBytes]{};
  if (!tag(message, size, expected)) return false;
  std::uint8_t difference = 0;  // same time whether or not the tag matches
  for (std::size_t i = 0; i < kLoRaTagBytes; ++i) {
    difference |= static_cast<std::uint8_t>(expected[i] ^ received[i]);
  }
  return difference == 0;
}

bool LoRaAuthenticator::sign(LoRaTelemetryBytes& packet) const {
  return tag(packet.data(), kTagOffset, packet.data() + kTagOffset);
}

bool LoRaAuthenticator::verify(const LoRaTelemetryBytes& packet) const {
  return matches(packet.data(), kTagOffset, packet.data() + kTagOffset);
}

std::optional<LoRaAuthenticator::SignedAck> LoRaAuthenticator::signAck(
    const LoRaAckPacket& ack) const {
  const auto plain = encodeLoRaAckPacket(ack);
  SignedAck output{};
  std::copy(plain.begin(), plain.end(), output.begin());
  if (!tag(plain.data(), plain.size(), output.data() + plain.size())) {
    return std::nullopt;
  }
  return output;
}

std::optional<LoRaAckPacket> LoRaAuthenticator::verifyAck(
    const SignedAck& bytes) const {
  if (!matches(bytes.data(), kLoRaAckPacketBytes,
               bytes.data() + kLoRaAckPacketBytes)) {
    return std::nullopt;
  }
  return decodeLoRaAckPacket(bytes.data(), kLoRaAckPacketBytes);
}

}  // namespace smart_safety

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "smart_safety/LoRaAckPacket.h"
#include "smart_safety/LoRaTelemetryPacket.h"

namespace smart_safety {

// Authentication of LoRa packets with HMAC-SHA256 truncated to 8 bytes.
//
// The CRC only finds accidental damage; anyone can compute it. The tag can be
// made only by a holder of the helmet secret, so it proves who sent the packet
// and that nothing was changed. It does not hide the contents, and a recorded
// packet can be replayed: the session and sequence, which are covered by the
// tag, let Board B and the cloud recognise the repeat.
using LoRaKey = std::array<std::uint8_t, 32>;
inline constexpr std::size_t kLoRaTagBytes = 8;

// HMAC-SHA256 supplied by the platform (mbedTLS on the ESP32).
using HmacSha256Fn = bool (*)(const std::uint8_t* key, std::size_t keySize,
                              const std::uint8_t* message,
                              std::size_t messageSize, std::uint8_t output[32]);

// A key used only for LoRa, so that the cloud request key itself is never
// applied to radio data.
std::optional<LoRaKey> deriveLoRaKey(HmacSha256Fn hmac,
                                     const std::uint8_t* helmetSecret,
                                     std::size_t secretSize);

class LoRaAuthenticator {
 public:
  LoRaAuthenticator(HmacSha256Fn hmac, const LoRaKey& key)
      : hmac_(hmac), key_(key) {}

  // Fills the packet's reserved 8-byte tag (bytes 72-79).
  bool sign(LoRaTelemetryBytes& packet) const;
  bool verify(const LoRaTelemetryBytes& packet) const;

  // An authenticated ACK is the 16-byte ACK followed by its tag. Without it, a
  // forged ACK could make the helmet discard undelivered data.
  static constexpr std::size_t kSignedAckBytes =
      kLoRaAckPacketBytes + kLoRaTagBytes;
  using SignedAck = std::array<std::uint8_t, kSignedAckBytes>;
  std::optional<SignedAck> signAck(const LoRaAckPacket& ack) const;
  std::optional<LoRaAckPacket> verifyAck(const SignedAck& bytes) const;

 private:
  bool tag(const std::uint8_t* message, std::size_t size,
           std::uint8_t output[kLoRaTagBytes]) const;
  bool matches(const std::uint8_t* message, std::size_t size,
               const std::uint8_t* received) const;

  HmacSha256Fn hmac_;
  LoRaKey key_;
};

}  // namespace smart_safety

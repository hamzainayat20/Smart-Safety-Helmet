#include <cstdlib>
#include <iostream>
#include <vector>

#include "smart_safety/LoRaAuthentication.h"

using namespace smart_safety;

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

// Stand-in for HMAC in this logic test: every key and message bit changes the
// output. NOT secure. The device uses mbedTLS.
bool testMac(const std::uint8_t* key, std::size_t keySize,
             const std::uint8_t* message, std::size_t size,
             std::uint8_t output[32]) {
  for (std::uint64_t block = 0; block < 4; ++block) {
    std::uint64_t h = 1469598103934665603ull + block;
    const auto mix = [&](std::uint8_t byte) {
      h = (h ^ byte) * 1099511628211ull;
      h ^= h >> 29;
    };
    for (std::size_t i = 0; i < keySize; ++i) mix(key[i]);
    for (std::size_t i = 0; i < size; ++i) mix(message[i]);
    for (int i = 0; i < 8; ++i) {
      output[block * 8 + static_cast<std::uint64_t>(i)] =
          static_cast<std::uint8_t>(h >> (8 * i));
    }
  }
  return true;
}

bool brokenMac(const std::uint8_t*, std::size_t, const std::uint8_t*,
               std::size_t, std::uint8_t*) {
  return false;
}

}  // namespace

int main() {
  const std::vector<std::uint8_t> secretA(32, 0x11);
  const std::vector<std::uint8_t> secretB(32, 0x12);
  const auto keyA = deriveLoRaKey(testMac, secretA.data(), secretA.size());
  const auto keyB = deriveLoRaKey(testMac, secretB.data(), secretB.size());
  require(keyA.has_value() && keyB.has_value() && *keyA != *keyB, "keys");
  require(!deriveLoRaKey(testMac, secretA.data(), 31), "short secret accepted");
  require(!deriveLoRaKey(brokenMac, secretA.data(), 32), "failure hidden");
  const LoRaAuthenticator helmet(testMac, *keyA);
  const LoRaAuthenticator gateway(testMac, *keyA);
  const LoRaAuthenticator stranger(testMac, *keyB);

  LoRaTelemetryPacket packet;
  packet.helmetNumber = 1;
  packet.sessionId = 0xF3E10C9Fu;
  packet.sequence = 7;
  const auto unsignedBytes = encodeLoRaTelemetryPacket(packet);
  require(!gateway.verify(unsignedBytes), "unsigned packet accepted");
  auto bytes = unsignedBytes;
  require(helmet.sign(bytes) && bytes.size() == 80, "sign");
  require(gateway.verify(bytes), "genuine packet rejected");
  require(decodeLoRaTelemetryPacket(bytes.data(), bytes.size()).has_value(),
          "tag disturbed the CRC");
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    auto changed = bytes;
    changed[i] ^= 0x01u;
    require(!gateway.verify(changed), "changed packet accepted");
  }

  // The attack that a CRC cannot stop: change data, then fix the CRC.
  auto forged = decodeLoRaTelemetryPacket(bytes.data(), bytes.size());
  forged->temperatureCentiC = 9999;
  const auto forgedBytes = encodeLoRaTelemetryPacket(*forged);
  require(decodeLoRaTelemetryPacket(forgedBytes.data(), forgedBytes.size())
              .has_value(),
          "test setup: CRC should be valid");
  require(!gateway.verify(forgedBytes), "forged packet accepted");
  auto wrongKey = unsignedBytes;
  require(stranger.sign(wrongKey) && !gateway.verify(wrongKey), "wrong key");

  const LoRaAckPacket ack{1, 0xF3E10C9Fu, 7};
  const auto signedAck = gateway.signAck(ack);
  require(signedAck.has_value() && signedAck->size() == 24, "ACK size");
  const auto accepted = helmet.verifyAck(*signedAck);
  require(accepted.has_value() && accepted->sequence == 7, "genuine ACK");
  for (std::size_t i = 0; i < signedAck->size(); ++i) {
    auto changed = *signedAck;
    changed[i] ^= 0x80u;
    require(!helmet.verifyAck(changed), "changed ACK accepted");
  }
  require(!helmet.verifyAck(*stranger.signAck(ack)), "forged ACK accepted");
  const LoRaAuthenticator broken(brokenMac, *keyA);
  require(!broken.sign(bytes) && !broken.verify(bytes) && !broken.signAck(ack),
          "a failing HMAC must fail closed");

  std::cout << "LoRa authentication tests passed\n";
  return 0;
}

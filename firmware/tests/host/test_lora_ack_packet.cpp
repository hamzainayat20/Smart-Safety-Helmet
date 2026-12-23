#include <cstdlib>
#include <iostream>

#include "smart_safety/LoRaAckPacket.h"
#include "smart_safety/LoRaTelemetryPacket.h"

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
  const LoRaAckPacket sent{1, 0x657F4CF0u, 0x01020304u};
  const auto bytes = encodeLoRaAckPacket(sent);
  require(bytes.size() == 16, "ACK size changed");
  const auto decoded = decodeLoRaAckPacket(bytes.data(), bytes.size());
  require(decoded.has_value() && decoded->helmetNumber == 1 &&
              decoded->sessionId == sent.sessionId &&
              decoded->sequence == sent.sequence,
          "ACK round-trip changed fields");

  for (std::size_t i = 0; i < bytes.size(); ++i) {
    for (int bit = 0; bit < 8; ++bit) {
      auto bad = bytes;
      bad[i] ^= static_cast<std::uint8_t>(1u << bit);
      require(!decodeLoRaAckPacket(bad.data(), bad.size()).has_value(),
              "corrupted ACK was accepted");
    }
  }
  require(!decodeLoRaAckPacket(bytes.data(), 15).has_value(),
          "short ACK was accepted");
  require(!decodeLoRaAckPacket(nullptr, 16).has_value(), "null accepted");
  const auto telemetry = encodeLoRaTelemetryPacket(LoRaTelemetryPacket{});
  require(!decodeLoRaAckPacket(telemetry.data(), telemetry.size()).has_value(),
          "telemetry accepted as ACK");
  require(!decodeLoRaTelemetryPacket(bytes.data(), bytes.size()).has_value(),
          "ACK accepted as telemetry");

  using Event = LoRaDeliveryEvent;
  LoRaDeliveryTracker tracker;
  require(!tracker.accept(sent), "ACK accepted while idle");
  tracker.begin(sent, 1000);
  auto other = sent;
  other.sequence = sent.sequence - 1;
  require(!tracker.accept(other) && tracker.active(), "old sequence matched");
  other = sent;
  other.sessionId ^= 1u;
  require(!tracker.accept(other) && tracker.active(), "old session matched");
  other = sent;
  other.helmetNumber = 2;
  require(!tracker.accept(other) && tracker.active(), "other helmet matched");
  require(tracker.accept(sent) && !tracker.active(), "match was rejected");
  require(!tracker.accept(sent), "duplicate ACK matched twice");
  require(tracker.poll(9000) == Event::kNone, "completed packet timed out");

  // All attempts unanswered, with a 150 ms transmission each, starting just
  // before the millis() wrap: exactly 3 attempts, then give up, within 2 s.
  const std::uint32_t start = 0xFFFFFF00u;
  std::uint32_t now = start + 150;
  tracker.begin(sent, now);
  unsigned transmissions = 1;
  unsigned timeouts = 0;
  bool gaveUp = false;
  while (!gaveUp && now - start < 10000) {
    ++now;
    switch (tracker.poll(now)) {
      case Event::kRetryDue:
        now += 150;
        ++transmissions;
        tracker.retransmitted(now);
        break;
      case Event::kAckTimeout:
        ++timeouts;
        break;
      case Event::kGaveUp:
        gaveUp = true;
        break;
      case Event::kNone:
        break;
    }
  }
  require(gaveUp && transmissions == 3 && timeouts == 2, "retry count wrong");
  require(now - start < 2000, "retries overran the 2 s packet interval");
  require(!tracker.active() && !tracker.accept(sent), "ACK after giving up");

  // An ACK that arrives after a retry, or during the retry delay, counts.
  tracker.begin(sent, 0);
  require(tracker.poll(200) == Event::kAckTimeout, "no timeout");
  require(tracker.poll(349) == Event::kNone, "retried too early");
  require(tracker.poll(350) == Event::kRetryDue, "retry not due");
  tracker.retransmitted(500);
  require(tracker.attempts() == 2 && tracker.accept(sent), "retry ACK lost");
  tracker.begin(sent, 0);
  require(tracker.attempts() == 1, "attempts not reset");
  (void)tracker.poll(200);
  require(tracker.accept(sent) && tracker.poll(400) == Event::kNone,
          "late ACK did not stop the retry");

  // A single-attempt delivery gives up without scheduling a retry.
  tracker.begin(sent, 0, 1);
  require(tracker.poll(199) == Event::kNone, "single attempt too short");
  require(tracker.poll(200) == Event::kGaveUp, "single attempt retried");
  tracker.begin(sent, 0);
  require(tracker.poll(200) == Event::kAckTimeout, "default limit not reset");

  // A retransmission is the same packet with only the flag (and CRC) changed.
  LoRaTelemetryPacket retry;
  retry.sequence = 7;
  retry.flags = kLoRaMq7RawValid | kLoRaRetransmission;
  const auto retryBytes = encodeLoRaTelemetryPacket(retry);
  const auto back =
      decodeLoRaTelemetryPacket(retryBytes.data(), retryBytes.size());
  require(back.has_value() && back->sequence == 7 &&
              back->flags == (kLoRaMq7RawValid | kLoRaRetransmission),
          "retransmission flag lost");

  std::cout << "LoRa ACK packet tests passed\n";
  return 0;
}

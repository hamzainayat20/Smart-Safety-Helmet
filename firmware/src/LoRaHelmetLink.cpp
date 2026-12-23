#include "smart_safety/FirmwareConfig.h"

#if SMART_SAFETY_ENABLE_LORA_FALLBACK

#include <Arduino.h>
#include <esp_system.h>

#include "smart_safety/LoRaHelmetLink.h"
#include "smart_safety/LoRaPacketBuilder.h"
#include "smart_safety/LoRaRadioConfig.h"

namespace smart_safety {
namespace {

constexpr std::uint32_t kPacketAirtimeMs = 150;  // 80 bytes at SF7/125 kHz
constexpr std::uint32_t kQueuedExchangeMs =
    kPacketAirtimeMs + LoRaDeliveryTracker::kAckTimeoutMs + 100;
constexpr std::uint32_t kQueuedGapMs = 50;
constexpr std::uint32_t kProbeIntervalMs = 10000;

static_assert(LoRaDeliveryTracker::kMaxAttempts *
                          (kPacketAirtimeMs +
                           LoRaDeliveryTracker::kAckTimeoutMs) +
                      LoRaDeliveryTracker::kRetryDelaysMs[0] +
                      LoRaDeliveryTracker::kRetryDelaysMs[1] <
                  config::kLoRaTelemetryIntervalMs,
              "LoRa retries must fit inside the LoRa telemetry interval");

unsigned long ul(std::uint32_t value) { return value; }

}  // namespace

bool LoRaHelmetLink::begin(std::uint16_t helmetNumber,
                           const LoRaAuthenticator& authenticator) {
  authenticator_.emplace(authenticator);
  helmetNumber_ = helmetNumber;
  sessionId_ = esp_random();
  return beginLoRaRadio();
}

void LoRaHelmetLink::identify(LoRaTelemetryPacket& packet) {
  packet.helmetNumber = helmetNumber_;
  packet.sessionId = sessionId_;
  packet.sequence = ++sequence_;
}

void LoRaHelmetLink::sendLive(LoRaTelemetryPacket packet) {
  // Retries are sized to finish earlier; fresh data still always goes first.
  if (delivery_.active()) {
    keepUndelivered();
    delivery_.cancel();
  }
  identify(packet);
  pending_ = packet;
  pendingFromQueue_ = false;
  transmit("BINARY SENT");
  delivery_.begin({pending_.helmetNumber, pending_.sessionId,
                   pending_.sequence},
                  millis());
}

void LoRaHelmetLink::store(LoRaTelemetryPacket packet) {
  identify(packet);
  enqueue(packet, 0);
}

void LoRaHelmetLink::enqueue(const LoRaTelemetryPacket& packet,
                             unsigned attempts) {
  const bool important = isPossibleFall(packet);
  const auto dropped = queue_.push(packet, important);
  Serial.printf(
      "[LORA QUEUED] sequence=%lu attempts=%u possibleFall=%s queued=%u/%u\n",
      ul(packet.sequence), attempts, important ? "yes" : "no",
      static_cast<unsigned>(queue_.size()),
      static_cast<unsigned>(LoRaOfflineQueue::kCapacity));
  if (dropped.has_value()) {
    ++lost_;
    Serial.printf(
        "[LORA LOST] sequence=%lu reason=queue-full possibleFall=%s "
        "lost=%lu\n",
        ul(dropped->sequence), dropped->important ? "yes" : "no", ul(lost_));
  }
}

void LoRaHelmetLink::transmit(const char* label) {
  auto bytes = encodeLoRaTelemetryPacket(pending_);
  if (!authenticator_->sign(bytes)) {
    // Sent anyway: Board B will refuse it, so it stays stored and is retried.
    Serial.println("[SECURITY] this packet could not be signed");
  }
  LoRa.beginPacket();
  const std::size_t written = LoRa.write(bytes.data(), bytes.size());
  const int result = LoRa.endPacket();
  // Listen for the ACK straight away, dropping any leftover older packet.
  if (LoRa.parsePacket() > 0) {
    while (LoRa.available()) (void)LoRa.read();
    (void)LoRa.parsePacket();
  }
  Serial.printf(
      "[LORA %s] sequence=%lu written=%u result=%d features=%s gpsFix=%s "
      "queued=%u\n",
      label, ul(pending_.sequence), static_cast<unsigned>(written), result,
      (pending_.flags & kLoRaFallFeaturesValid) != 0 ? "yes" : "no",
      (pending_.flags & kLoRaGpsValid) != 0 ? "yes" : "no",
      static_cast<unsigned>(queue_.size()));
}

void LoRaHelmetLink::readAck() {
  const int packetSize = LoRa.parsePacket();
  if (packetSize <= 0) return;
  LoRaAuthenticator::SignedAck bytes{};
  std::size_t received = 0;
  while (LoRa.available()) {
    const int value = LoRa.read();
    if (value >= 0 && received < bytes.size()) {
      bytes[received++] = static_cast<std::uint8_t>(value);
    }
  }
  if (packetSize != static_cast<int>(bytes.size()) ||
      received != bytes.size()) {
    Serial.printf("[LORA ACK IGNORED] bytes=%d is not a signed ACK\n",
                  packetSize);
    return;
  }
  const auto ack = authenticator_->verifyAck(bytes);
  const auto waitedMs = delivery_.elapsedMs(millis());
  if (!ack.has_value() || !delivery_.accept(*ack)) {
    Serial.println("[LORA ACK IGNORED] signature invalid or not for this packet");
    return;
  }
  ++acked_;
  linkUp_ = true;
  lastExchangeMs_ = millis();
  if (pendingFromQueue_) (void)queue_.remove(ack->sequence);
  Serial.printf(
      "[LORA ACK OK] sequence=%lu attempt=%u waitMs=%lu RSSI=%d dBm "
      "acked=%lu retries=%lu queued=%u lost=%lu\n",
      ul(ack->sequence), delivery_.attempts(), ul(waitedMs), LoRa.packetRssi(),
      ul(acked_), ul(retries_), static_cast<unsigned>(queue_.size()),
      ul(lost_));
}

void LoRaHelmetLink::keepUndelivered() {
  linkUp_ = false;
  lastExchangeMs_ = millis();
  if (pendingFromQueue_) {
    Serial.printf("[LORA QUEUE KEPT] sequence=%lu queued=%u\n",
                  ul(pending_.sequence), static_cast<unsigned>(queue_.size()));
    return;
  }
  enqueue(pending_, delivery_.attempts());
}

void LoRaHelmetLink::service(std::uint32_t nextLiveInMs) {
  if (delivery_.active()) {
    readAck();
    switch (delivery_.poll(millis())) {
      case LoRaDeliveryEvent::kNone:
        break;
      case LoRaDeliveryEvent::kAckTimeout:
        Serial.printf("[LORA ACK MISSED] sequence=%lu attempt=%u/%u\n",
                      ul(delivery_.expected().sequence), delivery_.attempts(),
                      delivery_.maxAttempts());
        break;
      case LoRaDeliveryEvent::kRetryDue:
        // Same measurements and sequence; only the flag and CRC change.
        pending_.flags |= kLoRaRetransmission;
        transmit("RETRY");
        delivery_.retransmitted(millis());
        ++retries_;
        break;
      case LoRaDeliveryEvent::kGaveUp:
        keepUndelivered();
        break;
    }
    return;
  }

  if (queue_.empty() || nextLiveInMs < kQueuedExchangeMs) return;
  const std::uint32_t idleMs = millis() - lastExchangeMs_;
  // Live packets do the probing while there are any.
  const bool maySend = linkUp_ ? idleMs >= kQueuedGapMs
                               : nextLiveInMs == kNoLivePackets &&
                                     idleMs >= kProbeIntervalMs;
  if (!maySend) return;
  pending_ = *queue_.next();
  pending_.flags |= kLoRaRetransmission;
  pendingFromQueue_ = true;
  transmit("QUEUE SEND");
  delivery_.begin({pending_.helmetNumber, pending_.sessionId,
                   pending_.sequence},
                  millis(), 1);
}

}  // namespace smart_safety

#endif  // SMART_SAFETY_ENABLE_LORA_FALLBACK

#ifndef SMART_SAFETY_LORA_GATEWAY_BUILD
#define SMART_SAFETY_LORA_GATEWAY_BUILD 0
#endif

#if SMART_SAFETY_LORA_GATEWAY_BUILD

#include "smart_safety/LoRaGateway.h"

#include <Arduino.h>

#include <utility>

#include "smart_safety/LoRaCloudConverter.h"
#include "smart_safety/LoRaPacketBuilder.h"

namespace smart_safety {

void LoRaGateway::begin() {
  if (!client_.begin()) {
    Serial.println(
        "[CLOUD OFF] Board B is not provisioned. LoRa still works, but nothing "
        "is forwarded.");
    return;
  }
  authenticator_ = client_.loRaAuthenticator();
  if (!authenticator_.has_value()) {
    Serial.println("[CLOUD OFF] No packet verification key.");
    return;
  }
  helmetNumber_ = helmetNumberFromId(client_.helmetId()).value_or(0);
  if (helmetNumber_ == 0) {
    Serial.println("[CLOUD OFF] The stored helmet ID does not end in a number.");
    return;
  }
  Serial.printf("[CLOUD ON] forwarding helmet %u as %s\n",
                static_cast<unsigned>(helmetNumber_),
                client_.helmetId().c_str());
}

bool LoRaGateway::canAccept(const LoRaTelemetryPacket& packet) {
  if (!forwards(packet)) return true;
  const bool timed = (packet.flags & kLoRaTimeValid) != 0 ||
                     client_.timeSynchronized();
  return timed && queue_.canAccept(isPossibleFall(packet));
}

void LoRaGateway::add(const LoRaTelemetryPacket& packet) {
  if (!forwards(packet)) return;
  std::uint64_t timestampMs = packet.deviceTimestampSeconds * std::uint64_t{1000};
  if ((packet.flags & kLoRaTimeValid) == 0) {
    if (uptimeSession_ != packet.sessionId || !uptimeZeroUtcMs_.has_value()) {
      uptimeSession_ = packet.sessionId;
      uptimeZeroUtcMs_ = client_.utcNowMs() - timestampMs;
    }
    timestampMs += *uptimeZeroUtcMs_;
  }
  queue_.add({packet, timestampMs, isPossibleFall(packet)}, millis());
}

void LoRaGateway::service() {
  if (helmetNumber_ == 0) return;
  const std::uint32_t nowMs = millis();
  queue_.flush(nowMs);

  const auto* item = queue_.next();
  // One at a time, so that a possible fall never waits behind a full buffer.
  if (item != nullptr && client_.timeSynchronized() && client_.idle()) {
    const auto eventId = loRaEventId(client_.helmetId(), item->packet);
    auto json = loRaPacketToIngestionJson(item->packet, client_.helmetId(),
                                          item->timestampMs);
    const auto ageMs = static_cast<std::int64_t>(client_.utcNowMs()) -
                       static_cast<std::int64_t>(item->timestampMs);
    const bool possibleFall = item->possibleFall;
    if (!json.has_value()) {
      Serial.printf("[CLOUD DROPPED] event=%s reason=not-convertible\n",
                    eventId.c_str());
      queue_.removeNext();
    } else if (client_.enqueue(eventId, std::move(*json))) {
      queue_.removeNext();
      Serial.printf("[CLOUD SEND] event=%s possibleFall=%s ageSeconds=%ld "
                    "waiting=%u\n",
                    eventId.c_str(), possibleFall ? "yes" : "no",
                    static_cast<long>(ageMs / 1000),
                    static_cast<unsigned>(queue_.size()));
    }
  }

  if (static_cast<std::uint32_t>(nowMs - lastStatusMs_) >= 30000) {
    lastStatusMs_ = nowMs;
    Serial.printf("[CLOUD STATUS] network=%s time=%s waiting=%u thinned=%lu\n",
                  client_.networkUp() ? "up" : "down",
                  client_.timeSynchronized() ? "ok" : "not-set",
                  static_cast<unsigned>(queue_.size()),
                  static_cast<unsigned long>(queue_.thinned()));
  }
}

}  // namespace smart_safety

#endif  // SMART_SAFETY_LORA_GATEWAY_BUILD

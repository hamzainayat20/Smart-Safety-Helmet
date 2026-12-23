#pragma once

#include <cstdint>
#include <optional>

#include "smart_safety/LoRaAckPacket.h"
#include "smart_safety/LoRaAuthentication.h"
#include "smart_safety/LoRaOfflineQueue.h"
#include "smart_safety/LoRaTelemetryPacket.h"

namespace smart_safety {

// Board A's LoRa link for the helmet firmware: ACK, retry and offline queue.
// Call only from loop(). A transmission occupies loop() for about 150 ms; the
// 50 Hz motion task has a higher priority and preempts it.
class LoRaHelmetLink {
 public:
  // Every packet is signed, and only signed ACKs from Board B are believed.
  bool begin(std::uint16_t helmetNumber, const LoRaAuthenticator& authenticator);

  // Sends now with a new sequence number, retries, and stores it if undelivered.
  void sendLive(LoRaTelemetryPacket packet);
  // Stores with a new sequence number, to be sent when the link allows.
  void store(LoRaTelemetryPacket packet);
  // Call on every loop() pass. Stored packets are sent only if one exchange
  // fits before the next live packet. With no live packets at all, the link is
  // probed with a stored packet every 10 s until the queue is empty.
  void service(std::uint32_t nextLiveInMs);

  static constexpr std::uint32_t kNoLivePackets = 0xFFFFFFFFu;
  std::size_t queued() const { return queue_.size(); }

 private:
  void identify(LoRaTelemetryPacket& packet);
  void enqueue(const LoRaTelemetryPacket& packet, unsigned attempts);
  void transmit(const char* label);
  void readAck();
  void keepUndelivered();

  std::optional<LoRaAuthenticator> authenticator_;
  LoRaDeliveryTracker delivery_;
  LoRaOfflineQueue queue_;
  LoRaTelemetryPacket pending_;
  bool pendingFromQueue_{false};
  bool linkUp_{false};  // last exchange was acknowledged
  std::uint16_t helmetNumber_{0};
  std::uint32_t sessionId_{0};
  std::uint32_t sequence_{0};
  std::uint32_t lastExchangeMs_{0};
  std::uint32_t acked_{0};
  std::uint32_t retries_{0};
  std::uint32_t lost_{0};
};

}  // namespace smart_safety

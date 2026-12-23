#pragma once

#include <cstdint>
#include <optional>

#include "smart_safety/LoRaGatewayQueue.h"
#include "smart_safety/LoRaTelemetryPacket.h"
#include "smart_safety/SecureIngestionClient.h"

namespace smart_safety {

// Board B's cloud side: turns acknowledged LoRa packets into the existing
// signed HTTPS telemetry. Call only from loop(); uploads run in their own task.
class LoRaGateway {
 public:
  void begin();
  // Absent only when Board B is not provisioned (receiver-only operation).
  const std::optional<LoRaAuthenticator>& authenticator() const {
    return authenticator_;
  }
  // Decides BEFORE the ACK whether Board B can take responsibility for the
  // packet. If not, it must stay unacknowledged so that the helmet keeps it.
  // Always true while forwarding is switched off (receiver-only operation).
  bool canAccept(const LoRaTelemetryPacket& packet);
  void add(const LoRaTelemetryPacket& packet);
  void service();

 private:
  bool forwards(const LoRaTelemetryPacket& packet) const {
    return helmetNumber_ != 0 && packet.helmetNumber == helmetNumber_;
  }

  SecureIngestionClient client_;
  std::optional<LoRaAuthenticator> authenticator_;
  LoRaGatewayQueue queue_;
  std::uint16_t helmetNumber_{0};  // 0 = forwarding off
  // Converts helmet uptime to UTC for a helmet that has never had the time.
  std::uint32_t uptimeSession_{0};
  std::optional<std::uint64_t> uptimeZeroUtcMs_;
  std::uint32_t lastStatusMs_{0};
};

}  // namespace smart_safety

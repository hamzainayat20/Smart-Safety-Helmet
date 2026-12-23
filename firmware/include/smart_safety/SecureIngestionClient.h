#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "smart_safety/LoRaAuthentication.h"

namespace smart_safety {

// Staging transport. It reads a unique helmet identity, Wi-Fi credentials,
// endpoint, HMAC key, and TLS root CA from NVS. It never contains credentials
// in source or build flags and never writes Realtime Database directly.
class SecureIngestionClient {
 public:
  SecureIngestionClient();
  ~SecureIngestionClient();

  SecureIngestionClient(const SecureIngestionClient&) = delete;
  SecureIngestionClient& operator=(const SecureIngestionClient&) = delete;

  bool begin();
  bool enqueue(std::string eventId, std::string canonicalJson);
  bool configured() const;
  // True when nothing is waiting to be uploaded.
  bool idle() const;
  bool timeSynchronized() const;
  // True while Wi-Fi is connected and the last upload reached the server. Any
  // HTTP answer (even an error) or a slow server counts as reached, because
  // another transport to the same server would not help.
  bool networkUp() const;
  std::uint64_t utcNowMs() const;
  const std::string& helmetId() const;
  // Packet authentication derived from the stored helmet secret, which itself
  // never leaves this class. Absent when the device is not provisioned.
  std::optional<LoRaAuthenticator> loRaAuthenticator() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace smart_safety

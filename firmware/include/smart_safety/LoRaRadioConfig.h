#pragma once

#include <LoRa.h>
#include <SPI.h>

namespace smart_safety {

// Ra-02 wiring and radio settings. Board A and Board B must use the same ones.
inline constexpr int kLoRaSckPin = 18;
inline constexpr int kLoRaMisoPin = 19;
inline constexpr int kLoRaMosiPin = 23;
inline constexpr int kLoRaNssPin = 33;
inline constexpr int kLoRaResetPin = 25;
inline constexpr int kLoRaDio0Pin = 26;

inline bool beginLoRaRadio() {
  SPI.begin(kLoRaSckPin, kLoRaMisoPin, kLoRaMosiPin, kLoRaNssPin);
  LoRa.setPins(kLoRaNssPin, kLoRaResetPin, kLoRaDio0Pin);
  if (!LoRa.begin(433E6)) return false;
  LoRa.setSyncWord(0x12);
  LoRa.setSpreadingFactor(7);
  LoRa.setSignalBandwidth(125E3);
  LoRa.setCodingRate4(5);
  LoRa.enableCrc();
  // Low bench-test power reduces current and avoids unnecessarily strong RF.
  // Both boards transmit: Board A telemetry, Board B ACKs.
  LoRa.setTxPower(10);
  return true;
}

}  // namespace smart_safety

#include "smart_safety/SoftwareI2cBus.h"

namespace smart_safety {
namespace {

constexpr std::uint32_t kHalfPeriodUs = 5;       // 100 kHz, as before
constexpr std::uint32_t kMaximumStretchUs = 200;  // for one clock pulse

}  // namespace

bool SoftwareI2cBus::releaseClock() {
  lines_.setScl(true);
  for (std::uint32_t waited = 0; !lines_.scl(); ++waited) {
    if (waited >= kMaximumStretchUs) return false;
    lines_.delayUs(1);
  }
  return true;
}

// A sensor interrupted in the middle of a byte can hold SDA low. Up to nine
// clock pulses let it finish.
bool SoftwareI2cBus::freeBus() {
  lines_.setSda(true);
  if (!releaseClock()) return false;
  lines_.delayUs(kHalfPeriodUs);
  for (int pulse = 0; pulse < 9 && !lines_.sda(); ++pulse) {
    lines_.setScl(false);
    lines_.delayUs(kHalfPeriodUs);
    if (!releaseClock()) return false;
    lines_.delayUs(kHalfPeriodUs);
  }
  return lines_.sda();
}

// Also used as a repeated start: entered with SCL low or with an idle bus.
bool SoftwareI2cBus::start() {
  lines_.setSda(true);
  lines_.delayUs(kHalfPeriodUs);
  if (!releaseClock()) return false;
  lines_.delayUs(kHalfPeriodUs);
  if (!lines_.sda()) return false;
  lines_.setSda(false);
  lines_.delayUs(kHalfPeriodUs);
  lines_.setScl(false);
  return true;
}

bool SoftwareI2cBus::stop() {
  lines_.setScl(false);
  lines_.setSda(false);
  lines_.delayUs(kHalfPeriodUs);
  const bool clockReleased = releaseClock();
  lines_.delayUs(kHalfPeriodUs);
  lines_.setSda(true);
  lines_.delayUs(kHalfPeriodUs);
  return clockReleased && lines_.sda();
}

bool SoftwareI2cBus::sendBit(bool bit) {
  lines_.setSda(bit);
  lines_.delayUs(kHalfPeriodUs);
  if (!releaseClock()) return false;
  lines_.delayUs(kHalfPeriodUs);
  // The sensor never drives SDA here, so a different level is a disturbance.
  const bool intact = lines_.sda() == bit;
  lines_.setScl(false);
  return intact;
}

bool SoftwareI2cBus::receiveBit(bool& bit) {
  lines_.setSda(true);
  lines_.delayUs(kHalfPeriodUs);
  if (!releaseClock()) return false;
  // Three samples in the stable part of the bit reject a short spike.
  int high = 0;
  for (int sample = 0; sample < 3; ++sample) {
    lines_.delayUs(1);
    if (lines_.sda()) ++high;
  }
  lines_.delayUs(kHalfPeriodUs - 3);
  lines_.setScl(false);
  bit = high >= 2;
  return true;
}

bool SoftwareI2cBus::sendByte(std::uint8_t value) {
  for (int bit = 7; bit >= 0; --bit) {
    if (!sendBit(((value >> bit) & 1) != 0)) return false;
  }
  bool notAcknowledged = true;
  return receiveBit(notAcknowledged) && !notAcknowledged;
}

bool SoftwareI2cBus::receiveByte(std::uint8_t& value, bool acknowledge) {
  value = 0;
  for (int index = 0; index < 8; ++index) {
    bool bit = false;
    if (!receiveBit(bit)) return false;
    value = static_cast<std::uint8_t>((value << 1) | (bit ? 1 : 0));
  }
  return sendBit(!acknowledge);
}

bool SoftwareI2cBus::readOnce(std::uint8_t deviceAddress,
                              std::uint8_t startRegister,
                              std::uint8_t* output, std::size_t length) {
  const auto address = static_cast<std::uint8_t>(deviceAddress << 1);
  bool ok = freeBus() && start() && sendByte(address) &&
            sendByte(startRegister) && start() &&
            sendByte(static_cast<std::uint8_t>(address | 1));
  for (std::size_t index = 0; ok && index < length; ++index) {
    ok = receiveByte(output[index], index + 1 < length);
  }
  return stop() && ok;
}

bool SoftwareI2cBus::readRegisters(std::uint8_t deviceAddress,
                                   std::uint8_t startRegister,
                                   std::uint8_t* output, std::size_t length) {
  if (output == nullptr || length == 0) return false;
  if (readOnce(deviceAddress, startRegister, output, length)) return true;
  if (!readOnce(deviceAddress, startRegister, output, length)) return false;
  ++recoveredReads_;
  return true;
}

bool SoftwareI2cBus::readRegister(std::uint8_t deviceAddress,
                                  std::uint8_t registerAddress,
                                  std::uint8_t& value) {
  return readRegisters(deviceAddress, registerAddress, &value, 1);
}

bool SoftwareI2cBus::writeRegister(std::uint8_t deviceAddress,
                                   std::uint8_t registerAddress,
                                   std::uint8_t value) {
  const bool ok = freeBus() && start() &&
                  sendByte(static_cast<std::uint8_t>(deviceAddress << 1)) &&
                  sendByte(registerAddress) && sendByte(value);
  return stop() && ok;
}

}  // namespace smart_safety

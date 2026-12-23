#pragma once

#include <cstddef>
#include <cstdint>

#include "smart_safety/HardwareInterfaces.h"

namespace smart_safety {

// The two open-drain bus lines. Writing true releases a line (the pull-up
// takes it high); writing false pulls it low.
class I2cLines {
 public:
  virtual ~I2cLines() = default;
  virtual void setScl(bool released) = 0;
  virtual void setSda(bool released) = 0;
  virtual bool scl() = 0;
  virtual bool sda() = 0;
  virtual void delayUs(std::uint32_t us) = 0;
};

// I2C master for the motion sensor with a strict time limit.
//
// The ESP32 driver waits at least 1000 ms when a disturbance on the wires
// makes its hardware stop responding, whatever timeout is configured. That is
// 50 missed motion samples. Here every wait is bounded, so a disturbed read
// ends within a few milliseconds and is repeated once in the same 20 ms slot.
class SoftwareI2cBus final : public I2cBus {
 public:
  explicit SoftwareI2cBus(I2cLines& lines) : lines_(lines) {}

  // Every wait already has a fixed limit.
  void setTimeoutMs(std::uint32_t) override {}

  bool readRegister(std::uint8_t deviceAddress, std::uint8_t registerAddress,
                    std::uint8_t& value) override;
  bool writeRegister(std::uint8_t deviceAddress, std::uint8_t registerAddress,
                     std::uint8_t value) override;
  bool readRegisters(std::uint8_t deviceAddress, std::uint8_t startRegister,
                     std::uint8_t* output, std::size_t length) override;

  // Reads that failed once and then succeeded: an early sign of a loose wire.
  std::uint32_t recoveredReads() const { return recoveredReads_; }

 private:
  bool readOnce(std::uint8_t deviceAddress, std::uint8_t startRegister,
                std::uint8_t* output, std::size_t length);
  bool freeBus();
  bool start();
  bool stop();
  bool releaseClock();
  bool sendBit(bool bit);
  bool receiveBit(bool& bit);
  bool sendByte(std::uint8_t value);  // false when not acknowledged
  bool receiveByte(std::uint8_t& value, bool acknowledge);

  I2cLines& lines_;
  std::uint32_t recoveredReads_{0};
};

}  // namespace smart_safety

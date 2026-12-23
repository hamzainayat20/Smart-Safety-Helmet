#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <random>

#include "smart_safety/MpuSensor.h"
#include "smart_safety/SoftwareI2cBus.h"

using namespace smart_safety;

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

// An MPU at the electrical level: it reacts only to edges on SCL and SDA.
class SimulatedMpu final : public I2cLines {
 public:
  std::array<std::uint8_t, 128> registers{};
  std::uint8_t address{0x68};
  bool present{true};
  bool sclStuckLow{false};
  bool sdaStuckLow{false};
  std::uint64_t timeUs{0};
  // Called on every master action; may disturb the lines.
  std::function<void(SimulatedMpu&)> disturb;

  void setScl(bool released) override { masterScl_ = released; update(); }
  void setSda(bool released) override { masterSda_ = released; update(); }
  bool scl() override { return masterScl_ && !sclStuckLow; }
  bool sda() override { return masterSda_ && slaveSda_ && !sdaStuckLow; }
  void delayUs(std::uint32_t us) override { timeUs += us; update(); }

  // Leaves the sensor holding SDA low, as after an ESP32 reset during a read.
  void holdSdaMidByte() {
    state_ = State::kSending;
    shift_ = 0x00;
    bits_ = 3;
    slaveSda_ = false;
  }

 private:
  enum class State { kIdle, kReceiving, kAcking, kSending, kAwaitingAck };

  void update() {
    if (disturb && !inside_) {
      inside_ = true;
      disturb(*this);
      inside_ = false;
    }
    const bool newScl = scl();
    const bool newSda = sda();
    if (lastScl_ && newScl && newSda != lastSda_ && present) {
      if (!newSda) {  // START
        state_ = State::kReceiving;
        bits_ = 0;
        shift_ = 0;
        addressed_ = false;
      } else {  // STOP
        state_ = State::kIdle;
      }
      slaveSda_ = true;
    } else if (!lastScl_ && newScl) {
      rising(newSda);
    } else if (lastScl_ && !newScl) {
      falling();
    }
    lastScl_ = newScl;
    lastSda_ = sda();
  }

  void rising(bool level) {
    if (state_ == State::kReceiving) {
      shift_ = static_cast<std::uint8_t>((shift_ << 1) | (level ? 1 : 0));
      ++bits_;
    } else if (state_ == State::kAwaitingAck) {
      acknowledged_ = !level;
      ackSeen_ = true;
    }
  }

  void falling() {
    switch (state_) {
      case State::kReceiving:
        if (bits_ == 8) {
          if (!addressed_) {
            if ((shift_ >> 1) != address || !present) {
              state_ = State::kIdle;
              return;
            }
            addressed_ = true;
            reading_ = (shift_ & 1) != 0;
            pointerNext_ = !reading_;
          } else if (pointerNext_) {
            pointer_ = shift_ & 0x7F;
            pointerNext_ = false;
          } else {
            registers[pointer_++ & 0x7F] = shift_;
          }
          slaveSda_ = false;
          state_ = State::kAcking;
        }
        break;
      case State::kAcking:
        slaveSda_ = true;
        bits_ = 0;
        shift_ = 0;
        if (reading_) {
          load();
        } else {
          state_ = State::kReceiving;
        }
        break;
      case State::kSending:
        if (++bits_ == 8) {
          slaveSda_ = true;
          ackSeen_ = false;
          state_ = State::kAwaitingAck;
        } else {
          slaveSda_ = ((shift_ >> (7 - bits_)) & 1) != 0;
        }
        break;
      case State::kAwaitingAck:
        if (!ackSeen_) break;
        if (acknowledged_) {
          load();
        } else {
          state_ = State::kIdle;
        }
        break;
      case State::kIdle:
        break;
    }
  }

  void load() {
    shift_ = registers[pointer_++ & 0x7F];
    bits_ = 0;
    slaveSda_ = (shift_ & 0x80) != 0;
    state_ = State::kSending;
  }

  bool masterScl_{true}, masterSda_{true}, slaveSda_{true};
  bool lastScl_{true}, lastSda_{true}, inside_{false};
  State state_{State::kIdle};
  std::uint8_t shift_{0}, pointer_{0};
  int bits_{0};
  bool addressed_{false}, reading_{false}, pointerNext_{false};
  bool acknowledged_{false}, ackSeen_{false};
};

void fill(SimulatedMpu& mpu) {
  mpu.registers[0x75] = 0x70;
  for (std::uint8_t i = 0; i < 14; ++i) {
    mpu.registers[0x3B + i] = static_cast<std::uint8_t>(0x91 * (i + 1) + 7);
  }
}

bool readMotion(SoftwareI2cBus& bus, SimulatedMpu& mpu, bool& correct) {
  std::uint8_t data[14]{};
  const bool ok = bus.readRegisters(0x68, 0x3B, data, sizeof(data));
  correct = true;
  for (int i = 0; i < 14; ++i) correct &= data[i] == mpu.registers[0x3B + i];
  return ok;
}

}  // namespace

int main() {
  bool correct = false;
  {
    SimulatedMpu mpu;
    fill(mpu);
    SoftwareI2cBus bus(mpu);
    for (int i = 0; i < 200; ++i) {
      const auto before = mpu.timeUs;
      require(readMotion(bus, mpu, correct) && correct, "normal read");
      require(mpu.timeUs - before < 2000, "a normal read takes under 2 ms");
    }
    require(bus.recoveredReads() == 0, "normal reads need no repeat");
    std::uint8_t who = 0;
    require(bus.readRegister(0x68, 0x75, who) && who == 0x70, "identity");
    require(bus.writeRegister(0x68, 0x6B, 0xA5), "write");
    require(mpu.registers[0x6B] == 0xA5, "written value");
    for (int value = 0; value < 256; ++value) {
      mpu.registers[0x10] = static_cast<std::uint8_t>(value);
      require(bus.readRegister(0x68, 0x10, who) && who == value, "all values");
    }
  }
  {  // The unchanged sensor driver works on top of it.
    SimulatedMpu mpu;
    fill(mpu);
    SoftwareI2cBus bus(mpu);
    MpuSensor sensor(bus, 0x68, 100, 10, 1000, 5);
    RawImuReading reading;
    ImuReadResult result = ImuReadResult::kInitializing;
    for (std::uint32_t ms = 0; ms <= 400; ms += 20) result = sensor.read(ms, reading);
    require(result == ImuReadResult::kSample, "driver reads samples");
    require(sensor.model() == ImuModel::kMpu6500, "driver identifies MPU6500");
  }
  {  // Sensor unplugged, or a wire broken: quick failure, then recovery.
    SimulatedMpu mpu;
    fill(mpu);
    SoftwareI2cBus bus(mpu);
    mpu.present = false;
    auto before = mpu.timeUs;
    require(!readMotion(bus, mpu, correct), "absent sensor fails");
    require(mpu.timeUs - before < 1000, "absent sensor fails quickly");
    mpu.present = true;
    for (const bool clock : {true, false}) {
      (clock ? mpu.sclStuckLow : mpu.sdaStuckLow) = true;
      before = mpu.timeUs;
      require(!readMotion(bus, mpu, correct), "stuck line fails");
      require(mpu.timeUs - before < 3000, "stuck line fails quickly");
      mpu.sclStuckLow = mpu.sdaStuckLow = false;
      require(readMotion(bus, mpu, correct) && correct, "works again at once");
    }
    mpu.holdSdaMidByte();
    require(readMotion(bus, mpu, correct) && correct, "held SDA is released");
  }
  {  // One disturbance at every possible moment of a read.
    std::uint32_t recovered = 0;
    for (std::uint64_t at = 0; at < 1700; at += 3) {
      for (const bool clock : {true, false}) {
        SimulatedMpu mpu;
        fill(mpu);
        SoftwareI2cBus bus(mpu);
        mpu.disturb = [at, clock](SimulatedMpu& m) {
          const bool active = m.timeUs >= at && m.timeUs < at + 60;
          (clock ? m.sclStuckLow : m.sdaStuckLow) = active;
        };
        const bool ok = readMotion(bus, mpu, correct);
        require(mpu.timeUs < 9000, "a disturbed read fits in its slot");
        require(ok, "a single disturbance does not lose the sample");
        recovered += bus.recoveredReads();
        mpu.disturb = nullptr;
        mpu.sclStuckLow = mpu.sdaStuckLow = false;
        require(readMotion(bus, mpu, correct) && correct, "next read is clean");
      }
    }
    require(recovered > 100, "disturbances were really exercised");
  }
  {  // Continuous random noise: always bounded, and clean afterwards.
    std::mt19937 random(7);
    std::uint64_t longest = 0;
    for (int run = 0; run < 20000; ++run) {
      SimulatedMpu mpu;
      fill(mpu);
      SoftwareI2cBus bus(mpu);
      mpu.disturb = [&random](SimulatedMpu& m) {
        const auto draw = random() % 400;
        m.sclStuckLow = draw < 2;
        m.sdaStuckLow = draw >= 2 && draw < 4;
      };
      readMotion(bus, mpu, correct);
      longest = std::max(longest, mpu.timeUs);
      mpu.disturb = nullptr;
      mpu.sclStuckLow = mpu.sdaStuckLow = false;
      require(readMotion(bus, mpu, correct) && correct, "clean after noise");
    }
    require(longest < 9000, "noise can never block the 50 Hz task");
    std::cout << "longest disturbed read: " << longest << " us\n";
  }
  std::cout << "Software I2C tests passed\n";
  return 0;
}

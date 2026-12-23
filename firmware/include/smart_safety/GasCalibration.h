#pragma once

#include <cstddef>

namespace smart_safety {

// Electrical values for the planned MQ module wiring. The divider is outside
// the MQ module: module AO -> top resistor -> ADC -> bottom resistor -> GND.
struct GasElectricalConfig {
  double circuitVoltage{5.0};
  double adcFullScaleVoltage{3.3};
  int adcMaxRaw{4095};
  double dividerTopOhms{10000.0};
  double dividerBottomOhms{18000.0};
};

inline constexpr GasElectricalConfig kGasElectricalConfig{};

// Converts an ESP32 ADC count to the voltage at the module AO pin. This is an
// approximation; the calibration build uses analogReadMilliVolts() instead
// so the ESP32 core can apply its ADC calibration.
double moduleVoltageFromRaw(int raw, const GasElectricalConfig& config =
                                         kGasElectricalConfig);

// Restores module AO voltage from the voltage measured at the divider
// midpoint (the ESP32 ADC pin).
double moduleVoltageFromAdcVoltage(
    double adcVoltage,
    const GasElectricalConfig& config = kGasElectricalConfig);

// Datasheet relationship Rs/RL = (Vc - VRL) / VRL. Returning the resistance
// relative to RL avoids pretending the unknown onboard module RL is known.
double sensorResistanceOverLoad(
    double moduleOutputVoltage,
    const GasElectricalConfig& config = kGasElectricalConfig);

// Rs/R0 for the current reading. The reference must be measured on the same
// physical module and wiring: clean air for MQ-135, or 100 ppm CO at the
// specified heater phase for MQ-7.
double sensorResistanceRatio(double currentRsOverRl,
                             double referenceR0OverRl);

// Small reusable accumulator for the one-time calibration build.
class CalibrationAverage {
 public:
  void add(double value);
  std::size_t samples() const { return samples_; }
  bool hasSamples() const { return samples_ != 0; }
  double mean() const;
  void reset();

 private:
  double sum_{0.0};
  std::size_t samples_{0};
};

}  // namespace smart_safety

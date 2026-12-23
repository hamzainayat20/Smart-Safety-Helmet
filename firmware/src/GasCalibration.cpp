#include "smart_safety/GasCalibration.h"

#include <cmath>
#include <limits>

namespace smart_safety {
namespace {

double invalidValue() { return std::numeric_limits<double>::quiet_NaN(); }

bool validConfig(const GasElectricalConfig& config) {
  return std::isfinite(config.circuitVoltage) && config.circuitVoltage > 0.0 &&
         std::isfinite(config.adcFullScaleVoltage) &&
         config.adcFullScaleVoltage > 0.0 && config.adcMaxRaw > 0 &&
         std::isfinite(config.dividerTopOhms) &&
         config.dividerTopOhms > 0.0 &&
         std::isfinite(config.dividerBottomOhms) &&
         config.dividerBottomOhms > 0.0;
}

}  // namespace

double moduleVoltageFromRaw(int raw, const GasElectricalConfig& config) {
  if (!validConfig(config) || raw <= 0 || raw >= config.adcMaxRaw) {
    return invalidValue();
  }
  const double adcVoltage =
      static_cast<double>(raw) / config.adcMaxRaw *
      config.adcFullScaleVoltage;
  return moduleVoltageFromAdcVoltage(adcVoltage, config);
}

double moduleVoltageFromAdcVoltage(double adcVoltage,
                                   const GasElectricalConfig& config) {
  if (!validConfig(config) || !std::isfinite(adcVoltage) ||
      adcVoltage <= 0.0 || adcVoltage >= config.adcFullScaleVoltage) {
    return invalidValue();
  }
  return adcVoltage *
         (config.dividerTopOhms + config.dividerBottomOhms) /
         config.dividerBottomOhms;
}

double sensorResistanceOverLoad(double moduleOutputVoltage,
                                const GasElectricalConfig& config) {
  if (!validConfig(config) || !std::isfinite(moduleOutputVoltage) ||
      moduleOutputVoltage <= 0.0 ||
      moduleOutputVoltage >= config.circuitVoltage) {
    return invalidValue();
  }
  return (config.circuitVoltage - moduleOutputVoltage) /
         moduleOutputVoltage;
}

double sensorResistanceRatio(double currentRsOverRl,
                             double referenceR0OverRl) {
  if (!std::isfinite(currentRsOverRl) || currentRsOverRl <= 0.0 ||
      !std::isfinite(referenceR0OverRl) || referenceR0OverRl <= 0.0) {
    return invalidValue();
  }
  return currentRsOverRl / referenceR0OverRl;
}

void CalibrationAverage::add(double value) {
  if (!std::isfinite(value)) return;
  sum_ += value;
  ++samples_;
}

double CalibrationAverage::mean() const {
  return hasSamples() ? sum_ / static_cast<double>(samples_)
                      : invalidValue();
}

void CalibrationAverage::reset() {
  sum_ = 0.0;
  samples_ = 0;
}

}  // namespace smart_safety

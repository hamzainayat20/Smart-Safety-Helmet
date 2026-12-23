#include <Arduino.h>

#include <cmath>

#include "smart_safety/FirmwareConfig.h"
#include "smart_safety/GasCalibration.h"

#ifndef SMART_SAFETY_GAS_CALIBRATION_BUILD
#define SMART_SAFETY_GAS_CALIBRATION_BUILD 0
#endif

#if SMART_SAFETY_GAS_CALIBRATION_BUILD

namespace {

using namespace smart_safety;

constexpr unsigned long kStabilizationMs = 3UL * 60UL * 1000UL;
constexpr unsigned long kSampleIntervalMs = 1000UL;
constexpr std::size_t kCalibrationSamples = 600;

struct Channel {
  const char* name;
  int pin;
  CalibrationAverage raw;
  CalibrationAverage adcMilliVolts;
  CalibrationAverage rsOverRl;
};

Channel mq7{"MQ-7", config::kMq7AnalogPin};
Channel mq135{"MQ-135", config::kMq135AnalogPin};
unsigned long lastSampleMs = 0;
bool finished = false;

void sample(Channel& channel) {
  long rawSum = 0;
  long millivoltSum = 0;
  for (std::uint8_t index = 0; index < config::kMq7Oversample; ++index) {
    rawSum += analogRead(channel.pin);
    millivoltSum += analogReadMilliVolts(channel.pin);
  }
  const double raw = static_cast<double>(rawSum) / config::kMq7Oversample;
  const double adcMillivolts =
      static_cast<double>(millivoltSum) / config::kMq7Oversample;
  const double moduleVolts =
      moduleVoltageFromAdcVoltage(adcMillivolts / 1000.0);
  const double rsOverRl = sensorResistanceOverLoad(moduleVolts);

  if (raw <= 0.0 || raw >= 4095.0 || !std::isfinite(rsOverRl)) {
    Serial.printf("%s invalid: raw=%.1f adc=%.0f mV. Check 5 V power and "
                  "the 10k/18k divider.\n",
                  channel.name, raw, adcMillivolts);
    return;
  }
  channel.raw.add(raw);
  channel.adcMilliVolts.add(adcMillivolts);
  channel.rsOverRl.add(rsOverRl);
  Serial.printf("%s raw=%.1f adc=%.0f mV moduleAO=%.3f V Rs/RL=%.5f\n",
                channel.name, raw, adcMillivolts, moduleVolts, rsOverRl);
}

void printResult(const Channel& channel) {
  Serial.printf("\n%s RESULT (%u valid samples)\n", channel.name,
                static_cast<unsigned>(channel.raw.samples()));
  Serial.printf("averageRaw=%.1f averageAdc=%.0f mV averageRs/RL=%.6f\n",
                channel.raw.mean(), channel.adcMilliVolts.mean(),
                channel.rsOverRl.mean());
}

}  // namespace

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
  analogSetPinAttenuation(config::kMq7AnalogPin, ADC_11db);
  analogSetPinAttenuation(config::kMq135AnalogPin, ADC_11db);

  Serial.println("\nSmart Safety one-time MQ calibration utility");
  Serial.println("DO NOT USE THE RESULTS with the present 3.3 V wiring.");
  Serial.println("Required: each module at 5 V; AO through its own 10k/18k "
                 "divider; common ground; DO disconnected.");
  Serial.println("Complete the manufacturer's initial 48-hour powered aging "
                 "before collecting this ten-minute clean-air average.");
  Serial.println("Keep smoke, perfume, sanitiser and cooking fumes away.");
  Serial.println("Waiting three minutes after this firmware reset before "
                 "sampling. Keep sensor power uninterrupted.\n");
}

void loop() {
  if (finished) {
    delay(1000);
    return;
  }
  const unsigned long now = millis();
  if (now < kStabilizationMs || now - lastSampleMs < kSampleIntervalMs) {
    delay(10);
    return;
  }
  lastSampleMs = now;
  sample(mq7);
  sample(mq135);

  if (mq7.raw.samples() < kCalibrationSamples ||
      mq135.raw.samples() < kCalibrationSamples) {
    return;
  }

  printResult(mq7);
  printResult(mq135);
  Serial.println("\nUse MQ-135 averageRs/RL as its clean-air R0/RL reference.");
  Serial.printf("Set config::kMq135CleanAirR0OverRl to %.6f after reviewing "
                "the complete stable log.\n",
                mq135.rsOverRl.mean());
  Serial.println("Do NOT use the MQ-7 clean-air result as R0. The MQ-7 "
                 "datasheet defines R0 at 100 ppm CO and requires the "
                 "5 V/60 s + 1.4 V/90 s heater cycle.");
  Serial.println("Save this output with the date, temperature and humidity.");
  finished = true;
}

#endif  // SMART_SAFETY_GAS_CALIBRATION_BUILD

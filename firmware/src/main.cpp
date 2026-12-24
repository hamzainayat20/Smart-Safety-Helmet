#include <Arduino.h>
#include <DHT.h>
#include <esp_system.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <optional>
#include <string>

#include "smart_safety/ArduinoAdapters.h"
#include "smart_safety/DHT22Sensor.h"
#include "smart_safety/DisabledHardware.h"
#include "smart_safety/EventIdGenerator.h"
#include "smart_safety/FallFeatures.h"
#include "smart_safety/FirmwareConfig.h"
#include "smart_safety/MQ135AnalogSensor.h"
#include "smart_safety/MQ7AnalogSensor.h"
#include "smart_safety/MotionPipeline.h"
#include "smart_safety/MpuSensor.h"
#include "smart_safety/NonBlockingScheduler.h"
#include "smart_safety/SecureIngestionClient.h"
#include "smart_safety/SensorManager.h"
#include "smart_safety/TelemetryBuilder.h"

#if SMART_SAFETY_ENABLE_LORA_FALLBACK
#include <TinyGPSPlus.h>

#include <vector>

#include "smart_safety/GpsStatus.h"
#include "smart_safety/LoRaHelmetLink.h"
#include "smart_safety/LoRaPacketBuilder.h"
#include "smart_safety/TransportSelector.h"
#if !SMART_SAFETY_ENABLE_STAGING_NETWORK
#error "The LoRa fallback needs the Wi-Fi transport it falls back from"
#endif
#endif

#ifndef SMART_SAFETY_PROVISIONER_BUILD
#define SMART_SAFETY_PROVISIONER_BUILD 0
#endif

#ifndef SMART_SAFETY_GAS_CALIBRATION_BUILD
#define SMART_SAFETY_GAS_CALIBRATION_BUILD 0
#endif

#ifndef SMART_SAFETY_GPS_DIAGNOSTIC_BUILD
#define SMART_SAFETY_GPS_DIAGNOSTIC_BUILD 0
#endif

#ifndef SMART_SAFETY_LORA_RECEIVER_BUILD
#define SMART_SAFETY_LORA_RECEIVER_BUILD 0
#endif

#ifndef SMART_SAFETY_LORA_SENDER_BUILD
#define SMART_SAFETY_LORA_SENDER_BUILD 0
#endif

#if !SMART_SAFETY_PROVISIONER_BUILD && !SMART_SAFETY_GAS_CALIBRATION_BUILD && \
    !SMART_SAFETY_GPS_DIAGNOSTIC_BUILD && \
    !SMART_SAFETY_LORA_RECEIVER_BUILD && !SMART_SAFETY_LORA_SENDER_BUILD

namespace {

using namespace smart_safety;

static_assert(config::kMpuIntervalMs == kFallSamplePeriodMs,
              "MPU sampling must match the 50 Hz fall model contract");

DHT dht(config::kDht22Pin, DHT22);
ArduinoDht22Reader dhtReader(dht);
ArduinoAnalogInput mq7Input(config::kMq7AnalogPin);
ArduinoAnalogInput mq135Input(config::kMq135AnalogPin);
ArduinoI2cLines i2cLines(config::kI2cSdaPin, config::kI2cSclPin);
SoftwareI2cBus i2cBus(i2cLines);
DHT22Sensor dhtSensor(dhtReader, config::kDhtIntervalMs,
                      config::kDht22Installed, config::kDhtFailureBackoffMs,
                      config::kDhtFailuresBeforeBackoff);
MQ7AnalogSensor mq7Sensor(mq7Input, config::kMq7IntervalMs,
                          config::kMq7Oversample);
MQ135AnalogSensor mq135Sensor(mq135Input, config::kMq7IntervalMs,
                              config::kMq7Oversample);
SensorManager sensors(dhtSensor, mq7Sensor,
                      config::kMq135AnalogEnabled ? &mq135Sensor : nullptr);
MpuSensor mpu(i2cBus, config::kMpuAddress, config::kMpuWakeDelayMs,
              config::kI2cTimeoutMs, config::kMpuReinitIntervalMs,
              config::kMpuMaxConsecutiveFailures);
MotionPipeline motion;
SemaphoreHandle_t motionMutex = nullptr;
// 50 Hz slots the motion task could not hand to the pipeline (mutex busy).
std::atomic<std::uint32_t> droppedMotionSlots{0};
TelemetryBuilder telemetryBuilder;
UnavailableGPSManager gpsManager;
UnavailableBatteryMonitor batteryMonitor;
UnconfiguredBuzzerController buzzer;
UnconfiguredLedController led;
PeriodicTask telemetrySchedule(config::kTelemetryIntervalMs);
EventIdGenerator* eventIds = nullptr;
#if SMART_SAFETY_ENABLE_STAGING_NETWORK
SecureIngestionClient secureIngestion;
#endif

// Everything loop() needs from the motion task, copied under the mutex.
struct MotionView {
  std::optional<MotionSample> latest;
  std::uint32_t latestMs{0};
  std::optional<WindowCandidate> candidate;
  MotionStatus status{};
  bool imuReady{false};
  bool imuBackingOff{false};
  ImuModel model{ImuModel::kUnknown};
  std::uint8_t whoAmI{0};
  std::uint32_t reinitializations{0};
};

bool pendingTelemetry = false;
std::uint32_t pendingSinceMs = 0;
bool reportedImuReady = false;
bool reportedImuMissing = false;
CalibrationState reportedCalibration = CalibrationState::kCollecting;
unsigned reportedCalibrationAttempts = 1;
bool reportedMq7Rail = false;
bool reportedMq135Rail = false;

std::string bootSessionId() {
  char value[9]{};
  std::snprintf(value, sizeof(value), "%08lx",
                static_cast<unsigned long>(esp_random()));
  return value;
}

// 50 Hz sampling task. Runs above loop() priority on the application core so
// DHT reads, Serial output and telemetry building never stretch the cadence.
// The HTTPS upload runs in its own task on the other core.
void motionTask(void*) {
  TickType_t lastWake = xTaskGetTickCount();
  const TickType_t period = pdMS_TO_TICKS(kFallSamplePeriodMs);
  for (;;) {
    vTaskDelayUntil(&lastWake, period);
    const std::uint32_t nowMs = millis();
    RawImuReading reading;
    const auto result = mpu.read(nowMs, reading);
    // The timestamp is already captured, so waiting for the mutex does not
    // shift the sample in time. Only a sample that still cannot be handed
    // over is dropped; the window then restarts (it is never bridged).
    if (xSemaphoreTake(motionMutex, pdMS_TO_TICKS(15)) != pdTRUE) {
      droppedMotionSlots.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    if (result == ImuReadResult::kSample) {
      motion.onSample(reading, nowMs);
    } else if (result == ImuReadResult::kReadFailed) {
      motion.onReadFailure();
    }
    xSemaphoreGive(motionMutex);
  }
}

bool copyMotion(MotionView& view) {
  if (xSemaphoreTake(motionMutex, pdMS_TO_TICKS(50)) != pdTRUE) return false;
  view.latest = motion.latest();
  view.latestMs = motion.latestMs();
  view.candidate = motion.peekCandidate();
  view.status = motion.status();
  view.imuReady = mpu.ready();
  view.imuBackingOff = mpu.backingOff();
  view.model = mpu.model();
  view.whoAmI = mpu.detectedWhoAmI();
  view.reinitializations = mpu.reinitializations();
  xSemaphoreGive(motionMutex);
  return true;
}

void consumeCandidate(std::uint32_t windowEndMs) {
  if (xSemaphoreTake(motionMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    motion.consumeCandidate(windowEndMs);
    xSemaphoreGive(motionMutex);
  }
}

void reportTransitions(const MotionView& view) {
  if (view.imuReady && !reportedImuReady) {
    Serial.printf("IMU ready: %s (WHO_AM_I 0x%02X) at I2C 0x%02X, +/-16 g, "
                  "+/-2000 deg/s, 50 Hz.\n",
                  MpuSensor::modelName(view.model), view.whoAmI,
                  config::kMpuAddress);
    reportedImuMissing = false;
  }
  if (view.imuBackingOff && !reportedImuMissing) {
    Serial.printf("IMU unavailable (WHO_AM_I read 0x%02X; accepted 0x68 "
                  "MPU6050 or 0x70 MPU6500). Retrying every %lu ms.\n",
                  view.whoAmI,
                  static_cast<unsigned long>(config::kMpuReinitIntervalMs));
    reportedImuMissing = true;
  }
  if (view.imuReady) reportedImuMissing = false;
  reportedImuReady = view.imuReady;

  const auto& status = view.status;
  if (status.calibration == CalibrationState::kCollecting &&
      status.calibrationAttempts != reportedCalibrationAttempts) {
    Serial.printf("Gyro calibration attempt %u failed (%s); keep the board "
                  "still. Retrying.\n",
                  reportedCalibrationAttempts,
                  calibrationFailureName(status.lastCalibrationFailure));
    reportedCalibrationAttempts = status.calibrationAttempts;
  }
  if (status.calibration != reportedCalibration) {
    if (status.calibration == CalibrationState::kComplete) {
      Serial.printf("Gyro calibration complete after %u attempt(s): offsets "
                    "x=%.3f y=%.3f z=%.3f deg/s. Fall windows start now.\n",
                    status.calibrationAttempts, status.gyroOffsets.x,
                    status.gyroOffsets.y, status.gyroOffsets.z);
    } else if (status.calibration == CalibrationState::kFailed) {
      Serial.printf("Gyro calibration FAILED after %u attempts (%s). Fall "
                    "windows stay unavailable (fallWindowUnavailable). Place "
                    "the board still and press EN/RESET.\n",
                    status.calibrationAttempts,
                    calibrationFailureName(status.lastCalibrationFailure));
    }
    reportedCalibration = status.calibration;
  }

  if (mq7Sensor.lastReadAtRail() && !reportedMq7Rail) {
    Serial.println("WARNING: MQ-7 ADC reading is at a rail (0 or 4095). "
                   "Reported as mq7ReadFailed. If 4095, disconnect the MQ-7 "
                   "AO wire and verify the 10k/18k divider with a multimeter: "
                   "GPIO34 must never exceed 3.3 V.");
  }
  reportedMq7Rail = mq7Sensor.lastReadAtRail();

  if (mq135Sensor.lastReadAtRail() && !reportedMq135Rail) {
    Serial.println("WARNING: MQ-135 ADC reading is at a rail (0 or 4095). "
                   "Reported as mq135ReadFailed. If 4095, disconnect the "
                   "MQ-135 AO wire and verify the 10k/18k divider with a "
                   "multimeter: GPIO35 must never exceed 3.3 V.");
  }
  reportedMq135Rail = mq135Sensor.lastReadAtRail();
}

#if SMART_SAFETY_ENABLE_LORA_FALLBACK

HardwareSerial gpsSerial(2);
TinyGPSPlus gps;
GpsStatusMonitor gpsStatus;
std::uint32_t lastGpsStatusMs = 0;
LoRaHelmetLink loraLink;
TransportSelector transport(config::kLoRaFailoverAfterMs,
                            config::kLoRaRecoverAfterMs);
bool loraReady = false;
std::uint32_t lastLoRaLiveMs = 0;
std::uint32_t lastLoRaStatusMs = 0;
// Readings taken while Wi-Fi is down but LoRa has not taken over yet. They are
// sent over LoRa if it does, and discarded if Wi-Fi returns first, because the
// Wi-Fi buffer still holds the same readings.
std::vector<LoRaTelemetryPacket> outageReadings;
constexpr std::size_t kMaxOutageReadings = 8;

LoRaGpsReading readGps() {
  return readGpsPosition(gps, config::kGpsMaximumAgeMs);
}

// Reads whatever the module has sent and reports its state on a change and
// every 30 s. Never waits, so nothing else is delayed.
void serviceGps(std::uint32_t nowMs) {
  while (gpsSerial.available() > 0) gps.encode(gpsSerial.read());
  const auto reading = readGps();
  const bool changed =
      gpsStatus.update(gps.passedChecksum(), reading.hasFix, millis());
  if (!changed &&
      static_cast<std::uint32_t>(nowMs - lastGpsStatusMs) < 30000) {
    return;
  }
  lastGpsStatusMs = nowMs;
  const auto satellites = static_cast<unsigned>(reading.satellites);
  switch (gpsStatus.state()) {
    case GpsState::kFix:
      Serial.printf("[GPS] Position lat=%.7f lon=%.7f satellites=%u "
                    "ageMs=%lu\n",
                    reading.latitude, reading.longitude, satellites,
                    static_cast<unsigned long>(reading.fixAgeMs));
      break;
    case GpsState::kSearching:
      Serial.printf("[GPS] Searching for GPS, satellites=%u (needs open sky)\n",
                    satellites);
      break;
    case GpsState::kLost:
      Serial.printf("[GPS] Position lost, last one is %lu s old and is not "
                    "sent. Searching for GPS, satellites=%u\n",
                    static_cast<unsigned long>(gps.location.age() / 1000),
                    satellites);
      break;
    case GpsState::kNoData:
      Serial.println("[GPS] No data from the GPS module. Check its power and "
                     "GPS TX -> GPIO16.");
      break;
  }
}

LoRaTelemetryPacket makeLoRaPacket(const SensorSnapshot& snapshot,
                                   std::uint32_t nowMs) {
  LoRaPacketTime time{nowMs, std::nullopt};
  if (secureIngestion.timeSynchronized()) time.utcMs = secureIngestion.utcNowMs();
  return buildLoRaTelemetryPacket(snapshot, readGps(), time);
}

void beginLoRaFallback() {
  gpsSerial.setRxBufferSize(1024);
  gpsSerial.begin(config::kGpsBaud, SERIAL_8N1, config::kGpsRxPin,
                  config::kGpsTxPin);
  gpsStatus.begin(millis());
  lastGpsStatusMs = millis() - 30000;  // report the state at once
  const auto helmetNumber = secureIngestion.configured()
                                ? helmetNumberFromId(secureIngestion.helmetId())
                                : std::nullopt;
  if (!helmetNumber.has_value()) {
    Serial.println("[TRANSPORT] LoRa fallback OFF: the helmet is not "
                   "provisioned or its ID does not end in a number.");
    return;
  }
  const auto authenticator = secureIngestion.loRaAuthenticator();
  if (!authenticator.has_value()) {
    Serial.println("[TRANSPORT] LoRa fallback OFF: no packet signing key.");
    return;
  }
  loraReady = loraLink.begin(*helmetNumber, *authenticator);
  transport.begin(millis());
  if (!loraReady) {
    Serial.println("[TRANSPORT] LoRa fallback OFF: RA-02 did not start. Check "
                   "3.3V, GND, SCK, MISO, MOSI, NSS and RESET. Wi-Fi only.");
    return;
  }
  Serial.printf("[TRANSPORT] mode=WIFI, LoRa on standby for helmet %u.\n",
                static_cast<unsigned>(*helmetNumber));
}

// Runs the fallback. Returns true while LoRa is the live transport, in which
// case the Wi-Fi telemetry path must not run.
bool serviceLoRaFallback(const MotionView& view, std::uint32_t nowMs) {
  serviceGps(nowMs);
  if (!loraReady) return false;

  const bool networkUp = secureIngestion.networkUp();
  if (transport.update(networkUp, nowMs)) {
    if (transport.mode() == TransportMode::kLoRa) {
      Serial.println("[TRANSPORT] mode=LORA (no working Wi-Fi for 15 s)");
      for (const auto& reading : outageReadings) loraLink.store(reading);
      lastLoRaLiveMs = nowMs - config::kLoRaTelemetryIntervalMs;
      lastLoRaStatusMs = nowMs;
      pendingTelemetry = false;
    } else {
      Serial.printf("[TRANSPORT] mode=WIFI (stable for 30 s), "
                    "loraQueued=%u\n",
                    static_cast<unsigned>(loraLink.queued()));
    }
    outageReadings.clear();
  }
  if (transport.mode() == TransportMode::kWifi) {
    if (networkUp) outageReadings.clear();
    loraLink.service(LoRaHelmetLink::kNoLivePackets);  // finish any backlog
    return false;
  }

  if (static_cast<std::uint32_t>(nowMs - lastLoRaLiveMs) >=
      config::kLoRaTelemetryIntervalMs) {
    lastLoRaLiveMs = nowMs;
    SensorSnapshot snapshot = sensors.snapshot();
    snapshot.gasWarmingUp = nowMs < config::kGasWarmUpMs;
    if (view.latest.has_value() &&
        motionSampleIsFresh(nowMs, view.latestMs, config::kMotionStaleMs)) {
      snapshot.motion = view.latest;
    }
    snapshot.fallStatus = view.status.localFallStatus;
    if (view.candidate.has_value()) {
      snapshot.fallWindow =
          FallWindowEvidence{view.candidate->features, std::nullopt};
      consumeCandidate(view.candidate->windowEndMs);
    }
    loraLink.sendLive(makeLoRaPacket(snapshot, nowMs));
  }
  const std::uint32_t sinceLive = millis() - lastLoRaLiveMs;
  loraLink.service(sinceLive < config::kLoRaTelemetryIntervalMs
                       ? config::kLoRaTelemetryIntervalMs - sinceLive
                       : 0);

  if (static_cast<std::uint32_t>(nowMs - lastLoRaStatusMs) >= 10000) {
    lastLoRaStatusMs = nowMs;
    Serial.printf("[TRANSPORT] mode=LORA network=%s loraQueued=%u "
                  "windowRestarts=%lu maxLateMs=%lu droppedSlots=%lu\n",
                  networkUp ? "up" : "down",
                  static_cast<unsigned>(loraLink.queued()),
                  static_cast<unsigned long>(view.status.windowRestarts),
                  static_cast<unsigned long>(view.status.maxSampleLatenessMs),
                  static_cast<unsigned long>(
                      droppedMotionSlots.load(std::memory_order_relaxed)));
  }
  return true;
}

#endif  // SMART_SAFETY_ENABLE_LORA_FALLBACK

}  // namespace

void setup() {
  Serial.begin(115200);
  i2cLines.begin();
  if (config::kDht22Installed) dht.begin();
  mq7Input.begin();
  if (config::kMq135AnalogEnabled) mq135Input.begin();

  Serial.printf("\nSmart Safety Helmet firmware %s (telemetry schema %s).\n",
                config::kFirmwareVersion, config::kSchemaVersion);
  Serial.println("Prototype only: not certified PPE. Fall/gas detection is "
                 "not guaranteed.");
  Serial.println("Keep the board completely still for gyro calibration "
                 "(about 2 s after the IMU is ready).");

  if (!config::kDht22Installed) {
    Serial.println("DHT22 marked not installed (kDht22Installed=false): not "
                   "polled, reported as dhtReadFailed.");
  }

  const auto nowMs = millis();
  sensors.begin(nowMs);
  telemetrySchedule.reset(nowMs);
  mpu.begin(nowMs);
  motionMutex = xSemaphoreCreateMutex();
  if (motionMutex == nullptr ||
      xTaskCreatePinnedToCore(motionTask, "motion-50hz", 6144, nullptr, 3,
                              nullptr, 1) != pdPASS) {
    Serial.println("FATAL: motion task could not start; motion unavailable.");
  }

#if SMART_SAFETY_ENABLE_STAGING_NETWORK
  const bool transportConfigured = secureIngestion.begin();
  const std::string helmetId = transportConfigured
                                   ? secureIngestion.helmetId()
                                   : config::kHelmetIdPlaceholder;
#else
  const bool transportConfigured = false;
  const std::string helmetId = config::kHelmetIdPlaceholder;
#endif
  static EventIdGenerator generator(helmetId, bootSessionId());
  eventIds = &generator;

  Serial.println(
      transportConfigured
          ? "Staging telemetry transport enabled (HMAC-signed HTTPS to AWS)."
          : "Telemetry transport disabled; local diagnostics only.");
#if SMART_SAFETY_ENABLE_STAGING_NETWORK
  if (!transportConfigured) {
    Serial.println("Device is not provisioned (NVS ss_device incomplete). Run "
                   "the esp32dev_provisioner build first.");
  }
#endif
#if SMART_SAFETY_ENABLE_LORA_FALLBACK
  beginLoRaFallback();
#endif
}

void loop() {
  const auto nowMs = millis();
  sensors.poll(nowMs);

  MotionView view;
  if (motionMutex == nullptr || !copyMotion(view)) {
    delay(1);
    return;
  }
  reportTransitions(view);

#if SMART_SAFETY_ENABLE_LORA_FALLBACK
  if (serviceLoRaFallback(view, nowMs)) {
    delay(1);
    return;
  }
#endif

  if (!pendingTelemetry && telemetrySchedule.due(nowMs) && eventIds != nullptr) {
    pendingTelemetry = true;
    pendingSinceMs = nowMs;
  }
  if (!pendingTelemetry) {
    delay(1);
    return;
  }

  SensorSnapshot snapshot = sensors.snapshot();
  snapshot.gasWarmingUp = nowMs < config::kGasWarmUpMs;
  if (view.latest.has_value() &&
      motionSampleIsFresh(nowMs, view.latestMs, config::kMotionStaleMs)) {
    snapshot.motion = view.latest;
  }
  snapshot.fallStatus = view.status.localFallStatus;

  // The deployed contract only accepts instantaneous axes within +/-2 g and
  // +/-250 deg/s. Wait briefly for an in-range sample rather than sending
  // clipped values or a false mpuReadFailed.
  if (snapshot.motion.has_value() &&
      !TelemetryBuilder::motionWithinIngestionContract(*snapshot.motion) &&
      static_cast<std::uint32_t>(nowMs - pendingSinceMs) <
          config::kTelemetryDeferralMaxMs) {
    delay(1);
    return;
  }

#if SMART_SAFETY_ENABLE_STAGING_NETWORK
  const bool timeSynchronized = secureIngestion.timeSynchronized();
  const std::uint64_t utcNowMs = secureIngestion.utcNowMs();
  const std::string helmetId = secureIngestion.configured()
                                   ? secureIngestion.helmetId()
                                   : config::kHelmetIdPlaceholder;
#else
  const bool timeSynchronized = false;
  const std::uint64_t utcNowMs = 0;
  const std::string helmetId = config::kHelmetIdPlaceholder;
#endif

  if (view.candidate.has_value()) {
    FallWindowEvidence evidence{view.candidate->features, std::nullopt};
    const auto ageMs =
        static_cast<std::uint32_t>(nowMs - view.candidate->windowEndMs);
    if (timeSynchronized && utcNowMs >= ageMs) {
      evidence.windowEndTimestampMs = utcNowMs - ageMs;
    }
    snapshot.fallWindow = evidence;
  }

#if SMART_SAFETY_ENABLE_LORA_FALLBACK
  if (loraReady && !secureIngestion.networkUp()) {
    if (outageReadings.size() == kMaxOutageReadings) {
      outageReadings.erase(outageReadings.begin());
    }
    outageReadings.push_back(makeLoRaPacket(snapshot, nowMs));
  }
#endif

#if SMART_SAFETY_ENABLE_LORA_FALLBACK
  const auto position = readGps();
  if (position.hasFix && timeSynchronized && utcNowMs > position.fixAgeMs) {
    snapshot.location = GpsPosition{position.latitude, position.longitude,
                                    utcNowMs - position.fixAgeMs};
  }
#endif

  const auto eventId = eventIds->next();
  const TelemetryMetadata metadata{
      eventId, helmetId,
      timeSynchronized ? std::optional<std::uint64_t>(utcNowMs) : std::nullopt,
      timeSynchronized, config::kFirmwareVersion};
  const auto record = telemetryBuilder.build(metadata, snapshot);
  Serial.print("LOCAL ");
  Serial.println(record.json.c_str());
  Serial.printf("STATUS imu=%s whoami=0x%02X calibration=%s window=%u/%u "
                "windowRestarts=%lu saturatedWindows=%lu imuReadFailures=%lu "
                "imuReinit=%lu maxLateMs=%lu lastRestartDevMs=%ld "
                "droppedSlots=%lu imuRepeatedReads=%lu\n",
                MpuSensor::modelName(view.model), view.whoAmI,
                calibrationStateName(view.status.calibration),
                static_cast<unsigned>(view.status.windowFill),
                static_cast<unsigned>(kFallWindowSamples),
                static_cast<unsigned long>(view.status.windowRestarts),
                static_cast<unsigned long>(view.status.saturatedWindows),
                static_cast<unsigned long>(view.status.readFailures),
                static_cast<unsigned long>(view.reinitializations),
                static_cast<unsigned long>(view.status.maxSampleLatenessMs),
                static_cast<long>(view.status.lastRestartDeviationMs),
                static_cast<unsigned long>(
                    droppedMotionSlots.load(std::memory_order_relaxed)),
                static_cast<unsigned long>(i2cBus.recoveredReads()));

  bool keepCandidate = false;
#if SMART_SAFETY_ENABLE_STAGING_NETWORK
  if (secureIngestion.configured()) {
    const auto ingestion = telemetryBuilder.buildIngestion(metadata, snapshot);
    if (ingestion.json.has_value()) {
      const bool queued = secureIngestion.enqueue(eventId, *ingestion.json);
      Serial.printf("UPLOAD %s event=%s bytes=%u fallWindow=%s\n",
                    queued ? "queued" : "queue-failed", eventId.c_str(),
                    static_cast<unsigned>(ingestion.json->size()),
                    ingestion.json->find("\"fallFeatures\"") != std::string::npos
                        ? "included"
                        : "unavailable");
    } else {
      Serial.printf("UPLOAD skipped event=%s reason=%s\n", eventId.c_str(),
                    ingestionBlockName(ingestion.block));
      // A window blocked only by momentary motion range is kept for retry.
      keepCandidate =
          ingestion.block == IngestionBlock::kMotionOutsideContractRange;
    }
  }
#endif
  if (view.candidate.has_value() && !keepCandidate) {
    consumeCandidate(view.candidate->windowEndMs);
  }
  pendingTelemetry = false;
}

#endif  // normal helmet firmware build

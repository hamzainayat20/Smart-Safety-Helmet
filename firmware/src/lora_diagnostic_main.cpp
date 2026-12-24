#include <Arduino.h>

#ifndef SMART_SAFETY_LORA_RECEIVER_BUILD
#define SMART_SAFETY_LORA_RECEIVER_BUILD 0
#endif

// Adds cloud forwarding to the Board B receiver.
#ifndef SMART_SAFETY_LORA_GATEWAY_BUILD
#define SMART_SAFETY_LORA_GATEWAY_BUILD 0
#endif

#ifndef SMART_SAFETY_LORA_SENDER_BUILD
#define SMART_SAFETY_LORA_SENDER_BUILD 0
#endif

#if SMART_SAFETY_LORA_RECEIVER_BUILD || SMART_SAFETY_LORA_SENDER_BUILD

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

#include "smart_safety/LoRaAckPacket.h"
#include "smart_safety/LoRaDuplicateFilter.h"
#include "smart_safety/LoRaOfflineQueue.h"
#include "smart_safety/LoRaRadioConfig.h"
#include "smart_safety/LoRaTelemetryPacket.h"

#if SMART_SAFETY_LORA_GATEWAY_BUILD
#include "smart_safety/LoRaGateway.h"
#endif

#if SMART_SAFETY_LORA_SENDER_BUILD
#include <DHT.h>
#include <TinyGPSPlus.h>
#include <Wire.h>
#include <esp_system.h>

#include "smart_safety/ArduinoAdapters.h"
#include "smart_safety/DHT22Sensor.h"
#include "smart_safety/FirmwareConfig.h"
#include "smart_safety/MQ135AnalogSensor.h"
#include "smart_safety/MQ7AnalogSensor.h"
#include "smart_safety/MotionPipeline.h"
#include "smart_safety/MpuSensor.h"
#include "smart_safety/SensorManager.h"
#endif

namespace {

using smart_safety::kLoRaNssPin;

constexpr unsigned long kSendIntervalMs = 2000;
// Board B waits this long before replying so Board A can switch to receive.
constexpr unsigned long kAckTurnaroundMs = 10;

bool radioReady = false;
unsigned long lastSendMs = 0;
std::uint32_t packetNumber = 0;

#if SMART_SAFETY_LORA_SENDER_BUILD

using namespace smart_safety;

static_assert(config::kMpuIntervalMs == kFallSamplePeriodMs,
              "LoRa sender must preserve the 50 Hz fall-model contract");

constexpr int kGpsRxPin = 16;
constexpr int kGpsTxPin = 17;
constexpr unsigned long kGpsBaud = 9600;
constexpr std::uint32_t kGpsMaximumFixAgeMs = 10000;
constexpr std::uint32_t kGpsMaximumSatelliteAgeMs = 10000;

DHT dht(config::kDht22Pin, DHT22);
ArduinoDht22Reader dhtReader(dht);
ArduinoAnalogInput mq7Input(config::kMq7AnalogPin);
ArduinoAnalogInput mq135Input(config::kMq135AnalogPin);
ArduinoTwoWireBus i2cBus(Wire);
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
HardwareSerial gpsSerial(2);
TinyGPSPlus gps;
std::uint32_t sessionId = 0;
LoRaDeliveryTracker delivery;
LoRaTelemetryPacket pendingPacket;
bool pendingFromQueue = false;
LoRaOfflineQueue offlineQueue;
// True after an ACK, false after an undelivered packet. Stored packets are
// sent only while it is true, so an outage is probed by live packets alone.
bool linkUp = false;
unsigned long lastExchangeMs = 0;
std::uint32_t ackedPackets = 0;
std::uint32_t retriesSent = 0;
std::uint32_t lostPackets = 0;

// One stored packet gets one attempt: about 150 ms on air plus the ACK wait,
// with margin, must fit before the next live packet is due.
constexpr unsigned long kQueuedExchangeMs =
    150 + LoRaDeliveryTracker::kAckTimeoutMs + 100;
constexpr unsigned long kQueuedGapMs = 50;

// Worst case (every attempt unanswered, about 150 ms on air each) must finish
// before the next scheduled packet.
static_assert(LoRaDeliveryTracker::kMaxAttempts *
                          (150 + LoRaDeliveryTracker::kAckTimeoutMs) +
                      LoRaDeliveryTracker::kRetryDelaysMs[0] +
                      LoRaDeliveryTracker::kRetryDelaysMs[1] <
                  kSendIntervalMs,
              "LoRa retries must fit inside the telemetry interval");

void motionTask(void*) {
  TickType_t lastWake = xTaskGetTickCount();
  const TickType_t period = pdMS_TO_TICKS(kFallSamplePeriodMs);
  for (;;) {
    vTaskDelayUntil(&lastWake, period);
    const std::uint32_t nowMs = millis();
    RawImuReading reading;
    const auto result = mpu.read(nowMs, reading);
    if (xSemaphoreTake(motionMutex, pdMS_TO_TICKS(15)) != pdTRUE) continue;
    if (result == ImuReadResult::kSample) {
      motion.onSample(reading, nowMs);
    } else if (result == ImuReadResult::kReadFailed) {
      motion.onReadFailure();
    }
    xSemaphoreGive(motionMutex);
  }
}

std::optional<std::uint16_t> scaleUnsigned16(double value, double scale) {
  if (!std::isfinite(value) || value < 0) return std::nullopt;
  const double scaled = std::round(value * scale);
  if (scaled < 0 || scaled >= kLoRaMissingUnsigned16) return std::nullopt;
  return static_cast<std::uint16_t>(scaled);
}

std::uint16_t sensorFaultBitmap(const SensorSnapshot& snapshot,
                                bool gpsHasFix, bool fallFeaturesValid) {
  constexpr std::array<SensorFault, 11> kFaultOrder = {
      SensorFault::kMpuReadFailed,
      SensorFault::kDhtReadFailed,
      SensorFault::kMq7ReadFailed,
      SensorFault::kMq7Uncalibrated,
      SensorFault::kMq7HeaterStateUnknown,
      SensorFault::kMq135ReadFailed,
      SensorFault::kMq135Uncalibrated,
      SensorFault::kMq135HeaterStateUnknown,
      SensorFault::kFallWindowUnavailable,
      SensorFault::kGpsUnavailable,
      SensorFault::kBatteryUnavailable,
  };
  std::uint16_t bitmap = 0;
  for (const auto& faultName : deriveSensorFaults(snapshot)) {
    for (std::size_t bit = 0; bit < kFaultOrder.size(); ++bit) {
      if (faultName == sensorFaultName(kFaultOrder[bit])) {
        bitmap |= static_cast<std::uint16_t>(1u << bit);
        break;
      }
    }
  }
  if (gpsHasFix) {
    bitmap &= static_cast<std::uint16_t>(
        ~(1u << static_cast<unsigned>(SensorFault::kGpsUnavailable)));
  }
  // deriveSensorFaults() also requires a UTC window timestamp, which this
  // sender does not have. The nine features themselves are real and present.
  if (fallFeaturesValid) {
    bitmap &= static_cast<std::uint16_t>(
        ~(1u << static_cast<unsigned>(SensorFault::kFallWindowUnavailable)));
  }
  return bitmap;
}

bool encodeFallFeatures(const FallFeatures& features,
                        std::array<std::uint16_t, 9>& output) {
  const std::array<std::optional<std::uint16_t>, 9> scaled = {
      scaleUnsigned16(features.accMean, 1000.0),
      scaleUnsigned16(features.accStd, 1000.0),
      scaleUnsigned16(features.accMin, 1000.0),
      scaleUnsigned16(features.accMax, 1000.0),
      scaleUnsigned16(features.gyroMean, 10.0),
      scaleUnsigned16(features.gyroStd, 10.0),
      scaleUnsigned16(features.gyroMax, 10.0),
      scaleUnsigned16(features.jerkMean, 10.0),
      scaleUnsigned16(features.jerkMax, 10.0),
  };
  for (const auto& value : scaled) {
    if (!value.has_value()) return false;
  }
  for (std::size_t index = 0; index < scaled.size(); ++index) {
    output[index] = *scaled[index];
  }
  return true;
}

LoRaTelemetryPacket makeLivePacket(std::uint32_t sequence,
                                   std::uint32_t nowMs) {
  LoRaTelemetryPacket packet;
  packet.helmetNumber = 1;
  packet.sessionId = sessionId;
  packet.sequence = sequence;
  packet.reason = LoRaPacketReason::kScheduledTelemetry;
  // No UTC on this board yet, so kLoRaTimeValid stays clear: uptime seconds.
  packet.deviceTimestampSeconds = nowMs / 1000;

  SensorSnapshot snapshot = sensors.snapshot();
  snapshot.gasWarmingUp = nowMs < config::kGasWarmUpMs;
  if (snapshot.gasWarmingUp) packet.flags |= kLoRaGasWarmingUp;

  std::optional<WindowCandidate> candidate;
  std::optional<MotionSample> latestMotion;
  std::uint32_t latestMotionMs = 0;
  MotionStatus motionStatus;
  if (motionMutex != nullptr &&
      xSemaphoreTake(motionMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    candidate = motion.peekCandidate();
    latestMotion = motion.latest();
    latestMotionMs = motion.latestMs();
    motionStatus = motion.status();
    xSemaphoreGive(motionMutex);
  }
  if (latestMotion.has_value() &&
      motionSampleIsFresh(nowMs, latestMotionMs, config::kMotionStaleMs)) {
    snapshot.motion = latestMotion;
  }
  snapshot.fallStatus = motionStatus.localFallStatus;
  packet.localFallStatus =
      static_cast<std::uint8_t>(motionStatus.localFallStatus);

  if (snapshot.temperatureC.has_value()) {
    const double scaled = std::round(*snapshot.temperatureC * 100.0);
    if (scaled > std::numeric_limits<std::int16_t>::min() &&
        scaled <= std::numeric_limits<std::int16_t>::max()) {
      packet.temperatureCentiC = static_cast<std::int16_t>(scaled);
      packet.flags |= kLoRaTemperatureValid;
    }
  }
  if (snapshot.humidityPct.has_value()) {
    const auto scaled = scaleUnsigned16(*snapshot.humidityPct, 100.0);
    if (scaled.has_value()) {
      packet.humidityCentiPct = *scaled;
      packet.flags |= kLoRaHumidityValid;
    }
  }
  if (snapshot.mq7Raw.has_value()) {
    packet.mq7Raw = static_cast<std::uint16_t>(*snapshot.mq7Raw);
    packet.flags |= kLoRaMq7RawValid;
  }
  if (snapshot.mq135Raw.has_value()) {
    packet.mq135Raw = static_cast<std::uint16_t>(*snapshot.mq135Raw);
    packet.flags |= kLoRaMq135RawValid;
  }
  if (candidate.has_value() &&
      encodeFallFeatures(candidate->features, packet.fallFeaturesScaled)) {
    packet.flags |= kLoRaFallFeaturesValid;
    snapshot.fallWindow =
        FallWindowEvidence{candidate->features, std::nullopt};
    if (xSemaphoreTake(motionMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      motion.consumeCandidate(candidate->windowEndMs);
      xSemaphoreGive(motionMutex);
    }
  }

  const bool gpsHasFix =
      gps.location.isValid() && gps.location.age() <= kGpsMaximumFixAgeMs;
  // A count that stopped updating (for example, GPS unplugged) is not current.
  if (gps.satellites.isValid() &&
      gps.satellites.age() <= kGpsMaximumSatelliteAgeMs) {
    packet.gpsSatellites = static_cast<std::uint8_t>(
        std::min<std::uint32_t>(gps.satellites.value(), 255));
  }
  if (gpsHasFix) {
    packet.latitudeE7 =
        static_cast<std::int32_t>(std::llround(gps.location.lat() * 1.0e7));
    packet.longitudeE7 =
        static_cast<std::int32_t>(std::llround(gps.location.lng() * 1.0e7));
    packet.gpsFixAgeSeconds = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(gps.location.age() / 1000,
                                kLoRaMissingUnsigned16 - 1));
    packet.flags |= kLoRaGpsValid;
  }

  packet.sensorFaultBitmap =
      sensorFaultBitmap(snapshot, gpsHasFix,
                        (packet.flags & kLoRaFallFeaturesValid) != 0);
  // Calibrated gas fields and flags remain unset until real per-module
  // calibration values exist. Raw ADC readings above are always transported.
  return packet;
}

void beginLiveSensors() {
  Wire.begin(config::kI2cSdaPin, config::kI2cSclPin);
  Wire.setClock(100000);
  if (config::kDht22Installed) dht.begin();
  mq7Input.begin();
  if (config::kMq135AnalogEnabled) mq135Input.begin();
  const auto nowMs = millis();
  sensors.begin(nowMs);
  mpu.begin(nowMs);
  gpsSerial.setRxBufferSize(1024);
  gpsSerial.begin(kGpsBaud, SERIAL_8N1, kGpsRxPin, kGpsTxPin);
  sessionId = esp_random();
  motionMutex = xSemaphoreCreateMutex();
  if (motionMutex == nullptr ||
      xTaskCreatePinnedToCore(motionTask, "lora-motion-50hz", 6144, nullptr, 3,
                              nullptr, 1) != pdPASS) {
    Serial.println("[SENSOR ERROR] Motion sampling task could not start.");
  }
  Serial.println(
      "[SENSORS] Live DHT22, MQ raw ADC, MPU features and GPS state enabled.");
  Serial.println(
      "[SENSORS] Keep the helmet still for initial gyro calibration.");
}

// Switches the radio to receive straight after a transmission. A leftover
// packet from an earlier wait is dropped so that listening really starts.
void startAckListening() {
  if (LoRa.parsePacket() > 0) {
    while (LoRa.available()) (void)LoRa.read();
    (void)LoRa.parsePacket();
  }
}

// Sends 80 bytes (about 144 ms, loop() only; the motion task preempts it) and
// starts listening before returning.
int transmit(const LoRaTelemetryBytes& bytes, std::size_t& written) {
  LoRa.beginPacket();
  written = LoRa.write(bytes.data(), bytes.size());
  const int result = LoRa.endPacket();
  startAckListening();
  return result;
}

// Possible-fall evidence, kept longest in the queue. This only sets storage
// priority: it is not a fall decision, which stays with the cloud model.
bool isPossibleFall(const LoRaTelemetryPacket& packet) {
  const auto status = static_cast<FallStatus>(packet.localFallStatus);
  if (status == FallStatus::kImpactDetected ||
      status == FallStatus::kStillnessCandidate ||
      status == FallStatus::kConfirmed || status == FallStatus::kCooldown) {
    return true;
  }
  constexpr std::size_t kAccMaxIndex = 3;
  return (packet.flags & kLoRaFallFeaturesValid) != 0 &&
         packet.fallFeaturesScaled[kAccMaxIndex] >=
             FallDetectionConfig{}.impactThresholdG * 1000.0;
}

// The pending packet was not acknowledged. A live packet is stored; one that
// came from the queue is simply still there.
void keepUndelivered() {
  linkUp = false;
  lastExchangeMs = millis();
  if (pendingFromQueue) {
    Serial.printf("[LORA QUEUE KEPT] sequence=%lu queued=%u\n",
                  static_cast<unsigned long>(pendingPacket.sequence),
                  static_cast<unsigned>(offlineQueue.size()));
    return;
  }
  const bool important = isPossibleFall(pendingPacket);
  const auto dropped = offlineQueue.push(pendingPacket, important);
  Serial.printf(
      "[LORA QUEUED] sequence=%lu attempts=%u possibleFall=%s queued=%u/%u\n",
      static_cast<unsigned long>(pendingPacket.sequence), delivery.attempts(),
      important ? "yes" : "no", static_cast<unsigned>(offlineQueue.size()),
      static_cast<unsigned>(LoRaOfflineQueue::kCapacity));
  if (dropped.has_value()) {
    ++lostPackets;
    Serial.printf(
        "[LORA LOST] sequence=%lu reason=queue-full possibleFall=%s "
        "lost=%lu\n",
        static_cast<unsigned long>(dropped->sequence),
        dropped->important ? "yes" : "no",
        static_cast<unsigned long>(lostPackets));
  }
}

// Sends one stored packet in the spare time between live packets.
void sendQueuedPacket() {
  const unsigned long now = millis();
  if (!linkUp || delivery.active() || offlineQueue.empty() ||
      now - lastExchangeMs < kQueuedGapMs ||
      now - lastSendMs + kQueuedExchangeMs > kSendIntervalMs) {
    return;
  }
  pendingPacket = *offlineQueue.next();
  pendingPacket.flags |= kLoRaRetransmission;
  pendingFromQueue = true;
  std::size_t written = 0;
  const int result =
      transmit(encodeLoRaTelemetryPacket(pendingPacket), written);
  delivery.begin({pendingPacket.helmetNumber, pendingPacket.sessionId,
                  pendingPacket.sequence},
                 millis(), 1);
  Serial.printf("[LORA QUEUE SEND] sequence=%lu written=%u result=%d\n",
                static_cast<unsigned long>(pendingPacket.sequence),
                static_cast<unsigned>(written), result);
}

void readAck() {
  const int packetSize = LoRa.parsePacket();
  if (packetSize <= 0) return;
  LoRaAckBytes bytes{};
  std::size_t received = 0;
  while (LoRa.available()) {
    const int value = LoRa.read();
    if (value >= 0 && received < bytes.size()) {
      bytes[received++] = static_cast<std::uint8_t>(value);
    }
  }
  const auto ack = packetSize == static_cast<int>(kLoRaAckPacketBytes)
                       ? decodeLoRaAckPacket(bytes.data(), received)
                       : std::nullopt;
  if (!ack.has_value()) {
    Serial.printf("[LORA ACK IGNORED] bytes=%d reason=not-a-valid-ack\n",
                  packetSize);
    return;
  }
  const auto waitedMs = delivery.elapsedMs(millis());
  if (!delivery.accept(*ack)) {
    Serial.printf(
        "[LORA ACK IGNORED] helmet=%u session=%08lX sequence=%lu "
        "expected=%lu reason=no-match\n",
        static_cast<unsigned>(ack->helmetNumber),
        static_cast<unsigned long>(ack->sessionId),
        static_cast<unsigned long>(ack->sequence),
        static_cast<unsigned long>(delivery.expected().sequence));
    return;
  }
  ++ackedPackets;
  linkUp = true;
  lastExchangeMs = millis();
  if (pendingFromQueue) (void)offlineQueue.remove(ack->sequence);
  Serial.printf(
      "[LORA ACK OK] sequence=%lu attempt=%u waitMs=%lu RSSI=%d dBm "
      "acked=%lu retries=%lu queued=%u lost=%lu\n",
      static_cast<unsigned long>(ack->sequence), delivery.attempts(),
      static_cast<unsigned long>(waitedMs), LoRa.packetRssi(),
      static_cast<unsigned long>(ackedPackets),
      static_cast<unsigned long>(retriesSent),
      static_cast<unsigned>(offlineQueue.size()),
      static_cast<unsigned long>(lostPackets));
}

// Called on every loop() pass. Waiting never blocks; only an actual
// retransmission occupies loop(), for one packet's airtime.
void pollDelivery() {
  if (!delivery.active()) return;
  readAck();
  switch (delivery.poll(millis())) {
    case LoRaDeliveryEvent::kNone:
      break;
    case LoRaDeliveryEvent::kAckTimeout:
      Serial.printf("[LORA ACK MISSED] sequence=%lu attempt=%u/%u\n",
                    static_cast<unsigned long>(delivery.expected().sequence),
                    delivery.attempts(), delivery.maxAttempts());
      break;
    case LoRaDeliveryEvent::kRetryDue: {
      // Same measurements and sequence; only the flag and CRC change.
      pendingPacket.flags |= kLoRaRetransmission;
      std::size_t written = 0;
      const int result =
          transmit(encodeLoRaTelemetryPacket(pendingPacket), written);
      delivery.retransmitted(millis());
      ++retriesSent;
      Serial.printf(
          "[LORA RETRY] sequence=%lu attempt=%u/%u written=%u result=%d\n",
          static_cast<unsigned long>(pendingPacket.sequence),
          delivery.attempts(), delivery.maxAttempts(),
          static_cast<unsigned>(written), result);
      break;
    }
    case LoRaDeliveryEvent::kGaveUp:
      keepUndelivered();
      break;
  }
}

#endif  // SMART_SAFETY_LORA_SENDER_BUILD

#if SMART_SAFETY_LORA_RECEIVER_BUILD

// The DevKit's BOOT button (GPIO0, no external wiring). Bench test only: while
// it is held, ACKs are withheld so that Board A sends real duplicates.
constexpr int kWithholdAckButtonPin = 0;

smart_safety::LoRaDuplicateFilter duplicateFilter;
#if SMART_SAFETY_LORA_GATEWAY_BUILD
smart_safety::LoRaGateway gateway;
#endif
std::uint32_t processedPackets = 0;
std::uint32_t duplicatePackets = 0;
std::uint32_t recoveredByRetry = 0;
std::uint32_t delayedPackets = 0;
#if SMART_SAFETY_LORA_GATEWAY_BUILD
std::uint32_t rejectedPackets = 0;
#endif
constexpr unsigned long kSilenceReportMs = 10000;
unsigned long lastHeardMs = 0;
// Newest helmet time seen in this session, for the age of delayed packets.
// UTC and uptime seconds cannot be compared, so the kind is remembered too.
std::uint32_t newestSession = 0;
std::uint32_t newestSeconds = 0;
bool newestIsUtc = false;

// SX1278 RegIrqFlags bit 6 (RxDone), read without disturbing receive mode.
bool radioHasPacket() {
  constexpr std::uint8_t kRegIrqFlags = 0x12;
  constexpr std::uint8_t kRxDone = 0x40;
  SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
  digitalWrite(kLoRaNssPin, LOW);
  SPI.transfer(kRegIrqFlags);
  const std::uint8_t flags = SPI.transfer(0);
  digitalWrite(kLoRaNssPin, HIGH);
  SPI.endTransaction();
  return (flags & kRxDone) != 0;
}

// LoRa.parsePacket() alone polls in single-receive mode, which times out and
// restarts about every 100 ms and can miss a packet starting at that moment.
// Board B therefore stays in continuous receive (LoRa.receive()) and calls
// parsePacket() only once a packet is waiting. Returns 0 when there is none.
// After a non-zero result the caller must restart LoRa.receive().
int receivedPacketSize() {
  if (!radioHasPacket()) return 0;
  const int size = LoRa.parsePacket();
  if (size <= 0) LoRa.receive();  // radio CRC error: keep listening
  return size;
}

// Acknowledges one validated telemetry packet. Returns true if it was sent.
// The gateway signs it; the plain receiver diagnostic has no key.
bool sendAck(const smart_safety::LoRaTelemetryPacket& packet) {
  const smart_safety::LoRaAckPacket ack{packet.helmetNumber, packet.sessionId,
                                        packet.sequence};
  const auto transmit = [](const std::uint8_t* bytes, std::size_t size) {
    delay(kAckTurnaroundMs);
    if (LoRa.beginPacket() != 1) return false;
    const std::size_t written = LoRa.write(bytes, size);
    return LoRa.endPacket() == 1 && written == size;
  };
#if SMART_SAFETY_LORA_GATEWAY_BUILD
  if (gateway.authenticator().has_value()) {
    const auto signedAck = gateway.authenticator()->signAck(ack);
    return signedAck.has_value() &&
           transmit(signedAck->data(), signedAck->size());
  }
#endif
  const auto bytes = smart_safety::encodeLoRaAckPacket(ack);
  return transmit(bytes.data(), bytes.size());
}

#endif  // SMART_SAFETY_LORA_RECEIVER_BUILD

void printFeature(const char* name, std::uint16_t scaled, double divisor,
                  const char* unit) {
  Serial.printf("  %s=%.3f %s\n", name,
                static_cast<double>(scaled) / divisor, unit);
}

void printDecodedPacket(const smart_safety::LoRaTelemetryPacket& packet,
                        int rssi, float snr, bool authenticated = false) {
  using namespace smart_safety;

  Serial.printf(
      "[LORA BINARY RECEIVED] protocol=%u helmet=%u session=%08lX "
      "sequence=%lu bytes=%u RSSI=%d dBm SNR=%.2f dB\n",
      static_cast<unsigned>(kLoRaTelemetryProtocolVersion),
      static_cast<unsigned>(packet.helmetNumber),
      static_cast<unsigned long>(packet.sessionId),
      static_cast<unsigned long>(packet.sequence),
      static_cast<unsigned>(kLoRaTelemetryPacketBytes), rssi,
      static_cast<double>(snr));

  if ((packet.flags & kLoRaTemperatureValid) != 0) {
    Serial.printf("  temperature=%.2f C\n",
                  static_cast<double>(packet.temperatureCentiC) / 100.0);
  } else {
    Serial.println("  temperature=unavailable");
  }
  if ((packet.flags & kLoRaHumidityValid) != 0) {
    Serial.printf("  humidity=%.2f %%\n",
                  static_cast<double>(packet.humidityCentiPct) / 100.0);
  } else {
    Serial.println("  humidity=unavailable");
  }
  if ((packet.flags & kLoRaMq7RawValid) != 0) {
    Serial.printf("  mq7Raw=%u\n", static_cast<unsigned>(packet.mq7Raw));
  } else {
    Serial.println("  mq7Raw=no-reading");
  }
  if ((packet.flags & kLoRaMq135RawValid) != 0) {
    Serial.printf("  mq135Raw=%u\n",
                  static_cast<unsigned>(packet.mq135Raw));
  } else {
    Serial.println("  mq135Raw=no-reading");
  }
  if ((packet.flags & kLoRaMq7CalibratedValueValid) != 0 ||
      (packet.flags & kLoRaMq135CalibratedValueValid) != 0) {
    Serial.printf("  calibratedGas mq7=%.1f mq135=%.1f\n",
                  static_cast<double>(packet.mq7CalibratedTenths) / 10.0,
                  static_cast<double>(packet.mq135CalibratedTenths) / 10.0);
  } else {
    Serial.println("  calibratedGas=pending-calibration (raw ADC sent)");
  }

  if ((packet.flags & kLoRaGpsValid) != 0) {
    Serial.printf("  GPS=valid lat=%.7f lon=%.7f satellites=%u age=%u s\n",
                  static_cast<double>(packet.latitudeE7) / 10000000.0,
                  static_cast<double>(packet.longitudeE7) / 10000000.0,
                  static_cast<unsigned>(packet.gpsSatellites),
                  static_cast<unsigned>(packet.gpsFixAgeSeconds));
  } else {
    Serial.printf("  GPS=no-fix (helmet is searching for GPS) "
                  "satellites=%u\n",
                  static_cast<unsigned>(packet.gpsSatellites));
  }

  if ((packet.flags & kLoRaFallFeaturesValid) != 0) {
    Serial.println("  fallFeatures:");
    printFeature("acc_mean", packet.fallFeaturesScaled[0], 1000.0, "g");
    printFeature("acc_std", packet.fallFeaturesScaled[1], 1000.0, "g");
    printFeature("acc_min", packet.fallFeaturesScaled[2], 1000.0, "g");
    printFeature("acc_max", packet.fallFeaturesScaled[3], 1000.0, "g");
    printFeature("gyro_mean", packet.fallFeaturesScaled[4], 10.0,
                 "deg/s");
    printFeature("gyro_std", packet.fallFeaturesScaled[5], 10.0, "deg/s");
    printFeature("gyro_max", packet.fallFeaturesScaled[6], 10.0, "deg/s");
    printFeature("jerk_mean", packet.fallFeaturesScaled[7], 10.0, "g/s");
    printFeature("jerk_max", packet.fallFeaturesScaled[8], 10.0, "g/s");
  } else {
    Serial.println("  fallFeatures=no-complete-2-second-window-yet");
  }
  if ((packet.flags & kLoRaGasWarmingUp) != 0) {
    Serial.println("  gas=warming-up (raw values not settled yet)");
  }
  Serial.printf("  CRC=valid authentication=%s\n",
                authenticated ? "VERIFIED (HMAC)"
                              : "NOT VERIFIED (diagnostic stage)");
}

void printWiring() {
  Serial.println("RA-02 wiring: 3.3V only and common GND");
  Serial.println("SCK=18 MISO=19 MOSI=23 NSS=33 RESET=25 DIO0=26");
  Serial.println("Attach the 433 MHz antenna before powering/transmitting.");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);

#if SMART_SAFETY_LORA_RECEIVER_BUILD
  Serial.println("\nSmart Safety Board B LoRa receiver diagnostic");
#else
  Serial.println("\nSmart Safety Board A LoRa sender diagnostic");
#endif
  printWiring();

#if SMART_SAFETY_LORA_SENDER_BUILD
  beginLiveSensors();
#endif

  radioReady = smart_safety::beginLoRaRadio();
  if (!radioReady) {
    Serial.println(
        "[LORA ERROR] RA-02 did not start. Disconnect power and check 3.3V, "
        "GND, SCK, MISO, MOSI, NSS and RESET.");
    return;
  }

#if SMART_SAFETY_LORA_RECEIVER_BUILD
  pinMode(kWithholdAckButtonPin, INPUT_PULLUP);
#if SMART_SAFETY_LORA_GATEWAY_BUILD
  gateway.begin();
#endif
  LoRa.receive();
  Serial.println(
      "[LORA READY] Board B is listening continuously for 80-byte binary "
      "packets at 433 MHz.");
  Serial.println(
      "[LORA TEST] Hold the BOOT button to withhold ACKs (duplicate test).");
#else
  Serial.println(
      "[LORA READY] Board A will send one live 80-byte sensor packet every "
      "2 seconds.");
#endif
}

void loop() {
  if (!radioReady) {
    delay(1000);
    return;
  }

#if SMART_SAFETY_LORA_RECEIVER_BUILD
#if SMART_SAFETY_LORA_GATEWAY_BUILD
  gateway.service();
#endif
  const int packetSize = receivedPacketSize();
  if (packetSize <= 0) {
    if (millis() - lastHeardMs >= kSilenceReportMs) {
      lastHeardMs = millis();
      Serial.printf(
          "[LORA SILENT] Board B is running; no packet for %lu s\n",
          kSilenceReportMs / 1000);
      LoRa.receive();
    }
    delay(1);
    return;
  }
  lastHeardMs = millis();

  if (packetSize !=
      static_cast<int>(smart_safety::kLoRaTelemetryPacketBytes)) {
    LoRa.receive();
    Serial.printf("[LORA REJECTED] expected=80 received=%d reason=length\n",
                  packetSize);
    return;
  }

  smart_safety::LoRaTelemetryBytes bytes{};
  std::size_t received = 0;
  while (LoRa.available() && received < bytes.size()) {
    const int value = LoRa.read();
    if (value >= 0) bytes[received++] = static_cast<std::uint8_t>(value);
  }
  if (received != bytes.size()) {
    LoRa.receive();
    Serial.printf("[LORA REJECTED] expected=80 read=%u reason=short-read\n",
                  static_cast<unsigned>(received));
    return;
  }

  const auto decoded = smart_safety::decodeLoRaTelemetryPacket(bytes.data(),
                                                                bytes.size());
  if (!decoded.has_value()) {
    LoRa.receive();
    Serial.println(
        "[LORA REJECTED] bytes=80 reason=protocol-or-CRC-validation");
    return;
  }
  // Read link quality before transmitting, and reply before the slow Serial
  // printing so the ACK arrives well inside Board A's timeout.
  const int rssi = LoRa.packetRssi();
  const float snr = LoRa.packetSnr();
#if SMART_SAFETY_LORA_GATEWAY_BUILD
  // Before anything else is believed: not acknowledged, stored or forwarded,
  // and it does not touch the duplicate memory.
  if (gateway.authenticator().has_value() &&
      !gateway.authenticator()->verify(bytes)) {
    ++rejectedPackets;
    LoRa.receive();
    Serial.printf("[SECURITY REJECTED] helmet=%u sequence=%lu reason=signature "
                  "rejected=%lu (unsigned, changed or wrong key)\n",
                  static_cast<unsigned>(decoded->helmetNumber),
                  static_cast<unsigned long>(decoded->sequence),
                  static_cast<unsigned long>(rejectedPackets));
    return;
  }
  // An ACK tells the helmet to forget the packet, so it is given only when
  // Board B can keep it. Otherwise the helmet stores it and tries again.
  if (!gateway.canAccept(*decoded)) {
    LoRa.receive();
    Serial.printf("[CLOUD NOT READY] sequence=%lu not acknowledged; the helmet "
                  "keeps it (no clock yet, or Board B is full)\n",
                  static_cast<unsigned long>(decoded->sequence));
    return;
  }
#endif
  const bool withholdAck = digitalRead(kWithholdAckButtonPin) == LOW;
  const bool ackSent = !withholdAck && sendAck(*decoded);
  LoRa.receive();  // listen again before the slow Serial printing
  const char* ackText = withholdAck ? "WITHHELD (BOOT button test)"
                        : ackSent   ? "sent"
                                    : "send-failed";

  // Duplicates are acknowledged again above (the earlier ACK was probably
  // lost) but must never be processed a second time.
  const auto novelty = duplicateFilter.classify(
      decoded->helmetNumber, decoded->sessionId, decoded->sequence);
  if (novelty == smart_safety::LoRaPacketNovelty::kDuplicate) {
    ++duplicatePackets;
    Serial.printf(
        "[LORA DUPLICATE] helmet=%u session=%08lX sequence=%lu "
        "processedAgain=no ACK=%s duplicates=%lu\n",
        static_cast<unsigned>(decoded->helmetNumber),
        static_cast<unsigned long>(decoded->sessionId),
        static_cast<unsigned long>(decoded->sequence), ackText,
        static_cast<unsigned long>(duplicatePackets));
    return;
  }

  ++processedPackets;
#if SMART_SAFETY_LORA_GATEWAY_BUILD
  gateway.add(*decoded);
#endif
  if (novelty == smart_safety::LoRaPacketNovelty::kNewSession) {
    Serial.printf("[LORA SESSION] helmet=%u new session=%08lX\n",
                  static_cast<unsigned>(decoded->helmetNumber),
                  static_cast<unsigned long>(decoded->sessionId));
  }
  const bool delayed = novelty == smart_safety::LoRaPacketNovelty::kLate ||
                       novelty == smart_safety::LoRaPacketNovelty::kTooOld;
  const bool isUtc = (decoded->flags & smart_safety::kLoRaTimeValid) != 0;
  if (delayed) {
    ++delayedPackets;
    const bool ageKnown = newestSession == decoded->sessionId &&
                          newestIsUtc == isUtc &&
                          newestSeconds >= decoded->deviceTimestampSeconds;
    Serial.printf(
        "[LORA DELAYED] sequence=%lu ageSeconds=%ld NOT current data%s\n",
        static_cast<unsigned long>(decoded->sequence),
        ageKnown ? static_cast<long>(newestSeconds -
                                     decoded->deviceTimestampSeconds)
                 : -1L,
        novelty == smart_safety::LoRaPacketNovelty::kTooOld
            ? " (older than duplicate memory)"
            : "");
  } else {
    newestSession = decoded->sessionId;
    newestSeconds = decoded->deviceTimestampSeconds;
    newestIsUtc = isUtc;
  }
#if SMART_SAFETY_LORA_GATEWAY_BUILD
  printDecodedPacket(*decoded, rssi, snr, gateway.authenticator().has_value());
#else
  printDecodedPacket(*decoded, rssi, snr);
#endif
  if (!delayed && (decoded->flags & smart_safety::kLoRaRetransmission) != 0) {
    // New here although it is a retry: the earlier attempt never arrived.
    ++recoveredByRetry;
    Serial.println("  retransmission=yes (first attempt did not arrive)");
  }
  Serial.printf(
      "  ACK=%s processed=%lu duplicates=%lu recoveredByRetry=%lu "
      "delayed=%lu missing=%lu\n",
      ackText, static_cast<unsigned long>(processedPackets),
      static_cast<unsigned long>(duplicatePackets),
      static_cast<unsigned long>(recoveredByRetry),
      static_cast<unsigned long>(delayedPackets),
      static_cast<unsigned long>(duplicateFilter.missing()));
#else
  const unsigned long now = millis();
  sensors.poll(now);
  while (gpsSerial.available() > 0) gps.encode(gpsSerial.read());
  pollDelivery();
  if (now - lastSendMs < kSendIntervalMs) {
    sendQueuedPacket();
    delay(1);
    return;
  }
  lastSendMs = now;

  // Retries are sized to finish earlier; fresh data still always goes first.
  if (delivery.active()) {
    keepUndelivered();
    delivery.cancel();
  }

  pendingPacket = makeLivePacket(++packetNumber, now);
  pendingFromQueue = false;
  const auto& packet = pendingPacket;
  const auto bytes = smart_safety::encodeLoRaTelemetryPacket(packet);
  std::size_t written = 0;
  const int result = transmit(bytes, written);
  delivery.begin({packet.helmetNumber, packet.sessionId, packet.sequence},
                 millis());
  Serial.printf(
      "[LORA BINARY SENT] sequence=%lu bytes=%u written=%u result=%d "
      "liveData=true features=%s gpsFix=%s\n",
      static_cast<unsigned long>(packet.sequence),
      static_cast<unsigned>(bytes.size()), static_cast<unsigned>(written),
      result,
      (packet.flags & smart_safety::kLoRaFallFeaturesValid) != 0 ? "yes"
                                                                  : "no",
      (packet.flags & smart_safety::kLoRaGpsValid) != 0 ? "yes" : "no");
#endif
}

#endif  // LoRa diagnostic build

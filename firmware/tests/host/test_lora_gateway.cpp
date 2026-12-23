#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>

#include "smart_safety/LoRaCloudConverter.h"
#include "smart_safety/LoRaGatewayQueue.h"
#include "smart_safety/LoRaPacketBuilder.h"

using namespace smart_safety;

namespace {

constexpr std::uint64_t kNow = 1798025700000ull;

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

LoRaTelemetryPacket healthyPacket(bool gps, double accMax = 1.1) {
  SensorSnapshot snapshot;
  snapshot.gasWarmingUp = false;
  snapshot.temperatureC = 22.6;
  snapshot.humidityPct = 61.3;
  snapshot.mq7Raw = 1366;
  snapshot.mq135Raw = 111;
  snapshot.motion = MotionSample{};
  snapshot.fallWindow = FallWindowEvidence{
      FallFeatures{1.09, 0.002, 1.085, accMax, 0.1, 0.1, 1.1, 0.1, 0.2},
      std::nullopt};
  LoRaGpsReading reading;
  if (gps) reading = {true, 31.5204, 74.3587, 3000, 7};
  auto packet = buildLoRaTelemetryPacket(snapshot, reading, {1000, kNow});
  packet.helmetNumber = 1;
  packet.sessionId = 0x3DD57C81u;
  packet.sequence = 42;
  return packet;
}

bool contains(const std::string& text, const char* part) {
  return text.find(part) != std::string::npos;
}

std::string json(const LoRaTelemetryPacket& packet) {
  const auto result = loRaPacketToIngestionJson(packet, "helmet001", kNow);
  require(result.has_value(), "packet was not convertible");
  return *result;
}

void testConverter() {
  // Values printed by the real helmet (DHT library) on 23 December.
  require(std::fabs(heatIndexC(22.6, 61.3) - 22.515942) < 1e-4, "heat index");
  require(std::fabs(heatIndexC(26.0, 52.6) - 26.028742) < 1e-4, "heat index 2");

  const auto normal = json(healthyPacket(false));
  require(contains(normal, "\"eventId\":\"helmet001_lora_3dd57c81_42\"") &&
              contains(normal, "\"transport\":\"lora\"") &&
              contains(normal, "\"fallFeatures\":{\"acc_mean\":1.09,") &&
              contains(normal, "\"mq7WarmUp\":false") &&
              contains(normal, "gpsUnavailable"),
          "normal reading");
  require(!contains(normal, "mpuReadFailed") && !contains(normal, "accelXG") &&
              !contains(normal, "location"),
          "invented fault, motion or location");

  const auto located = json(healthyPacket(true));
  require(contains(located, "\"location\":{\"latitude\":31.5204,"
                            "\"longitude\":74.3587,\"capturedAt\":"
                            "1798025697000,\"isLastKnown\":true}") &&
              !contains(located, "gpsUnavailable"),
          "GPS position");

  auto noWindow = healthyPacket(false);
  noWindow.flags &= static_cast<std::uint16_t>(~kLoRaFallFeaturesValid);
  require(contains(json(noWindow), "fallWindowUnavailable") &&
              !contains(json(noWindow), "mpuReadFailed"),
          "calibrating helmet");
  noWindow.sensorFaultBitmap |= 1u;  // kMpuReadFailed
  require(contains(json(noWindow), "mpuReadFailed"), "real MPU fault lost");

  auto warming = healthyPacket(false);
  warming.flags |= kLoRaGasWarmingUp;
  require(contains(json(warming), "\"mq7WarmUp\":true"), "warm-up flag lost");
}

LoRaGatewayItem item(std::uint32_t sequence, std::uint64_t ms, double accMax,
                     bool fall = false) {
  auto packet = healthyPacket(false, accMax);
  packet.sequence = sequence;
  return {packet, ms, fall};
}

std::uint32_t take(LoRaGatewayQueue& queue) {
  const auto* next = queue.next();
  require(next != nullptr, "queue is empty");
  const auto sequence = next->packet.sequence;
  queue.removeNext();
  return sequence;
}

void testQueue() {
  auto queue = std::make_unique<LoRaGatewayQueue>();
  // One 5 s group: the strongest motion is the one kept.
  queue->add(item(1, 10000, 1.1), 0);
  queue->add(item(2, 12000, 1.9), 2000);
  queue->add(item(3, 14000, 1.2), 4000);
  queue->flush(4999);
  require(queue->next() == nullptr, "group closed too early");
  queue->flush(5000);
  require(queue->size() == 1 && take(*queue) == 2, "strongest window kept");
  require(queue->thinned() == 2, "thinned count");

  // A backlog arriving between live packets must not split the live group.
  queue->add(item(10, 100000, 1.1), 0);
  queue->add(item(5, 50000, 1.1), 100);
  queue->add(item(11, 102000, 1.5), 200);
  queue->add(item(6, 55000, 1.1), 300);
  queue->flush(6000);
  require(queue->size() == 3, "three periods");
  require(take(*queue) == 11 && take(*queue) == 6 && take(*queue) == 5,
          "newest first");

  // Possible falls: never thinned, no waiting, oldest first, before the rest.
  queue->add(item(20, 200000, 1.1), 0);
  queue->flush(5000);
  queue->add(item(21, 201000, 3.0, true), 5000);
  queue->add(item(22, 202000, 4.0, true), 5000);
  require(take(*queue) == 21 && take(*queue) == 22 && take(*queue) == 20,
          "falls first");

  // Full: ordinary data is refused before the ACK, a fall still fits.
  queue = std::make_unique<LoRaGatewayQueue>();
  std::uint32_t sequence = 0;
  while (queue->canAccept(false) && sequence < 1000) {
    ++sequence;
    queue->add(item(sequence, sequence * 5000ull, 1.1), 0);
  }
  queue->flush(5000);
  require(queue->size() <= LoRaGatewayQueue::kCapacity && sequence < 1000,
          "bounded");
  require(!queue->canAccept(false) && queue->canAccept(true), "fall refused");
  for (int i = 0; i < 300 && queue->canAccept(true); ++i) {
    queue->add(item(5000 + i, 1, 3.0, true), 0);
  }
  require(!queue->canAccept(true), "falls beyond capacity must be refused");
  require(queue->size() == LoRaGatewayQueue::kCapacity, "size after falls");
  require(take(*queue) >= 5000, "falls were kept");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--print") == 0) {
    // Lets the backend contract check exactly what Board B would send.
    auto noWindow = healthyPacket(false);
    noWindow.flags &= static_cast<std::uint16_t>(~kLoRaFallFeaturesValid);
    LoRaTelemetryPacket nothing = buildLoRaTelemetryPacket({}, {}, {0, kNow});
    for (const auto& packet : {healthyPacket(false), healthyPacket(true),
                               healthyPacket(false, 9.5), noWindow, nothing}) {
      std::cout << json(packet) << '\n';
    }
    return 0;
  }
  testConverter();
  testQueue();
  std::cout << "LoRa gateway tests passed\n";
  return 0;
}

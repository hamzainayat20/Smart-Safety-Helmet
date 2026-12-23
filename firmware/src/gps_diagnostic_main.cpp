#include <Arduino.h>

#ifndef SMART_SAFETY_GPS_DIAGNOSTIC_BUILD
#define SMART_SAFETY_GPS_DIAGNOSTIC_BUILD 0
#endif

#if SMART_SAFETY_GPS_DIAGNOSTIC_BUILD

namespace {

constexpr int kGpsRxPin = 16;  // ESP32 RX2 receives from GPS TXD.
constexpr int kGpsTxPin = 17;  // ESP32 TX2 sends to GPS RXD.
constexpr unsigned long kGpsBaud = 9600;
constexpr unsigned long kStatusIntervalMs = 5000;

HardwareSerial gpsSerial(2);
unsigned long receivedCharacters = 0;
unsigned long lastStatusMs = 0;

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);
  gpsSerial.begin(kGpsBaud, SERIAL_8N1, kGpsRxPin, kGpsTxPin);

  Serial.println("\nSmart Safety HW-623 NEO-6M GPS diagnostic");
  Serial.println("GPS TXD -> ESP32 GPIO16 (RX2)");
  Serial.println("GPS RXD -> ESP32 GPIO17 (TX2)");
  Serial.println("GPS VCC -> regulated 5V/VIN; GPS GND -> common GND");
  Serial.println("Waiting for NMEA data at 9600 baud...");
  Serial.println("For a location fix, place the antenna outdoors facing the sky.\n");
}

void loop() {
  while (gpsSerial.available() > 0) {
    Serial.write(gpsSerial.read());
    ++receivedCharacters;
  }

  const unsigned long now = millis();
  if (now - lastStatusMs >= kStatusIntervalMs) {
    lastStatusMs = now;
    if (receivedCharacters == 0) {
      Serial.println(
          "[GPS CHECK] No characters received. Check 5V, GND, and that GPS "
          "TXD is connected to GPIO16.");
    } else {
      Serial.printf("[GPS CHECK] Receiving data: %lu characters so far.\n",
                    receivedCharacters);
    }
  }

  delay(1);
}

#endif  // SMART_SAFETY_GPS_DIAGNOSTIC_BUILD

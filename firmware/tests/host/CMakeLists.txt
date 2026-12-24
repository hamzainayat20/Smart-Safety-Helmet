cmake_minimum_required(VERSION 3.16)
project(smart_safety_firmware_host_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(
  firmware_host_tests
  test_firmware.cpp
  ../../src/DHT22Sensor.cpp
  ../../src/FallFeatures.cpp
  ../../src/GasCalibration.cpp
  ../../src/MotionPipeline.cpp
  ../../src/MpuSensor.cpp
  ../../src/MQ7AnalogSensor.cpp
  ../../src/MQ135AnalogSensor.cpp
  ../../src/FallDetectionEngine.cpp
  ../../src/EventIdGenerator.cpp
  ../../src/TelemetryBuilder.cpp
  ../../src/SensorManager.cpp
  ../../src/SecureIngestionProtocol.cpp
)

target_include_directories(firmware_host_tests PRIVATE ../../include)

if(MSVC)
  target_compile_options(firmware_host_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    firmware_host_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()

enable_testing()
add_test(NAME firmware_host_tests COMMAND firmware_host_tests)

add_executable(
  lora_telemetry_packet_tests
  test_lora_telemetry_packet.cpp
  ../../src/LoRaTelemetryPacket.cpp
)
target_include_directories(lora_telemetry_packet_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(lora_telemetry_packet_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    lora_telemetry_packet_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME lora_telemetry_packet_tests COMMAND lora_telemetry_packet_tests)

add_executable(
  lora_ack_packet_tests
  test_lora_ack_packet.cpp
  ../../src/LoRaAckPacket.cpp
  ../../src/LoRaTelemetryPacket.cpp
)
target_include_directories(lora_ack_packet_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(lora_ack_packet_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    lora_ack_packet_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME lora_ack_packet_tests COMMAND lora_ack_packet_tests)

add_executable(
  lora_duplicate_filter_tests
  test_lora_duplicate_filter.cpp
  ../../src/LoRaDuplicateFilter.cpp
)
target_include_directories(lora_duplicate_filter_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(lora_duplicate_filter_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    lora_duplicate_filter_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME lora_duplicate_filter_tests COMMAND lora_duplicate_filter_tests)

add_executable(
  lora_offline_queue_tests
  test_lora_offline_queue.cpp
  ../../src/LoRaOfflineQueue.cpp
)
target_include_directories(lora_offline_queue_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(lora_offline_queue_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    lora_offline_queue_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME lora_offline_queue_tests COMMAND lora_offline_queue_tests)

add_executable(
  lora_fallback_tests
  test_lora_fallback.cpp
  ../../src/FallDetectionEngine.cpp
  ../../src/LoRaPacketBuilder.cpp
)
target_include_directories(lora_fallback_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(lora_fallback_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    lora_fallback_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME lora_fallback_tests COMMAND lora_fallback_tests)

add_executable(
  lora_gateway_tests
  test_lora_gateway.cpp
  ../../src/FallDetectionEngine.cpp
  ../../src/LoRaCloudConverter.cpp
  ../../src/LoRaGatewayQueue.cpp
  ../../src/LoRaPacketBuilder.cpp
  ../../src/TelemetryBuilder.cpp
)
target_include_directories(lora_gateway_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(lora_gateway_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    lora_gateway_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME lora_gateway_tests COMMAND lora_gateway_tests)

add_executable(
  lora_authentication_tests
  test_lora_authentication.cpp
  ../../src/LoRaAckPacket.cpp
  ../../src/LoRaAuthentication.cpp
  ../../src/LoRaTelemetryPacket.cpp
)
target_include_directories(lora_authentication_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(lora_authentication_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    lora_authentication_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME lora_authentication_tests COMMAND lora_authentication_tests)

add_executable(
  software_i2c_tests
  test_software_i2c.cpp
  ../../src/MpuSensor.cpp
  ../../src/SoftwareI2cBus.cpp
)
target_include_directories(software_i2c_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(software_i2c_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    software_i2c_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME software_i2c_tests COMMAND software_i2c_tests)

add_executable(
  gps_status_tests
  test_gps_status.cpp
  ../../src/LoRaPacketBuilder.cpp
)
target_include_directories(gps_status_tests PRIVATE ../../include)
if(MSVC)
  target_compile_options(gps_status_tests PRIVATE /W4 /WX)
else()
  target_compile_options(
    gps_status_tests PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
endif()
add_test(NAME gps_status_tests COMMAND gps_status_tests)
